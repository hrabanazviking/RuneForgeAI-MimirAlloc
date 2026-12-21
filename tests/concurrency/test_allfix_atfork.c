/*
 * test_allfix_atfork.c -- ALLFIX-ATFORK (ledger B3 / audit R-02):
 * proof for the registered pthread_atfork coverage described in
 * tests/core/NOTES_ALLFIX_ATFORK.md.
 *
 * Legs, in order:
 *   A QUIESCENT FORK: parent allocates small (TLS-cache sizes)
 *     and large (own-mapping) blocks and fills them; fork; the
 *     child verifies the bytes, frees the parent's blocks,
 *     allocates fresh small+large blocks, fills/verifies/frees
 *     them, and _exit(0). The parent asserts exit status 0,
 *     verifies its own copies of the blocks are untouched
 *     (the child's frees act on the child's copy), frees them
 *     itself, and allocates again.
 *   B FORK UNDER CONTENTION: 4 worker threads churn
 *     alloc/fill/free (small sizes plus one periodic large)
 *     while the main thread forks 20 times. Each child runs a
 *     bounded 200-iteration alloc/fill/verify/free cycle and
 *     frees one block the parent allocated before the forks
 *     (each child frees its own copy) and _exit(0). The parent
 *     asserts every child exited 0. A child that inherits a
 *     locked mutex HANGS here: the whole binary runs under an
 *     alarm(90) self-guard and the harness timeout, so a hang
 *     is a visible FAIL, never a silent pass.
 *   C FORK+EXEC (the old L-08 road): fork; the child allocates
 *     one block through the child handlers, then execl
 *     /bin/true. Parent asserts exit status 0.
 *   D NESTED FORK UNDER CONTENTION IN THE CHILD: fork; the
 *     child spawns 2 churn threads, forks a grandchild that
 *     runs a bounded alloc/free cycle and _exit(0); the child
 *     asserts the grandchild's status, joins its threads and
 *     _exit(0). Proves the atfork registration is inherited
 *     and effective in the child process itself.
 *
 * Counting discipline follows the house form (test_d004.c):
 * checks/failures counted in the main process only (children
 * report solely through their exit status, so the printed
 * totals are deterministic), final lines are
 * "CHECKS: n run, m failed" and "RESULT: PASS" iff m == 0.
 * Worker threads count their own unexpected NULLs into an
 * atomic the main thread folds in as checks after join.
 */

#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/types.h>
#include <sys/wait.h>

#include "mimir_alloc.h"

static int checks_run;
static int checks_failed;

#define CHECK(cond, msg) do { \
    checks_run++; \
    if (!(cond)) { \
        checks_failed++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
    } \
} while (0)

static void fill_block(unsigned char *p, size_t n, unsigned seed)
{
    size_t i;
    for (i = 0; i < n; i++) {
        p[i] = (unsigned char)(seed + (unsigned)(i * 31u));
    }
}

static int block_ok(const unsigned char *p, size_t n, unsigned seed)
{
    size_t i;
    for (i = 0; i < n; i++) {
        if (p[i] != (unsigned char)(seed + (unsigned)(i * 31u))) {
            return 0;
        }
    }
    return 1;
}

/* Child-side bounded cycle: returns 0 on success, 1 on any
 * failure. Uses only the allocator + _exit-safe reporting via
 * the return value; the caller _exit()s with it. */
static int child_cycle(void *inherited, size_t inherited_n,
                       unsigned inherited_seed)
{
    int i;
    if (inherited != NULL) {
        if (!block_ok((const unsigned char *)inherited,
                      inherited_n, inherited_seed)) {
            return 1;
        }
        mimir_free(inherited);
    }
    for (i = 0; i < 200; i++) {
        size_t n = 24u + (size_t)(i % 7) * 40u; /* small classes */
        unsigned char *p = (unsigned char *)mimir_malloc(n);
        if (p == NULL) {
            return 1;
        }
        fill_block(p, n, (unsigned)i);
        if (!block_ok(p, n, (unsigned)i)) {
            return 1;
        }
        mimir_free(p);
        if (i % 50 == 0) { /* periodic large (own mapping) */
            unsigned char *big =
                (unsigned char *)mimir_malloc(200000u);
            if (big == NULL) {
                return 1;
            }
            fill_block(big, 4096u, (unsigned)(i + 9));
            if (!block_ok(big, 4096u, (unsigned)(i + 9))) {
                return 1;
            }
            mimir_free(big);
        }
    }
    return 0;
}

static int wait_status(pid_t pid)
{
    int st;
    if (waitpid(pid, &st, 0) < 0) {
        return -1;
    }
    if (!WIFEXITED(st)) {
        return -1;
    }
    return WEXITSTATUS(st);
}

/* ---- leg B/D churn workers -------------------------------- */
static volatile int churn_stop;
static unsigned long churn_nulls;

static void *churn_worker(void *arg)
{
    unsigned iter = 0;
    (void)arg;
    while (!churn_stop) {
        size_t n = 16u + (size_t)(iter % 9u) * 24u;
        unsigned char *p = (unsigned char *)mimir_malloc(n);
        if (p == NULL) {
            __atomic_fetch_add(&churn_nulls, 1UL,
                               __ATOMIC_RELAXED);
        } else {
            fill_block(p, n, iter);
            if (!block_ok(p, n, iter)) {
                __atomic_fetch_add(&churn_nulls, 1UL,
                                   __ATOMIC_RELAXED);
            }
            mimir_free(p);
        }
        if (iter % 97u == 0u) {
            unsigned char *big =
                (unsigned char *)mimir_malloc(150000u);
            if (big == NULL) {
                __atomic_fetch_add(&churn_nulls, 1UL,
                                   __ATOMIC_RELAXED);
            } else {
                fill_block(big, 2048u, iter + 3u);
                mimir_free(big);
            }
        }
        iter++;
    }
    return NULL;
}

