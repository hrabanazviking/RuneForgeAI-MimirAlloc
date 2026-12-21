/* mimir_arena.c -- budget arena core (MA4-W9), per
 * W4_ARENA_CONTRACT.md. New core TU beside mimir_core.c
 * (W1 S2.1 option 5): it consumes the core only through
 * mimir_core.h (alloc/calloc/realloc/aligned_alloc/free) and
 * names no OS facility except pthread mutex + stderr log.
 *
 * Locking: ONE arena-layer mutex (g_arena_lock) guards every
 * arena, the arena registry, and every charge. Cap check +
 * charge + underlying allocation are one locked act, so no
 * concurrent charge can race past the cap (MA-ARENA-050).
 * Lock order: g_arena_lock BEFORE the core global lock (taken
 * inside mimir_core_*); the core never calls this layer.
 *
 * CHARGING BASIS (FREEZE-E1-7.1/7.2/7.3, E2-AMEND; replaces
 * MA-ARENA-004): caps charge PROJECTED MAPPED COST, not
 * requested bytes. Each W9 arena owns one core user-arena
 * (MA5 registry, budget unset -- admission is THIS layer's
 * act) and every allocation is made with the core arena
 * hint set to that id, so the core attributes each span /
 * mapping the call publishes to this arena. Charged bytes
 * are, at every instant, mapped_bytes(core arena) +
 * try_charged, where mapped_bytes is the MA5 four-term
 * quantity live_map + live_span + retained_span +
 * pooled_map, read back from mimir_core_arena_snapshot
 * after every operation: reuse of already-mapped backing
 * (free-list/TLS/pool hit, retained-span reactivation)
 * moves no term and charges 0; a fresh large mapping
 * charges its full mapping length (page-rounded, reserve
 * page included); a fresh small-path span charges the
 * whole span page. Admission judges charged + the FULL
 * projected acquisition cost (mimir_core_projected_
 * mapped_cost) <= cap, equality admitted; if the
 * projection does not fit, the arena first reclaims its
 * OWN cached backing (retained empty spans + pooled
 * mappings, live blocks never touched) and is re-judged
 * once. realloc grow is judged at the FULL projected cost
 * of the new block, not the delta; on success the realised
 * charge is the post-call snapshot (new cost minus what
 * the old block's retirement actually released). On grow
 * failure the old block and its charge are untouched
 * (core realloc failure posture): the realloc path takes
 * NO reclaim, so a failed grow changes no charge at all.
 * try_charge bytes
 * are a caller-projected mapped-cost amount, judged
 * exactly as given, with no reclaim on that path.
 *
 * Metadata (block records, tombstones) uses libc malloc/free:
 * it is arena-layer bookkeeping, not caller storage; it
 * acquires no core backing and is not charged. Caller
 * storage NEVER comes from libc: it comes only from
 * mimir_core_* (MA-ARENA-021, no
 * silent fallback; no cross-arena borrowing, MA-ARENA-023).
 */
#include "mimir_arena.h"
#include "../core/mimir_core.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct mimir_block {
    void *ptr;
    uint64_t size; /* requested bytes (realloc grow test) */
    uint64_t alignment; /* creating call's alignment, 0 = plain */
    struct mimir_block *next;
};
struct mimir_tomb { void *ptr; struct mimir_tomb *next; };

struct mimir_arena {
    uint64_t cap, mapped, high_water, cap_failures, live_blocks;
    uint64_t try_charged; /* outstanding try_charge claims */
    uint64_t sequence;
    uint32_t arena_id;
    uint32_t core_id; /* MA5 core user-arena id (> 0) */
    struct mimir_block *blocks;
    struct mimir_tomb *tombs;
    struct mimir_arena *next; /* registry */
};

static pthread_mutex_t g_arena_lock = PTHREAD_MUTEX_INITIALIZER;

/*
 * ALLFIX-ATFORK (R-02): fork coverage for this layer's one
 * mutex (design: tests/core/NOTES_ALLFIX_ATFORK.md hazard 3).
 * prepare takes g_arena_lock, parent releases it, child
 * reinitialises the mutex storage in place -- the registry
 * and every arena/block/tomb record it guards are preserved
 * untouched, so arenas and their charges survive fork and
 * stay usable in the child. The constructor priority (102)
 * is LOAD-BEARING: it registers this triple AFTER the
 * platform layer's (101), so prepare handlers (reverse
 * registration order) take g_arena_lock BEFORE the core
 * global lock -- the documented lock order of this layer --
 * and no prepare path can deadlock against a thread that
 * holds g_arena_lock and is waiting for the global lock.
 */
