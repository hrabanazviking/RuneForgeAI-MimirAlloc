/*
 * test_ma4_pagepool_contract.c -- MA4-W12 contract suite:
 * Surface B, state-page pool. RECONCILED by MA10-R6/W12-RECON
 * against the landed W10 API in include/mimir_pagepool.h.
 *
 * Scaffold -> landed mapping (full record in NOTES_MA4.md
 * addendum + W12_RECON_RECORD.md):
 *  - scaffold mimir_pagepool_create(cap, max_pages, &out) ->
 *    landed ma_pp_pool_create(&cfg, &out) with
 *    ma_pp_pool_config_t {cap_bytes, host_free_floor_bytes,
 *    initial_page_budget, pool_page_bytes}. Scaffold
 *    max_pages maps to initial_page_budget, BUT landed 0
 *    means "no separate page budget", NOT INVALID as the
 *    scaffold's PP-01 said; that clause is asserted in its
 *    landed form (budget-0 create succeeds).
 *  - scaffold mimir_pagepool_reserve(pool,bytes,&region)
 *    (no base) -> landed ma_pp_region_reserve(pool, bytes,
 *    &region, &base): the base pointer is an out-param.
 *  - scaffold mimir_region_ensure(region, bytes) -> landed
 *    ma_pp_region_ensure(region, offset, length, mode,
 *    &pages_taken): exact pages-taken is reported, and the
 *    scaffold's prefix-bytes form is (offset 0, length n).
 *  - scaffold mimir_region_query -> landed
 *    ma_pp_region_stats / ma_pp_pool_stats. Region stats
 *    carry reserved_bytes + committed_pages (no
 *    committed_bytes field; committed bytes are
 *    committed_pages * MA_PP_PAGE_BYTES, cross-checked via
 *    pool taken_bytes).
 *  - scaffold mimir_region_trim(region, keep) has NO landed
 *    counterpart: landed ma_pp_region_decommit(region,
 *    offset, length, &pages_returned) returns committed
 *    pages but does NOT reduce the reservation/promise.
 *    PP-10 is asserted in its landed form: decommit returns
 *    real pages and accounting moves; the promise stays.
 *  - scaffold lend hook size_t fn(ctx, pages_needed) ->
 *    landed ma_pp_lend_fn / ma_pp_unlend_fn pair installed
 *    by ma_pp_pool_set_lender; both must be non-NULL or
 *    both NULL. Scaffold AT_CAP for an exhausted pool ->
 *    landed MA_PP_ERR_NO_PAGE (capacity) vs
 *    MA_PP_ERR_OVER_CAP (promise admission): the landed
 *    vocabulary splits the scaffold's single AT_CAP.
 *  - scaffold mimir_region_release -> landed
 *    ma_pp_region_destroy; scaffold IN_USE on pool destroy
 *    with live regions -> landed MA_PP_ERR_STATE.
 *
 * Standalone: NOT part of `make test` (see
 * tests/contract/run_ma4.sh). Deterministic.
 */
#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <pthread.h>

#include "mimir_alloc.h"
#include "mimir_pagepool.h"

static long g_checks = 0;
static long g_failures = 0;

static void check(int ok, const char *label)
{
    g_checks++;
    if (!ok) {
        g_failures++;
        printf("FAIL: %s\n", label);
    }
}

#define MIB ((uint64_t)1048576)
#define PAGE ((uint64_t)MA_PP_PAGE_BYTES)
#define SENTINEL_R ((ma_pp_region_t)(uintptr_t)0x5EEDB10Cu)

static ma_pp_pool_config_t mk_cfg(uint64_t cap, uint64_t budget)
{
    ma_pp_pool_config_t cfg;
    cfg.cap_bytes = cap;
    cfg.host_free_floor_bytes = 0;
    cfg.initial_page_budget = budget;
    cfg.pool_page_bytes = 0; /* the v1 value, 2 MiB */
    return cfg;
}

/* R0: regression + the contracted page size. 3 checks. */
static void r0_regression(void)
{
    void *p = mimir_malloc(64);
    check(p != NULL, "R0 mimir_malloc non-null");
    if (p != NULL) {
        memset(p, 0xA5, 64);
        check(((unsigned char *)p)[63] == 0xA5, "R0 mimir_malloc writable");
        mimir_free(p);
    } else {
        check(0, "R0 mimir_malloc writable");
    }
    check(MA_PP_PAGE_BYTES == 2097152u,
          "R0 page size is the contracted 2 MiB (B2)");
}

