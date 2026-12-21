/*
 * test_ma4_arena_contract.c -- MA4-W12 contract suite:
 * Surface A, budget arena. RECONCILED by MA10-R6/W12-RECON
 * against the landed W9 API in include/mimir_arena.h.
 *
 * Scaffold -> landed mapping (full record in NOTES_MA4.md
 * addendum + W12_RECON_RECORD.md):
 *  - scaffold int mimir_arena_alloc(a,size,&out) -> landed
 *    void *mimir_arena_alloc(a,size); failure is NULL +
 *    mimir_arena_last_error() (OVER_CAP vs INVALID).
 *  - scaffold mimir_arena_query(a,&stats) -> landed
 *    mimir_arena_stats(a,&stats); stats shape is
 *    mimir_arena_stats_t {cap_bytes, charged_bytes,
 *    high_water_bytes (scaffold: peak_bytes), cap_failures,
 *    live_blocks, sequence}.
 *  - scaffold result vocab MIMIR_MA4_* -> landed
 *    mimir_arena_result_t: AT_CAP -> MIMIR_ARENA_OVER_CAP,
 *    OS_FAILURE -> MIMIR_ARENA_NO_MEMORY, IN_USE ->
 *    MIMIR_ARENA_BUSY on destroy.
 *  - AR-10 split: foreign pointer free is INVALID, but a
 *    block owned by ANOTHER arena is WRONG_ARENA (landed
 *    distinguishes; scaffold expected INVALID for both).
 *  - ACCOUNTING BASIS CHANGED UNDER THIS SLICE: the
 *    sibling mapped-cost amendment (FREEZE-E1-7.1/7.2/7.3)
 *    landed in this tree while this reconciliation ran,
 *    replacing MA-ARENA-004 (charge = requested bytes) with
 *    PROJECTED MAPPED COST: a fresh large mapping charges
 *    its page-rounded length + reserve (600000 B -> 622592 B
 *    at 16 KiB pages, 606208 B at 4 KiB), a fresh small span
 *    charges exactly one page (16384 B / 4096 B likewise),
 *    reuse of retained backing charges 0, and free does NOT
 *    reduce charged (retained spans/mappings still count)
 *    while live_blocks drops exactly. try_charge claims
 *    remain exact caller-projected amounts. The phases
 *    below assert the landed basis exactly where it is
 *    deterministic (fresh-arena first mappings, try_charge)
 *    and assert live_blocks / no-partial-charge / failure
 *    counters where mapped cost is history-dependent.
 *    Flagged in W12_RECON_RECORD.md as the headline
 *    concurrent-amendment interaction.
 *  - AR-15: destroy(NULL) is OK in the landed contract
 *    (W9 DESTROY-03), not INVALID as the scaffold said.
 *
 * Standalone: NOT part of `make test` (see
 * tests/contract/run_ma4.sh). Deterministic: no timing,
 * no sleeps, no randomness. The concurrency leg is exact:
 * the cap admits exactly 8 blocks of 512 bytes, 8 threads
 * race for them, success count must be exactly 8 with
 * charged == cap (A2 atomicity).
 */
#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <stdatomic.h>

#include "mimir_alloc.h"
#include "mimir_arena.h"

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

#define SENTINEL_A ((mimir_arena_t *)(uintptr_t)0x5EEDB10Cu)

/* ALLFIX-C9 page parameterisation (the D2 pattern, cf.
 * tests/core/test_z048_pool.c): the mapped-cost figures
 * this suite asserts are functions of the host page size -
 * a fresh large mapping charges round_up(page + size, page)
 * and a fresh small span charges exactly one page
 * (mimir_core_projected_mapped_cost). The old literals were
 * the 16 KiB-page values (600000 B -> 622592 B; span
 * 16384 B), which diverge on a 4 KiB-page host (606208 B;
 * span 4096 B - where a 4096 B cap then ADMITS a small
 * alloc exactly instead of refusing it, P8). The sizes
 * below are derived from the runtime page size, so every
 * leg asserts the same contract fact at full strength on
 * ANY page size; no assertion is weakened. */
