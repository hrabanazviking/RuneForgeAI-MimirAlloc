/* mimir_pagepool.c -- Surface B state-page pool (W5 contract, MA4-W10).
 * Physics: reserve = PROT_NONE extent via L6 (zero physical pages);
 * ensure = L6 commit (mprotect RW, pages arrive on write);
 * decommit = L6 decommit (MADV_DONTNEED + PROT_NONE). All OS calls
 * go through src/platform/ (W15 R9); this file names no OS facility
 * except pthread mutex + /proc-free reading via L6. Contents of a
 * newly committed page are unspecified (SPP-GEN-09); a decommitted
 * page's contents are gone. */
#define _POSIX_C_SOURCE 200809L
#include "mimir_pagepool.h"
#include "../platform/mimir_platform.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <pthread.h>
#include <time.h>
#define PP_MAGIC 0x4D4150504F4F4C31ull /* MAPPOOL1 */
#define RG_MAGIC 0x4D41505052454731ull /* MAPPREG1 */
struct ma_pp_region {
  uint64_t magic; struct ma_page_pool *pool; void *base; uint64_t reserved_bytes;
  uint64_t page_count; uint8_t *committed; uint8_t *is_borrowed;
  uint64_t committed_pages; uint64_t borrowed_pages; int destroyed; uint64_t *page_alloc; uint8_t *pending; uint8_t *touched; uint64_t *page_fence; /* STRIX-C4: per-page fence id (slot+1), 0 = unfenced */ uint64_t touched_pages; uint64_t pending_pages; uint64_t released_pages; /* STRIX-C2: pending/touched bitmaps + counters; committed_pages counts LOGICALLY LIVE pages */ /* per-page keyed allocation id (slot+1), 0 = none (STRIX-C1) */
  struct ma_pp_region *next;
};
struct ma_pp_fence { uint64_t generation; int state; uint64_t pending_pages; uint64_t submissions; }; /* STRIX-C4 fence slot: state 0=free 1=open 2=completed 3=cancelled; generation bumps on recycle */
struct ma_pp_alloc { uint64_t generation; int live; struct ma_pp_region *region; uint64_t pages; uint64_t bg_chunk, bg_deadline; int bg_active; }; /* STRIX-C1 allocation slot; generation bumps on retire; STRIX-C3: stored background first-touch grant (chunk budget + deadline) */
struct ma_page_pool {
  uint64_t magic; pthread_mutex_t lock; uint64_t cap, floor, page_bytes, page_budget;
  uint64_t promised, taken_pages, free_own, created_pages;
  uint64_t borrowed_out, borrowed_held; /* held = borrowed, uncommitted */
  void *lender_ctx; ma_pp_lend_fn lend; ma_pp_unlend_fn unlend;
  uint64_t ensure_failures, over_cap_failures, background_stops;
  uint64_t borrowed_total, returned_total, peak_promised, peak_taken;
  uint32_t region_count; uint64_t sequence; struct ma_pp_region *regions; struct ma_pp_alloc *allocs; uint64_t alloc_count, alloc_cap; uint64_t st_pending, st_touched, st_released; uint64_t reclaimable, reclaim_acked, trim_ops, trim_pages, trim_max_ns, trim_bucket[5]; uint64_t bg_issued, bg_ticks, bg_pages, bg_expired, bg_stale; struct ma_pp_fence *fences; uint64_t fence_count, fence_cap; uint64_t st_fence_pending, fence_completed, fence_refused; /* STRIX-C4: fence table + counters */ pthread_mutex_t snap_lock; ma_pp_snapshot_t snap; int snap_valid; /* STRIX-C3: reclaim/trim counters, bg-touch counters, cached snapshot (published under snap_lock, never under the admission path) */ /* STRIX-C2 pool totals: pending-retire + first-touched (current), actually-released (cumulative) */
};
static void bump(struct ma_page_pool *p){ p->sequence++; if(p->promised>p->peak_promised)p->peak_promised=p->promised; uint64_t tb=p->taken_pages*p->page_bytes; if(tb>p->peak_taken)p->peak_taken=tb; }
static void log_fail(struct ma_page_pool *p, const char *kind, uint64_t req){
  fprintf(stderr,"event=mimir_pp_fail pool=%p kind=%s requested=%llu cap=%llu promised=%llu taken=%llu\n",(void*)p,kind,(unsigned long long)req,(unsigned long long)(p?p->cap:0),(unsigned long long)(p?p->promised:0),(unsigned long long)(p?p->taken_pages*p->page_bytes:0)); }
static int valid_pool(ma_page_pool_t p){ return p && p->magic==PP_MAGIC; }
static int valid_region(ma_pp_region_t r){ return r && r->magic==RG_MAGIC && !r->destroyed; }
static uint64_t host_free_now(void){ uint64_t b=0; if(mimir_platform_host_available_bytes(&b)!=0) return 0; return b; }
/* lock held */
static int clean_locked(struct ma_page_pool *p, uint64_t pages){
  if (pages==0) return 1;
  uint64_t need_new = pages > p->free_own + p->borrowed_held ? pages - p->free_own - p->borrowed_held : 0;
  if (need_new>0 && p->page_budget!=0 && p->created_pages + need_new > p->page_budget) return 0;
  uint64_t hf = host_free_now(); uint64_t cost = need_new * p->page_bytes;
  if (hf < cost) return 0;
  return (hf - cost) >= p->floor;
}
/* STRIX-C1 helpers; pool lock held. pp_alloc_new returns slot id
 * (index+1, never 0) or 0 on table OOM. A fresh slot starts at
 * generation 1; a recycled slot keeps the generation bumped when it
 * was retired, so stale tokens never match a new incarnation. */
static uint64_t pp_alloc_new(struct ma_page_pool *p, struct ma_pp_region *r){
  for(uint64_t i=0;i<p->alloc_count;i++) if(!p->allocs[i].live){ p->allocs[i].live=1; p->allocs[i].region=r; p->allocs[i].pages=0; return i+1; }
  if(p->alloc_count==p->alloc_cap){ uint64_t nc=p->alloc_cap?p->alloc_cap*2:16; struct ma_pp_alloc *na=realloc(p->allocs,(size_t)nc*sizeof *na); if(!na) return 0; p->allocs=na; p->alloc_cap=nc; }
  uint64_t id=p->alloc_count+1; p->allocs[p->alloc_count].generation=1; p->allocs[p->alloc_count].live=1; p->allocs[p->alloc_count].region=r; p->allocs[p->alloc_count].pages=0; p->alloc_count++; return id;
}
/* One page of allocation id leaves (range decommit / region destroy):
 * shrink the allocation; retiring its last page retires the slot and
 * bumps its generation, killing every outstanding token for it. */
static void pp_alloc_page_retire(struct ma_page_pool *p, uint64_t id){
  if(id==0||id>p->alloc_count) return;
  struct ma_pp_alloc *a=&p->allocs[id-1];
  if(a->live && a->pages>0 && --a->pages==0){ a->live=0; a->generation++; a->region=NULL; }
}
/* STRIX-C2 transitions; pool lock held. begin: logically live ->
 * pending retire (STILL CHARGED: taken_pages and borrowed_out are
 * untouched; only the live counters move). release: pending retire ->
 * actually released (backing decommitted, charge dropped, borrowed
 * unlent via *unl, released counters bumped -- exactly once, because
 * the pending flag is cleared here and nowhere else releases). */
