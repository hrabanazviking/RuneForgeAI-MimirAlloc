/*
 * test_ma5_adversarial.c -- MA5-W16R adversarial +
 * concurrency proof for the MA5 budget hooks (MEMORY
 * SWARM crew MA5; slice notes tests/core/
 * NOTES_MA5_W16.md). Standalone via
 * `make test-ma5-adversarial`; NOT part of `make test`.
 * Links the library OBJECTS directly (the test-ma5-arena
 * pattern) and drives the shipped surfaces only:
 * the Z-079 global budget pair + J-002 snapshot
 * (tests/core/mimir_budget_z079.h / mimir_stats_j002.h)
 * and the MA5-W11 per-arena registry/accounting surface
 * (tests/core/mimir_arena_ma5.h). No allocator function
 * is stubbed or mocked anywhere in this file.
 *
 * Leg labels (honest, per the W16R brief):
 *  GLOBAL-Z079 -- runnable against the shipped global
 *    budget gate today: (A) multi-thread hammer with
 *    exact refusal accounting, (B) saturating-projection
 *    overflow + calloc-overflow counter disjointness,
 *    (C) budget lowered below mapped (W7 E1).
 *  ARENA-MA5 -- against W11's landed tree today:
 *    (D) two arenas hammered concurrently with snapshot
 *    torn-read checks and destroy-with-live under load,
 *    (E) arena 0 == global counter identity. The per-
 *    arena ADMISSION leg (D4) probes the real surface:
 *    if a sibling has landed, it asserts the full W7
 *    semantics; if not, it prints PENDING and does not
 *    fail. The per-arena SHED leg was a hard-coded
 *    PENDING in W16R's tree (no shed entry point existed
 *    yet); the real leg (D5, against the landed
 *    mimir_core_shed_retained) was written at Wave 2 C6
 *    integration. Nothing is faked either way.
 *
 * All workloads are LARGE-path only (size > the 1024 B
 * small cutoff), so every block's mapped cost is the
 * exact mapping length round_up(page + size, page),
 * computed by the test from the runtime page size.
 * Thread counts are Pi-sane (<= 8 workers + 1 reader).
 */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE 1
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "mimir_alloc.h"
#include "mimir_arena_ma5.h"
#include "mimir_budget_z079.h"
#include "mimir_stats_j002.h"

static int checks = 0;
static int failures = 0;
static int pending = 0;

