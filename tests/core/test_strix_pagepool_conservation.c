/* STRIX-STUDY SLICE B: pagepool admission/retirement conservation proof.
 * Fault injection is real, not mocked: a pool page is munmap'ed out from
 * under the reservation so mimir_platform_map_commit's mprotect fails on
 * a genuine OS call (the ALLFIX-A1 technique), at EVERY chunk boundary.
 * Invariants (Saga Strix study, starting point 2, pagepool surface):
 *  (i)  charge succeeds only if the mapping permission does: a failed
 *       chunk is never promoted and borrow/source counters are never
 *       debited for it (foreground AND background paths);
 *  (ii) a partial batch returns the exact committed prefix;
 *  (iii) refund happens once: double decommit / double return_borrowed /
 *       double region_destroy never refund twice. STRIX-C1 adds the
 *       generation-keyed leg: a keyed release carries (allocation id,
 *       generation); a stale token is refused with MA_PP_ERR_STATE and
 *       no state change, so it cannot reclaim storage reused by a
 *       later client (see S3b, flipped from GAP probe to real PASS);
 *  (iv) deterministic mapper failure at every chunk boundary (S1);
 *  (v)  close-vs-ensure and borrow/refund interleavings (S4);
 *  (vi) randomized sequences model-checked against an independent
 *       reference ledger after every step (S5).
 * STRIX-C2 adds: (vii) the seven-state accounting split (virtual
 *       reserved / permission-enabled / first-touched / resident
 *       ESTIMATE / logically live / pending retire / actually
 *       released) driven through its transitions in S6, with the new
 *       counters folded into the S5 reference ledger (S5 uses no
 *       retire_begin or note_touched, so there pending==touched==0
 *       and released is the model's cumulative release count).
 */
