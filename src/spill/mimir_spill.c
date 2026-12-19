/*
 * mimir_spill.c -- MimirAlloc KV host-spill arena (MA4, W11).
 *
 * Implements W6_KVSPILL_CONTRACT.md per W11_KVSPILL_IMPL.md S4.
 * Parent charge calls are W4's contracted
 * mimir_arena_try_charge / mimir_arena_release_charge.
 * [WAITING-W9] CLOSED by MA10-R5 (Wave 3 E4): W9's real
 * mimir_arena.h / implementation have landed (Wave 3 E2); this TU
 * consumes only those two calls from the real parent surface,
 * re-verified in this wave.
 *
 * Locking (W15 R7): one recursive pthread mutex per arena, held for
 * every operation; the eviction callback runs with the lock held so
 * its evictable snapshot stays consistent, and an in_callback flag
 * makes forbidden re-entry a defined INVALID (stronger than W6
 * CB-04's UB classification, never weaker). No lock-free state.
 *
 * Pin ownership (FREEZE-E1-2.2, E4-AMEND): each slot carries up to
 * MIMIR_SPILL_MAX_PIN_OWNERS per-owner pin sub-counts; the slot's
 * pin_count is their sum. unpin decrements only the presenting
 * owner's sub-count; any other unpin is MIMIR_SPILL_INVALID with
 * no count change. Copy protection (FREEZE-E1-2.1): read, write
 * and promote bump the block's map_count for the whole copy (the
 * arena lock is also held throughout), so free/evict see the
 * block as mapped for the entire transfer.
 *
 * Storage (W15 R9): per-block storage is acquired lazily at alloc
 * through the L6 platform layer only (aligned acquire); freed
 * blocks are decommitted through the L6 decommit and the mapping is
 * cached per slot until destroy. No mmap/madvise in this TU.
 */
#define _POSIX_C_SOURCE 200809L

#include "mimir_spill.h"
#include "mimir_arena.h" /* W4 contracted parent surface (W9 real) */
#include "platform/mimir_platform.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SPILL_TAG_BITS 12u
#define SPILL_CTR_BITS 20u
#define SPILL_CTR_MAX ((1u << SPILL_CTR_BITS) - 1u) /* 1048575 */
#define SPILL_TAG_MAX ((1u << SPILL_TAG_BITS) - 1u)

typedef struct {
    mimir_spill_pin_owner_t owner; /* 0 = empty entry */
    uint32_t count;
} spill_pin_entry_t;

typedef struct {
    int live;
    uint32_t counter; /* last minted counter for this slot */
    uint32_t pin_count; /* sum of pin_owners[].count */
    spill_pin_entry_t pin_owners[MIMIR_SPILL_MAX_PIN_OWNERS];
    uint32_t map_count;
    uint64_t owner_tag;
    mimir_spill_hint_t hint;
    uint64_t recency;
    uint64_t written; /* FR-2 arena-tracked written length */
    void *storage;    /* cached mapping base (exact L6 pair) */
    size_t storage_len;
} spill_slot_t;

struct mimir_spill_arena {
    mimir_arena_t *parent;
    uint64_t block_bytes;
    uint64_t block_count;
    uint64_t cap_bytes;
    uint64_t reservation; /* creation cap: set_cap raise ceiling */
    uint64_t owner_tag_namespace;
    uint32_t tag; /* 12-bit arena tag in every minted generation */
    spill_slot_t *slots;
    pthread_mutex_t lock; /* recursive */
    int in_callback;
    mimir_spill_evict_fn cb_fn;
    void *cb_ctx;
    uint64_t seq; /* recency sequence */
    uint64_t live_blocks;
    uint64_t charged;
    uint64_t peak_charged;
    uint64_t cap_failures;
    uint64_t full_all_pinned_failures;
    uint64_t eviction_callbacks;
    uint64_t evicted_blocks;
    uint64_t evicted_bytes;
    uint64_t demote_count, demote_bytes;
    uint64_t promote_count, promote_bytes;
};

/* Live-arena registry (DESTROY-03): entry points validate the arena
 * pointer value against this list before dereferencing it, so a
 * double destroy (or any call on a destroyed arena) is a defined
 * NOT_FOUND / INVALID, never a use-after-free. */
static pthread_mutex_t g_registry_lock = PTHREAD_MUTEX_INITIALIZER;
static mimir_spill_arena_t **g_registry = NULL;
static size_t g_registry_count = 0, g_registry_cap = 0;
static _Atomic uint32_t g_next_tag = 1; /* tag 0 reserved: INVALID gen */

static int registry_contains(mimir_spill_arena_t *a)
{
    int found = 0;
    pthread_mutex_lock(&g_registry_lock);
    for (size_t i = 0; i < g_registry_count; i++)
        if (g_registry[i] == a) { found = 1; break; }
    pthread_mutex_unlock(&g_registry_lock);
    return found;
}