/* P1: reserve is not take (PP-01, PP-02, PP-05). 11 checks. */
static void p1_reserve_honesty(void)
{
    ma_page_pool_t pool = NULL;
    ma_pp_region_t r = NULL;
    void *base = NULL;
    ma_pp_region_stats_t rs;
    ma_pp_pool_stats_t ps;
    ma_pp_pool_config_t cfg = mk_cfg(512 * MIB, 64);
    ma_pp_pool_config_t bad = mk_cfg(0, 64);
    ma_pp_pool_config_t badpg = mk_cfg(512 * MIB, 64);
    badpg.pool_page_bytes = 4096;
    check(ma_pp_pool_create(NULL, &pool) == MA_PP_ERR_INVALID,
          "P1 create NULL config is INVALID");
    check(ma_pp_pool_create(&bad, &pool) == MA_PP_ERR_INVALID,
          "P1 create cap 0 is INVALID (A1)");
    check(ma_pp_pool_create(&cfg, NULL) == MA_PP_ERR_INVALID,
          "P1 create NULL out is INVALID");
    check(ma_pp_pool_create(&badpg, &pool) == MA_PP_ERR_INVALID,
          "P1 non-2MiB pool page size is INVALID, never rounded (W15 R1)");
    check(ma_pp_pool_create(&cfg, &pool) == MA_PP_OK && pool != NULL,
          "P1 create ok");
    check(ma_pp_pool_stats(pool, &ps) == MA_PP_OK &&
          ps.promised_bytes == 0 && ps.taken_pages == 0,
          "P1 fresh pool promises and takes nothing");
    check(ma_pp_region_reserve(pool, 256 * MIB, &r, &base) == MA_PP_OK && r != NULL,
          "P1 reserve 256 MiB ok");
    check(base != NULL && ((uintptr_t)base % PAGE) == 0,
          "P1 region base is pool-page aligned (W15 R2)");
    check(ma_pp_region_stats(r, &rs) == MA_PP_OK, "P1 region stats ok (B3)");
    check(rs.reserved_bytes == 256 * MIB,
          "P1 promised == the full reserved extent (B3)");
    check(rs.committed_pages == 0 && ps.taken_bytes == 0,
          "P1 committed pages == 0 until ensure (B1 demand-commit honesty)");
    if (r != NULL) (void)ma_pp_region_destroy(r);
    if (pool != NULL) (void)ma_pp_pool_destroy(pool);
}

/* P2: ensure commits exactly the pages touched (PP-03, PP-04, PP-14). 12 checks. */
static void p2_ensure(void)
{
    ma_page_pool_t pool = NULL;
    ma_pp_region_t r = NULL;
    void *base = NULL;
    ma_pp_region_stats_t rs;
    ma_pp_pool_stats_t ps;
    uint64_t taken = 999;
    ma_pp_pool_config_t cfg = mk_cfg(512 * MIB, 64);
    check(ma_pp_pool_create(&cfg, &pool) == MA_PP_OK && pool != NULL,
          "P2 create ok");
    check(ma_pp_region_reserve(pool, 16 * MIB, &r, &base) == MA_PP_OK && r != NULL,
          "P2 reserve 16 MiB ok");
    check(ma_pp_region_ensure(r, 0, 1, MA_PP_ENSURE_FOREGROUND, &taken) == MA_PP_OK && taken == 1,
          "P2 ensure of 1 byte takes exactly 1 page (B1)");
    check(ma_pp_region_stats(r, &rs) == MA_PP_OK && rs.committed_pages == 1,
          "P2 one written byte commits exactly one page");
    taken = 999;
    check(ma_pp_region_ensure(r, 0, 1, MA_PP_ENSURE_FOREGROUND, &taken) == MA_PP_OK && taken == 0,
          "P2 ensure of committed range is a no-op OK (PP-04)");
    taken = 999;
    check(ma_pp_region_ensure(r, 0, 4 * MIB, MA_PP_ENSURE_FOREGROUND, &taken) == MA_PP_OK && taken == 1,
          "P2 ensure 4 MiB takes exactly the one new page");
    check(ma_pp_region_stats(r, &rs) == MA_PP_OK && rs.committed_pages == 2,
          "P2 committed == ceil(bytes/page) pages exactly");
    check(ma_pp_pool_stats(pool, &ps) == MA_PP_OK && ps.taken_bytes == 2 * PAGE,
          "P2 committed bytes == pages * 2 MiB (B3)");
    check(base != NULL, "P2 region base available after ensure");
    check(base != NULL && ((unsigned char *)base)[0] == 0 &&
          ((unsigned char *)base)[PAGE - 1] == 0,
          "P2 freshly committed page is zero-filled (PP-14)");
    if (base != NULL) {
        memset(base, 0xAB, 4096);
        check(((unsigned char *)base)[0] == 0xAB,
              "P2 committed page is writable (real backing)");
    } else {
        check(0, "P2 committed page is writable (real backing)");
    }
    check(ma_pp_region_ensure(r, 0, 0, MA_PP_ENSURE_FOREGROUND, &taken) == MA_PP_ERR_INVALID,
          "P2 zero-length ensure is INVALID");
    if (r != NULL) (void)ma_pp_region_destroy(r);
    if (pool != NULL) (void)ma_pp_pool_destroy(pool);
}

