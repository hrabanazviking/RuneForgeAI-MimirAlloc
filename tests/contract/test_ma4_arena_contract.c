/*
 * test_ma4_arena_contract.c -- MA4-W12 contract suite:
 * Surface A, budget arena.
 *
 * Written against the MA4 arena clause scaffold
 * (tests/contract/NOTES_MA4.md, clauses AR-01..AR-21),
 * derived from the shared interface note W7 section 1.1
 * (A1-A7) + Q1/Q9 defaults and the W3 section 4.2 case
 * checklist. The W4 contract document had not landed
 * when this suite was written; the scaffold is marked
 * as such in NOTES_MA4.md.
 *
 * Standalone: NOT part of `make test` (see
 * tests/contract/run_ma4.sh); the standing gate counts
 * do not move because of it.
 *
 * The surface is referenced through WEAK symbols: on a
 * core without the MA4 implementation every surface
 * phase records its planned checks as failed under a
 * "surface absent" label instead of crashing; the
 * public-API regression leg and the failure-vocabulary
 * leg run for real on every core. Exit 0 and
 * "RESULT: PASS" only if every check passed. A surface
 * that cannot run yet is recorded as failed, never as
 * green (house rule).
 *
 * Determinism: no timing, no sleeps, no randomness.
 * The concurrency leg is exact, not statistical: the
 * cap admits exactly 8 blocks of 512 bytes, 8 threads
 * race for them, and the success count must be exactly
 * 8 with charged == cap (A2 atomicity).
 */
#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <pthread.h>
#include <stdatomic.h>

#include "mimir_alloc.h"
#include "mimir_ma4_surface.h"

extern int mimir_arena_create(size_t cap, mimir_arena_t **out) __attribute__((weak));
extern int mimir_arena_destroy(mimir_arena_t *a) __attribute__((weak));
extern int mimir_arena_alloc(mimir_arena_t *a, size_t size, void **out) __attribute__((weak));
extern int mimir_arena_free(mimir_arena_t *a, void *ptr) __attribute__((weak));
extern int mimir_arena_set_cap(mimir_arena_t *a, size_t cap) __attribute__((weak));
extern int mimir_arena_query(mimir_arena_t *a, struct mimir_arena_stats *out) __attribute__((weak));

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
    printf("FAIL: %s: %ld planned checks failed (arena surface absent)\n", phase, n);
}

static int surface_present(void)
{
    return mimir_arena_create != NULL && mimir_arena_destroy != NULL &&
           mimir_arena_alloc != NULL && mimir_arena_free != NULL &&
           mimir_arena_set_cap != NULL && mimir_arena_query != NULL;
}

#define SENTINEL ((void *)(uintptr_t)0x5EEDB10Cu)

/* R0: public-API regression + failure vocabulary.
 * Runs for real on every core (8 checks). */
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
    p = mimir_calloc(16, 8);
    check(p != NULL, "R0 mimir_calloc non-null");
    if (p != NULL) {
        check(((unsigned char *)p)[0] == 0 && ((unsigned char *)p)[127] == 0,
              "R0 mimir_calloc zeroed");
        mimir_free(p);
    } else {
        check(0, "R0 mimir_calloc zeroed");
    }
    /* Failure classes are distinct values (AR-18, enum leg). */
    check(MIMIR_MA4_AT_CAP != MIMIR_MA4_OS_FAILURE, "R0 AT_CAP != OS_FAILURE");
    check(MIMIR_MA4_AT_CAP != MIMIR_MA4_INVALID, "R0 AT_CAP != INVALID");
    check(MIMIR_MA4_OS_FAILURE != MIMIR_MA4_INVALID, "R0 OS_FAILURE != INVALID");
    check(MIMIR_MA4_OK != MIMIR_MA4_AT_CAP &&
          MIMIR_MA4_OK != MIMIR_MA4_OS_FAILURE &&
          MIMIR_MA4_OK != MIMIR_MA4_INVALID, "R0 OK distinct from failures");
}

/* P1: creation and query (AR-01, AR-02, AR-03, AR-16). 9 checks. */
static void p1_create_query(void)
{
    mimir_arena_t *a = NULL;
    struct mimir_arena_stats st;
    if (!surface_present()) { fail_planned(9, "P1"); return; }
    check(mimir_arena_create(0, &a) == MIMIR_MA4_INVALID,
          "P1 create cap 0 is INVALID (A1/Q1)");
    check(mimir_arena_create(4096, NULL) == MIMIR_MA4_INVALID,
          "P1 create NULL out is INVALID");
    check(mimir_arena_create(4096, &a) == MIMIR_MA4_OK && a != NULL,
          "P1 create with explicit cap ok (AR-01)");
    check(mimir_arena_query(a, &st) == MIMIR_MA4_OK, "P1 query ok (A7)");
    check(st.cap_bytes == 4096, "P1 query reports the cap");
    check(st.charged_bytes == 0, "P1 fresh arena charged 0");
    check(st.cap_failures == 0, "P1 fresh arena cap_failures 0");
    check(mimir_arena_query(a, NULL) == MIMIR_MA4_INVALID,
          "P1 query NULL out is INVALID");
    check(mimir_arena_query(NULL, &st) == MIMIR_MA4_INVALID,
          "P1 query NULL arena is INVALID");
    if (a != NULL) (void)mimir_arena_destroy(a);
}