static int registry_add(mimir_spill_arena_t *a)
{
    int ok = 0;
    pthread_mutex_lock(&g_registry_lock);
    if (g_registry_count == g_registry_cap) {
        size_t nc = g_registry_cap ? g_registry_cap * 2 : 8;
        mimir_spill_arena_t **np = realloc(g_registry, nc * sizeof *np);
        if (np) { g_registry = np; g_registry_cap = nc; }
    }
    if (g_registry_count < g_registry_cap) {
        g_registry[g_registry_count++] = a;
        ok = 1;
    }
    pthread_mutex_unlock(&g_registry_lock);
    return ok;
}

static void registry_remove(mimir_spill_arena_t *a)
{
    pthread_mutex_lock(&g_registry_lock);
    for (size_t i = 0; i < g_registry_count; i++)
        if (g_registry[i] == a) {
            g_registry[i] = g_registry[--g_registry_count];
            break;
        }
    pthread_mutex_unlock(&g_registry_lock);
}

/* Validate arena pointer (no deref) + lock it. */
static mimir_spill_result_t arena_enter(mimir_spill_arena_t *a, int for_destroy)
{
    if (a == NULL) return MIMIR_SPILL_INVALID;
    if (!registry_contains(a))
        return for_destroy ? MIMIR_SPILL_NOT_FOUND : MIMIR_SPILL_INVALID;
    pthread_mutex_lock(&a->lock);
    if (!registry_contains(a)) { /* destroyed while we waited */
        pthread_mutex_unlock(&a->lock);
        return for_destroy ? MIMIR_SPILL_NOT_FOUND : MIMIR_SPILL_INVALID;
    }
    return MIMIR_SPILL_OK;
}

/* Forbidden re-entry from inside the eviction callback (CB-04). */
static int in_cb_forbidden(mimir_spill_arena_t *a) { return a->in_callback; }

/* Handle validation. Caller holds the lock. FAIL-01: no state change. */
static mimir_spill_result_t validate(mimir_spill_arena_t *a,
                                     mimir_spill_block_t b,
                                     spill_slot_t **out_slot)
{
    if (b.index == UINT32_MAX && b.generation == 0)
        return MIMIR_SPILL_INVALID; /* HANDLE-03 */
    if (b.generation == 0)
        return MIMIR_SPILL_INVALID;
    uint32_t tag = b.generation >> SPILL_CTR_BITS;
    uint32_t ctr = b.generation & SPILL_CTR_MAX;
    if (tag != a->tag)
        return MIMIR_SPILL_WRONG_ARENA; /* HANDLE-02 */
    if (b.index >= a->block_count)
        return MIMIR_SPILL_NOT_FOUND;
    spill_slot_t *s = &a->slots[b.index];
    if (!s->live || s->counter != ctr)
        return MIMIR_SPILL_NOT_FOUND; /* HANDLE-01 */
    if (out_slot) *out_slot = s;
    return MIMIR_SPILL_OK;
}

static void log_cap_fail(mimir_spill_arena_t *a, uint64_t requested)
{
    fprintf(stderr,
            "event=mimir_arena_cap_fail arena=%p requested=%llu cap=%llu "
            "charged=%llu\n",
            (void *)a, (unsigned long long)requested,
            (unsigned long long)a->cap_bytes,
            (unsigned long long)a->charged);
}

/* Free a live slot's charge/bookkeeping (lock held). Storage mapping
 * is decommitted and cached, per the W11 design. */
static void slot_release_locked(mimir_spill_arena_t *a, spill_slot_t *s)
{
    if (s->storage)
        (void)mimir_platform_map_decommit_inplace(s->storage, s->storage_len);
    s->live = 0;
    s->pin_count = 0;
    memset(s->pin_owners, 0, sizeof s->pin_owners);
    s->map_count = 0;
    s->written = 0;
    a->live_blocks--;
    a->charged -= a->block_bytes;
}

/* Try to satisfy one block charge. Returns 1 on success (slot index
 * in *out_idx), 0 if cap/slot-blocked, -1 on HOST_OOM. Lock held. */
