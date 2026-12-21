/*
 * test_ma5_trylock.c -- evidence test for ALLFIX-L6
 * (the L6 try-lock primitive, MA5-W13 spec in
 * tests/core/NOTES_MA5_W13.md: mimir_platform_global_trylock
 * returning OK / a distinct BUSY / ERROR, lock state
 * untouched on BUSY, paired with the existing global
 * lock/unlock and the Z-076 contention tally).
 *
 * Run standalone via `make test-ma5-trylock` (NOT part of
 * `make test`, whose composition is unchanged). Links the
 * library OBJECTS directly, like test-ma5-snapshot.
 *
 * Legs:
 *  P1 primitive uncontended: trylock -> OK and the lock
 *     is really held (a second try, same thread, the
 *     mutex being non-recursive -> BUSY); after unlock a
 *     fresh try succeeds again.
 *  P2 primitive contended (a second thread holds the
 *     global lock through the ordinary blocking entry):
 *     trylock -> MIMIR_PLATFORM_ERR_BUSY, distinct from
 *     OK and ERR_LOCK; the contention tally moves; the
 *     holder still owns the lock (its unlock succeeds)
 *     and the blocking path is unaffected afterwards.
 *  S1 snapshot_try uncontended == snapshot (byte-exact).
 *  S2 snapshot_try contended -> -2 LOCK_UNAVAILABLE with
 *     *out poison-untouched; poll_try likewise; after the
 *     holder releases, both try variants succeed and
 *     equal their blocking forms byte-exactly.
 *  S3 snapshot_try contract: NULL out / bad id -> -1,
 *     *out untouched (BUSY is -2, never conflated).
 *  H1 shed TRY_LOCK contended -> rc 0 through the
 *     lock-failure channel: spans/bytes 0,
 *     bytes_still_cached (size_t)-1, stop
 *     LOCK_UNAVAILABLE, Z-065 trim tally +1 exactly;
 *     uncontended TRY_LOCK shed afterwards works.
 *
 * Exit status 0 and a final "RESULT: PASS" line only if
 * every check passed.
 */

#define _POSIX_C_SOURCE 200809L

#include "mimir_alloc.h"
#include "mimir_arena_ma5.h"
#include "mimir_stats_j002.h"
#include "../../src/platform/mimir_platform.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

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

/* Holder thread: takes the global lock through the
 * ordinary blocking entry, signals, waits, unlocks. */
static volatile int holder_has_lock = 0;
static volatile int holder_may_release = 0;
static int holder_lock_rc = -99;
static int holder_unlock_rc = -99;

static void *holder_main(void *unused)
{
    (void)unused;
    holder_lock_rc = mimir_platform_global_lock();
    holder_has_lock = 1;
    while (!holder_may_release) {
        /* spin: the main thread is probing try paths */
    }
    holder_unlock_rc = mimir_platform_global_unlock();
    return NULL;
}

