/*
 * test_ma5_shed.c -- evidence test for slice MA5-W14
 * (MEMORY SWARM crew MA5, slice D: bounded per-arena shed;
 * design: W10 shed design; binding arbitration:
 * MIMIRALLOC_SWARM_STATE.md 2026-12-19 00:08 EST; slice
 * notes: tests/core/NOTES_MA5_W14.md).
 *
 * Run standalone via `make test-ma5-shed` (NOT part of
 * `make test`, whose composition is unchanged -- the
 * test-i003/test-ma5-arena pattern). The binary links the
 * library OBJECTS plus the I-004 fault-injection shim
 * (lock channel only is armed, for T7), and reads the MA5
 * arena/shed surface through tests/core/mimir_arena_ma5.h
 * -- all INC-E001-07 shape (b).
 *
 * Legs T1..T10 are W10's test obligations, graded against
 * the 00:08 arbitration (NOT the withdrawn brief rule):
 * bytes_released <= max_bytes ALWAYS (stop BEFORE the
 * exceeding span; undershoot < 1 page); max_bytes == 0 is
 * a probe releasing nothing; an empty-cache positive ask
 * is CACHE_EXHAUSTED, never NEED_MET; stop precedence
 * LOCK_UNAVAILABLE -> NEED_MET -> BYTE_BUDGET_SPENT ->
 * CACHE_EXHAUSTED; lock failure reports
 * bytes_still_cached = (size_t)-1 (G-007). T8's admission
 * leg uses the shipped Z-079 global gate on arena 0 (the
 * only admission driver banked in this tree; per-arena
 * admission is W12's slice, not present at this base).
 *
 * Method: single-threaded, every reading at a quiescent
 * point; page size read at runtime, never assumed (this
 * host is 16384). Expected values are measured from the
 * W11 snapshot / global queries before each shed and
 * asserted as exact deltas after it.
 *
 * Exit status 0 and a final "RESULT: PASS" line only if
 * every check passed. Prints only facts it observed.
 */

#define _POSIX_C_SOURCE 200809L

#include "mimir_alloc.h"
#include "mimir_arena_ma5.h"
#include "mimir_stats_j002.h"
#include "mimir_budget_z079.h"
#include "mimir_small_g003.h"
#include "mimir_fault_i004.h"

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

static uint64_t page_g;

static uint64_t mapping_len(uint64_t size)
{
    uint64_t total = page_g + size;
    return (total + page_g - 1) / page_g * page_g;
}

static void *ptrs[512];

/* Allocate nblocks of `size` in `arena` and free them all:
 * the spans they forced stay behind as retained EMPTY
 * spans of that arena (retention bound permitting). */
static void warm(uint32_t arena, size_t size, int nblocks)
{
    int i;
    for (i = 0; i < nblocks; i++) {
        ptrs[i] = mimir_core_arena_alloc(arena, size);
        if (ptrs[i] == NULL) {
            check(0, "warm: arena alloc returned NULL");
            ptrs[i] = NULL;
        }
    }
    for (i = 0; i < nblocks; i++) {
        if (ptrs[i] != NULL) {
            mimir_core_free(ptrs[i]);
            ptrs[i] = NULL;
        }
    }
}

static void snap(uint32_t arena, struct mimir_arena_stats *out)
{
    check(mimir_core_arena_snapshot(arena, out) == 0,
          "snapshot ok");
}

/* T6 probe: the allocator serves this arena normally. */
static void probe_usable(uint32_t arena, const char *where)
{
    void *p = mimir_core_arena_alloc(arena, 128);
    char label[96];
    snprintf(label, sizeof label, "T6 usable after %s", where);
    check(p != NULL, label);
    if (p != NULL) {
        memset(p, 0x7E, 128);
        check(((unsigned char *)p)[0] == 0x7E &&
              ((unsigned char *)p)[127] == 0x7E, label);
        mimir_core_free(p);
    }
}