static int try_alloc_locked(mimir_spill_arena_t *a, uint64_t owner_tag,
                            uint32_t *out_idx)
{
    spill_slot_t *s = NULL;
    uint32_t idx = 0;
    for (uint64_t i = 0; i < a->block_count; i++)
        if (!a->slots[i].live) { s = &a->slots[i]; idx = (uint32_t)i; break; }
    if (!s) return 0;
    if (a->charged + a->block_bytes > a->cap_bytes) return 0;
    if (s->counter >= SPILL_CTR_MAX) return 0; /* wrap: caller maps */
    if (!s->storage) {
        void *base = NULL;
        size_t len = 0;
        int st = mimir_platform_map_acquire_aligned(
            (size_t)a->block_bytes, (size_t)MIMIR_SPILL_BLOCK_ALIGNMENT,
            &base, &len);
        if (st != MIMIR_PLATFORM_OK) return -1; /* ALLOC-04 */
        s->storage = base;
        s->storage_len = len;
    }
    s->counter += 1;
    s->live = 1;
    s->pin_count = 0;
    memset(s->pin_owners, 0, sizeof s->pin_owners);
    s->map_count = 0;
    s->owner_tag = owner_tag;
    s->hint = MIMIR_SPILL_HINT_NONE;
    s->written = 0;
    s->recency = ++a->seq;
    a->live_blocks++;
    a->charged += a->block_bytes;
    if (a->charged > a->peak_charged) a->peak_charged = a->charged;
    *out_idx = idx;
    return 1;
}

static mimir_spill_block_t mint(mimir_spill_arena_t *a, uint32_t idx)
{
    mimir_spill_block_t b;
    b.index = idx;
    b.generation = (a->tag << SPILL_CTR_BITS) | a->slots[idx].counter;
    return b;
}

static int slot_evictable(const spill_slot_t *s)
{
    return s->live && s->pin_count == 0 && s->map_count == 0;
}

/* Shared alloc/demote failure path: callback at most once (CB-02),
 * exactly one retry (CB-05), honest final classification. Lock held.
 * Returns OK with *out_idx set, or the failure result. */
static mimir_spill_result_t alloc_with_callback(mimir_spill_arena_t *a,
                                                uint64_t owner_tag,
                                                uint32_t *out_idx)
{
    int r = try_alloc_locked(a, owner_tag, out_idx);
    if (r == 1) return MIMIR_SPILL_OK;
    if (r == -1) return MIMIR_SPILL_HOST_OOM;

    /* Wrap case: a free slot exists but its counter is exhausted. */
    int wrap = 0, have_free = 0;
    for (uint64_t i = 0; i < a->block_count; i++)
        if (!a->slots[i].live) {
            have_free = 1;
            if (a->slots[i].counter >= SPILL_CTR_MAX) wrap = 1;
        }
    if (wrap && have_free && a->charged + a->block_bytes <= a->cap_bytes)
        return MIMIR_SPILL_INVALID; /* U-KVS-07 default */

    /* Collect evictable handles, oldest first (FR-4 order). */
    uint64_t evictable_n = 0;
    for (uint64_t i = 0; i < a->block_count; i++)
        if (slot_evictable(&a->slots[i])) evictable_n++;

    if (a->cb_fn && evictable_n > 0) {
        mimir_spill_block_t *list = malloc(evictable_n * sizeof *list);
        if (list) {
            /* insertion order by recency ascending */
            uint64_t filled = 0;
            uint64_t last = 0;
            while (filled < evictable_n) {
                uint64_t best = UINT64_MAX;
                uint32_t best_i = 0;
                for (uint64_t i = 0; i < a->block_count; i++) {
                    const spill_slot_t *s = &a->slots[i];
                    if (slot_evictable(s) && s->recency > last &&
                        s->recency < best) {
                        best = s->recency;
                        best_i = (uint32_t)i;
                    }
                }
                if (best == UINT64_MAX) break;
                list[filled++] = mint(a, best_i);
                last = best;
            }
            uint64_t shortfall =
                (a->charged + a->block_bytes > a->cap_bytes)
                    ? (a->charged + a->block_bytes - a->cap_bytes)
                    : a->block_bytes;
            uint64_t freed_by_caller = 0;
            a->in_callback = 1;
            a->eviction_callbacks++;
            mimir_spill_result_t cbr = a->cb_fn(a->cb_ctx, a, shortfall,
                                                list, (size_t)filled,
                                                &freed_by_caller);
            a->in_callback = 0;
            free(list);
            if (cbr == MIMIR_SPILL_OK) {
                r = try_alloc_locked(a, owner_tag, out_idx);
                if (r == 1) return MIMIR_SPILL_OK;
                if (r == -1) return MIMIR_SPILL_HOST_OOM;
            }
        }
    }

    /* Final classification (W6 S3): live blocks exist and none is
     * evictable -> FULL_ALL_PINNED; otherwise OVER_CAP. */
    int any_evictable = 0;
    for (uint64_t i = 0; i < a->block_count; i++)
        if (slot_evictable(&a->slots[i])) any_evictable = 1;
    log_cap_fail(a, a->block_bytes);
    if (a->live_blocks > 0 && !any_evictable) {
        a->full_all_pinned_failures++;
        return MIMIR_SPILL_FULL_ALL_PINNED;
    }
    a->cap_failures++;
    return MIMIR_SPILL_OVER_CAP;
}

