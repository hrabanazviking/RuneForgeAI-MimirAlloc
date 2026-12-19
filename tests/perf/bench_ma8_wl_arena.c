/* bench_ma8_wl_arena.c - MA8 workload C: arena-pattern fill-to-cap
 * (slice MA8-S3, crew MA8 W10). One TU, two modes:
 *  - standalone (default): own driver main(), methodology-v1 header +
 *    CSV + summary emission (MA8_W3_METHODOLOGY.md S5/S6), smoke and
 *    campaign runs; W14 run-ops drives repetitions as fresh processes.
 *  - MA8_WL_ARENA_NO_MAIN: workload TU only; the step functions below
 *    (wl_arena_init/step/destroy) map 1:1 onto the ma8_workload
 *    descriptor of MA8_W7_HARNESS_DESIGN.md S8.1 when the unified
 *    bench_ma8 core (W11) lands; helpers here call the real backend
 *    directly, exactly as S8.2 prescribes the core helpers do.
 *
 * ARENA SITUATION (verified from disk, origin/main 6e327086):
 * there is NO per-arena / budget-arena API in MimirAlloc. The public
 * header include/mimir_alloc.h declares malloc-family functions
 * only. The word "arena" in the tree names (a) Z-037 CCD-locality
 * shards (MIMIR_ARENA_CCD builds only; snapshot/current-thread
 * queries, no alloc/free/cap) and (b) nothing else. The ONE real
 * cap surface is the Z-079 Phase-9 soft budget over Q-MAPPED
 * (internal, INC-E001-07 shape (b), tests/core/mimir_budget_z079.h,
 * docs/Z13_BUDGET_Z079.md, decision D-014):
 *   int    mimir_budget_set_mapped_bytes(size_t v);  (0 unsets)
 *   size_t mimir_budget_get_mapped_bytes(void);
 *   uint64_t mimir_core_budget_failures(void);  (Q-REFUSED-BUDGET)
 * Enforcement (Z-079 S2/S3): growth is judged BEFORE backing is
 * acquired at every growth point; projected = Q-MAPPED + new_length;
 * equality is ADMITTED; over budget the allocator first reclaims
 * releasable retained spans / the mapping pool, then refuses with
 * exactly NULL, counted once in Q-REFUSED-BUDGET, disjoint from
 * alloc_failures. Reuse (free-list/TLS/pool hits) grows nothing and
 * is served regardless of the budget. Frees are never gated.
 *
 * So this workload is, in the W7 S8.4 words, an "arena-pattern over
 * the four public ops" PLUS the real Z-079 budget as its cap: a
 * generation of blocks is bulk-allocated (fill), used, and bulk-
 * freed at generation end (the arena reset pattern), and the fill
 * runs against the budget cap. NO shim arena is implemented: a
 * workload-side cap counter would measure the shim, not the
 * allocator (Household Law 4). The per-arena cap probes the
 * original arena spec wanted (create-arena-with-cap, per-arena
 * accounting) are NOT implementable against any surface in this
 * tree; the API gap is filed in bench_ma8_wl_arena.md beside this
 * file. What CAN be probed against the real budget, and is:
 *   probe_at_cap       projected == budget must be ADMITTED
 *   probe_one_over     projected == budget + 1 must refuse (NULL),
 *                      Q-REFUSED-BUDGET +1, alloc_failures unchanged
 *   probe_large_over   a single block far over budget must refuse
 *                      the same way, allocator unharmed
 *   probe_small_span_over  a fresh-span small alloc at zero
 *                      headroom must refuse the same way
 *   probe_reuse_at_cap a reuse-served alloc at zero headroom must
 *                      SUCCEED (the gate judges growth only)
 *   probe_usable_after after all refusals: live blocks' contents
 *                      intact, calloc/realloc sane, metadata check
 *                      clean, allocator fully usable with budget off
 * Any probe failure is reported as a BUG with its evidence values,
 * never smoothed over.
 *
 * Fragmentation: Metric A (frag_ext) is FRAG_UNSUPPORTED for this
 * allocator (no largest_free_block exists; methodology S0/S3.4) and
 * is emitted as an empty column + flag, never estimated. Metric B
 * (RSS gap vs in-use) is claim-bearing; the W12-named proxies
 * (retained_ratio, empty_span_ratio, mapped_over_live) ride in
 * appended columns under their proxy names.
 *
 * Determinism: splitmix64, seeded from --seed; no rand(), no wall
 * clock in the op sequence, no address-dependent branching.
 * Sizes are never 0 (U-09). Single-threaded (W7 S8.4 rule 4).
 */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#include "mimir_alloc.h"
/* Internal-only introspection + budget (LIBOBJS link route only;
 * the .so binds these local). System leg compiles them out. */
#ifndef MA8_LEG_SYSTEM_ONLY
#include "../../tests/core/mimir_stats_j002.h"
#include "../../tests/core/mimir_budget_z079.h"
#define MA8_HAVE_STATS 1
#define MA8_HAVE_BUDGET 1
#endif

