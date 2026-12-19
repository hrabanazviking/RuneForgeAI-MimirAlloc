/* test_ma4_kvspill_w11.c -- W11 contract battery for the KV
 * host-spill arena (W6 rows; W11_KVSPILL_IMPL.md S4.5).
 *
 * Build (standalone; Makefile untouched in W11's slice):
 *   cc -std=c11 -Wall -Wextra -Werror -pthread -Iinclude -Isrc \
 *      -O2 -o /tmp/test_ma4_kvspill_w11 \
 *      src/spill/mimir_spill.c src/platform/mimir_platform.c \
 *      src/core/mimir_arena.c src/core/mimir_core.c \
 *      tests/core/test_ma4_kvspill_w11.c
 * [WAITING-W9] CLOSED by MA10-R5 (Wave 3 E4): the parent is W9's
 * real arena (include/mimir_arena.h + src/core/mimir_arena.c);
 * the test-only stub (tests/core/mimir_arena.h +
 * mimir_arena_stub.c) is deleted. Battery re-verified against the
 * real parent in this wave.
 * W13 invariants carried in (FR-5): pinned-oldest survives eviction,
 * over-cap fails whole with charge unchanged, peak monotonic.
 */
#include "mimir_spill.h"
#include "mimir_arena.h" /* W9 real parent surface (include/) */

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks = 0, g_failures = 0;
#define CHECK(cond) do { g_checks++; if (!(cond)) { g_failures++; \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

#define BB (2ull * 1024 * 1024) /* one 2 MiB block */

/* E4-AMEND pin owners (FREEZE-E1-2.2): distinct opaque tokens. */
#define OWNER_MAIN ((mimir_spill_pin_owner_t)0x4d41494eull)
#define OWNER_A    ((mimir_spill_pin_owner_t)0xA11CE001ull)
#define OWNER_B    ((mimir_spill_pin_owner_t)0xB0B002ull)
#define OWNER_CB   ((mimir_spill_pin_owner_t)0xCB003ull)

static mimir_arena_t *mk_parent(uint64_t cap)
{
    mimir_arena_t *p = NULL;
    if (mimir_arena_create(cap, &p) != MIMIR_ARENA_OK) return NULL;
    return p;
}

static mimir_spill_arena_t *mk_spill(mimir_arena_t *p, uint64_t blocks,
                                     uint64_t cap)
{
    mimir_spill_config_t cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.block_bytes = BB;
    cfg.block_count = blocks;
    cfg.cap_bytes = cap;
    mimir_spill_arena_t *a = NULL;
    if (mimir_spill_arena_create(p, &cfg, &a) != MIMIR_SPILL_OK) return NULL;
    return a;
}

static void test_create_validation(void)
{
    mimir_arena_t *p = mk_parent(64 * BB);
    CHECK(p != NULL);
    mimir_spill_arena_t *a = (mimir_spill_arena_t *)(uintptr_t)0x1;
    mimir_spill_config_t cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.block_bytes = BB; cfg.block_count = 4; cfg.cap_bytes = 0;
    CHECK(mimir_spill_arena_create(p, &cfg, &a) == MIMIR_SPILL_INVALID);
    CHECK(a == (mimir_spill_arena_t *)(uintptr_t)0x1); /* FAIL-01 */
    cfg.cap_bytes = 4 * BB; cfg.block_bytes = 0;
    CHECK(mimir_spill_arena_create(p, &cfg, &a) == MIMIR_SPILL_INVALID);
    cfg.block_bytes = BB + 4096; /* not a 2 MiB multiple */
    CHECK(mimir_spill_arena_create(p, &cfg, &a) == MIMIR_SPILL_INVALID);
    cfg.block_bytes = BB; cfg.block_count = 0;
    CHECK(mimir_spill_arena_create(p, &cfg, &a) == MIMIR_SPILL_INVALID);
    cfg.block_count = 4; cfg.cap_bytes = 5 * BB; /* cap > capacity */
    CHECK(mimir_spill_arena_create(p, &cfg, &a) == MIMIR_SPILL_INVALID);
    cfg.cap_bytes = 4 * BB;
    CHECK(mimir_spill_arena_create(NULL, &cfg, &a) == MIMIR_SPILL_INVALID);
    /* parent over-cap: parent cap smaller than the reservation */
    mimir_arena_t *small = mk_parent(2 * BB);
    CHECK(small != NULL);
    CHECK(mimir_spill_arena_create(small, &cfg, &a) == MIMIR_SPILL_OVER_CAP);
    CHECK(a == (mimir_spill_arena_t *)(uintptr_t)0x1);
    /* reservation charged once, released at destroy (COMP-02/03) */
    mimir_spill_arena_t *s = mk_spill(p, 4, 4 * BB);
    CHECK(s != NULL);
    mimir_arena_stats_t ps;
    CHECK(mimir_arena_stats(p, &ps) == MIMIR_ARENA_OK);
    CHECK(ps.charged_bytes == 4 * BB);
    CHECK(mimir_spill_arena_destroy(s) == MIMIR_SPILL_OK);
    CHECK(mimir_arena_stats(p, &ps) == MIMIR_ARENA_OK);
    CHECK(ps.charged_bytes == 0);
    /* double destroy is a defined NOT_FOUND (DESTROY-03) */
    CHECK(mimir_spill_arena_destroy(s) == MIMIR_SPILL_NOT_FOUND);
    CHECK(mimir_arena_destroy(small) == MIMIR_ARENA_OK);
    CHECK(mimir_arena_destroy(p) == MIMIR_ARENA_OK);
}