mimir_spill_result_t mimir_spill_arena_create(
    mimir_arena_t *parent, const mimir_spill_config_t *config,
    mimir_spill_arena_t **out_arena)
{
    if (!config || !out_arena) return MIMIR_SPILL_INVALID;
    if (parent == NULL) return MIMIR_SPILL_INVALID; /* U-KVS-02(a) */
    if (config->cap_bytes == 0) return MIMIR_SPILL_INVALID;
    if (config->block_bytes == 0 ||
        config->block_bytes % MIMIR_SPILL_BLOCK_ALIGNMENT != 0)
        return MIMIR_SPILL_INVALID;
    if (config->block_count == 0) return MIMIR_SPILL_INVALID;
    if (config->block_count > UINT64_MAX / config->block_bytes)
        return MIMIR_SPILL_INVALID;
    if (config->cap_bytes > config->block_count * config->block_bytes)
        return MIMIR_SPILL_INVALID;

    /* COMP-02: reserve the full cap against the parent, once. */
    mimir_arena_result_t pr = mimir_arena_try_charge(parent, config->cap_bytes);
    if (pr == MIMIR_ARENA_OVER_CAP) return MIMIR_SPILL_OVER_CAP;
    if (pr == MIMIR_ARENA_NO_MEMORY) return MIMIR_SPILL_HOST_OOM;
    if (pr != MIMIR_ARENA_OK) return MIMIR_SPILL_INVALID;

    mimir_spill_arena_t *a = calloc(1, sizeof *a);
    spill_slot_t *slots = NULL;
    if (a) slots = calloc((size_t)config->block_count, sizeof *slots);
    if (!a || !slots) {
        free(a);
        free(slots);
        (void)mimir_arena_release_charge(parent, config->cap_bytes);
        return MIMIR_SPILL_HOST_OOM;
    }
    a->parent = parent;
    a->block_bytes = config->block_bytes;
    a->block_count = config->block_count;
    a->cap_bytes = config->cap_bytes;
    a->reservation = config->cap_bytes;
    a->owner_tag_namespace = config->owner_tag_namespace;
    a->slots = slots;
    uint32_t tag = atomic_fetch_add(&g_next_tag, 1u) & SPILL_TAG_MAX;
    if (tag == 0) tag = atomic_fetch_add(&g_next_tag, 1u) & SPILL_TAG_MAX;
    a->tag = tag ? tag : 1;
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&a->lock, &attr);
    pthread_mutexattr_destroy(&attr);
    if (!registry_add(a)) {
        pthread_mutex_destroy(&a->lock);
        free(slots);
        free(a);
        (void)mimir_arena_release_charge(parent, config->cap_bytes);
        return MIMIR_SPILL_HOST_OOM;
    }
    *out_arena = a; /* CREATE-07: no block storage faulted in */
    return MIMIR_SPILL_OK;
}

mimir_spill_result_t mimir_spill_arena_destroy(mimir_spill_arena_t *a)
{
    mimir_spill_result_t r = arena_enter(a, 1);
    if (r != MIMIR_SPILL_OK) return r;
    if (a->in_callback) {
        pthread_mutex_unlock(&a->lock);
        return MIMIR_SPILL_INVALID;
    }
    if (a->live_blocks > 0) {
        pthread_mutex_unlock(&a->lock);
        return MIMIR_SPILL_BUSY; /* DESTROY-02 */
    }
    registry_remove(a);
    for (uint64_t i = 0; i < a->block_count; i++)
        if (a->slots[i].storage)
            (void)mimir_platform_map_release(a->slots[i].storage,
                                             a->slots[i].storage_len);
    (void)mimir_arena_release_charge(a->parent, a->cap_bytes);
    pthread_mutex_unlock(&a->lock);
    pthread_mutex_destroy(&a->lock);
    free(a->slots);
    free(a);
    return MIMIR_SPILL_OK;
}

mimir_spill_result_t mimir_spill_arena_set_cap(mimir_spill_arena_t *a,
                                               uint64_t new_cap)
{
    mimir_spill_result_t r = arena_enter(a, 0);
    if (r != MIMIR_SPILL_OK) return r;
    if (in_cb_forbidden(a)) {
        pthread_mutex_unlock(&a->lock);
        return MIMIR_SPILL_INVALID;
    }
    if (new_cap == 0 || new_cap > a->reservation) {
        pthread_mutex_unlock(&a->lock);
        return MIMIR_SPILL_INVALID; /* SETCAP-03 / COMP-04 ceiling */
    }
    if (new_cap < a->cap_bytes) {
        (void)mimir_arena_release_charge(a->parent, a->cap_bytes - new_cap);
        a->cap_bytes = new_cap;
    } else if (new_cap > a->cap_bytes) {
        mimir_arena_result_t pr =
            mimir_arena_try_charge(a->parent, new_cap - a->cap_bytes);
        if (pr == MIMIR_ARENA_OVER_CAP) {
            pthread_mutex_unlock(&a->lock);
            return MIMIR_SPILL_OVER_CAP; /* old cap stays in force */
        }
        if (pr == MIMIR_ARENA_NO_MEMORY) {
            pthread_mutex_unlock(&a->lock);
            return MIMIR_SPILL_HOST_OOM;
        }
        if (pr != MIMIR_ARENA_OK) {
            pthread_mutex_unlock(&a->lock);
            return MIMIR_SPILL_INVALID;
        }
        a->cap_bytes = new_cap;
    }
    pthread_mutex_unlock(&a->lock);
    return MIMIR_SPILL_OK;
}

