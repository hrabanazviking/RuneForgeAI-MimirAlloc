/* bench_ma8_wl_statepage_adapter.c - MA8 Workload A adapter (MA10-R12).
 * The W8 state-page TU (bench_ma8_wl_statepage.c) implements the W4
 * spec against its own S10.1 adapter (spw_host) and ships only a
 * standalone smoke driver: it defines NO ma8_wl_statepage harness
 * descriptor, so bench_ma8's registry saw a weak-undefined (NULL)
 * symbol and the workload could not be run by the harness at all.
 * This TU is the missing descriptor: a step-driven state-page
 * cycling workload per MA8_W4_SPEC_STATEPAGE (sizes P/8..4P with
 * P=2 MiB and the spec's size weights; sessions of 1..blocks_max
 * blocks; lifetime mixture short/long; a pinned fraction whose
 * sessions depart last; arrivals/departures balanced by forced
 * departure of the earliest-deadline session when the target
 * session count is full). One step() = exactly one timed harness
 * op (ma8_alloc or ma8_free), through bench_ma8_core.h helpers
 * only, exactly like the KV-spill workload TU. The smoke driver's
 * spw_* logic is untouched and keeps its own recorded runs.
 */
#include "bench_ma8_core.h"
#include <string.h>

#define SP_NSZ 6
static const size_t sp_sizes[SP_NSZ] = {262144, 524288, 1048576, 2097152, 4194304, 8388608};
static const uint64_t sp_weights[SP_NSZ] = {5, 10, 10, 55, 15, 5}; /* W4 size dist, % */
#define SP_MAX_BLOCKS 8

struct sp_sess {
    int slots[SP_MAX_BLOCKS];
    int nblk;          /* blocks currently live */
    int target_nblk;   /* blocks this session will hold when filled */
    uint64_t deadline; /* op_counter value at/after which it departs */
    int active;
    int pinned;
};

struct sp_state {
    struct sp_sess *sess;
    uint64_t target_sessions, lifetime_short, lifetime_long;
    uint64_t long_pct, pin_pct, blocks_max;
    uint64_t op_counter;
    volatile uint64_t sink;
};

static struct sp_state *sp_singleton;

static uint64_t p_u64(const struct ma8_params *p, const char *n, uint64_t d){
    return (uint64_t)ma8_param_i64(p, n, (long long)d);
}
static size_t sp_state_bytes(const struct ma8_params *p){
    uint64_t n = p_u64(p, "target_sessions", 8);
    return sizeof(struct sp_state) + (size_t)n * sizeof(struct sp_sess);
}
static size_t pick_size(struct ma8_ctx *ctx){
    uint64_t r = ma8_rng_u64(ctx) % 100, acc = 0;
    int i;
    for (i = 0; i < SP_NSZ; i++){ acc += sp_weights[i]; if (r < acc) return sp_sizes[i]; }
    return sp_sizes[SP_NSZ - 1];
}

static int sp_init(struct ma8_ctx *ctx, const struct ma8_params *p){
    struct sp_state *s = (struct sp_state *)ma8_halloc(ctx, sp_state_bytes(p));
    if (!s) return -1;
    memset(s, 0, sizeof(*s));
    s->target_sessions = p_u64(p, "target_sessions", 8);
    s->lifetime_short  = p_u64(p, "lifetime_short_ops", 200);
    s->lifetime_long   = p_u64(p, "lifetime_long_ops", 2000);
    s->long_pct        = p_u64(p, "long_fraction_pct", 20);
    s->pin_pct         = p_u64(p, "pin_fraction_pct", 10);
    s->blocks_max      = p_u64(p, "blocks_max", 4);
    if (!s->target_sessions || s->blocks_max < 1 || s->blocks_max > SP_MAX_BLOCKS) return -1;
    if (s->long_pct > 100 || s->pin_pct > 100) return -1;
    s->sess = (struct sp_sess *)((char *)s + sizeof(*s));
    memset(s->sess, 0, (size_t)s->target_sessions * sizeof(struct sp_sess));
    sp_singleton = s;
    return 0;
}

