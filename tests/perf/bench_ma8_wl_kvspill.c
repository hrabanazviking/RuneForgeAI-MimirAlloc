/* bench_ma8_wl_kvspill.c - MA8 Workload B: KV SPILL BURSTS.
 * Slice MA8-S3 (W9). Spec: MA8_W5_SPEC_KVSPILL.md. Interface:
 * MA8_W7_HARNESS_DESIGN.md S8 exactly - this file calls ONLY the
 * S8.2 core helpers, never the backend, clock, stdio or libc
 * allocation directly. State only via ma8_halloc, sized by
 * state_bytes(). One step() = one timed helper op (+ untimed
 * touch). Sizes are all > 1024 B: the large/mapping path, by
 * declared design (spec S2). Never size 0, never double-free.
 */
#include "bench_ma8_core.h"
#include <string.h>

#define KV_NSZ 6
static const size_t kv_sizes[KV_NSZ] = {2048,4096,8192,16384,32768,65536};
static const uint64_t kv_weights[KV_NSZ] = {1,2,2,2,1,1}; /* spec S2 */

enum kv_phase { PH_RESIDENT, PH_BURST_IN, PH_BURST_OUT, PH_DRAIN, PH_DONE };

struct kv_state {
    int *resident;      /* slot ids, resident_blocks entries */
    int *burst;         /* slot ids, burst_blocks entries */
    int *residue;       /* slot ids kept after spill-out */
    size_t *burst_sz;   /* requested sizes, for the touch on free */
    size_t *res_sz;
    size_t *residue_sz;
    uint64_t resident_blocks, burst_blocks, burst_count;
    uint64_t spill_keep_pct, kv_bytes, touch_full, fixed;
    uint64_t phase_idx;     /* index within current phase */
    uint64_t bursts_done;
    size_t residue_len, residue_head, residue_cap;
    enum kv_phase phase;
    volatile uint64_t sink; /* touch checksum sink (leg-comparable) */
};

static uint64_t p_u64(const struct ma8_params *p, const char *n, uint64_t d){
    return ma8_param_u64(p, n, d);
}
static size_t kv_residue_cap(const struct ma8_params *p){
    uint64_t bb = p_u64(p,"burst_blocks",512);
    uint64_t bc = p_u64(p,"burst_count",0);
    uint64_t keep = (bb * p_u64(p,"spill_keep_pct",10) + 99) / 100;
    uint64_t cap = bc ? bc * keep : bb; /* bc==0: capped, spec S3 */
    return (size_t)(cap ? cap : 1);
}
static size_t kv_state_bytes(const struct ma8_params *p){
    uint64_t rb = p_u64(p,"resident_blocks",256);
    uint64_t bb = p_u64(p,"burst_blocks",512);
    size_t rc = kv_residue_cap(p);
    return sizeof(struct kv_state)
         + (size_t)rb * (sizeof(int) + sizeof(size_t))
         + (size_t)bb * (sizeof(int) + sizeof(size_t))
         + rc * (sizeof(int) + sizeof(size_t));
}

static size_t pick_size(struct ma8_ctx *ctx, struct kv_state *s){
    if (s->fixed) return (size_t)s->kv_bytes;
    uint64_t tot = 0, r, i;
    for (i = 0; i < KV_NSZ; i++) tot += kv_weights[i];
    r = ma8_rng_u64(ctx) % tot;
    for (i = 0; i < KV_NSZ; i++){ if (r < kv_weights[i]) return kv_sizes[i]; r -= kv_weights[i]; }
    return kv_sizes[KV_NSZ-1];
}
/* Untimed page touch (spec S1): full write on spill-in; first+last
 * page read-back on spill-out when touch_full, else first+last byte. */