mimir_spill_result_t mimir_spill_block_alloc(mimir_spill_arena_t *a,
                                             uint64_t owner_tag,
                                             mimir_spill_block_t *out_block)
{
    if (!out_block) return MIMIR_SPILL_INVALID;
    mimir_spill_result_t r = arena_enter(a, 0);
    if (r != MIMIR_SPILL_OK) return r;
    if (in_cb_forbidden(a)) {
        pthread_mutex_unlock(&a->lock);
        return MIMIR_SPILL_INVALID;
    }
    uint32_t idx = 0;
    r = alloc_with_callback(a, owner_tag, &idx);
    if (r == MIMIR_SPILL_OK) *out_block = mint(a, idx);
    pthread_mutex_unlock(&a->lock);
    return r;
}

mimir_spill_result_t mimir_spill_block_free(mimir_spill_arena_t *a,
                                            mimir_spill_block_t b)
{
    mimir_spill_result_t r = arena_enter(a, 0);
    if (r != MIMIR_SPILL_OK) return r;
    spill_slot_t *s = NULL;
    r = validate(a, b, &s);
    if (r == MIMIR_SPILL_OK) {
        if (s->pin_count > 0) r = MIMIR_SPILL_PINNED;
        else if (s->map_count > 0) r = MIMIR_SPILL_MAPPED;
        else slot_release_locked(a, s);
    }
    pthread_mutex_unlock(&a->lock);
    return r;
}

/* Find the entry for `owner` (NULL when absent). Lock held. */
static spill_pin_entry_t *pin_entry(spill_slot_t *s,
                                    mimir_spill_pin_owner_t owner)
{
    for (uint32_t i = 0; i < MIMIR_SPILL_MAX_PIN_OWNERS; i++)
        if (s->pin_owners[i].owner == owner) return &s->pin_owners[i];
    return NULL;
}

mimir_spill_result_t mimir_spill_block_pin(mimir_spill_arena_t *a,
                                           mimir_spill_block_t b,
                                           mimir_spill_pin_owner_t owner)
{
    mimir_spill_result_t r = arena_enter(a, 0);
    if (r != MIMIR_SPILL_OK) return r;
    if (in_cb_forbidden(a)) {
        pthread_mutex_unlock(&a->lock);
        return MIMIR_SPILL_INVALID;
    }
    spill_slot_t *s = NULL;
    r = validate(a, b, &s);
    if (r == MIMIR_SPILL_OK) {
        if (owner == MIMIR_SPILL_PIN_OWNER_NONE) {
            r = MIMIR_SPILL_INVALID; /* no anonymous pins */
        } else {
            spill_pin_entry_t *e = pin_entry(s, owner);
            if (!e) { /* first pin by this owner: needs a free entry */
                for (uint32_t i = 0; i < MIMIR_SPILL_MAX_PIN_OWNERS; i++)
                    if (s->pin_owners[i].owner ==
                        MIMIR_SPILL_PIN_OWNER_NONE) {
                        e = &s->pin_owners[i];
                        e->owner = owner;
                        e->count = 0;
                        break;
                    }
            }
            if (!e) r = MIMIR_SPILL_INVALID; /* owner table full */
            else if (e->count == UINT32_MAX || s->pin_count == UINT32_MAX)
                r = MIMIR_SPILL_INVALID;
            else { e->count++; s->pin_count++; }
        }
    }
    pthread_mutex_unlock(&a->lock);
    return r;
}

mimir_spill_result_t mimir_spill_block_unpin(mimir_spill_arena_t *a,
                                             mimir_spill_block_t b,
                                             mimir_spill_pin_owner_t owner)
{
    mimir_spill_result_t r = arena_enter(a, 0);
    if (r != MIMIR_SPILL_OK) return r;
    spill_slot_t *s = NULL;
    r = validate(a, b, &s);
    if (r == MIMIR_SPILL_OK) {
        /* FREEZE-E1-2.2: only the owner that took a pin may release
         * it. Any other owner (including the eviction callback
         * presenting its own token), OWNER_NONE, or an owner with
         * no pin on this block: INVALID, no count change. This also
         * subsumes PIN-03 (total count 0 => no owner entry). */
        spill_pin_entry_t *e =
            (owner == MIMIR_SPILL_PIN_OWNER_NONE) ? NULL
                                                  : pin_entry(s, owner);
        if (!e || e->count == 0) {
            r = MIMIR_SPILL_INVALID;
        } else {
            e->count--;
            s->pin_count--;
            if (e->count == 0) e->owner = MIMIR_SPILL_PIN_OWNER_NONE;
        }
    }
    pthread_mutex_unlock(&a->lock);
    return r;
}