int main(void)
{
    struct mimir_arena_stats st, st_try;
    struct mimir_arena_pressure pr, pr_try;
    struct mimir_stats gst;
    struct mimir_shed_request req;
    struct mimir_shed_result res;
    unsigned char poison_s[sizeof st];
    unsigned char poison_p[sizeof pr];
    pthread_t holder;
    uint64_t tally0, tally1, trim0;
    int arena;
    void *warm;

    memset(poison_s, 0xA5, sizeof poison_s);
    memset(poison_p, 0xA5, sizeof poison_p);

    arena = mimir_core_arena_create(0);
    check(arena > 0, "setup arena created");
    if (arena <= 0) {
        printf("RESULT: FAIL CHECKS %d FAILURES %d\n",
               checks, failures);
        return 1;
    }
    warm = mimir_core_arena_alloc((uint32_t)arena, 200);
    check(warm != NULL, "setup warm alloc");

    /* ---------------- P1: primitive, uncontended ------ */
    printf("P1 primitive uncontended\n");
    check(mimir_platform_global_trylock() == MIMIR_PLATFORM_OK,
          "P1 trylock uncontended -> OK");
    check(mimir_platform_global_trylock() ==
          MIMIR_PLATFORM_ERR_BUSY,
          "P1 second try while held -> BUSY (lock really held)");
    check(MIMIR_PLATFORM_ERR_BUSY != MIMIR_PLATFORM_OK &&
          MIMIR_PLATFORM_ERR_BUSY != MIMIR_PLATFORM_ERR_LOCK,
          "P1 BUSY distinct from OK and ERROR");
    check(mimir_platform_global_unlock() == MIMIR_PLATFORM_OK,
          "P1 unlock of the try-held lock -> OK");
    check(mimir_platform_global_trylock() == MIMIR_PLATFORM_OK,
          "P1 trylock after unlock -> OK (state clean)");
    check(mimir_platform_global_unlock() == MIMIR_PLATFORM_OK,
          "P1 second unlock -> OK");

    /* ---------------- S1: snapshot_try == snapshot ---- */
    printf("S1 snapshot_try uncontended\n");
    check(mimir_core_arena_snapshot((uint32_t)arena, &st) == 0,
          "S1 blocking snapshot -> 0");
    memset(&st_try, 0xA5, sizeof st_try);
    check(mimir_core_arena_snapshot_try((uint32_t)arena,
                                        &st_try) == 0,
          "S1 snapshot_try -> 0");
    check(memcmp(&st, &st_try, sizeof st) == 0,
          "S1 snapshot_try byte-identical to snapshot");
    check(mimir_core_arena_pressure_poll((uint32_t)arena,
                                         &pr) == 0,
          "S1 blocking poll -> 0");
    memset(&pr_try, 0xA5, sizeof pr_try);
    check(mimir_core_arena_pressure_poll_try((uint32_t)arena,
                                             &pr_try) == 0,
          "S1 poll_try -> 0");
    check(memcmp(&pr, &pr_try, sizeof pr) == 0,
          "S1 poll_try byte-identical to poll");

    /* ---------------- S3: contract -------------------- */
    printf("S3 try contract violations\n");
    check(mimir_core_arena_snapshot_try((uint32_t)arena,
                                        NULL) == -1,
          "S3 snapshot_try NULL out -> -1");
    memset(&st_try, 0xA5, sizeof st_try);
    check(mimir_core_arena_snapshot_try(9999u, &st_try) == -1,
          "S3 snapshot_try bad id -> -1 (not -2)");
    check(memcmp(&st_try, poison_s, sizeof st_try) == 0,
          "S3 snapshot_try *out untouched on -1");
    memset(&pr_try, 0xA5, sizeof pr_try);
    check(mimir_core_arena_pressure_poll_try(9999u,
                                             &pr_try) == -1,
          "S3 poll_try bad id -> -1 (not -2)");
    check(memcmp(&pr_try, poison_p, sizeof pr_try) == 0,
          "S3 poll_try *out untouched on -1");

    /* ------------- P2/S2/H1: contended ---------------- */
    printf("P2/S2/H1 contended try paths\n");
    check(mimir_core_stats_snapshot(&gst) == 0,
          "setup stats snapshot before contention");
    trim0 = gst.trim_lock_failures;
    tally0 = mimir_platform_lock_contention();
    holder_has_lock = 0;
    holder_may_release = 0;
    check(pthread_create(&holder, NULL, holder_main,
                         NULL) == 0,
          "P2 holder thread created");
    while (!holder_has_lock) {
        /* spin until the holder owns the global lock */
    }
    check(holder_lock_rc == MIMIR_PLATFORM_OK,
          "P2 holder took the blocking lock");
    check(mimir_platform_global_trylock() ==
          MIMIR_PLATFORM_ERR_BUSY,
          "P2 trylock contended -> BUSY");
    memset(&st_try, 0xA5, sizeof st_try);
    check(mimir_core_arena_snapshot_try((uint32_t)arena,
                                        &st_try) == -2,
          "S2 snapshot_try contended -> -2 LOCK_UNAVAILABLE");
    check(memcmp(&st_try, poison_s, sizeof st_try) == 0,
          "S2 snapshot_try *out poison-untouched on BUSY");
    memset(&pr_try, 0xA5, sizeof pr_try);
    check(mimir_core_arena_pressure_poll_try((uint32_t)arena,
                                             &pr_try) == -2,
          "S2 poll_try contended -> -2 LOCK_UNAVAILABLE");
    check(memcmp(&pr_try, poison_p, sizeof pr_try) == 0,
          "S2 poll_try *out poison-untouched on BUSY");
    memset(&req, 0, sizeof req);
    req.arena = (uint32_t)arena;
    req.max_bytes = SIZE_MAX;
    req.flags = MIMIR_SHED_F_TRY_LOCK;
    memset(&res, 0, sizeof res);
    check(mimir_core_shed_retained(&req, &res) == 0,
          "H1 shed TRY_LOCK contended -> rc 0");
    check(res.stop_reason == MIMIR_SHED_LOCK_UNAVAILABLE,
          "H1 stop == LOCK_UNAVAILABLE");
    check(res.spans_released == 0 && res.bytes_released == 0,
          "H1 nothing released on contention");
    check(res.bytes_still_cached == (size_t)-1,
          "H1 bytes_still_cached == (size_t)-1 (G-007)");
    holder_may_release = 1;
    check(pthread_join(holder, NULL) == 0, "P2 holder joined");
    check(holder_unlock_rc == MIMIR_PLATFORM_OK,
          "P2 holder unlock -> OK (BUSY left state untouched)");
    tally1 = mimir_platform_lock_contention();
    check(tally1 > tally0,
          "P2 contention tally moved on BUSY observations");
    check(mimir_core_stats_snapshot(&gst) == 0,
          "H1 stats snapshot after contention");
    check_u64(gst.trim_lock_failures, trim0 + 1,
              "H1 Z-065 trim lock-failure tally +1 exactly");

    /* ------------- after: blocking path unaffected ---- */
    printf("post-contention health\n");
    memset(&st_try, 0xA5, sizeof st_try);
    check(mimir_core_arena_snapshot_try((uint32_t)arena,
                                        &st_try) == 0,
          "post snapshot_try -> 0 after release");
    check(mimir_core_arena_snapshot((uint32_t)arena,
                                    &st) == 0,
          "post blocking snapshot -> 0");
    check(memcmp(&st, &st_try, sizeof st) == 0,
          "post snapshot_try still byte-identical");
    memset(&req, 0, sizeof req);
    req.arena = (uint32_t)arena;
    req.max_bytes = SIZE_MAX;
    req.flags = MIMIR_SHED_F_TRY_LOCK;
    check(mimir_core_shed_retained(&req, &res) == 0 &&
          res.stop_reason != MIMIR_SHED_LOCK_UNAVAILABLE,
          "post shed TRY_LOCK uncontended works");
    {
        void *again = mimir_core_arena_alloc((uint32_t)arena,
                                             200);
        check(again != NULL,
              "post allocator fully usable");
    }

    printf("CHECKS %d FAILURES %d\n", checks, failures);
    printf("RESULT: %s\n", failures == 0 ? "PASS" : "FAIL");
    return failures == 0 ? 0 : 1;
}
