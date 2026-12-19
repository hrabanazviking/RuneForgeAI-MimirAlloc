/*
 * test_ma4_kvspill_core.c -- MA4-W13 core/mechanism tests for
 * the KV host-spill arena (Surface C).
 *
 * Contract: W6_KVSPILL_CONTRACT.md (landed) -- canonical
 * mimir_spill_* names, block handles mimir_spill_block_t
 * (index, generation), results MIMIR_SPILL_*. Re-aligned
 * from the first W13 draft, which used an assumed key/value
 * ma_spill_* API the landed contract does not have
 * (D-W13-02). The proposed header mimir_spill.h does not
 * exist in the repo yet, so the declarations below reproduce
 * W6 section 2.1 in shape; when W11's header lands, replace
 * them with the include.
 *
 * Parent type: W6 section 2.3 spells the parent parameter
 * mimir_budget_arena_t* and marks the name W4's to fix; W4
 * landed mimir_arena_t, aliased below. CREATE with a NULL
 * parent was [UNRESOLVED: U-KVS-02]; W11's landed code rules
 * U-KVS-02(a): NULL parent is INVALID (mimir_spill.c), and the
 * composition rule charges the spill cap against the parent at
 * create. Reconciled by MA10-R5 (Wave 3 E5): this test now
 * creates a real W9 parent arena and passes it.
 *
 * Coverage: cap==0 create reject (CREATE-02); per-block
 * charge exactness and the charged == live_blocks *
 * block_bytes identity, peak monotonic (STATS-02); eviction
 * unpinned oldest-first with a pinned older block surviving
 * (EVICT-01/-03); over-cap alloc fails whole, charge
 * unchanged, no silent eviction (ALLOC-02); callback
 * re-entrancy probe -- CONTRACT GAP D-W13-04: W6 CB-04
 * classifies forbidden re-entrant calls (alloc/demote/
 * evict_oldest/set_cap/destroy inside the eviction
 * callback) as UB, not a defined rejected result, so no
 * defined-error assertion can be written against the landed
 * contract. The probe records what an implementation does
 * and requires only that the re-entrant alloc did not
 * succeed and the accounting identity still holds. Run it
 * under an external timeout when an implementation exists.
 *
 * House style: check(condition, label), failures counter,
 * RESULT: PASS only if every check passed.
 *
 * Status: [WAITING-IMPL] -- W11 yrsa/ma4-kvspill worktree
 * is at the origin/main base with no implementation files
 * yet (verified 2026-12-19). Syntax-checked only; no run
 * is claimed, and the re-entrancy probe has never run.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "mimir_arena.h" /* W9 real parent surface (E5 reconciliation) */