/* P2: cap enforcement (AR-04, AR-05, AR-16). 14 checks. */
static void p2_cap_enforcement(void)
{
    mimir_arena_t *a = NULL;
    struct mimir_arena_stats st;
    void *p1 = NULL, *p2 = NULL, *p3 = SENTINEL;
    if (!surface_present()) { fail_planned(14, "P2"); return; }
    if (mimir_arena_create(4096, &a) != MIMIR_MA4_OK) {
        fail_planned(14, "P2 (setup create failed)");
        return;
    }
    check(mimir_arena_alloc(a, 1024, &p1) == MIMIR_MA4_OK, "P2 alloc 1024 ok");
    check(p1 != NULL && ((uintptr_t)p1 & (uintptr_t)15) == 0,
          "P2 block non-null and 16-aligned");
    check(mimir_arena_query(a, &st) == MIMIR_MA4_OK && st.charged_bytes == 1024,
          "P2 charged == 1024 after first alloc");
    check(mimir_arena_alloc(a, 3072, &p2) == MIMIR_MA4_OK,
          "P2 charge landing exactly at cap succeeds (AR-04)");
    check(mimir_arena_query(a, &st) == MIMIR_MA4_OK && st.charged_bytes == 4096,
          "P2 charged == cap at cap");
    check(mimir_arena_alloc(a, 1, &p3) == MIMIR_MA4_AT_CAP,
          "P2 cap+1 fails with AT_CAP (AR-05)");
    check(p3 == SENTINEL, "P2 AT_CAP leaves out untouched (no partial)");
    check(mimir_arena_query(a, &st) == MIMIR_MA4_OK && st.charged_bytes == 4096,
          "P2 AT_CAP makes no partial charge");
    check(st.cap_failures == 1, "P2 cap_failures incremented exactly once (A5)");
    check(mimir_arena_free(a, p1) == MIMIR_MA4_OK, "P2 free first block ok");
    check(mimir_arena_query(a, &st) == MIMIR_MA4_OK && st.charged_bytes == 3072,
          "P2 charged drops by exactly the block charge");
    check(mimir_arena_free(a, p2) == MIMIR_MA4_OK, "P2 free second block ok");
    check(mimir_arena_query(a, &st) == MIMIR_MA4_OK && st.charged_bytes == 0,
          "P2 charged back to 0");
    check(st.peak_bytes == 4096, "P2 peak retains the high-water mark (A7)");
    (void)mimir_arena_destroy(a);
}

/* P3: invalid arguments and overflow (AR-06, AR-07, AR-20). 7 checks. */
static void p3_invalid(void)
{
    mimir_arena_t *a = NULL;
    struct mimir_arena_stats st;
    void *p = SENTINEL;
    if (!surface_present()) { fail_planned(7, "P3"); return; }
    if (mimir_arena_create(4096, &a) != MIMIR_MA4_OK) {
        fail_planned(7, "P3 (setup create failed)");
        return;
    }
    check(mimir_arena_alloc(a, 0, &p) == MIMIR_MA4_INVALID,
          "P3 zero-size alloc is INVALID (AR-06)");
    check(mimir_arena_alloc(NULL, 64, &p) == MIMIR_MA4_INVALID,
          "P3 alloc on NULL arena is INVALID");
    check(mimir_arena_alloc(a, 64, NULL) == MIMIR_MA4_INVALID,
          "P3 alloc with NULL out is INVALID");
    check(mimir_arena_alloc(a, SIZE_MAX, &p) == MIMIR_MA4_INVALID,
          "P3 oversize alloc is INVALID, not a charge (AR-20)");
    check(mimir_arena_query(a, &st) == MIMIR_MA4_OK && st.charged_bytes == 0,
          "P3 invalid calls charge nothing");
    check(mimir_arena_set_cap(a, 0) == MIMIR_MA4_INVALID,
          "P3 set_cap 0 is INVALID (arena never decays to unlimited, A1)");
    check(mimir_arena_query(a, &st) == MIMIR_MA4_OK && st.cap_bytes == 4096,
          "P3 cap unchanged after refused set_cap");
    (void)mimir_arena_destroy(a);
}

