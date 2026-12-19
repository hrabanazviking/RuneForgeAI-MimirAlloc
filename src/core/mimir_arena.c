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
 * Charges are requested bytes exactly (MA-ARENA-004). realloc
 * grow: the underlying core publishes the new mapping before
 * retiring the old (W1 S5.3), but the ARENA charge moves by
 * exactly the delta, once, after success -- the transient
 * double-mapping is core-internal mapped bytes, never a
 * double arena charge. On grow failure the old block and its
 * charge are untouched (core realloc failure posture).
 *
 * Metadata (block records, tombstones) uses libc malloc/free:
 * it is arena-layer bookkeeping, not caller storage, and is
 * not charged (MA-ARENA-004). Caller storage NEVER comes from
 * libc: it comes only from mimir_core_* (MA-ARENA-021, no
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
    uint64_t size; /* requested bytes = charge */
    struct mimir_block *next;
};
struct mimir_tomb { void *ptr; struct mimir_tomb *next; };

struct mimir_arena {
    uint64_t cap, charged, high_water, cap_failures, live_blocks;
    uint64_t try_charged; /* outstanding try_charge claims */
    uint64_t sequence;
    uint32_t arena_id;
    struct mimir_block *blocks;
    struct mimir_tomb *tombs;
    struct mimir_arena *next; /* registry */
};

static pthread_mutex_t g_arena_lock = PTHREAD_MUTEX_INITIALIZER;
static struct mimir_arena *g_arenas;
static uint32_t g_next_id = 1;
static _Thread_local mimir_arena_result_t g_last = MIMIR_ARENA_OK;