static void test_alloc_free_stats(void)
{
    mimir_arena_t *p = mk_parent(64 * BB);
    mimir_spill_arena_t *a = mk_spill(p, 4, 4 * BB);
    CHECK(a != NULL);
    mimir_spill_block_t b1, b2;
    CHECK(mimir_spill_block_alloc(a, 7, &b1) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_alloc(a, 8, &b2) == MIMIR_SPILL_OK);
    mimir_spill_stats_t st;
    CHECK(mimir_spill_stats(a, &st) == MIMIR_SPILL_OK);
    CHECK(st.charged_bytes == st.live_blocks * BB && st.live_blocks == 2);
    CHECK(st.pinned_bytes <= st.charged_bytes);
    uint64_t peak = st.peak_charged_bytes;
    CHECK(mimir_spill_block_free(a, b1) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_free(a, b1) == MIMIR_SPILL_NOT_FOUND); /* double */
    CHECK(mimir_spill_stats(a, &st) == MIMIR_SPILL_OK);
    CHECK(st.charged_bytes == BB && st.peak_charged_bytes == peak); /* W13 */
    /* stale handle after slot reuse (HANDLE-04) */
    mimir_spill_block_t b3;
    CHECK(mimir_spill_block_alloc(a, 9, &b3) == MIMIR_SPILL_OK);
    CHECK(b3.index == b1.index && b3.generation != b1.generation);
    CHECK(mimir_spill_block_free(a, b1) == MIMIR_SPILL_NOT_FOUND);
    /* INVALID handle */
    CHECK(mimir_spill_block_free(a, MIMIR_SPILL_BLOCK_INVALID)
          == MIMIR_SPILL_INVALID);
    CHECK(mimir_spill_block_free(a, b2) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_free(a, b3) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_arena_destroy(a) == MIMIR_SPILL_OK);
    CHECK(mimir_arena_destroy(p) == MIMIR_ARENA_OK);
}

static void test_wrong_arena(void)
{
    mimir_arena_t *p = mk_parent(64 * BB);
    mimir_spill_arena_t *a = mk_spill(p, 2, 2 * BB);
    mimir_spill_arena_t *b = mk_spill(p, 2, 2 * BB);
    CHECK(a != NULL && b != NULL && a != b);
    mimir_spill_block_t ha, hb;
    CHECK(mimir_spill_block_alloc(a, 1, &ha) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_alloc(b, 1, &hb) == MIMIR_SPILL_OK);
    /* 12-bit tags differ, so cross-arena use is deterministic */
    CHECK(mimir_spill_block_free(b, ha) == MIMIR_SPILL_WRONG_ARENA);
    CHECK(mimir_spill_block_free(a, hb) == MIMIR_SPILL_WRONG_ARENA);
    CHECK(mimir_spill_block_free(a, ha) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_free(b, hb) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_arena_destroy(a) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_arena_destroy(b) == MIMIR_SPILL_OK);
    CHECK(mimir_arena_destroy(p) == MIMIR_ARENA_OK);
}

