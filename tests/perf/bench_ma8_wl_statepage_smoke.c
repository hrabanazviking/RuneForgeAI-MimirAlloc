/* bench_ma8_wl_statepage_smoke.c - standalone smoke driver for the
 * state-page workload module (MA8-S3, W8). Used until the W11-R
 * bench_ma8 harness core (bench_ma8_core.h) lands: it provides the
 * host side of bench_ma8_wl_statepage.h -- one timed backend op per
 * callback (CLOCK_MONOTONIC_RAW, W3 S4.1), pre-allocated latency
 * arrays, W3 S5 header + S6.2 sample rows with W4 S7.5 extra columns,
 * and W4 S7.4 counters on stdout. Backend is CLI-selected in this
 * one binary (W7 S1.2): --backend mimiralloc|system. Mimir leg links
 * LIBOBJS and uses the internal stats route (tests/core header);
 * system leg stats are unavailable (FRAG_UNSUPPORTED for Metric A
 * on both legs: no largest_free_block exists, W4 S7.3).
 * SMOKE ONLY in this slice: tiny parameters, seconds long.
 */
#define _POSIX_C_SOURCE 200809L
#include "bench_ma8_wl_statepage.h"
#include "mimir_alloc.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#ifdef SPW_WITH_STATS
#include "../core/mimir_stats_j002.h"
#endif
static int use_mimir = 1;
static uint64_t now_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
  return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}