static int pp_begin_retire(struct ma_page_pool *p, struct ma_pp_region *r, uint64_t i){
  if(!r->committed[i]||r->pending[i]) return 0;
  r->pending[i]=1; r->pending_pages++; p->st_pending++;
  r->committed_pages--; if(r->is_borrowed[i]) r->borrowed_pages--;
  return 1;
}
static void pp_release_pending(struct ma_page_pool *p, struct ma_pp_region *r, uint64_t i, uint64_t *unl){
  mimir_platform_map_decommit((char*)r->base+i*p->page_bytes,(size_t)p->page_bytes);
  r->committed[i]=0; r->pending[i]=0; r->pending_pages--; p->st_pending--;
  if(r->page_fence[i]){ if(r->page_fence[i]<=p->fence_count && p->fences[r->page_fence[i]-1].pending_pages>0) p->fences[r->page_fence[i]-1].pending_pages--; if(p->st_fence_pending>0) p->st_fence_pending--; r->page_fence[i]=0; } /* STRIX-C4: release untags the fence binding exactly once */
  if(r->touched[i]){ r->touched[i]=0; r->touched_pages--; p->st_touched--; }
  p->taken_pages--;
  pp_alloc_page_retire(p, r->page_alloc[i]); r->page_alloc[i]=0;
  if(r->is_borrowed[i]){ r->is_borrowed[i]=0; p->borrowed_out--; p->returned_total++; (*unl)++; }
  else { p->created_pages--; }
  r->released_pages++; p->st_released++; p->reclaimable++; p->reclaim_acked++; /* STRIX-C3: reclaim credit ONLY here -- release completed (acknowledged); pending retire above earned none */
}
/* STRIX-C3 helpers. Trim latency: fixed buckets [<10us,<100us,<1ms,<10ms,>=10ms], low cardinality. */
static uint64_t pp_now_ns(void){ struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts); return (uint64_t)ts.tv_sec*1000000000ull+(uint64_t)ts.tv_nsec; }
static void pp_trim_record(struct ma_page_pool *p, uint64_t t0, uint64_t pages){ if(!pages) return; uint64_t el=pp_now_ns()-t0; p->trim_ops++; p->trim_pages+=pages; if(el>p->trim_max_ns)p->trim_max_ns=el; p->trim_bucket[el<10000?0:el<100000?1:el<1000000?2:el<10000000?3:4]++; }
ma_pp_result_t ma_pp_pool_create(const ma_pp_pool_config_t *cfg, ma_page_pool_t *out){
  if(!cfg||!out) return MA_PP_ERR_INVALID;
  if(cfg->cap_bytes==0) return MA_PP_ERR_INVALID; /* SPP-GEN-02 */
  uint64_t pb = cfg->pool_page_bytes ? cfg->pool_page_bytes : MA_PP_PAGE_BYTES;
  if(pb != MA_PP_PAGE_BYTES) return MA_PP_ERR_INVALID; /* v1 validated value */
  size_t osp=0; if(mimir_platform_page_size(&osp)!=0) return MA_PP_ERR_UNSUPPORTED_HOST;
  if(osp==0 || pb % osp != 0) return MA_PP_ERR_UNSUPPORTED_HOST; /* SPP-PS 2.4 */
  struct ma_page_pool *p=calloc(1,sizeof *p); if(!p) return MA_PP_ERR_NO_PAGE;
  p->magic=PP_MAGIC; p->cap=cfg->cap_bytes; p->floor=cfg->host_free_floor_bytes;
  p->page_bytes=pb; p->page_budget=cfg->initial_page_budget;
  pthread_mutex_init(&p->lock,NULL); pthread_mutex_init(&p->snap_lock,NULL);
  if(cfg->cap_bytes==MA_PP_CAP_UNLIMITED) fprintf(stderr,"event=mimir_pp_create pool=%p cap=UNLIMITED floor=%llu\n",(void*)p,(unsigned long long)p->floor);
  if(cfg->host_free_floor_bytes==0) fprintf(stderr,"event=mimir_pp_create pool=%p floor=none-gating\n",(void*)p);
  *out=p; return MA_PP_OK;
}
ma_pp_result_t ma_pp_pool_destroy(ma_page_pool_t pool){
  if(!valid_pool(pool)) return MA_PP_ERR_INVALID;
  pthread_mutex_lock(&pool->lock);
  if(pool->region_count>0 || pool->borrowed_out>0){ pthread_mutex_unlock(&pool->lock); return MA_PP_ERR_STATE; }
  struct ma_pp_region *r=pool->regions; /* only tombstones remain */
  while(r){ struct ma_pp_region *n=r->next; free(r->committed); free(r->is_borrowed); free(r->page_alloc); free(r->pending); free(r->touched); free(r->page_fence); free(r); r=n; }
  free(pool->allocs); free(pool->fences);
  pool->magic=0; pthread_mutex_unlock(&pool->lock); pthread_mutex_destroy(&pool->lock); pthread_mutex_destroy(&pool->snap_lock); free(pool); return MA_PP_OK;
}
ma_pp_result_t ma_pp_region_reserve(ma_page_pool_t pool, uint64_t length, ma_pp_region_t *out, void **base_out){
  if(!valid_pool(pool)||!out||length==0) return MA_PP_ERR_INVALID;
  uint64_t pb=pool->page_bytes;
  if(length > UINT64_MAX-(pb-1)) return MA_PP_ERR_INVALID;
  uint64_t rounded=(length+(pb-1)) & ~(pb-1);
  pthread_mutex_lock(&pool->lock);
  if(pool->cap!=MA_PP_CAP_UNLIMITED && rounded > pool->cap - (pool->promised<=pool->cap?pool->promised:pool->cap) && pool->promised+rounded>pool->cap){
    pool->over_cap_failures++; log_fail(pool,"over_cap",rounded); pthread_mutex_unlock(&pool->lock); return MA_PP_ERR_OVER_CAP; }
  if(pool->cap!=MA_PP_CAP_UNLIMITED && pool->promised+rounded>pool->cap){ pool->over_cap_failures++; log_fail(pool,"over_cap",rounded); pthread_mutex_unlock(&pool->lock); return MA_PP_ERR_OVER_CAP; }
  void *base=NULL; size_t mlen=0;
  if(mimir_platform_map_reserve((size_t)rounded,(size_t)pb,&base,&mlen)!=0){ pthread_mutex_unlock(&pool->lock); return MA_PP_ERR_NO_PAGE; }
  struct ma_pp_region *r=calloc(1,sizeof *r); if(!r){ mimir_platform_map_release(base,mlen); pthread_mutex_unlock(&pool->lock); return MA_PP_ERR_NO_PAGE; }
  r->magic=RG_MAGIC; r->pool=pool; r->base=base; r->reserved_bytes=rounded; r->page_count=rounded/pb;
  r->committed=calloc((size_t)r->page_count,1); r->is_borrowed=calloc((size_t)r->page_count,1); r->page_alloc=calloc((size_t)r->page_count,sizeof(uint64_t)); r->pending=calloc((size_t)r->page_count,1); r->touched=calloc((size_t)r->page_count,1); r->page_fence=calloc((size_t)r->page_count,sizeof(uint64_t));
  if(!r->committed||!r->is_borrowed||!r->page_alloc||!r->pending||!r->touched||!r->page_fence){ mimir_platform_map_release(base,mlen); free(r->committed); free(r->is_borrowed); free(r->page_alloc); free(r->pending); free(r->touched); free(r->page_fence); free(r); pthread_mutex_unlock(&pool->lock); return MA_PP_ERR_NO_PAGE; }
  r->next=pool->regions; pool->regions=r; pool->promised+=rounded; pool->region_count++; bump(pool);
  pthread_mutex_unlock(&pool->lock);
  *out=r; if(base_out) *base_out=base; return MA_PP_OK;
}
ma_pp_result_t ma_pp_region_destroy(ma_pp_region_t region){
  if(!region||region->magic!=RG_MAGIC) return MA_PP_ERR_INVALID;
  struct ma_page_pool *p=region->pool; uint64_t unl=0;
  pthread_mutex_lock(&p->lock);
  if(region->destroyed){ pthread_mutex_unlock(&p->lock); return MA_PP_ERR_INVALID; }
  uint64_t phys=0; /* STRIX-C2: live + pending-retire pages are all actually released by destroy */
  for(uint64_t i=0;i<region->page_count;i++) if(region->committed[i]){
    mimir_platform_map_decommit((char*)region->base+i*p->page_bytes,(size_t)p->page_bytes);
    phys++;
    if(region->is_borrowed[i]) unl++;
    if(region->page_fence[i]){ if(region->page_fence[i]<=p->fence_count && p->fences[region->page_fence[i]-1].pending_pages>0) p->fences[region->page_fence[i]-1].pending_pages--; if(p->st_fence_pending>0) p->st_fence_pending--; region->page_fence[i]=0; } /* STRIX-C4: destroy is teardown -- physical release untags the fence */
    pp_alloc_page_retire(p, region->page_alloc[i]); region->page_alloc[i]=0;
    /* own pages freed with the reservation below, so free_own credit is transient */
  }
  p->st_pending-=region->pending_pages; p->st_touched-=region->touched_pages; p->st_released+=phys;
  p->created_pages -= phys - unl;
  p->taken_pages -= phys;
  if(unl){ p->borrowed_out-=unl; p->returned_total+=unl; }
  p->promised-=region->reserved_bytes; p->region_count--; region->destroyed=1;
  region->committed_pages=0; region->borrowed_pages=0; region->pending_pages=0; region->touched_pages=0; bump(p);
  void *base=region->base; uint64_t rlen=region->reserved_bytes;
  pthread_mutex_unlock(&p->lock);
  if(unl && p->unlend) p->unlend(p->lender_ctx,unl);
  mimir_platform_map_release(base,(size_t)rlen);
  return MA_PP_OK;
}
ma_pp_result_t ma_pp_region_ensure(ma_pp_region_t region, uint64_t off, uint64_t len, ma_pp_ensure_mode_t mode, uint64_t *taken_out){
  if(taken_out) *taken_out=0;
  if(!valid_region(region)||len==0) return MA_PP_ERR_INVALID;
  if(mode!=MA_PP_ENSURE_FOREGROUND&&mode!=MA_PP_ENSURE_BACKGROUND) return MA_PP_ERR_INVALID;
  struct ma_page_pool *p=region->pool; uint64_t pb=p->page_bytes;
  if(off>=region->reserved_bytes||len>region->reserved_bytes-off) return MA_PP_ERR_INVALID;
  uint64_t first=off/pb, last=(off+len-1)/pb;
  /* foreground borrow attempt happens outside lock if needed */
  uint64_t lent_now=0; int tried_borrow=0;
  for(int pass=0; pass<2; pass++){
    pthread_mutex_lock(&p->lock);
    uint64_t need=0; for(uint64_t i=first;i<=last;i++) if(!region->committed[i]) need++;
    if(need==0){ pthread_mutex_unlock(&p->lock); if(taken_out)*taken_out=0; return MA_PP_OK; }
    if(mode==MA_PP_ENSURE_BACKGROUND){
      uint64_t took=0;
      for(uint64_t i=first;i<=last;i++){ if(region->committed[i]) continue;
        if(!clean_locked(p,1)){ break; }
        int use_borrowed=0; int src=2; /* 0=borrowed, 1=free_own, 2=created (mirrors foreground) */
        if(p->borrowed_held>0){ p->borrowed_held--; use_borrowed=1; src=0; }
        else if(p->free_own>0){ p->free_own--; src=1; }
        else { p->created_pages++; }
        /* STRIX-B fix: a failed commit restores the debited source counter
         * exactly, as the foreground path does -- the failed chunk is
         * never promoted and never charged (study starting point 2 (i)).
         * The old code restored only the borrowed source, leaking
         * free_own / created_pages (budget) on every background failure. */
        if(mimir_platform_map_commit((char*)region->base+i*pb,(size_t)pb)!=0){ if(src==0){p->borrowed_held++;} else if(src==1){p->free_own++;} else if(p->created_pages>0){p->created_pages--;} pthread_mutex_unlock(&p->lock); if(taken_out)*taken_out=took; return MA_PP_ERR_NO_PAGE; }
        region->committed[i]=1; region->is_borrowed[i]=(uint8_t)use_borrowed; region->committed_pages++; if(use_borrowed)region->borrowed_pages++;
        p->taken_pages++; if(src==2&&p->reclaimable>0)p->reclaimable--; took++; bump(p);
      }
      pthread_mutex_unlock(&p->lock);
      if(taken_out)*taken_out=took;
      if(took<need){ p->background_stops++; /* note: counter bump outside lock is a benign race in v1 stats */ return MA_PP_ERR_NO_CLEAN_PAGE; }
      return MA_PP_OK;
    }
    /* FOREGROUND */
    uint64_t avail=p->free_own+p->borrowed_held;
    uint64_t need_new = need>avail ? need-avail : 0;
    uint64_t budget_ok = (p->page_budget==0)||(p->created_pages+need_new<=p->page_budget);
    /* SPP-BOR-01 order: (1) own free/clean creation, (2) borrow, (3) force.
     * Force (budget-ok creation even when not clean) is taken only after
     * a borrow attempt when creation is unclean and a lender exists. */
    int must_borrow_first = need_new>0 && !clean_locked(p,need_new) && p->lend && tried_borrow==0;
    if(!must_borrow_first && (need_new==0||budget_ok)){ 
      /* step (1)+(3): own free, then force-create within budget */
      uint64_t took=0;
      for(uint64_t i=first;i<=last;i++){ if(region->committed[i]) continue;
        int use_borrowed=0; int src=2; /* 0=borrowed, 1=free_own, 2=created */
        if(p->borrowed_held>0){p->borrowed_held--;use_borrowed=1;src=0;}
        else if(p->free_own>0){p->free_own--;src=1;}
        else {p->created_pages++;}
        if(mimir_platform_map_commit((char*)region->base+i*pb,(size_t)pb)!=0){ if(src==0){p->borrowed_held++;} else if(src==1){p->free_own++;} else if(p->created_pages>0){p->created_pages--;} pthread_mutex_unlock(&p->lock); if(taken_out)*taken_out=took; return MA_PP_ERR_NO_PAGE; }
        region->committed[i]=1; region->is_borrowed[i]=(uint8_t)use_borrowed; region->committed_pages++; if(use_borrowed)region->borrowed_pages++;
        p->taken_pages++; if(src==2&&p->reclaimable>0)p->reclaimable--; took++; }
      bump(p); pthread_mutex_unlock(&p->lock); if(taken_out)*taken_out=took; return MA_PP_OK;
    }
    /* budget exhausted: step (2) borrow, outside lock */
    ma_pp_lend_fn lend=p->lend; void *ctx=p->lender_ctx; uint64_t shortfall=need_new;
    pthread_mutex_unlock(&p->lock);
    if(lend && !tried_borrow){ tried_borrow=1; uint64_t got=0;
      if(lend(ctx,shortfall,&got)==MA_PP_OK && got>0){ lent_now=got;
        pthread_mutex_lock(&p->lock); p->borrowed_out+=got; p->borrowed_held+=got; p->borrowed_total+=got; bump(p); pthread_mutex_unlock(&p->lock);
        continue; /* retry commit pass */
      }
    }
    if(lent_now==0 && tried_borrow){ /* borrow exhausted: force if budget allows */
      pthread_mutex_lock(&p->lock); uint64_t av2=p->free_own+p->borrowed_held; uint64_t nn2 = need>av2?need-av2:0; int bok=(p->page_budget==0)||(p->created_pages+nn2<=p->page_budget); pthread_mutex_unlock(&p->lock);
      if(bok){ tried_borrow=0; /* pass again; must_borrow_first now false */
        /* force by clearing lender temporarily is wrong; instead set a flag via tried state: reuse pass with lend bypassed by marking tried_borrow=2 */
        tried_borrow=2; continue; }
    }
    /* exhausted: fail all-or-nothing, commit none (SPP-ENS-04) */
    pthread_mutex_lock(&p->lock); p->ensure_failures++; log_fail(p,"no_page",need*pb); pthread_mutex_unlock(&p->lock);
    if(taken_out)*taken_out=0;
    return MA_PP_ERR_NO_PAGE;
  }
  return MA_PP_ERR_NO_PAGE;
}
ma_pp_result_t ma_pp_region_decommit(ma_pp_region_t region, uint64_t off, uint64_t len, uint64_t *ret_out){
  if(ret_out)*ret_out=0;
  uint64_t trim_t0=pp_now_ns();
  if(!valid_region(region)||len==0) return MA_PP_ERR_INVALID;
  struct ma_page_pool *p=region->pool; uint64_t pb=p->page_bytes;
  if(off>=region->reserved_bytes||len>region->reserved_bytes-off) return MA_PP_ERR_INVALID;
  uint64_t first=(off+(pb-1))/pb; /* inward rounding SPP-DEC-01 */
  uint64_t end=(off+len)/pb;      /* exclusive: pages fully inside */
  uint64_t unl=0, ret=0;
  pthread_mutex_lock(&p->lock);
  for(uint64_t i=first;i<end;i++){ if(!region->committed[i]) continue;
    if(region->page_fence[i]) continue; /* STRIX-C4: fence-bound pages release only on fence completion */
    /* STRIX-C2: decommit = retire_begin + retire_complete for the
     * range in one call; a page already pending from an explicit
     * retire_begin is completed here. Release happens exactly once
     * via pp_release_pending. */
    pp_begin_retire(p, region, i);
    pp_release_pending(p, region, i, &unl);
    ret++; }
  pp_trim_record(p,trim_t0,ret); bump(p); pthread_mutex_unlock(&p->lock);
  if(unl && p->unlend) p->unlend(p->lender_ctx,unl);
  if(ret_out)*ret_out=ret;
  return MA_PP_OK;
}
/* STRIX-C1: keyed ensure. Runs the proven range-keyed ensure, then
 * tags exactly the pages this call newly committed with a fresh
 * allocation slot and returns its token. Partial commits (error
 * result, taken > 0) are covered for exactly the committed prefix;
 * a call that newly commits nothing returns token {0,0}. */