typedef struct mimir_spill_arena mimir_spill_arena_t;
typedef struct { uint32_t index, generation; } mimir_spill_block_t;
typedef struct mimir_arena mimir_budget_arena_t;
typedef enum mimir_spill_result {
    MIMIR_SPILL_OK = 0, MIMIR_SPILL_OVER_CAP,
    MIMIR_SPILL_FULL_ALL_PINNED, MIMIR_SPILL_HOST_OOM,
    MIMIR_SPILL_INVALID, MIMIR_SPILL_NOT_FOUND, MIMIR_SPILL_PINNED,
    MIMIR_SPILL_MAPPED, MIMIR_SPILL_BUSY, MIMIR_SPILL_WRONG_ARENA
} mimir_spill_result_t;
typedef struct mimir_spill_config { uint64_t block_bytes, block_count, cap_bytes, owner_tag_namespace; } mimir_spill_config_t;
typedef struct mimir_spill_stats { uint64_t cap_bytes, charged_bytes, peak_charged_bytes, live_blocks, pinned_blocks, pinned_bytes, mapped_blocks, cap_failures, full_all_pinned_failures, eviction_callbacks, evicted_blocks, evicted_bytes, demote_count, demote_bytes, promote_count, promote_bytes; } mimir_spill_stats_t;
typedef mimir_spill_result_t (*mimir_spill_evict_fn)(void *ctx, mimir_spill_arena_t *arena, uint64_t bytes_needed, const mimir_spill_block_t *evictable, size_t evictable_count, uint64_t *out_bytes_freed_by_caller);
mimir_spill_result_t mimir_spill_arena_create(mimir_budget_arena_t *parent, const mimir_spill_config_t *config, mimir_spill_arena_t **out_arena);
mimir_spill_result_t mimir_spill_arena_destroy(mimir_spill_arena_t *);
mimir_spill_result_t mimir_spill_block_alloc(mimir_spill_arena_t *, uint64_t, mimir_spill_block_t *);
mimir_spill_result_t mimir_spill_block_free(mimir_spill_arena_t *, mimir_spill_block_t);
typedef uint64_t mimir_spill_pin_owner_t;
mimir_spill_result_t mimir_spill_block_pin(mimir_spill_arena_t *, mimir_spill_block_t, mimir_spill_pin_owner_t);
mimir_spill_result_t mimir_spill_block_unpin(mimir_spill_arena_t *, mimir_spill_block_t, mimir_spill_pin_owner_t);
mimir_spill_result_t mimir_spill_evict_oldest(mimir_spill_arena_t *, uint64_t, uint64_t *, uint64_t *);
mimir_spill_result_t mimir_spill_set_eviction_callback(mimir_spill_arena_t *, mimir_spill_evict_fn, void *);
mimir_spill_result_t mimir_spill_stats(mimir_spill_arena_t *, mimir_spill_stats_t *);
#define BLOCK_BYTES (2ull * 1024 * 1024)
#define TEST_PIN_OWNER ((mimir_spill_pin_owner_t)0x7E57ull) /* E4-AMEND migration */
static int failures = 0;
static int checks = 0;
static void check(int condition, const char *label)
{
    checks++;
    printf("  [%s] %s\n", condition ? "ok" : "FAIL", label);
    if (!condition) failures++;
}
static int block_live(mimir_spill_arena_t *sp, mimir_spill_block_t blk)
{
    if (mimir_spill_block_pin(sp, blk, TEST_PIN_OWNER) != MIMIR_SPILL_OK) return 0;
    (void)mimir_spill_block_unpin(sp, blk, TEST_PIN_OWNER);
    return 1;
}
static int g_cb_calls = 0;
static mimir_spill_result_t g_reentrant_result = MIMIR_SPILL_OK;
static mimir_spill_result_t reentrant_cb(void *ctx, mimir_spill_arena_t *arena, uint64_t bytes_needed, const mimir_spill_block_t *evictable, size_t evictable_count, uint64_t *out_freed)
{
    (void)ctx; (void)bytes_needed;
    g_cb_calls++;
    mimir_spill_block_t dummy;
    g_reentrant_result = mimir_spill_block_alloc(arena, 999, &dummy);
    *out_freed = 0;
    if (evictable_count > 0 && mimir_spill_block_free(arena, evictable[0]) == MIMIR_SPILL_OK) *out_freed = BLOCK_BYTES;
    return MIMIR_SPILL_OK;
}
int main(void)
{
    printf("MA4-W13 KV host-spill core test\n");
    mimir_spill_config_t cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.block_bytes = BLOCK_BYTES;
    cfg.block_count = 4;
    cfg.cap_bytes = 4 * BLOCK_BYTES;
    mimir_spill_arena_t *sp = NULL;
    mimir_spill_config_t bad = cfg;
    bad.cap_bytes = 0;
    check(mimir_spill_arena_create(NULL, &bad, &sp) == MIMIR_SPILL_INVALID && sp == NULL,
          "create with cap 0 is INVALID (CREATE-02)");
    /* U-KVS-02(a): a real parent is required; the spill cap is
     * charged against it at create (composition rule). */
    mimir_arena_t *parent = NULL;
    check(mimir_arena_create(16 * BLOCK_BYTES, &parent) == MIMIR_ARENA_OK && parent != NULL,
          "parent arena create succeeds (U-KVS-02(a))");
    mimir_spill_result_t rc = mimir_spill_arena_create(parent, &cfg, &sp);
    check(rc == MIMIR_SPILL_OK && sp != NULL, "spill arena create succeeds (parent ruling pending)");
    if (!sp) { printf("checks: %d, failures: %d\n", checks, failures); printf("RESULT: FAIL\n"); return 1; }
    mimir_spill_block_t pinned_oldest, b1, b2, b3;
    check(mimir_spill_block_alloc(sp, 100, &pinned_oldest) == MIMIR_SPILL_OK, "alloc pinned-oldest block");
    check(mimir_spill_block_pin(sp, pinned_oldest, TEST_PIN_OWNER) == MIMIR_SPILL_OK, "pin the oldest block");
    check(mimir_spill_block_alloc(sp, 1, &b1) == MIMIR_SPILL_OK, "alloc block 1 (oldest unpinned)");
    check(mimir_spill_block_alloc(sp, 2, &b2) == MIMIR_SPILL_OK, "alloc block 2");
    check(mimir_spill_block_alloc(sp, 3, &b3) == MIMIR_SPILL_OK, "alloc block 3");
    mimir_spill_stats_t st;
    check(mimir_spill_stats(sp, &st) == MIMIR_SPILL_OK && st.charged_bytes == 4 * BLOCK_BYTES && st.charged_bytes == st.live_blocks * BLOCK_BYTES,
          "charged == live_blocks * block_bytes (STATS-02)");
    uint64_t charged0 = st.charged_bytes;
    uint64_t peak0 = st.peak_charged_bytes;
    uint64_t freed = 0, nfreed = 0;
    check(mimir_spill_evict_oldest(sp, BLOCK_BYTES, &freed, &nfreed) == MIMIR_SPILL_OK && freed >= BLOCK_BYTES,
          "evict_oldest frees at least the target");
    check(!block_live(sp, b1), "oldest unpinned block (1) was evicted first");
    check(block_live(sp, pinned_oldest), "pinned oldest block survives eviction (EVICT-03)");
    check(block_live(sp, b2) && block_live(sp, b3), "younger unpinned blocks survive a one-block eviction");
    check(mimir_spill_stats(sp, &st) == MIMIR_SPILL_OK && st.charged_bytes < charged0 && st.peak_charged_bytes >= peak0,
          "charge falls after evict; peak monotonic");
    mimir_spill_block_t extra;
    check(mimir_spill_block_alloc(sp, 4, &extra) == MIMIR_SPILL_OK, "refill the evicted slot");
    uint64_t before;
    mimir_spill_stats(sp, &st);
    before = st.charged_bytes;
    check(mimir_spill_block_alloc(sp, 9, &extra) != MIMIR_SPILL_OK, "alloc at full cap fails");
    check(mimir_spill_stats(sp, &st) == MIMIR_SPILL_OK && st.charged_bytes == before,
          "failed alloc: charge unchanged, no partial charge");
    check(block_live(sp, b2) && block_live(sp, b3), "failed alloc did not silently evict live blocks");
    check(mimir_spill_set_eviction_callback(sp, reentrant_cb, NULL) == MIMIR_SPILL_OK, "eviction callback registered");
    mimir_spill_block_t via_cb;
    mimir_spill_result_t arc = mimir_spill_block_alloc(sp, 5, &via_cb);
    check(g_cb_calls == 1, "callback invoked exactly once for the failing alloc");
    check(g_reentrant_result != MIMIR_SPILL_OK, "re-entrant alloc inside callback did not succeed");
    check(arc == MIMIR_SPILL_OK, "alloc succeeds after callback freed a block (retry once)");
    check(mimir_spill_stats(sp, &st) == MIMIR_SPILL_OK && st.charged_bytes == st.live_blocks * BLOCK_BYTES,
          "accounting identity holds after callback path");
    check(mimir_spill_block_unpin(sp, pinned_oldest, TEST_PIN_OWNER) == MIMIR_SPILL_OK, "unpin oldest before teardown");
    check(mimir_spill_block_free(sp, pinned_oldest) == MIMIR_SPILL_OK, "free pinned-oldest at teardown");
    check(mimir_spill_block_free(sp, b2) == MIMIR_SPILL_NOT_FOUND, "block 2 was the callback-freed block (NOT_FOUND at teardown)");
    check(mimir_spill_block_free(sp, b3) == MIMIR_SPILL_OK, "free block 3 at teardown");
    check(mimir_spill_block_free(sp, via_cb) == MIMIR_SPILL_OK, "free callback-path block at teardown");
    check(mimir_spill_block_free(sp, extra) == MIMIR_SPILL_OK, "free refill block at teardown");
    check(mimir_spill_arena_destroy(sp) == MIMIR_SPILL_OK, "spill arena destroy succeeds");
    check(mimir_arena_destroy(parent) == MIMIR_ARENA_OK, "parent arena destroy succeeds");
    printf("checks: %d, failures: %d\n", checks, failures);
    printf("RESULT: %s\n", failures == 0 ? "PASS" : "FAIL");
    return failures ? 1 : 0;
}