/* P4: free semantics (AR-08..AR-11). 13 checks. */
static void p4_free_semantics(void)
{
    mimir_arena_t *a = NULL, *b = NULL;
    struct mimir_arena_stats st;
    void *p = NULL, *q = NULL;
    int stack_var = 0;
    if (!surface_present()) { fail_planned(13, "P4"); return; }
    if (mimir_arena_create(4096, &a) != MIMIR_MA4_OK) {
        fail_planned(13, "P4 (setup create failed)");
        return;
    }
    check(mimir_arena_alloc(a, 512, &p) == MIMIR_MA4_OK && p != NULL,
          "P4 setup alloc ok");
    check(mimir_arena_free(a, p) == MIMIR_MA4_OK, "P4 free ok (AR-08)");
    check(mimir_arena_query(a, &st) == MIMIR_MA4_OK && st.charged_bytes == 0,
          "P4 charge returned exactly once");
    check(mimir_arena_free(a, p) == MIMIR_MA4_INVALID,
          "P4 double free is a defined INVALID, not UB (A6)");
    check(mimir_arena_query(a, &st) == MIMIR_MA4_OK && st.charged_bytes == 0,
          "P4 double free changes no accounting");
    check(mimir_arena_free(a, &stack_var) == MIMIR_MA4_INVALID,
          "P4 foreign pointer free is INVALID (AR-10)");
    check(mimir_arena_create(4096, &b) == MIMIR_MA4_OK && b != NULL,
          "P4 second arena created");
    check(mimir_arena_alloc(b, 512, &q) == MIMIR_MA4_OK && q != NULL,
          "P4 alloc in second arena ok");
    check(mimir_arena_free(a, q) == MIMIR_MA4_INVALID,
          "P4 another arena's block is INVALID here (AR-10)");
    check(mimir_arena_free(b, q) == MIMIR_MA4_OK,
          "P4 owning arena frees it ok");
    check(mimir_arena_free(a, NULL) == MIMIR_MA4_OK,
          "P4 free NULL is a defined no-op (AR-11)");
    check(mimir_arena_free(NULL, p) == MIMIR_MA4_INVALID,
          "P4 free on NULL arena is INVALID");
    check(mimir_arena_destroy(b) == MIMIR_MA4_OK, "P4 second arena destroyed");
    (void)mimir_arena_destroy(a);
}

/* P5: cap lowering / raising (AR-12, AR-13). 10 checks. */
static void p5_cap_lowering(void)
{
    mimir_arena_t *a = NULL;
    void *p = NULL, *q = NULL, *r = SENTINEL;
    if (!surface_present()) { fail_planned(10, "P5"); return; }
    if (mimir_arena_create(4096, &a) != MIMIR_MA4_OK) {
        fail_planned(10, "P5 (setup create failed)");
        return;
    }
    check(mimir_arena_alloc(a, 4096, &p) == MIMIR_MA4_OK && p != NULL,
          "P5 fill to cap ok");
    check(mimir_arena_set_cap(a, 1024) == MIMIR_MA4_OK,
          "P5 lowering cap below current charges succeeds (A3)");
    if (p != NULL) {
        memset(p, 0x3C, 4096);
        check(((unsigned char *)p)[4095] == 0x3C,
              "P5 live block untouched and writable after lowering (AR-12)");
    } else {
        check(0, "P5 live block untouched and writable after lowering (AR-12)");
    }
    check(mimir_arena_alloc(a, 1, &r) == MIMIR_MA4_AT_CAP && r == SENTINEL,
          "P5 lowering blocks only new claims (AR-12)");
    check(mimir_arena_free(a, p) == MIMIR_MA4_OK, "P5 free the big block ok");
    check(mimir_arena_alloc(a, 1024, &q) == MIMIR_MA4_OK && q != NULL,
          "P5 charges resume under the lowered cap");
    r = SENTINEL;
    check(mimir_arena_alloc(a, 1, &r) == MIMIR_MA4_AT_CAP && r == SENTINEL,
          "P5 lowered cap is enforced exactly");
    check(mimir_arena_set_cap(a, 8192) == MIMIR_MA4_OK,
          "P5 raising the cap ok (A4 live re-issue)");
    check(mimir_arena_alloc(a, 1024, &r) == MIMIR_MA4_OK && r != SENTINEL,
          "P5 raise takes effect for the next charge (AR-13)");
    check(mimir_arena_free(a, q) == MIMIR_MA4_OK &&
          mimir_arena_free(a, r) == MIMIR_MA4_OK, "P5 cleanup frees ok");
    (void)mimir_arena_destroy(a);
}

