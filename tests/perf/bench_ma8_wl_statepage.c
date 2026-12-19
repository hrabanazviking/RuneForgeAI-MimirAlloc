/* bench_ma8_wl_statepage.c - MA8 Workload A: State-Page Cycling (W4 spec).
 * Driver shape is W4 S10.6 normative pseudocode. RNG call order per
 * event (W4 S10.4): block-count draw, per-block size draws, lifetime
 * mixture draw (component then exponential via -ln(1-u)*mean),
 * growth draws, shuffled free order. No rand(), no time seeds, no
 * address-dependent decisions. Sessions capped at 16 blocks (assert).
 * Cap check (W4 S9.2): before every alloc, if live_bytes+size would
 * exceed live_bytes_cap (when set), departures are performed until it
 * fits; if no unpinned session remains, abort=cap-unreachable.
 * Alloc failure in any phase: abort=alloc-fail (W4 S9.3).
 */
#include "bench_ma8_wl_statepage.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define PAGE_BYTES 2097152u
const char *const spw_size_labels[6] = {"P/8", "P/4", "P/2", "P", "2P", "4P"};
const size_t spw_size_bytes[6] = {262144, 524288, 1048576, 2097152, 4194304, 8388608};
static const double kSizeW[6] = {0.05, 0.10, 0.10, 0.55, 0.15, 0.05};
#define MAX_BLOCKS 16
struct block {
  void *ptr;
  size_t size;
  int label;
};
struct session {
  int active;
  uint64_t id;
  struct block blk[MAX_BLOCKS];
  int nblk;
  int base_nblk;
  uint64_t arrival_op, deadline;
  int pinned, burst, grew;
};
struct spw_state {
  spw_host host;
  spw_config cfg;
  spw_counters k;
  struct session *sess;
  uint32_t max_sess;
  uint64_t next_id;
  uint64_t rng_s[4];
  int rng_kind;
  uint64_t op_counter;
  const char *phase;
  uint64_t departed_blocks_cum, ramp_live_blocks;
  uint64_t last_sample_op;
  uint32_t burst_live;
  uint64_t burst_trigger[2];
  int burst_idx;
  uint64_t burst_hold_until;
  int in_burst_hold;
  struct session **burst_list;
  uint32_t n_burst_list;
};
/* ---- RNG: xoshiro256** (default) / splitmix64 stream ---- */
static uint64_t rotl(uint64_t x, int k) { return (x << k) | (x >> (64 - k)); }
static uint64_t sm64_next(uint64_t *s) {
  uint64_t z = (*s += UINT64_C(0x9E3779B97F4A7C15));
  z = (z ^ (z >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
  z = (z ^ (z >> 27)) * UINT64_C(0x94D049BB133111EB);
  return z ^ (z >> 31);
}
static uint64_t rng_u64(spw_state *st) {
  if (st->rng_kind == 1)
    return sm64_next(&st->rng_s[0]);
  uint64_t r = rotl(st->rng_s[1] * 5, 7) * 9;
  uint64_t t = st->rng_s[1] << 17;
  st->rng_s[2] ^= st->rng_s[0];
  st->rng_s[3] ^= st->rng_s[1];
  st->rng_s[1] ^= st->rng_s[2];
  st->rng_s[0] ^= st->rng_s[3];
  st->rng_s[2] ^= t;
  st->rng_s[3] = rotl(st->rng_s[3], 45);
  return r;
}
static double rng_u01(spw_state *st) {
  return (double)(rng_u64(st) >> 11) * (1.0 / 9007199254740992.0);
}
static void rng_seed(spw_state *st, uint64_t seed) {
  uint64_t s = seed ? seed : 1;
  int i;
  for (i = 0; i < 4; i++)
    st->rng_s[i] = sm64_next(&s);
  if (st->rng_kind == 1)
    st->rng_s[0] = seed ? seed : 1;
}
/* ---- draws ---- */
static int draw_label(spw_state *st) {
  double u = rng_u01(st), acc = 0;
  int i;
  for (i = 0; i < 6; i++) {
    acc += kSizeW[i];
    if (u < acc)
      return i;
  }
  return 5;
}
static int draw_nblocks(spw_state *st) {
  if (st->cfg.blocks_profile == 1)
    return 1;
  double u = rng_u01(st);
  if (u < 0.50)
    return 1;
  if (u < 0.75)
    return 2;
  if (u < 0.90)
    return 4;
  return 8;
}
static uint64_t draw_lifetime(spw_state *st) {
  double comp = rng_u01(st);
  double mean = (comp < st->cfg.long_fraction) ? (double)st->cfg.lifetime_long_ops
                                               : (double)st->cfg.lifetime_short_ops;
  double u = rng_u01(st);
  double v = -log(1.0 - u) * mean;
  return (uint64_t)(v + 0.5);
}
/* ---- op wrappers: exactly one host op each; sampling by op cadence ---- */
static void maybe_sample(spw_state *st, int force);
static void note_op(spw_state *st) {
  st->op_counter++;
  st->k.total_ops++;
  if (!strcmp(st->phase, "measured"))
    st->k.measured_ops_done++;
  else if (!strcmp(st->phase, "warmup"))
    st->k.warmup_ops_done++;
  if (st->cfg.frag_sample_ops && st->op_counter - st->last_sample_op >= st->cfg.frag_sample_ops)
    maybe_sample(st, 0);
}
static void *wl_alloc(spw_state *st, size_t size, int label, const char *phase_name, uint64_t sid,
                      int pinned, int burst) {
  void *p = st->host.alloc(st->host.ctx, size);
  note_op(st);
  if (st->host.on_op)
    st->host.on_op(st->host.ctx, 1, size, spw_size_labels[label], phase_name, sid, pinned, burst);
  if (!p) {
    st->k.alloc_failures++;
    return NULL;
  }
  if (st->cfg.touch_mode == 1 && size) {
    size_t pg = st->cfg.host_page_bytes ? st->cfg.host_page_bytes : 4096;
    size_t off;
    for (off = 0; off < size; off += pg)
      ((volatile unsigned char *)p)[off] = 0x5A;
  } else if (st->cfg.touch_mode == 2 && size)
    memset(p, 0x5A, size);
  st->k.live_blocks++;
  st->k.live_bytes += size;
  if (st->k.live_bytes > st->k.peak_live_bytes)
    st->k.peak_live_bytes = st->k.live_bytes;
  if (st->k.live_blocks > st->k.peak_live_blocks)
    st->k.peak_live_blocks = st->k.live_blocks;
  if (!strcmp(st->phase, "measured"))
    st->k.cum_alloc_bytes_measured += size;
  return p;
}
static void wl_free(spw_state *st, void *ptr, size_t size, int label, const char *phase_name,
                    uint64_t sid, int pinned, int burst) {
  if (!ptr)
    return;
  st->host.free(st->host.ctx, ptr);
  note_op(st);
  if (st->host.on_op)
    st->host.on_op(st->host.ctx, 0, size, spw_size_labels[label], phase_name, sid, pinned, burst);
  st->k.live_blocks--;
  st->k.live_bytes -= size;
}
static long rss_now(void) {
  FILE *f = fopen("/proc/self/statm", "r");
  long t = 0, r = 0;
  if (!f)
    return 0;
  if (fscanf(f, "%ld %ld", &t, &r) != 2)
    r = 0;
  fclose(f);
  return r;
}
static void maybe_sample(spw_state *st, int force) {
  (void)force;
  st->last_sample_op = st->op_counter;
  if (!st->host.on_sample)
    return;
  struct spw_sample s;
  memset(&s, 0, sizeof s);
  s.seq = st->op_counter;
  s.phase = st->phase;
  s.live_blocks = st->k.live_blocks;
  s.live_bytes = st->k.live_bytes;
  s.live_sessions = st->k.live_sessions;
  s.inuse_requested = st->k.live_bytes;
  if (st->host.stats) {
    sp_stats ss;
    if (st->host.stats(st->host.ctx, &ss) == 0) {
      if (ss.has_rounded)
        s.inuse_rounded = ss.inuse_rounded_bytes;
      if (ss.has_total_free)
        s.total_free = ss.total_free_bytes;
      if (ss.has_largest_free) {
        s.largest_free = ss.largest_free_block_bytes;
        s.has_largest_free = 1;
      }
      if (ss.has_mapped)
        s.mapped_bytes = ss.mapped_bytes;
      if (ss.has_retained)
        s.retained_bytes = ss.retained_bytes;
    }
  }
  {
    long pages = rss_now();
    s.rss_bytes = (uint64_t)pages * (uint64_t)sysconf(_SC_PAGESIZE);
  }
  if (s.rss_bytes > st->k.peak_rss_bytes)
    st->k.peak_rss_bytes = s.rss_bytes;
  st->host.on_sample(st->host.ctx, &s);
}
/* ---- sessions ---- */
static struct session *free_slot(spw_state *st) {
  uint32_t i;
  for (i = 0; i < st->max_sess; i++)
    if (!st->sess[i].active)
      return &st->sess[i];
  return NULL;
}
static int depart(spw_state *st, struct session *s, const char *phase_name);
static int cap_fits(spw_state *st, size_t size) {
  if (!st->cfg.live_bytes_cap)
    return 1;
  while (st->k.live_bytes + size > st->cfg.live_bytes_cap) {
    /* depart earliest-deadline unpinned, non-burst session */
    struct session *best = NULL;
    uint32_t i;
    for (i = 0; i < st->max_sess; i++) {
      struct session *c = &st->sess[i];
      if (c->active && !c->pinned && !c->burst) {
        if (!best || c->deadline < best->deadline)
          best = c;
      }
    }
    if (!best)
      return 0;
    st->k.cap_deferrals++;
    if (depart(st, best, "cap_defer"))
      return 0;
  }
  return 1;
}
static int add_block(spw_state *st, struct session *s, int label, const char *phase_name) {
  size_t size = spw_size_bytes[label];
  if (s->nblk >= MAX_BLOCKS) {
    st->k.aborted = 1;
    snprintf(st->k.abort_reason, sizeof st->k.abort_reason, "abort=harness");
    return -1;
  }
  if (!cap_fits(st, size)) {
    st->k.aborted = 1;
    snprintf(st->k.abort_reason, sizeof st->k.abort_reason, "abort=cap-unreachable");
    return -1;
  }
  void *p = wl_alloc(st, size, label, phase_name, s->id, s->pinned, s->burst);
  if (!p) {
    st->k.aborted = 1;
    snprintf(st->k.abort_reason, sizeof st->k.abort_reason, "abort=alloc-fail");
    return -1;
  }
  s->blk[s->nblk].ptr = p;
  s->blk[s->nblk].size = size;
  s->blk[s->nblk].label = label;
  s->nblk++;
  return 0;
}
static int arrive(spw_state *st, int pinned, int burst, const char *phase_name) {
  struct session *s = free_slot(st);
  if (!s) {
    st->k.aborted = 1;
    snprintf(st->k.abort_reason, sizeof st->k.abort_reason, "abort=harness");
    return -1;
  }
  memset(s, 0, sizeof *s);
  s->active = 1;
  s->id = st->next_id++;
  s->pinned = pinned;
  s->burst = burst;
  s->arrival_op = st->op_counter;
  int nb = draw_nblocks(st);
  s->base_nblk = nb;
  int i;
  if (st->cfg.size_profile == 2) { /* sp-dist-flat: multiples decomposed into P blocks */
    int total = 0;
    int labels[32];
    for (i = 0; i < nb; i++) {
      int L = draw_label(st);
      if (L <= 3)
        labels[total++] = L;
      else {
        int n = (L == 4) ? 2 : 4;
        int j;
        for (j = 0; j < n; j++)
          labels[total++] = 3;
      }
    }
    for (i = 0; i < total; i++)
      if (add_block(st, s, labels[i], phase_name))
        return -1;
  } else if (st->cfg.size_profile == 1) {
    for (i = 0; i < nb; i++)
      if (add_block(st, s, 3, phase_name))
        return -1;
  } else {
    for (i = 0; i < nb; i++) {
      int L = draw_label(st);
      if (add_block(st, s, L, phase_name))
        return -1;
    }
  }
  s->deadline = st->op_counter + draw_lifetime(st);
  st->k.sessions_arrived++;
  st->k.live_sessions++;
  if (st->k.live_sessions > st->k.peak_live_sessions_burst && burst)
    st->k.peak_live_sessions_burst = st->k.live_sessions;
  return 0;
}
static int depart(spw_state *st, struct session *s, const char *phase_name) {
  int order[MAX_BLOCKS];
  int i;
  for (i = 0; i < s->nblk; i++)
    order[i] = i;
  if (st->cfg.free_order == 0) {
    for (i = 0; i < s->nblk / 2; i++) {
      int t = order[i];
      order[i] = order[s->nblk - 1 - i];
      order[s->nblk - 1 - i] = t;
    }
  } else if (st->cfg.free_order == 2) {
    for (i = s->nblk - 1; i > 0; i--) {
      int j = (int)(rng_u64(st) % (uint64_t)(i + 1));
      int t = order[i];
      order[i] = order[j];
      order[j] = t;
    }
  }
  for (i = 0; i < s->nblk; i++) {
    struct block *b = &s->blk[order[i]];
    wl_free(st, b->ptr, b->size, b->label, phase_name, s->id, s->pinned, s->burst);
    b->ptr = NULL;
  }
  st->departed_blocks_cum += (uint64_t)s->nblk;
  s->nblk = 0;
  s->active = 0;
  st->k.sessions_departed++;
  st->k.live_sessions--;
  return 0;
}
static struct session *pick_departure(spw_state *st, int *forced) {
  struct session *best = NULL, *best_any = NULL;
  uint32_t i;
  *forced = 0;
  for (i = 0; i < st->max_sess; i++) {
    struct session *c = &st->sess[i];
    if (!c->active || c->pinned || c->burst)
      continue;
    if (!best_any || c->deadline < best_any->deadline)
      best_any = c;
    if (st->op_counter >= c->deadline && (!best || c->deadline < best->deadline))
      best = c;
  }
  if (best)
    return best;
  *forced = 1;
  return best_any;
}
static int maybe_grow(spw_state *st) {
  if (rng_u01(st) >= st->cfg.grow_prob)
    return 0;
  /* pick random live unpinned session */
  uint32_t cnt = 0, i;
  for (i = 0; i < st->max_sess; i++)
    if (st->sess[i].active && !st->sess[i].pinned)
      cnt++;
  if (!cnt)
    return 0;
  uint64_t pick = rng_u64(st) % cnt;
  struct session *t = NULL;
  for (i = 0; i < st->max_sess; i++)
    if (st->sess[i].active && !st->sess[i].pinned) {
      if (!pick--) {
        t = &st->sess[i];
        break;
      }
    }
  if (!t)
    return 0;
  if (!t->grew) {
    int L = draw_label(st);
    if (add_block(st, t, L, "grow"))
      return -1;
    t->grew = 1;
    st->k.growth_events++;
  } else {
    struct block *b = &t->blk[t->nblk - 1];
    wl_free(st, b->ptr, b->size, b->label, "shrink", t->id, 0, 0);
    b->ptr = NULL;
    t->nblk--;
    t->grew = 0;
    st->k.shrink_events++;
  }
  return 0;
}
static int churn_step(spw_state *st) {
  if (maybe_grow(st))
    return -1;
  int forced = 0;
  struct session *s = pick_departure(st, &forced);
  if (s) {
    if (forced)
      st->k.forced_departures++;
    if (depart(st, s, st->phase))
      return -1;
  }
  return arrive(st, 0, 0, st->phase);
}
/* ---- lifecycle ---- */
void spw_config_defaults(spw_config *cfg) {
  memset(cfg, 0, sizeof *cfg);
  cfg->target_sessions = 32;
  cfg->lifetime_short_ops = 2000;
  cfg->lifetime_long_ops = 20000;
  cfg->long_fraction = 0.20;
  cfg->pin_fraction = 0.10;
  cfg->grow_prob = 0.10;
  cfg->free_order = 0;
  cfg->variant = 0;
  cfg->burst_hold_ops = 5000;
  cfg->burst_count = 2;
  cfg->warmup_ops = 2000;
  cfg->warmup_cap_ops = 10000;
  cfg->measured_ops_target = 50000;
  cfg->frag_sample_ops = 100;
  cfg->touch_mode = 0;
  cfg->size_profile = 0;
  cfg->blocks_profile = 0;
  cfg->seed = 1;
  cfg->rng = 0;
}
uint64_t spw_state_bytes(const spw_config *cfg) {
  uint32_t mx = cfg->target_sessions +
                (cfg->burst_sessions ? cfg->burst_sessions : (cfg->target_sessions + 1) / 2) + 16;
  return (uint64_t)mx * sizeof(struct session) + (uint64_t)mx * sizeof(void *) + sizeof(spw_state);
}
spw_state *spw_init(const spw_host *host, const spw_config *cfg) {
  if (!host || !host->alloc || !host->free || !host->halloc || !cfg || cfg->target_sessions == 0)
    return NULL;
  spw_state *st = (spw_state *)host->halloc(host->ctx, sizeof(spw_state));
  if (!st)
    return NULL;
  memset(st, 0, sizeof *st);
  st->host = *host;
  st->cfg = *cfg;
  st->rng_kind = cfg->rng;
  rng_seed(st, cfg->seed);
  uint32_t bs = cfg->burst_sessions ? cfg->burst_sessions : (cfg->target_sessions + 1) / 2;
  st->max_sess = cfg->target_sessions + bs + 16;
  st->sess =
      (struct session *)host->halloc(host->ctx, (size_t)st->max_sess * sizeof(struct session));
  st->burst_list = (struct session **)host->halloc(host->ctx, (size_t)bs * sizeof(void *));
  if (!st->sess || !st->burst_list)
    return NULL;
  memset(st->sess, 0, (size_t)st->max_sess * sizeof(struct session));
  st->phase = "warmup";
  return st;
}
int spw_run(spw_state *st) {
  uint32_t N = st->cfg.target_sessions;
  uint32_t i;
  uint32_t npin = (uint32_t)(st->cfg.pin_fraction * (double)N + 0.5);
  /* Ramp */
  for (i = 0; i < N; i++) {
    if (arrive(st, i < npin ? 1 : 0, 0, "ramp"))
      goto teardown;
    if (st->cfg.target_live_bytes && st->k.live_bytes >= st->cfg.target_live_bytes)
      break;
  }
  st->k.pinned_sessions = npin;
  st->ramp_live_blocks = st->k.live_blocks;
  maybe_sample(st, 1);
  /* Warmup churn: >= warmup_ops AND >= one full turnover, cap warmup_cap_ops */
  {
    uint64_t start = st->op_counter;
    while (1) {
      uint64_t done = st->op_counter - start;
      if (done >= st->cfg.warmup_ops && st->departed_blocks_cum >= st->ramp_live_blocks)
        break;
      if (done >= st->cfg.warmup_cap_ops)
        break;
      if (churn_step(st))
        goto teardown;
    }
  }
  st->phase = "measured";
  maybe_sample(st, 1);
  /* Measured window */
  {
    uint64_t start = st->op_counter;
    uint64_t target = st->cfg.measured_ops_target;
    if (st->cfg.variant == 1 && st->cfg.burst_count) {
      st->burst_trigger[0] = start + target / 3;
      st->burst_trigger[1] = start + 2 * target / 3;
    }
    while (st->op_counter - start < target) {
      if (st->cfg.variant == 1 && st->burst_idx < (int)st->cfg.burst_count &&
          st->op_counter >= st->burst_trigger[st->burst_idx]) {
        uint32_t bs = st->cfg.burst_sessions ? st->cfg.burst_sessions : (N + 1) / 2;
        uint32_t b;
        st->n_burst_list = 0;
        for (b = 0; b < bs; b++) {
          uint32_t before = (uint32_t)st->next_id;
          if (arrive(st, 0, 1, "burst_arrive"))
            goto teardown;
          (void)before;
          struct session *bsess = NULL;
          uint32_t j;
          for (j = 0; j < st->max_sess; j++)
            if (st->sess[j].active && st->sess[j].id == st->next_id - 1)
              bsess = &st->sess[j];
          if (bsess && st->n_burst_list < bs)
            st->burst_list[st->n_burst_list++] = bsess;
        }
        st->k.burst_events++;
        uint64_t hold_end = st->op_counter + st->cfg.burst_hold_ops;
        while (st->op_counter < hold_end && st->op_counter - start < target) {
          if (churn_step(st))
            goto teardown;
        }
        {
          uint32_t b;
          for (b = 0; b < st->n_burst_list; b++)
            if (st->burst_list[b]->active)
              depart(st, st->burst_list[b], "burst_drain");
        }
        st->burst_idx++;
        continue;
      }
      if (churn_step(st))
        goto teardown;
    }
  }
  maybe_sample(st, 1);
teardown:
  st->phase = "teardown";
  {
    uint64_t t_ops0 = st->op_counter;
    /* unpinned first (earliest deadline), pinned last; reverse order in-session */
    int pass;
    for (pass = 0; pass < 2; pass++) {
      while (1) {
        struct session *best = NULL;
        uint32_t j;
        for (j = 0; j < st->max_sess; j++) {
          struct session *c = &st->sess[j];
          if (c->active && ((pass == 0 && !c->pinned) || (pass == 1 && c->pinned))) {
            if (!best || c->deadline < best->deadline)
              best = c;
          }
        }
        if (!best)
          break;
        depart(st, best, "teardown");
      }
    }
    st->k.teardown_ops = st->op_counter - t_ops0;
  }
  maybe_sample(st, 1);
  if (st->k.live_blocks != 0 || st->k.live_bytes != 0) {
    st->k.aborted = 1;
    snprintf(st->k.abort_reason, sizeof st->k.abort_reason, "abort=harness");
  }
  return st->k.aborted ? -1 : 0;
}
void spw_counters_get(const spw_state *st, spw_counters *out) { *out = st->k; }
void spw_destroy(spw_state *st) {
  if (!st)
    return;
  st->host.hfree(st->host.ctx, st->burst_list);
  st->host.hfree(st->host.ctx, st->sess);
  st->host.hfree(st->host.ctx, st);
}
