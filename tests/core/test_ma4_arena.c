/* test_ma4_arena.c -- MA4-W9 budget arena evidence test.
 * Covers W4 rows: CREATE-01/02/03, ALLOC-01/02/04/05, exact-cap
 * (MA-ARENA-003), CALLOC-01/02/03, REALLOC-01/02/04/07,
 * FREE-01/02/03/04, TRYCHARGE-01..05, RELCHARGE-01/02,
 * SETCAP-01/02/03, GETCAP-01, STATS-01, RESET-01, LASTERR-01/02,
 * DESTROY-01/02/03, W8 ma_arena_stats_t + get_stats by id,
 * W13 ma_arena_* aliases, and a 2000x alloc/free churn.
 * House style: CHECK macro, failures counter, !=0 on fail. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "mimir_arena.h"
static int failures=0, checks=0;
#define CHECK(c) do{checks++; if(!(c)){failures++; fprintf(stderr,"FAIL %d: %s\n",__LINE__,#c);}}while(0)
#include <stdio.h>
int main(void){
  mimir_arena_t *a=NULL; mimir_arena_stats_t s;
  CHECK(mimir_arena_create(0,&a)==MIMIR_ARENA_INVALID && a==NULL);
  CHECK(mimir_arena_create(1024,NULL)==MIMIR_ARENA_INVALID);
  CHECK(mimir_arena_create(1u<<20,&a)==MIMIR_ARENA_OK && a!=NULL);
  CHECK(mimir_arena_stats(a,&s)==MIMIR_ARENA_OK && s.charged_bytes==0 && s.high_water_bytes==0 && s.cap_bytes==(1u<<20));
  uint64_t cap0=0; CHECK(mimir_arena_get_cap(a,&cap0)==MIMIR_ARENA_OK && cap0==(1u<<20));
  void *p1=mimir_arena_alloc(a,600000); CHECK(p1!=NULL);
  CHECK(mimir_arena_stats(a,&s)==MIMIR_ARENA_OK && s.charged_bytes==600000 && s.high_water_bytes==600000 && s.live_blocks==1);
  void *p2=mimir_arena_alloc(a,600000); CHECK(p2==NULL);
  CHECK(mimir_arena_last_error()==MIMIR_ARENA_OVER_CAP);
  CHECK(mimir_arena_stats(a,&s)==MIMIR_ARENA_OK && s.charged_bytes==600000 && s.cap_failures==1);
  void *p3=mimir_arena_alloc(a,(1u<<20)-600000); CHECK(p3!=NULL); /* exact cap */
  CHECK(mimir_arena_stats(a,&s)==MIMIR_ARENA_OK && s.charged_bytes==s.cap_bytes);
  CHECK(mimir_arena_free(a,p3)==MIMIR_ARENA_OK);
  uint64_t c_after; mimir_arena_stats(a,&s); c_after=s.charged_bytes;
  CHECK(mimir_arena_free(a,p3)==MIMIR_ARENA_INVALID); /* double free defined */
  mimir_arena_stats(a,&s); CHECK(s.charged_bytes==c_after);
  int stackvar=0; CHECK(mimir_arena_free(a,&stackvar)==MIMIR_ARENA_INVALID);
  mimir_arena_stats(a,&s); CHECK(s.charged_bytes==c_after);
  CHECK(mimir_arena_free(a,NULL)==MIMIR_ARENA_OK);
  CHECK(mimir_arena_alloc(NULL,16)==NULL && mimir_arena_last_error()==MIMIR_ARENA_INVALID);
  CHECK(mimir_arena_alloc(a,SIZE_MAX)==NULL && mimir_arena_last_error()==MIMIR_ARENA_INVALID);
  /* calloc: zeroed, checked product, over-cap */
  unsigned char *cz=(unsigned char*)mimir_arena_calloc(a,16,16); CHECK(cz!=NULL);
  int allz=1; for(int i=0;i<256;i++) if(cz[i]) allz=0; CHECK(allz);
  CHECK(mimir_arena_calloc(a,SIZE_MAX,2)==NULL && mimir_arena_last_error()==MIMIR_ARENA_INVALID);
  CHECK(mimir_arena_free(a,cz)==MIMIR_ARENA_OK);
  /* aligned */
  void *al=mimir_arena_alloc_aligned(a,128,256); CHECK(al!=NULL && ((uintptr_t)al%256)==0);
  CHECK(mimir_arena_alloc_aligned(a,128,3)==NULL && mimir_arena_last_error()==MIMIR_ARENA_INVALID);
  CHECK(mimir_arena_free(a,al)==MIMIR_ARENA_OK);
  /* realloc grow over cap: old untouched; grow in cap: delta only */
  mimir_arena_stats(a,&s); uint64_t before=s.charged_bytes;
  CHECK(mimir_arena_realloc(a,p1,1100000)==NULL && mimir_arena_last_error()==MIMIR_ARENA_OVER_CAP);
  mimir_arena_stats(a,&s); CHECK(s.charged_bytes==before); memset(p1,0xAB,16);
  void *q=mimir_arena_realloc(a,p1,700000); CHECK(q!=NULL);
  mimir_arena_stats(a,&s); CHECK(s.charged_bytes==before+100000);
  void *rn=mimir_arena_realloc(a,NULL,64); CHECK(rn!=NULL); CHECK(mimir_arena_free(a,rn)==MIMIR_ARENA_OK);
  p1=q;
  /* wrong arena */
  mimir_arena_t *b=NULL; CHECK(mimir_arena_create(4096,&b)==MIMIR_ARENA_OK);
  CHECK(mimir_arena_free(b,p1)==MIMIR_ARENA_WRONG_ARENA);
  CHECK(mimir_arena_realloc(b,p1,128)==NULL && mimir_arena_last_error()==MIMIR_ARENA_WRONG_ARENA);
  CHECK(mimir_arena_destroy(b)==MIMIR_ARENA_OK);
  /* try_charge / release_charge */
  mimir_arena_stats(a,&s); before=s.charged_bytes;
  CHECK(mimir_arena_try_charge(a,1000)==MIMIR_ARENA_OK);
  mimir_arena_stats(a,&s); CHECK(s.charged_bytes==before+1000);
  CHECK(mimir_arena_try_charge(a,1u<<20)==MIMIR_ARENA_OVER_CAP);
  CHECK(mimir_arena_release_charge(a,1001)==MIMIR_ARENA_INVALID);
  CHECK(mimir_arena_release_charge(a,1000)==MIMIR_ARENA_OK);
  mimir_arena_stats(a,&s); CHECK(s.charged_bytes==before);
  CHECK(mimir_arena_destroy(a)==MIMIR_ARENA_BUSY); /* p1 live */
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
  /* churn */
  CHECK(mimir_arena_set_cap(a,1u<<20)==MIMIR_ARENA_OK);
  mimir_arena_stats(a,&s); uint64_t pre=s.charged_bytes;
  for(int i=0;i<2000;i++){ void*t=mimir_arena_alloc(a,64+(size_t)(i%512)); if(t) CHECK(mimir_arena_free(a,t)==MIMIR_ARENA_OK); else CHECK(0); }
  mimir_arena_stats(a,&s); CHECK(s.charged_bytes==pre);
  CHECK(mimir_arena_free(a,p1)==MIMIR_ARENA_OK);
  CHECK(mimir_arena_destroy(a)==MIMIR_ARENA_OK);
  CHECK(mimir_arena_destroy(NULL)==MIMIR_ARENA_OK);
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