ma_pp_result_t ma_pp_region_ensure_keyed(ma_pp_region_t region, uint64_t off, uint64_t len, ma_pp_ensure_mode_t mode, ma_pp_alloc_token_t *token_out, uint64_t *taken_out){
  if(token_out){ token_out->allocation_id=0; token_out->generation=0; }
  if(taken_out) *taken_out=0;
  if(!valid_region(region)||len==0||!token_out) return MA_PP_ERR_INVALID;
  struct ma_page_pool *p=region->pool; uint64_t pb=p->page_bytes;
  if(off>=region->reserved_bytes||len>region->reserved_bytes-off) return MA_PP_ERR_INVALID;
  uint64_t first=off/pb, last=(off+len-1)/pb;
  uint8_t *was=calloc((size_t)(last-first+1),1); if(!was) return MA_PP_ERR_NO_PAGE;
  pthread_mutex_lock(&p->lock); for(uint64_t i=first;i<=last;i++) was[i-first]=region->committed[i]; pthread_mutex_unlock(&p->lock);
  uint64_t taken=0; ma_pp_result_t rc=ma_pp_region_ensure(region,off,len,mode,&taken);
  if(taken_out) *taken_out=taken;
  pthread_mutex_lock(&p->lock);
  uint64_t nnew=0; for(uint64_t i=first;i<=last;i++) if(!was[i-first]&&region->committed[i]) nnew++;
  if(nnew==0){ pthread_mutex_unlock(&p->lock); free(was); return rc; }
  uint64_t id=pp_alloc_new(p,region);
  if(id==0){ pthread_mutex_unlock(&p->lock); free(was); return rc; } /* table OOM: pages stay range-keyed, token stays {0,0} */
  for(uint64_t i=first;i<=last;i++) if(!was[i-first]&&region->committed[i]){ region->page_alloc[i]=id; p->allocs[id-1].pages++; }
  token_out->allocation_id=id; token_out->generation=p->allocs[id-1].generation;
  pthread_mutex_unlock(&p->lock); free(was); return rc;
}
/* STRIX-C1: keyed decommit (generation-safe refund). A stale token
 * (generation mismatch, or allocation already released) is refused
 * with MA_PP_ERR_STATE and changes nothing; a current token releases
 * its remaining pages exactly once and retires the slot, bumping its
 * generation so the same token can never release again. */