/* ---------------- timing (methodology S4.1) ---------------- */
static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}
/* ---------------- splitmix64 (methodology S2) ---------------- */
struct rng { uint64_t s; };
static uint64_t rng_u64(struct rng *r) {
    uint64_t z = (r->s += UINT64_C(0x9E3779B97F4A7C15));
    z = (z ^ (z >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94D049BB133111EB);
    return z ^ (z >> 31);
}
static size_t rng_range(struct rng *r, size_t lo, size_t hi) { /* incl. */
    if (hi <= lo) return lo;
    return lo + (size_t)(rng_u64(r) % (uint64_t)(hi - lo + 1));
}

/* ---------------- backend (W7 S1.2 function-pointer table) ---------------- */
struct backend {
    const char *name; /* "mimiralloc" | "glibc" */
    void *(*alloc)(size_t);
    void (*free)(void *);
    void *(*calloc)(size_t, size_t);
    void *(*realloc)(void *, size_t);
};
static void *sys_alloc(size_t n) { return malloc(n); }
static void sys_free(void *p) { free(p); }
static void *sys_calloc(size_t a, size_t b) { return calloc(a, b); }
static void *sys_realloc(void *p, size_t n) { return realloc(p, n); }
static const struct backend BE_MIMIR = { "mimiralloc", mimir_malloc, mimir_free, mimir_calloc, mimir_realloc };
static const struct backend BE_SYS = { "glibc", sys_alloc, sys_free, sys_calloc, sys_realloc };

/* ---------------- harness context ---------------- */
#define OP_ALLOC 0
#define OP_FREE 1
#define OP_NTYPES 2
struct lat { uint64_t *v; size_t n, cap, max; uint64_t sum, min, argmax_seq, argmax_size; };
struct slot { void *ptr; size_t size; uint64_t seq; int gen; };
struct sample {
    uint64_t seq, ts_ns;
    int phase; /* 0 warmup(fill/probes) 1 measured 2 teardown */
    uint64_t live_blocks, live_bytes;
    uint64_t inuse_rounded, total_free_dummy;
    uint64_t mapped, cached, peak_mapped, budget, budget_fail;
    uint64_t rss;
    double retained_ratio, empty_span_ratio, mapped_over_live;
    int have_stats;
};
struct ctx {
    const struct backend *be;
    struct rng rng;
    struct slot *slots; size_t nslots, live_blocks;
    uint64_t live_bytes, seq;
    struct lat lat[OP_NTYPES];
    struct sample *samples; size_t nsamples, samples_cap;
    uint64_t ops_budget, null_count;
    uint64_t checksum;
    long page_size;
    int invariant_broken; /* bytes_mapped exceeded the set budget */
    uint64_t invariant_mapped, invariant_budget;
};
static void lat_init(struct lat *l, size_t cap) {
    l->v = (uint64_t *)calloc(cap, sizeof(uint64_t));
    l->cap = l->v ? cap : 0; l->n = 0; l->max = 0; l->sum = 0; l->min = UINT64_MAX;
}
static void lat_record(struct lat *l, uint64_t ns, uint64_t seq, size_t size) {
    if (l->n < l->cap) l->v[l->n] = ns;
    l->n++; l->sum += ns;
    if (ns < l->min) l->min = ns;
    if (ns > l->max) { l->max = ns; l->argmax_seq = seq; l->argmax_size = size; }
}
static int cmp_u64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}
/* nearest-rank, methodology S4.2: index ceil(p/100*n)-1 */
static uint64_t lat_pct(struct lat *l, double p) {
    size_t stored = l->n < l->cap ? l->n : l->cap;
    if (stored == 0) return 0;
    qsort(l->v, stored, sizeof(uint64_t), cmp_u64);
    size_t idx = (size_t)(p / 100.0 * (double)l->n + 0.999999999);
    if (idx == 0) idx = 1;
    if (idx > stored) idx = stored;
    return l->v[idx - 1];
}
/* ---------------- RSS (methodology S0: /proc/self/statm field 2) ---------------- */
static uint64_t read_rss(struct ctx *c) {
    FILE *f = fopen("/proc/self/statm", "r");
    if (!f) return 0;
    long total = 0, resident = 0;
    int ok = fscanf(f, "%ld %ld", &total, &resident);
    fclose(f);
    if (ok != 2) return 0;
    return (uint64_t)resident * (uint64_t)c->page_size;
}
/* ---------------- stats snapshot (mimir leg) ---------------- */
struct snap {
    int ok;
    uint64_t mapped, cached, peak, live_span_bytes, live_mapping_bytes;
    uint64_t live_requested, alloc_failures, budget_failures, budget;
    uint64_t total_spans, empty_spans;
};
static void take_snap(struct ctx *c, struct snap *s) {
    memset(s, 0, sizeof *s);
#ifdef MA8_HAVE_STATS
    if (c->be == &BE_MIMIR) {
        struct mimir_stats st;
        if (mimir_core_stats_snapshot(&st) == 0) {
            s->ok = 1;
            s->mapped = st.bytes_mapped; s->cached = st.bytes_cached;
            s->peak = st.peak_mapped;
            s->live_span_bytes = st.live_span_bytes;
            s->live_mapping_bytes = st.live_mapping_bytes;
            s->live_requested = st.live_requested_bytes;
            s->alloc_failures = st.alloc_failures;
            s->budget_failures = st.budget_failures;
            s->budget = st.budget_mapped_bytes;
            for (int i = 0; i < MIMIR_STATS_CLASS_COUNT; i++) {
                s->total_spans += st.span_total_spans[i];
                s->empty_spans += st.span_empty_spans[i];
            }
        }
    }
#else
    (void)c;
#endif
}
static int budget_set(struct ctx *c, size_t v) {
#ifdef MA8_HAVE_BUDGET
    if (c->be == &BE_MIMIR) return mimir_budget_set_mapped_bytes(v);
#else
    (void)c; (void)v;
#endif
    return -99; /* unsupported on this leg */
}
static uint64_t budget_failures(struct ctx *c) {
#ifdef MA8_HAVE_BUDGET
    if (c->be == &BE_MIMIR) return mimir_core_budget_failures();
#else
    (void)c;
#endif
    return 0;
}