static void mimir_arena_atfork_prepare(void){
    (void)pthread_mutex_lock(&g_arena_lock);
}
static void mimir_arena_atfork_parent(void){
    (void)pthread_mutex_unlock(&g_arena_lock);
}
static void mimir_arena_atfork_child(void){
    (void)pthread_mutex_init(&g_arena_lock, NULL);
}
__attribute__((constructor(102)))
static void mimir_arena_atfork_ctor(void){
    (void)pthread_atfork(mimir_arena_atfork_prepare,
                         mimir_arena_atfork_parent,
                         mimir_arena_atfork_child);
}
static struct mimir_arena *g_arenas;
static uint32_t g_next_id = 1;
static _Thread_local mimir_arena_result_t g_last = MIMIR_ARENA_OK;

static mimir_arena_result_t set_err(mimir_arena_result_t r){ g_last=r; return r; }
/* caller holds g_arena_lock: refresh a->mapped from the core
 * snapshot; return total charge (mapped + try_charged). On
 * snapshot failure the last known mapped figure is kept
 * (lock failure is the snapshot's only failure mode). */
static uint64_t current_charged(struct mimir_arena *a){
    struct mimir_arena_stats cs;
    if (a->core_id && mimir_core_arena_snapshot(a->core_id, &cs)==0)
        a->mapped = cs.mapped_bytes;
    return a->mapped + a->try_charged;
}
static void bump(struct mimir_arena *a){
    uint64_t total = a->mapped + a->try_charged;
    a->sequence++;
    if (total > a->high_water) a->high_water = total;
}
static void cap_fail(struct mimir_arena *a, uint64_t requested){
    a->cap_failures++; a->sequence++;
    fprintf(stderr,
      "event=arena_cap_failure arena=%u requested=%llu cap=%llu charged=%llu\n",
      (unsigned)a->arena_id, (unsigned long long)requested,
      (unsigned long long)a->cap, (unsigned long long)(a->mapped + a->try_charged));
}
/* caller holds g_arena_lock; admission per FREEZE-E1-7.2:
 * add is the projected mapped cost (try_charge: the caller's
 * projected amount). With reclaim, a failed first judgement
 * reclaims this arena's own cached backing and re-judges
 * once. Returns 1 admitted, 0 over cap, -1 overflow. */
static int admit(struct mimir_arena *a, uint64_t add, int reclaim){
    uint64_t base = current_charged(a);
    if (add > UINT64_MAX - base) { set_err(MIMIR_ARENA_INVALID); return -1; }
    if (base + add <= a->cap) return 1;
    if (reclaim && a->core_id){
        (void)mimir_core_arena_reclaim_cached(a->core_id);
        base = current_charged(a);
        if (add <= UINT64_MAX - base && base + add <= a->cap) return 1;
    }
    cap_fail(a, add); set_err(MIMIR_ARENA_OVER_CAP); return 0;
}
static struct mimir_block *find_block(struct mimir_arena *a, const void *p){
    for (struct mimir_block *b=a->blocks;b;b=b->next) if (b->ptr==p) return b;
    return NULL;
}
static int is_tomb(struct mimir_arena *a, const void *p){
    for (struct mimir_tomb *t=a->tombs;t;t=t->next) if (t->ptr==p) return 1;
    return 0;
}
static struct mimir_arena *owner_of(const void *p, int *was_tomb){
    for (struct mimir_arena *a=g_arenas;a;a=a->next){
        if (find_block(a,p)) { *was_tomb=0; return a; }
        if (is_tomb(a,p)) { *was_tomb=1; return a; }
    }
    return NULL;
}
static void add_tomb(struct mimir_arena *a, void *p){
    struct mimir_tomb *t=(struct mimir_tomb*)malloc(sizeof *t);
    if (t){ t->ptr=p; t->next=a->tombs; a->tombs=t; }
}
static void drop_tomb(struct mimir_arena *a, const void *p){
    struct mimir_tomb **pp=&a->tombs;
    while (*pp){ if ((*pp)->ptr==p){ struct mimir_tomb *d=*pp; *pp=d->next; free(d); return; } pp=&(*pp)->next; }
}

