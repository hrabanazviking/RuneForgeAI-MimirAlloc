/*
 * test_ma5_admission.c -- evidence test for slice MA5-W12
 * (MEMORY SWARM crew MA5, slice B: per-arena admission
 * enforcement; slice notes: tests/core/NOTES_MA5_W12.md).
 *
 * Run standalone via `make test-ma5-admission` (NOT part
 * of `make test`, whose composition is unchanged -- the
 * test-ma5-arena pattern).
 *
 * The binary links the library OBJECTS (LIBOBJS) and
 * reads the MA5 arena surface (tests/core/mimir_arena_ma5.h)
 * and the Z-079 budget pair -- all INC-E001-07 shape (b).
 *
 * Method: the cap-drive. A NON-default arena is driven
 * into its configured mapped-bytes cap with workloads
 * whose exact mapping lengths are known from the page
 * size discovered at runtime (large: round_up(page +
 * size, page); small span: exactly one page). The test
 * watches, at quiescent points only:
 *   leg 1 -- admissions up to and including EQUALITY at
 *            the cap, then an honest refusal: NULL,
 *            refused_budget +1 exactly, refused_os
 *            unmoved, mapped frozen; arena 0 untouched;
 *            a second arena with no budget admits freely
 *            while the first sits at its cap;
 *   leg 2 -- the shed-then-rejudge rescue: an over-cap
 *            large admission sheds the arena's OWN
 *            retained EMPTY span (exactly one page of
 *            shed bytes) and is admitted at equality;
 *            a further growth then refuses honestly, and
 *            a reuse-served small allocation is still
 *            served at mapped == budget (cost 0, exempt);
 *   leg 3 -- the pool leg + arena isolation: an over-cap
 *            admission releases the arena's OWN pooled
 *            mapping whole (mapped drops by exactly that
 *            length) and still refuses; a NEIGHBOUR
 *            arena's retained empty span is never shed
 *            by this arena's gate.
 * The global Q-REFUSED-BUDGET tally must rise by exactly
 * the number of refused calls (one per refusal, W6 I6).
 *
 * Exit status 0 and a final "RESULT: PASS" line only if
 * every check passed. Prints only facts it observed.
 */

#define _POSIX_C_SOURCE 200809L

#include "mimir_alloc.h"
#include "mimir_arena_ma5.h"
#include "mimir_budget_z079.h"

#include <stdint.h>
#include <stdio.h>
#include <pthread.h>
#include <unistd.h>

static int failures = 0;
static int checks = 0;

static void check(int condition, const char *label)
{
    checks++;
    printf("  [%s] %s\n", condition ? "ok" : "FAIL", label);
    if (!condition) {
        failures++;
    }
}

static void check_u64(uint64_t got, uint64_t want,
                      const char *label)
{
    checks++;
    printf("  [%s] %s (got %llu, want %llu)\n",
           got == want ? "ok" : "FAIL", label,
           (unsigned long long)got,
           (unsigned long long)want);
    if (got != want) {
        failures++;
    }
}

static uint64_t mapping_len(uint64_t page, uint64_t size)
{
    uint64_t total = page + size;
    return (total + page - 1) / page * page;
}

/* Warm one retained EMPTY, bin-free span of a class in an
 * arena: the block is allocated and freed on a WORKER
 * thread, whose exit drain (Z-029 TSS destructor) returns
 * its TLS-binned blocks to the span -- the exact pattern
 * test_z079_budget.c leg 4 uses, because a span holding
 * blocks in a live thread's TLS bin is never a shed
 * victim. After the join the span is retained, EMPTY,
 * and sheddable. */
struct warm_args { uint32_t arena; size_t size; int ok; };
static void *warm_worker(void *arg)
{
    struct warm_args *w = (struct warm_args *)arg;
    void *p = mimir_core_arena_alloc(w->arena, w->size);
    w->ok = (p != NULL);
    if (p != NULL) {
        mimir_free(p);
    }
    return NULL;
}
static void warm_span(uint32_t arena, size_t size,
                      const char *label)
{
    struct warm_args w;
    pthread_t th;
    w.arena = arena; w.size = size; w.ok = 0;
    check(pthread_create(&th, NULL, warm_worker, &w) == 0,
          label);
    check(pthread_join(th, NULL) == 0, "warm: worker joined");
    check(w.ok, "warm: worker block was admitted");
}

static void snap(uint32_t id, struct mimir_arena_stats *out,
                 const char *label)
{
    check(mimir_core_arena_snapshot(id, out) == 0, label);
}