/* ---------------- timed ops: exactly one backend call in t0/t1 ---------------- */
static int wl_alloc(struct ctx *c, size_t size, int gen) {
    if (size == 0) return -2; /* U-09: never request 0 */
    if (c->seq >= c->ops_budget) return -3;
    uint64_t t0 = now_ns();
    void *p = c->be->alloc(size); /* ONLY statement between t0/t1 */
    uint64_t t1 = now_ns();
    c->seq++;
    lat_record(&c->lat[OP_ALLOC], t1 - t0, c->seq, size);
    if (!p) { c->null_count++; return -1; }
    for (size_t i = 0; i < c->nslots; i++) {
        if (!c->slots[i].ptr) {
            c->slots[i].ptr = p; c->slots[i].size = size;
            c->slots[i].seq = c->seq; c->slots[i].gen = gen;
            c->live_blocks++; c->live_bytes += size;
            /* pattern touch OUTSIDE the timed region (W7 S8.4 r5) */
            ((uint64_t *)p)[0] = c->seq;
            ((unsigned char *)p)[size - 1] = (unsigned char)(c->seq & 0xFF);
            c->checksum += ((unsigned char *)p)[0];
            return (int)i;
        }
    }
    /* slot table full: harness config error; free immediately, untimed */
    c->be->free(p);
    return -4;
}
static void wl_free_slot(struct ctx *c, int idx) {
    void *p = c->slots[idx].ptr; size_t size = c->slots[idx].size;
    if (!p) return;
    uint64_t t0 = now_ns();
    c->be->free(p); /* ONLY statement between t0/t1 */
    uint64_t t1 = now_ns();
    c->seq++;
    lat_record(&c->lat[OP_FREE], t1 - t0, c->seq, size);
    c->slots[idx].ptr = NULL; c->slots[idx].size = 0;
    c->live_blocks--; c->live_bytes -= size;
}
/* ---------------- fragmentation sample (methodology S3.3 shape) ---------------- */
static void take_sample(struct ctx *c, int phase) {
    if (c->nsamples >= c->samples_cap) return;
    struct sample *s = &c->samples[c->nsamples++];
    struct snap sn; take_snap(c, &sn);
    memset(s, 0, sizeof *s);
    s->seq = c->seq; s->ts_ns = now_ns(); s->phase = phase;
    s->live_blocks = c->live_blocks; s->live_bytes = c->live_bytes;
    s->have_stats = sn.ok;
    s->rss = read_rss(c);
    if (sn.ok) {
        s->mapped = sn.mapped; s->cached = sn.cached; s->peak_mapped = sn.peak;
        s->budget = sn.budget; s->budget_fail = sn.budget_failures;
        s->inuse_rounded = sn.live_span_bytes + sn.live_mapping_bytes;
        s->total_free_dummy = sn.live_requested;
        s->retained_ratio = sn.mapped ? (double)sn.cached / (double)sn.mapped : 0.0;
        s->empty_span_ratio = sn.total_spans ? (double)sn.empty_spans / (double)sn.total_spans : 0.0;
        s->mapped_over_live = s->inuse_rounded ? (double)sn.mapped / (double)s->inuse_rounded : 0.0;
        /* invariant: mapped must never exceed a set budget (gate judges
         * before growth; equality admitted, never excess) */
        if (sn.budget && sn.mapped > sn.budget && !c->invariant_broken) {
            c->invariant_broken = 1;
            c->invariant_mapped = sn.mapped; c->invariant_budget = sn.budget;
        }
    }
}
/* ---------------- workload size mix (declared parameters) ---------------- */
/* Arena-pattern generation block sizes: inference-engine host side:
 * small control blocks (<=1024, span path), KV/state blocks (large
 * path), occasional big tensor staging blocks. Weights per cent. */
static size_t wl_size(struct ctx *c) {
    uint64_t r = rng_u64(&c->rng) % 100;
    if (r < 40) { /* small: one of the 20 classes' neighbourhood */
        static const size_t cls[20] = {16,32,48,64,80,96,112,128,160,192,224,256,320,384,448,512,640,768,896,1024};
        return cls[rng_u64(&c->rng) % 20];
    }
    if (r < 80) return rng_range(&c->rng, 2049, 65536);      /* large path */
    return rng_range(&c->rng, 262144, 2097152);              /* staging */
}
/* step: one generation = bulk-alloc gen_blocks blocks, then (next
 * step) bulk-free the whole generation: the arena reset pattern. */
struct wl_state { int gen_blocks; int cur_gen; int filling; int filled; };
static int wl_arena_step(struct ctx *c, struct wl_state *w) {
    if (w->filling) {
        for (int i = 0; i < w->gen_blocks; i++) {
            int rc = wl_alloc(c, wl_size(c), w->cur_gen);
            if (rc == -1) return 1; /* backend NULL: cap reached (fill) */
            if (rc < 0) return 2;   /* budget/table stop */
            w->filled++;
        }
        w->filling = 0;
        return 0;
    }
    for (size_t i = 0; i < c->nslots; i++)
        if (c->slots[i].ptr && c->slots[i].gen == w->cur_gen) wl_free_slot(c, (int)i);
    w->cur_gen++; w->filling = 1; w->filled = 0;
    return 0;
}