static void test_over_cap_fail01(void)
{
    mimir_arena_t *p = mk_parent(64 * BB);
    mimir_spill_arena_t *a = mk_spill(p, 2, 2 * BB);
    mimir_spill_block_t b1, b2, b3;
    CHECK(mimir_spill_block_alloc(a, 1, &b1) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_alloc(a, 1, &b2) == MIMIR_SPILL_OK);
    mimir_spill_stats_t before, after;
    CHECK(mimir_spill_stats(a, &before) == MIMIR_SPILL_OK);
    b3.index = 4242; b3.generation = 4242;
    CHECK(mimir_spill_block_alloc(a, 1, &b3) == MIMIR_SPILL_OVER_CAP);
    CHECK(b3.index == 4242 && b3.generation == 4242); /* out untouched */
    CHECK(mimir_spill_stats(a, &after) == MIMIR_SPILL_OK);
    CHECK(after.charged_bytes == before.charged_bytes);
    CHECK(after.live_blocks == before.live_blocks);
    CHECK(after.cap_failures == before.cap_failures + 1); /* own counter */
    CHECK(after.full_all_pinned_failures == before.full_all_pinned_failures);
    CHECK(mimir_spill_block_free(a, b1) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_free(a, b2) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_arena_destroy(a) == MIMIR_SPILL_OK);
    CHECK(mimir_arena_destroy(p) == MIMIR_ARENA_OK);
}

static void test_all_pinned(void)
{
    mimir_arena_t *p = mk_parent(64 * BB);
    mimir_spill_arena_t *a = mk_spill(p, 2, 2 * BB);
    mimir_spill_block_t b1, b2, b3;
    CHECK(mimir_spill_block_alloc(a, 1, &b1) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_alloc(a, 1, &b2) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_pin(a, b1, OWNER_MAIN) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_pin(a, b2, OWNER_MAIN) == MIMIR_SPILL_OK);
    mimir_spill_result_t r = mimir_spill_block_alloc(a, 1, &b3);
    CHECK(r == MIMIR_SPILL_FULL_ALL_PINNED); /* != OVER_CAP */
    mimir_spill_stats_t st;
    CHECK(mimir_spill_stats(a, &st) == MIMIR_SPILL_OK);
    CHECK(st.full_all_pinned_failures == 1 && st.cap_failures == 0);
    CHECK(st.pinned_blocks == 2 && st.pinned_bytes == 2 * BB);
    /* free of pinned refused; unpin underflow defined */
    CHECK(mimir_spill_block_free(a, b1) == MIMIR_SPILL_PINNED);
    CHECK(mimir_spill_block_unpin(a, b1, OWNER_MAIN) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_unpin(a, b1, OWNER_MAIN) == MIMIR_SPILL_INVALID);
    /* counted pins: pin twice, unpin once -> still pinned */
    CHECK(mimir_spill_block_pin(a, b2, OWNER_MAIN) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_unpin(a, b2, OWNER_MAIN) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_free(a, b2) == MIMIR_SPILL_PINNED);
    CHECK(mimir_spill_block_unpin(a, b2, OWNER_MAIN) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_free(a, b1) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_free(a, b2) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_arena_destroy(a) == MIMIR_SPILL_OK);
    CHECK(mimir_arena_destroy(p) == MIMIR_ARENA_OK);
}

