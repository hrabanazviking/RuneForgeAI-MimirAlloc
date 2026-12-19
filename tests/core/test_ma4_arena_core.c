/*
 * test_ma4_arena_core.c -- MA4-W13 core/mechanism tests for the
 * budget arena (Surface A).
 *
 * Contract: W4_ARENA_CONTRACT.md (landed) -- canonical names
 * mimir_arena_* in include/mimir_arena.h, stats fields
 * cap_bytes / charged_bytes / high_water_bytes / cap_failures.
 * Re-aligned from the first W13 draft, which used assumed
 * ma_arena_* names (W13_CORE_TESTS.md, D-W13-02).
 *
 * Mechanism coverage: cap==0 reject (CREATE-02); atomic
 * over-cap, charge unchanged, cap_failures +1 exactly
 * (ALLOC-02); exact-cap equality admitted (MA-ARENA-003);
 * realloc grow/shrink charge behaviour and failed-grow old
 * block valid + charge unchanged (REALLOC-01/-02); double free
 * defined error, charge unchanged (FREE-03); cross-arena free
 * WRONG_ARENA, neither charge changed (FREE-04) -- a never-
 * arena foreign pointer is UB under FREE-05 in the landed
 * contract, so the first draft's stack-pointer check was
 * removed; cap lowered below charged safe, blocks new,
 * high-water monotonic (SETCAP-02); destroy with live charges
 * BUSY (DESTROY-02); 2000-iteration alloc/free churn leaves
 * exactly the retained span pages of the size classes touched.
 *
 * W13-REBASE (MA10-R6, FREEZE-E1-7.1/7.2/7.3): charging is
 * PROJECTED MAPPED COST, not requested bytes; MA-ARENA-004 is
 * superseded. Expected charges below are computed from the
 * host page size with the core's own geometry (mirroring
 * mimir_core_projected_mapped_cost): large_cost(sz) =
 * page-rounded(reserve page + sz); a fresh small-path span
 * costs one whole page; reuse of already-mapped backing costs
 * 0; freed backing that stays mapped (retained span, pooled
 * mapping) keeps counting until reclaimed or reused.
 *
 * House style (tests/core/test_core.c): check(condition,
 * label), failures counter, RESULT: PASS only if all pass.
 *
 * Status: [WAITING-IMPL] on origin/main -- no mimir_arena.h
 * there yet. W9 implementation exists as uncommitted files in
 * the yrsa/ma4-arena-core worktree; the recorded run in
 * tests/core/recorded_run_ma4_w13.txt was made against that
 * snapshot, not against banked code.
 */
