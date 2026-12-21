/* ALLFIX-A1 fault-injection test: a foreground ensure whose L6 commit
 * (mprotect) fails must return MA_PP_ERR_NO_PAGE and must NOT mark the
 * page committed -- the exact behaviour the background path already had.
 * The fault is real, not mocked: the target pool page is munmap'ed out
 * from under the reservation, so mimir_platform_map_commit's mprotect
 * fails with ENOMEM on a genuine OS call. */
#include "../../include/mimir_pagepool.h"
#include <stdio.h>
#include <sys/mman.h>
static int failures=0,checks=0;
#define CHECK(c) do{checks++; if(!(c)){failures++; printf("FAIL line %d: %s\n",__LINE__,#c);}}while(0)
int main(void){
  ma_page_pool_t pool=0; ma_pp_pool_config_t cfg={64ull*MA_PP_PAGE_BYTES,0,64,0};
  CHECK(ma_pp_pool_create(&cfg,&pool)==MA_PP_OK);
  ma_pp_region_t r=0; void *base=0;
  CHECK(ma_pp_region_reserve(pool,4ull*MA_PP_PAGE_BYTES,&r,&base)==MA_PP_OK && base!=0);
  /* Punch a hole: pool page index 1 no longer exists as a mapping. */
  CHECK(munmap((char*)base+MA_PP_PAGE_BYTES,(size_t)MA_PP_PAGE_BYTES)==0);
  uint64_t taken=99;
  CHECK(ma_pp_region_ensure(r,MA_PP_PAGE_BYTES,MA_PP_PAGE_BYTES,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_ERR_NO_PAGE);
  CHECK(taken==0);
  ma_pp_region_stats_t rs; CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.committed_pages==0);
  ma_pp_pool_stats_t ps; CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==0);
  /* Background path agrees on the same hole (pre-existing behaviour). */
  taken=99;
  CHECK(ma_pp_region_ensure(r,MA_PP_PAGE_BYTES,MA_PP_PAGE_BYTES,MA_PP_ENSURE_BACKGROUND,&taken)==MA_PP_ERR_NO_PAGE);
  CHECK(taken==0);
  CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.committed_pages==0);
  /* The pool still serves a genuinely mapped page afterwards. */
  taken=99;
  CHECK(ma_pp_region_ensure(r,0,1,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_OK && taken==1);
  CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.committed_pages==1);
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==1);
  CHECK(ma_pp_region_destroy(r)==MA_PP_OK);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
  printf("checks=%d failures=%d\n",checks,failures);
  return failures?1:0;
}