static uint64_t *lat_a, *lat_f;
static uint64_t na, nf, cap_lat;
static FILE *out;
static const char *cur_phase = "warmup";
static void *h_alloc(void *ctx, size_t size) {
  uint64_t t0 = now_ns();
  void *p = use_mimir ? mimir_malloc(size) : malloc(size);
  uint64_t t1 = now_ns();
  (void)ctx;
  if (p && na < cap_lat)
    lat_a[na] = t1 - t0;
  if (p)
    na++;
  return p;
}
static void h_free(void *ctx, void *ptr) {
  uint64_t t0 = now_ns();
  if (use_mimir)
    mimir_free(ptr);
  else
    free(ptr);
  uint64_t t1 = now_ns();
  (void)ctx;
  if (nf < cap_lat)
    lat_f[nf] = t1 - t0;
  nf++;
}
static int h_stats(void *ctx, sp_stats *o) {
  (void)ctx;
  memset(o, 0, sizeof *o);
#ifdef SPW_WITH_STATS
  if (use_mimir) {
    struct mimir_stats st;
    if (mimir_core_stats_snapshot(&st) != 0)
      return -1;
    o->has_rounded = 1;
    o->inuse_rounded_bytes = st.live_span_bytes + st.live_mapping_bytes;
    o->has_mapped = 1;
    o->mapped_bytes = st.bytes_mapped;
    o->has_retained = 1;
    o->retained_bytes = st.bytes_cached;
    return 0;
  }
#endif
  return -1;
}
static void *h_halloc(void *ctx, size_t n) {
  (void)ctx;
  return malloc(n);
}
static void h_hfree(void *ctx, void *p) {
  (void)ctx;
  free(p);
}
static void h_sample(void *ctx, const struct spw_sample *s) {
  (void)ctx;
  cur_phase = s->phase;
  fprintf(
      out, "sample,%llu,%s,,%llu,,,,%llu,%llu,%llu,%llu,%llu,,%llu,,%llu,,,,%s,0,0,,%u\n",
      (unsigned long long)s->seq, s->phase, (unsigned long long)now_ns(),
      (unsigned long long)s->live_blocks, (unsigned long long)s->live_bytes,
      (unsigned long long)s->inuse_requested, (unsigned long long)s->inuse_rounded,
      (unsigned long long)s->total_free, (unsigned long long)s->rss_bytes,
      (unsigned long long)(s->rss_bytes > s->inuse_rounded ? s->rss_bytes - s->inuse_rounded : 0),
      s->phase, s->live_sessions);
}
static int cmp_u64(const void *a, const void *b) {
  uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
  return (x > y) - (x < y);
}
static uint64_t pct(uint64_t *v, uint64_t n, double p) {
  if (!n)
    return 0;
  qsort(v, (size_t)n, sizeof(uint64_t), cmp_u64);
  uint64_t i = (uint64_t)(p / 100.0 * (double)n + 0.999999);
  if (i < 1)
    i = 1;
  if (i > n)
    i = n;
  return v[i - 1];
}
int main(int argc, char **argv) {
  spw_config cfg;
  spw_config_defaults(&cfg);
  cfg.target_sessions = 4;
  cfg.warmup_ops = 20;
  cfg.warmup_cap_ops = 200;
  cfg.measured_ops_target = 200;
  cfg.frag_sample_ops = 50;
  cfg.burst_hold_ops = 100;
  const char *outpath = "/tmp/statepage_smoke.csv";
  const char *backend = "mimiralloc";
  int i;
  for (i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--backend") && i + 1 < argc)
      backend = argv[++i];
    else if (!strcmp(argv[i], "--target-sessions") && i + 1 < argc)
      cfg.target_sessions = (uint32_t)strtoul(argv[++i], 0, 10);
    else if (!strcmp(argv[i], "--warmup-ops") && i + 1 < argc)
      cfg.warmup_ops = strtoull(argv[++i], 0, 10);
    else if (!strcmp(argv[i], "--measured-ops") && i + 1 < argc)
      cfg.measured_ops_target = strtoull(argv[++i], 0, 10);
    else if (!strcmp(argv[i], "--seed") && i + 1 < argc)
      cfg.seed = strtoull(argv[++i], 0, 10);
    else if (!strcmp(argv[i], "--variant") && i + 1 < argc)
      cfg.variant = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--out") && i + 1 < argc)
      outpath = argv[++i];
    else {
      fprintf(stderr, "unknown arg %s\n", argv[i]);
      return 2;
    }
  }
  use_mimir = strcmp(backend, "system") != 0;
  cap_lat = 1000000;
  lat_a = (uint64_t *)malloc((size_t)cap_lat * 8);
  lat_f = (uint64_t *)malloc((size_t)cap_lat * 8);
  if (!lat_a || !lat_f)
    return 3;
  out = fopen(outpath, "w");
  if (!out)
    return 5;
  char host[128] = "unknown";
  gethostname(host, sizeof host - 1);
  long ps = sysconf(_SC_PAGESIZE);
  fprintf(
      out,
      "# format: mimiralloc-ma8-raw v1\n# hostname: %s\n# page_size_bytes: %ld\n# machine_class: "
      "pi\n# allocator_name: %s (CLI-selected in standalone smoke driver; mimir leg linked from "
      "LIBOBJS)\n# allocator_commit: %s\n# workload: statepage-cycling\n# workload_params: "
      "target_sessions=%u;warmup_ops=%llu;measured_ops_target=%llu;seed=%llu;size_profile=sp-dist-"
      "v1;blocks_profile=sp-blocks-v1;lifetime_short_ops=%llu;lifetime_long_ops=%llu;long_fraction="
      "0.20;pin_fraction=0.10;grow_prob=0.10;free_order=reverse;variant=%s;frag_sample_ops=%llu;"
      "touch_mode=none;op_types=alloc,free;warmup_rule=statepage-v1;frag_cadence=statepage-100\n# "
      "rng_algorithm: xoshiro256**\n# rng_seed: %llu\n# threads: 1\n# inuse_semantics: rounded\n# "
      "stats_sync: single-threaded\n# latency_storage: array\n# harness_alloc: prealloc-system "
      "(smoke driver)\n# notes: SINGLE-RUN SMOKE ONLY (W8 slice proof, not a campaign run); "
      "FRAG_UNSUPPORTED (no largest_free_block)\n# END HEADER\n",
      host, ps, use_mimir ? "mimiralloc" : "glibc", SPW_ALLOCATOR_COMMIT, cfg.target_sessions,
      (unsigned long long)cfg.warmup_ops, (unsigned long long)cfg.measured_ops_target,
      (unsigned long long)cfg.seed, (unsigned long long)cfg.lifetime_short_ops,
      (unsigned long long)cfg.lifetime_long_ops, cfg.variant ? "burst" : "steady",
      (unsigned long long)cfg.frag_sample_ops, (unsigned long long)cfg.seed);
  fprintf(out,
          "row_type,seq,phase,op_type,timestamp_ns,latency_ns,size_bytes,ptr_class,live_blocks,"
          "live_bytes,inuse_requested_bytes,inuse_rounded_bytes,total_free_bytes,largest_free_"
          "block_bytes,rss_bytes,frag_ext,rss_gap_bytes,session_id,block_seq_in_session,size_label,"
          "phase_name,is_long_lived,is_burst,forced_departure,live_sessions\n");
  spw_host h;
  memset(&h, 0, sizeof h);
  h.alloc = h_alloc;
  h.free = h_free;
  h.stats = h_stats;
  h.halloc = h_halloc;
  h.hfree = h_hfree;
  h.on_sample = h_sample;
  spw_state *st = spw_init(&h, &cfg);
  if (!st) {
    fprintf(stderr, "init failed\n");
    return 6;
  }
  int rc = spw_run(st);
  spw_counters k;
  spw_counters_get(st, &k);
  fprintf(out,
          "# TRAILER\n# run_status: %s\n# measured_ops: %llu\n# warmup_ops_done: %llu\n# "
          "sessions_arrived: %llu\n# sessions_departed: %llu\n# forced_departures: %llu\n# "
          "alloc_failures: %llu\n# abort_reason: %s\n",
          rc ? "aborted" : "complete", (unsigned long long)k.measured_ops_done,
          (unsigned long long)k.warmup_ops_done, (unsigned long long)k.sessions_arrived,
          (unsigned long long)k.sessions_departed, (unsigned long long)k.forced_departures,
          (unsigned long long)k.alloc_failures, k.abort_reason);
  fclose(out);
  uint64_t ap50 = pct(lat_a, na < cap_lat ? na : cap_lat, 50),
           ap99 = pct(lat_a, na < cap_lat ? na : cap_lat, 99),
           amax = na ? lat_a[(na < cap_lat ? na : cap_lat) - 1] : 0;
  uint64_t fp50 = pct(lat_f, nf < cap_lat ? nf : cap_lat, 50),
           fp99 = pct(lat_f, nf < cap_lat ? nf : cap_lat, 99),
           fmax = nf ? lat_f[(nf < cap_lat ? nf : cap_lat) - 1] : 0;
  printf("statepage-smoke backend=%s rc=%d ops=%llu measured_ops=%llu allocs=%llu frees=%llu "
         "alloc_p50=%llu alloc_p99=%llu alloc_max=%llu free_p50=%llu free_p99=%llu free_max=%llu "
         "arrived=%llu departed=%llu forced=%llu growth=%llu shrink=%llu peak_live_bytes=%llu "
         "failures=%llu out=%s\n",
         backend, rc, (unsigned long long)k.total_ops, (unsigned long long)k.measured_ops_done,
         (unsigned long long)na, (unsigned long long)nf, (unsigned long long)ap50,
         (unsigned long long)ap99, (unsigned long long)amax, (unsigned long long)fp50,
         (unsigned long long)fp99, (unsigned long long)fmax, (unsigned long long)k.sessions_arrived,
         (unsigned long long)k.sessions_departed, (unsigned long long)k.forced_departures,
         (unsigned long long)k.growth_events, (unsigned long long)k.shrink_events,
         (unsigned long long)k.peak_live_bytes, (unsigned long long)k.alloc_failures, outpath);
  spw_destroy(st);
  free(lat_a);
  free(lat_f);
  return rc;
}