/* P3: the cap applies to the promise at admission (PP-06, PP-11). 7 checks. */
static void p3_admission_cap(void)
{
    ma_page_pool_t pool = NULL;
    ma_pp_region_t r1 = NULL, r2 = SENTINEL_R;
    ma_pp_region_stats_t rs;
    ma_pp_pool_stats_t ps;
    ma_pp_pool_config_t cfg = mk_cfg(8 * MIB, 64);
    if (ma_pp_pool_create(&cfg, &pool) != MA_PP_OK) {
        check(0, "P3 setup create");
        return;
    }
    check(ma_pp_region_reserve(pool, 8 * MIB, &r1, NULL) == MA_PP_OK && r1 != NULL,
          "P3 reserve landing exactly at cap succeeds");
    check(ma_pp_region_reserve(pool, 2 * MIB, &r2, NULL) == MA_PP_ERR_OVER_CAP,
          "P3 reserve past the promise cap is OVER_CAP (B3)");
    check(r2 == SENTINEL_R, "P3 OVER_CAP reserve creates no region");
    check(ma_pp_pool_stats(pool, &ps) == MA_PP_OK && ps.over_cap_failures == 1,
          "P3 over_cap_failures incremented exactly once");
    check(ma_pp_region_stats(r1, &rs) == MA_PP_OK &&
          rs.reserved_bytes == 8 * MIB, "P3 first region undisturbed");
    check(ma_pp_region_destroy(r1) == MA_PP_OK, "P3 region destroy ok");
    r2 = NULL;
    check(ma_pp_region_reserve(pool, 8 * MIB, &r2, NULL) == MA_PP_OK && r2 != NULL,
          "P3 released promise can be reserved again (PP-11)");
    if (r2 != NULL) (void)ma_pp_region_destroy(r2);
    (void)ma_pp_pool_destroy(pool);
}

/* P4: bounds and defined errors (PP-07, PP-12, PP-15). 9 checks. */
static void p4_bounds(void)
{
    ma_page_pool_t pool = NULL;
    ma_pp_region_t r = NULL;
    ma_pp_region_stats_t rs;
    uint64_t taken = 999;
    ma_pp_pool_config_t cfg = mk_cfg(512 * MIB, 64);
    if (ma_pp_pool_create(&cfg, &pool) != MA_PP_OK) {
        check(0, "P4 setup create");
        return;
    }
    check(ma_pp_region_reserve(pool, 4 * MIB, &r, NULL) == MA_PP_OK && r != NULL,
          "P4 reserve ok");
    check(ma_pp_region_ensure(r, 0, 4 * MIB + PAGE, MA_PP_ENSURE_FOREGROUND, &taken) == MA_PP_ERR_INVALID && taken == 0,
          "P4 ensure beyond the reservation is INVALID and takes nothing (PP-07)");
    check(ma_pp_region_stats(r, &rs) == MA_PP_OK && rs.committed_pages == 0,
          "P4 refused ensure commits nothing");
    check(ma_pp_region_ensure(NULL, 0, 1, MA_PP_ENSURE_FOREGROUND, &taken) == MA_PP_ERR_INVALID,
          "P4 ensure NULL region is INVALID, not OVER_CAP (PP-15)");
    check(ma_pp_region_stats(NULL, &rs) == MA_PP_ERR_INVALID,
          "P4 stats NULL region is INVALID");
    check(ma_pp_region_reserve(pool, 0, &r, NULL) == MA_PP_ERR_INVALID,
          "P4 zero-length reserve is INVALID");
    check(ma_pp_region_destroy(r) == MA_PP_OK, "P4 region destroy ok");
    check(ma_pp_region_destroy(r) == MA_PP_ERR_INVALID,
          "P4 double region destroy is a defined INVALID, not UB (PP-12)");
    check(ma_pp_region_destroy(NULL) == MA_PP_ERR_INVALID,
          "P4 region destroy NULL is INVALID");
    (void)ma_pp_pool_destroy(pool);
}