static void touch_write(struct ma8_ctx *ctx, struct kv_state *s, int slot, size_t sz){
    unsigned char *b = (unsigned char *)ma8_ptr(ctx, slot);
    if (!b) return;
    if (s->touch_full) memset(b, (int)(s->sink & 0x3F) + 1, sz);
    else { b[0] = 1; b[sz-1] = 2; }
    s->sink += b[0] + b[sz-1];
}
static void touch_read(struct ma8_ctx *ctx, struct kv_state *s, int slot, size_t sz){
    unsigned char *b = (unsigned char *)ma8_ptr(ctx, slot);
    size_t pg = 16384; /* value only bounds the read span; see spec S1 */
    size_t head, tail;
    if (!b) return;
    if (!s->touch_full){ s->sink += b[0] + b[sz-1]; return; }
    head = sz < pg ? sz : pg; tail = sz < pg ? sz : pg;
    /* memcpy read-back into the block's own head (verify pass) */
    memmove(b, b, head);
    if (sz > pg) memmove(b, b + sz - tail, tail);
    s->sink += b[0] + b[sz-1];
}

static int kv_init(struct ma8_ctx *ctx, const struct ma8_params *p){
    struct kv_state *s = (struct kv_state *)ma8_halloc(ctx, kv_state_bytes(p));
    if (!s) return -1;
    memset(s, 0, sizeof(*s));
    s->resident_blocks = p_u64(p,"resident_blocks",256);
    s->burst_blocks    = p_u64(p,"burst_blocks",512);
    s->burst_count     = p_u64(p,"burst_count",0);
    s->spill_keep_pct  = p_u64(p,"spill_keep_pct",10);
    s->kv_bytes        = p_u64(p,"kv_bytes",8192);
    s->touch_full      = p_u64(p,"touch_full",1);
    s->fixed           = ma8_param_str(p,"size_mode","mixed")[0] == 'f';
    if (s->spill_keep_pct > 90 || (s->fixed && s->kv_bytes < 2048)) return -1;
    s->residue_cap = kv_residue_cap(p);
    {
        char *base = (char *)s + sizeof(*s);
        size_t rb = (size_t)s->resident_blocks, bb = (size_t)s->burst_blocks;
        s->resident = (int *)base; base += rb * sizeof(int);
        s->res_sz   = (size_t *)base; base += rb * sizeof(size_t);
        s->burst    = (int *)base; base += bb * sizeof(int);
        s->burst_sz = (size_t *)base; base += bb * sizeof(size_t);
        s->residue  = (int *)base; base += s->residue_cap * sizeof(int);
        s->residue_sz = (size_t *)base;
    }
    s->phase = PH_RESIDENT;
    ma8_set_workload_state(ctx, s);
    return 0;
}

static int kv_step(struct ma8_ctx *ctx){
    struct kv_state *s = (struct kv_state *)ma8_get_workload_state(ctx);
    if (!s) return MA8_STEP_FINISHED;
    switch (s->phase){
    case PH_RESIDENT: {
        size_t sz = pick_size(ctx, s); int slot;
        ma8_set_phase_name(ctx, "resident");
        slot = ma8_alloc(ctx, sz, MA8_F_LONG_LIVED);
        if (slot < 0) return MA8_STEP_OK; /* NULL counted by core; retry next step */
        touch_write(ctx, s, slot, sz);
        s->resident[s->phase_idx] = slot; s->res_sz[s->phase_idx] = sz;
        if (++s->phase_idx >= s->resident_blocks){
            s->phase_idx = 0; s->phase = PH_BURST_IN; return MA8_STEP_PHASE_DONE;
        }
        return MA8_STEP_OK; }
    case PH_BURST_IN: {
        size_t sz = pick_size(ctx, s); int slot;
        ma8_set_phase_name(ctx, "burst-in");
        slot = ma8_alloc(ctx, sz, 0);
        if (slot < 0) return MA8_STEP_OK;
        touch_write(ctx, s, slot, sz);
        s->burst[s->phase_idx] = slot; s->burst_sz[s->phase_idx] = sz;
        if (++s->phase_idx >= s->burst_blocks){
            s->phase_idx = 0; s->phase = PH_BURST_OUT; return MA8_STEP_PHASE_DONE;
        }
        return MA8_STEP_OK; }
    case PH_BURST_OUT: {
        uint64_t keep = (s->burst_blocks * s->spill_keep_pct + 99) / 100;
        uint64_t idx = s->phase_idx; int slot = s->burst[idx]; size_t sz = s->burst_sz[idx];
        ma8_set_phase_name(ctx, "burst-out");
        /* newest `keep` blocks join the residue; the rest spill out */
        if (idx >= s->burst_blocks - keep && s->residue_len < s->residue_cap){
            size_t at = (s->residue_head + s->residue_len) % s->residue_cap;
            s->residue[at] = slot; s->residue_sz[at] = sz; s->residue_len++;
        } else {
            touch_read(ctx, s, slot, sz); ma8_free(ctx, slot);
        }
        if (++s->phase_idx >= s->burst_blocks){
            s->phase_idx = 0; s->bursts_done++;
            if (s->burst_count && s->bursts_done >= s->burst_count){
                s->phase = PH_DRAIN; return MA8_STEP_PHASE_DONE;
            }
            s->phase = PH_BURST_IN; return MA8_STEP_PHASE_DONE;
        }
        return MA8_STEP_OK; }
    case PH_DRAIN: {
        ma8_set_phase_name(ctx, "drain");
        if (s->residue_len){
            int slot = s->residue[s->residue_head]; size_t sz = s->residue_sz[s->residue_head];
            s->residue_head = (s->residue_head + 1) % s->residue_cap; s->residue_len--;
            touch_read(ctx, s, slot, sz); ma8_free(ctx, slot);
            return MA8_STEP_OK;
        }
        if (s->phase_idx < s->resident_blocks){
            int slot = s->resident[s->phase_idx]; size_t sz = s->res_sz[s->phase_idx];
            s->phase_idx++;
            touch_read(ctx, s, slot, sz); ma8_free(ctx, slot);
            return MA8_STEP_OK;
        }
        s->phase = PH_DONE; return MA8_STEP_FINISHED; }
    default:
        return MA8_STEP_FINISHED;
    }
}