mimir_spill_result_t mimir_spill_block_map(mimir_spill_arena_t *a,
                                           mimir_spill_block_t b,
                                           void **out_ptr, uint64_t *out_len)
{
    if (!out_ptr || !out_len) return MIMIR_SPILL_INVALID;
    mimir_spill_result_t r = arena_enter(a, 0);
    if (r != MIMIR_SPILL_OK) return r;
    if (in_cb_forbidden(a)) {
        pthread_mutex_unlock(&a->lock);
        return MIMIR_SPILL_INVALID;
    }
    spill_slot_t *s = NULL;
    r = validate(a, b, &s);
    if (r == MIMIR_SPILL_OK) {
        s->map_count++;
        *out_ptr = s->storage;
        *out_len = a->block_bytes;
    }
    pthread_mutex_unlock(&a->lock);
    return r;
}

mimir_spill_result_t mimir_spill_block_unmap(mimir_spill_arena_t *a,
                                             mimir_spill_block_t b)
{
    mimir_spill_result_t r = arena_enter(a, 0);
    if (r != MIMIR_SPILL_OK) return r;
    if (in_cb_forbidden(a)) {
        pthread_mutex_unlock(&a->lock);
        return MIMIR_SPILL_INVALID;
    }
    spill_slot_t *s = NULL;
    r = validate(a, b, &s);
    if (r == MIMIR_SPILL_OK) {
        if (s->map_count == 0) r = MIMIR_SPILL_INVALID; /* MAP-03 */
        else s->map_count--;
    }
    pthread_mutex_unlock(&a->lock);
    return r;
}

mimir_spill_result_t mimir_spill_block_write(mimir_spill_arena_t *a,
                                             mimir_spill_block_t b,
                                             uint64_t offset, const void *src,
                                             uint64_t len)
{
    mimir_spill_result_t r = arena_enter(a, 0);
    if (r != MIMIR_SPILL_OK) return r;
    if (in_cb_forbidden(a)) {
        pthread_mutex_unlock(&a->lock);
        return MIMIR_SPILL_INVALID;
    }
    spill_slot_t *s = NULL;
    r = validate(a, b, &s);
    if (r == MIMIR_SPILL_OK) {
        if (len > 0 && src == NULL) r = MIMIR_SPILL_INVALID;
        else if (offset > a->block_bytes || len > a->block_bytes - offset)
            r = MIMIR_SPILL_INVALID; /* COPY-02, all-or-nothing */
        else {
            if (len > 0) {
                s->map_count++; /* FREEZE-E1-2.1 copy protection */
                memcpy((char *)s->storage + offset, src, (size_t)len);
                s->map_count--;
                if (offset + len > s->written) s->written = offset + len;
            }
        }
    }
    pthread_mutex_unlock(&a->lock);
    return r;
}

mimir_spill_result_t mimir_spill_block_read(mimir_spill_arena_t *a,
                                            mimir_spill_block_t b,
                                            uint64_t offset, void *dst,
                                            uint64_t len)
{
    mimir_spill_result_t r = arena_enter(a, 0);
    if (r != MIMIR_SPILL_OK) return r;
    if (in_cb_forbidden(a)) {
        pthread_mutex_unlock(&a->lock);
        return MIMIR_SPILL_INVALID;
    }
    spill_slot_t *s = NULL;
    r = validate(a, b, &s);
    if (r == MIMIR_SPILL_OK) {
        if (len > 0 && dst == NULL) r = MIMIR_SPILL_INVALID;
        else if (offset > a->block_bytes || len > a->block_bytes - offset)
            r = MIMIR_SPILL_INVALID;
        else if (len > 0) {
            s->map_count++; /* FREEZE-E1-2.1 copy protection */
            memcpy(dst, (const char *)s->storage + offset, (size_t)len);
            s->map_count--;
        }
    }
    pthread_mutex_unlock(&a->lock);
    return r;
}