/* ---------------- cap probes (correctness first, Z-079 budget) ---------------- */
struct probe { const char *name; int pass; char detail[192]; };
static struct probe g_probes[8]; static int g_nprobes;
static void probe_rec(const char *name, int pass, const char *detail) {
    struct probe *p = &g_probes[g_nprobes++];
    p->name = name; p->pass = pass;
    snprintf(p->detail, sizeof p->detail, "%s", detail);
    printf("probe_%s: %s %s\n", name, pass ? "PASS" : "FAIL", detail);
    fflush(stdout);
}
static void pat_write(void *p, size_t n, uint64_t tag) {
    ((uint64_t *)p)[0] = tag; ((unsigned char *)p)[n - 1] = (unsigned char)tag;
}
static int pat_ok(void *p, size_t n, uint64_t tag) {
    return ((uint64_t *)p)[0] == tag && ((unsigned char *)p)[n - 1] == (unsigned char)tag;
}
/* Returns number of failed probes. Mimir leg only (budget surface). */
static int run_probes(struct ctx *c) {
    char d[192]; struct snap sn; int fails = 0;
    const size_t S = 1048576; /* 1 MiB: large/mapping path */
    take_snap(c, &sn); uint64_t M0 = sn.mapped;
    void *a1 = c->be->alloc(S);
    if (!a1) { probe_rec("at_cap", 0, "setup alloc(1MiB) returned NULL"); return 1; }
    pat_write(a1, S, UINT64_C(0xA1));
    take_snap(c, &sn); uint64_t M1 = sn.mapped;
    uint64_t L = (M1 >= M0) ? (M1 - M0) : 0;
    if (L == 0) { probe_rec("at_cap", 0, "calibration: Q-MAPPED did not grow on 1MiB alloc"); c->be->free(a1); return 1; }
    /* at-cap: budget admits projected == budget exactly */
    int rc = budget_set(c, (size_t)(M1 + L));
    void *a2 = (rc == 0) ? c->be->alloc(S) : NULL;
    take_snap(c, &sn); uint64_t M2 = sn.mapped;
    int ok = (rc == 0) && a2 && M2 <= M1 + L;
    snprintf(d, sizeof d, "budget=%" PRIu64 " alloc=%s mapped_after=%" PRIu64 " L=%" PRIu64,
             M1 + L, a2 ? "nonnull" : "NULL", M2, L);
    probe_rec("at_cap", ok, d); if (!ok) fails++;
    if (a2) pat_write(a2, S, UINT64_C(0xA2));
    /* 1 byte over: projected == budget + 1 must refuse, counted once
     * in Q-REFUSED-BUDGET and NOT in alloc_failures */
    uint64_t f0 = budget_failures(c);
    take_snap(c, &sn); uint64_t af0 = sn.alloc_failures;
    rc = budget_set(c, (size_t)(M2 + L - 1));
    void *a3 = (rc == 0) ? c->be->alloc(S) : NULL;
    uint64_t f1 = budget_failures(c);
    take_snap(c, &sn);
    ok = (rc == 0) && !a3 && f1 == f0 + 1 && sn.alloc_failures == af0;
    snprintf(d, sizeof d, "budget=%" PRIu64 " alloc=%s budget_failures=%" PRIu64 "->%" PRIu64
             " alloc_failures=%" PRIu64 "->%" PRIu64,
             M2 + L - 1, a3 ? "NONNULL(BUG: silent over-allocation)" : "NULL", f0, f1, af0, sn.alloc_failures);
    probe_rec("one_byte_over", ok, d); if (!ok) fails++;
    if (a3) c->be->free(a3);
    /* large block far over budget: same honest refusal */
    f0 = budget_failures(c);
    void *a4 = c->be->alloc((size_t)256 * 1024 * 1024);
    f1 = budget_failures(c);
    ok = !a4 && f1 == f0 + 1;
    snprintf(d, sizeof d, "alloc(256MiB) at budget=%" PRIu64 " -> %s budget_failures=%" PRIu64 "->%" PRIu64,
             M2 + L - 1, a4 ? "NONNULL(BUG)" : "NULL", f0, f1);
    probe_rec("large_over", ok, d); if (!ok) fails++;
    if (a4) c->be->free(a4);
    /* small path at zero headroom: a fresh span is growth -> refuse */
    take_snap(c, &sn); uint64_t M3 = sn.mapped;
    rc = budget_set(c, (size_t)M3);
    f0 = budget_failures(c);
    void *p5 = (rc == 0) ? c->be->alloc(1000) : NULL; /* class 1024, no span exists yet */
    f1 = budget_failures(c);
    ok = (rc == 0) && !p5 && f1 == f0 + 1;
    snprintf(d, sizeof d, "budget=mapped=%" PRIu64 " alloc(1000)=%s budget_failures=%" PRIu64 "->%" PRIu64,
             M3, p5 ? "NONNULL(BUG)" : "NULL", f0, f1);
    probe_rec("small_span_over", ok, d); if (!ok) fails++;
    if (p5) c->be->free(p5);
    /* reuse at cap: gate judges growth only; a free-list/TLS reuse
     * must be served even at zero headroom (Z-079 S2) */
    budget_set(c, 0);
    void *b1 = c->be->alloc(64);
    if (b1) c->be->free(b1);
    take_snap(c, &sn); uint64_t M4 = sn.mapped;
    rc = budget_set(c, (size_t)M4);
    f0 = budget_failures(c);
    void *b2 = (rc == 0 && b1) ? c->be->alloc(64) : NULL;
    f1 = budget_failures(c);
    ok = (rc == 0) && b1 && b2 && f1 == f0;
    snprintf(d, sizeof d, "budget=mapped=%" PRIu64 " reuse alloc(64)=%s budget_failures=%" PRIu64 "->%" PRIu64,
             M4, b2 ? "nonnull" : "NULL", f0, f1);
    probe_rec("reuse_at_cap", ok, d); if (!ok) fails++;
    /* usable after: contents intact, calloc/realloc sane, metadata
     * clean, budget off restores full service */
    budget_set(c, 0);
    int contents = pat_ok(a1, S, UINT64_C(0xA1)) && (!a2 || pat_ok(a2, S, UINT64_C(0xA2)));
    size_t usable_a1 = mimir_usable_size(a1); /* public API, origin/main */
    unsigned char *cl = (unsigned char *)c->be->calloc(128, 32);
    int zeros = 1; if (cl) for (int i = 0; i < 4096; i++) if (cl[i]) { zeros = 0; break; }
    void *r = cl ? c->be->realloc(cl, 8192) : NULL;
    int meta = -999;
#ifdef MA8_HAVE_STATS
    if (c->be == &BE_MIMIR) meta = mimir_core_metadata_check();
#endif
    ok = contents && cl && zeros && r && meta == 0 && usable_a1 >= S;
    snprintf(d, sizeof d, "contents_intact=%d calloc_zeroed=%d realloc_grow=%s metadata_check=%d usable_size(a1)=%zu",
             contents, zeros, r ? "ok" : "FAIL", meta, usable_a1);
    probe_rec("usable_after", ok, d); if (!ok) fails++;
    if (r) c->be->free(r);
    if (b2) c->be->free(b2);
    if (a2) c->be->free(a2);
    c->be->free(a1);
    return fails;
}