static int record_block(struct mimir_arena *a, void *p, uint64_t size,
                        uint64_t alignment){
    struct mimir_block *b=(struct mimir_block*)malloc(sizeof *b);
    if (!b) return 0;
    drop_tomb(a,p);
    b->ptr=p; b->size=size; b->alignment=alignment;
    b->next=a->blocks; a->blocks=b;
    a->live_blocks++;
    return 1;
}

mimir_arena_result_t mimir_arena_create(uint64_t cap, mimir_arena_t **out){
    if (!out) return set_err(MIMIR_ARENA_INVALID);
    *out=NULL;
    if (cap==0) return set_err(MIMIR_ARENA_INVALID); /* CREATE-02 */
    struct mimir_arena *a=(struct mimir_arena*)calloc(1,sizeof *a);
    if (!a) return set_err(MIMIR_ARENA_NO_MEMORY);
    /* One core user-arena per W9 arena, budget unset: the
     * core gate admits everything; this layer is the only
     * admission authority for the W9 cap. A full core
     * registry (16 user arenas) is NO_MEMORY. */
    int cid = mimir_core_arena_create(0);
    if (cid < 0){ free(a); return set_err(MIMIR_ARENA_NO_MEMORY); }
    a->core_id=(uint32_t)cid;
    a->cap=cap;
    pthread_mutex_lock(&g_arena_lock);
    a->arena_id=g_next_id++;
    a->next=g_arenas; g_arenas=a;
    pthread_mutex_unlock(&g_arena_lock);
    *out=a; return set_err(MIMIR_ARENA_OK);
}
mimir_arena_result_t mimir_arena_destroy(mimir_arena_t *a){
    if (!a) return set_err(MIMIR_ARENA_OK); /* DESTROY-03 */
    pthread_mutex_lock(&g_arena_lock);
    if (a->live_blocks || a->try_charged){
        pthread_mutex_unlock(&g_arena_lock); return set_err(MIMIR_ARENA_BUSY);
    }
    /* Release cached backing + the core record; a core
     * refusal (live backing the block list did not know)
     * is BUSY with the arena left fully usable. */
    if (a->core_id && mimir_core_arena_destroy(a->core_id)!=0){
        pthread_mutex_unlock(&g_arena_lock); return set_err(MIMIR_ARENA_BUSY);
    }
    a->core_id=0;
    struct mimir_arena **pp=&g_arenas;
    while (*pp && *pp!=a) pp=&(*pp)->next;
    if (*pp) *pp=a->next;
    pthread_mutex_unlock(&g_arena_lock);
    while (a->tombs){ struct mimir_tomb *t=a->tombs; a->tombs=t->next; free(t); }
    free(a); return set_err(MIMIR_ARENA_OK);
}
void *mimir_arena_alloc(mimir_arena_t *a, size_t size){
    if (!a){ set_err(MIMIR_ARENA_INVALID); return NULL; }
    if (size==0){ set_err(MIMIR_ARENA_INVALID); return NULL; } /* U-25 posture */
    uint64_t proj = mimir_core_projected_mapped_cost(size, 0);
    pthread_mutex_lock(&g_arena_lock);
    int ad=admit(a,proj,1);
    if (ad!=1){ pthread_mutex_unlock(&g_arena_lock); return NULL; }
    uint32_t saved = mimir_core_arena_hint_set(a->core_id);
    void *p=mimir_core_alloc(size);
    (void)mimir_core_arena_hint_set(saved);
    if (!p){ pthread_mutex_unlock(&g_arena_lock); set_err(MIMIR_ARENA_NO_MEMORY); return NULL; }
    if (!record_block(a,p,(uint64_t)size,0)){
        mimir_core_free(p); (void)current_charged(a);
        pthread_mutex_unlock(&g_arena_lock); set_err(MIMIR_ARENA_NO_MEMORY); return NULL; }
    (void)current_charged(a); bump(a);
    pthread_mutex_unlock(&g_arena_lock);
    set_err(MIMIR_ARENA_OK); return p;
}
void *mimir_arena_alloc_aligned(mimir_arena_t *a, size_t size, size_t alignment){
    if (!a){ set_err(MIMIR_ARENA_INVALID); return NULL; }
    if (size==0 || alignment==0 || (alignment & (alignment-1))){
        set_err(MIMIR_ARENA_INVALID); return NULL; }
    uint64_t proj = mimir_core_projected_mapped_cost(size, alignment);
    pthread_mutex_lock(&g_arena_lock);
    int ad=admit(a,proj,1);
    if (ad!=1){ pthread_mutex_unlock(&g_arena_lock); return NULL; }
    uint32_t saved = mimir_core_arena_hint_set(a->core_id);
    void *p=mimir_core_aligned_alloc(alignment,size);
    (void)mimir_core_arena_hint_set(saved);
    if (!p){ pthread_mutex_unlock(&g_arena_lock); set_err(MIMIR_ARENA_NO_MEMORY); return NULL; }
    if (!record_block(a,p,(uint64_t)size,(uint64_t)alignment)){
        mimir_core_free(p); (void)current_charged(a);
        pthread_mutex_unlock(&g_arena_lock); set_err(MIMIR_ARENA_NO_MEMORY); return NULL; }
    (void)current_charged(a); bump(a);
    pthread_mutex_unlock(&g_arena_lock);
    set_err(MIMIR_ARENA_OK); return p;
}
void *mimir_arena_calloc(mimir_arena_t *a, size_t nmemb, size_t size){
    if (!a){ set_err(MIMIR_ARENA_INVALID); return NULL; }
    if (nmemb==0 || size==0){ set_err(MIMIR_ARENA_INVALID); return NULL; }
    if (size > SIZE_MAX/nmemb){ set_err(MIMIR_ARENA_INVALID); return NULL; }
    size_t total=nmemb*size;
    uint64_t proj = mimir_core_projected_mapped_cost(total, 0);
    pthread_mutex_lock(&g_arena_lock);
    int ad=admit(a,proj,1);
    if (ad!=1){ pthread_mutex_unlock(&g_arena_lock); return NULL; }
    uint32_t saved = mimir_core_arena_hint_set(a->core_id);
    void *p=mimir_core_calloc(nmemb,size);
    (void)mimir_core_arena_hint_set(saved);
    if (!p){ pthread_mutex_unlock(&g_arena_lock); set_err(MIMIR_ARENA_NO_MEMORY); return NULL; }
    if (!record_block(a,p,(uint64_t)total,0)){
        mimir_core_free(p); (void)current_charged(a);
        pthread_mutex_unlock(&g_arena_lock); set_err(MIMIR_ARENA_NO_MEMORY); return NULL; }
    (void)current_charged(a); bump(a);
    pthread_mutex_unlock(&g_arena_lock);
    set_err(MIMIR_ARENA_OK); return p;
}
void *mimir_arena_realloc(mimir_arena_t *a, void *ptr, size_t new_size){
    if (!a){ set_err(MIMIR_ARENA_INVALID); return NULL; }
    if (!ptr) return mimir_arena_alloc(a,new_size); /* REALLOC-04 */
    if (new_size==0){ set_err(MIMIR_ARENA_INVALID); return NULL; } /* U-25 posture: old preserved */
    pthread_mutex_lock(&g_arena_lock);
    struct mimir_block *b=find_block(a,ptr);
    if (!b){
        int wt=0; struct mimir_arena *o=owner_of(ptr,&wt);
        pthread_mutex_unlock(&g_arena_lock);
        set_err(o ? MIMIR_ARENA_WRONG_ARENA : MIMIR_ARENA_INVALID);
        return NULL;
    }
    uint64_t old=b->size;
    if ((uint64_t)new_size > old){
        /* FREEZE-E1-7.3: judged at the FULL projected cost
         * of the new block on top of the current charge
         * (the old block is still charged), not the delta.
         * No reclaim on this path: REALLOC-02 requires a
         * failed grow to leave the charge exactly as it was,
         * and reclaim would drop cached backing even when
         * the grow then fails. */
        uint64_t proj = mimir_core_projected_mapped_cost(new_size, 0);
        int ad=admit(a,proj,0);
        if (ad!=1){ pthread_mutex_unlock(&g_arena_lock); return NULL; }
    }
    uint32_t saved = mimir_core_arena_hint_set(a->core_id);
    void *np=mimir_core_realloc(ptr,new_size);
    (void)mimir_core_arena_hint_set(saved);
    if (!np){ (void)current_charged(a); pthread_mutex_unlock(&g_arena_lock); set_err(MIMIR_ARENA_NO_MEMORY); return NULL; }
    if (np!=ptr){ drop_tomb(a,np); add_tomb(a,ptr); }
    b->ptr=np; b->size=(uint64_t)new_size;
    (void)current_charged(a); bump(a);
    pthread_mutex_unlock(&g_arena_lock);
    set_err(MIMIR_ARENA_OK); return np;
}
mimir_arena_result_t mimir_arena_free(mimir_arena_t *a, void *ptr){
    if (!ptr) return set_err(MIMIR_ARENA_OK); /* FREE-02 */
    if (!a) return set_err(MIMIR_ARENA_INVALID);
    pthread_mutex_lock(&g_arena_lock);
    struct mimir_block **pp=&a->blocks;
    while (*pp && (*pp)->ptr!=ptr) pp=&(*pp)->next;
    if (*pp){
        struct mimir_block *b=*pp; *pp=b->next;
        a->live_blocks--;
        mimir_core_free(ptr); add_tomb(a,ptr); free(b);
        /* Charge moves only by what the retirement actually
         * released: retained spans and pooled mappings are
         * still mapped, so the snapshot decides. */
        (void)current_charged(a); bump(a);
        pthread_mutex_unlock(&g_arena_lock); return set_err(MIMIR_ARENA_OK);
    }
    if (is_tomb(a,ptr)){ pthread_mutex_unlock(&g_arena_lock); return set_err(MIMIR_ARENA_INVALID); } /* FREE-03 double */
    int wt=0; struct mimir_arena *o=owner_of(ptr,&wt);
    pthread_mutex_unlock(&g_arena_lock);
    if (o) return set_err(MIMIR_ARENA_WRONG_ARENA); /* FREE-04 */
    return set_err(MIMIR_ARENA_INVALID); /* foreign: W4 FREE-05 says UB; W7 A6/W13 defined-error posture taken */
}
mimir_arena_result_t mimir_arena_try_charge(mimir_arena_t *a, uint64_t bytes){
    if (!a) return set_err(MIMIR_ARENA_INVALID);
    if (bytes==0) return set_err(MIMIR_ARENA_OK);
    pthread_mutex_lock(&g_arena_lock);
    /* FREEZE-E1-7.3: bytes is a caller-projected mapped-cost
     * amount; judged exactly, no reclaim on this path. */
    int ad=admit(a,bytes,0);
    if (ad!=1){ mimir_arena_result_t r=g_last; pthread_mutex_unlock(&g_arena_lock); return r; }
    a->try_charged+=bytes; bump(a);
    pthread_mutex_unlock(&g_arena_lock); return set_err(MIMIR_ARENA_OK);
}
mimir_arena_result_t mimir_arena_release_charge(mimir_arena_t *a, uint64_t bytes){
    if (!a) return set_err(MIMIR_ARENA_INVALID);
    if (bytes==0) return set_err(MIMIR_ARENA_OK);
    pthread_mutex_lock(&g_arena_lock);
    if (bytes > a->try_charged){ pthread_mutex_unlock(&g_arena_lock); return set_err(MIMIR_ARENA_INVALID); }
    a->try_charged-=bytes; bump(a);
    pthread_mutex_unlock(&g_arena_lock); return set_err(MIMIR_ARENA_OK);
}
mimir_arena_result_t mimir_arena_set_cap(mimir_arena_t *a, uint64_t new_cap){
    if (!a) return set_err(MIMIR_ARENA_INVALID);
    if (new_cap==0) return set_err(MIMIR_ARENA_INVALID); /* SETCAP-03 */
    pthread_mutex_lock(&g_arena_lock);
    a->cap=new_cap; a->sequence++; /* SETCAP-02: below charged is OK; blocks only new claims */
    pthread_mutex_unlock(&g_arena_lock); return set_err(MIMIR_ARENA_OK);
}
mimir_arena_result_t mimir_arena_get_cap(mimir_arena_t *a, uint64_t *out){
    if (!a || !out) return set_err(MIMIR_ARENA_INVALID);
    pthread_mutex_lock(&g_arena_lock); *out=a->cap; pthread_mutex_unlock(&g_arena_lock);
    return set_err(MIMIR_ARENA_OK);
}
mimir_arena_result_t mimir_arena_stats(mimir_arena_t *a, mimir_arena_stats_t *out){
    if (!a || !out) return set_err(MIMIR_ARENA_INVALID);
    pthread_mutex_lock(&g_arena_lock);
    out->cap_bytes=a->cap; out->charged_bytes=current_charged(a);
    out->high_water_bytes=a->high_water; out->cap_failures=a->cap_failures;
    out->live_blocks=a->live_blocks; out->sequence=a->sequence;
    pthread_mutex_unlock(&g_arena_lock); return set_err(MIMIR_ARENA_OK);
}
mimir_arena_result_t mimir_arena_reset_high_water(mimir_arena_t *a){
    if (!a) return set_err(MIMIR_ARENA_INVALID);
    pthread_mutex_lock(&g_arena_lock);
    fprintf(stderr,"event=arena_high_water_reset arena=%u pre_reset=%llu\n",
      (unsigned)a->arena_id,(unsigned long long)a->high_water);
    a->high_water=current_charged(a); a->sequence++;
    pthread_mutex_unlock(&g_arena_lock); return set_err(MIMIR_ARENA_OK);
}
mimir_arena_result_t mimir_arena_last_error(void){ return g_last; }