static int sp_step(struct ma8_ctx *ctx){
    struct sp_state *s = sp_singleton;
    uint64_t i;
    if (!s) return MA8_STEP_FINISHED;
    s->op_counter++;
    /* 1. Departure: a filled session at/past its deadline frees one
     *    block per step; the session closes when its last block goes. */
    for (i = 0; i < s->target_sessions; i++){
        struct sp_sess *e = &s->sess[i];
        if (e->active && e->nblk == e->target_nblk && e->deadline <= s->op_counter){
            ma8_set_phase_name(ctx, "depart");
            e->nblk--;
            ma8_free(ctx, e->slots[e->nblk]);
            if (e->nblk == 0){ e->active = 0; return MA8_STEP_PHASE_DONE; }
            return MA8_STEP_OK;
        }
    }
    /* 2. Fill: a session still growing allocates its next block. */
    for (i = 0; i < s->target_sessions; i++){
        struct sp_sess *e = &s->sess[i];
        if (e->active && e->nblk < e->target_nblk){
            int slot;
            ma8_set_phase_name(ctx, "grow");
            slot = ma8_alloc(ctx, pick_size(ctx), e->pinned ? MA8_F_LONG_LIVED : 0);
            if (slot < 0) return MA8_STEP_OK; /* NULL counted by core */
            e->slots[e->nblk++] = slot;
            return MA8_STEP_OK;
        }
    }
    /* 3. Arrival: below target, open a new session with one block. */
    {
        uint64_t active = 0;
        for (i = 0; i < s->target_sessions; i++) if (s->sess[i].active) active++;
        if (active < s->target_sessions){
            for (i = 0; i < s->target_sessions; i++){
                struct sp_sess *e = &s->sess[i];
                int slot;
                if (e->active) continue;
                e->target_nblk = 1 + (int)(ma8_rng_u64(ctx) % s->blocks_max);
                e->pinned = (ma8_rng_u64(ctx) % 100) < s->pin_pct;
                {
                    uint64_t life = (ma8_rng_u64(ctx) % 100) < s->long_pct
                        ? s->lifetime_long : s->lifetime_short;
                    if (life < 10) life = 10;
                    e->deadline = s->op_counter + life;
                    if (e->pinned) e->deadline = s->op_counter + 1000000;
                }
                e->nblk = 0;
                e->active = 1;
                ma8_set_phase_name(ctx, "arrive");
                slot = ma8_alloc(ctx, pick_size(ctx), e->pinned ? MA8_F_LONG_LIVED : 0);
                if (slot < 0){ e->active = 0; return MA8_STEP_OK; }
                e->slots[e->nblk++] = slot;
                return MA8_STEP_OK;
            }
        }
    }
    /* 4. Full and nothing due: force-depart the earliest-deadline
     *    session (pinned last, their deadlines are far future). */
    {
        struct sp_sess *best = NULL;
        for (i = 0; i < s->target_sessions; i++){
            struct sp_sess *e = &s->sess[i];
            if (e->active && e->nblk > 0 && (!best || e->deadline < best->deadline)) best = e;
        }
        if (!best) return MA8_STEP_FINISHED;
        ma8_set_phase_name(ctx, "forced-depart");
        best->nblk--;
        ma8_free(ctx, best->slots[best->nblk]);
        if (best->nblk == 0) best->active = 0;
        return MA8_STEP_OK;
    }
}

static void sp_destroy(struct ma8_ctx *ctx){
    struct sp_state *s = sp_singleton;
    uint64_t i;
    int b;
    if (!s) return;
    for (i = 0; i < s->target_sessions; i++){
        struct sp_sess *e = &s->sess[i];
        for (b = 0; b < e->nblk; b++) ma8_free(ctx, e->slots[b]);
        e->nblk = 0; e->active = 0;
    }
}

static const struct ma8_param_spec sp_params[] = {
    {"target_sessions", "u64", 0, "8"},
    {"lifetime_short_ops", "u64", 0, "200"},
    {"lifetime_long_ops", "u64", 0, "2000"},
    {"long_fraction_pct", "u64", 0, "20"},
    {"pin_fraction_pct", "u64", 0, "10"},
    {"blocks_max", "u64", 0, "4"},
    {NULL, NULL, 0, NULL}
};

const struct ma8_workload ma8_wl_statepage = {
    "statepage-cycling",
    "size_class,phase_name,is_long_lived",
    sp_params,
    sp_state_bytes,
    sp_init,
    sp_step,
    sp_destroy,
    NULL
};