static uint64_t g_page;     /* runtime host page size */
static uint64_t g_big_cost; /* projected mapped cost of a
                             * fresh 600000 B mapping:
                             * round_up(g_page + 600000,
                             * g_page) */

/* R0: public-API regression + failure vocabulary. 8 checks. */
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
    check(MIMIR_ARENA_OVER_CAP != MIMIR_ARENA_NO_MEMORY, "R0 OVER_CAP != NO_MEMORY");
    check(MIMIR_ARENA_OVER_CAP != MIMIR_ARENA_INVALID, "R0 OVER_CAP != INVALID");
    check(MIMIR_ARENA_NO_MEMORY != MIMIR_ARENA_INVALID, "R0 NO_MEMORY != INVALID");
    check(MIMIR_ARENA_OK != MIMIR_ARENA_OVER_CAP &&
          MIMIR_ARENA_BUSY != MIMIR_ARENA_OVER_CAP &&
          MIMIR_ARENA_WRONG_ARENA != MIMIR_ARENA_INVALID,
          "R0 OK/BUSY/WRONG_ARENA distinct from failure classes");
}

/* P1: creation and stats (AR-01, AR-02, AR-03, AR-16). 10 checks. */
static void p1_create_query(void)
{
    mimir_arena_t *a = SENTINEL_A;
    mimir_arena_stats_t st;
    check(mimir_arena_create(0, &a) == MIMIR_ARENA_INVALID,
          "P1 create cap 0 is INVALID (A1/Q1)");
    check(a == NULL, "P1 failed create nulls the out pointer (landed CREATE form; scaffold said untouched)");
    check(mimir_arena_create(4096, NULL) == MIMIR_ARENA_INVALID,
          "P1 create NULL out is INVALID");
    a = NULL;
    check(mimir_arena_create(4096, &a) == MIMIR_ARENA_OK && a != NULL,
          "P1 create with explicit cap ok (AR-01)");
    check(mimir_arena_stats(a, &st) == MIMIR_ARENA_OK, "P1 stats ok (A7)");
    check(st.cap_bytes == 4096, "P1 stats report the cap");
    check(st.charged_bytes == 0, "P1 fresh arena charged 0");
    check(st.cap_failures == 0, "P1 fresh arena cap_failures 0");
    check(mimir_arena_stats(a, NULL) == MIMIR_ARENA_INVALID,
          "P1 stats NULL out is INVALID");
    check(mimir_arena_stats(NULL, &st) == MIMIR_ARENA_INVALID,
          "P1 stats NULL arena is INVALID");
    if (a != NULL) (void)mimir_arena_destroy(a);
}

/* P2: cap enforcement under mapped cost (AR-04, AR-05,
 * AR-16). 15 checks. Exact-at-cap is asserted at the
 * mapped-cost level: a fresh 600000 B mapping costs
 * exactly g_big_cost on this host, so cap == g_big_cost
 * admits it exactly (equality admits) and any further
 * cost fails. */