ma_pp_result_t ma_pp_region_decommit_keyed(ma_pp_region_t region, ma_pp_alloc_token_t token, uint64_t *ret_out){
  if(ret_out)*ret_out=0;
  uint64_t trim_t0=pp_now_ns();
  if(!valid_region(region)) return MA_PP_ERR_INVALID;
  if(token.allocation_id==0||token.generation==0) return MA_PP_ERR_INVALID;
  struct ma_page_pool *p=region->pool; uint64_t unl=0, ret=0;
  pthread_mutex_lock(&p->lock);
  if(token.allocation_id>p->alloc_count){ pthread_mutex_unlock(&p->lock); return MA_PP_ERR_INVALID; }
  struct ma_pp_alloc *a=&p->allocs[token.allocation_id-1];
  if(a->region && a->region!=region){ pthread_mutex_unlock(&p->lock); return MA_PP_ERR_INVALID; }
  if(!a->live || a->generation!=token.generation){ pthread_mutex_unlock(&p->lock); return MA_PP_ERR_STATE; } /* stale: no state change */
  for(uint64_t i=0;i<region->page_count;i++){ if(region->page_alloc[i]!=token.allocation_id) continue;
    if(region->page_fence[i]) continue; /* STRIX-C4: fence-bound pages release only on fence completion; the allocation stays live for them */
    if(region->committed[i]){ pp_begin_retire(p, region, i); pp_release_pending(p, region, i, &unl); ret++; } /* STRIX-C2: via the shared begin/release transitions; alloc slot retired inside pp_release_pending */
    region->page_alloc[i]=0; }
  if(a->live && a->pages==0){ a->live=0; a->generation++; a->region=NULL; a->pages=0; } pp_trim_record(p,trim_t0,ret); bump(p); /* already retired by pp_release_pending if its last page was released above */
  pthread_mutex_unlock(&p->lock);
  if(unl && p->unlend) p->unlend(p->lender_ctx,unl);
  if(ret_out)*ret_out=ret;
  return MA_PP_OK;
}
ma_pp_result_t ma_pp_pool_set_lender(ma_page_pool_t pool, void *ctx, ma_pp_lend_fn lend, ma_pp_unlend_fn unlend){
  if(!valid_pool(pool)) return MA_PP_ERR_INVALID;
  if((lend==NULL)!=(unlend==NULL)) return MA_PP_ERR_INVALID;
  pthread_mutex_lock(&pool->lock); pool->lender_ctx=ctx; pool->lend=lend; pool->unlend=unlend; bump(pool); pthread_mutex_unlock(&pool->lock); return MA_PP_OK;
}
ma_pp_result_t ma_pp_pool_borrow(ma_page_pool_t pool, uint64_t pages, uint64_t *out){
  if(out)*out=0;
  if(!valid_pool(pool)||pages==0) return MA_PP_ERR_INVALID;
  ma_pp_lend_fn lend; void *ctx;
  pthread_mutex_lock(&pool->lock); lend=pool->lend; ctx=pool->lender_ctx; pthread_mutex_unlock(&pool->lock);
  if(!lend) return MA_PP_ERR_STATE; /* SPP-BOR-02: never silent no-op success */
  uint64_t got=0; ma_pp_result_t r=lend(ctx,pages,&got); /* hook without pool lock: SPP-GEN-07 */
  if(r!=MA_PP_OK) return r;
  if(got>pages) return MA_PP_ERR_STATE;
  pthread_mutex_lock(&pool->lock); pool->borrowed_out+=got; pool->borrowed_held+=got; pool->borrowed_total+=got; bump(pool); pthread_mutex_unlock(&pool->lock);
  if(out)*out=got;
  return MA_PP_OK;
}
ma_pp_result_t ma_pp_pool_return_borrowed(ma_page_pool_t pool, uint64_t pages){
  if(!valid_pool(pool)||pages==0) return MA_PP_ERR_INVALID;
  ma_pp_unlend_fn unlend; void *ctx;
  pthread_mutex_lock(&pool->lock);
  if(pages>pool->borrowed_held){ pthread_mutex_unlock(&pool->lock); return MA_PP_ERR_STATE; } /* exact form chosen for U7: demanding more than returnable is STATE, nothing returned */
  pool->borrowed_held-=pages; pool->borrowed_out-=pages; pool->returned_total+=pages; bump(pool);
  unlend=pool->unlend; ctx=pool->lender_ctx; pthread_mutex_unlock(&pool->lock);
  if(unlend) unlend(ctx,pages);
  return MA_PP_OK;
}
ma_pp_result_t ma_pp_pool_set_floor(ma_page_pool_t pool, uint64_t v){ if(!valid_pool(pool)) return MA_PP_ERR_INVALID; pthread_mutex_lock(&pool->lock); pool->floor=v; bump(pool); pthread_mutex_unlock(&pool->lock); return MA_PP_OK; }
ma_pp_result_t ma_pp_pool_get_floor(ma_page_pool_t pool, uint64_t *out){ if(!valid_pool(pool)||!out) return MA_PP_ERR_INVALID; pthread_mutex_lock(&pool->lock); *out=pool->floor; pthread_mutex_unlock(&pool->lock); return MA_PP_OK; }
ma_pp_result_t ma_pp_pool_set_cap(ma_page_pool_t pool, uint64_t v){ if(!valid_pool(pool)||v==0) return MA_PP_ERR_INVALID; pthread_mutex_lock(&pool->lock); pool->cap=v; bump(pool); pthread_mutex_unlock(&pool->lock); fprintf(stderr,"event=mimir_pp_cap_change pool=%p cap=%llu\n",(void*)pool,(unsigned long long)v); return MA_PP_OK; }
ma_pp_result_t ma_pp_pool_get_cap(ma_page_pool_t pool, uint64_t *out){ if(!valid_pool(pool)||!out) return MA_PP_ERR_INVALID; pthread_mutex_lock(&pool->lock); *out=pool->cap; pthread_mutex_unlock(&pool->lock); return MA_PP_OK; }
ma_pp_result_t ma_pp_can_create_without_reclaim(ma_page_pool_t pool, uint64_t pages, bool *out){
  if(!valid_pool(pool)||!out) return MA_PP_ERR_INVALID;
  pthread_mutex_lock(&pool->lock); int c=clean_locked(pool,pages); pthread_mutex_unlock(&pool->lock);
  *out=(c!=0); return MA_PP_OK;
}
/* STRIX-C2: first-touch recording. Only logically live pages can be
 * first-touched; idempotent per page until release. This is the sole
 * input to the resident ESTIMATE (see header state model). */