mimir_spill_result_t mimir_spill_demote(mimir_spill_arena_t *a,
                                        uint64_t owner_tag, const void *src,
                                        uint64_t len,
                                        mimir_spill_block_t *out_block)
{
    if (!out_block) return MIMIR_SPILL_INVALID;
    if (len > 0 && src == NULL) return MIMIR_SPILL_INVALID;
    mimir_spill_result_t r = arena_enter(a, 0);
    if (r != MIMIR_SPILL_OK) return r;
    if (in_cb_forbidden(a)) {
        pthread_mutex_unlock(&a->lock);
        return MIMIR_SPILL_INVALID;
    }
    if (len > a->block_bytes) { /* DEMOTE-03: before any allocation */
        pthread_mutex_unlock(&a->lock);
        return MIMIR_SPILL_INVALID;
    }
    uint32_t idx = 0;
    r = alloc_with_callback(a, owner_tag, &idx); /* DEMOTE-02 atomic */
    if (r == MIMIR_SPILL_OK) {
        spill_slot_t *s = &a->slots[idx];
        if (len > 0) memcpy(s->storage, src, (size_t)len);
        s->written = len;
        a->demote_count++;
        a->demote_bytes += len;
        *out_block = mint(a, idx);
    }
    pthread_mutex_unlock(&a->lock);
    return r;
}

mimir_spill_result_t mimir_spill_promote(mimir_spill_arena_t *a,
                                         mimir_spill_block_t b, void *dst,
                                         uint64_t dst_capacity,
                                         uint64_t *out_len)
{
    if (!out_len) return MIMIR_SPILL_INVALID;
    mimir_spill_result_t r = arena_enter(a, 0);
    if (r != MIMIR_SPILL_OK) return r;
    if (in_cb_forbidden(a)) {
        pthread_mutex_unlock(&a->lock);
        return MIMIR_SPILL_INVALID;
    }
    spill_slot_t *s = NULL;
    r = validate(a, b, &s);
    if (r == MIMIR_SPILL_OK) {
        /* FR-2: promote copies the arena-tracked written length; a
         * never-written block promotes its full block_bytes. */
        uint64_t want = s->written ? s->written : a->block_bytes;
        if (dst == NULL || dst_capacity < want) {
            r = MIMIR_SPILL_INVALID; /* PROMOTE-03 */
        } else {
            s->map_count++; /* FREEZE-E1-2.1 copy protection */
            memcpy(dst, s->storage, (size_t)want);
            s->map_count--;
            s->recency = ++a->seq; /* PROMOTE-01: re-access */
            a->promote_count++;
            a->promote_bytes += want;
            *out_len = want; /* block stays live: promote is a read */
        }
    }
    pthread_mutex_unlock(&a->lock);
    return r;
}

mimir_spill_result_t mimir_spill_block_touch(mimir_spill_arena_t *a,
                                             mimir_spill_block_t b)
{
    mimir_spill_result_t r = arena_enter(a, 0);
    if (r != MIMIR_SPILL_OK) return r;
    if (in_cb_forbidden(a)) {
        pthread_mutex_unlock(&a->lock);
        return MIMIR_SPILL_INVALID;
    }
    spill_slot_t *s = NULL;
    r = validate(a, b, &s);
    if (r == MIMIR_SPILL_OK) s->recency = ++a->seq;
    pthread_mutex_unlock(&a->lock);
    return r;
}

mimir_spill_result_t mimir_spill_block_advise(mimir_spill_arena_t *a,
                                              mimir_spill_block_t b,
                                              mimir_spill_hint_t hint)
{
    mimir_spill_result_t r = arena_enter(a, 0);
    if (r != MIMIR_SPILL_OK) return r;
    if (in_cb_forbidden(a)) {
        pthread_mutex_unlock(&a->lock);
        return MIMIR_SPILL_INVALID;
    }
    if (hint < MIMIR_SPILL_HINT_NONE || hint > MIMIR_SPILL_HINT_EVICT_FIRST) {
        pthread_mutex_unlock(&a->lock);
        return MIMIR_SPILL_INVALID;
    }
    spill_slot_t *s = NULL;
    r = validate(a, b, &s);
    if (r == MIMIR_SPILL_OK) s->hint = hint;
    pthread_mutex_unlock(&a->lock);
    return r;
}