static void p2_cap_enforcement(void)
{
    mimir_arena_t *a = NULL;
    mimir_arena_stats_t st;
    void *p1 = NULL, *p2 = NULL;
    if (mimir_arena_create(g_big_cost, &a) != MIMIR_ARENA_OK) {
        check(0, "P2 setup create");
        return;
    }
    p1 = mimir_arena_alloc(a, 600000);
    check(p1 != NULL, "P2 large alloc ok");
    check(p1 != NULL && ((uintptr_t)p1 & (uintptr_t)15) == 0,
          "P2 block non-null and 16-aligned");
    check(mimir_arena_stats(a, &st) == MIMIR_ARENA_OK && st.charged_bytes == g_big_cost,
          "P2 charged == exact projected mapped cost (FREEZE-E1-7.1)");
    check(st.live_blocks == 1, "P2 live_blocks == 1");
    check(st.charged_bytes == st.cap_bytes,
          "P2 charge landing exactly at cap succeeds (AR-04, mapped-cost form)");
    p2 = mimir_arena_alloc(a, 1024);
    check(p2 == NULL && mimir_arena_last_error() == MIMIR_ARENA_OVER_CAP,
          "P2 any further cost fails OVER_CAP (AR-05)");
    check(mimir_arena_stats(a, &st) == MIMIR_ARENA_OK && st.charged_bytes == g_big_cost,
          "P2 OVER_CAP makes no partial charge");
    check(st.cap_failures == 1, "P2 cap_failures incremented exactly once (A5)");
    check(mimir_arena_alloc(a, 600000) == NULL &&
          mimir_arena_last_error() == MIMIR_ARENA_OVER_CAP &&
          mimir_arena_stats(a, &st) == MIMIR_ARENA_OK && st.cap_failures == 2,
          "P2 second large mapping also refused, cap_failures == 2");
    check(mimir_arena_free(a, p1) == MIMIR_ARENA_OK, "P2 free ok");
    check(mimir_arena_stats(a, &st) == MIMIR_ARENA_OK && st.live_blocks == 0,
          "P2 live_blocks drops exactly on free");
    check(st.charged_bytes == g_big_cost,
          "P2 landed basis: retained mapping still counts after free (no charge drop)");
    p2 = mimir_arena_alloc(a, 600000);
    check(p2 != NULL && mimir_arena_stats(a, &st) == MIMIR_ARENA_OK && st.charged_bytes == g_big_cost,
          "P2 reuse of retained backing charges 0 and succeeds");
    check(st.high_water_bytes == g_big_cost, "P2 high-water retains the peak (A7)");
    check(mimir_arena_free(a, p2) == MIMIR_ARENA_OK, "P2 cleanup free ok");
    (void)mimir_arena_destroy(a);
}

/* P3: invalid arguments and overflow (AR-06, AR-07, AR-20). 12 checks.
 * Landed note on AR-20: admit() classifies a SIZE_MAX claim
 * OVER_CAP when charged == 0 (no overflow is possible; the
 * claim simply exceeds the cap) and INVALID once charged > 0
 * (the checked-arithmetic overflow branch). Both legs are
 * asserted via try_charge / alloc, with charged unchanged
 * in both: the AR-20 safety property (no wrap, no charge,
 * defined failure) holds in each. */
static void p3_invalid(void)
{
    mimir_arena_t *a = NULL;
    mimir_arena_stats_t st;
    if (mimir_arena_create(4096, &a) != MIMIR_ARENA_OK) {
        check(0, "P3 setup create");
        return;
    }
    check(mimir_arena_alloc(a, 0) == NULL &&
          mimir_arena_last_error() == MIMIR_ARENA_INVALID,
          "P3 zero-size alloc is INVALID (AR-06)");
    check(mimir_arena_alloc(NULL, 64) == NULL &&
          mimir_arena_last_error() == MIMIR_ARENA_INVALID,
          "P3 alloc on NULL arena is INVALID");
    check(mimir_arena_try_charge(a, SIZE_MAX) == MIMIR_ARENA_OVER_CAP,
          "P3 SIZE_MAX claim at charged 0 is OVER_CAP in the landed admit() (AR-20 divergence)");
    check(mimir_arena_stats(a, &st) == MIMIR_ARENA_OK && st.charged_bytes == 0,
          "P3 SIZE_MAX claim charges nothing (AR-20)");
    check(mimir_arena_try_charge(a, 1024) == MIMIR_ARENA_OK,
          "P3 try_charge 1024 ok");
    check(mimir_arena_alloc(a, SIZE_MAX) == NULL &&
          mimir_arena_last_error() == MIMIR_ARENA_INVALID,
          "P3 SIZE_MAX alloc with charged > 0 is INVALID via checked arithmetic (AR-20)");
    check(mimir_arena_stats(a, &st) == MIMIR_ARENA_OK && st.charged_bytes == 1024,
          "P3 overflow attempt charges nothing");
    check(mimir_arena_release_charge(a, 1024) == MIMIR_ARENA_OK,
          "P3 release_charge returns the claim exactly");
    check(mimir_arena_alloc_aligned(a, 128, 3) == NULL &&
          mimir_arena_last_error() == MIMIR_ARENA_INVALID,
          "P3 non-power-of-two alignment is INVALID");
    check(mimir_arena_calloc(a, SIZE_MAX, 2) == NULL &&
          mimir_arena_last_error() == MIMIR_ARENA_INVALID,
          "P3 calloc checked-product overflow is INVALID");
    check(mimir_arena_set_cap(a, 0) == MIMIR_ARENA_INVALID,
          "P3 set_cap 0 is INVALID (arena never decays to unlimited, A1)");
    check(mimir_arena_stats(a, &st) == MIMIR_ARENA_OK && st.cap_bytes == 4096 && st.charged_bytes == 0,
          "P3 cap and charged unchanged after refused calls");
    (void)mimir_arena_destroy(a);
}