static mimir_arena_result_t set_err(mimir_arena_result_t r){ g_last=r; return r; }
static void bump(struct mimir_arena *a){
    a->sequence++;
    if (a->charged > a->high_water) a->high_water = a->charged;
}
static void cap_fail(struct mimir_arena *a, uint64_t requested){
    a->cap_failures++; a->sequence++;
    fprintf(stderr,
      "event=arena_cap_failure arena=%u requested=%llu cap=%llu charged=%llu\n",
      (unsigned)a->arena_id, (unsigned long long)requested,
      (unsigned long long)a->cap, (unsigned long long)a->charged);
}
/* caller holds g_arena_lock; returns 1 if charge admitted */
static int admit(struct mimir_arena *a, uint64_t add, uint64_t remove){
    uint64_t base = a->charged - remove;
    if (add > UINT64_MAX - base) { set_err(MIMIR_ARENA_INVALID); return -1; }
    if (base + add > a->cap) { cap_fail(a, add); set_err(MIMIR_ARENA_OVER_CAP); return 0; }
    return 1;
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

mimir_arena_result_t mimir_arena_create(uint64_t cap, mimir_arena_t **out){
    if (!out) return set_err(MIMIR_ARENA_INVALID);
    *out=NULL;
    if (cap==0) return set_err(MIMIR_ARENA_INVALID); /* CREATE-02 */
    struct mimir_arena *a=(struct mimir_arena*)calloc(1,sizeof *a);
    if (!a) return set_err(MIMIR_ARENA_NO_MEMORY);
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
    pthread_mutex_lock(&g_arena_lock);
    int ad=admit(a,(uint64_t)size,0);
    if (ad!=1){ pthread_mutex_unlock(&g_arena_lock); return NULL; }
    void *p=mimir_core_alloc(size);
    if (!p){ pthread_mutex_unlock(&g_arena_lock); set_err(MIMIR_ARENA_NO_MEMORY); return NULL; }
    struct mimir_block *b=(struct mimir_block*)malloc(sizeof *b);
    if (!b){ mimir_core_free(p); pthread_mutex_unlock(&g_arena_lock); set_err(MIMIR_ARENA_NO_MEMORY); return NULL; }
    drop_tomb(a,p);
    b->ptr=p; b->size=(uint64_t)size; b->next=a->blocks; a->blocks=b;
    a->charged+=(uint64_t)size; a->live_blocks++; bump(a);
    pthread_mutex_unlock(&g_arena_lock);
    set_err(MIMIR_ARENA_OK); return p;
}
void *mimir_arena_alloc_aligned(mimir_arena_t *a, size_t size, size_t alignment){
    if (!a){ set_err(MIMIR_ARENA_INVALID); return NULL; }
    if (size==0 || alignment==0 || (alignment & (alignment-1))){
        set_err(MIMIR_ARENA_INVALID); return NULL; }
    pthread_mutex_lock(&g_arena_lock);
    int ad=admit(a,(uint64_t)size,0);
    if (ad!=1){ pthread_mutex_unlock(&g_arena_lock); return NULL; }
    void *p=mimir_core_aligned_alloc(alignment,size);
    if (!p){ pthread_mutex_unlock(&g_arena_lock); set_err(MIMIR_ARENA_NO_MEMORY); return NULL; }
    struct mimir_block *b=(struct mimir_block*)malloc(sizeof *b);
    if (!b){ mimir_core_free(p); pthread_mutex_unlock(&g_arena_lock); set_err(MIMIR_ARENA_NO_MEMORY); return NULL; }
    drop_tomb(a,p);
    b->ptr=p; b->size=(uint64_t)size; b->next=a->blocks; a->blocks=b;
    a->charged+=(uint64_t)size; a->live_blocks++; bump(a);
    pthread_mutex_unlock(&g_arena_lock);
    set_err(MIMIR_ARENA_OK); return p;
}
void *mimir_arena_calloc(mimir_arena_t *a, size_t nmemb, size_t size){
    if (!a){ set_err(MIMIR_ARENA_INVALID); return NULL; }
    if (nmemb==0 || size==0){ set_err(MIMIR_ARENA_INVALID); return NULL; }
    if (size > SIZE_MAX/nmemb){ set_err(MIMIR_ARENA_INVALID); return NULL; }
    size_t total=nmemb*size;
    pthread_mutex_lock(&g_arena_lock);
    int ad=admit(a,(uint64_t)total,0);
    if (ad!=1){ pthread_mutex_unlock(&g_arena_lock); return NULL; }
    void *p=mimir_core_calloc(nmemb,size);
    if (!p){ pthread_mutex_unlock(&g_arena_lock); set_err(MIMIR_ARENA_NO_MEMORY); return NULL; }
    struct mimir_block *b=(struct mimir_block*)malloc(sizeof *b);
    if (!b){ mimir_core_free(p); pthread_mutex_unlock(&g_arena_lock); set_err(MIMIR_ARENA_NO_MEMORY); return NULL; }
    drop_tomb(a,p);
    b->ptr=p; b->size=(uint64_t)total; b->next=a->blocks; a->blocks=b;
    a->charged+=(uint64_t)total; a->live_blocks++; bump(a);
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
        int ad=admit(a,(uint64_t)new_size-old,0);
        if (ad!=1){ pthread_mutex_unlock(&g_arena_lock); return NULL; }
    }
    void *np=mimir_core_realloc(ptr,new_size);
    if (!np){ pthread_mutex_unlock(&g_arena_lock); set_err(MIMIR_ARENA_NO_MEMORY); return NULL; }
    if (np!=ptr){ drop_tomb(a,np); add_tomb(a,ptr); }
    b->ptr=np; b->size=(uint64_t)new_size;
    a->charged = a->charged - old + (uint64_t)new_size; bump(a);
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
        a->charged-=b->size; a->live_blocks--; bump(a);
        mimir_core_free(ptr); add_tomb(a,ptr); free(b);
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
    int ad=admit(a,bytes,0);
    if (ad!=1){ mimir_arena_result_t r=g_last; pthread_mutex_unlock(&g_arena_lock); return r; }
    a->charged+=bytes; a->try_charged+=bytes; bump(a);
    pthread_mutex_unlock(&g_arena_lock); return set_err(MIMIR_ARENA_OK);
}
mimir_arena_result_t mimir_arena_release_charge(mimir_arena_t *a, uint64_t bytes){
    if (!a) return set_err(MIMIR_ARENA_INVALID);
    if (bytes==0) return set_err(MIMIR_ARENA_OK);
    pthread_mutex_lock(&g_arena_lock);
    if (bytes > a->try_charged){ pthread_mutex_unlock(&g_arena_lock); return set_err(MIMIR_ARENA_INVALID); }
    a->charged-=bytes; a->try_charged-=bytes; bump(a);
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
    out->cap_bytes=a->cap; out->charged_bytes=a->charged;
    out->high_water_bytes=a->high_water; out->cap_failures=a->cap_failures;
    out->live_blocks=a->live_blocks; out->sequence=a->sequence;
    pthread_mutex_unlock(&g_arena_lock); return set_err(MIMIR_ARENA_OK);
}
mimir_arena_result_t mimir_arena_reset_high_water(mimir_arena_t *a){
    if (!a) return set_err(MIMIR_ARENA_INVALID);
    pthread_mutex_lock(&g_arena_lock);
    fprintf(stderr,"event=arena_high_water_reset arena=%u pre_reset=%llu\n",
      (unsigned)a->arena_id,(unsigned long long)a->high_water);
    a->high_water=a->charged; a->sequence++;
    pthread_mutex_unlock(&g_arena_lock); return set_err(MIMIR_ARENA_OK);
}
mimir_arena_result_t mimir_arena_last_error(void){ return g_last; }

/* ---- W8 MA5 seam ---- */
static void fill_ma(struct mimir_arena *a, ma_arena_stats_t *out){
    out->used_bytes=a->charged; out->cap_bytes=a->cap;
    out->high_water_bytes=a->high_water; out->pinned_bytes=0;
    out->alloc_failures=a->cap_failures; out->shed_bytes_total=0;
    out->arena_id=a->arena_id; out->flags=0; out->sequence=a->sequence;
}
int ma_arena_get_stats_for(const ma_arena_t *a, ma_arena_stats_t *out){
    if (!a || !out) return -1;
    pthread_mutex_lock(&g_arena_lock); fill_ma((struct mimir_arena*)a,out);
    pthread_mutex_unlock(&g_arena_lock); return 0;
}
int ma_arena_get_stats(uint32_t arena_id, ma_arena_stats_t *out){
    if (!out) return -1;
    pthread_mutex_lock(&g_arena_lock);
    for (struct mimir_arena *a=g_arenas;a;a=a->next)
        if (a->arena_id==arena_id){ fill_ma(a,out); pthread_mutex_unlock(&g_arena_lock); return 0; }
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
