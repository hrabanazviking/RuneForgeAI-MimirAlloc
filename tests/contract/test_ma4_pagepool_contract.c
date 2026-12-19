/*
 * test_ma4_pagepool_contract.c -- MA4-W12 contract
 * suite: Surface B, state-page pool.
 *
 * Written against the MA4 page-pool clause scaffold
 * (tests/contract/NOTES_MA4.md, clauses PP-01..PP-15),
 * derived from the shared interface note W7 section 1.2
 * (B1-B6) + Q4 default and the W3 section 4.2 case
 * checklist. The W5 contract document had not landed
 * when this suite was written; the scaffold is marked
 * as such in NOTES_MA4.md.
 *
 * Standalone: NOT part of `make test` (see
 * tests/contract/run_ma4.sh).
 *
 * Weak-symbol discipline as in the arena suite: absent
 * surface = planned checks recorded failed, never
 * green; regression legs run for real on every core.
 *
 * The centre of this suite is B1 honesty: reserve a
 * large region and prove, through the accounting query
 * alone, that committed pages == 0 until ensure.
 */
#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <pthread.h>

#include "mimir_alloc.h"
#include "mimir_ma4_surface.h"

extern int mimir_pagepool_create(size_t cap, size_t max_pages, mimir_pagepool_t **out) __attribute__((weak));
extern int mimir_pagepool_destroy(mimir_pagepool_t *p) __attribute__((weak));
extern int mimir_pagepool_set_lend_hook(mimir_pagepool_t *p, mimir_pagepool_lend_fn fn, void *ctx) __attribute__((weak));
extern int mimir_pagepool_reserve(mimir_pagepool_t *p, size_t bytes, mimir_pool_region_t **out) __attribute__((weak));
extern int mimir_region_ensure(mimir_pool_region_t *r, size_t bytes) __attribute__((weak));
extern void *mimir_region_base(mimir_pool_region_t *r) __attribute__((weak));
extern int mimir_region_query(mimir_pool_region_t *r, struct mimir_region_stats *out) __attribute__((weak));
extern int mimir_region_trim(mimir_pool_region_t *r, size_t keep) __attribute__((weak));
extern int mimir_region_release(mimir_pool_region_t *r) __attribute__((weak));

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

static void fail_planned(long n, const char *phase)
{
    long i;
    for (i = 0; i < n; i++) {
        g_checks++;
        g_failures++;
    }
    printf("FAIL: %s: %ld planned checks failed (pagepool surface absent)\n", phase, n);
}

static int surface_present(void)
{
    return mimir_pagepool_create != NULL && mimir_pagepool_destroy != NULL &&
           mimir_pagepool_set_lend_hook != NULL &&
           mimir_pagepool_reserve != NULL && mimir_region_ensure != NULL &&
           mimir_region_base != NULL && mimir_region_query != NULL &&
           mimir_region_trim != NULL && mimir_region_release != NULL;
}

#define MIB ((size_t)1048576)
#define SENTINEL_R ((mimir_pool_region_t *)(uintptr_t)0x5EEDB10Cu)

/* R0: regression + the contracted page size. 3 checks, always real. */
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
    check(MIMIR_PAGEPOOL_PAGE_BYTES == (size_t)2097152,
          "R0 page size is the contracted 2 MiB (B2)");
}

/* P1: reserve is not take (PP-01, PP-02, PP-05). 8 checks. */
static void p1_reserve_honesty(void)
{
    mimir_pagepool_t *pool = NULL;
    mimir_pool_region_t *r = NULL;
    struct mimir_region_stats st;
    if (!surface_present()) { fail_planned(8, "P1"); return; }
    check(mimir_pagepool_create(0, 64, &pool) == MIMIR_MA4_INVALID,
          "P1 create cap 0 is INVALID (A1)");
    check(mimir_pagepool_create(512 * MIB, 64, NULL) == MIMIR_MA4_INVALID,
          "P1 create NULL out is INVALID");
    check(mimir_pagepool_create(512 * MIB, 64, &pool) == MIMIR_MA4_OK && pool != NULL,
          "P1 create ok");
    check(mimir_pagepool_reserve(pool, 256 * MIB, &r) == MIMIR_MA4_OK && r != NULL,
          "P1 reserve 256 MiB ok");
    check(mimir_region_query(r, &st) == MIMIR_MA4_OK, "P1 region query ok (B3)");
    check(st.promised_bytes == 256 * MIB,
          "P1 promised == the full reserved extent (B3)");
    check(st.committed_pages == 0,
          "P1 committed pages == 0 until ensure (B1 demand-commit honesty)");
    check(st.committed_bytes == 0, "P1 committed bytes == 0 until ensure (B1)");
    if (r != NULL) (void)mimir_region_release(r);
    if (pool != NULL) (void)mimir_pagepool_destroy(pool);
}