int main(void)
{
    long ps = sysconf(_SC_PAGESIZE);
    uint64_t page, l1, l2;
    struct mimir_arena_stats sa, sb, sc, sd, se, s0a, s0b;
    int arena_a, arena_b, arena_c, arena_d, arena_e;
    void *p1, *p2, *p3, *q;
    void *s1, *s3, *big, *big2;
    void *d1, *d2, *d3, *d4;
    uint64_t g0, shed_before;

    if (ps <= 0) {
        printf("RESULT: FAIL (no page size)\n");
        return 1;
    }
    page = (uint64_t)ps;
    l1 = mapping_len(page, 5000);       /* one large block */
    l2 = mapping_len(page, 5000 + page);/* one page longer */
    printf("test_ma5_admission: page=%llu L1=%llu L2=%llu\n",
           (unsigned long long)page,
           (unsigned long long)l1,
           (unsigned long long)l2);
    check(l2 == l1 + page, "L2 is exactly one page over L1");

    g0 = mimir_core_budget_failures();
    snap(0, &s0a, "leg0: arena 0 baseline snapshot");

    /* ---------- leg 1: equality, then honest refusal ---- */
    printf("leg 1: drive arena A to its cap (2 large blocks)\n");
    arena_a = mimir_core_arena_create(0);
    check(arena_a > 0, "leg1: arena A created");
    check(mimir_core_arena_configure((uint32_t)arena_a,
                                     2 * l1) == 0,
          "leg1: arena A budget set to 2*L1");
    p1 = mimir_core_arena_alloc((uint32_t)arena_a, 5000);
    check(p1 != NULL, "leg1: first block admitted");
    snap((uint32_t)arena_a, &sa, "leg1: snapshot after block 1");
    check_u64(sa.mapped_bytes, l1, "leg1: mapped == L1");
    p2 = mimir_core_arena_alloc((uint32_t)arena_a, 5000);
    check(p2 != NULL, "leg1: second block admitted AT EQUALITY");
    snap((uint32_t)arena_a, &sa, "leg1: snapshot at cap");
    check_u64(sa.mapped_bytes, 2 * l1, "leg1: mapped == budget");
    check_u64(sa.refused_budget, 0, "leg1: no refusals yet");
    p3 = mimir_core_arena_alloc((uint32_t)arena_a, 5000);
    check(p3 == NULL, "leg1: third block REFUSED (NULL)");
    snap((uint32_t)arena_a, &sa, "leg1: snapshot after refusal");
    check_u64(sa.refused_budget, 1,
              "leg1: refused_budget +1 exactly");
    check_u64(sa.refused_os, 0,
              "leg1: refused_os unmoved (disjoint counters)");
    check_u64(sa.mapped_bytes, 2 * l1,
              "leg1: mapped frozen at the cap");
    check_u64(mimir_core_budget_failures(), g0 + 1,
              "leg1: global tally +1 exactly (partition sum)");
    snap(0, &s0b, "leg1: arena 0 snapshot after A's refusal");
    check_u64(s0b.mapped_bytes, s0a.mapped_bytes,
              "leg1: arena 0 mapped unaffected");
    check_u64(s0b.budget_mapped_bytes, s0a.budget_mapped_bytes,
              "leg1: arena 0 budget unaffected");
    arena_b = mimir_core_arena_create(0);
    check(arena_b > 0, "leg1: arena B created (no budget)");
    q = mimir_core_arena_alloc((uint32_t)arena_b, 5000);
    check(q != NULL,
          "leg1: unbudgeted arena B admits while A is capped");
    snap((uint32_t)arena_b, &sb, "leg1: arena B snapshot");
    check_u64(sb.refused_budget, 0, "leg1: B refused nothing");
    mimir_free(q);
    check(mimir_core_arena_destroy((uint32_t)arena_b) == 0,
          "leg1: arena B destroyed");
    mimir_free(p1);
    mimir_free(p2);
    check(mimir_core_arena_destroy((uint32_t)arena_a) == 0,
          "leg1: arena A destroyed after frees");

    /* ---------- leg 2: shed-then-rejudge rescue --------- */
    printf("leg 2: shed-then-rejudge rescue in arena C\n");
    arena_c = mimir_core_arena_create(3 * page);
    check(arena_c > 0, "leg2: arena C created, budget 3 pages");
    s1 = mimir_core_arena_alloc((uint32_t)arena_c, 64);
    check(s1 != NULL, "leg2: small block 1 admitted (span 1)");
    warm_span((uint32_t)arena_c, 128,
              "leg2: worker warmed span 2 (128-class)");
    snap((uint32_t)arena_c, &sc, "leg2: snapshot, two spans");
    check_u64(sc.mapped_bytes, 2 * page, "leg2: mapped == 2 pages");
    snap((uint32_t)arena_c, &sc, "leg2: snapshot after warm");
    check_u64(sc.mapped_bytes, 2 * page,
              "leg2: freed span retained, mapped unchanged");
    check_u64(sc.cached_bytes, page,
              "leg2: one retained EMPTY span (1 page cached)");
    check_u64(sc.empty_spans, 1, "leg2: empty_spans == 1");
    shed_before = sc.shed_bytes;
    big = mimir_core_arena_alloc((uint32_t)arena_c, (size_t)page);
    check(big != NULL,
          "leg2: over-cap large alloc RESCUED by the shed");
    snap((uint32_t)arena_c, &sc, "leg2: snapshot after rescue");
    check_u64(sc.mapped_bytes, 3 * page,
              "leg2: mapped == budget after shed + admit");
    check_u64(sc.shed_bytes, shed_before + page,
              "leg2: shed exactly one page (stop-at-need)");
    check_u64(sc.empty_spans, 0, "leg2: retained span is gone");
    check_u64(sc.refused_budget, 0, "leg2: rescue was no refusal");
    big2 = mimir_core_arena_alloc((uint32_t)arena_c, (size_t)page);
    check(big2 == NULL, "leg2: next growth REFUSED (NULL)");
    snap((uint32_t)arena_c, &sc, "leg2: snapshot after refusal");
    check_u64(sc.refused_budget, 1,
              "leg2: refused_budget +1 exactly");
    check_u64(sc.refused_os, 0, "leg2: refused_os unmoved");
    check_u64(sc.mapped_bytes, 3 * page,
              "leg2: mapped frozen at the cap");
    s3 = mimir_core_arena_alloc((uint32_t)arena_c, 64);
    check(s3 != NULL,
          "leg2: reuse from a live span served AT the cap");
    snap((uint32_t)arena_c, &sc, "leg2: snapshot after reuse");
    check_u64(sc.mapped_bytes, 3 * page,
              "leg2: reuse grew nothing");
    mimir_free(s1);
    mimir_free(s3);
    mimir_free(big);
    /* Return this thread's TLS-binned blocks of C's spans
     * before the destroy releases them (Z-029 drain). */
    mimir_tls_cache_drain_thread();
    check(mimir_core_arena_destroy((uint32_t)arena_c) == 0,
          "leg2: arena C destroyed after frees");

    /* ---------- leg 3: pool leg + arena isolation ------- */
    printf("leg 3: pool leg sheds OWN pool only (arena D vs E)\n");
    arena_d = mimir_core_arena_create(2 * l1);
    check(arena_d > 0, "leg3: arena D created, budget 2*L1");
    d1 = mimir_core_arena_alloc((uint32_t)arena_d, 5000);
    d2 = mimir_core_arena_alloc((uint32_t)arena_d, 5000);
    check(d1 != NULL && d2 != NULL, "leg3: D filled to its cap");
    mimir_free(d1); /* D's mapping goes to the pool */
    snap((uint32_t)arena_d, &sd, "leg3: D snapshot after free");
    check_u64(sd.mapped_bytes, 2 * l1,
              "leg3: pooled free leaves mapped unchanged");
    check_u64(sd.cached_bytes, l1,
              "leg3: one pooled mapping cached under D");
    arena_e = mimir_core_arena_create(0);
    check(arena_e > 0, "leg3: arena E created");
    warm_span((uint32_t)arena_e, 64,
              "leg3: worker warmed E's span (64-class)");
    /* E now holds a retained EMPTY, bin-free span. */
    snap((uint32_t)arena_e, &se, "leg3: E snapshot");
    check_u64(se.mapped_bytes, page, "leg3: E mapped == 1 page");
    check_u64(se.cached_bytes, page,
              "leg3: E holds a retained EMPTY span");
    shed_before = 0;
    snap((uint32_t)arena_d, &sd, "leg3: D snapshot pre-refusal");
    shed_before = sd.shed_bytes;
    d3 = mimir_core_arena_alloc((uint32_t)arena_d,
                                (size_t)(5000 + page));
    check(d3 == NULL,
          "leg3: longer block REFUSED even after D's pool shed");
    snap((uint32_t)arena_d, &sd, "leg3: D snapshot after refusal");
    check_u64(sd.shed_bytes, shed_before + l1,
              "leg3: pool leg shed exactly D's pooled L1");
    check_u64(sd.mapped_bytes, l1,
              "leg3: D mapped dropped by the shed alone");
    check_u64(sd.refused_budget, 1,
              "leg3: D refused_budget +1 exactly");
    snap((uint32_t)arena_e, &se, "leg3: E snapshot after D shed");
    check_u64(se.mapped_bytes, page,
              "leg3: E's retained span NOT shed by D's gate");
    check_u64(se.cached_bytes, page, "leg3: E cache intact");
    check_u64(se.refused_budget, 0, "leg3: E refused nothing");
    d4 = mimir_core_arena_alloc((uint32_t)arena_d, 5000);
    check(d4 != NULL,
          "leg3: D admits again at equality post-shed");
    snap((uint32_t)arena_d, &sd, "leg3: D snapshot final");
    check_u64(sd.mapped_bytes, 2 * l1, "leg3: D back at its cap");
    mimir_free(d2);
    mimir_free(d4);
    check(mimir_core_arena_destroy((uint32_t)arena_d) == 0,
          "leg3: arena D destroyed");
    check(mimir_core_arena_destroy((uint32_t)arena_e) == 0,
          "leg3: arena E destroyed");

    check_u64(mimir_core_budget_failures(), g0 + 3,
              "total: global tally rose by exactly 3 refusals");
    snap(0, &s0b, "final: arena 0 snapshot");
    check_u64(s0b.mapped_bytes, s0a.mapped_bytes,
              "final: arena 0 mapped unaffected throughout");

    printf("CHECKS: %d run, %d failed\n", checks, failures);
    printf("RESULT: %s\n", failures == 0 ? "PASS" : "FAIL");
    return failures == 0 ? 0 : 1;
}