static void test_map_copy(void)
{
    mimir_arena_t *p = mk_parent(64 * BB);
    mimir_spill_arena_t *a = mk_spill(p, 2, 2 * BB);
    mimir_spill_block_t b;
    CHECK(mimir_spill_block_alloc(a, 5, &b) == MIMIR_SPILL_OK);
    void *ptr = NULL;
    uint64_t len = 0;
    CHECK(mimir_spill_block_map(a, b, &ptr, &len) == MIMIR_SPILL_OK);
    CHECK(ptr != NULL && len == BB);
    CHECK((uintptr_t)ptr % BB == 0); /* MAP-01: 2 MiB aligned */
    void *ptr2 = NULL;
    uint64_t len2 = 0;
    CHECK(mimir_spill_block_map(a, b, &ptr2, &len2) == MIMIR_SPILL_OK);
    CHECK(ptr2 == ptr); /* MAP-05 same base */
    CHECK(mimir_spill_block_free(a, b) == MIMIR_SPILL_MAPPED);
    CHECK(mimir_spill_block_unmap(a, b) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_unmap(a, b) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_unmap(a, b) == MIMIR_SPILL_INVALID); /* underflow */
    /* copy path: all-or-nothing, zero-len, NULL */
    static const char msg[] = "kv-spill";
    CHECK(mimir_spill_block_write(a, b, 16, msg, sizeof msg) == MIMIR_SPILL_OK);
    char buf[32];
    memset(buf, 0, sizeof buf);
    CHECK(mimir_spill_block_read(a, b, 16, buf, sizeof msg) == MIMIR_SPILL_OK);
    CHECK(memcmp(buf, msg, sizeof msg) == 0);
    CHECK(mimir_spill_block_write(a, b, BB - 2, msg, 4) == MIMIR_SPILL_INVALID);
    CHECK(mimir_spill_block_write(a, b, 0, NULL, 3) == MIMIR_SPILL_INVALID);
    CHECK(mimir_spill_block_write(a, b, BB, NULL, 0) == MIMIR_SPILL_OK);
    mimir_spill_block_info_t info;
    CHECK(mimir_spill_block_info(a, b, &info) == MIMIR_SPILL_OK);
    CHECK(info.live == 1 && info.owner_tag == 5);
    CHECK(info.written_bytes == 16 + sizeof msg); /* FR-2 tracking */
    CHECK(mimir_spill_block_free(a, b) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_arena_destroy(a) == MIMIR_SPILL_OK);
    CHECK(mimir_arena_destroy(p) == MIMIR_ARENA_OK);
}

static void test_demote_promote(void)
{
    mimir_arena_t *p = mk_parent(64 * BB);
    mimir_spill_arena_t *a = mk_spill(p, 2, 2 * BB);
    static char src[4096], dst[4096];
    for (size_t i = 0; i < sizeof src; i++) src[i] = (char)(i * 31 + 7);
    mimir_spill_block_t b;
    CHECK(mimir_spill_demote(a, 42, src, sizeof src, &b) == MIMIR_SPILL_OK);
    uint64_t out_len = 0;
    memset(dst, 0, sizeof dst);
    CHECK(mimir_spill_promote(a, b, dst, sizeof dst, &out_len)
          == MIMIR_SPILL_OK);
    CHECK(out_len == sizeof src);
    CHECK(memcmp(dst, src, sizeof src) == 0);
    /* promote is a read: block still live (PROMOTE-01/04) */
    mimir_spill_stats_t st;
    CHECK(mimir_spill_stats(a, &st) == MIMIR_SPILL_OK);
    CHECK(st.live_blocks == 1 && st.demote_count == 1
          && st.promote_count == 1 && st.promote_bytes == sizeof src);
    /* promote into too-small dst fails whole (PROMOTE-03) */
    CHECK(mimir_spill_promote(a, b, dst, 100, &out_len) == MIMIR_SPILL_INVALID);
    /* demote too-long fails before allocation (DEMOTE-03) */
    mimir_spill_block_t bx;
    CHECK(mimir_spill_demote(a, 1, src, BB + 1, &bx) == MIMIR_SPILL_INVALID);
    /* demote atomicity on failure (DEMOTE-02): fill arena, demote */
    mimir_spill_block_t b2;
    CHECK(mimir_spill_block_alloc(a, 1, &b2) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_stats(a, &st) == MIMIR_SPILL_OK);
    uint64_t charged0 = st.charged_bytes;
    CHECK(mimir_spill_demote(a, 1, src, 128, &bx) == MIMIR_SPILL_OVER_CAP);
    CHECK(mimir_spill_stats(a, &st) == MIMIR_SPILL_OK);
    CHECK(st.charged_bytes == charged0 && st.demote_count == 1);
    CHECK(mimir_spill_block_free(a, b) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_free(a, b2) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_arena_destroy(a) == MIMIR_SPILL_OK);
    CHECK(mimir_arena_destroy(p) == MIMIR_ARENA_OK);
}

/* Callback: frees the evictable block it is handed, declines alloc
 * re-entry, and reports freed bytes. */
typedef struct { int calls; uint64_t seen_evictable; int reentry_bad; }
    cb_state_t;