/* P2: ensure commits exactly the pages touched (PP-03, PP-04, PP-14). 11 checks. */
static void p2_ensure(void)
{
    mimir_pagepool_t *pool = NULL;
    mimir_pool_region_t *r = NULL;
    struct mimir_region_stats st;
    unsigned char *base;
    if (!surface_present()) { fail_planned(11, "P2"); return; }
    check(mimir_pagepool_create(512 * MIB, 64, &pool) == MIMIR_MA4_OK && pool != NULL,
          "P2 create ok");
    check(mimir_pagepool_reserve(pool, 16 * MIB, &r) == MIMIR_MA4_OK && r != NULL,
          "P2 reserve 16 MiB ok");
    check(mimir_region_ensure(r, 1) == MIMIR_MA4_OK, "P2 ensure first byte ok");
    check(mimir_region_query(r, &st) == MIMIR_MA4_OK && st.committed_pages == 1,
          "P2 one written byte commits exactly one page (B1)");
    check(mimir_region_ensure(r, 1) == MIMIR_MA4_OK,
          "P2 ensure of committed range is a no-op OK (PP-04)");
    check(mimir_region_query(r, &st) == MIMIR_MA4_OK && st.committed_pages == 1,
          "P2 re-ensure commits nothing new");
    check(mimir_region_ensure(r, 4 * MIB) == MIMIR_MA4_OK, "P2 ensure 4 MiB ok");
    check(mimir_region_query(r, &st) == MIMIR_MA4_OK && st.committed_pages == 2,
          "P2 committed == ceil(bytes/page) pages exactly");
    check(st.committed_bytes == 2 * MIMIR_PAGEPOOL_PAGE_BYTES,
          "P2 committed bytes == pages * 2 MiB (B3)");
    base = (unsigned char *)mimir_region_base(r);
    check(base != NULL, "P2 region base available after ensure");
    check(base != NULL && base[0] == 0 &&
          base[MIMIR_PAGEPOOL_PAGE_BYTES - 1] == 0,
          "P2 freshly committed page is zero-filled (PP-14)");
    if (r != NULL) (void)mimir_region_release(r);
    if (pool != NULL) (void)mimir_pagepool_destroy(pool);
}

/* P3: the cap applies to the promise at admission (PP-06). 6 checks. */
static void p3_admission_cap(void)
{
    mimir_pagepool_t *pool = NULL;
    mimir_pool_region_t *r1 = NULL, *r2 = SENTINEL_R;
    struct mimir_region_stats st;
    if (!surface_present()) { fail_planned(6, "P3"); return; }
    if (mimir_pagepool_create(8 * MIB, 64, &pool) != MIMIR_MA4_OK) {
        fail_planned(6, "P3 (setup create failed)");
        return;
    }
    check(mimir_pagepool_reserve(pool, 8 * MIB, &r1) == MIMIR_MA4_OK && r1 != NULL,
          "P3 reserve landing exactly at cap succeeds");
    check(mimir_pagepool_reserve(pool, 2 * MIB, &r2) == MIMIR_MA4_AT_CAP,
          "P3 reserve past the promise cap is AT_CAP (B3)");
    check(r2 == SENTINEL_R, "P3 AT_CAP reserve creates no region");
    check(mimir_region_query(r1, &st) == MIMIR_MA4_OK &&
          st.promised_bytes == 8 * MIB, "P3 first region undisturbed");
    check(mimir_region_release(r1) == MIMIR_MA4_OK, "P3 release ok");
    r2 = NULL;
    check(mimir_pagepool_reserve(pool, 8 * MIB, &r2) == MIMIR_MA4_OK && r2 != NULL,
          "P3 released promise can be reserved again (PP-11)");
    if (r2 != NULL) (void)mimir_region_release(r2);
    (void)mimir_pagepool_destroy(pool);
}