/* ---------------- environment helpers (methodology S5/S8.1) ---------------- */
static void read_line(const char *path, char *buf, size_t n) {
    FILE *f = fopen(path, "r");
    if (!f) { snprintf(buf, n, "unavailable"); return; }
    if (!fgets(buf, (int)n, f)) snprintf(buf, n, "unavailable");
    fclose(f);
    buf[strcspn(buf, "\n")] = 0;
}
static long meminfo_kb(const char *key) {
    FILE *f = fopen("/proc/meminfo", "r"); if (!f) return -1;
    char line[256]; long v = -1;
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, key, strlen(key)) == 0) { sscanf(line + strlen(key), "%ld", &v); break; }
    }
    fclose(f); return v;
}
static void cpu_model(char *buf, size_t n) {
    FILE *f = fopen("/proc/cpuinfo", "r");
    if (!f) { snprintf(buf, n, "unavailable"); return; }
    char line[512]; snprintf(buf, n, "unavailable");
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "model name", 10) == 0 || strncmp(line, "Model", 5) == 0) {
            char *colon = strchr(line, ':');
            if (colon) { snprintf(buf, n, "%s", colon + 2); buf[strcspn(buf, "\n")] = 0; }
            break;
        }
        if (strncmp(line, "CPU part", 8) == 0 && strcmp(buf, "unavailable") == 0) {
            char *colon = strchr(line, ':');
            if (colon) { snprintf(buf, n, "ARM CPU part %s", colon + 2); buf[strcspn(buf, "\n")] = 0; }
        }
    }
    fclose(f);
}
/* timer calibration, methodology S4.4: 1M back-to-back pairs */
static void calibrate(uint64_t *med, uint64_t *p99) {
    size_t n = 1000000;
    uint64_t *v = (uint64_t *)malloc(n * sizeof(uint64_t));
    if (!v) { *med = 0; *p99 = 0; return; }
    for (size_t i = 0; i < n; i++) { uint64_t a = now_ns(); uint64_t b = now_ns(); v[i] = b - a; }
    qsort(v, n, sizeof(uint64_t), cmp_u64);
    *med = v[n / 2]; *p99 = v[(size_t)(0.99 * (double)n + 0.999999) - 1];
    free(v);
}
static double slope_per_mop(struct ctx *c, int use_gap) {
    /* least-squares slope of (rss_gap | mapped) vs seq, per 1e6 ops,
     * over measured-phase samples (phase==1) */
    double sx = 0, sy = 0, sxx = 0, sxy = 0; long k = 0;
    for (size_t i = 0; i < c->nsamples; i++) {
        struct sample *s = &c->samples[i];
        if (s->phase != 1) continue;
        double x = (double)s->seq, y;
        if (use_gap) {
            uint64_t inuse = s->have_stats ? s->inuse_rounded : s->live_bytes;
            y = (double)s->rss - (double)inuse;
        } else y = (double)s->mapped;
        sx += x; sy += y; sxx += x * x; sxy += x * y; k++;
    }
    if (k < 2) return 0.0;
    double den = (double)k * sxx - sx * sx;
    if (den == 0) return 0.0;
    return (((double)k * sxy - sx * sy) / den) * 1000000.0;
}