static mimir_spill_result_t cb_free_first(void *vctx,
    mimir_spill_arena_t *arena, uint64_t bytes_needed,
    const mimir_spill_block_t *evictable, size_t evictable_count,
    uint64_t *out_freed)
{
    cb_state_t *st = vctx;
    st->calls++;
    st->seen_evictable = evictable_count;
    (void)bytes_needed;
    mimir_spill_block_t dummy;
    if (mimir_spill_block_alloc(arena, 99, &dummy) != MIMIR_SPILL_INVALID)
        st->reentry_bad = 1; /* forbidden re-entry must be INVALID */
    *out_freed = 0;
    if (evictable_count > 0 &&
        mimir_spill_block_free(arena, evictable[0]) == MIMIR_SPILL_OK)
        *out_freed = BB;
    return MIMIR_SPILL_OK;
}

static void test_callback(void)
{
    mimir_arena_t *p = mk_parent(64 * BB);
    mimir_spill_arena_t *a = mk_spill(p, 2, 2 * BB);
    cb_state_t cst;
    memset(&cst, 0, sizeof cst);
    CHECK(mimir_spill_set_eviction_callback(a, cb_free_first, &cst)
          == MIMIR_SPILL_OK);
    mimir_spill_block_t b1, b2, b3;
    CHECK(mimir_spill_block_alloc(a, 1, &b1) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_alloc(a, 1, &b2) == MIMIR_SPILL_OK);
    /* third alloc: callback fires once, frees b1 (oldest), retry OK */
    CHECK(mimir_spill_block_alloc(a, 1, &b3) == MIMIR_SPILL_OK);
    CHECK(cst.calls == 1 && cst.seen_evictable == 2 && !cst.reentry_bad);
    CHECK(mimir_spill_block_free(a, b1) == MIMIR_SPILL_NOT_FOUND);
    mimir_spill_stats_t st;
    CHECK(mimir_spill_stats(a, &st) == MIMIR_SPILL_OK);
    CHECK(st.eviction_callbacks == 1 && st.live_blocks == 2);
    /* all pinned: callback must NOT fire (CB-02) */
    CHECK(mimir_spill_block_pin(a, b2, OWNER_MAIN) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_pin(a, b3, OWNER_MAIN) == MIMIR_SPILL_OK);
    mimir_spill_block_t b4;
    CHECK(mimir_spill_block_alloc(a, 1, &b4) == MIMIR_SPILL_FULL_ALL_PINNED);
    CHECK(cst.calls == 1);
    CHECK(mimir_spill_block_unpin(a, b2, OWNER_MAIN) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_unpin(a, b3, OWNER_MAIN) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_free(a, b2) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_free(a, b3) == MIMIR_SPILL_OK);
    /* unregister: failure is immediate, no callback */
    CHECK(mimir_spill_set_eviction_callback(a, NULL, NULL) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_arena_destroy(a) == MIMIR_SPILL_OK);
    CHECK(mimir_arena_destroy(p) == MIMIR_ARENA_OK);
}