/* P6: destroy discipline (AR-15). 6 checks. */
static void p6_destroy(void)
{
    mimir_arena_t *a = NULL;
    struct mimir_arena_stats st;
    void *p = NULL;
    if (!surface_present()) { fail_planned(6, "P6"); return; }
    if (mimir_arena_create(4096, &a) != MIMIR_MA4_OK) {
        fail_planned(6, "P6 (setup create failed)");
        return;
    }
    check(mimir_arena_alloc(a, 256, &p) == MIMIR_MA4_OK && p != NULL,
          "P6 setup alloc ok");
    check(mimir_arena_destroy(a) == MIMIR_MA4_IN_USE,
          "P6 destroy with live blocks is IN_USE (AR-15)");
    check(mimir_arena_query(a, &st) == MIMIR_MA4_OK && st.charged_bytes == 256,
          "P6 arena untouched and usable after IN_USE");
    check(mimir_arena_free(a, p) == MIMIR_MA4_OK, "P6 free ok");
    check(mimir_arena_destroy(a) == MIMIR_MA4_OK,
          "P6 destroy of empty arena ok");
    check(mimir_arena_destroy(NULL) == MIMIR_MA4_INVALID,
          "P6 destroy NULL is INVALID");
}

/* P7: concurrent charges cannot race past the cap (AR-17 / A2). 5 checks. */
#define P7_THREADS 8
static mimir_arena_t *g_p7_arena;
static void *g_p7_ptrs[P7_THREADS * 2];
static atomic_int g_p7_next;
static atomic_int g_p7_successes;

static void *p7_worker(void *unused)
{
    int i;
    (void)unused;
    for (i = 0; i < 2; i++) {
        void *p = NULL;
        if (mimir_arena_alloc(g_p7_arena, 512, &p) == MIMIR_MA4_OK && p != NULL) {
            int slot = atomic_fetch_add(&g_p7_next, 1);
            g_p7_ptrs[slot] = p;
            atomic_fetch_add(&g_p7_successes, 1);
        }
    }
    return NULL;
}

static void p7_concurrent_cap(void)
{
    pthread_t th[P7_THREADS];
    struct mimir_arena_stats st;
    int created = 0, i, all_freed = 1;
    if (!surface_present()) { fail_planned(5, "P7"); return; }
    if (mimir_arena_create(4096, &g_p7_arena) != MIMIR_MA4_OK) {
        fail_planned(5, "P7 (setup create failed)");
        return;
    }
    atomic_init(&g_p7_next, 0);
    atomic_init(&g_p7_successes, 0);
    for (i = 0; i < P7_THREADS; i++)
        if (pthread_create(&th[i], NULL, p7_worker, NULL) == 0) created++;
    for (i = 0; i < created; i++) (void)pthread_join(th[i], NULL);
    check(created == P7_THREADS, "P7 all racer threads ran");
    check(atomic_load(&g_p7_successes) == 8,
          "P7 exactly cap-many charges succeed under race (A2)");
    check(mimir_arena_query(g_p7_arena, &st) == MIMIR_MA4_OK &&
          st.charged_bytes == 4096, "P7 charged == cap after race");
    check(st.charged_bytes <= st.cap_bytes, "P7 charged never exceeds cap");
    for (i = 0; i < atomic_load(&g_p7_next); i++)
        if (mimir_arena_free(g_p7_arena, g_p7_ptrs[i]) != MIMIR_MA4_OK)
            all_freed = 0;
    check(all_freed, "P7 cross-thread frees all ok (A6)");
    (void)mimir_arena_destroy(g_p7_arena);
}

/* P8: failure classes are behaviourally distinguishable
 * (AR-18). 2 checks. (The OS_FAILURE behavioural leg is
 * [UNTESTED-WHY]: no portable way to force an OS failure
 * without a fault-injection hook - NOTES_MA4.md AR-19.) */
static void p8_distinguishable(void)
{
    mimir_arena_t *a = NULL;
    void *p = SENTINEL;
    if (!surface_present()) { fail_planned(2, "P8"); return; }
    if (mimir_arena_create(1024, &a) != MIMIR_MA4_OK) {
        fail_planned(2, "P8 (setup create failed)");
        return;
    }
    check(mimir_arena_alloc(a, 0, &p) == MIMIR_MA4_INVALID,
          "P8 invalid argument reports INVALID, not AT_CAP");
    check(mimir_arena_alloc(a, 1025, &p) == MIMIR_MA4_AT_CAP,
          "P8 over-cap reports AT_CAP, not INVALID");
    (void)mimir_arena_destroy(a);
}

int main(void)
{
    printf("MA4-W12 budget arena contract suite\n");
    printf("surface: %s\n", surface_present() ? "present" : "absent");
    r0_regression();
    p1_create_query();
    p2_cap_enforcement();
    p3_invalid();
    p4_free_semantics();
    p5_cap_lowering();
    p6_destroy();
    p7_concurrent_cap();
    p8_distinguishable();
    printf("CHECKS: %ld run, %ld failed\n", g_checks, g_failures);
    printf("RESULT: %s\n", g_failures == 0 ? "PASS" : "FAIL");
    return g_failures == 0 ? 0 : 1;
}