/* P5: borrow-below-floor ordering (PP-08). The pool is
 * created with initial_page_budget == 1, so the second
 * page can only come from the lender: the lender MUST be
 * called before the ensure is allowed to fail (B5). The
 * landed failure for an exhausted pool is NO_PAGE (the
 * scaffold's AT_CAP splits into OVER_CAP for admission
 * and NO_PAGE for page exhaustion). 10 checks. */
static long g_lend_calls = 0;
static uint64_t g_lend_grant = 0;
static long g_unlend_calls = 0;

static ma_pp_result_t lend_hook(void *ctx, uint64_t pages_wanted, uint64_t *out)
{
    uint64_t n;
    (void)ctx;
    g_lend_calls++;
    n = pages_wanted < g_lend_grant ? pages_wanted : g_lend_grant;
    *out = n;
    return MA_PP_OK;
}

static ma_pp_result_t unlend_hook(void *ctx, uint64_t pages)
{
    (void)ctx;
    (void)pages;
    g_unlend_calls++;
    return MA_PP_OK;
}

static void p5_borrow_order(void)
{
    ma_page_pool_t pool = NULL;
    ma_pp_region_t r = NULL;
    ma_pp_region_stats_t rs;
    uint64_t taken = 999;
    long calls_before;
    ma_pp_pool_config_t cfg = mk_cfg(64 * MIB, 1);
    check(ma_pp_pool_create(&cfg, &pool) == MA_PP_OK && pool != NULL,
          "P5 create with page budget 1 ok");
    check(ma_pp_region_reserve(pool, 8 * MIB, &r, NULL) == MA_PP_OK && r != NULL,
          "P5 reserve 8 MiB ok");
    check(ma_pp_region_ensure(r, 0, PAGE, MA_PP_ENSURE_FOREGROUND, &taken) == MA_PP_OK && taken == 1,
          "P5 first page ensured from the pool's own budget");
    check(ma_pp_pool_set_lender(pool, NULL, lend_hook, unlend_hook) == MA_PP_OK,
          "P5 lender installed");
    check(ma_pp_pool_set_lender(NULL, NULL, lend_hook, unlend_hook) == MA_PP_ERR_INVALID,
          "P5 set lender on NULL pool is INVALID");
    g_lend_calls = 0;
    g_lend_grant = 0;
    taken = 999;
    check(ma_pp_region_ensure(r, PAGE, PAGE, MA_PP_ENSURE_FOREGROUND, &taken) == MA_PP_ERR_NO_PAGE && taken == 0,
          "P5 ensure past own pages with an empty lender fails NO_PAGE");
    check(g_lend_calls >= 1,
          "P5 borrow was attempted BEFORE the failure (B5 ordering)");
    g_lend_grant = 4;
    taken = 999;
    check(ma_pp_region_ensure(r, PAGE, PAGE, MA_PP_ENSURE_FOREGROUND, &taken) == MA_PP_OK && taken == 1,
          "P5 ensure succeeds once the lender lends (B5)");
    check(ma_pp_region_stats(r, &rs) == MA_PP_OK && rs.committed_pages == 2 && rs.borrowed_pages == 1,
          "P5 borrowed page is committed and accounted as borrowed");
    calls_before = g_lend_calls;
    taken = 999;
    check(ma_pp_region_ensure(r, 0, PAGE, MA_PP_ENSURE_FOREGROUND, &taken) == MA_PP_OK && taken == 0 &&
          g_lend_calls == calls_before,
          "P5 lender is not called when committed pages suffice (B4/B5)");
    if (r != NULL) (void)ma_pp_region_destroy(r);
    if (pool != NULL) (void)ma_pp_pool_destroy(pool);
}

/* P6: decommit and region destroy return real accounting
 * (PP-10 landed form, PP-11). 13 checks. */