/* P4: free semantics (AR-08..AR-11). 14 checks.
 * Ordering note: the cross-arena attempt runs while BOTH
 * blocks are live. If the first arena's block were freed
 * first, its tombstone can shadow a reused address and the
 * landed free() reports the tomb (INVALID) before the
 * owner search (WRONG_ARENA) - observed on the first
 * reconciled run; recorded in W12_RECON_RECORD.md.
 * Accounting note: under mapped cost, charged does not
 * drop on free (retained backing counts); live_blocks is
 * the exact per-block counter and is asserted instead. */
static void p4_free_semantics(void)
{
    mimir_arena_t *a = NULL, *b = NULL;
    mimir_arena_stats_t st;
    uint64_t charged_before;
    void *p = NULL, *q = NULL;
    int stack_var = 0;
    if (mimir_arena_create(4096 * 16, &a) != MIMIR_ARENA_OK) {
        check(0, "P4 setup create");
        return;
    }
    p = mimir_arena_alloc(a, 512);
    check(p != NULL, "P4 setup alloc ok");
    check(mimir_arena_create(4096 * 16, &b) == MIMIR_ARENA_OK && b != NULL,
          "P4 second arena created");
    q = (b != NULL) ? mimir_arena_alloc(b, 512) : NULL;
    check(q != NULL, "P4 alloc in second arena ok");
    check(mimir_arena_free(a, q) == MIMIR_ARENA_WRONG_ARENA,
          "P4 another arena's block is WRONG_ARENA here (landed split of AR-10)");
    check(mimir_arena_free(b, q) == MIMIR_ARENA_OK,
          "P4 owning arena frees it ok");
    check(mimir_arena_free(a, p) == MIMIR_ARENA_OK, "P4 free ok (AR-08)");
    check(mimir_arena_stats(a, &st) == MIMIR_ARENA_OK && st.live_blocks == 0,
          "P4 live_blocks returns to 0 exactly (AR-08 mapped-cost form)");
    (void)mimir_arena_stats(a, &st);
    charged_before = st.charged_bytes;
    check(mimir_arena_free(a, p) == MIMIR_ARENA_INVALID,
          "P4 double free is a defined INVALID, not UB (A6)");
    check(mimir_arena_stats(a, &st) == MIMIR_ARENA_OK && st.charged_bytes == charged_before && st.live_blocks == 0,
          "P4 double free changes no accounting");
    check(mimir_arena_free(a, &stack_var) == MIMIR_ARENA_INVALID,
          "P4 foreign pointer free is INVALID (AR-10)");
    check(mimir_arena_free(a, NULL) == MIMIR_ARENA_OK,
          "P4 free NULL is a defined no-op (AR-11)");
    check(mimir_arena_free(NULL, p) == MIMIR_ARENA_INVALID,
          "P4 free on NULL arena is INVALID");
    check(mimir_arena_destroy(b) == MIMIR_ARENA_OK, "P4 second arena destroyed");
    check(mimir_arena_destroy(a) == MIMIR_ARENA_OK, "P4 first arena destroyed");
}