static void test_evict(void)
{
    mimir_arena_t *p = mk_parent(64 * BB);
    mimir_spill_arena_t *a = mk_spill(p, 5, 5 * BB);
    mimir_spill_block_t b[5];
    for (int i = 0; i < 5; i++)
        CHECK(mimir_spill_block_alloc(a, (uint64_t)i, &b[i]) == MIMIR_SPILL_OK);
    /* pin the OLDEST: it must survive eviction (W13 invariant) */
    CHECK(mimir_spill_block_pin(a, b[0], OWNER_MAIN) == MIMIR_SPILL_OK);
    uint64_t fb = 99, fn = 99;
    CHECK(mimir_spill_evict_oldest(a, 0, &fb, &fn) == MIMIR_SPILL_OK);
    CHECK(fb == 0 && fn == 0); /* EVICT-02 no-op */
    CHECK(mimir_spill_evict_oldest(a, 2 * BB, &fb, &fn) == MIMIR_SPILL_OK);
    CHECK(fb == 2 * BB && fn == 2); /* b1, b2: oldest unpinned */
    CHECK(mimir_spill_block_free(a, b[1]) == MIMIR_SPILL_NOT_FOUND);
    CHECK(mimir_spill_block_free(a, b[2]) == MIMIR_SPILL_NOT_FOUND);
    /* EVICT_FIRST hint jumps the queue */
    CHECK(mimir_spill_block_advise(a, b[4], MIMIR_SPILL_HINT_EVICT_FIRST)
          == MIMIR_SPILL_OK);
    CHECK(mimir_spill_evict_oldest(a, BB, &fb, &fn) == MIMIR_SPILL_OK);
    CHECK(fn == 1);
    CHECK(mimir_spill_block_free(a, b[4]) == MIMIR_SPILL_NOT_FOUND);
    /* shortfall is success with the exact number (EVICT-01/03):
     * only b3 remains evictable; b0 is pinned */
    CHECK(mimir_spill_evict_oldest(a, 10 * BB, &fb, &fn) == MIMIR_SPILL_OK);
    CHECK(fb == BB && fn == 1);
    mimir_spill_stats_t st;
    CHECK(mimir_spill_stats(a, &st) == MIMIR_SPILL_OK);
    CHECK(st.evicted_blocks == 4 && st.evicted_bytes == 4 * BB);
    CHECK(st.live_blocks == 1);
    CHECK(mimir_spill_block_unpin(a, b[0], OWNER_MAIN) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_free(a, b[0]) == MIMIR_SPILL_OK);
    /* touch makes a block newest */
    mimir_spill_block_t t1, t2;
    CHECK(mimir_spill_block_alloc(a, 1, &t1) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_alloc(a, 1, &t2) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_touch(a, t1) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_evict_oldest(a, BB, &fb, &fn) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_free(a, t2) == MIMIR_SPILL_NOT_FOUND); /* evicted */
    CHECK(mimir_spill_block_free(a, t1) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_arena_destroy(a) == MIMIR_SPILL_OK);
    CHECK(mimir_arena_destroy(p) == MIMIR_ARENA_OK);
}

static void test_set_cap(void)
{
    mimir_arena_t *p = mk_parent(64 * BB);
    mimir_spill_arena_t *a = mk_spill(p, 4, 4 * BB);
    mimir_spill_block_t b1, b2, b3;
    CHECK(mimir_spill_block_alloc(a, 1, &b1) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_alloc(a, 1, &b2) == MIMIR_SPILL_OK);
    /* lower below charged: accepted, blocks undisturbed (SETCAP-02) */
    CHECK(mimir_spill_arena_set_cap(a, BB) == MIMIR_SPILL_OK);
    mimir_arena_stats_t ps;
    CHECK(mimir_arena_stats(p, &ps) == MIMIR_ARENA_OK);
    CHECK(ps.charged_bytes == BB); /* difference released to parent */
    CHECK(mimir_spill_block_alloc(a, 1, &b3) == MIMIR_SPILL_OVER_CAP);
    /* raise back up to the reservation: re-charges the difference */
    CHECK(mimir_spill_arena_set_cap(a, 4 * BB) == MIMIR_SPILL_OK);
    CHECK(mimir_arena_stats(p, &ps) == MIMIR_ARENA_OK);
    CHECK(ps.charged_bytes == 4 * BB);
    /* raise above reservation and cap 0 both rejected, cap unchanged */
    CHECK(mimir_spill_arena_set_cap(a, 5 * BB) == MIMIR_SPILL_INVALID);
    CHECK(mimir_spill_arena_set_cap(a, 0) == MIMIR_SPILL_INVALID);
    mimir_spill_stats_t st;
    CHECK(mimir_spill_stats(a, &st) == MIMIR_SPILL_OK);
    CHECK(st.cap_bytes == 4 * BB);
    CHECK(mimir_spill_block_alloc(a, 1, &b3) == MIMIR_SPILL_OK);
    /* destroy with live blocks refused (DESTROY-02) */
    CHECK(mimir_spill_arena_destroy(a) == MIMIR_SPILL_BUSY);
    CHECK(mimir_spill_block_free(a, b1) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_free(a, b2) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_free(a, b3) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_arena_destroy(a) == MIMIR_SPILL_OK);
    CHECK(mimir_arena_destroy(p) == MIMIR_ARENA_OK);
}