static int class_index_of(const struct mimir_stats *st, uint64_t size)
{
    int i;
    for (i = 0; i < MIMIR_STATS_CLASS_COUNT; i++) {
        if (st->span_class_size[i] == size) {
            return i;
        }
    }
    return -1;
}

static int pattern_ok(const void *p, size_t n, unsigned char v)
{
    const unsigned char *c = (const unsigned char *)p;
    size_t i;
    for (i = 0; i < n; i++) {
        if (c[i] != v) {
            return 0;
        }
    }
    return 1;
}

int main(void)
{
    long ps = sysconf(_SC_PAGESIZE);
    struct mimir_arena_stats sa, sb, s0;
    struct mimir_stats gst;
    struct mimir_shed_request req;
    struct mimir_shed_result res;
    unsigned char poison[sizeof res];
    int arena_a, arena_b, arena_c;
    uint64_t cache_a0, cache_b0, mapped0, retained0;
    unsigned long retired0;
    int rc;

    if (ps <= 0) {
        printf("RESULT: FAIL (no page size)\n");
        return 1;
    }
    page_g = (uint64_t)ps;
    printf("test_ma5_shed: page=%llu\n",
           (unsigned long long)page_g);

    arena_a = mimir_core_arena_create(0);
    arena_b = mimir_core_arena_create(0);
    check(arena_a > 0, "arena A created");
    check(arena_b > 0, "arena B created");
    if (arena_a <= 0 || arena_b <= 0) {
        printf("RESULT: FAIL (no arenas) CHECKS %d FAILURES %d\n",
               checks, failures);
        return 1;
    }

    /* ---------------- T10: contract violations -------- */
    printf("T10 contract violations\n");
    memset(poison, 0xA5, sizeof poison);
    memset(&req, 0, sizeof req);
    req.arena = (uint32_t)arena_a;
    req.max_bytes = SIZE_MAX;
    retained0 = (uint64_t)mimir_core_retained_bytes();
    memset(&res, 0xA5, sizeof res);
    check(mimir_core_shed_retained(NULL, &res) == -1,
          "T10 NULL req -> -1");
    check(mimir_core_shed_retained(&req, NULL) == -1,
          "T10 NULL out -> -1");
    check(memcmp(&res, poison, sizeof res) == 0,
          "T10 out untouched by NULL calls");
    req.arena = 999;
    memset(&res, 0xA5, sizeof res);
    check(mimir_core_shed_retained(&req, &res) == -1,
          "T10 arena 999 -> -1");
    check(memcmp(&res, poison, sizeof res) == 0,
          "T10 out untouched (bad arena)");
    arena_c = mimir_core_arena_create(0);
    check(arena_c > 0, "T10 arena C created");
    check(mimir_core_arena_destroy((uint32_t)arena_c) == 0,
          "T10 arena C destroyed (empty)");
    req.arena = (uint32_t)arena_c;
    memset(&res, 0xA5, sizeof res);
    check(mimir_core_shed_retained(&req, &res) == -1,
          "T10 destroyed arena -> -1");
    check(memcmp(&res, poison, sizeof res) == 0,
          "T10 out untouched (destroyed arena)");
    req.arena = (uint32_t)arena_a;
    req.flags = (uint32_t)1u << 5;
    memset(&res, 0xA5, sizeof res);
    check(mimir_core_shed_retained(&req, &res) == -1,
          "T10 unassigned flag bit -> -1");
    check(memcmp(&res, poison, sizeof res) == 0,
          "T10 out untouched (bad flag)");
    req.flags = MIMIR_SHED_F_INCLUDE_POOL;
    memset(&res, 0xA5, sizeof res);
    check(mimir_core_shed_retained(&req, &res) == -1,
          "T10 INCLUDE_POOL -> -1 (no per-arena pool lists in this tree)");
    check(memcmp(&res, poison, sizeof res) == 0,
          "T10 out untouched (INCLUDE_POOL)");
    req.flags = MIMIR_SHED_F_TRY_LOCK;
    memset(&res, 0xA5, sizeof res);
    /* ALLFIX-L6: the L6 try-lock primitive now exists, so
     * TRY_LOCK is a supported flag, not a violation: an
     * uncontended try shed of the empty arena A behaves
     * exactly like the blocking form (rc 0, nothing
     * released, CACHE_EXHAUSTED). The contended leg lives
     * in test_ma5_trylock (T-shed). */
    check(mimir_core_shed_retained(&req, &res) == 0,
          "T10 TRY_LOCK uncontended -> 0 (ALLFIX-L6)");
    check(res.spans_released == 0 && res.bytes_released == 0 &&
          res.bytes_still_cached == 0 &&
          res.stop_reason == MIMIR_SHED_CACHE_EXHAUSTED,
          "T10 TRY_LOCK result == blocking form on empty cache");
    req.flags = 0;
    req.flags = 0;
    req.reserved = 1;
    memset(&res, 0xA5, sizeof res);
    check(mimir_core_shed_retained(&req, &res) == -1,
          "T10 reserved != 0 -> -1");
    req.reserved = 0;
    check_u64((uint64_t)mimir_core_retained_bytes(), retained0,
              "T10 nothing released by any violation");

    /* ---------------- T1: full shed reconciliation ---- */
    printf("T1 snapshot reconciliation\n");
    warm((uint32_t)arena_a, 256, 150);
    warm((uint32_t)arena_a, 512, 100);
    warm((uint32_t)arena_a, 1024, 60);
    warm((uint32_t)arena_b, 768, 60);
    snap((uint32_t)arena_a, &sa);
    snap((uint32_t)arena_b, &sb);
    cache_a0 = sa.cached_bytes;
    cache_b0 = sb.cached_bytes;
    check(cache_a0 > 0 && sa.empty_spans >= 3,
          "T1 arena A warmed (>= 3 classes retained)");
    check_u64(cache_a0, sa.empty_spans * page_g,
              "T1 A cached == empty_spans x page");
    check(cache_b0 > 0, "T1 arena B warmed");
    mapped0 = (uint64_t)mimir_core_mapped_bytes();
    retained0 = (uint64_t)mimir_core_retained_bytes();
    retired0 = mimir_audit_span_retired;
    memset(&req, 0, sizeof req);
    req.arena = (uint32_t)arena_a;
    req.max_bytes = SIZE_MAX;
    rc = mimir_core_shed_retained(&req, &res);
    check(rc == 0, "T1 shed rc 0");
    check_u64((uint64_t)res.bytes_released, cache_a0,
              "T1 bytes_released == A cache before");
    check_u64((uint64_t)res.spans_released, sa.empty_spans,
              "T1 spans_released == A empty spans before");
    check_u64((uint64_t)res.bytes_released,
              (uint64_t)res.spans_released * page_g,
              "T1 bytes == spans x page");
    check_u64((uint64_t)res.bytes_still_cached, 0,
              "T1 bytes_still_cached == 0");
    check(res.stop_reason == MIMIR_SHED_CACHE_EXHAUSTED,
          "T1 stop == CACHE_EXHAUSTED (SIZE_MAX ask, drained)");
    snap((uint32_t)arena_a, &sa);
    check_u64(sa.cached_bytes, 0, "T1 A cache 0 after");
    snap((uint32_t)arena_b, &sb);
    check_u64(sb.cached_bytes, cache_b0,
              "T1 B cache unchanged to the byte");
    check_u64(mapped0 - (uint64_t)mimir_core_mapped_bytes(),
              cache_a0, "T1 Q-MAPPED dropped by bytes_released");
    check_u64(retained0 - (uint64_t)mimir_core_retained_bytes(),
              cache_a0, "T1 Q-RETAINED dropped by bytes_released");
    check_u64((uint64_t)(mimir_audit_span_retired - retired0),
              (uint64_t)res.spans_released,
              "T1 span_retired delta == spans_released");
    /* Empty-cache positive ask: CACHE_EXHAUSTED, never NEED_MET. */
    rc = mimir_core_shed_retained(&req, &res);
    check(rc == 0 && res.spans_released == 0 &&
          res.bytes_released == 0 && res.bytes_still_cached == 0 &&
          res.stop_reason == MIMIR_SHED_CACHE_EXHAUSTED,
          "T1 empty-cache positive ask == CACHE_EXHAUSTED");
    /* Empty-cache zero ask: the one NEED_MET-by-precedence case. */
    req.max_bytes = 0;
    rc = mimir_core_shed_retained(&req, &res);
    check(rc == 0 && res.bytes_released == 0 &&
          res.stop_reason == MIMIR_SHED_NEED_MET,
          "T1 empty-cache zero ask == NEED_MET (precedence)");
    probe_usable((uint32_t)arena_a, "T1");

    /* ---------------- T2: bounded steps --------------- */
    printf("T2 bounded-step proof\n");
    warm((uint32_t)arena_a, 256, 150);
    snap((uint32_t)arena_a, &sa);
    cache_a0 = sa.cached_bytes;
    check(cache_a0 >= page_g, "T2 A cache non-empty");
    memset(&req, 0, sizeof req);
    req.arena = (uint32_t)arena_a;
    req.max_bytes = 0; /* probe */
    rc = mimir_core_shed_retained(&req, &res);
    check(rc == 0 && res.spans_released == 0 &&
          res.bytes_released == 0 &&
          res.stop_reason == MIMIR_SHED_BYTE_BUDGET_SPENT &&
          (uint64_t)res.bytes_still_cached == cache_a0,
          "T2 probe max_bytes=0 releases nothing, BYTE_BUDGET_SPENT");
    req.max_bytes = 1;
    rc = mimir_core_shed_retained(&req, &res);
    check(rc == 0 && res.spans_released == 0 &&
          res.bytes_released == 0 &&
          res.stop_reason == MIMIR_SHED_BYTE_BUDGET_SPENT &&
          (uint64_t)res.bytes_still_cached == cache_a0,
          "T2 max_bytes=1 releases nothing");
    req.max_bytes = (size_t)(page_g - 1);
    rc = mimir_core_shed_retained(&req, &res);
    check(rc == 0 && res.spans_released == 0 &&
          res.bytes_released == 0 &&
          res.stop_reason == MIMIR_SHED_BYTE_BUDGET_SPENT &&
          (uint64_t)res.bytes_still_cached == cache_a0,
          "T2 max_bytes=page-1 releases nothing");
    req.max_bytes = (size_t)page_g;
    rc = mimir_core_shed_retained(&req, &res);
    check(rc == 0 && res.spans_released == 1 &&
          (uint64_t)res.bytes_released == page_g &&
          res.stop_reason == MIMIR_SHED_NEED_MET &&
          (uint64_t)res.bytes_still_cached == cache_a0 - page_g,
          "T2 max_bytes=page releases exactly 1 span, NEED_MET");
    probe_usable((uint32_t)arena_a, "T2");

    /* ---------------- T3: class fairness -------------- */
    printf("T3 mid-walk stop + class fairness\n");
    warm((uint32_t)arena_a, 512, 100);
    warm((uint32_t)arena_a, 1024, 60);
    {
        int i256, i512, i1024, k, neg1 = 0, other = 0;
        uint64_t before[64], after[64];
        check(mimir_core_stats_snapshot(&gst) == 0, "T3 stats");
        i256 = class_index_of(&gst, 256);
        i512 = class_index_of(&gst, 512);
        i1024 = class_index_of(&gst, 1024);
        check(i256 >= 0 && i512 >= 0 && i1024 >= 0,
              "T3 class indices found");
        for (k = 0; k < MIMIR_STATS_CLASS_COUNT; k++) {
            before[k] = gst.span_empty_spans[k];
        }
        memset(&req, 0, sizeof req);
        req.arena = (uint32_t)arena_a;
        req.max_bytes = (size_t)(2 * page_g);
        rc = mimir_core_shed_retained(&req, &res);
        check(rc == 0 && res.spans_released == 2 &&
              (uint64_t)res.bytes_released == 2 * page_g &&
              res.stop_reason == MIMIR_SHED_NEED_MET,
              "T3 shed 2 pages == NEED_MET");
        check(mimir_core_stats_snapshot(&gst) == 0, "T3 stats");
        /* Fairness is a property of the whole walk, not of
         * the three warmed classes alone: arena A also holds
         * a class-128 span from the T6 probes, and the
         * class-fair pass reaches it first. The exact claim:
         * 2 spans released, each from a DISTINCT class (no
         * class lost more than one), no class gained. */
        for (k = 0; k < MIMIR_STATS_CLASS_COUNT; k++) {
            after[k] = gst.span_empty_spans[k];
            if (after[k] + 1 == before[k]) {
                neg1++;
            } else if (after[k] != before[k]) {
                other = 1;
            }
        }
        check(neg1 == 2 && !other,
              "T3 fairness: 2 spans from 2 distinct classes");
        (void)i256; (void)i512; (void)i1024;
    }
    /* Drain A, leave exactly 1 span, ask for 2 pages while
     * B's cache is full: 1 released, CACHE_EXHAUSTED, B safe. */
    memset(&req, 0, sizeof req);
    req.arena = (uint32_t)arena_a;
    req.max_bytes = SIZE_MAX;
    (void)mimir_core_shed_retained(&req, &res);
    warm((uint32_t)arena_a, 256, 150);
    snap((uint32_t)arena_a, &sa);
    {
        uint64_t warm_spans = sa.empty_spans;
        check(warm_spans >= 2, "T3 warm left >= 2 spans of A");
        memset(&req, 0, sizeof req);
        req.arena = (uint32_t)arena_a;
        req.max_bytes = (size_t)((warm_spans - 1) * page_g);
        (void)mimir_core_shed_retained(&req, &res);
    }
    snap((uint32_t)arena_a, &sa);
    check_u64(sa.cached_bytes, page_g,
              "T3 exactly 1 span of A remains");
    snap((uint32_t)arena_b, &sb);
    cache_b0 = sb.cached_bytes;
    check(cache_b0 > 0, "T3 B cache full");
    req.max_bytes = (size_t)(2 * page_g);
    rc = mimir_core_shed_retained(&req, &res);
    check(rc == 0 && res.spans_released == 1 &&
          (uint64_t)res.bytes_released == page_g &&
          res.stop_reason == MIMIR_SHED_CACHE_EXHAUSTED &&
          res.bytes_still_cached == 0,
          "T3 1-of-2-pages ask == CACHE_EXHAUSTED");
    snap((uint32_t)arena_b, &sb);
    check_u64(sb.cached_bytes, cache_b0,
              "T3 B cache untouched while A drained");
    probe_usable((uint32_t)arena_b, "T3");

    /* ---------------- T4: live immunity + pool -------- */
    printf("T4 live immunity\n");
    {
        void *live1 = mimir_core_arena_alloc((uint32_t)arena_a, 256);
        void *live2 = mimir_core_arena_alloc((uint32_t)arena_a, 512);
        void *live_big = mimir_core_arena_alloc((uint32_t)arena_a,
                                                200000);
        void *dead_big;
        uint64_t pool0, pool1, live_obj0, live_map0;
        check(live1 != NULL && live2 != NULL && live_big != NULL,
              "T4 live blocks allocated in A");
        memset(live1, 0x5A, 256);
        memset(live2, 0xC3, 512);
        memset(live_big, 0x3C, 200000);
        pool0 = (uint64_t)mimir_core_pool_bytes();
        dead_big = mimir_core_arena_alloc((uint32_t)arena_a, 100000);
        check(dead_big != NULL, "T4 pool candidate allocated");
        mimir_core_free(dead_big);
        pool1 = (uint64_t)mimir_core_pool_bytes();
        check_u64(pool1 - pool0, mapping_len(100000),
                  "T4 freed large mapping pooled (Z-048)");
        warm((uint32_t)arena_a, 256, 150);
        snap((uint32_t)arena_a, &sa);
        live_obj0 = sa.live_objects;
        live_map0 = sa.live_mappings;
        check(sa.cached_bytes > pool1 - pool0,
              "T4 A holds span cache beside the pooled mapping");
        memset(&req, 0, sizeof req);
        req.arena = (uint32_t)arena_a;
        req.max_bytes = SIZE_MAX; /* flags clear: spans only */
        rc = mimir_core_shed_retained(&req, &res);
        check(rc == 0 && res.bytes_still_cached == 0,
              "T4 flag-clear shed drains A span cache");
        check_u64((uint64_t)mimir_core_pool_bytes(), pool1,
                  "T4 pooled mapping survives flag-clear shed");
        snap((uint32_t)arena_a, &sa);
        check_u64(sa.cached_bytes, pool1 - pool0,
                  "T4 snapshot cached == pooled bytes only (definitional split)");
        check_u64(sa.live_objects, live_obj0,
                  "T4 live objects unmoved");
        check_u64(sa.live_mappings, live_map0,
                  "T4 live mappings unmoved");
        check(pattern_ok(live1, 256, 0x5A) &&
              pattern_ok(live2, 512, 0xC3) &&
              pattern_ok(live_big, 200000, 0x3C),
              "T4 live patterns byte-for-byte intact");
        probe_usable((uint32_t)arena_a, "T4");
        mimir_core_free(live1);
        mimir_core_free(live2);
        mimir_core_free(live_big);
    }

    /* ---------------- T5: convergence ----------------- */
    printf("T5 repeat-call convergence\n");
    {
        uint64_t n_first, n0, i;
        /* No-ratchet, measured honestly: two identical warms
         * from the same clean state must retain identically. */
        memset(&req, 0, sizeof req);
        req.arena = (uint32_t)arena_a;
        req.max_bytes = SIZE_MAX;
        (void)mimir_core_shed_retained(&req, &res);
        warm((uint32_t)arena_a, 512, 100);
        snap((uint32_t)arena_a, &sa);
        n_first = sa.empty_spans;
        (void)mimir_core_shed_retained(&req, &res);
        warm((uint32_t)arena_a, 512, 100);
        snap((uint32_t)arena_a, &sa);
        n0 = sa.empty_spans;
        check(n_first >= 2, "T5 warm retains >= 2 spans");
        check_u64(n0, n_first,
                  "T5 retention re-forms identically after a full shed (no ratchet)");
        int converged = 1;
        check(n0 >= 1, "T5 A warmed");
        memset(&req, 0, sizeof req);
        req.arena = (uint32_t)arena_a;
        req.max_bytes = (size_t)page_g;
        for (i = 0; i < n0; i++) {
            rc = mimir_core_shed_retained(&req, &res);
            if (rc != 0 || res.spans_released != 1 ||
                res.stop_reason != MIMIR_SHED_NEED_MET ||
                (uint64_t)res.bytes_still_cached !=
                    (n0 - 1 - i) * page_g) {
                converged = 0;
            }
        }
        check(converged,
              "T5 each 1-page call releases exactly 1 span, still_cached -1 page");
        rc = mimir_core_shed_retained(&req, &res);
        check(rc == 0 && res.spans_released == 0 &&
              res.stop_reason == MIMIR_SHED_CACHE_EXHAUSTED &&
              res.bytes_still_cached == 0,
              "T5 fixed point call 1: CACHE_EXHAUSTED");
        rc = mimir_core_shed_retained(&req, &res);
        check(rc == 0 && res.spans_released == 0 &&
              res.stop_reason == MIMIR_SHED_CACHE_EXHAUSTED &&
              res.bytes_still_cached == 0,
              "T5 fixed point call 2: idempotent tail");
    }
    probe_usable((uint32_t)arena_a, "T5");

    /* ---------------- T9: owner-tag invariant --------- */
    printf("T9 owner-tag invariant\n");
    {
        uint64_t sum = 0, b_before, zero_before;
        uint32_t id;
        struct mimir_arena_stats sx;
        for (id = 0; id < 16; id++) {
            if (mimir_core_arena_snapshot(id, &sx) == 0) {
                sum += sx.empty_spans;
            }
        }
        check_u64(sum, (uint64_t)mimir_core_retained_spans(),
                  "T9 per-arena empty spans sum to the global retained count");
        snap(0, &s0);
        zero_before = s0.empty_spans;
        /* Start B from a known-empty cache so the growth
         * below is created by this warm alone. */
        memset(&req, 0, sizeof req);
        req.arena = (uint32_t)arena_b;
        req.max_bytes = SIZE_MAX;
        (void)mimir_core_shed_retained(&req, &res);
        snap((uint32_t)arena_b, &sb);
        b_before = sb.empty_spans;
        check_u64(b_before, 0, "T9 B cache emptied first");
        warm((uint32_t)arena_b, 768, 60);
        snap((uint32_t)arena_b, &sb);
        check(sb.empty_spans > b_before,
              "T9 B cache grew from B warming");
        snap(0, &s0);
        check_u64(s0.empty_spans, zero_before,
                  "T9 arena 0 did NOT absorb B spans (registration, not default)");
    }

    /* ---------------- T7: lock failure ---------------- */
    printf("T7 lock-failure honesty\n");
    warm((uint32_t)arena_a, 1024, 60);
    snap((uint32_t)arena_a, &sa);
    check(sa.cached_bytes > 0, "T7 A cache present");
    retained0 = (uint64_t)mimir_core_retained_bytes();
    check(mimir_core_stats_snapshot(&gst) == 0, "T7 stats before");
    {
        uint64_t t0 = gst.trim_lock_failures;
        memset(&req, 0, sizeof req);
        req.arena = (uint32_t)arena_a;
        req.max_bytes = SIZE_MAX;
        mimir_fault_arm_lock(1);
        memset(&res, 0, sizeof res);
        rc = mimir_core_shed_retained(&req, &res);
        mimir_fault_disarm();
        check(rc == 0, "T7 lock failure returns 0");
        check(res.stop_reason == MIMIR_SHED_LOCK_UNAVAILABLE,
              "T7 stop == LOCK_UNAVAILABLE");
        check(res.spans_released == 0 && res.bytes_released == 0,
              "T7 nothing released");
        check(res.bytes_still_cached == (size_t)-1,
              "T7 bytes_still_cached == (size_t)-1 (G-007)");
        check(mimir_core_stats_snapshot(&gst) == 0, "T7 stats after");
        check_u64(gst.trim_lock_failures, t0 + 1,
                  "T7 Z-065 trim lock-failure tally +1");
        check_u64((uint64_t)mimir_core_retained_bytes(), retained0,
                  "T7 retained identical after lock failure");
    }
    probe_usable((uint32_t)arena_a, "T7");

    /* ---------------- T8: driver equivalence ---------- */
    printf("T8 driver equivalence (governor shed vs Z-079 admission)\n");
    {
        int i512, k;
        uint64_t retained_a0, e0, mapped_b0, ml;
        void *big;
        /* Quiesce every span cache; the pool is not part of
         * Q-RETAINED and does not enter this leg. */
        memset(&req, 0, sizeof req);
        req.max_bytes = SIZE_MAX;
        req.arena = (uint32_t)arena_a;
        (void)mimir_core_shed_retained(&req, &res);
        req.arena = (uint32_t)arena_b;
        (void)mimir_core_shed_retained(&req, &res);
        req.arena = 0;
        (void)mimir_core_shed_retained(&req, &res);
        check_u64((uint64_t)mimir_core_retained_bytes(), 0,
                  "T8 all span caches drained");
        /* Warm arena 0, class 512, legacy path. */
        for (k = 0; k < 100; k++) {
            ptrs[k] = mimir_core_alloc(512);
        }
        for (k = 0; k < 100; k++) {
            mimir_core_free(ptrs[k]);
            ptrs[k] = NULL;
        }
        check(mimir_core_stats_snapshot(&gst) == 0, "T8 stats");
        i512 = class_index_of(&gst, 512);
        check(i512 >= 0, "T8 class 512 index found");
        e0 = gst.span_empty_spans[i512];
        check(e0 >= 2, "T8 arena 0 holds >= 2 retained 512 spans");
        retained_a0 = (uint64_t)mimir_core_retained_bytes();
        check_u64(retained_a0, e0 * page_g,
                  "T8 retained == arena-0 512 cache only");
        /* Leg (a): the governor shed. */
        memset(&req, 0, sizeof req);
        req.arena = 0;
        req.max_bytes = (size_t)(2 * page_g);
        rc = mimir_core_shed_retained(&req, &res);
        check(rc == 0 && res.spans_released == 2 &&
              res.stop_reason == MIMIR_SHED_NEED_MET,
              "T8(a) governor shed released exactly 2 spans");
        check_u64((uint64_t)mimir_core_retained_bytes(),
                  retained_a0 - 2 * page_g,
                  "T8(a) retained dropped by 2 pages");
        check(mimir_core_stats_snapshot(&gst) == 0, "T8 stats");
        check_u64(gst.span_empty_spans[i512], e0 - 2,
                  "T8(a) class-512 empty count -2");
        /* Re-warm to the identical state. */
        for (k = 0; k < 100; k++) {
            ptrs[k] = mimir_core_alloc(512);
        }
        for (k = 0; k < 100; k++) {
            mimir_core_free(ptrs[k]);
            ptrs[k] = NULL;
        }
        check_u64((uint64_t)mimir_core_retained_bytes(), retained_a0,
                  "T8 re-warm restored the retained total");
        /* Leg (b): the Z-079 admission driver must shed the
         * same 2 spans to admit one large mapping. */
        ml = mapping_len(150000); /* not T4's pooled length */
        mapped_b0 = (uint64_t)mimir_core_mapped_bytes();
        check(mimir_budget_set_mapped_bytes(
                  (size_t)(mapped_b0 + ml - 2 * page_g)) == 0,
              "T8(b) budget set (mapped + ML - 2 pages)");
        big = mimir_core_alloc(150000);
        check(big != NULL, "T8(b) large alloc admitted after shed");
        check_u64((uint64_t)mimir_core_retained_bytes(),
                  retained_a0 - 2 * page_g,
                  "T8(b) retained dropped by exactly 2 pages");
        check(mimir_core_stats_snapshot(&gst) == 0, "T8 stats");
        check_u64(gst.span_empty_spans[i512], e0 - 2,
                  "T8(b) class-512 empty count -2 (same released set)");
        check_u64((uint64_t)mimir_core_mapped_bytes(),
                  mapped_b0 - 2 * page_g + ml,
                  "T8(b) Q-MAPPED == before - shed + new mapping");
        if (big != NULL) {
            mimir_core_free(big);
        }
        check(mimir_budget_set_mapped_bytes(0) == 0,
              "T8 budget unset again");
    }
    probe_usable(0, "T8");

    /* ---------------- cleanup -------------------------- */
    printf("cleanup\n");
    {
        void *live_b = mimir_core_arena_alloc((uint32_t)arena_b, 256);
        check(live_b != NULL, "cleanup live block in B");
        check(mimir_core_arena_destroy((uint32_t)arena_b) == -1,
              "cleanup destroy-with-live refused (neighbour proof)");
        mimir_core_free(live_b);
        check(mimir_core_arena_destroy((uint32_t)arena_b) == 0,
              "cleanup B destroyed empty");
        check(mimir_core_arena_destroy((uint32_t)arena_a) == 0,
              "cleanup A destroyed empty");
    }

    printf("CHECKS %d FAILURES %d\n", checks, failures);
    printf("RESULT: %s\n", failures == 0 ? "PASS" : "FAIL");
    return failures == 0 ? 0 : 1;
}