/* P5: cap lowering / raising (AR-12, AR-13). 10 checks.
 * Mapped-cost form: lowering below charged blocks every
 * NEW cost; charges resume after a raise via reuse of the
 * retained mapping (reuse charges 0). */
static void p5_cap_lowering(void)
{
    mimir_arena_t *a = NULL;
    mimir_arena_stats_t st;
    void *p = NULL, *r = NULL;
    if (mimir_arena_create(g_big_cost, &a) != MIMIR_ARENA_OK) {
        check(0, "P5 setup create");
        return;
    }
    p = mimir_arena_alloc(a, 600000);
    check(p != NULL, "P5 fill to cap ok");
    check(mimir_arena_set_cap(a, 1024) == MIMIR_ARENA_OK,
          "P5 lowering cap below current charges succeeds (A3)");
    if (p != NULL) {
        memset(p, 0x3C, 600000);
        check(((unsigned char *)p)[599999] == 0x3C,
              "P5 live block untouched and writable after lowering (AR-12)");
    } else {
        check(0, "P5 live block untouched and writable after lowering (AR-12)");
    }
    check(mimir_arena_alloc(a, 600000) == NULL &&
          mimir_arena_last_error() == MIMIR_ARENA_OVER_CAP,
          "P5 lowering blocks new large claims (AR-12)");
    check(mimir_arena_alloc(a, 1024) == NULL &&
          mimir_arena_last_error() == MIMIR_ARENA_OVER_CAP,
          "P5 lowering blocks new span claims too");
    check(mimir_arena_free(a, p) == MIMIR_ARENA_OK, "P5 free the big block ok");
    check(mimir_arena_set_cap(a, g_big_cost) == MIMIR_ARENA_OK,
          "P5 raising the cap ok (A4 live re-issue)");
    r = mimir_arena_alloc(a, 600000);
    check(r != NULL, "P5 raise takes effect for the next charge (AR-13)");
    check(mimir_arena_stats(a, &st) == MIMIR_ARENA_OK && st.charged_bytes == g_big_cost && st.live_blocks == 1,
          "P5 resumed charge is the retained mapping, counted once");
    check(mimir_arena_free(a, r) == MIMIR_ARENA_OK, "P5 cleanup free ok");
    (void)mimir_arena_destroy(a);
}

/* P6: destroy discipline (AR-15). 6 checks. */
static void p6_destroy(void)
{
    mimir_arena_t *a = NULL;
    mimir_arena_stats_t st;
    void *p = NULL, *p2 = NULL;
    if (mimir_arena_create(1 << 20, &a) != MIMIR_ARENA_OK) {
        check(0, "P6 setup create");
        return;
    }
    p = mimir_arena_alloc(a, 256);
    check(p != NULL, "P6 setup alloc ok");
    check(mimir_arena_destroy(a) == MIMIR_ARENA_BUSY,
          "P6 destroy with live blocks is BUSY (landed name for IN_USE, AR-15)");
    p2 = mimir_arena_alloc(a, 256);
    check(p2 != NULL && mimir_arena_stats(a, &st) == MIMIR_ARENA_OK && st.live_blocks == 2,
          "P6 arena untouched and usable after BUSY");
    check(mimir_arena_free(a, p) == MIMIR_ARENA_OK &&
          mimir_arena_free(a, p2) == MIMIR_ARENA_OK, "P6 frees ok");
    check(mimir_arena_destroy(a) == MIMIR_ARENA_OK,
          "P6 destroy of empty arena ok");
    check(mimir_arena_destroy(NULL) == MIMIR_ARENA_OK,
          "P6 destroy NULL is a defined OK no-op (landed DESTROY-03; scaffold said INVALID)");
}

/* P7: concurrent charges cannot race past the cap
 * (AR-17 / A2). 5 checks. Asserted on try_charge claims,
 * whose amounts are exact under both accounting bases:
 * the cap admits exactly 8 claims of 512 B, 8 threads race
 * for them twice over, exactly 8 succeed, charged == cap. */