/* P4: bounds and defined errors (PP-07, PP-12, PP-15). 8 checks. */
static void p4_bounds(void)
{
    mimir_pagepool_t *pool = NULL;
    mimir_pool_region_t *r = NULL;
    struct mimir_region_stats st;
    if (!surface_present()) { fail_planned(8, "P4"); return; }
    if (mimir_pagepool_create(512 * MIB, 64, &pool) != MIMIR_MA4_OK) {
        fail_planned(8, "P4 (setup create failed)");
        return;
    }
    check(mimir_pagepool_reserve(pool, 4 * MIB, &r) == MIMIR_MA4_OK && r != NULL,
          "P4 reserve ok");
    check(mimir_region_ensure(r, 4 * MIB + MIMIR_PAGEPOOL_PAGE_BYTES) == MIMIR_MA4_INVALID,
          "P4 ensure beyond the reservation is INVALID (PP-07)");
    check(mimir_region_query(r, &st) == MIMIR_MA4_OK && st.committed_pages == 0,
          "P4 refused ensure commits nothing");
    check(mimir_region_ensure(NULL, 1) == MIMIR_MA4_INVALID,
          "P4 ensure NULL region is INVALID, not AT_CAP (PP-15)");
    check(mimir_region_query(NULL, &st) == MIMIR_MA4_INVALID,
          "P4 query NULL region is INVALID");
    check(mimir_region_release(r) == MIMIR_MA4_OK, "P4 release ok");
    check(mimir_region_release(r) == MIMIR_MA4_INVALID,
          "P4 double release is a defined INVALID, not UB (PP-12)");
    check(mimir_region_release(NULL) == MIMIR_MA4_INVALID,
          "P4 release NULL is INVALID");
    (void)mimir_pagepool_destroy(pool);
}

/* P5: borrow-below-floor ordering (PP-08). The pool is
 * created with max_pages == 1, so the second page can
 * only come from the lend hook: the hook MUST be called
 * before the ensure is allowed to fail (B5). 10 checks. */
static long g_lend_calls = 0;
static size_t g_lend_grant = 0;

static size_t lend_hook(void *ctx, size_t pages_needed)
{
    (void)ctx;
    (void)pages_needed;
    g_lend_calls++;
    return g_lend_grant;
}

static void p5_borrow_order(void)
{
    mimir_pagepool_t *pool = NULL;
    mimir_pool_region_t *r = NULL;
    struct mimir_region_stats st;
    long calls_before;
    if (!surface_present()) { fail_planned(10, "P5"); return; }
    check(mimir_pagepool_create(64 * MIB, 1, &pool) == MIMIR_MA4_OK && pool != NULL,
          "P5 create with max_pages 1 ok");
    check(mimir_pagepool_reserve(pool, 8 * MIB, &r) == MIMIR_MA4_OK && r != NULL,
          "P5 reserve 8 MiB ok");
    check(mimir_region_ensure(r, MIMIR_PAGEPOOL_PAGE_BYTES) == MIMIR_MA4_OK,
          "P5 first page ensured from the pool's own page");
    check(mimir_pagepool_set_lend_hook(pool, lend_hook, NULL) == MIMIR_MA4_OK,
          "P5 lend hook installed");
    g_lend_calls = 0;
    g_lend_grant = 0;
    check(mimir_region_ensure(r, 2 * MIMIR_PAGEPOOL_PAGE_BYTES) == MIMIR_MA4_AT_CAP,
          "P5 ensure past own pages with an empty lender fails AT_CAP");
    check(g_lend_calls >= 1,
          "P5 borrow was attempted BEFORE the failure (B5 ordering)");
    g_lend_grant = 4;
    check(mimir_region_ensure(r, 2 * MIMIR_PAGEPOOL_PAGE_BYTES) == MIMIR_MA4_OK,
          "P5 ensure succeeds once the lender lends (B5)");
    check(mimir_region_query(r, &st) == MIMIR_MA4_OK && st.committed_pages == 2,
          "P5 borrowed page is committed and accounted");
    calls_before = g_lend_calls;
    check(mimir_region_ensure(r, MIMIR_PAGEPOOL_PAGE_BYTES) == MIMIR_MA4_OK &&
          g_lend_calls == calls_before,
          "P5 hook is not called when committed pages suffice (B4/B5)");
    check(mimir_pagepool_set_lend_hook(NULL, lend_hook, NULL) == MIMIR_MA4_INVALID,
          "P5 set hook on NULL pool is INVALID");
    if (r != NULL) (void)mimir_region_release(r);
    if (pool != NULL) (void)mimir_pagepool_destroy(pool);
}