/* ---------------- driver ---------------- */
#ifndef MA8_WL_ARENA_NO_MAIN
int main(int argc, char **argv) {
    const char *backend_name = "mimiralloc", *out_dir = ".";
    const char *alloc_commit = "unknown", *bench_commit = "unknown";
    uint64_t seed = 1; int rep_idx = 0, reps_planned = 3, smoke = 0;
    size_t cap_mb = 64, gen_blocks = 48, generations = 40, max_live = 8192;
    uint64_t ops_budget = 2000000, sample_every = 10000;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--backend") && i + 1 < argc) backend_name = argv[++i];
        else if (!strcmp(argv[i], "--out-dir") && i + 1 < argc) out_dir = argv[++i];
        else if (!strcmp(argv[i], "--seed") && i + 1 < argc) seed = strtoull(argv[++i], 0, 10);
        else if (!strcmp(argv[i], "--repetition-index") && i + 1 < argc) rep_idx = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--repetitions-planned") && i + 1 < argc) reps_planned = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--cap-mb") && i + 1 < argc) cap_mb = strtoull(argv[++i], 0, 10);
        else if (!strcmp(argv[i], "--gen-blocks") && i + 1 < argc) gen_blocks = strtoull(argv[++i], 0, 10);
        else if (!strcmp(argv[i], "--generations") && i + 1 < argc) generations = strtoull(argv[++i], 0, 10);
        else if (!strcmp(argv[i], "--max-live") && i + 1 < argc) max_live = strtoull(argv[++i], 0, 10);
        else if (!strcmp(argv[i], "--ops-budget") && i + 1 < argc) ops_budget = strtoull(argv[++i], 0, 10);
        else if (!strcmp(argv[i], "--sample-every") && i + 1 < argc) sample_every = strtoull(argv[++i], 0, 10);
        else if (!strcmp(argv[i], "--allocator-commit") && i + 1 < argc) alloc_commit = argv[++i];
        else if (!strcmp(argv[i], "--benchmark-commit") && i + 1 < argc) bench_commit = argv[++i];
        else if (!strcmp(argv[i], "--smoke")) smoke = 1;
        else { fprintf(stderr, "unknown arg: %s\n", argv[i]); return 64; }
    }
    if (smoke) { cap_mb = 8; gen_blocks = 16; generations = 6; sample_every = 25; ops_budget = 20000; }
    if (cap_mb == 0) { fprintf(stderr, "--cap-mb is required and must be > 0\n"); return 64; }
    struct ctx c; memset(&c, 0, sizeof c);
    c.be = strcmp(backend_name, "system") == 0 ? &BE_SYS : &BE_MIMIR;
    c.rng.s = seed ? seed : 1;
    c.page_size = sysconf(_SC_PAGESIZE);
    c.ops_budget = ops_budget;
    c.nslots = max_live;
    c.slots = (struct slot *)calloc(max_live, sizeof(struct slot));
    c.samples_cap = 100000;
    c.samples = (struct sample *)calloc(c.samples_cap, sizeof(struct sample));
    lat_init(&c.lat[OP_ALLOC], (size_t)(ops_budget + 16));
    lat_init(&c.lat[OP_FREE], (size_t)(ops_budget + 16));
    if (!c.slots || !c.samples || !c.lat[OP_ALLOC].v || !c.lat[OP_FREE].v) {
        fprintf(stderr, "harness preallocation failed\n"); return 70;
    }
    uint64_t harness_bytes = (uint64_t)max_live * sizeof(struct slot) +
        (uint64_t)c.samples_cap * sizeof(struct sample) + (uint64_t)(ops_budget + 16) * 16;
    /* environment */
    char hostname[128] = "?"; gethostname(hostname, sizeof hostname);
    struct utsname un; uname(&un);
    char uname_s[512]; snprintf(uname_s, sizeof uname_s, "%s %s %s %s %s", un.sysname, un.nodename, un.release, un.version, un.machine);
    char cpu[256]; cpu_model(cpu, sizeof cpu);
    char load0[128]; read_line("/proc/loadavg", load0, sizeof load0);
    long mem_avail0 = meminfo_kb("MemAvailable:"), mem_total = meminfo_kb("MemTotal:");
    char gov[128]; read_line("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor", gov, sizeof gov);
    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    time_t tnow = time(NULL); struct tm tmv; gmtime_r(&tnow, &tmv);
    char ts_utc[32], ts_file[32];
    strftime(ts_utc, sizeof ts_utc, "%Y-%m-%dT%H:%M:%SZ", &tmv);
    strftime(ts_file, sizeof ts_file, "%Y%m%dT%H%M%SZ", &tmv);
    struct tm ltm; localtime_r(&tnow, &ltm); char ts_loc[40];
    strftime(ts_loc, sizeof ts_loc, "%Y-%m-%dT%H:%M:%S%z", &ltm);
    struct timespec res; clock_getres(CLOCK_MONOTONIC_RAW, &res);
    uint64_t timer_res_ns = (uint64_t)res.tv_sec * UINT64_C(1000000000) + (uint64_t)res.tv_nsec;
    uint64_t cal_med_pre, cal_p99_pre; calibrate(&cal_med_pre, &cal_p99_pre);
    /* output files (methodology S6.1 basename) */
    char cmd[1024]; snprintf(cmd, sizeof cmd, "mkdir -p '%s'", out_dir); if (system(cmd) != 0) return 73;
    char shortsha[16]; snprintf(shortsha, sizeof shortsha, "%.8s", alloc_commit);
    char base[512]; snprintf(base, sizeof base, "%s__%s__arena-fill-to-cap__%s-%s__rep%d",
                             ts_file, hostname, c.be->name, shortsha, rep_idx);
    char csv_path[640], sum_path[640];
    snprintf(csv_path, sizeof csv_path, "%s/%s.csv", out_dir, base);
    snprintf(sum_path, sizeof sum_path, "%s/%s.summary.csv", out_dir, base);
    FILE *csv = fopen(csv_path, "w");
    if (!csv) { perror("fopen csv"); return 73; }
    char wparams[1024];
    snprintf(wparams, sizeof wparams,
        "backend=%s;cap_mb=%zu;cap_bytes=%zu;gen_blocks=%zu;generations=%zu;max_live=%zu;"
        "ops_budget=%" PRIu64 ";sample_every=%" PRIu64 ";seed=%" PRIu64 ";size_mix=small40/large40/staging20;"
        "touch=first+last;op_types=alloc,free;threads=1;budget_surface=z079-qmapped-or-none",
        c.be->name, cap_mb, cap_mb * 1024 * 1024, gen_blocks, generations, max_live,
        ops_budget, sample_every, seed);
    const char *hdr_fmt =
        "# format: mimiralloc-ma8-raw v1\n# hostname: %s\n# uname: %s\n# cpu_model: %s\n"
        "# cpu_count_online: %ld\n# page_size_bytes: %ld\n# machine_class: pi\n"
        "# allocator_name: %s (CLI-selected leg of bench_ma8_wl_arena, objects-linked)\n"
        "# allocator_commit: %s\n# allocator_build_flags: shipped CFLAGS via LIBOBJS (-O3 tree)\n"
        "# benchmark_commit: %s\n# workload: arena-fill-to-cap\n# workload_params: %s\n"
        "# rng_algorithm: splitmix64\n# rng_seed: %" PRIu64 "\n# threads: 1\n"
        "# repetition_index: %d\n# repetitions_planned: %d\n# timestamp_utc: %s\n# timestamp_local: %s\n"
        "# loadavg_start: %s\n# memavailable_start_kb: %ld\n# memtotal_kb: %ld\n"
        "# loadavg_end: pending\n# memavailable_end_kb: pending\n# governor: %s\n"
        "# inuse_semantics: %s\n# stats_sync: single-threaded\n# latency_storage: array\n"
        "# harness_alloc: libc-preallocated (never through the backend under test)\n"
        "# timer_resolution_ns: %" PRIu64 "\n# timer_overhead_pre_median_ns: %" PRIu64 "\n"
        "# timer_overhead_pre_p99_ns: %" PRIu64 "\n# timer_overhead_post_median_ns: pending\n"
        "# timer_overhead_post_p99_ns: pending\n# warmup: probes-then-fill (see notes)\n"
        "# window: pending\n# bench_lock: see notes (standalone driver; run-ops owns the flock slot)\n"
        "# notes: harness_bytes=%" PRIu64 "; stats_caps=%s; Metric A frag_ext FRAG_UNSUPPORTED "
        "(no largest_free_block in this allocator); probes are untimed correctness calls, not ops\n# END HEADER\n";
    fprintf(csv, hdr_fmt, hostname, uname_s, cpu, ncpu, c.page_size, c.be->name, alloc_commit,
            bench_commit, wparams, seed, rep_idx, reps_planned, ts_utc, ts_loc, load0,
            mem_avail0, mem_total, gov,
            c.be == &BE_MIMIR ? "rounded (live_span_bytes+live_mapping_bytes)" : "requested (harness live_bytes)",
            timer_res_ns, cal_med_pre, cal_p99_pre, harness_bytes,
            c.be == &BE_MIMIR ? "INUSE_ROUNDED|PER_CLASS|BUDGET_Z079" : "INUSE_REQUESTED");
    /* ---- phase: probes (warmup-labelled samples around them) ---- */
    take_sample(&c, 0);
    int probe_fails = -1; /* -1 = not run on this leg */
    if (c.be == &BE_MIMIR) {
#ifdef MA8_HAVE_BUDGET
        probe_fails = run_probes(&c);
#endif
    } else {
        printf("probe_*: SKIPPED (system leg has no budget surface; cap probes are mimir-only)\n");
    }
    take_sample(&c, 0);
    /* ---- measured: fill-to-cap + generation churn + swiss cheese ---- */
    size_t cap_bytes = cap_mb * 1024 * 1024;
    if (c.be == &BE_MIMIR) budget_set(&c, cap_bytes);
    struct wl_state w; memset(&w, 0, sizeof w); w.gen_blocks = (int)gen_blocks; w.filling = 1;
    uint64_t fill_refusals = 0, cheese_refill_nulls = 0, last_sample_seq = 0;
    uint64_t win_t0 = now_ns();
    for (size_t g = 0; g < generations; g++) {
        int rc = wl_arena_step(&c, &w); /* fill one generation */
        if (rc == 1) fill_refusals++;
        if (g == generations / 2) { /* swiss cheese: hole the generation, refill */
            int parity = 0;
            for (size_t i = 0; i < c.nslots; i++)
                if (c.slots[i].ptr && c.slots[i].gen == w.cur_gen && (parity++ & 1)) wl_free_slot(&c, (int)i);
            for (size_t i = 0; i < gen_blocks / 2; i++) {
                int r2 = wl_alloc(&c, wl_size(&c), w.cur_gen);
                if (r2 == -1) cheese_refill_nulls++;
                if (r2 < 0) break;
            }
        }
        wl_arena_step(&c, &w); /* free the whole generation (arena reset) */
        if (sample_every && c.seq - last_sample_seq >= sample_every) { take_sample(&c, 1); last_sample_seq = c.seq; }
        if (c.seq >= c.ops_budget) break;
    }
    uint64_t win_t1 = now_ns();
    take_sample(&c, 1);
    /* latency + throughput over the measured window (pre-teardown) */
    uint64_t na = c.lat[OP_ALLOC].n, nf = c.lat[OP_FREE].n;
    uint64_t a_p50 = lat_pct(&c.lat[OP_ALLOC], 50), a_p99 = lat_pct(&c.lat[OP_ALLOC], 99), a_max = c.lat[OP_ALLOC].max;
    uint64_t f_p50 = lat_pct(&c.lat[OP_FREE], 50), f_p99 = lat_pct(&c.lat[OP_FREE], 99), f_max = c.lat[OP_FREE].max;
    struct lat comb; memset(&comb, 0, sizeof comb);
    comb.v = (uint64_t *)malloc((na + nf + 1) * sizeof(uint64_t)); comb.cap = na + nf + 1; comb.n = na + nf;
    if (comb.v) {
        memcpy(comb.v, c.lat[OP_ALLOC].v, (na < c.lat[OP_ALLOC].cap ? na : c.lat[OP_ALLOC].cap) * sizeof(uint64_t));
        memcpy(comb.v + na, c.lat[OP_FREE].v, (nf < c.lat[OP_FREE].cap ? nf : c.lat[OP_FREE].cap) * sizeof(uint64_t));
        comb.max = a_max > f_max ? a_max : f_max;
    }
    uint64_t c_p50 = lat_pct(&comb, 50), c_p99 = lat_pct(&comb, 99), c_max = comb.max;
    uint64_t win_ns = win_t1 - win_t0;
    double secs = (double)win_ns / 1e9;
    double comb_ops = secs > 0 ? (double)(na + nf) / secs : 0;
    double a_ops = secs > 0 ? (double)na / secs : 0, f_ops = secs > 0 ? (double)nf / secs : 0;
    /* frag aggregates over measured samples */
    double gap_start = 0, gap_end = 0, gap_max = 0; int gap_seen = 0;
    for (size_t i = 0; i < c.nsamples; i++) {
        struct sample *s = &c.samples[i]; if (s->phase != 1) continue;
        uint64_t inuse = s->have_stats ? s->inuse_rounded : s->live_bytes;
        double gap = (double)s->rss - (double)inuse;
        if (!gap_seen) { gap_start = gap; gap_seen = 1; }
        gap_end = gap; if (gap > gap_max) gap_max = gap;
    }
    double gap_slope = slope_per_mop(&c, 1);
    /* ---- teardown ---- */
    for (size_t i = 0; i < c.nslots; i++) if (c.slots[i].ptr) wl_free_slot(&c, (int)i);
    if (c.be == &BE_MIMIR) budget_set(&c, 0);
    take_sample(&c, 2);
    uint64_t cal_med_post, cal_p99_post; calibrate(&cal_med_post, &cal_p99_post);
    char load1[128]; read_line("/proc/loadavg", load1, sizeof load1);
    long mem_avail1 = meminfo_kb("MemAvailable:");
    /* ---- CSV body ---- */
    fprintf(csv, "row_type,seq,phase,op_type,timestamp_ns,latency_ns,size_bytes,ptr_class,live_blocks,live_bytes,inuse_requested_bytes,inuse_rounded_bytes,total_free_bytes,largest_free_block_bytes,rss_bytes,frag_ext,rss_gap_bytes,budget_bytes,budget_failures,retained_ratio_proxy,empty_span_ratio_proxy,mapped_over_live_proxy,phase_name\n");
    for (size_t i = 0; i < c.nsamples; i++) {
        struct sample *s = &c.samples[i];
        const char *ph = s->phase == 0 ? "warmup" : s->phase == 1 ? "measured" : "teardown";
        uint64_t inuse = s->have_stats ? s->inuse_rounded : s->live_bytes;
        int64_t gap = (int64_t)s->rss - (int64_t)inuse;
        if (s->have_stats) {
            fprintf(csv, "sample,%" PRIu64 ",%s,,%" PRIu64 ",,,,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",,,%" PRIu64 ",,%" PRId64 ",%" PRIu64 ",%" PRIu64 ",%.6f,%.6f,%.6f,%s\n",
                    s->seq, ph, s->ts_ns, s->live_blocks, s->live_bytes,
                    s->total_free_dummy, inuse, s->rss, gap,
                    s->budget, s->budget_fail,
                    s->retained_ratio, s->empty_span_ratio, s->mapped_over_live, ph);
        } else {
            fprintf(csv, "sample,%" PRIu64 ",%s,,%" PRIu64 ",,,,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",,,%" PRIu64 ",,%" PRId64 ",,,,,,%s\n",
                    s->seq, ph, s->ts_ns, s->live_blocks, s->live_bytes,
                    s->live_bytes, inuse, s->rss, gap, ph);
        }
    }
    fprintf(csv, "# TRAILER\n# loadavg_end: %s\n# memavailable_end_kb: %ld\n"
            "# timer_overhead_post_median_ns: %" PRIu64 "\n# timer_overhead_post_p99_ns: %" PRIu64 "\n"
            "# window: floor-met-or-budget; measured_ops: %" PRIu64 "; measured_window_ns: %" PRIu64 "\n"
            "# run_status: %s\n# fill_refusals: %" PRIu64 "; cheese_refill_nulls: %" PRIu64
            "; null_count: %" PRIu64 "; checksum: %" PRIu64 "\n",
            load1, mem_avail1, cal_med_post, cal_p99_post, na + nf, win_ns,
            (probe_fails > 0 || c.invariant_broken) ? "completed-with-findings" : "completed",
            fill_refusals, cheese_refill_nulls, c.null_count, c.checksum);
    for (int i = 0; i < g_nprobes; i++)
        fprintf(csv, "# probe_%s: %s %s\n", g_probes[i].name, g_probes[i].pass ? "PASS" : "FAIL", g_probes[i].detail);
    if (c.invariant_broken)
        fprintf(csv, "# BUG invariant: bytes_mapped=%" PRIu64 " exceeded budget=%" PRIu64 "\n", c.invariant_mapped, c.invariant_budget);
    fclose(csv);
    /* ---- summary file (methodology S6.3) ---- */
    char flags[512] = "FRAG_UNSUPPORTED";
    if (reps_planned < 3 || rep_idx == 0) { /* single smoke rep in this slice */ }
    if (smoke) strncat(flags, ";SINGLE-RUN;LOW_N_LATENCY", sizeof flags - strlen(flags) - 1);
    if (probe_fails > 0) strncat(flags, ";PROBE_FAIL", sizeof flags - strlen(flags) - 1);
    if (c.invariant_broken) strncat(flags, ";INVARIANT_BROKEN", sizeof flags - strlen(flags) - 1);
    FILE *sum = fopen(sum_path, "w");
    if (sum) {
        fprintf(sum, "# format: mimiralloc-ma8-raw v1\n# hostname: %s\n# allocator_commit: %s\n"
                "# workload: arena-fill-to-cap\n# repetition_index: %d\n# END HEADER\n", hostname, alloc_commit, rep_idx);
        fprintf(sum, "hostname,allocator_commit,workload,repetition_index,measured_ops,measured_window_ns,combined_ops_per_sec,alloc_ops_per_sec,free_ops_per_sec,alloc_p50_ns,alloc_p99_ns,alloc_max_ns,free_p50_ns,free_p99_ns,free_max_ns,combined_p50_ns,combined_p99_ns,combined_max_ns,frag_ext_start,frag_ext_end,frag_ext_delta,frag_ext_max,frag_ext_slope_per_mop,rss_gap_start_bytes,rss_gap_end_bytes,rss_gap_delta_bytes,rss_gap_slope_per_mop,timer_overhead_pre_median_ns,warmup_ops,flags\n");
        fprintf(sum, "%s,%s,arena-fill-to-cap,%d,%" PRIu64 ",%" PRIu64 ",%.3f,%.3f,%.3f,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",,,,,,%.0f,%.0f,%.0f,%.3f,%" PRIu64 ",0,%s\n",
                hostname, alloc_commit, rep_idx, na + nf, win_ns, comb_ops, a_ops, f_ops,
                a_p50, a_p99, a_max, f_p50, f_p99, f_max, c_p50, c_p99, c_max,
                gap_start, gap_end, gap_end - gap_start, gap_slope, cal_med_pre, flags);
        fclose(sum);
    }
    printf("workload=arena-fill-to-cap backend=%s measured_ops=%" PRIu64 " window_ns=%" PRIu64
           " combined_ops_per_sec=%.1f alloc_max_ns=%" PRIu64 " free_max_ns=%" PRIu64 "\n",
           c.be->name, na + nf, win_ns, comb_ops, a_max, f_max);
    printf("fill_refusals=%" PRIu64 " cheese_refill_nulls=%" PRIu64 " probes_failed=%d invariant_broken=%d\n",
           fill_refusals, cheese_refill_nulls, probe_fails, c.invariant_broken);
    printf("csv: %s\nsummary: %s\n", csv_path, sum_path);
    return (probe_fails > 0 || c.invariant_broken) ? 2 : 0;
}
#endif /* MA8_WL_ARENA_NO_MAIN */