ma_pp_result_t ma_pp_region_note_touched(ma_pp_region_t region, uint64_t off, uint64_t len, uint64_t *new_out){
  if(new_out)*new_out=0;
  if(!valid_region(region)||len==0) return MA_PP_ERR_INVALID;
  struct ma_page_pool *p=region->pool; uint64_t pb=p->page_bytes;
  if(off>=region->reserved_bytes||len>region->reserved_bytes-off) return MA_PP_ERR_INVALID;
  uint64_t first=off/pb, last=(off+len-1)/pb, nw=0;
  pthread_mutex_lock(&p->lock);
  for(uint64_t i=first;i<=last;i++) if(region->committed[i]&&!region->pending[i]&&!region->touched[i]){ region->touched[i]=1; region->touched_pages++; p->st_touched++; nw++; }
  bump(p); pthread_mutex_unlock(&p->lock);
  if(new_out)*new_out=nw;
  return MA_PP_OK;
}
/* STRIX-C2: move fully-inside pages (decommit rounding) from
 * logically live to pending retire. Still charged (study rule). */
ma_pp_result_t ma_pp_region_retire_begin(ma_pp_region_t region, uint64_t off, uint64_t len, uint64_t *moved_out){
  if(moved_out)*moved_out=0;
  if(!valid_region(region)||len==0) return MA_PP_ERR_INVALID;
  struct ma_page_pool *p=region->pool; uint64_t pb=p->page_bytes;
  if(off>=region->reserved_bytes||len>region->reserved_bytes-off) return MA_PP_ERR_INVALID;
  uint64_t first=(off+(pb-1))/pb, end=(off+len)/pb, moved=0;
  pthread_mutex_lock(&p->lock);
  for(uint64_t i=first;i<end;i++) moved+=(uint64_t)pp_begin_retire(p, region, i);
  bump(p); pthread_mutex_unlock(&p->lock);
  if(moved_out)*moved_out=moved;
  return MA_PP_OK;
}
/* STRIX-C2: actually release ALL pending-retire pages of the region.
 * Idempotent: with nothing pending it releases 0 and changes nothing,
 * so a page leaves every counter exactly once. */