/* ---- W8 MA5 seam ---- */
static void fill_ma(struct mimir_arena *a, ma_arena_stats_t *out){
    out->used_bytes=a->mapped + a->try_charged; out->cap_bytes=a->cap;
    out->high_water_bytes=a->high_water; out->pinned_bytes=0;
    out->alloc_failures=a->cap_failures; out->shed_bytes_total=0;
    out->arena_id=a->arena_id; out->flags=0; out->sequence=a->sequence;
}
int ma_arena_get_stats_for(const ma_arena_t *a, ma_arena_stats_t *out){
    if (!a || !out) return -1;
    pthread_mutex_lock(&g_arena_lock);
    (void)current_charged((struct mimir_arena*)a);
    fill_ma((struct mimir_arena*)a,out);
    pthread_mutex_unlock(&g_arena_lock); return 0;
}
int ma_arena_get_stats(uint32_t arena_id, ma_arena_stats_t *out){
    if (!out) return -1;
    pthread_mutex_lock(&g_arena_lock);
    for (struct mimir_arena *a=g_arenas;a;a=a->next)
        if (a->arena_id==arena_id){ (void)current_charged(a); fill_ma(a,out); pthread_mutex_unlock(&g_arena_lock); return 0; }
    pthread_mutex_unlock(&g_arena_lock); return -1;
}
uint32_t ma_arena_id(const ma_arena_t *a){ return a ? a->arena_id : 0; }