typedef struct { mimir_spill_arena_t *a; int bad; } churn_arg_t;
static void *churn(void *v)
{
    churn_arg_t *arg = v;
    for (int i = 0; i < 200; i++) {
        mimir_spill_block_t b;
        mimir_spill_result_t r = mimir_spill_block_alloc(arg->a, 3, &b);
        if (r == MIMIR_SPILL_OK) {
            if (mimir_spill_block_pin(arg->a, b, OWNER_MAIN) != MIMIR_SPILL_OK) arg->bad = 1;
            if (mimir_spill_block_unpin(arg->a, b, OWNER_MAIN) != MIMIR_SPILL_OK) arg->bad = 1;
            if (mimir_spill_block_free(arg->a, b) != MIMIR_SPILL_OK) arg->bad = 1;
        } else if (r != MIMIR_SPILL_OVER_CAP
                   && r != MIMIR_SPILL_FULL_ALL_PINNED) {
            arg->bad = 1;
        }
    }
    return NULL;
}

static void test_churn(void)
{
    mimir_arena_t *p = mk_parent(64 * BB);
    mimir_spill_arena_t *a = mk_spill(p, 16, 16 * BB);
    CHECK(a != NULL);
    pthread_t th[4];
    churn_arg_t arg;
    arg.a = a; arg.bad = 0;
    for (int i = 0; i < 4; i++)
        CHECK(pthread_create(&th[i], NULL, churn, &arg) == 0);
    for (int i = 0; i < 4; i++) pthread_join(th[i], NULL);
    CHECK(!arg.bad);
    mimir_spill_stats_t st;
    CHECK(mimir_spill_stats(a, &st) == MIMIR_SPILL_OK);
    CHECK(st.live_blocks == 0 && st.charged_bytes == 0);
    CHECK(st.charged_bytes == st.live_blocks * BB);
    CHECK(mimir_spill_arena_destroy(a) == MIMIR_SPILL_OK);
    CHECK(mimir_arena_destroy(p) == MIMIR_ARENA_OK);
}


/* E4-AMEND adversarial pin-owner leg (FREEZE-E1-2.2). Owner A pins;
 * owner B and a callback-context unpin (callback's own token) must
 * fail MIMIR_SPILL_INVALID with the count unchanged and the block
 * still un-evictable; only A's own unpins release A's pins. */
typedef struct {
    mimir_spill_block_t target;
    mimir_spill_result_t unpin_result;
    uint32_t pin_count_after;
    int calls;
} owner_cb_ctx_t;

static mimir_spill_result_t owner_cb(void *vctx, mimir_spill_arena_t *arena,
                                     uint64_t bytes_needed,
                                     const mimir_spill_block_t *evictable,
                                     size_t evictable_count,
                                     uint64_t *out_freed)
{
    owner_cb_ctx_t *c = vctx;
    (void)bytes_needed;
    c->calls++;
    /* The callback presents ONLY its own token: it never held a pin
     * on `target`, so this must be refused (FREEZE-E1-2.2). */
    c->unpin_result = mimir_spill_block_unpin(arena, c->target, OWNER_CB);
    mimir_spill_block_info_t info;
    if (mimir_spill_block_info(arena, c->target, &info) == MIMIR_SPILL_OK)
        c->pin_count_after = info.pin_count;
    *out_freed = 0;
    if (evictable_count > 0 &&
        mimir_spill_block_free(arena, evictable[0]) == MIMIR_SPILL_OK)
        *out_freed = BB;
    return MIMIR_SPILL_OK;
}