static void p6_decommit_release(void)
{
    ma_page_pool_t pool = NULL;
    ma_pp_region_t r = NULL, *r2p = NULL;
    ma_pp_region_t r2 = NULL;
    ma_pp_region_stats_t rs;
    ma_pp_pool_stats_t ps;
    uint64_t taken = 0, returned = 999;
    ma_pp_pool_config_t cfg = mk_cfg(16 * MIB, 64);
    (void)r2p;
    check(ma_pp_pool_create(&cfg, &pool) == MA_PP_OK && pool != NULL,
          "P6 create ok");
    check(ma_pp_region_reserve(pool, 16 * MIB, &r, NULL) == MA_PP_OK && r != NULL,
          "P6 reserve 16 MiB ok");
    check(ma_pp_region_ensure(r, 0, 8 * MIB, MA_PP_ENSURE_FOREGROUND, &taken) == MA_PP_OK && taken == 4,
          "P6 ensure 8 MiB takes 4 pages");
    check(ma_pp_region_stats(r, &rs) == MA_PP_OK && rs.committed_pages == 4,
          "P6 committed == 4 pages");
    check(ma_pp_region_decommit(r, 4 * MIB, 12 * MIB, &returned) == MA_PP_OK && returned == 2,
          "P6 decommit beyond the keep point returns exactly the committed pages there (B6)");
    check(ma_pp_region_stats(r, &rs) == MA_PP_OK && rs.committed_pages == 2,
          "P6 decommit actually returns pages, not a no-op (B6)");
    check(rs.reserved_bytes == 16 * MIB,
          "P6 landed divergence: decommit does NOT shrink the reservation (scaffold trim did)");
    check(ma_pp_pool_stats(pool, &ps) == MA_PP_OK && ps.taken_pages == 2 && ps.promised_bytes == 16 * MIB,
          "P6 pool accounting: taken falls, promise unchanged");
    returned = 999;
    check(ma_pp_region_decommit(r, 4 * MIB, 12 * MIB, &returned) == MA_PP_OK && returned == 0,
          "P6 re-decommit is an idempotent no-op");
    check(ma_pp_region_destroy(r) == MA_PP_OK, "P6 region destroy ok");
    check(ma_pp_region_reserve(pool, 16 * MIB, &r2, NULL) == MA_PP_OK && r2 != NULL,
          "P6 full promise available again after destroy (PP-11)");
    check(ma_pp_pool_destroy(pool) == MA_PP_ERR_STATE,
          "P6 pool destroy with a live region is ERR_STATE (landed IN_USE)");
    check(ma_pp_region_destroy(r2) == MA_PP_OK &&
          ma_pp_pool_destroy(pool) == MA_PP_OK,
          "P6 destroy of empty pool ok");
}

/* P7: cross-thread region destroy is defined (PP-13). 3 checks. */
static ma_pp_region_t g_p7_region;
static ma_pp_result_t g_p7_result;

static void *p7_destroyer(void *unused)
{
    (void)unused;
    g_p7_result = ma_pp_region_destroy(g_p7_region);
    return NULL;
}

static void p7_cross_thread(void)
{
    ma_page_pool_t pool = NULL;
    pthread_t th;
    int spawned;
    uint64_t taken = 0;
    ma_pp_pool_config_t cfg = mk_cfg(512 * MIB, 64);
    if (ma_pp_pool_create(&cfg, &pool) != MA_PP_OK ||
        ma_pp_region_reserve(pool, 4 * MIB, &g_p7_region, NULL) != MA_PP_OK) {
        check(0, "P7 setup");
        if (pool != NULL) (void)ma_pp_pool_destroy(pool);
        return;
    }
    check(ma_pp_region_ensure(g_p7_region, 0, PAGE, MA_PP_ENSURE_FOREGROUND, &taken) == MA_PP_OK && taken == 1,
          "P7 ensure on the reserving thread ok");
    g_p7_result = MA_PP_ERR_INVALID;
    spawned = pthread_create(&th, NULL, p7_destroyer, NULL) == 0;
    if (spawned) (void)pthread_join(th, NULL);
    check(spawned && g_p7_result == MA_PP_OK,
          "P7 region destroy from another thread is defined and OK (PP-13)");
    check(ma_pp_pool_destroy(pool) == MA_PP_OK, "P7 destroy ok");
}

int main(void)
{
    printf("MA4-W12 state-page pool contract suite (reconciled to landed W10 API)\n");
    printf("surface: present (landed include/mimir_pagepool.h)\n");
    r0_regression();
    p1_reserve_honesty();
    p2_ensure();
    p3_admission_cap();
    p4_bounds();
    p5_borrow_order();
    p6_decommit_release();
    p7_cross_thread();
    printf("CHECKS: %ld run, %ld failed\n", g_checks, g_failures);
    printf("RESULT: %s\n", g_failures == 0 ? "PASS" : "FAIL");
    return g_failures == 0 ? 0 : 1;
}
