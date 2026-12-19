/* MA4-W10 evidence test: W13 core battery verbatim in spirit + extras. */
#include "../../include/mimir_pagepool.h"
#include <stdio.h>
#include <string.h>
static int failures=0,checks=0;
#define CHECK(c) do{checks++; if(!(c)){failures++; printf("FAIL line %d: %s\n",__LINE__,#c);}}while(0)
typedef struct{int avail; int lent_total; int returned_total;} Lender;
static ma_pp_result_t lend(void*ctx,uint64_t want,uint64_t*out){Lender*l=ctx; uint64_t n=want<(uint64_t)l->avail?want:(uint64_t)l->avail; l->avail-=(int)n; l->lent_total+=(int)n; *out=n; return MA_PP_OK;}
static ma_pp_result_t unlend(void*ctx,uint64_t n){Lender*l=ctx; l->avail+=(int)n; l->returned_total+=(int)n; return MA_PP_OK;}
int main(void){
  ma_page_pool_t pool=0; ma_pp_pool_config_t cfg={64ull*MA_PP_PAGE_BYTES,0,64,0};
  ma_pp_pool_config_t bad=cfg; bad.cap_bytes=0;
  CHECK(ma_pp_pool_create(&bad,&pool)==MA_PP_ERR_INVALID);
  ma_pp_pool_config_t badpg=cfg; badpg.pool_page_bytes=4096;
  CHECK(ma_pp_pool_create(&badpg,&pool)==MA_PP_ERR_INVALID); /* W15 reconciliation: non-2MiB rejected, not rounded */
  CHECK(ma_pp_pool_create(&cfg,&pool)==MA_PP_OK);
  ma_pp_pool_stats_t ps; CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.promised_bytes==0 && ps.taken_pages==0);
  ma_pp_region_t r=0; void *base=0; CHECK(ma_pp_region_reserve(pool,10ull*MA_PP_PAGE_BYTES,&r,&base)==MA_PP_OK);
  CHECK(base!=0 && ((uintptr_t)base % MA_PP_PAGE_BYTES)==0); /* W15 R2 alignment */
  ma_pp_region_stats_t rs; CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.committed_pages==0);
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.promised_bytes==10ull*MA_PP_PAGE_BYTES && ps.taken_pages==0);
  uint64_t taken=99; CHECK(ma_pp_region_ensure(r,0,1,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_OK && taken==1);
  /* committed page is writable (real backing, no mock) */
  memset(base,0xAB,4096); CHECK(((unsigned char*)base)[0]==0xAB);
  CHECK(ma_pp_region_ensure(r,0,1,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_OK && taken==0);
  CHECK(ma_pp_region_ensure(r,MA_PP_PAGE_BYTES,MA_PP_PAGE_BYTES,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_OK && taken==1);
  ma_pp_pool_stats(pool,&ps); uint64_t peak=ps.peak_taken_bytes; CHECK(ps.taken_pages==2);
  uint64_t ret=0; CHECK(ma_pp_region_decommit(r,0,MA_PP_PAGE_BYTES,&ret)==MA_PP_OK && ret==1);
  CHECK(ma_pp_region_decommit(r,0,MA_PP_PAGE_BYTES,&ret)==MA_PP_OK && ret==0);
  ma_pp_pool_stats(pool,&ps); CHECK(ps.taken_pages==1 && ps.peak_taken_bytes>=peak);
  CHECK(ma_pp_region_decommit(r,MA_PP_PAGE_BYTES,100,&ret)==MA_PP_OK && ret==0);
  /* over-cap distinct from invalid (SPP-GEN-01) */
  ma_pp_region_t r2=0; CHECK(ma_pp_region_reserve(pool,100ull*MA_PP_PAGE_BYTES,&r2,0)==MA_PP_ERR_OVER_CAP && r2==0);
  /* background with huge floor: takes nothing, NO_CLEAN_PAGE, never borrows */
  CHECK(ma_pp_pool_set_floor(pool,UINT64_MAX/2)==MA_PP_OK);
  bool can=true; CHECK(ma_pp_can_create_without_reclaim(pool,1,&can)==MA_PP_OK && can==false);
  CHECK(ma_pp_region_ensure(r,2ull*MA_PP_PAGE_BYTES,MA_PP_PAGE_BYTES,MA_PP_ENSURE_BACKGROUND,&taken)==MA_PP_ERR_NO_CLEAN_PAGE && taken==0);
  CHECK(ma_pp_pool_set_floor(pool,0)==MA_PP_OK);
  CHECK(ma_pp_can_create_without_reclaim(pool,1,&can)==MA_PP_OK && can==true);
  /* cap lowering safe: live region untouched, new reserve blocked */
  CHECK(ma_pp_pool_set_cap(pool,5ull*MA_PP_PAGE_BYTES)==MA_PP_OK);
  CHECK(ma_pp_region_reserve(pool,MA_PP_PAGE_BYTES,&r2,0)==MA_PP_ERR_OVER_CAP);
  CHECK(ma_pp_pool_set_cap(pool,64ull*MA_PP_PAGE_BYTES)==MA_PP_OK);
  CHECK(ma_pp_pool_set_cap(pool,0)==MA_PP_ERR_INVALID);
  /* lender balance */
  Lender L={3,0,0}; CHECK(ma_pp_pool_set_lender(pool,&L,lend,unlend)==MA_PP_OK);
  uint64_t bor=0; CHECK(ma_pp_pool_borrow(pool,2,&bor)==MA_PP_OK && bor==2);
  ma_pp_pool_stats(pool,&ps); CHECK(ps.borrowed_pages_outstanding==2);
  CHECK(ma_pp_pool_return_borrowed(pool,2)==MA_PP_OK);
  ma_pp_pool_stats(pool,&ps); CHECK(ps.borrowed_pages_outstanding==0 && L.lent_total==L.returned_total && L.avail==3);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_ERR_STATE);
  CHECK(ma_pp_region_destroy(r)==MA_PP_OK); CHECK(ma_pp_region_destroy(r)!=MA_PP_OK);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
  printf("checks=%d failures=%d\n",checks,failures);
  return failures?1:0;
}
