/*
 * test_ma5_snapshot.c -- evidence test for slice MA5-W13
 * (MEMORY SWARM crew MA5, slice C: per-arena snapshot +
 * pressure poll; slice notes: tests/core/NOTES_MA5_W13.md).
 *
 * Run standalone via `make test-ma5-snapshot` (NOT part of
 * `make test`, whose composition is unchanged).
 *
 * Method: expected values are hand-computed from the W6
 * four-term definition mapped = live_map + live_span +
 * retained_span + pooled_map, at states engineered so each
 * term is isolated: a small allocation pins live_span to
 * exactly one page; its free (settled by the snapshot's
 * TLS flush) moves the page to retained_span; a large
 * allocation pins live_map to its exact mapping length;
 * its free moves it to pooled_map. Basis points and band
 * edges are checked at exact hand-set budgets. The refusal
 * leg runs FIRST, while the process holds nothing, so the
 * global Z-079 gate's mapped_before is the J-002 global
 * snapshot's bytes_mapped read immediately before.
 *
 * Exit status 0 and a final "RESULT: PASS" line only if
 * every check passed.
 */

#define _POSIX_C_SOURCE 200809L

#include "mimir_alloc.h"
#include "mimir_arena_ma5.h"
#include "mimir_stats_j002.h"
#include "mimir_budget_z079.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int failures = 0;
static int checks = 0;

static void check(int condition, const char *label)
{
    checks++;
    printf("  [%s] %s\n", condition ? "ok" : "FAIL", label);
    if (!condition) { failures++; }
}

static void check_u64(uint64_t got, uint64_t want,
                      const char *label)
{
    checks++;
    printf("  [%s] %s (got %llu, want %llu)\n",
           got == want ? "ok" : "FAIL", label,
           (unsigned long long)got,
           (unsigned long long)want);
    if (got != want) { failures++; }
}

static uint64_t mapping_len(uint64_t page, uint64_t size)
{
    uint64_t total = page + size;
    return (total + page - 1) / page * page;
}