#include "../../include/mimir_pagepool.h"
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
static int failures=0,checks=0,gaps=0;
#define CHECK(c) do{checks++; if(!(c)){failures++; printf("FAIL line %d: %s\n",__LINE__,#c);}}while(0)
#define PB (MA_PP_PAGE_BYTES)
typedef struct{int avail; long lent, returned;} Lender;
static ma_pp_result_t lend(void*ctx,uint64_t want,uint64_t*out){Lender*l=ctx; uint64_t n=want<(uint64_t)l->avail?want:(uint64_t)l->avail; l->avail-=(int)n; l->lent+=(long)n; *out=n; return MA_PP_OK;}
static ma_pp_result_t unlend(void*ctx,uint64_t n){Lender*l=ctx; l->avail+=(int)n; l->returned+=(long)n; return MA_PP_OK;}
static ma_page_pool_t mkpool(uint64_t cap_pages,uint64_t budget){
  ma_page_pool_t p=0; ma_pp_pool_config_t cfg={cap_pages*PB,0,budget,0};
  if(ma_pp_pool_create(&cfg,&p)!=MA_PP_OK){ return 0; }
  return p;
}
static void s1_fault_every_boundary(void){
  const uint64_t N=6;
  for(int mode=0;mode<2;mode++){
    for(uint64_t k=0;k<N;k++){
      ma_page_pool_t pool=mkpool(64,64); CHECK(pool!=0);
      ma_pp_region_t r=0; void*base=0;
      CHECK(ma_pp_region_reserve(pool,N*PB,&r,&base)==MA_PP_OK);
      CHECK(munmap((char*)base+k*PB,(size_t)PB)==0);
      uint64_t taken=999;
      ma_pp_result_t rc=ma_pp_region_ensure(r,0,N*PB,mode?(ma_pp_ensure_mode_t)MA_PP_ENSURE_BACKGROUND:(ma_pp_ensure_mode_t)MA_PP_ENSURE_FOREGROUND,&taken);
      CHECK(rc==MA_PP_ERR_NO_PAGE);            /* (iv) */
      CHECK(taken==k);                          /* (ii) exact prefix */
      ma_pp_region_stats_t rs; ma_pp_pool_stats_t ps;
      CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.committed_pages==k); /* (i) failed chunk not promoted */
      CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==k);
      CHECK(ps.borrowed_pages_outstanding==0);
      /* failed chunk still fails alone; no counter drift on retry */
      taken=999;
      CHECK(ma_pp_region_ensure(r,k*PB,PB,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_ERR_NO_PAGE && taken==0);
      CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==k);
      CHECK(ma_pp_region_destroy(r)==MA_PP_OK);
      CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==0 && ps.promised_bytes==0);
      CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
    }
  }
}
static void s1b_source_counter_rollback(void){
  /* Budget probe: with budget exactly N, a failed ensure must leave the
   * creation budget fully intact (created_pages rolled back), in BOTH
   * modes, so a fresh N-page ensure still fits the budget exactly. */
  for(int mode=0;mode<2;mode++){
    ma_page_pool_t pool=mkpool(64,6); CHECK(pool!=0);
    ma_pp_region_t r=0; void*base=0;
    CHECK(ma_pp_region_reserve(pool,6ull*PB,&r,&base)==MA_PP_OK);
    CHECK(munmap(base,(size_t)PB)==0); /* hole at chunk 0 */
    uint64_t taken=999;
    CHECK(ma_pp_region_ensure(r,0,6ull*PB,mode?(ma_pp_ensure_mode_t)MA_PP_ENSURE_BACKGROUND:(ma_pp_ensure_mode_t)MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_ERR_NO_PAGE && taken==0);
    CHECK(ma_pp_region_destroy(r)==MA_PP_OK);
    ma_pp_region_t r2=0; void*b2=0;
    CHECK(ma_pp_region_reserve(pool,6ull*PB,&r2,&b2)==MA_PP_OK);
    taken=999;
    CHECK(ma_pp_region_ensure(r2,0,6ull*PB,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_OK && taken==6);
    CHECK(ma_pp_region_destroy(r2)==MA_PP_OK);
    CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
  }
  /* Borrowed-source rollback: budget 1 + lender 4, hole at chunk 0 of a
   * foreground ensure that must borrow first is covered by S2 lender
   * legs; here: background ensure consuming a held borrowed page whose
   * commit fails must return it to borrowed_held (probe: the page can
   * still be returned via return_borrowed, exactly once). */
  {
    ma_page_pool_t pool=mkpool(64,64); CHECK(pool!=0);
    Lender L={4,0,0}; CHECK(ma_pp_pool_set_lender(pool,&L,lend,unlend)==MA_PP_OK);
    uint64_t bor=0; CHECK(ma_pp_pool_borrow(pool,1,&bor)==MA_PP_OK && bor==1);
    ma_pp_region_t r=0; void*base=0;
    CHECK(ma_pp_region_reserve(pool,2ull*PB,&r,&base)==MA_PP_OK);
    CHECK(munmap(base,(size_t)PB)==0);
    uint64_t taken=999;
    CHECK(ma_pp_region_ensure(r,0,PB,MA_PP_ENSURE_BACKGROUND,&taken)==MA_PP_ERR_NO_PAGE && taken==0);
    ma_pp_pool_stats_t ps; CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.borrowed_pages_outstanding==1 && ps.taken_pages==0);
    CHECK(ma_pp_pool_return_borrowed(pool,1)==MA_PP_OK); /* held page survived the failed charge */
    CHECK(L.lent==1 && L.returned==1);
    CHECK(ma_pp_region_destroy(r)==MA_PP_OK);
    CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
  }
}
static void s2_partial_and_lender(void){
  /* Lender-assisted foreground batch: budget 2, lender 3, 5 pages =
   * 2 created + 3 borrowed, exact full take. */
  ma_page_pool_t pool=mkpool(64,2); CHECK(pool!=0);
  Lender L={3,0,0}; CHECK(ma_pp_pool_set_lender(pool,&L,lend,unlend)==MA_PP_OK);
  ma_pp_region_t r=0; void*base=0;
  CHECK(ma_pp_region_reserve(pool,5ull*PB,&r,&base)==MA_PP_OK);
  uint64_t taken=999;
  CHECK(ma_pp_region_ensure(r,0,5ull*PB,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_OK && taken==5);
  ma_pp_region_stats_t rs; ma_pp_pool_stats_t ps;
  CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.committed_pages==5 && rs.borrowed_pages==3);
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==5 && ps.borrowed_pages_outstanding==3 && ps.pages_borrowed_total==3);
  /* decommit all: borrowed refunded exactly once via unlend */
  uint64_t ret=999;
  CHECK(ma_pp_region_decommit(r,0,5ull*PB,&ret)==MA_PP_OK && ret==5);
  CHECK(L.returned==3);
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==0 && ps.borrowed_pages_outstanding==0 && ps.pages_returned_total==3);
  CHECK(ma_pp_region_destroy(r)==MA_PP_OK);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
  /* Lender too small: batch fails all-or-nothing BEFORE any commit
   * (budget 2 + lender 2 < 5): nothing promoted, held borrow stays
   * accounted (outstanding==held), and returns cleanly. */
  pool=mkpool(64,2); CHECK(pool!=0);
  Lender L2={2,0,0}; CHECK(ma_pp_pool_set_lender(pool,&L2,lend,unlend)==MA_PP_OK);
  r=0; base=0;
  CHECK(ma_pp_region_reserve(pool,5ull*PB,&r,&base)==MA_PP_OK);
  taken=999;
  CHECK(ma_pp_region_ensure(r,0,5ull*PB,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_ERR_NO_PAGE && taken==0);
  CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.committed_pages==0);
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==0);
  CHECK(ps.borrowed_pages_outstanding==(uint64_t)L2.lent); /* held, not lost */
  if(L2.lent>0) CHECK(ma_pp_pool_return_borrowed(pool,(uint64_t)L2.lent)==MA_PP_OK);
  CHECK(L2.lent==L2.returned);
  CHECK(ma_pp_region_destroy(r)==MA_PP_OK);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
}
static void s3_refund_once(void){
  ma_page_pool_t pool=mkpool(64,64); CHECK(pool!=0);
  Lender L={4,0,0}; CHECK(ma_pp_pool_set_lender(pool,&L,lend,unlend)==MA_PP_OK);
  uint64_t bor=0; CHECK(ma_pp_pool_borrow(pool,2,&bor)==MA_PP_OK && bor==2);
  CHECK(ma_pp_pool_return_borrowed(pool,2)==MA_PP_OK);
  CHECK(ma_pp_pool_return_borrowed(pool,1)==MA_PP_ERR_STATE); /* double refund refused */
  CHECK(L.returned==2);
  ma_pp_region_t r=0; void*base=0;
  CHECK(ma_pp_region_reserve(pool,3ull*PB,&r,&base)==MA_PP_OK);
  uint64_t taken=0; CHECK(ma_pp_region_ensure(r,0,3ull*PB,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_OK && taken==3);
  uint64_t ret=999;
  CHECK(ma_pp_region_decommit(r,0,3ull*PB,&ret)==MA_PP_OK && ret==3);
  CHECK(ma_pp_region_decommit(r,0,3ull*PB,&ret)==MA_PP_OK && ret==0); /* refund once */
  ma_pp_pool_stats_t ps; CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==0);
  CHECK(ma_pp_region_destroy(r)==MA_PP_OK);
  CHECK(ma_pp_region_destroy(r)==MA_PP_ERR_INVALID); /* double close refused */
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.promised_bytes==0 && ps.region_count==0);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
}
static void s3b_stale_reuse_probe(void){
  /* STRIX-C1: generation-safe refund witness (was the Slice B GAP).
   * Client A keyed-ensures and keyed-releases; client B re-ensures the
   * same page; A's STALE token must be refused (MA_PP_ERR_STATE, no
   * pages returned, B's page untouched); B's current token releases
   * exactly once; a second release of B's token is refused too. */
  ma_page_pool_t pool=mkpool(64,64); CHECK(pool!=0);
  ma_pp_region_t r=0; void*base=0;
  CHECK(ma_pp_region_reserve(pool,PB,&r,&base)==MA_PP_OK);
  ma_pp_alloc_token_t tokA={0,0}, tokB={0,0}; uint64_t taken=0, ret=999;
  CHECK(ma_pp_region_ensure_keyed(r,0,PB,MA_PP_ENSURE_FOREGROUND,&tokA,&taken)==MA_PP_OK && taken==1);
  CHECK(tokA.allocation_id!=0 && tokA.generation!=0);
  CHECK(ma_pp_region_decommit_keyed(r,tokA,&ret)==MA_PP_OK && ret==1);   /* client A release */
  CHECK(ma_pp_region_ensure_keyed(r,0,PB,MA_PP_ENSURE_FOREGROUND,&tokB,&taken)==MA_PP_OK && taken==1); /* client B reuse */
  CHECK(tokB.allocation_id!=tokA.allocation_id || tokB.generation!=tokA.generation);
  ret=999;
  CHECK(ma_pp_region_decommit_keyed(r,tokA,&ret)==MA_PP_ERR_STATE && ret==0); /* stale A refused */
  ma_pp_region_stats_t rs; ma_pp_pool_stats_t ps;
  CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.committed_pages==1);  /* B's page untouched */
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==1);
  CHECK(ma_pp_region_decommit_keyed(r,tokB,&ret)==MA_PP_OK && ret==1);   /* B release works */
  ret=999;
  CHECK(ma_pp_region_decommit_keyed(r,tokB,&ret)==MA_PP_ERR_STATE && ret==0); /* refund once, keyed */
  /* zero / unknown tokens are INVALID, never a silent success */
  ma_pp_alloc_token_t zero={0,0}, bogus={9999,1};
  CHECK(ma_pp_region_decommit_keyed(r,zero,&ret)==MA_PP_ERR_INVALID);
  CHECK(ma_pp_region_decommit_keyed(r,bogus,&ret)==MA_PP_ERR_INVALID);
  CHECK(ma_pp_region_destroy(r)==MA_PP_OK);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
}
static void s3c_keyed_mixed_and_borrowed(void){
  /* Mixed surface: range-keyed decommit of one page of a 2-page keyed
   * allocation shrinks it; the keyed release then returns exactly the
   * remaining page, once. Borrowed pages under a keyed allocation
   * unlend exactly once, and a stale keyed release unlends nothing. */
  ma_page_pool_t pool=mkpool(64,64); CHECK(pool!=0);
  Lender L={4,0,0}; CHECK(ma_pp_pool_set_lender(pool,&L,lend,unlend)==MA_PP_OK);
  uint64_t bor=0; CHECK(ma_pp_pool_borrow(pool,2,&bor)==MA_PP_OK && bor==2);
  ma_pp_region_t r=0; void*base=0;
  CHECK(ma_pp_region_reserve(pool,2ull*PB,&r,&base)==MA_PP_OK);
  ma_pp_alloc_token_t tok={0,0}; uint64_t taken=0, ret=999;
  CHECK(ma_pp_region_ensure_keyed(r,0,2ull*PB,MA_PP_ENSURE_FOREGROUND,&tok,&taken)==MA_PP_OK && taken==2);
  ma_pp_region_stats_t rs; CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.borrowed_pages==2);
  CHECK(ma_pp_region_decommit(r,0,PB,&ret)==MA_PP_OK && ret==1);        /* range release of page 0 */
  CHECK(L.returned==1);
  CHECK(ma_pp_region_decommit_keyed(r,tok,&ret)==MA_PP_OK && ret==1);   /* remaining page only */
  CHECK(L.returned==2);
  ret=999; CHECK(ma_pp_region_decommit_keyed(r,tok,&ret)==MA_PP_ERR_STATE && ret==0);
  CHECK(L.returned==2);                                                  /* stale release unlend nothing */
  ma_pp_pool_stats_t ps; CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==0 && ps.borrowed_pages_outstanding==0);
  CHECK(ma_pp_region_destroy(r)==MA_PP_OK);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
}
static void s4_interleavings(void){
  ma_page_pool_t pool=mkpool(64,64); CHECK(pool!=0);
  Lender L={6,0,0}; CHECK(ma_pp_pool_set_lender(pool,&L,lend,unlend)==MA_PP_OK);
  ma_pp_region_t r=0; void*base=0;
  CHECK(ma_pp_region_reserve(pool,4ull*PB,&r,&base)==MA_PP_OK);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_ERR_STATE); /* close pool vs live region */
  uint64_t bor=0; CHECK(ma_pp_pool_borrow(pool,2,&bor)==MA_PP_OK && bor==2);
  uint64_t taken=0;
  CHECK(ma_pp_region_ensure(r,0,2ull*PB,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_OK && taken==2); /* consumes held borrowed */
  ma_pp_region_stats_t rs; CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.borrowed_pages==2);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_ERR_STATE); /* borrowed committed still out */
  CHECK(ma_pp_region_destroy(r)==MA_PP_OK);         /* close region: unlend exactly 2 */
  CHECK(L.returned==2);
  ma_pp_pool_stats_t ps; CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.borrowed_pages_outstanding==0 && ps.taken_pages==0);
  /* ensure / decommit / stats on the destroyed region all refuse */
  CHECK(ma_pp_region_ensure(r,0,PB,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_ERR_INVALID);
  uint64_t ret=0; CHECK(ma_pp_region_decommit(r,0,PB,&ret)==MA_PP_ERR_INVALID);
  CHECK(ma_pp_region_stats(r,&rs)==MA_PP_ERR_INVALID);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
  /* borrow with no lender is STATE, never a silent success */
  pool=mkpool(64,64); CHECK(pool!=0);
  CHECK(ma_pp_pool_borrow(pool,1,&bor)==MA_PP_ERR_STATE && bor==0);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
}
/* ---- S5: randomized model check against a reference ledger ---- */
static uint64_t rng_state;
static uint64_t rnd(void){ rng_state^=rng_state<<13; rng_state^=rng_state>>7; rng_state^=rng_state<<17; return rng_state; }
#define MR 3
#define MP 8
typedef struct{int live; uint8_t committed[MP]; uint8_t borrowed[MP]; uint64_t npages; uint64_t released;} MRegion;
static void s5_model(uint64_t seed,int steps){
  rng_state=seed?seed:1;
  ma_page_pool_t pool=mkpool(1024,0); CHECK(pool!=0); if(!pool) return;
  Lender L={10,0,0}; CHECK(ma_pp_pool_set_lender(pool,&L,lend,unlend)==MA_PP_OK);
  MRegion mr[MR]; memset(mr,0,sizeof mr);
  ma_pp_region_t rr[MR]={0,0,0}; 
  uint64_t held=0, bout=0, btot=0, rtot=0, taken=0, promised=0, relpages=0; uint32_t rcount=0;
  for(int step=0;step<steps;step++){
    int op=(int)(rnd()%7); int idx=(int)(rnd()%MR);
    if(op==0){ /* reserve */
      if(!mr[idx].live){ uint64_t n=1+rnd()%MP; ma_pp_region_t r=0; void*b=0;
        CHECK(ma_pp_region_reserve(pool,n*PB,&r,&b)==MA_PP_OK);
        mr[idx].live=1; mr[idx].npages=n; mr[idx].released=0; memset(mr[idx].committed,0,MP); memset(mr[idx].borrowed,0,MP);
        rr[idx]=r; promised+=n*PB; rcount++; }
    } else if(op==1||op==2){ /* ensure FG/BG over a random page span */
      if(mr[idx].live){ uint64_t f=rnd()%mr[idx].npages, l=f+rnd()%(mr[idx].npages-f);
        uint64_t want=0; for(uint64_t i=f;i<=l;i++) if(!mr[idx].committed[i]) want++;
        uint64_t tk=999; ma_pp_result_t rc=ma_pp_region_ensure(rr[idx],f*PB,(l-f+1)*PB,op==1?(ma_pp_ensure_mode_t)MA_PP_ENSURE_FOREGROUND:(ma_pp_ensure_mode_t)MA_PP_ENSURE_BACKGROUND,&tk);
        CHECK(rc==MA_PP_OK && tk==want);
        for(uint64_t i=f;i<=l;i++) if(!mr[idx].committed[i]){ mr[idx].committed[i]=1; if(held>0){held--; mr[idx].borrowed[i]=1;} taken++; }
      }
    } else if(op==3){ /* decommit a random page span */
      if(mr[idx].live){ uint64_t f=rnd()%mr[idx].npages, l=f+rnd()%(mr[idx].npages-f);
        uint64_t want=0; for(uint64_t i=f;i<=l;i++) if(mr[idx].committed[i]) want++;
        uint64_t ret=999; CHECK(ma_pp_region_decommit(rr[idx],f*PB,(l-f+1)*PB,&ret)==MA_PP_OK && ret==want);
        for(uint64_t i=f;i<=l;i++) if(mr[idx].committed[i]){ mr[idx].committed[i]=0; taken--; mr[idx].released++; relpages++; if(mr[idx].borrowed[i]){mr[idx].borrowed[i]=0; bout--; rtot++;} }
      }
    } else if(op==4){ /* borrow */
      uint64_t n=1+rnd()%3, got=999; uint64_t av0=(uint64_t)L.avail; ma_pp_result_t rc=ma_pp_pool_borrow(pool,n,&got);
      uint64_t exp=n<av0?n:av0;
      CHECK(rc==MA_PP_OK && got==exp); held+=exp; bout+=exp; btot+=exp;
    } else if(op==5){ /* return borrowed */
      uint64_t n=1+rnd()%3;
      if(n>held){ CHECK(ma_pp_pool_return_borrowed(pool,n)==MA_PP_ERR_STATE); }
      else { CHECK(ma_pp_pool_return_borrowed(pool,n)==MA_PP_OK); held-=n; bout-=n; rtot+=n; }
    } else { /* destroy region */
      if(mr[idx].live){ uint64_t unl=0;
        for(uint64_t i=0;i<mr[idx].npages;i++) if(mr[idx].committed[i]){ taken--; relpages++; if(mr[idx].borrowed[i]) unl++; }
        CHECK(ma_pp_region_destroy(rr[idx])==MA_PP_OK);
        bout-=unl; rtot+=unl; promised-=mr[idx].npages*PB; rcount--; mr[idx].live=0; rr[idx]=0;
      }
    }
    /* conservation, exactly, at every step */
    ma_pp_pool_stats_t ps; CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK);
    CHECK(ps.taken_pages==taken && ps.promised_bytes==promised && ps.region_count==rcount);
    CHECK(ps.borrowed_pages_outstanding==bout);
    CHECK(ps.pages_borrowed_total==btot && ps.pages_returned_total==rtot);
    CHECK(btot-rtot==bout);                       /* admitted = live + released */
    /* STRIX-C2 counters folded into the ledger: S5 never begins a
     * retire or notes a touch, so pending/touched/resident stay 0,
     * permission == live == taken, virtual == promised pages, and
     * actually-released is the model's cumulative release count. */
    CHECK(ps.state_permission_enabled_pages==taken && ps.state_logically_live_pages==taken && ps.state_pending_retire_pages==0);
    CHECK(ps.state_first_touched_pages==0 && ps.state_resident_estimate_pages==0);
    CHECK(ps.state_virtual_reserved_pages==promised/PB && ps.state_actually_released_pages==relpages);
    CHECK((uint64_t)L.lent==btot && (uint64_t)L.returned==rtot);
    for(int j=0;j<MR;j++) if(mr[j].live){ ma_pp_region_stats_t rs; uint64_t c=0,bw=0;
      for(uint64_t i=0;i<mr[j].npages;i++){ c+=mr[j].committed[i]; bw+=mr[j].borrowed[i]; }
      CHECK(ma_pp_region_stats(rr[j],&rs)==MA_PP_OK && rs.committed_pages==c && rs.borrowed_pages==bw);
      CHECK(rs.state_logically_live_pages==c && rs.state_permission_enabled_pages==c && rs.state_pending_retire_pages==0 && rs.state_virtual_reserved_pages==mr[j].npages && rs.state_actually_released_pages==mr[j].released); }
    if(failures>20){ printf("model check aborted early at step %d\n",step); break; }
  }
  for(int j=0;j<MR;j++) if(mr[j].live) ma_pp_region_destroy(rr[j]);
  if(held>0) ma_pp_pool_return_borrowed(pool,held);
  ma_pp_pool_stats_t ps; CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==0 && ps.borrowed_pages_outstanding==0 && ps.promised_bytes==0);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
}
static void s6_state_split(void){
  /* STRIX-C2 (vii): drive regions through every state transition and
   * assert the seven counters at each step, region and pool. */
  ma_page_pool_t pool=mkpool(64,64); CHECK(pool!=0);
  ma_pp_region_t r=0; void*base=0;
  CHECK(ma_pp_region_reserve(pool,4ull*PB,&r,&base)==MA_PP_OK);
  ma_pp_region_stats_t rs; ma_pp_pool_stats_t ps;
  /* reserved but untouched: virtual only, resident estimate zero */
  CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.state_virtual_reserved_pages==4 && rs.state_permission_enabled_pages==0 && rs.state_first_touched_pages==0 && rs.state_resident_estimate_pages==0 && rs.state_logically_live_pages==0 && rs.state_pending_retire_pages==0 && rs.state_actually_released_pages==0);
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.state_virtual_reserved_pages==4 && ps.state_permission_enabled_pages==0 && ps.taken_pages==0);
  uint64_t taken=0, nw=999, mv=999, rel=999, ret=999;
  CHECK(ma_pp_region_ensure(r,0,4ull*PB,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_OK && taken==4);
  /* permission-enabled but untouched: NOT resident (mprotect != residency) */
  CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.state_permission_enabled_pages==4 && rs.state_logically_live_pages==4 && rs.state_first_touched_pages==0 && rs.state_resident_estimate_pages==0);
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.state_resident_estimate_pages==0 && ps.taken_pages==4);
  /* first touch of pages 0,1 (real writes, then reported) */
  ((volatile char*)base)[0]=1; ((volatile char*)base)[PB]=1;
  CHECK(ma_pp_region_note_touched(r,0,2ull*PB,&nw)==MA_PP_OK && nw==2);
  CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.state_first_touched_pages==2 && rs.state_resident_estimate_pages==2);
  CHECK(ma_pp_region_note_touched(r,0,2ull*PB,&nw)==MA_PP_OK && nw==0); /* idempotent */
  /* note_touched on an uncommitted region counts nothing */
  ma_pp_region_t r2=0; void*b2=0;
  CHECK(ma_pp_region_reserve(pool,2ull*PB,&r2,&b2)==MA_PP_OK);
  CHECK(ma_pp_region_note_touched(r2,0,2ull*PB,&nw)==MA_PP_OK && nw==0);
  CHECK(ma_pp_region_stats(r2,&rs)==MA_PP_OK && rs.state_resident_estimate_pages==0 && rs.state_virtual_reserved_pages==2);
  CHECK(ma_pp_region_destroy(r2)==MA_PP_OK);
  /* retire_begin page 1 (touched): pending retire, STILL CHARGED */
  CHECK(ma_pp_region_retire_begin(r,PB,PB,&mv)==MA_PP_OK && mv==1);
  CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.state_logically_live_pages==3 && rs.state_pending_retire_pages==1 && rs.state_permission_enabled_pages==4 && rs.state_first_touched_pages==2 && rs.state_resident_estimate_pages==2 && rs.state_actually_released_pages==0);
  CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.state_permission_enabled_pages==rs.state_logically_live_pages+rs.state_pending_retire_pages); /* identity */
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==4 && ps.state_pending_retire_pages==1 && ps.state_logically_live_pages==3); /* pending free: still charged */
  CHECK(ma_pp_region_retire_begin(r,PB,PB,&mv)==MA_PP_OK && mv==0); /* already pending: no double move */
  /* retire_complete: released exactly once; second call is a no-op */
  CHECK(ma_pp_region_retire_complete(r,&rel)==MA_PP_OK && rel==1);
  CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.state_pending_retire_pages==0 && rs.state_permission_enabled_pages==3 && rs.state_logically_live_pages==3 && rs.state_first_touched_pages==1 && rs.state_resident_estimate_pages==1 && rs.state_actually_released_pages==1);
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==3 && ps.state_actually_released_pages==1);
  CHECK(ma_pp_region_retire_complete(r,&rel)==MA_PP_OK && rel==0);
  CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.state_actually_released_pages==1); /* exactly once */
  /* plain decommit (begin+complete in one call) on touched page 0 */
  CHECK(ma_pp_region_decommit(r,0,PB,&ret)==MA_PP_OK && ret==1);
  CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.state_actually_released_pages==2 && rs.state_first_touched_pages==0 && rs.state_resident_estimate_pages==0 && rs.state_permission_enabled_pages==2);
  CHECK(ma_pp_region_decommit(r,0,PB,&ret)==MA_PP_OK && ret==0);
  CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.state_actually_released_pages==2); /* released leaves every counter exactly once */
  CHECK(ma_pp_region_destroy(r)==MA_PP_OK);
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==0 && ps.state_actually_released_pages==4 && ps.state_pending_retire_pages==0 && ps.state_first_touched_pages==0 && ps.state_virtual_reserved_pages==0);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
  /* borrowed pages: pending retire does NOT unlend; completion does */
  pool=mkpool(64,64); CHECK(pool!=0);
  Lender L={4,0,0}; CHECK(ma_pp_pool_set_lender(pool,&L,lend,unlend)==MA_PP_OK);
  uint64_t bor=0; CHECK(ma_pp_pool_borrow(pool,2,&bor)==MA_PP_OK && bor==2);
  r=0; base=0;
  CHECK(ma_pp_region_reserve(pool,2ull*PB,&r,&base)==MA_PP_OK);
  CHECK(ma_pp_region_ensure(r,0,2ull*PB,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_OK && taken==2);
  CHECK(ma_pp_region_retire_begin(r,0,2ull*PB,&mv)==MA_PP_OK && mv==2);
  CHECK(L.returned==0); /* still charged: not yet unlent */
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==2 && ps.borrowed_pages_outstanding==2 && ps.state_pending_retire_pages==2 && ps.state_logically_live_pages==0);
  CHECK(ma_pp_region_retire_complete(r,&rel)==MA_PP_OK && rel==2);
  CHECK(L.returned==2);
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==0 && ps.borrowed_pages_outstanding==0 && ps.state_actually_released_pages==2);
  CHECK(ma_pp_region_destroy(r)==MA_PP_OK);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
  /* keyed release completes a page already pending retire, once */
  pool=mkpool(64,64); CHECK(pool!=0);
  r=0; base=0;
  CHECK(ma_pp_region_reserve(pool,2ull*PB,&r,&base)==MA_PP_OK);
  ma_pp_alloc_token_t tok={0,0};
  CHECK(ma_pp_region_ensure_keyed(r,0,2ull*PB,MA_PP_ENSURE_FOREGROUND,&tok,&taken)==MA_PP_OK && taken==2);
  CHECK(ma_pp_region_retire_begin(r,0,PB,&mv)==MA_PP_OK && mv==1);
  CHECK(ma_pp_region_decommit_keyed(r,tok,&ret)==MA_PP_OK && ret==2);
  CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.state_actually_released_pages==2 && rs.state_pending_retire_pages==0 && rs.state_permission_enabled_pages==0);
  ret=999; CHECK(ma_pp_region_decommit_keyed(r,tok,&ret)==MA_PP_ERR_STATE && ret==0); /* stale after release */
  /* destroy with a pending page: live+pending released exactly once */
  CHECK(ma_pp_region_ensure(r,0,2ull*PB,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_OK && taken==2);
  CHECK(ma_pp_region_retire_begin(r,0,PB,&mv)==MA_PP_OK && mv==1);
  CHECK(ma_pp_region_destroy(r)==MA_PP_OK);
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==0 && ps.state_pending_retire_pages==0 && ps.state_actually_released_pages==4);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
}
int main(void){
  s1_fault_every_boundary();
  s1b_source_counter_rollback();
  s2_partial_and_lender();
  s3_refund_once();
  s3b_stale_reuse_probe();
  s3c_keyed_mixed_and_borrowed();
  s4_interleavings();
  s5_model(0x5eed1ull,4000);
  s5_model(0x5eed2ull,4000);
  s5_model(0x5eed3ull,4000);
  s6_state_split();
  printf("checks=%d failures=%d gaps=%d\n",checks,failures,gaps);
  return (failures||gaps)?1:0;
}