/* ---- W13 aliases ---- */
static ma_result_t map_r(mimir_arena_result_t r){
    switch(r){ case MIMIR_ARENA_OK: return MA_OK; case MIMIR_ARENA_OVER_CAP: return MA_ERR_OVER_CAP;
      case MIMIR_ARENA_NO_MEMORY: return MA_ERR_OOM; case MIMIR_ARENA_BUSY: return MA_ERR_STATE;
      default: return MA_ERR_INVALID; }
}
ma_result_t ma_arena_create(uint64_t cap, ma_arena_t **out){ return map_r(mimir_arena_create(cap,out)); }
ma_result_t ma_arena_destroy(ma_arena_t *a){ return map_r(mimir_arena_destroy(a)); }
ma_result_t ma_arena_alloc(ma_arena_t *a, uint64_t size, void **out){
    if (!out) return MA_ERR_INVALID;
    *out=mimir_arena_alloc(a,(size_t)size);
    return *out ? MA_OK : map_r(mimir_arena_last_error());
}
ma_result_t ma_arena_free(ma_arena_t *a, void *p){ return map_r(mimir_arena_free(a,p)); }
ma_result_t ma_arena_realloc(ma_arena_t *a, void *p, uint64_t ns, void **out){
    if (!out) return MA_ERR_INVALID;
    *out=mimir_arena_realloc(a,p,(size_t)ns);
    return *out ? MA_OK : map_r(mimir_arena_last_error());
}
ma_result_t ma_arena_set_cap(ma_arena_t *a, uint64_t c){ return map_r(mimir_arena_set_cap(a,c)); }
ma_result_t ma_arena_stats(ma_arena_t *a, ma_arena_stats_w13_t *out){
    mimir_arena_stats_t s; mimir_arena_result_t r=mimir_arena_stats(a,&s);
    if (r!=MIMIR_ARENA_OK) return map_r(r);
    if (!out) return MA_ERR_INVALID;
    out->cap=s.cap_bytes; out->charged=s.charged_bytes;
    out->peak_charged=s.high_water_bytes; out->cap_failures=s.cap_failures;
    return MA_OK;
}