ma_pp_result_t ma_pp_region_retire_complete(ma_pp_region_t region, uint64_t *rel_out){
  if(rel_out)*rel_out=0;
  uint64_t trim_t0=pp_now_ns();
  if(!valid_region(region)) return MA_PP_ERR_INVALID;
  struct ma_page_pool *p=region->pool; uint64_t unl=0, rel=0;
  pthread_mutex_lock(&p->lock);
  for(uint64_t i=0;i<region->page_count;i++) if(region->committed[i]&&region->pending[i]&&!region->page_fence[i]){ pp_release_pending(p, region, i, &unl); rel++; } /* STRIX-C4: fence-bound pending pages are NOT released here */
  pp_trim_record(p,trim_t0,rel); bump(p); pthread_mutex_unlock(&p->lock);
  if(unl && p->unlend) p->unlend(p->lender_ctx,unl);
  if(rel_out)*rel_out=rel;
  return MA_PP_OK;
}
ma_pp_result_t ma_pp_region_stats(ma_pp_region_t region, ma_pp_region_stats_t *out){
  if(!region||region->magic!=RG_MAGIC||!out) return MA_PP_ERR_INVALID;
  struct ma_page_pool *p=region->pool; pthread_mutex_lock(&p->lock);
  if(region->destroyed){ pthread_mutex_unlock(&p->lock); return MA_PP_ERR_INVALID; }
  out->reserved_bytes=region->reserved_bytes; out->committed_pages=region->committed_pages; out->borrowed_pages=region->borrowed_pages; out->sequence=p->sequence;
  out->state_virtual_reserved_pages=region->page_count; out->state_permission_enabled_pages=region->committed_pages+region->pending_pages; out->state_first_touched_pages=region->touched_pages; out->state_resident_estimate_pages=region->touched_pages; /* ESTIMATE: first-touched only; permission alone is not residency */
  out->state_logically_live_pages=region->committed_pages; out->state_pending_retire_pages=region->pending_pages; out->state_actually_released_pages=region->released_pages;
  pthread_mutex_unlock(&p->lock); return MA_PP_OK;
}
ma_pp_result_t ma_pp_pool_stats(ma_page_pool_t pool, ma_pp_pool_stats_t *out){
  if(!valid_pool(pool)||!out) return MA_PP_ERR_INVALID;
  pthread_mutex_lock(&pool->lock);
  out->cap_bytes=pool->cap; out->promised_bytes=pool->promised; out->taken_pages=pool->taken_pages;
  out->taken_bytes=pool->taken_pages*pool->page_bytes; out->free_own_pages=pool->free_own;
  out->borrowed_pages_outstanding=pool->borrowed_out; out->host_free_floor_bytes=pool->floor;
  out->host_free_bytes=host_free_now(); out->ensure_failures=pool->ensure_failures;
  out->over_cap_failures=pool->over_cap_failures; out->background_stops=pool->background_stops;
  out->pages_borrowed_total=pool->borrowed_total; out->pages_returned_total=pool->returned_total;
  out->peak_promised_bytes=pool->peak_promised; out->peak_taken_bytes=pool->peak_taken;
  out->region_count=pool->region_count; out->flags=0; out->sequence=pool->sequence;
  out->state_virtual_reserved_pages=pool->page_bytes?pool->promised/pool->page_bytes:0; out->state_permission_enabled_pages=pool->taken_pages; out->state_first_touched_pages=pool->st_touched; out->state_resident_estimate_pages=pool->st_touched; /* ESTIMATE, as above */
  out->state_logically_live_pages=pool->taken_pages-pool->st_pending; out->state_pending_retire_pages=pool->st_pending; out->state_actually_released_pages=pool->st_released;
  pthread_mutex_unlock(&pool->lock); return MA_PP_OK;
}

/* STRIX-C3: cached snapshot publication. Refresh is the ONLY writer:
 * it takes the admission lock once, copies fixed-width counters into
 * the cache and publishes under snap_lock. Snapshot reads take only
 * snap_lock (a memcpy) -- never the admission lock, never a live-set
 * walk. Admission paths never read the cache. */
ma_pp_result_t ma_pp_pool_snapshot_refresh(ma_page_pool_t pool){
  if(!valid_pool(pool)) return MA_PP_ERR_INVALID;
  ma_pp_snapshot_t sn; memset(&sn,0,sizeof sn);
  pthread_mutex_lock(&pool->lock);
  sn.source_sequence=pool->sequence; sn.flags=MA_PP_SNAPSHOT_FLAG_APPROXIMATE; sn.field_count=MA_PP_SNAPSHOT_FIELD_COUNT;
  sn.cap_bytes=pool->cap; sn.promised_bytes=pool->promised; sn.taken_pages=pool->taken_pages; sn.taken_bytes=pool->taken_pages*pool->page_bytes;
  sn.free_own_pages=pool->free_own; sn.borrowed_pages_outstanding=pool->borrowed_out; sn.pages_borrowed_total=pool->borrowed_total; sn.pages_returned_total=pool->returned_total;
  sn.ensure_failures=pool->ensure_failures; sn.over_cap_failures=pool->over_cap_failures; sn.background_stops=pool->background_stops; sn.region_count=pool->region_count;
  sn.state_virtual_reserved_pages=pool->page_bytes?pool->promised/pool->page_bytes:0; sn.state_permission_enabled_pages=pool->taken_pages;
  sn.state_first_touched_pages=pool->st_touched; sn.state_resident_estimate_pages=pool->st_touched;
  sn.state_logically_live_pages=pool->taken_pages-pool->st_pending; sn.state_pending_retire_pages=pool->st_pending; sn.state_actually_released_pages=pool->st_released;
  sn.reclaimable_pages=pool->reclaimable; sn.reclaimable_bytes=pool->reclaimable*pool->page_bytes; sn.reclaim_acked_total_pages=pool->reclaim_acked;
  sn.trim_ops=pool->trim_ops; sn.trim_pages_total=pool->trim_pages; sn.trim_latency_max_ns=pool->trim_max_ns;
  for(int i=0;i<MA_PP_TRIM_BUCKETS;i++) sn.trim_latency_bucket[i]=pool->trim_bucket[i];
  sn.bg_grants_issued=pool->bg_issued; sn.bg_ticks=pool->bg_ticks; sn.bg_pages_touched_total=pool->bg_pages; sn.bg_stops_expired=pool->bg_expired; sn.bg_stops_stale=pool->bg_stale;
  sn.fence_pending_pages=pool->st_fence_pending; sn.fence_completed_total=pool->fence_completed; sn.fence_refusals_total=pool->fence_refused;
  sn.fence_pending_retirements=0; for(uint64_t fi=0;fi<pool->fence_count;fi++) if(pool->fences[fi].state==1 && pool->fences[fi].pending_pages>0) sn.fence_pending_retirements++; /* STRIX-C4: open fences holding bound pages (fence table scan, never a live-set walk) */
  pthread_mutex_unlock(&pool->lock);
  pthread_mutex_lock(&pool->snap_lock); pool->snap=sn; pool->snap_valid=1; pthread_mutex_unlock(&pool->snap_lock);
  return MA_PP_OK;
}
ma_pp_result_t ma_pp_pool_snapshot(ma_page_pool_t pool, ma_pp_snapshot_t *out){
  if(!valid_pool(pool)||!out) return MA_PP_ERR_INVALID;
  pthread_mutex_lock(&pool->snap_lock);
  if(pool->snap_valid){ *out=pool->snap; } else { memset(out,0,sizeof *out); out->flags=MA_PP_SNAPSHOT_FLAG_APPROXIMATE; out->field_count=MA_PP_SNAPSHOT_FIELD_COUNT; }
  pthread_mutex_unlock(&pool->snap_lock); return MA_PP_OK;
}
/* STRIX-C3: background first-touch grants. Issue validates the C1
 * token (same refusal rules as keyed decommit) and stores the grant
 * in the allocation slot; tick honours ONLY the stored chunk budget
 * and deadline, so a forged grant copy cannot widen either. Each
 * tick touches at most bg_chunk pages of the allocation (real
 * read-modify-write of each page, value preserved), reporting them
 * through the same touched counters as ma_pp_region_note_touched.
 * Expiry or a stale generation stops FUTURE ticks; a tick already
 * running completes its chunk. */