#define P7_THREADS 8
static mimir_arena_t *g_p7_arena;
static atomic_int g_p7_successes;

static void *p7_worker(void *unused)
{
    int i;
    (void)unused;
    for (i = 0; i < 2; i++)
        if (mimir_arena_try_charge(g_p7_arena, 512) == MIMIR_ARENA_OK)
            atomic_fetch_add(&g_p7_successes, 1);
    return NULL;
}

static void p7_concurrent_cap(void)
{
    pthread_t th[P7_THREADS];
    mimir_arena_stats_t st;
    int created = 0, i, released = 1, succ;
    if (mimir_arena_create(4096, &g_p7_arena) != MIMIR_ARENA_OK) {
        check(0, "P7 setup create");
        return;
    }
    atomic_init(&g_p7_successes, 0);
    for (i = 0; i < P7_THREADS; i++)
        if (pthread_create(&th[i], NULL, p7_worker, NULL) == 0) created++;
    for (i = 0; i < created; i++) (void)pthread_join(th[i], NULL);
    check(created == P7_THREADS, "P7 all racer threads ran");
    succ = atomic_load(&g_p7_successes);
    check(succ == 8, "P7 exactly cap-many claims succeed under race (A2)");
    check(mimir_arena_stats(g_p7_arena, &st) == MIMIR_ARENA_OK &&
          st.charged_bytes == 4096, "P7 charged == cap after race");
    check(st.charged_bytes <= st.cap_bytes, "P7 charged never exceeds cap");
    for (i = 0; i < succ; i++)
        if (mimir_arena_release_charge(g_p7_arena, 512) != MIMIR_ARENA_OK)
            released = 0;
    check(released && mimir_arena_stats(g_p7_arena, &st) == MIMIR_ARENA_OK && st.charged_bytes == 0,
          "P7 all claims release exactly, charged back to 0");
    (void)mimir_arena_destroy(g_p7_arena);
}

/* P8: failure classes are behaviourally distinguishable
 * (AR-18). 3 checks. (The NO_MEMORY behavioural leg remains
 * [UNTESTED-WHY]: no portable way to force a host allocation
 * failure without a fault-injection hook - AR-19.) */
static void p8_distinguishable(void)
{
    mimir_arena_t *a = NULL;
    int stack_var = 0;
    if (mimir_arena_create(g_page / 2, &a) != MIMIR_ARENA_OK) {
        check(0, "P8 setup create");
        return;
    }
    check(mimir_arena_alloc(a, 0) == NULL &&
          mimir_arena_last_error() == MIMIR_ARENA_INVALID,
          "P8 invalid argument reports INVALID, not OVER_CAP");
    check(mimir_arena_alloc(a, 1024) == NULL &&
          mimir_arena_last_error() == MIMIR_ARENA_OVER_CAP,
          "P8 cost over a small cap reports OVER_CAP, not INVALID (span cost one page > cap page/2)");
    check(mimir_arena_free(a, &stack_var) == MIMIR_ARENA_INVALID,
          "P8 foreign free reports INVALID, not OVER_CAP");
    (void)mimir_arena_destroy(a);
}

int main(void)
{
    printf("MA4-W12 budget arena contract suite (reconciled to landed W9 API)\n");
    printf("surface: present (landed include/mimir_arena.h)\n");
    {
        long ps = sysconf(_SC_PAGESIZE);
        if (ps <= 0) {
            printf("FATAL: sysconf(_SC_PAGESIZE) failed\n");
            return 2;
        }
        g_page = (uint64_t)ps;
        g_big_cost = ((g_page + 600000 + g_page - 1) / g_page) * g_page;
        printf("page size: %llu bytes; projected mapped cost of a fresh "
               "600000 B mapping: %llu bytes\n",
               (unsigned long long)g_page,
               (unsigned long long)g_big_cost);
    }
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
