/* test_ma4_arena.c -- MA4-W9 budget arena evidence test.
 * Covers W4 rows: CREATE-01/02/03, ALLOC-01/02/04/05, exact-cap
 * (MA-ARENA-003), CALLOC-01/02/03, REALLOC-01/02/04/07,
 * FREE-01/02/03/04, TRYCHARGE-01..05, RELCHARGE-01/02,
 * SETCAP-01/02/03, GETCAP-01, STATS-01, RESET-01, LASTERR-01/02,
 * DESTROY-01/02/03, W8 ma_arena_stats_t + get_stats by id,
 * W13 ma_arena_* aliases, and a 2000x alloc/free churn.
 *
 * E2-AMEND (FREEZE-E1-7.1/7.2/7.3): charging is PROJECTED
 * MAPPED COST, not requested bytes. Expected charges below
 * are computed from the host page size with the core's own
 * geometry: large_cost(sz) = page-rounded(reserve page +
 * sz); a fresh small-path span costs one whole page; reuse
 * of already-mapped backing (span slot, pooled mapping)
 * costs 0, and freed backing that stays mapped (retained
 * span, pooled mapping) keeps counting until reclaimed or
 * reused. The W17 Finding 6 regression (repeated 1-byte
 * allocations at 2 MiB alignment) and the realloc
 * full-new-cost judgement have their own sections below.
 * House style: CHECK macro, failures counter, !=0 on fail. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include "mimir_arena.h"
static int failures=0, checks=0;
#define CHECK(c) do{checks++; if(!(c)){failures++; fprintf(stderr,"FAIL %d: %s\n",__LINE__,#c);}}while(0)
#include <stdio.h>
static uint64_t PG;
static uint64_t roundup_pg(uint64_t x){ return ((x + PG - 1) / PG) * PG; }
static uint64_t large_cost(uint64_t sz){ return roundup_pg(PG + sz); }
static uint64_t aligned_cost(uint64_t sz, uint64_t al){
  if (al <= 16) return sz <= 1024 ? PG : large_cost(sz);
  if (al <= PG) return large_cost(sz);
  return roundup_pg(al + PG + sz);
}
int main(void){
  PG = (uint64_t)sysconf(_SC_PAGESIZE);
  mimir_arena_t *a=NULL; mimir_arena_stats_t s;
  CHECK(mimir_arena_create(0,&a)==MIMIR_ARENA_INVALID && a==NULL);
  CHECK(mimir_arena_create(1024,NULL)==MIMIR_ARENA_INVALID);
  CHECK(mimir_arena_create(1u<<20,&a)==MIMIR_ARENA_OK && a!=NULL);
  CHECK(mimir_arena_stats(a,&s)==MIMIR_ARENA_OK && s.charged_bytes==0 && s.high_water_bytes==0 && s.cap_bytes==(1u<<20));
  uint64_t cap0=0; CHECK(mimir_arena_get_cap(a,&cap0)==MIMIR_ARENA_OK && cap0==(1u<<20));
  uint64_t c600 = large_cost(600000);
  void *p1=mimir_arena_alloc(a,600000); CHECK(p1!=NULL);
  CHECK(mimir_arena_stats(a,&s)==MIMIR_ARENA_OK && s.charged_bytes==c600 && s.high_water_bytes==c600 && s.live_blocks==1);
  void *p2=mimir_arena_alloc(a,600000); CHECK(p2==NULL);
  CHECK(mimir_arena_last_error()==MIMIR_ARENA_OVER_CAP);
  CHECK(mimir_arena_stats(a,&s)==MIMIR_ARENA_OK && s.charged_bytes==c600 && s.cap_failures==1);
  /* exact cap: a large block whose mapping length is exactly
   * the remaining headroom (rem is a page multiple). */
  uint64_t rem = (1u<<20) - c600;
  void *p3=mimir_arena_alloc(a,(size_t)(rem - PG)); CHECK(p3!=NULL); /* exact cap */
  CHECK(mimir_arena_stats(a,&s)==MIMIR_ARENA_OK && s.charged_bytes==s.cap_bytes);
  CHECK(mimir_arena_free(a,p3)==MIMIR_ARENA_OK);
  /* freed large mapping goes to the pool: still mapped, so
   * the charge does NOT drop (pooled_map term). */
  uint64_t c_after; mimir_arena_stats(a,&s); c_after=s.charged_bytes;
  CHECK(c_after==(1u<<20));
  CHECK(mimir_arena_free(a,p3)==MIMIR_ARENA_INVALID); /* double free defined */
  mimir_arena_stats(a,&s); CHECK(s.charged_bytes==c_after);
  int stackvar=0; CHECK(mimir_arena_free(a,&stackvar)==MIMIR_ARENA_INVALID);
  mimir_arena_stats(a,&s); CHECK(s.charged_bytes==c_after);
  CHECK(mimir_arena_free(a,NULL)==MIMIR_ARENA_OK);
  CHECK(mimir_arena_alloc(NULL,16)==NULL && mimir_arena_last_error()==MIMIR_ARENA_INVALID);
  CHECK(mimir_arena_alloc(a,SIZE_MAX)==NULL && mimir_arena_last_error()==MIMIR_ARENA_INVALID);
  CHECK(mimir_arena_free(a,p1)==MIMIR_ARENA_OK);
  /* calloc: the cap is fully held by two pooled mappings;
   * admission reclaims this arena's cached backing, then a
   * fresh small span charges exactly one page. */
  unsigned char *cz=(unsigned char*)mimir_arena_calloc(a,16,16); CHECK(cz!=NULL);
  int allz=1; for(int i=0;i<256;i++) if(cz[i]) allz=0; CHECK(allz);
  mimir_arena_stats(a,&s); CHECK(s.charged_bytes==PG);
  CHECK(mimir_arena_calloc(a,SIZE_MAX,2)==NULL && mimir_arena_last_error()==MIMIR_ARENA_INVALID);
  CHECK(mimir_arena_free(a,cz)==MIMIR_ARENA_OK);
  mimir_arena_stats(a,&s); CHECK(s.charged_bytes==PG); /* span retained */
  /* aligned: 256 <= page size, so the core serves a plain
   * large mapping: cost is large_cost(128). */
  uint64_t ca = large_cost(128);
  void *al=mimir_arena_alloc_aligned(a,128,256); CHECK(al!=NULL && ((uintptr_t)al%256)==0);
  mimir_arena_stats(a,&s); CHECK(s.charged_bytes==PG+ca);
  CHECK(mimir_arena_alloc_aligned(a,128,3)==NULL && mimir_arena_last_error()==MIMIR_ARENA_INVALID);
  CHECK(mimir_arena_free(a,al)==MIMIR_ARENA_OK);
  /* the pooled mapping yields at quiescence (no live mappings
   * remain), so only the retained calloc span stays charged */
  mimir_arena_stats(a,&s); CHECK(s.charged_bytes==PG);
  /* realloc on a fresh 4 MiB arena: grow judged at FULL cost */
  mimir_arena_t *a2=NULL; CHECK(mimir_arena_create(1u<<22,&a2)==MIMIR_ARENA_OK && a2!=NULL);
  void *r=mimir_arena_alloc(a2,600000); CHECK(r!=NULL);
  mimir_arena_stats(a2,&s); uint64_t before=s.charged_bytes; CHECK(before==c600);
  CHECK(mimir_arena_realloc(a2,r,4000000)==NULL && mimir_arena_last_error()==MIMIR_ARENA_OVER_CAP);
  mimir_arena_stats(a2,&s); CHECK(s.charged_bytes==before); memset(r,0xAB,16); /* old untouched, charge exact */
  void *q=mimir_arena_realloc(a2,r,700000); CHECK(q!=NULL);
  /* realised: the core moved the block; the old mapping was
   * retired into the pool (still mapped, releases nothing),
   * so the charge is old pooled + new mapping, per
   * FREEZE-E1-7.3's realised-change rule. */
  mimir_arena_stats(a2,&s); CHECK(s.charged_bytes==c600+large_cost(700000));
  r=q;
  void *rn=mimir_arena_realloc(a2,NULL,64); CHECK(rn!=NULL); CHECK(mimir_arena_free(a2,rn)==MIMIR_ARENA_OK);
  /* full-cost judgement proof: an arena whose cap admits the
   * DELTA (large_cost(700000)-large_cost(600000)) with room to
   * spare but NOT charged + full new cost must refuse the grow. */
  mimir_arena_t *a3=NULL;
  uint64_t cap3 = c600 + (large_cost(700000)-c600) + PG;
  CHECK(mimir_arena_create(cap3,&a3)==MIMIR_ARENA_OK && a3!=NULL);
  void *r3=mimir_arena_alloc(a3,600000); CHECK(r3!=NULL);
  CHECK(mimir_arena_realloc(a3,r3,700000)==NULL && mimir_arena_last_error()==MIMIR_ARENA_OVER_CAP);
  mimir_arena_stats(a3,&s); CHECK(s.charged_bytes==c600);
  CHECK(mimir_arena_free(a3,r3)==MIMIR_ARENA_OK);
  CHECK(mimir_arena_destroy(a3)==MIMIR_ARENA_OK);
  /* wrong arena (a2's live block presented to a) */
  mimir_arena_t *b=NULL; CHECK(mimir_arena_create(4096,&b)==MIMIR_ARENA_OK);
  CHECK(mimir_arena_free(b,r)==MIMIR_ARENA_WRONG_ARENA);
  CHECK(mimir_arena_realloc(b,r,128)==NULL && mimir_arena_last_error()==MIMIR_ARENA_WRONG_ARENA);
  CHECK(mimir_arena_destroy(b)==MIMIR_ARENA_OK);
  /* try_charge / release_charge: bytes are a caller-projected
   * mapped-cost amount, judged exactly. */
  mimir_arena_stats(a,&s); before=s.charged_bytes;
  CHECK(mimir_arena_try_charge(a,1000)==MIMIR_ARENA_OK);
  mimir_arena_stats(a,&s); CHECK(s.charged_bytes==before+1000);
  CHECK(mimir_arena_try_charge(a,1u<<20)==MIMIR_ARENA_OVER_CAP);
  CHECK(mimir_arena_release_charge(a,1001)==MIMIR_ARENA_INVALID);
  CHECK(mimir_arena_release_charge(a,1000)==MIMIR_ARENA_OK);
  mimir_arena_stats(a,&s); CHECK(s.charged_bytes==before);
  CHECK(mimir_arena_destroy(a2)==MIMIR_ARENA_BUSY); /* r live in a2 */
  /* set_cap below charged: safe, blocks new, frees work, peak kept */
  mimir_arena_stats(a,&s); uint64_t peak=s.high_water_bytes;
  CHECK(mimir_arena_set_cap(a,0)==MIMIR_ARENA_INVALID);
  CHECK(mimir_arena_set_cap(a,1024)==MIMIR_ARENA_OK);
  CHECK(mimir_arena_alloc(a,2048)==NULL && mimir_arena_last_error()==MIMIR_ARENA_OVER_CAP);
  mimir_arena_stats(a,&s); CHECK(s.high_water_bytes>=peak);
  CHECK(mimir_arena_reset_high_water(a)==MIMIR_ARENA_OK);
  mimir_arena_stats(a,&s); CHECK(s.high_water_bytes==s.charged_bytes);
  /* W8 seam stats */
  ma_arena_stats_t ms; uint32_t id=ma_arena_id(a); CHECK(id!=0);
  CHECK(ma_arena_get_stats(id,&ms)==0 && ms.used_bytes==s.charged_bytes && ms.cap_bytes==1024 && ms.arena_id==id && ms.pinned_bytes==0 && ms.shed_bytes_total==0 && ms.alloc_failures>=1);
  CHECK(ma_arena_get_stats(999999,&ms)==-1);
  /* churn: sequential small alloc/free across 14 size classes.
   * Each class's first touch acquires one span page; every
   * later touch reuses it (cost 0), and the spans stay
   * retained after the frees, so the charge grows by exactly
   * the span pages of the classes not already present (the
   * 256-class span from calloc above is already counted). */
  CHECK(mimir_arena_set_cap(a,1u<<20)==MIMIR_ARENA_OK);
  mimir_arena_stats(a,&s); uint64_t pre=s.charged_bytes;
  for(int i=0;i<2000;i++){ void*t=mimir_arena_alloc(a,64+(size_t)(i%512)); if(t) CHECK(mimir_arena_free(a,t)==MIMIR_ARENA_OK); else CHECK(0); }
  mimir_arena_stats(a,&s); CHECK(s.charged_bytes==pre + 13*PG);
  CHECK(mimir_arena_destroy(a)==MIMIR_ARENA_OK);
  CHECK(mimir_arena_free(a2,r)==MIMIR_ARENA_OK);
  CHECK(mimir_arena_destroy(a2)==MIMIR_ARENA_OK);
  CHECK(mimir_arena_destroy(NULL)==MIMIR_ARENA_OK);
  /* ---- W17 Finding 6 regression: repeated 1-byte allocations
   * at 2 MiB alignment must hit AT-CAP at the MAPPED bound.
   * Each costs aligned_cost(1, 2MiB) mapped bytes; a cap of
   * exactly 4x that admits exactly 4 (equality at the last),
   * where requested-byte charging admitted ~cap of them. */
  {
    uint64_t c1 = aligned_cost(1, 2u<<20);
    mimir_arena_t *f6=NULL;
    CHECK(mimir_arena_create(4*c1,&f6)==MIMIR_ARENA_OK && f6!=NULL);
    void *held[8]; int n=0;
    for(int i=0;i<8;i++){ void *t=mimir_arena_alloc_aligned(f6,1,2u<<20); if(!t) break; held[n++]=t; }
    CHECK(n==4);
    CHECK(mimir_arena_last_error()==MIMIR_ARENA_OVER_CAP);
    mimir_arena_stats(f6,&s); CHECK(s.charged_bytes==4*c1 && s.charged_bytes==s.cap_bytes && s.cap_failures>=1);
    for(int i=0;i<n;i++) CHECK(mimir_arena_free(f6,held[i])==MIMIR_ARENA_OK);
    CHECK(mimir_arena_destroy(f6)==MIMIR_ARENA_OK);
  }
  /* ---- reuse-is-zero: same-length large alloc after a free
   * reuses the pooled mapping (net charge unchanged, and in
   * particular NOT doubled); small allocs sharing one span
   * charge one page total. */
  {
    mimir_arena_t *ru=NULL;
    CHECK(mimir_arena_create(1u<<20,&ru)==MIMIR_ARENA_OK && ru!=NULL);
    void *x=mimir_arena_alloc(ru,600000); CHECK(x!=NULL);
    mimir_arena_stats(ru,&s); CHECK(s.charged_bytes==c600);
    CHECK(mimir_arena_free(ru,x)==MIMIR_ARENA_OK);
    void *y=mimir_arena_alloc(ru,600000); CHECK(y!=NULL);
    mimir_arena_stats(ru,&s); CHECK(s.charged_bytes==c600);
    void *s1=mimir_arena_alloc(ru,64); CHECK(s1!=NULL);
    mimir_arena_stats(ru,&s); uint64_t with_span=s.charged_bytes; CHECK(with_span==c600+PG);
    void *s2=mimir_arena_alloc(ru,64); CHECK(s2!=NULL);
    mimir_arena_stats(ru,&s); CHECK(s.charged_bytes==with_span); /* span slot reuse: 0 */
    CHECK(mimir_arena_free(ru,s1)==MIMIR_ARENA_OK);
    CHECK(mimir_arena_free(ru,s2)==MIMIR_ARENA_OK);
    void *s3=mimir_arena_alloc(ru,64); CHECK(s3!=NULL);
    mimir_arena_stats(ru,&s); CHECK(s.charged_bytes==with_span); /* retained reuse: 0 */
    CHECK(mimir_arena_free(ru,s3)==MIMIR_ARENA_OK);
    CHECK(mimir_arena_free(ru,y)==MIMIR_ARENA_OK);
    CHECK(mimir_arena_destroy(ru)==MIMIR_ARENA_OK);
  }
  /* W13 aliases */
  ma_arena_t *w=NULL; ma_arena_stats_w13_t ws;
  CHECK(ma_arena_create(0,&w)==MA_ERR_INVALID && w==NULL);
  CHECK(ma_arena_create(1u<<20,&w)==MA_OK && w!=NULL);
  void *wp=NULL; CHECK(ma_arena_alloc(w,600000,&wp)==MA_OK && wp!=NULL);
  void *wq=NULL; CHECK(ma_arena_alloc(w,600000,&wq)==MA_ERR_OVER_CAP && wq==NULL);
  CHECK(ma_arena_stats(w,&ws)==MA_OK && ws.charged>=600000 && ws.cap_failures==1);
  CHECK(ma_arena_free(w,wp)==MA_OK); CHECK(ma_arena_destroy(w)==MA_OK);
  printf("test_ma4_arena: %d checks, %d failures\n",checks,failures);
  return failures?1:0;
}