ma_pp_result_t ma_pp_bg_touch_grant_issue(ma_page_pool_t pool, ma_pp_region_t region, ma_pp_alloc_token_t token, uint64_t chunk_budget_pages, uint64_t deadline_ns, ma_pp_bg_touch_grant_t *grant_out){
  if(grant_out){ grant_out->allocation_id=0; grant_out->generation=0; grant_out->chunk_budget_pages=0; grant_out->deadline_ns=0; }
  if(!valid_pool(pool)||!valid_region(region)||region->pool!=pool||!grant_out||chunk_budget_pages==0) return MA_PP_ERR_INVALID;
  if(token.allocation_id==0||token.generation==0) return MA_PP_ERR_INVALID;
  pthread_mutex_lock(&pool->lock);
  if(token.allocation_id>pool->alloc_count){ pthread_mutex_unlock(&pool->lock); return MA_PP_ERR_INVALID; }
  struct ma_pp_alloc *a=&pool->allocs[token.allocation_id-1];
  if(a->region && a->region!=region){ pthread_mutex_unlock(&pool->lock); return MA_PP_ERR_INVALID; }
  if(!a->live || a->generation!=token.generation){ pthread_mutex_unlock(&pool->lock); return MA_PP_ERR_STATE; }
  a->bg_chunk=chunk_budget_pages; a->bg_deadline=deadline_ns; a->bg_active=1; pool->bg_issued++;
  grant_out->allocation_id=token.allocation_id; grant_out->generation=token.generation; grant_out->chunk_budget_pages=chunk_budget_pages; grant_out->deadline_ns=deadline_ns;
  pthread_mutex_unlock(&pool->lock); return MA_PP_OK;
}
ma_pp_result_t ma_pp_bg_touch_tick(ma_page_pool_t pool, const ma_pp_bg_touch_grant_t *grant, uint64_t now_ns, uint64_t *touched_out){
  if(touched_out)*touched_out=0;
  if(!valid_pool(pool)||!grant||grant->allocation_id==0||grant->generation==0) return MA_PP_ERR_INVALID;
  struct ma_page_pool *p=pool; uint64_t n=0;
  pthread_mutex_lock(&p->lock);
  if(grant->allocation_id>p->alloc_count){ pthread_mutex_unlock(&p->lock); return MA_PP_ERR_INVALID; }
  struct ma_pp_alloc *a=&p->allocs[grant->allocation_id-1];
  if(!a->live || a->generation!=grant->generation || !a->bg_active){ p->bg_stale++; pthread_mutex_unlock(&p->lock); return MA_PP_ERR_STATE; } /* stale grant touches nothing */
  if(now_ns>a->bg_deadline){ a->bg_active=0; p->bg_expired++; pthread_mutex_unlock(&p->lock); return MA_PP_ERR_STATE; } /* expiry stops future work */
  struct ma_pp_region *r=a->region; uint64_t pb=p->page_bytes;
  for(uint64_t i=0;i<r->page_count && n<a->bg_chunk;i++){
    if(r->page_alloc[i]!=grant->allocation_id||!r->committed[i]||r->pending[i]||r->touched[i]) continue;
    volatile char *c=(volatile char*)r->base+i*pb; *c=*c; /* real first touch, contents preserved */
    r->touched[i]=1; r->touched_pages++; p->st_touched++; n++;
  }
  p->bg_ticks++; p->bg_pages+=n;
  int more=0; for(uint64_t i=0;i<r->page_count;i++) if(r->page_alloc[i]==grant->allocation_id&&r->committed[i]&&!r->pending[i]&&!r->touched[i]){ more=1; break; }
  if(!more) a->bg_active=0; /* grant complete */
  bump(p); pthread_mutex_unlock(&p->lock);
  if(touched_out)*touched_out=n;
  return MA_PP_OK;
}

/* STRIX-C4: explicit async fence interface (contract in the header).
 * All fence state lives in the pool fence table under the admission
 * lock; a fence-bound page carries the fence id in page_fence[] and
 * is released ONLY by ma_pp_fence_complete, through the shared C2
 * release transition pp_release_pending (which untags it), or by
 * region destroy (teardown). */