int main(void)
{
    long ps = sysconf(_SC_PAGESIZE);
    uint64_t page;
    struct mimir_arena_pressure pr;
    struct mimir_arena_stats st;
    struct mimir_stats global;
    unsigned char before[sizeof(struct mimir_arena_pressure)];
    int ax, ay, az;
    void *p;
    uint64_t ml200, ml300;

    check(ps > 0, "page size discovered");
    if (ps <= 0) { printf("RESULT: FAIL\n"); return 1; }
    page = (uint64_t)ps;
    ml200 = mapping_len(page, 200000);
    ml300 = mapping_len(page, 300000);

    /* ---------- refusal leg (arena 0, process empty) ---- */
    check(mimir_core_stats_snapshot(&global) == 0,
          "global snapshot before refusal leg");
    {
        uint64_t g0 = global.bytes_mapped;
        uint64_t seq1;
        check(mimir_budget_set_mapped_bytes(1) == 0,
              "global budget set to 1 (refuse-all)");
        p = mimir_malloc(200000);
        check(p == NULL, "over-budget large alloc refused");
        check(mimir_core_arena_pressure_poll(0, &pr) == 0,
              "poll arena 0 after refusal");
        check_u64(pr.last_refusal_reason,
                  MIMIR_REFUSAL_REASON_BUDGET,
                  "refusal reason is BUDGET");
        check(pr.last_refusal_seq >= 1, "refusal_seq >= 1");
        seq1 = pr.last_refusal_seq;
        check_u64(pr.last_refusal_requested_bytes, 200000,
                  "refusal requested = caller size");
        check_u64(pr.last_refusal_cost_bytes, ml200,
                  "refusal cost = full mapping length");
        check_u64(pr.last_refusal_mapped_bytes, g0,
                  "refusal mapped_before = global mapped");
        check_u64(pr.last_refusal_projected_bytes, g0 + ml200,
                  "refusal projected = mapped + cost");
        check_u64(pr.last_refusal_budget_bytes, 1,
                  "refusal budget in force = 1");
        check_u64(pr.last_refusal_shed_bytes, 0,
                  "refusal shed nothing (nothing retained)");
        check_u64(pr.snapshot.refused_budget, 1,
                  "arena 0 refused_budget counted once");
        p = mimir_malloc(300000);
        check(p == NULL, "second over-budget alloc refused");
        check(mimir_core_arena_pressure_poll(0, &pr) == 0,
              "poll arena 0 after second refusal");
        check_u64(pr.last_refusal_seq, seq1 + 1,
                  "refusal_seq monotone +1");
        check_u64(pr.last_refusal_cost_bytes, ml300,
                  "second refusal cost = its mapping length");
        check(mimir_budget_set_mapped_bytes(0) == 0,
              "global budget unset again");
        p = mimir_malloc(200000);
        check(p != NULL, "alloc admitted again once unset");
        mimir_free(p);
    }

    /* ---------- four-term snapshot, small + large ------- */
    ax = mimir_core_arena_create(0);
    check(ax > 0, "arena X created");
    check(mimir_core_arena_snapshot((uint32_t)ax, &st) == 0,
          "snapshot X empty ok");
    check_u64(st.mapped_bytes, 0, "X empty mapped = 0");
    check_u64(st.live_bytes, 0, "X empty live = 0");
    check_u64(st.cached_bytes, 0, "X empty cached = 0");
    check_u64(st.headroom_bytes, UINT64_MAX,
              "X unset headroom = UINT64_MAX");

    p = mimir_core_arena_alloc((uint32_t)ax, 64);
    check(p != NULL, "X small alloc ok");
    memset(p, 0x5A, 64);
    check(mimir_core_arena_snapshot((uint32_t)ax, &st) == 0,
          "snapshot X one small ok");
    check_u64(st.mapped_bytes, page,
              "X mapped = one span page (live_span term)");
    check_u64(st.live_bytes, page, "X live = the span page");
    check_u64(st.cached_bytes, 0, "X cached = 0 while live");
    check_u64(st.live_objects, 1, "X live_objects = 1");
    check_u64(st.live_spans, 1, "X live_spans = 1");
    check_u64(st.empty_spans, 0, "X empty_spans = 0");
    check_u64(st.peak_mapped, page, "X peak = one page");

    mimir_free(p);
    check(mimir_core_arena_snapshot((uint32_t)ax, &st) == 0,
          "snapshot X after small free ok");
    check_u64(st.mapped_bytes, page,
              "X mapped still one page (retained term)");
    check_u64(st.live_bytes, 0, "X live = 0 after free");
    check_u64(st.cached_bytes, page,
              "X cached = retained span page");
    check_u64(st.live_objects, 0, "X live_objects = 0");
    check_u64(st.empty_spans, 1, "X empty_spans = 1");
    check(st.empty_spans == 0 ? st.cached_bytes == 0
                              : st.cached_bytes != 0,
          "X empty_spans==0 iff cached==0 invariant");

    p = mimir_core_arena_alloc((uint32_t)ax, 64);
    check(p != NULL, "X small realloc-from-retained ok");
    check(mimir_core_arena_snapshot((uint32_t)ax, &st) == 0,
          "snapshot X reuse ok");
    check_u64(st.mapped_bytes, page,
              "X reuse grows mapped by 0 (C3 zero cost)");
    check_u64(st.cached_bytes, 0, "X cached back to 0");
    mimir_free(p);

    {
        void *big = mimir_core_arena_alloc((uint32_t)ax, 200000);
        check(big != NULL, "X large alloc ok");
        memset(big, 0x6B, 200000);
        check(mimir_core_arena_snapshot((uint32_t)ax, &st) == 0,
              "snapshot X large ok");
        check_u64(st.mapped_bytes, page + ml200,
                  "X mapped = span page + live_map term");
        /* the small span is retained again after its free:
         * live_bytes counts live_map + live_span only, so
         * live = ml200 and cached = page. */
        check_u64(st.live_bytes, ml200,
                  "X live = live_map only (span retained)");
        check_u64(st.cached_bytes, page,
                  "X cached = retained span page");
        check_u64(st.live_mappings, 1, "X live_mappings = 1");
        mimir_free(big);
        check(mimir_core_arena_snapshot((uint32_t)ax, &st) == 0,
              "snapshot X after large free ok");
        check_u64(st.mapped_bytes, page + ml200,
                  "X mapped unchanged by pooled free");
        check_u64(st.cached_bytes, page + ml200,
                  "X cached = retained span + pooled_map");
        check_u64(st.live_mappings, 0, "X live_mappings = 0");
        check_u64(st.live_bytes, 0, "X live = 0");
    }
    check(mimir_core_arena_destroy((uint32_t)ax) == 0,
          "destroy X (empty) ok");

    /* ---------- basis points + bands -------------------- */
    ay = mimir_core_arena_create(4 * page);
    check(ay > 0, "arena Y created with budget 4 pages");
    {
        uint64_t bp_thr[3] = { 5000, 8000, 10000 };
        uint64_t bp_band[3] = { MIMIR_PRESSURE_BAND_WATCH,
                                MIMIR_PRESSURE_BAND_SHED,
                                MIMIR_PRESSURE_BAND_HARD };
        uint64_t got_bp[8], got_band[8];
        uint32_t got_n = 0;
        void *b1, *b2;
        check(mimir_core_arena_set_thresholds(
                  (uint32_t)ay, bp_thr, bp_band, 3) == 0,
              "Y thresholds registered");
        check(mimir_core_arena_get_thresholds(
                  (uint32_t)ay, got_bp, got_band, 8, &got_n) == 0 &&
                  got_n == 3 && got_bp[1] == 8000 &&
                  got_band[2] == MIMIR_PRESSURE_BAND_HARD,
              "Y thresholds read back exact");
        /* invalid registrations change nothing */
        {
            uint64_t bad_bp[2] = { 5000, 5000 };
            uint64_t bad_band[2] = { 1, 2 };
            uint64_t low_band[2] = { 2, 1 };
            uint64_t ok_bp[2] = { 5000, 9000 };
            check(mimir_core_arena_set_thresholds(
                      (uint32_t)ay, bad_bp, bad_band, 2) == -1,
                  "duplicate bp rejected");
            check(mimir_core_arena_set_thresholds(
                      (uint32_t)ay, ok_bp, low_band, 2) == -1,
                  "lowering band rejected");
            check(mimir_core_arena_set_thresholds(
                      (uint32_t)ay, ok_bp, bad_band, 9) == -1,
                  "count > 8 rejected");
            check(mimir_core_arena_get_thresholds(
                      (uint32_t)ay, got_bp, got_band, 8,
                      &got_n) == 0 && got_n == 3,
                  "failed registrations changed nothing");
        }
        /* one large block of exactly 2 pages mapped */
        b1 = mimir_core_arena_alloc((uint32_t)ay,
                                    (size_t)(page - 1024));
        check(b1 != NULL, "Y large block 1 ok");
        check(mimir_core_arena_pressure_poll((uint32_t)ay,
                                             &pr) == 0,
              "poll Y at half budget");
        check_u64(pr.snapshot.mapped_bytes, 2 * page,
                  "Y mapped = 2 pages");
        check_u64(pr.used_basis_points, 5000,
                  "Y bp exact at 50%");
        check_u64(pr.band, MIMIR_PRESSURE_BAND_WATCH,
                  "equality at 5000 belongs to upper band");
        check_u64(pr.thresholds_in_force, 3,
                  "Y thresholds_in_force = 3");
        check_u64(pr.snapshot.headroom_bytes, 2 * page,
                  "Y headroom = 2 pages");
        b2 = mimir_core_arena_alloc((uint32_t)ay,
                                    (size_t)(page - 1024));
        check(b2 != NULL, "Y large block 2 ok");
        check(mimir_core_arena_pressure_poll((uint32_t)ay,
                                             &pr) == 0,
              "poll Y at full budget");
        check_u64(pr.used_basis_points, 10000,
                  "Y bp exact at 100%");
        check_u64(pr.band, MIMIR_PRESSURE_BAND_HARD,
                  "Y band HARD at 100%");
        check_u64(pr.excess_over_budget_bytes, 0,
                  "Y excess = 0 at exactly budget");
        /* budget lowered below mapped: excess + shortfall */
        check(mimir_core_arena_configure((uint32_t)ay,
                                         page) == 0,
              "Y budget lowered to 1 page");
        check(mimir_core_arena_pressure_poll((uint32_t)ay,
                                             &pr) == 0,
              "poll Y over budget");
        check_u64(pr.used_basis_points, 40000,
                  "Y bp unclamped past 100% (40000)");
        check_u64(pr.excess_over_budget_bytes, 3 * page,
                  "Y excess = mapped - budget");
        check_u64(pr.shed_available_bytes, 0,
                  "Y shed_available = 0 (nothing cached)");
        check_u64(pr.shed_shortfall_bytes, 3 * page,
                  "Y shortfall = excess with no cache");
        mimir_free(b1); /* -> pooled: cached grows */
        check(mimir_core_arena_pressure_poll((uint32_t)ay,
                                             &pr) == 0,
              "poll Y after one free");
        check_u64(pr.shed_available_bytes, 2 * page,
                  "Y shed_available = pooled mapping");
        check_u64(pr.shed_shortfall_bytes, page,
                  "Y shortfall = excess - shed_available");
        mimir_free(b2);
    }
    check(mimir_core_arena_destroy((uint32_t)ay) == 0,
          "destroy Y ok");

    /* ---------- unset budget poll ----------------------- */
    az = mimir_core_arena_create(0);
    check(az > 0, "arena Z created unset");
    check(mimir_core_arena_pressure_poll((uint32_t)az, &pr) == 0,
          "poll Z ok");
    check_u64(pr.used_basis_points, 0,
              "Z bp = 0 by definition when unset");
    check_u64(pr.band, MIMIR_PRESSURE_BAND_BELOW_WATCH,
              "Z band BELOW_WATCH when unset");
    check_u64(pr.excess_over_budget_bytes, 0, "Z excess = 0");
    check_u64(pr.shed_shortfall_bytes, 0, "Z shortfall = 0");
    check_u64(pr.last_refusal_seq, 0,
              "Z last_refusal empty (seq 0)");
    check_u64(pr.last_refusal_reason, MIMIR_REFUSAL_REASON_NONE,
              "Z last_refusal reason NONE");

    /* ---------- untouched-on-error ---------------------- */
    memset(&pr, 0xA5, sizeof pr);
    memcpy(before, &pr, sizeof pr);
    check(mimir_core_arena_pressure_poll(999, &pr) == -1 &&
              memcmp(before, &pr, sizeof pr) == 0,
          "poll unknown id: -1, *out untouched");
    check(mimir_core_arena_pressure_poll((uint32_t)az, NULL) == -1,
          "poll NULL out: -1");
    check(mimir_core_arena_destroy((uint32_t)az) == 0,
          "destroy Z ok");
    memset(&pr, 0xA5, sizeof pr);
    memcpy(before, &pr, sizeof pr);
    check(mimir_core_arena_pressure_poll((uint32_t)az, &pr) == -1 &&
              memcmp(before, &pr, sizeof pr) == 0,
          "poll destroyed id: -1, *out untouched");

    printf("checks=%d failures=%d\n", checks, failures);
    printf("RESULT: %s\n", failures == 0 ? "PASS" : "FAIL");
    return failures == 0 ? 0 : 1;
}