/* P6: trim and release return real accounting (PP-10, PP-11). 12 checks. */
static void p6_trim_release(void)
{
    mimir_pagepool_t *pool = NULL;
    mimir_pool_region_t *r = NULL, *r2 = NULL;
    struct mimir_region_stats st;
    if (!surface_present()) { fail_planned(12, "P6"); return; }
    check(mimir_pagepool_create(16 * MIB, 64, &pool) == MIMIR_MA4_OK && pool != NULL,
          "P6 create ok");
    check(mimir_pagepool_reserve(pool, 16 * MIB, &r) == MIMIR_MA4_OK && r != NULL,
          "P6 reserve 16 MiB ok");
    check(mimir_region_ensure(r, 8 * MIB) == MIMIR_MA4_OK, "P6 ensure 8 MiB ok");
    check(mimir_region_query(r, &st) == MIMIR_MA4_OK && st.committed_pages == 4,
          "P6 committed == 4 pages");
    check(mimir_region_trim(r, 4 * MIB) == MIMIR_MA4_OK, "P6 trim to 4 MiB ok (B6)");
    check(mimir_region_query(r, &st) == MIMIR_MA4_OK && st.committed_pages == 2,
          "P6 trim actually returns pages, not a no-op (B6)");
    check(st.promised_bytes == 4 * MIB, "P6 trim reduces the promise too");
    check(mimir_region_release(r) == MIMIR_MA4_OK, "P6 release ok");
    check(mimir_pagepool_reserve(pool, 16 * MIB, &r2) == MIMIR_MA4_OK && r2 != NULL,
          "P6 full promise available again after release (PP-11)");
    check(mimir_pagepool_destroy(pool) == MIMIR_MA4_IN_USE,
          "P6 destroy with a live region is IN_USE");
    check(mimir_region_release(r2) == MIMIR_MA4_OK, "P6 release second region ok");
    check(mimir_pagepool_destroy(pool) == MIMIR_MA4_OK,
          "P6 destroy of empty pool ok");
}

/* P7: cross-thread release is defined (PP-13). 3 checks. */
static mimir_pool_region_t *g_p7_region;
static int g_p7_result;

static void *p7_releaser(void *unused)
{
    (void)unused;
    g_p7_result = mimir_region_release(g_p7_region);
    return NULL;
}

static void p7_cross_thread(void)
{
    mimir_pagepool_t *pool = NULL;
    pthread_t th;
    int spawned;
    if (!surface_present()) { fail_planned(3, "P7"); return; }
    if (mimir_pagepool_create(512 * MIB, 64, &pool) != MIMIR_MA4_OK ||
        mimir_pagepool_reserve(pool, 4 * MIB, &g_p7_region) != MIMIR_MA4_OK) {
        fail_planned(3, "P7 (setup failed)");
        if (pool != NULL) (void)mimir_pagepool_destroy(pool);
        return;
    }
    check(mimir_region_ensure(g_p7_region, MIMIR_PAGEPOOL_PAGE_BYTES) == MIMIR_MA4_OK,
          "P7 ensure on the reserving thread ok");
    g_p7_result = -99;
    spawned = pthread_create(&th, NULL, p7_releaser, NULL) == 0;
    if (spawned) (void)pthread_join(th, NULL);
    check(spawned && g_p7_result == MIMIR_MA4_OK,
          "P7 release from another thread is defined and OK (PP-13)");
    check(mimir_pagepool_destroy(pool) == MIMIR_MA4_OK, "P7 destroy ok");
}

int main(void)
{
    printf("MA4-W12 state-page pool contract suite\n");
    printf("surface: %s\n", surface_present() ? "present" : "absent");
    r0_regression();
    p1_reserve_honesty();
    p2_ensure();
    p3_admission_cap();
    p4_bounds();
    p5_borrow_order();
    p6_trim_release();
    p7_cross_thread();
    printf("CHECKS: %ld run, %ld failed\n", g_checks, g_failures);
    printf("RESULT: %s\n", g_failures == 0 ? "PASS" : "FAIL");
    return g_failures == 0 ? 0 : 1;
}
