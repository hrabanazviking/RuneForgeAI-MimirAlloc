/*
 * test_ma4_pagepool_core.c -- MA4-W13 core/mechanism tests for
 * the state-page pool (Surface B).
 *
 * Contract: W5_PAGEPOOL_CONTRACT.md (landed) -- canonical
 * ma_pp_* names exactly as in W5 section 5; SPP-* clause IDs
 * cited per check. W5's proposed header mimir_pagepool.h does
 * not exist in the repo yet, so the declarations below
 * reproduce the W5 section 5 header block in shape; when
 * W10's header lands, replace them with the include.
 *
 * Coverage: cap==0 reject (SPP-GEN-02); create takes 0 pages
 * (SPP-CRE-02); reserve charges promise exactly, takes 0
 * (SPP-RES-01/HON-01); ensure exactness 1 byte -> 1 page,
 * re-ensure -> 0, second page -> 1 (SPP-ENS-01); decommit
 * exact + idempotent, partial-page does NOT drop the page
 * (SPP-DEC-01/-03), taken falls in next snapshot (SPP-HON-03,
 * accounting leg only -- RSS leg NOT gated, no L6 madvise
 * primitive yet, D-W13-03); peak monotonic (SPP-ACC-03);
 * lender borrow/return balance (SPP-BOR-04/-05); destroy
 * with live region ERR_STATE (SPP-CRE-04); double region
 * destroy defined error (SPP-GEN-06).
 *
 * House style: check(condition, label), failures counter,
 * RESULT: PASS only if every check passed.
 *
 * Status: [WAITING-IMPL] -- W10 yrsa/ma4-pagepool worktree
 * is at the origin/main base with no implementation files
 * yet (verified 2026-12-19). Syntax-checked only; no run
 * is claimed.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
typedef struct ma_page_pool *ma_page_pool_t;
typedef struct ma_pp_region *ma_pp_region_t;
typedef enum { MA_PP_OK = 0, MA_PP_ERR_INVALID, MA_PP_ERR_OVER_CAP,
               MA_PP_ERR_NO_CLEAN_PAGE, MA_PP_ERR_NO_PAGE,
               MA_PP_ERR_UNSUPPORTED_HOST, MA_PP_ERR_STATE } ma_pp_result_t;
typedef enum { MA_PP_ENSURE_FOREGROUND = 0,
               MA_PP_ENSURE_BACKGROUND = 1 } ma_pp_ensure_mode_t;
#define MA_PP_PAGE_BYTES 2097152u
#define MA_PP_CAP_UNLIMITED UINT64_MAX
typedef struct { uint64_t cap_bytes, host_free_floor_bytes, initial_page_budget; } ma_pp_pool_config_t;
typedef struct { uint64_t reserved_bytes, committed_pages, borrowed_pages, sequence; } ma_pp_region_stats_t;
typedef struct { uint64_t cap_bytes, promised_bytes, taken_pages, taken_bytes, free_own_pages, borrowed_pages_outstanding, host_free_floor_bytes, host_free_bytes, ensure_failures, over_cap_failures, background_stops, pages_borrowed_total, pages_returned_total, peak_promised_bytes, peak_taken_bytes; uint32_t region_count, flags; uint64_t sequence; } ma_pp_pool_stats_t;
ma_pp_result_t ma_pp_pool_create(const ma_pp_pool_config_t *, ma_page_pool_t *);
ma_pp_result_t ma_pp_pool_destroy(ma_page_pool_t);
ma_pp_result_t ma_pp_region_reserve(ma_page_pool_t, uint64_t, ma_pp_region_t *, void **);
ma_pp_result_t ma_pp_region_destroy(ma_pp_region_t);
ma_pp_result_t ma_pp_region_ensure(ma_pp_region_t, uint64_t, uint64_t, ma_pp_ensure_mode_t, uint64_t *);
ma_pp_result_t ma_pp_region_decommit(ma_pp_region_t, uint64_t, uint64_t, uint64_t *);
ma_pp_result_t ma_pp_pool_stats(ma_page_pool_t, ma_pp_pool_stats_t *);
ma_pp_result_t ma_pp_region_stats(ma_pp_region_t, ma_pp_region_stats_t *);
ma_pp_result_t ma_pp_pool_borrow(ma_page_pool_t, uint64_t, uint64_t *);
ma_pp_result_t ma_pp_pool_return_borrowed(ma_page_pool_t, uint64_t);
typedef ma_pp_result_t (*ma_pp_lend_fn)(void *, uint64_t, uint64_t *);
typedef ma_pp_result_t (*ma_pp_unlend_fn)(void *, uint64_t);
ma_pp_result_t ma_pp_pool_set_lender(ma_page_pool_t, void *, ma_pp_lend_fn, ma_pp_unlend_fn);
static int failures = 0;
static int checks = 0;
static void check(int condition, const char *label)
{
    checks++;
    printf("  [%s] %s\n", condition ? "ok" : "FAIL", label);
    if (!condition) failures++;
}
typedef struct { int avail, lent_total, returned_total; } Lender;
static ma_pp_result_t lend(void *ctx, uint64_t want, uint64_t *out)
{
    Lender *l = (Lender *)ctx;
    uint64_t n = want < (uint64_t)l->avail ? want : (uint64_t)l->avail;
    l->avail -= (int)n; l->lent_total += (int)n; *out = n;
    return MA_PP_OK;
}
static ma_pp_result_t unlend(void *ctx, uint64_t n)
{
    Lender *l = (Lender *)ctx;
    l->avail += (int)n; l->returned_total += (int)n;
    return MA_PP_OK;
}
int main(void)
{
    ma_page_pool_t pool = NULL;
    ma_pp_pool_config_t cfg = { 64ull * MA_PP_PAGE_BYTES, 0, 64 };
    ma_pp_pool_stats_t ps;
    ma_pp_region_stats_t rs;
    printf("MA4-W13 state-page pool core test\n");
    ma_pp_pool_config_t bad = cfg;
    bad.cap_bytes = 0;
    check(ma_pp_pool_create(&bad, &pool) == MA_PP_ERR_INVALID,
          "pool create with cap 0 is INVALID (SPP-GEN-02)");
    check(ma_pp_pool_create(&cfg, &pool) == MA_PP_OK && pool != NULL,
          "pool create succeeds");
    check(ma_pp_pool_stats(pool, &ps) == MA_PP_OK && ps.promised_bytes == 0 && ps.taken_pages == 0,
          "fresh pool: promised == taken == 0 (SPP-CRE-02)");
    ma_pp_region_t r = NULL;
    check(ma_pp_region_reserve(pool, 10ull * MA_PP_PAGE_BYTES, &r, NULL) == MA_PP_OK && r != NULL,
          "region reserve of 10 pages succeeds");
    check(ma_pp_region_stats(r, &rs) == MA_PP_OK && rs.committed_pages == 0,
          "reserve takes 0 pages (SPP-RES-01/HON-01)");
    check(ma_pp_pool_stats(pool, &ps) == MA_PP_OK && ps.promised_bytes == 10ull * MA_PP_PAGE_BYTES && ps.taken_pages == 0,
          "reserve charges promise exactly, taken still 0");
    uint64_t taken = 99;
    check(ma_pp_region_ensure(r, 0, 1, MA_PP_ENSURE_FOREGROUND, &taken) == MA_PP_OK && taken == 1,
          "ensure of 1 byte takes exactly 1 page (SPP-ENS-01)");
    check(ma_pp_region_ensure(r, 0, 1, MA_PP_ENSURE_FOREGROUND, &taken) == MA_PP_OK && taken == 0,
          "re-ensure of same range takes 0 (idempotent)");
    check(ma_pp_region_ensure(r, MA_PP_PAGE_BYTES, MA_PP_PAGE_BYTES, MA_PP_ENSURE_FOREGROUND, &taken) == MA_PP_OK && taken == 1,
          "ensure of second page takes exactly 1 more");
    ma_pp_pool_stats(pool, &ps);
    uint64_t peak = ps.peak_taken_bytes;
    check(ps.taken_pages == 2, "taken_pages == 2 after two ensures");
    uint64_t ret = 0;
    check(ma_pp_region_decommit(r, 0, MA_PP_PAGE_BYTES, &ret) == MA_PP_OK && ret == 1,
          "decommit of whole page returns exactly 1 (SPP-DEC-01)");
    check(ma_pp_region_decommit(r, 0, MA_PP_PAGE_BYTES, &ret) == MA_PP_OK && ret == 0,
          "re-decommit is an idempotent no-op (SPP-DEC-03)");
    check(ma_pp_pool_stats(pool, &ps) == MA_PP_OK && ps.taken_pages == 1 && ps.peak_taken_bytes >= peak,
          "decommit: taken falls next snapshot, peak monotonic");
    check(ma_pp_region_decommit(r, MA_PP_PAGE_BYTES, 100, &ret) == MA_PP_OK && ret == 0,
          "partial-page decommit does NOT drop the page");
    Lender L = { 3, 0, 0 };
    check(ma_pp_pool_set_lender(pool, &L, lend, unlend) == MA_PP_OK, "lender registered");
    uint64_t bor = 0;
    check(ma_pp_pool_borrow(pool, 2, &bor) == MA_PP_OK && bor == 2, "borrow of 2 pages succeeds");
    check(ma_pp_pool_stats(pool, &ps) == MA_PP_OK && ps.borrowed_pages_outstanding == 2,
          "borrowed_outstanding == 2 after borrow");
    check(ma_pp_pool_return_borrowed(pool, 2) == MA_PP_OK, "return of 2 borrowed pages succeeds");
    check(ma_pp_pool_stats(pool, &ps) == MA_PP_OK && ps.borrowed_pages_outstanding == 0 && L.lent_total == L.returned_total && L.avail == 3,
          "borrow/return balance: lent == returned, avail restored");
    check(ma_pp_pool_destroy(pool) == MA_PP_ERR_STATE,
          "pool destroy with live region is ERR_STATE (SPP-CRE-04)");
    check(ma_pp_region_destroy(r) == MA_PP_OK, "region destroy succeeds");
    check(ma_pp_region_destroy(r) != MA_PP_OK,
          "double region destroy is a defined error (SPP-GEN-06)");
    check(ma_pp_pool_destroy(pool) == MA_PP_OK, "pool destroy succeeds once regions are gone");
    printf("checks: %d, failures: %d\n", checks, failures);
    printf("RESULT: %s\n", failures == 0 ? "PASS" : "FAIL");
    return failures ? 1 : 0;
}