#include "mimir_arena.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
static int failures = 0;
static int checks = 0;
static uint64_t PG;
static uint64_t roundup_pg(uint64_t x){ return ((x + PG - 1) / PG) * PG; }
static uint64_t large_cost(uint64_t sz){ return roundup_pg(PG + sz); }
static void check(int condition, const char *label)
{
    checks++;
    printf("  [%s] %s\n", condition ? "ok" : "FAIL", label);
    if (!condition) failures++;
}
static uint64_t charged_of(mimir_arena_t *a)
{
    mimir_arena_stats_t s;
    if (mimir_arena_stats(a, &s) != MIMIR_ARENA_OK) return UINT64_MAX;
    return s.charged_bytes;
}
int main(void)
{
    PG = (uint64_t)sysconf(_SC_PAGESIZE);
    mimir_arena_t *a = NULL;
    mimir_arena_stats_t s;
    printf("MA4-W13 budget arena core test\n");
    check(mimir_arena_create(0, &a) == MIMIR_ARENA_INVALID && a == NULL,
          "create(cap=0) is INVALID and yields no handle");
    check(mimir_arena_create(1u << 20, &a) == MIMIR_ARENA_OK && a != NULL,
          "create(1 MiB) succeeds");
    check(mimir_arena_stats(a, &s) == MIMIR_ARENA_OK &&
          s.charged_bytes == 0 && s.high_water_bytes == 0 &&
          s.cap_failures == 0,
          "fresh arena: charged/high-water/cap_failures all 0");
    void *p1 = mimir_arena_alloc(a, 600000);
    check(p1 != NULL, "alloc(600000) succeeds");
    check(charged_of(a) == large_cost(600000),
          "charge is the projected mapped cost (FREEZE-E1-7.1)");
    void *p2 = mimir_arena_alloc(a, 600000);
    check(p2 == NULL, "over-cap alloc(600000) returns NULL");
    check(mimir_arena_last_error() == MIMIR_ARENA_OVER_CAP,
          "last_error distinguishes OVER_CAP");
    check(mimir_arena_stats(a, &s) == MIMIR_ARENA_OK &&
          s.charged_bytes == large_cost(600000) && s.cap_failures == 1,
          "over-cap: charge unchanged, cap_failures == 1");
    uint64_t room = (1u << 20) - large_cost(600000);
    void *p3 = mimir_arena_alloc(a, (size_t)(room - PG));
    check(p3 != NULL, "alloc filling exactly to cap succeeds");
    check(charged_of(a) == (1u << 20), "charged == cap at equality");
    void *q = mimir_arena_realloc(a, p1, 700000);
    check(q == NULL, "realloc grow past cap returns NULL");
    check(charged_of(a) == (1u << 20), "failed grow: charge unchanged");
    if (p1) {
        memset(p1, 0xAB, 16);
        check(((unsigned char *)p1)[0] == 0xAB,
              "failed grow: old block still writable/valid");
    }
    check(mimir_arena_free(a, p3) == MIMIR_ARENA_OK,
          "free of exact-cap block succeeds");
    uint64_t after_free = charged_of(a);
    check(mimir_arena_free(a, p3) == MIMIR_ARENA_INVALID,
          "double free is a defined INVALID error");
    check(charged_of(a) == after_free, "double free: charge unchanged");
    mimir_arena_t *b = NULL;
    check(mimir_arena_create(1u << 20, &b) == MIMIR_ARENA_OK && b != NULL,
          "second arena created");
    uint64_t ca = charged_of(a);
    check(mimir_arena_free(b, p1) == MIMIR_ARENA_WRONG_ARENA,
          "freeing arena A block via arena B is WRONG_ARENA");
    check(charged_of(a) == ca && charged_of(b) == 0,
          "wrong-arena free: neither charge changed");
    check(mimir_arena_destroy(b) == MIMIR_ARENA_OK,
          "empty second arena destroys");
    uint64_t peak;
    mimir_arena_stats(a, &s);
    peak = s.high_water_bytes;
    check(mimir_arena_set_cap(a, 1024) == MIMIR_ARENA_OK,
          "set_cap below charged succeeds (SETCAP-02)");
    check(mimir_arena_alloc(a, 2048) == NULL,
          "new charge blocked while charged >= lowered cap");
    check(mimir_arena_stats(a, &s) == MIMIR_ARENA_OK &&
          s.high_water_bytes >= peak,
          "high-water monotonic across cap lowering");
    check(mimir_arena_destroy(a) == MIMIR_ARENA_BUSY,
          "destroy with live block is BUSY");
    check(mimir_arena_free(a, p1) == MIMIR_ARENA_OK,
          "free still works after cap lowering");
    check(mimir_arena_destroy(a) == MIMIR_ARENA_OK,
          "destroy succeeds once empty");
    check(mimir_arena_destroy(NULL) == MIMIR_ARENA_OK,
          "destroy(NULL) is a no-op success (DESTROY-03)");
    mimir_arena_t *c = NULL;
    check(mimir_arena_create(1u << 20, &c) == MIMIR_ARENA_OK && c != NULL,
          "realloc/churn arena created");
    void *r = mimir_arena_alloc(c, 400000);
    check(r != NULL && charged_of(c) == large_cost(400000),
          "alloc 400000 charges its mapped cost");
    if (r) memset(r, 0xCD, 300000);
    r = mimir_arena_realloc(c, r, 500000);
    check(r != NULL && charged_of(c) == large_cost(400000) + large_cost(500000),
          "realloc grow: old mapping pooled (releases 0) + full new mapped cost");
    check(r && ((unsigned char *)r)[0] == 0xCD,
          "realloc grow preserves contents");
    r = mimir_arena_realloc(c, r, 300000);
    check(r != NULL && charged_of(c) == large_cost(400000) + large_cost(500000),
          "realloc shrink in place releases no backing: charge unchanged");
    check(mimir_arena_free(c, r) == MIMIR_ARENA_OK, "realloc block freed");
    check(charged_of(c) == large_cost(400000) + large_cost(500000),
          "free leaves pooled mappings charged while backing is retained");
    int churn_ok = 1;
    for (int i = 0; i < 2000; i++) {
        void *t = mimir_arena_alloc(c, 64 + (size_t)(i % 512));
        if (!t || mimir_arena_free(c, t) != MIMIR_ARENA_OK) { churn_ok = 0; break; }
    }
    check(churn_ok, "2000 alloc/free churn iterations all succeed");
    check(charged_of(c) == 14 * PG,
          "churn: pooled mappings reclaimed under cap pressure; 14 size-class span pages remain");
    check(mimir_arena_destroy(c) == MIMIR_ARENA_OK,
          "churn arena destroys cleanly");
    printf("checks: %d, failures: %d\n", checks, failures);
    printf("RESULT: %s\n", failures == 0 ? "PASS" : "FAIL");
    return failures ? 1 : 0;
}