int main(void)
{
    /* Self-guard: a wedged child or parent dies loudly. */
    alarm(90);

    /* ---- Leg A: quiescent fork --------------------------- */
    {
        unsigned char *small =
            (unsigned char *)mimir_malloc(64u);
        unsigned char *mid =
            (unsigned char *)mimir_calloc(48u, 4u);
        unsigned char *large =
            (unsigned char *)mimir_malloc(300000u);
        pid_t pid;
        CHECK(small != NULL && mid != NULL && large != NULL,
              "A: parent allocations succeed");
        fill_block(small, 64u, 11u);
        fill_block(large, 8192u, 23u);
        fflush(NULL);
        pid = fork();
        if (pid == 0) {
            int rc = 0;
            if (!block_ok(small, 64u, 11u)) { rc = 1; }
            if (!block_ok(large, 8192u, 23u)) { rc = 1; }
            /* calloc block must still read zero in the child */
            {
                size_t i;
                for (i = 0; i < 192u; i++) {
                    if (mid[i] != 0) { rc = 1; }
                }
            }
            /* free the parent's blocks in the child */
            mimir_free(small);
            mimir_free(mid);
            mimir_free(large);
            /* and allocate fresh ones */
            if (child_cycle(NULL, 0u, 0u) != 0) { rc = 1; }
            _exit(rc);
        }
        CHECK(pid > 0, "A: fork succeeded");
        CHECK(wait_status(pid) == 0,
              "A: child verified, freed parent blocks, allocated");
        CHECK(block_ok(small, 64u, 11u) &&
              block_ok(large, 8192u, 23u),
              "A: parent blocks untouched by the child's frees");
        mimir_free(small);
        mimir_free(mid);
        mimir_free(large);
        {
            void *again = mimir_malloc(128u);
            CHECK(again != NULL,
                  "A: parent allocates normally after fork");
            mimir_free(again);
        }
    }

    /* ---- Leg B: fork under contention --------------------- */
    {
        pthread_t th[4];
        int i, created = 0, forks_ok = 0;
        unsigned char *shared =
            (unsigned char *)mimir_malloc(96u);
        CHECK(shared != NULL, "B: pre-fork block allocated");
        fill_block(shared, 96u, 41u);
        churn_stop = 0;
        churn_nulls = 0;
        for (i = 0; i < 4; i++) {
            if (pthread_create(&th[i], NULL, churn_worker,
                               NULL) == 0) {
                created++;
            }
        }
        CHECK(created == 4, "B: 4 churn threads created");
        for (i = 0; i < 20; i++) {
            pid_t pid;
            fflush(NULL);
            pid = fork();
            if (pid == 0) {
                _exit(child_cycle(shared, 96u, 41u));
            }
            if (pid > 0 && wait_status(pid) == 0) {
                forks_ok++;
            }
        }
        churn_stop = 1;
        for (i = 0; i < created; i++) {
            (void)pthread_join(th[i], NULL);
        }
        CHECK(forks_ok == 20,
              "B: all 20 contention forks' children exited 0");
        CHECK(churn_nulls == 0,
              "B: churn workers saw no NULL/corruption");
        CHECK(block_ok(shared, 96u, 41u),
              "B: pre-fork block intact in the parent");
        mimir_free(shared);
    }

    /* ---- Leg C: fork+exec --------------------------------- */
    {
        pid_t pid;
        fflush(NULL);
        pid = fork();
        if (pid == 0) {
            void *p = mimir_malloc(80u);
            if (p == NULL) { _exit(2); }
            memset(p, 0x5A, 80u);
            mimir_free(p);
            execl("/bin/true", "true", (char *)NULL);
            _exit(3);
        }
        CHECK(pid > 0, "C: fork succeeded");
        CHECK(wait_status(pid) == 0,
              "C: child allocated, then exec'd /bin/true");
    }

    /* ---- Leg D: nested fork under contention in child ----- */
    {
        pid_t pid;
        fflush(NULL);
        pid = fork();
        if (pid == 0) {
            pthread_t th[2];
            int i, created = 0, rc = 0;
            pid_t grand;
            churn_stop = 0;
            churn_nulls = 0;
            for (i = 0; i < 2; i++) {
                if (pthread_create(&th[i], NULL, churn_worker,
                                   NULL) == 0) {
                    created++;
                }
            }
            if (created != 2) { _exit(4); }
            grand = fork();
            if (grand == 0) {
                _exit(child_cycle(NULL, 0u, 0u));
            }
            if (grand < 0 || wait_status(grand) != 0) {
                rc = 5;
            }
            churn_stop = 1;
            for (i = 0; i < created; i++) {
                (void)pthread_join(th[i], NULL);
            }
            if (churn_nulls != 0) { rc = 6; }
            _exit(rc);
        }
        CHECK(pid > 0, "D: fork succeeded");
        CHECK(wait_status(pid) == 0,
              "D: child forked a working grandchild under churn");
    }

    printf("CHECKS: %d run, %d failed\n", checks_run,
           checks_failed);
    if (checks_failed == 0) {
        printf("RESULT: PASS\n");
        return 0;
    }
    printf("RESULT: FAIL\n");
    return 1;
}