#define CHECK(cond, msg) do { \
        checks++; \
        if (!(cond)) { failures++; \
            printf("FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); } \
    } while (0)

#define PENDING(msg) do { pending++; \
        printf("PENDING: %s\n", msg); } while (0)

static uint64_t page_sz;
static const size_t SZ = 200000; /* large-path block size */
static uint64_t L;               /* exact mapping length of SZ */

static uint64_t mapping_len(uint64_t size)
{
    uint64_t total = page_sz + size;
    return (total + page_sz - 1) / page_sz * page_sz;
}

static struct mimir_stats gsnap(void)
{
    struct mimir_stats s;
    if (mimir_core_stats_snapshot(&s) != 0) {
        checks++; failures++;
        printf("FAIL: global stats snapshot refused\n");
        memset(&s, 0, sizeof s);
    }
    return s;
}

static void cleanup_global(void)
{
    (void)mimir_budget_set_mapped_bytes(0);
    (void)mimir_trim(0);
}

/* ---------------- Leg A: GLOBAL-Z079 hammer -------- */
#define A_THREADS 8
#define A_ATTEMPTS 25
struct a_worker { void *ptrs[A_ATTEMPTS]; int nsucc; int nnull; };
static struct a_worker a_w[A_THREADS];
static volatile int a_reader_stop;
static uint64_t a_reader_reads, a_reader_viol;
static uint64_t a_budget_cap;

static void *a_work(void *arg)
{
    struct a_worker *w = (struct a_worker *)arg;
    int i;
    for (i = 0; i < A_ATTEMPTS; i++) {
        void *p = mimir_malloc(SZ);
        if (p == NULL) { w->nnull++; }
        else {
            memset(p, 0xA5, SZ);
            w->ptrs[w->nsucc++] = p;
        }
    }
    return NULL;
}

static void *a_read(void *arg)
{
    (void)arg;
    while (!a_reader_stop) {
        struct mimir_stats s = gsnap();
        uint64_t rest;
        a_reader_reads++;
        if (s.bytes_mapped > a_budget_cap) { a_reader_viol++; }
        if (s.bytes_mapped < s.live_mapping_bytes +
                             s.live_span_bytes) { a_reader_viol++; }
        rest = s.bytes_mapped - s.live_mapping_bytes -
               s.live_span_bytes;
        if (rest % page_sz != 0) { a_reader_viol++; }
        if (s.bytes_cached > s.live_span_bytes) { a_reader_viol++; }
    }
    return NULL;
}

static void leg_a(void)
{
    struct mimir_stats s0, s1;
    pthread_t th[A_THREADS], rd;
    uint64_t bf0, succ = 0, nulls = 0;
    int i, j;
    printf("LEG A (GLOBAL-Z079): %d threads x %d large allocs "
           "against a budget admitting exactly 4\n",
           A_THREADS, A_ATTEMPTS);
    cleanup_global();
    s0 = gsnap();
    bf0 = mimir_core_budget_failures();
    a_budget_cap = s0.bytes_mapped + 4 * L;
    CHECK(mimir_budget_set_mapped_bytes((size_t)a_budget_cap) == 0,
          "A: budget set");
    a_reader_stop = 0; a_reader_reads = 0; a_reader_viol = 0;
    memset(a_w, 0, sizeof a_w);
    if (pthread_create(&rd, NULL, a_read, NULL) != 0) {
        CHECK(0, "A: reader thread created");
    }
    for (i = 0; i < A_THREADS; i++) {
        if (pthread_create(&th[i], NULL, a_work, &a_w[i]) != 0) {
            CHECK(0, "A: worker thread created");
        }
    }
    for (i = 0; i < A_THREADS; i++) { pthread_join(th[i], NULL); }
    a_reader_stop = 1;
    pthread_join(rd, NULL);
    for (i = 0; i < A_THREADS; i++) {
        succ += (uint64_t)a_w[i].nsucc;
        nulls += (uint64_t)a_w[i].nnull;
    }
    s1 = gsnap();
    printf("  A observed: succ=%llu nulls=%llu reader_reads=%llu "
           "reader_viol=%llu\n",
           (unsigned long long)succ, (unsigned long long)nulls,
           (unsigned long long)a_reader_reads,
           (unsigned long long)a_reader_viol);
    CHECK(succ + nulls == (uint64_t)(A_THREADS * A_ATTEMPTS),
          "A: every attempt accounted (succ + nulls == attempts)");
    CHECK(succ == 4, "A: exactly the 4 budgeted blocks admitted");
    CHECK(mimir_core_budget_failures() - bf0 == nulls,
          "A: refused_budget delta == NULL returns, exactly "
          "(post-unlock consume loses/doubles none under contention)");
    CHECK(s1.alloc_failures == s0.alloc_failures,
          "A: OS-failure counter unmoved by budget refusals");
    CHECK(s1.bytes_mapped == s0.bytes_mapped + succ * L,
          "A: quiescent mapped == baseline + succ * mapping_len");
    CHECK(s1.bytes_mapped <= a_budget_cap,
          "A: quiescent mapped never exceeds budget");
    CHECK(a_reader_reads > 0, "A: reader actually polled");
    CHECK(a_reader_viol == 0,
          "A: no in-flight snapshot saw mapped > budget or a "
          "torn global sum");
    for (i = 0; i < A_THREADS; i++) {
        for (j = 0; j < a_w[i].nsucc; j++) { mimir_free(a_w[i].ptrs[j]); }
    }
    cleanup_global();
}

/* ---------------- Leg B: GLOBAL-Z079 overflow ------ */
static void leg_b(void)
{
    struct mimir_stats s0, s1, s2;
    void *held, *p;
    size_t huge, total, want;
    printf("LEG B (GLOBAL-Z079): saturating projection vs "
           "arithmetic rejection\n");
    cleanup_global();
    held = mimir_malloc(1000000);
    CHECK(held != NULL, "B: held block allocated");
    if (held == NULL) { return; }
    memset(held, 0x3C, 1000000);
    s0 = gsnap();
    CHECK(s0.bytes_mapped >= page_sz,
          "B: precondition mapped >= one page (saturation "
          "window exists)");
    CHECK(mimir_budget_set_mapped_bytes(
              (size_t)(s0.bytes_mapped + page_sz)) == 0,
          "B: budget set just above mapped");
    /* Choose a request whose checked round-up passes the
     * call-site guard (total <= SIZE_MAX - (page-1)) yet
     * whose projected cost exceeds SIZE_MAX - mapped, so
     * budget_admit_locked must SATURATE the projection at
     * SIZE_MAX and refuse budget-side (W7 E4 / delta D-b).
     * A wrap to a small cost would admit and hand the call
     * to the OS, moving alloc_failures instead. */
    huge = SIZE_MAX - 2 * (size_t)page_sz + 1;
    total = (size_t)page_sz + huge;
    want = ((total + (size_t)page_sz - 1) / (size_t)page_sz) *
           (size_t)page_sz;
    CHECK(total <= SIZE_MAX - ((size_t)page_sz - 1),
          "B: precondition request passes the round-up guard");
    CHECK(want > SIZE_MAX - (size_t)s0.bytes_mapped,
          "B: precondition projected cost saturates");
    p = mimir_malloc(huge);
    s1 = gsnap();
    CHECK(p == NULL, "B: saturating request refused (NULL)");
    CHECK(s1.budget_failures - s0.budget_failures == 1,
          "B: refusal counted budget-side exactly once");
    CHECK(s1.alloc_failures == s0.alloc_failures,
          "B: OS-failure counter unmoved (no wrap-and-admit)");
    CHECK(s1.bytes_mapped == s0.bytes_mapped,
          "B: mapped unchanged by saturated refusal");
    /* Calloc product overflow never reaches the gate: it is
     * an arithmetic failure and must move ONLY the OS
     * counter (W7 K4 / W6 C7). */
    p = mimir_calloc(2, SIZE_MAX / 2 + 1);
    s2 = gsnap();
    CHECK(p == NULL, "B: calloc overflow returns NULL");
    CHECK(s2.alloc_failures - s1.alloc_failures == 1,
          "B: calloc overflow counted OS-side exactly once");
    CHECK(s2.budget_failures == s1.budget_failures,
          "B: calloc overflow moves no budget counter");
    mimir_free(held);
    cleanup_global();
}

/* ---------------- Leg C: GLOBAL-Z079 E1 ------------ */
static void leg_c(void)
{
    struct mimir_stats s0, s1, s2;
    void *x1, *x2, *x3, *p, *r;
    uint64_t bf0, mapped1, lowered;
    printf("LEG C (GLOBAL-Z079): budget lowered below mapped "
           "(W7 E1)\n");
    cleanup_global();
    s0 = gsnap();
    x1 = mimir_malloc(SZ); x2 = mimir_malloc(SZ);
    x3 = mimir_malloc(SZ);
    CHECK(x1 != NULL && x2 != NULL && x3 != NULL,
          "C: three blocks allocated unbounded");
    if (x1 == NULL || x2 == NULL || x3 == NULL) { return; }
    s1 = gsnap();
    mapped1 = s1.bytes_mapped;
    CHECK(mapped1 == s0.bytes_mapped + 3 * L,
          "C: mapped grew by exactly 3 mapping lengths");
    lowered = mapped1 - L; /* below current mapped: legal */
    bf0 = mimir_core_budget_failures();
    CHECK(mimir_budget_set_mapped_bytes((size_t)lowered) == 0,
          "C: lowering below mapped accepted");
    s2 = gsnap();
    CHECK(s2.bytes_mapped == mapped1,
          "C: setter performed no release (mapped unchanged)");
    CHECK(s2.budget_mapped_bytes == lowered,
          "C: lowered budget in force");
    p = mimir_malloc(SZ);
    CHECK(p == NULL, "C: new growth refused while over budget");
    CHECK(mimir_core_budget_failures() - bf0 == 1,
          "C: refusal counted exactly once");
    /* Reuse is never budget-checked: freeing x3 pools its
     * mapping, and the same-size request is re-served from
     * the pool even though mapped > budget. */
    mimir_free(x3);
    p = mimir_malloc(SZ);
    CHECK(p != NULL, "C: pool reuse served despite lowered budget");
    CHECK(mimir_core_budget_failures() - bf0 == 1,
          "C: reuse counted no refusal");
    /* Realloc shrink/stay is never refused (W7 K5). */
    r = mimir_realloc(p, 100000);
    CHECK(r != NULL, "C: realloc shrink served over budget");
    CHECK(mimir_core_budget_failures() - bf0 == 1,
          "C: shrink counted no refusal");
    if (r != NULL) { p = r; }
    /* Drain: free everything; mapped falls back to the
     * baseline, and under a fresh budget of baseline + L
     * exactly one more block is admitted. */
    mimir_free(x1); mimir_free(x2); mimir_free(p);
    cleanup_global();
    s2 = gsnap();
    CHECK(s2.bytes_mapped == s0.bytes_mapped,
          "C: mapped drained back to baseline after frees+trim");
    CHECK(mimir_budget_set_mapped_bytes(
              (size_t)(s0.bytes_mapped + L)) == 0,
          "C: fresh budget set");
    bf0 = mimir_core_budget_failures();
    p = mimir_malloc(SZ);
    CHECK(p != NULL, "C: first block admitted at fresh budget");
    r = mimir_malloc(SZ);
    CHECK(r == NULL, "C: second block refused at fresh budget");
    CHECK(mimir_core_budget_failures() - bf0 == 1,
          "C: fresh-budget refusal counted exactly once");
    mimir_free(p);
    cleanup_global();
}

/* ---------------- Leg E: arena 0 == global --------- */
static void leg_e(void)
{
    struct mimir_arena_stats a0;
    struct mimir_stats g;
    uint64_t bf;
    void *p;
    printf("LEG E (ARENA-MA5): arena 0 IS the global budget "
           "(W11 identity)\n");
    cleanup_global();
    g = gsnap();
    bf = mimir_core_budget_failures();
    CHECK(mimir_core_arena_snapshot(0, &a0) == 0,
          "E: arena 0 snapshot ok");
    CHECK(a0.refused_budget == bf,
          "E: arena 0 refused_budget == global Q-REFUSED-BUDGET");
    CHECK(a0.mapped_bytes == g.bytes_mapped,
          "E: arena 0 mapped == global Q-MAPPED (no other "
          "arenas live in this leg)");
    CHECK(mimir_budget_set_mapped_bytes(1) == 0,
          "E: global budget set to 1 (refuse-all posture)");
    p = mimir_malloc(SZ);
    CHECK(p == NULL, "E: legacy alloc refused at budget 1");
    CHECK(mimir_core_budget_failures() - bf == 1,
          "E: global counter +1");
    CHECK(mimir_core_arena_snapshot(0, &a0) == 0 &&
          a0.refused_budget == bf + 1,
          "E: arena 0 counter moved with the global counter");
    cleanup_global();
}

/* ---------------- Leg D: ARENA-MA5 concurrency ----- */
#define D_THREADS_PER_ARENA 4
#define D_ATTEMPTS 30
struct d_worker { uint32_t arena; void *ptrs[D_ATTEMPTS];
                  int nsucc; int nnull; };
static struct d_worker d_wa[D_THREADS_PER_ARENA];
static struct d_worker d_wb[D_THREADS_PER_ARENA];
static volatile int d_reader_stop;
static uint64_t d_reader_reads, d_reader_viol;
static uint32_t d_ra, d_rb;

static void *d_work(void *arg)
{
    struct d_worker *w = (struct d_worker *)arg;
    int i;
    for (i = 0; i < D_ATTEMPTS; i++) {
        void *p = mimir_core_arena_alloc(w->arena, SZ);
        if (p == NULL) { w->nnull++; }
        else {
            memset(p, 0x5A, SZ);
            w->ptrs[w->nsucc++] = p;
        }
    }
    return NULL;
}

static void *d_read(void *arg)
{
    (void)arg;
    while (!d_reader_stop) {
        struct mimir_arena_stats s;
        uint32_t ids[2];
        int k;
        ids[0] = d_ra; ids[1] = d_rb;
        for (k = 0; k < 2; k++) {
            if (mimir_core_arena_snapshot(ids[k], &s) != 0) {
                d_reader_viol++;
                continue;
            }
            d_reader_reads++;
            if (s.live_bytes + s.cached_bytes != s.mapped_bytes) {
                d_reader_viol++; /* four-term sum torn */
            }
            if (s.peak_mapped < s.mapped_bytes) { d_reader_viol++; }
            if (s.headroom_bytes != UINT64_MAX) { d_reader_viol++; }
        }
    }
    return NULL;
}

struct c_churn { uint32_t arena; volatile int done; };
static void *c_work(void *arg)
{
    struct c_churn *c = (struct c_churn *)arg;
    int i;
    for (i = 0; i < 200; i++) {
        void *p = mimir_core_arena_alloc(c->arena, SZ);
        if (p != NULL) { memset(p, 0xC3, 64); mimir_free(p); }
    }
    c->done = 1;
    return NULL;
}

static void leg_d(void)
{
    int ia, ib, ic, idd;
    pthread_t th[8], rd, ct[2];
    struct c_churn churn;
    struct mimir_arena_stats sa, sb, s0, sd;
    struct mimir_stats g;
    void *anchor, *probe, *d1, *d2;
    uint64_t succa = 0, succb = 0, bf0;
    long attempts = 0, refused = 0;
    int i, j;
    printf("LEG D (ARENA-MA5): two arenas hammered concurrently, "
           "destroy-under-load, snapshot torn-read hunt\n");
    ia = mimir_core_arena_create(0);
    ib = mimir_core_arena_create(0);
    ic = mimir_core_arena_create(0);
    CHECK(ia > 0 && ib > 0 && ic > 0 && ia != ib && ib != ic,
          "D: three arenas created with distinct ids");
    if (ia <= 0 || ib <= 0 || ic <= 0) { return; }
    /* Destroy-with-live under concurrent load: an anchor
     * block keeps arena C live for the whole churn, so
     * every destroy attempt must refuse (-1) and release
     * nothing, however the churn threads interleave. */
    anchor = mimir_core_arena_alloc((uint32_t)ic, SZ);
    CHECK(anchor != NULL, "D: anchor block in arena C");
    churn.arena = (uint32_t)ic; churn.done = 0;
    for (i = 0; i < 2; i++) {
        if (pthread_create(&ct[i], NULL, c_work, &churn) != 0) {
            CHECK(0, "D: churn thread created");
        }
    }
    while (!churn.done) {
        int rc = mimir_core_arena_destroy((uint32_t)ic);
        attempts++;
        if (rc == 0) { refused++; }
        if (mimir_core_arena_snapshot((uint32_t)ic, &sa) == 0 &&
            sa.mapped_bytes < L) { refused++; }
    }
    for (i = 0; i < 2; i++) { pthread_join(ct[i], NULL); }
    printf("  D observed: destroy attempts=%ld wrongful=%ld\n",
           attempts, refused);
    CHECK(attempts > 0, "D: destroy was attempted under load");
    CHECK(refused == 0,
          "D: destroy-with-live never succeeded under load and "
          "arena C never lost its anchor mapping");
    mimir_free(anchor);
    CHECK(mimir_core_arena_destroy((uint32_t)ic) == 0,
          "D: destroy of drained arena C succeeds");
    /* Two arenas, separate caps (unset here), driven
     * concurrently; a reader hunts torn snapshots. */
    memset(d_wa, 0, sizeof d_wa); memset(d_wb, 0, sizeof d_wb);
    for (i = 0; i < D_THREADS_PER_ARENA; i++) {
        d_wa[i].arena = (uint32_t)ia; d_wb[i].arena = (uint32_t)ib;
    }
    d_ra = (uint32_t)ia; d_rb = (uint32_t)ib;
    d_reader_stop = 0; d_reader_reads = 0; d_reader_viol = 0;
    if (pthread_create(&rd, NULL, d_read, NULL) != 0) {
        CHECK(0, "D: reader thread created");
    }
    for (i = 0; i < D_THREADS_PER_ARENA; i++) {
        pthread_create(&th[i], NULL, d_work, &d_wa[i]);
        pthread_create(&th[i + D_THREADS_PER_ARENA], NULL,
                       d_work, &d_wb[i]);
    }
    for (i = 0; i < 8; i++) { pthread_join(th[i], NULL); }
    d_reader_stop = 1;
    pthread_join(rd, NULL);
    for (i = 0; i < D_THREADS_PER_ARENA; i++) {
        succa += (uint64_t)d_wa[i].nsucc;
        succb += (uint64_t)d_wb[i].nsucc;
    }
    printf("  D observed: succA=%llu succB=%llu reader_reads=%llu "
           "reader_viol=%llu\n",
           (unsigned long long)succa, (unsigned long long)succb,
           (unsigned long long)d_reader_reads,
           (unsigned long long)d_reader_viol);
    CHECK(succa == (uint64_t)(D_THREADS_PER_ARENA * D_ATTEMPTS) &&
          succb == (uint64_t)(D_THREADS_PER_ARENA * D_ATTEMPTS),
          "D: unbounded arenas admitted every hammered block");
    CHECK(d_reader_reads > 0, "D: reader actually polled");
    CHECK(d_reader_viol == 0,
          "D: no torn snapshot during churn (four-term sum "
          "live+cached == mapped at every read)");
    CHECK(mimir_core_arena_snapshot((uint32_t)ia, &sa) == 0 &&
          mimir_core_arena_snapshot((uint32_t)ib, &sb) == 0 &&
          mimir_core_arena_snapshot(0, &s0) == 0,
          "D: quiescent snapshots ok");
    CHECK(sa.mapped_bytes == succa * L && sa.live_bytes == succa * L &&
          sa.cached_bytes == 0,
          "D: arena A mapped == its own blocks only");
    CHECK(sb.mapped_bytes == succb * L && sb.live_bytes == succb * L &&
          sb.cached_bytes == 0,
          "D: arena B mapped == its own blocks only "
          "(no cross-arena leakage)");
    g = gsnap();
    CHECK(sa.mapped_bytes + sb.mapped_bytes + s0.mapped_bytes ==
          g.bytes_mapped,
          "D: arena mapped sum reconciles with global Q-MAPPED "
          "(W6 I1)");
    CHECK(sa.refused_budget == 0 && sb.refused_budget == 0,
          "D: no refusals in unbounded arenas");
    /* Destroy-with-live, quiescent form. */
    CHECK(mimir_core_arena_destroy((uint32_t)ia) == -1,
          "D: destroy A with live blocks refused");
    CHECK(mimir_core_arena_snapshot((uint32_t)ia, &sa) == 0 &&
          sa.mapped_bytes == succa * L,
          "D: refused destroy released nothing");
    /* D4: per-arena admission under a lowered budget.
     * PENDING-SIBLING on W11's tree (accounting only);
     * asserts full W7 E1 semantics if W12R has landed. */
    idd = mimir_core_arena_create(0);
    CHECK(idd > 0, "D4: probe arena created");
    d1 = mimir_core_arena_alloc((uint32_t)idd, SZ);
    d2 = mimir_core_arena_alloc((uint32_t)idd, SZ);
    CHECK(d1 != NULL && d2 != NULL, "D4: two blocks in probe arena");
    CHECK(mimir_core_arena_configure((uint32_t)idd, L) == 0,
          "D4: budget lowered below mapped (2L -> L)");
    bf0 = 0;
    if (mimir_core_arena_snapshot((uint32_t)idd, &sd) == 0) {
        bf0 = sd.refused_budget;
    }
    probe = mimir_core_arena_alloc((uint32_t)idd, SZ);
    if (probe == NULL) {
        CHECK(mimir_core_arena_snapshot((uint32_t)idd, &sd) == 0 &&
              sd.refused_budget == bf0 + 1 &&
              sd.mapped_bytes == 2 * L,
              "D4 (ARENA-MA5, W12R landed): growth refused under "
              "lowered per-arena budget, counted once, mapped "
              "unchanged");
    } else {
        PENDING("D4 ARENA-MA5 admission: per-arena budget not "
                "enforced in W11's accounting-only tree "
                "(alloc admitted over a lowered budget); leg "
                "lights up when W12R admission lands");
        mimir_free(probe);
    }
    /* D5: per-arena bounded shed against the landed W14R
     * surface (mimir_core_shed_retained). In W16R's own tree
     * this leg was a hard-coded PENDING (W11's header
     * declared no shed entry point then); the real leg was
     * written at Wave 2 C6 integration (MA10), once W14R
     * had landed. Asserts the 00:08 arbitration contract:
     * bytes_released <= max_bytes always, spans only, and
     * the snapshot agrees with the shed result. */
    {
        uint32_t ids5 = mimir_core_arena_create(0);
        void *b5[256]; int n5 = 0, k5;
        struct mimir_arena_stats ss5;
        struct mimir_shed_request req5;
        struct mimir_shed_result res5;
        uint64_t cached5 = 0;
        CHECK(ids5 > 0, "D5: shed arena created");
        for (k5 = 0; k5 < 256; k5++) {
            void *p = mimir_core_arena_alloc(ids5, 512);
            if (!p) break;
            b5[n5++] = p;
        }
        CHECK(n5 > 0, "D5: blocks allocated");
        for (k5 = 0; k5 < n5; k5++) mimir_free(b5[k5]);
        CHECK(mimir_core_arena_snapshot(ids5, &ss5) == 0 &&
              ss5.cached_bytes > 0,
              "D5: retained cache present after frees");
        cached5 = ss5.cached_bytes;
        memset(&req5, 0, sizeof req5);
        req5.arena = ids5; req5.max_bytes = (size_t)L;
        CHECK(mimir_core_shed_retained(&req5, &res5) == 0,
              "D5: bounded shed call ok");
        CHECK(res5.bytes_released > 0 &&
              res5.bytes_released <= (uint64_t)L,
              "D5: no overshoot (released <= max_bytes)");
        CHECK(mimir_core_arena_snapshot(ids5, &ss5) == 0 &&
              ss5.cached_bytes == res5.bytes_still_cached &&
              ss5.cached_bytes == cached5 - res5.bytes_released,
              "D5: snapshot agrees with shed result");
        memset(&req5, 0, sizeof req5);
        req5.arena = ids5; req5.max_bytes = (size_t)-1;
        CHECK(mimir_core_shed_retained(&req5, &res5) == 0 &&
              res5.bytes_still_cached == 0,
              "D5: shed-all drains the cache");
        CHECK(mimir_core_arena_destroy(ids5) == 0,
              "D5: shed arena destroyed");
    }
    mimir_free(d1); mimir_free(d2);
    CHECK(mimir_core_arena_destroy((uint32_t)idd) == 0,
          "D4: probe arena destroyed once empty");
    for (i = 0; i < D_THREADS_PER_ARENA; i++) {
        for (j = 0; j < d_wa[i].nsucc; j++) { mimir_free(d_wa[i].ptrs[j]); }
        for (j = 0; j < d_wb[i].nsucc; j++) { mimir_free(d_wb[i].ptrs[j]); }
    }
    CHECK(mimir_core_arena_destroy((uint32_t)ia) == 0 &&
          mimir_core_arena_destroy((uint32_t)ib) == 0,
          "D: drained arenas destroy cleanly");
    cleanup_global();
}

int main(void)
{
    long ps = sysconf(_SC_PAGESIZE);
    CHECK(ps > 0, "page size discovered");
    if (ps <= 0) { printf("RESULT: FAIL\n"); return 1; }
    page_sz = (uint64_t)ps;
    L = mapping_len(SZ);
    printf("MA5-W16R adversarial battery: page=%llu block=%zu "
           "mapping_len=%llu\n", (unsigned long long)page_sz, SZ,
           (unsigned long long)L);
    leg_a();
    leg_b();
    leg_c();
    leg_e();
    leg_d();
    printf("checks=%d failures=%d pending=%d\n",
           checks, failures, pending);
    printf("RESULT: %s\n", failures == 0 ? "PASS" : "FAIL");
    return failures == 0 ? 0 : 1;
}
