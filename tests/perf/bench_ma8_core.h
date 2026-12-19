/* bench_ma8_core.h - MA8-S3 harness core interface (W7 design S8).
 * Workload implementers (W8/W9/W10) code against this header ONLY. */
#ifndef BENCH_MA8_CORE_H
#define BENCH_MA8_CORE_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#ifdef __cplusplus
extern "C" {
#endif
/* ---- op types ---- */
enum ma8_op { MA8_OP_ALLOC=0, MA8_OP_FREE=1, MA8_OP_REALLOC=2, MA8_OP_CALLOC=3, MA8_OP_N=4, MA8_OP_COMBINED=4 };
/* stream index 4 = combined; storage has 5 streams */
#define MA8_STREAMS 5
/* ---- stats caps (W7 S4.3) ---- */
#define MA8_STAT_INUSE_ROUNDED 1u
#define MA8_STAT_INUSE_REQUESTED 2u
#define MA8_STAT_TOTAL_FREE 4u
#define MA8_STAT_LARGEST_FREE 8u
#define MA8_STAT_PER_CLASS 16u
struct ma8_stats_out {
    int valid; /* snapshot succeeded */
    uint64_t inuse_requested_bytes, inuse_rounded_bytes;
    uint64_t total_free_bytes, largest_free_block_bytes; /* only if caps say so */
    uint64_t bytes_cached, bytes_mapped, peak_mapped;
    uint64_t empty_spans_sum, total_spans_sum;
    uint64_t alloc_failures, alloc_posture_nulls;
    uint64_t crosscheck_mapped; int crosscheck_valid; /* internal snapshot, cross-check only */
};
struct ma8_backend {
    const char *name; const char *header_name;
    void *(*alloc)(size_t); void (*free_)(void*);
    void *(*calloc_)(size_t,size_t); void *(*realloc_)(void*,size_t);
    int (*stats_snapshot)(struct ma8_stats_out *out);
    unsigned stats_caps;
};
/* ---- params ---- */
struct ma8_param_spec { const char *name; const char *type; int required; const char *dflt; };
struct ma8_params; /* opaque-ish: use accessors */
const char *ma8_param_get(const struct ma8_params *p, const char *key);
long long ma8_param_i64(const struct ma8_params *p, const char *key, long long dflt);
/* ---- RNG ---- */
struct ma8_rng { uint64_t s[4]; int kind; uint64_t split_state; }; /* kind 0=xoshiro256ss 1=splitmix64 */
/* ---- ctx (defined in bench_ma8.c; workloads see helpers only) ---- */
struct ma8_ctx;
uint64_t ma8_rng_u64(struct ma8_ctx *);
size_t ma8_rng_range(struct ma8_ctx *, size_t lo, size_t hi);
void *ma8_halloc(struct ma8_ctx *, size_t bytes);
/* timed backend helpers: exactly ONE timed op each; size>=1 always */
#define MA8_F_LONG_LIVED 1u
int ma8_alloc(struct ma8_ctx *, size_t size, uint32_t flags);
void ma8_free(struct ma8_ctx *, int slot);
int ma8_realloc(struct ma8_ctx *, int slot, size_t new_size);
int ma8_calloc(struct ma8_ctx *, size_t nmemb, size_t size, uint32_t flags);
void *ma8_ptr(struct ma8_ctx *, int slot);
size_t ma8_size(struct ma8_ctx *, int slot);
uint64_t ma8_live_bytes(struct ma8_ctx *);
uint64_t ma8_live_blocks(struct ma8_ctx *);
void ma8_set_phase_name(struct ma8_ctx *, const char *name);
void ma8_touch(struct ma8_ctx *, int slot, int full); /* outside timed region, called by helpers per touch policy param */
/* ---- workload descriptor (W7 S8.1, verbatim shape) ---- */
#define MA8_STEP_OK 0
#define MA8_STEP_PHASE_DONE 1
#define MA8_STEP_FINISHED 2
struct ma8_workload {
    const char *name;
    const char *class_extra_cols;
    const struct ma8_param_spec *params;
    size_t (*state_bytes)(const struct ma8_params *p);
    int (*init)(struct ma8_ctx *ctx, const struct ma8_params *p);
    int (*step)(struct ma8_ctx *ctx);
    void (*destroy)(struct ma8_ctx *ctx);
    void *state;
};
/* Built-in workloads defined by the core slice */
extern const struct ma8_workload ma8_wl_null;
/* External workloads (W8/W9/W10): declared weak in the driver; a
 * workload file that is linked in registers by defining the symbol. */
extern const struct ma8_workload ma8_wl_statepage;
extern const struct ma8_workload ma8_wl_kvspill;
extern const struct ma8_workload ma8_wl_arena;
#ifdef __cplusplus
}
#endif
#endif
