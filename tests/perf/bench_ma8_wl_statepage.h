/* bench_ma8_wl_statepage.h - MA8 Workload A: State-Page Cycling.
 * Implements MA8_W4_SPEC_STATEPAGE.md (W4) against the adapter contract
 * of W4 S10.1 and the workload-descriptor interface of
 * MA8_W7_HARNESS_DESIGN.md S8. Workload name: "statepage-cycling".
 * Ops are alloc/free ONLY (W4 S2); op_types=alloc,free.
 * All sizes >1024 B: every block takes MimirAlloc's large/mapping path
 * (W1 API Map S2). This workload says nothing about small classes.
 * Harness status at implementation time: bench_ma8_core.h (W11/W11-R)
 * was NOT present in the tree, so the workload logic is implemented
 * against the W4 S10.1 adapter (sp_alloc/sp_free/sp_get_stats) plus the
 * host callbacks below, and a W7 S8 descriptor glue section is included
 * in the .c under #if __has_include("bench_ma8_core.h"). The standalone
 * smoke main (separate TU, bench_ma8_wl_statepage_smoke.c) drives the
 * same logic through direct mimir/system adapters.
 */
#ifndef BENCH_MA8_WL_STATEPAGE_H
#define BENCH_MA8_WL_STATEPAGE_H
#include <stddef.h>
#include <stdint.h>
/* ---- W4 S10.1 adapter (verbatim shape) ---- */
typedef struct {
  int has_inuse;
  uint64_t inuse_requested_bytes;
  int has_rounded;
  uint64_t inuse_rounded_bytes;
  int has_total_free;
  uint64_t total_free_bytes;
  int has_largest_free;
  uint64_t largest_free_block_bytes;
  int has_mapped;
  uint64_t mapped_bytes;
  int has_retained;
  uint64_t retained_bytes;
} sp_stats;
struct spw_sample;
typedef void *(*sp_alloc_fn)(void *ctx, size_t size);
typedef void (*sp_free_fn)(void *ctx, void *ptr);
typedef int (*sp_stats_fn)(void *ctx, sp_stats *out); /* 0 ok, -1 unavailable */
/* Host callbacks: the ONLY way the workload touches timing/sampling/
 * harness memory (W7 S8.2 in adapter form). Each alloc/free callback
 * performs exactly ONE timed backend op in the host and returns; the
 * workload never calls clock_gettime/stdio/backend itself. */
typedef struct {
  void *ctx;
  sp_alloc_fn alloc;                        /* one timed alloc op; NULL = failure (counted) */
  sp_free_fn free;                          /* one timed free op; free(NULL) is a no-op */
  sp_stats_fn stats;                        /* may be NULL -> stats unsupported */
  void *(*halloc)(void *ctx, size_t bytes); /* harness memory, pre-window */
  void (*hfree)(void *ctx, void *ptr);
  void (*on_sample)(void *ctx, const struct spw_sample *s); /* may be NULL */
  void (*on_op)(void *ctx, int is_alloc, size_t size, const char *size_label,
                const char *phase_name, uint64_t session_id, int is_long_lived, int is_burst);
} spw_host;
struct spw_sample {
  uint64_t seq;
  const char *phase;
  uint64_t live_blocks, live_bytes;
  uint32_t live_sessions;
  uint64_t inuse_requested, inuse_rounded;
  uint64_t total_free, largest_free;
  int has_largest_free;
  uint64_t mapped_bytes, retained_bytes;
  uint64_t rss_bytes;
};
/* ---- Parameters (W4 S8.1; every value goes in workload_params) ---- */
typedef struct {
  uint32_t target_sessions;     /* N; default per machine class S8.2 (pi small=32) */
  uint64_t target_live_bytes;   /* 0 = unset */
  uint64_t lifetime_short_ops;  /* default 2000 */
  uint64_t lifetime_long_ops;   /* default 20000 */
  double long_fraction;         /* default 0.20 */
  double pin_fraction;          /* default 0.10 */
  double grow_prob;             /* default 0.10 */
  int free_order;               /* 0=reverse 1=forward 2=shuffled */
  int variant;                  /* 0=steady 1=burst */
  uint32_t burst_sessions;      /* 0 = ceil(0.5*N) */
  uint64_t burst_hold_ops;      /* default 5000 */
  uint32_t burst_count;         /* default 2 */
  uint64_t warmup_ops;          /* default 2000 (warmup_rule=statepage-v1) */
  uint64_t warmup_cap_ops;      /* default 10000 */
  uint64_t measured_ops_target; /* default 50000 */
  uint64_t frag_sample_ops;     /* default 100 (frag_cadence=statepage-100) */
  uint64_t live_bytes_cap;  /* 0 = computed by host preflight (W4 S9.2); workload enforces if set */
  int touch_mode;           /* 0=none (headline) 1=first_byte 2=all */
  int size_profile;         /* 0=sp-dist-v1 1=sp-dist-pure 2=sp-dist-flat */
  int blocks_profile;       /* 0=sp-blocks-v1 1=sp-blocks-single */
  uint64_t seed;            /* rng_seed */
  int rng;                  /* 0=xoshiro256** (default) 1=splitmix64 */
  uint64_t host_page_bytes; /* for touch_mode=first_byte paging; 0=4096 fallback */
} spw_config;
void spw_config_defaults(spw_config *cfg);
/* ---- Counters (W4 S7.4, plus phase totals) ---- */
typedef struct {
  uint64_t sessions_arrived, sessions_departed, forced_departures;
  uint32_t pinned_sessions;
  uint64_t growth_events, shrink_events;
  uint64_t burst_events;
  uint32_t peak_live_sessions_burst;
  uint64_t peak_live_bytes, peak_live_blocks, peak_rss_bytes;
  uint64_t alloc_failures, cap_deferrals;
  uint64_t teardown_ops, teardown_ns, teardown_free_max_ns;
  uint64_t cum_alloc_bytes_measured;
  uint64_t warmup_ops_done, measured_ops_done, total_ops;
  uint64_t live_blocks, live_bytes;
  uint32_t live_sessions;
  int aborted;
  char abort_reason[64];
} spw_counters;
typedef struct spw_state spw_state;
spw_state *spw_init(const spw_host *host, const spw_config *cfg); /* NULL on bad config */
uint64_t spw_state_bytes(const spw_config *cfg); /* W7 S8.1 state_bytes() equivalent */
int spw_run(spw_state *st); /* ramp+warmup+measured(+bursts)+teardown; 0 ok, !=0 abort */
void spw_counters_get(const spw_state *st, spw_counters *out);
void spw_destroy(spw_state *st);             /* after spw_run teardown already freed all blocks */
extern const char *const spw_size_labels[6]; /* P/8 P/4 P/2 P 2P 4P */
extern const size_t spw_size_bytes[6];
#endif