static void test_pin_owner(void)
{
    mimir_arena_t *p = mk_parent(64 * BB);
    mimir_spill_arena_t *a = mk_spill(p, 4, 4 * BB);
    CHECK(a != NULL);
    mimir_spill_block_t x;
    CHECK(mimir_spill_block_alloc(a, 7, &x) == MIMIR_SPILL_OK);
    mimir_spill_block_info_t info;
    /* anonymous pin/unpin are not ownership */
    CHECK(mimir_spill_block_pin(a, x, MIMIR_SPILL_PIN_OWNER_NONE) == MIMIR_SPILL_INVALID);
    CHECK(mimir_spill_block_unpin(a, x, MIMIR_SPILL_PIN_OWNER_NONE) == MIMIR_SPILL_INVALID);
    /* owner A pins twice (sub-count 2) */
    CHECK(mimir_spill_block_pin(a, x, OWNER_A) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_pin(a, x, OWNER_A) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_info(a, x, &info) == MIMIR_SPILL_OK);
    CHECK(info.pin_count == 2 && info.pin_owner_count == 1);
    /* owner B cannot unpin A's pin: INVALID, count unchanged */
    CHECK(mimir_spill_block_unpin(a, x, OWNER_B) == MIMIR_SPILL_INVALID);
    CHECK(mimir_spill_block_info(a, x, &info) == MIMIR_SPILL_OK);
    CHECK(info.pin_count == 2 && info.pin_owner_count == 1);
    /* block still un-evictable and un-freeable under A's pin */
    CHECK(mimir_spill_block_free(a, x) == MIMIR_SPILL_PINNED);
    uint64_t fb = 99, fn = 99;
    CHECK(mimir_spill_evict_oldest(a, 4 * BB, &fb, &fn) == MIMIR_SPILL_OK);
    CHECK(fb == 0 && fn == 0);
    CHECK(mimir_spill_block_info(a, x, &info) == MIMIR_SPILL_OK && info.live == 1);
    /* B may add its OWN pin; B's unpin removes only B's sub-count */
    CHECK(mimir_spill_block_pin(a, x, OWNER_B) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_info(a, x, &info) == MIMIR_SPILL_OK);
    CHECK(info.pin_count == 3 && info.pin_owner_count == 2);
    CHECK(mimir_spill_block_unpin(a, x, OWNER_B) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_info(a, x, &info) == MIMIR_SPILL_OK);
    CHECK(info.pin_count == 2 && info.pin_owner_count == 1);
    CHECK(mimir_spill_block_unpin(a, x, OWNER_B) == MIMIR_SPILL_INVALID);
    /* callback-context unpin: fill the arena, force a failing alloc */
    mimir_spill_block_t z[3];
    for (int i = 0; i < 3; i++)
        CHECK(mimir_spill_block_alloc(a, 8, &z[i]) == MIMIR_SPILL_OK);
    owner_cb_ctx_t cctx;
    memset(&cctx, 0, sizeof cctx);
    cctx.target = x;
    cctx.unpin_result = MIMIR_SPILL_OK; /* poison: must be overwritten */
    CHECK(mimir_spill_set_eviction_callback(a, owner_cb, &cctx) == MIMIR_SPILL_OK);
    mimir_spill_block_t w;
    CHECK(mimir_spill_block_alloc(a, 9, &w) == MIMIR_SPILL_OK); /* cb frees z[0], retry ok */
    CHECK(cctx.calls == 1);
    CHECK(cctx.unpin_result == MIMIR_SPILL_INVALID);
    CHECK(cctx.pin_count_after == 2);
    CHECK(mimir_spill_set_eviction_callback(a, NULL, NULL) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_info(a, x, &info) == MIMIR_SPILL_OK);
    CHECK(info.pin_count == 2);
    CHECK(mimir_spill_block_free(a, x) == MIMIR_SPILL_PINNED);
    /* A's own unpins succeed, one per pin A took */
    CHECK(mimir_spill_block_unpin(a, x, OWNER_A) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_info(a, x, &info) == MIMIR_SPILL_OK);
    CHECK(info.pin_count == 1);
    CHECK(mimir_spill_block_unpin(a, x, OWNER_A) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_info(a, x, &info) == MIMIR_SPILL_OK);
    CHECK(info.pin_count == 0 && info.pin_owner_count == 0);
    CHECK(mimir_spill_block_unpin(a, x, OWNER_A) == MIMIR_SPILL_INVALID);
    /* now evictable: x is the oldest live block */
    CHECK(mimir_spill_evict_oldest(a, BB, &fb, &fn) == MIMIR_SPILL_OK);
    CHECK(fb == BB && fn == 1);
    CHECK(mimir_spill_block_info(a, x, &info) == MIMIR_SPILL_NOT_FOUND);
    /* teardown: z[0] was freed by the callback; free the rest */
    CHECK(mimir_spill_block_free(a, z[1]) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_free(a, z[2]) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_block_free(a, w) == MIMIR_SPILL_OK);
    CHECK(mimir_spill_arena_destroy(a) == MIMIR_SPILL_OK);
    CHECK(mimir_arena_destroy(p) == MIMIR_ARENA_OK);
}

int main(void)
{
    test_create_validation();
    test_alloc_free_stats();
    test_wrong_arena();
    test_over_cap_fail01();
    test_all_pinned();
    test_map_copy();
    test_demote_promote();
    test_callback();
    test_evict();
    test_set_cap();
    test_churn();
    test_pin_owner();
    printf("kvspill_w11: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