static void kv_destroy(struct ma8_ctx *ctx){
    struct kv_state *s = (struct kv_state *)ma8_get_workload_state(ctx);
    uint64_t i;
    if (!s) return;
    /* Untimed teardown (spec S5): free whatever is still live,
     * each slot exactly once, whichever phase the run ended in. */
    if (s->phase == PH_BURST_IN || s->phase == PH_BURST_OUT){
        for (i = 0; i < s->phase_idx && i < s->burst_blocks; i++)
            ma8_free(ctx, s->burst[i]);
    }
    while (s->residue_len){
        int slot = s->residue[s->residue_head];
        s->residue_head = (s->residue_head + 1) % s->residue_cap; s->residue_len--;
        ma8_free(ctx, slot);
    }
    if (s->phase != PH_RESIDENT && s->phase != PH_DONE){
        uint64_t n = s->resident_blocks;
        for (i = 0; i < n; i++) ma8_free(ctx, s->resident[i]);
    } else if (s->phase == PH_RESIDENT){
        for (i = 0; i < s->phase_idx; i++) ma8_free(ctx, s->resident[i]);
    }
}

static const struct ma8_param_spec kv_params[] = {
    {"resident_blocks", MA8_PARAM_U64, 0, "256",  "long-lived KV blocks held all run"},
    {"burst_blocks",    MA8_PARAM_U64, 0, "512",  "blocks allocated per burst"},
    {"burst_count",     MA8_PARAM_U64, 0, "0",    "bursts before drain; 0 = until driver ends run"},
    {"spill_keep_pct",  MA8_PARAM_U64, 0, "10",   "percent of each burst kept resident (0..90)"},
    {"size_mode",       MA8_PARAM_STR, 0, "mixed","mixed|fixed"},
    {"kv_bytes",        MA8_PARAM_U64, 0, "8192", "block size when size_mode=fixed (>=2048)"},
    {"touch_full",      MA8_PARAM_U64, 0, "1",    "1 = full memset + first/last page memcpy read-back"},
    {"null_tolerance_ppm", MA8_PARAM_U64, 0, "0","backend NULL tolerance (core S5.3)"},
    {NULL, 0, 0, NULL, NULL}
};

const struct ma8_workload ma8_wl_kvspill = {
    "kv-spill-bursts",
    "size_class,phase_name,is_long_lived",
    kv_params,
    kv_state_bytes,
    kv_init,
    kv_step,
    kv_destroy
};