/* lock held. Returns 0 ok (*out set), -1 invalid handle, 1 stale. */
static int pp_fence_lookup(struct ma_page_pool *p, ma_pp_fence_t f, struct ma_pp_fence **out){
  if(f.fence_id==0||f.generation==0) return -1;
  if(f.fence_id>p->fence_count) return -1;
  struct ma_pp_fence *slot=&p->fences[f.fence_id-1];
  if(slot->state==0||slot->generation!=f.generation) return 1;
  *out=slot; return 0;
}
ma_pp_result_t ma_pp_fence_create(ma_page_pool_t pool, ma_pp_fence_t *fence_out){
  if(fence_out){ fence_out->fence_id=0; fence_out->generation=0; }
  if(!valid_pool(pool)||!fence_out) return MA_PP_ERR_INVALID;
  pthread_mutex_lock(&pool->lock);
  /* recycle a terminal slot with nothing bound: its generation bumps,
   * so every handle of the previous incarnation goes stale (C1 rule) */
  for(uint64_t i=0;i<pool->fence_count;i++){
    struct ma_pp_fence *slot=&pool->fences[i];
    if((slot->state==2||slot->state==3) && slot->pending_pages==0){
      slot->generation++; slot->state=1; slot->submissions=0;
      fence_out->fence_id=i+1; fence_out->generation=slot->generation;
      bump(pool); pthread_mutex_unlock(&pool->lock); return MA_PP_OK;
    }
  }
  if(pool->fence_count==pool->fence_cap){ uint64_t nc=pool->fence_cap?pool->fence_cap*2:16; struct ma_pp_fence *nf=realloc(pool->fences,(size_t)nc*sizeof *nf); if(!nf){ pthread_mutex_unlock(&pool->lock); return MA_PP_ERR_NO_PAGE; } pool->fences=nf; pool->fence_cap=nc; }
  uint64_t id=pool->fence_count+1;
  pool->fences[pool->fence_count].generation=1; pool->fences[pool->fence_count].state=1; pool->fences[pool->fence_count].pending_pages=0; pool->fences[pool->fence_count].submissions=0;
  pool->fence_count++;
  fence_out->fence_id=id; fence_out->generation=1;
  bump(pool); pthread_mutex_unlock(&pool->lock); return MA_PP_OK;
}
/* lock held: bind page i of region r to fence fid; 1 if newly bound */
static int pp_fence_bind(struct ma_page_pool *p, struct ma_pp_region *r, uint64_t i, uint64_t fid, struct ma_pp_fence *slot){
  if(!r->committed[i]||r->page_fence[i]) return 0; /* uncommitted, or already bound (to this or another fence): never stolen */
  pp_begin_retire(p, r, i); /* live -> pending retire; no-op if already pending */
  if(!r->pending[i]) return 0;
  r->page_fence[i]=fid; slot->pending_pages++; p->st_fence_pending++;
  return 1;
}
ma_pp_result_t ma_pp_fence_submit(ma_page_pool_t pool, ma_pp_region_t region, ma_pp_fence_t fence, uint64_t off, uint64_t len, uint64_t *moved_out){
  if(moved_out)*moved_out=0;
  if(!valid_pool(pool)||!valid_region(region)||region->pool!=pool||len==0) return MA_PP_ERR_INVALID;
  struct ma_page_pool *p=pool; uint64_t pb=p->page_bytes;
  if(off>=region->reserved_bytes||len>region->reserved_bytes-off) return MA_PP_ERR_INVALID;
  uint64_t first=(off+(pb-1))/pb, end=(off+len)/pb, moved=0; /* fully-inside pages, decommit rounding (as retire_begin) */
  pthread_mutex_lock(&p->lock);
  struct ma_pp_fence *slot=NULL; int lk=pp_fence_lookup(p,fence,&slot);
  if(lk<0){ pthread_mutex_unlock(&p->lock); return MA_PP_ERR_INVALID; }
  if(lk>0||slot->state!=1){ p->fence_refused++; pthread_mutex_unlock(&p->lock); return MA_PP_ERR_STATE; } /* stale or terminal fence: no state change beyond the refusal count */
  for(uint64_t i=first;i<end;i++) moved+=(uint64_t)pp_fence_bind(p, region, i, fence.fence_id, slot);
  if(moved) slot->submissions++;
  bump(p); pthread_mutex_unlock(&p->lock);
  if(moved_out)*moved_out=moved;
  return MA_PP_OK;
}
ma_pp_result_t ma_pp_fence_submit_keyed(ma_page_pool_t pool, ma_pp_region_t region, ma_pp_alloc_token_t token, ma_pp_fence_t fence, uint64_t *moved_out){
  if(moved_out)*moved_out=0;
  if(!valid_pool(pool)||!valid_region(region)||region->pool!=pool) return MA_PP_ERR_INVALID;
  if(token.allocation_id==0||token.generation==0) return MA_PP_ERR_INVALID;
  struct ma_page_pool *p=pool; uint64_t moved=0;
  pthread_mutex_lock(&p->lock);
  if(token.allocation_id>p->alloc_count){ pthread_mutex_unlock(&p->lock); return MA_PP_ERR_INVALID; }
  struct ma_pp_alloc *a=&p->allocs[token.allocation_id-1];
  if(a->region && a->region!=region){ pthread_mutex_unlock(&p->lock); return MA_PP_ERR_INVALID; }
  if(!a->live || a->generation!=token.generation){ pthread_mutex_unlock(&p->lock); return MA_PP_ERR_STATE; } /* stale C1 token: no state change */
  struct ma_pp_fence *slot=NULL; int lk=pp_fence_lookup(p,fence,&slot);
  if(lk<0){ pthread_mutex_unlock(&p->lock); return MA_PP_ERR_INVALID; }
  if(lk>0||slot->state!=1){ p->fence_refused++; pthread_mutex_unlock(&p->lock); return MA_PP_ERR_STATE; }
  for(uint64_t i=0;i<region->page_count;i++){ if(region->page_alloc[i]!=token.allocation_id) continue; moved+=(uint64_t)pp_fence_bind(p, region, i, fence.fence_id, slot); }
  if(moved) slot->submissions++;
  bump(p); pthread_mutex_unlock(&p->lock);
  if(moved_out)*moved_out=moved;
  return MA_PP_OK;
}
ma_pp_result_t ma_pp_fence_poll(ma_page_pool_t pool, ma_pp_fence_t fence, bool *completed_out){
  if(completed_out)*completed_out=false;
  if(!valid_pool(pool)||!completed_out) return MA_PP_ERR_INVALID;
  pthread_mutex_lock(&pool->lock);
  struct ma_pp_fence *slot=NULL; int lk=pp_fence_lookup(pool,fence,&slot);
  if(lk<0){ pthread_mutex_unlock(&pool->lock); return MA_PP_ERR_INVALID; }
  if(lk>0){ pthread_mutex_unlock(&pool->lock); return MA_PP_ERR_STATE; } /* stale generation */
  *completed_out=(slot->state==2);
  pthread_mutex_unlock(&pool->lock); return MA_PP_OK;
}
ma_pp_result_t ma_pp_fence_complete(ma_page_pool_t pool, ma_pp_fence_t fence, uint64_t *rel_out){
  if(rel_out)*rel_out=0;
  uint64_t trim_t0=pp_now_ns();
  if(!valid_pool(pool)) return MA_PP_ERR_INVALID;
  struct ma_page_pool *p=pool; uint64_t unl=0, rel=0;
  pthread_mutex_lock(&p->lock);
  struct ma_pp_fence *slot=NULL; int lk=pp_fence_lookup(p,fence,&slot);
  if(lk<0){ pthread_mutex_unlock(&p->lock); return MA_PP_ERR_INVALID; }
  if(lk>0||slot->state!=1){ p->fence_refused++; pthread_mutex_unlock(&p->lock); return MA_PP_ERR_STATE; } /* stale generation, double completion, or cancelled fence: refused, releases nothing, exactly-once holds */
  for(struct ma_pp_region *r=p->regions;r;r=r->next){
    if(r->destroyed) continue; /* tombstone: its pages were released by destroy (teardown) */
    for(uint64_t i=0;i<r->page_count;i++) if(r->page_fence[i]==fence.fence_id && r->pending[i]){ pp_release_pending(p, r, i, &unl); rel++; }
  }
  slot->state=2; p->fence_completed++;
  pp_trim_record(p,trim_t0,rel); bump(p); pthread_mutex_unlock(&p->lock);
  if(unl && p->unlend) p->unlend(p->lender_ctx,unl);
  if(rel_out)*rel_out=rel;
  return MA_PP_OK;
}
ma_pp_result_t ma_pp_fence_cancel(ma_page_pool_t pool, ma_pp_fence_t fence, uint64_t *untagged_out){
  if(untagged_out)*untagged_out=0;
  if(!valid_pool(pool)) return MA_PP_ERR_INVALID;
  struct ma_page_pool *p=pool; uint64_t n=0;
  pthread_mutex_lock(&p->lock);
  struct ma_pp_fence *slot=NULL; int lk=pp_fence_lookup(p,fence,&slot);
  if(lk<0){ pthread_mutex_unlock(&p->lock); return MA_PP_ERR_INVALID; }
  if(lk>0||slot->state!=1){ p->fence_refused++; pthread_mutex_unlock(&p->lock); return MA_PP_ERR_STATE; }
  for(struct ma_pp_region *r=p->regions;r;r=r->next){
    if(r->destroyed) continue;
    for(uint64_t i=0;i<r->page_count;i++) if(r->page_fence[i]==fence.fence_id){ r->page_fence[i]=0; n++; } /* pages STAY pending retire and charged: cancellation is not a release */
  }
  if(p->st_fence_pending>=n) p->st_fence_pending-=n; else p->st_fence_pending=0;
  slot->pending_pages=0; slot->submissions=0; slot->state=3;
  bump(p); pthread_mutex_unlock(&p->lock);
  if(untagged_out)*untagged_out=n;
  return MA_PP_OK;
}