mimir_spill_result_t mimir_spill_evict_oldest(mimir_spill_arena_t *a,
                                              uint64_t bytes_target,
                                              uint64_t *out_freed_bytes,
                                              uint64_t *out_freed_blocks)
{
    if (!out_freed_bytes || !out_freed_blocks) return MIMIR_SPILL_INVALID;
    mimir_spill_result_t r = arena_enter(a, 0);
    if (r != MIMIR_SPILL_OK) return r;
    if (in_cb_forbidden(a)) {
        pthread_mutex_unlock(&a->lock);
        return MIMIR_SPILL_INVALID;
    }
    uint64_t freed_b = 0, freed_n = 0;
    if (bytes_target > 0) {
        /* EVICT-01: EVICT_FIRST class first (oldest first inside
         * each class), then unhinted oldest-first; pinned/mapped
         * are always skipped (EVICT-03). Shortfall is success. */
        for (int cls = 0; cls < 2 && freed_b < bytes_target; cls++) {
            for (;;) {
                spill_slot_t *best = NULL;
                for (uint64_t i = 0; i < a->block_count; i++) {
                    spill_slot_t *s = &a->slots[i];
                    if (!slot_evictable(s)) continue;
                    int is_first = (s->hint == MIMIR_SPILL_HINT_EVICT_FIRST);
                    if ((cls == 0) != is_first) continue;
                    if (!best || s->recency < best->recency) best = s;
                }
                if (!best || freed_b >= bytes_target) break;
                slot_release_locked(a, best);
                freed_b += a->block_bytes;
                freed_n++;
                a->evicted_blocks++;
                a->evicted_bytes += a->block_bytes;
            }
        }
        if (freed_b > 0)
            fprintf(stderr,
                    "event=mimir_spill_evict arena=%p freed_bytes=%llu "
                    "freed_blocks=%llu target=%llu\n",
                    (void *)a, (unsigned long long)freed_b,
                    (unsigned long long)freed_n,
                    (unsigned long long)bytes_target);
    }
    *out_freed_bytes = freed_b;
    *out_freed_blocks = freed_n;
    pthread_mutex_unlock(&a->lock);
    return MIMIR_SPILL_OK;
}

mimir_spill_result_t mimir_spill_set_eviction_callback(
    mimir_spill_arena_t *a, mimir_spill_evict_fn fn, void *ctx)
{
    mimir_spill_result_t r = arena_enter(a, 0);
    if (r != MIMIR_SPILL_OK) return r;
    if (in_cb_forbidden(a)) {
        pthread_mutex_unlock(&a->lock);
        return MIMIR_SPILL_INVALID;
    }
    a->cb_fn = fn;
    a->cb_ctx = ctx;
    pthread_mutex_unlock(&a->lock);
    return MIMIR_SPILL_OK;
}

mimir_spill_result_t mimir_spill_stats(mimir_spill_arena_t *a,
                                       mimir_spill_stats_t *out)
{
    if (!out) return MIMIR_SPILL_INVALID;
    mimir_spill_result_t r = arena_enter(a, 0);
    if (r != MIMIR_SPILL_OK) return r;
    /* STATS-01: one snapshot under the lock, no allocation. */
    uint64_t pinned_b = 0, pinned_n = 0, mapped_n = 0;
    for (uint64_t i = 0; i < a->block_count; i++) {
        const spill_slot_t *s = &a->slots[i];
        if (!s->live) continue;
        if (s->pin_count > 0) { pinned_n++; pinned_b += a->block_bytes; }
        if (s->map_count > 0) mapped_n++;
    }
    out->cap_bytes = a->cap_bytes;
    out->charged_bytes = a->charged;
    out->peak_charged_bytes = a->peak_charged;
    out->live_blocks = a->live_blocks;
    out->pinned_blocks = pinned_n;
    out->pinned_bytes = pinned_b;
    out->mapped_blocks = mapped_n;
    out->cap_failures = a->cap_failures;
    out->full_all_pinned_failures = a->full_all_pinned_failures;
    out->eviction_callbacks = a->eviction_callbacks;
    out->evicted_blocks = a->evicted_blocks;
    out->evicted_bytes = a->evicted_bytes;
    out->demote_count = a->demote_count;
    out->demote_bytes = a->demote_bytes;
    out->promote_count = a->promote_count;
    out->promote_bytes = a->promote_bytes;
    pthread_mutex_unlock(&a->lock);
    return MIMIR_SPILL_OK;
}

mimir_spill_result_t mimir_spill_block_info(mimir_spill_arena_t *a,
                                            mimir_spill_block_t b,
                                            mimir_spill_block_info_t *out)
{
    if (!out) return MIMIR_SPILL_INVALID;
    mimir_spill_result_t r = arena_enter(a, 0);
    if (r != MIMIR_SPILL_OK) return r;
    spill_slot_t *s = NULL;
    r = validate(a, b, &s);
    if (r == MIMIR_SPILL_OK) {
        out->live = 1;
        out->pin_count = s->pin_count;
        out->map_count = s->map_count;
        out->reserved = 0;
        out->owner_tag = s->owner_tag;
        out->hint = s->hint;
        out->recency = s->recency;
        out->written_bytes = s->written;
        uint32_t owners = 0;
        for (uint32_t i = 0; i < MIMIR_SPILL_MAX_PIN_OWNERS; i++)
            if (s->pin_owners[i].owner != MIMIR_SPILL_PIN_OWNER_NONE)
                owners++;
        out->pin_owner_count = owners;
        out->reserved2 = 0;
    }
    pthread_mutex_unlock(&a->lock);
    return r;
}
