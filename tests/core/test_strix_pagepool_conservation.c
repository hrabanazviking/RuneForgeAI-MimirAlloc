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
 * STRIX-C3 adds: (viii) low-cardinality cached snapshots (S7: exact at
 *       quiescence, never above authoritative counters in a growth-only
 *       mid-flight window, constant field count across region counts,
 *       and admission NEVER reads the snapshot -- a stale snapshot
 *       claiming a free budget does not get a page granted);
 *       (ix) reclaimability + trim latency tracked separately (S8:
 *       credit only after release acknowledgement, never for pending
 *       retire or live pages; trim ops bucketed, sum == ops);
 *       (x) bounded background first-touch (S9: exactly the chunk
 *       budget per tick, deadline expiry and stale generation stop
 *       future ticks and touch nothing).
 * STRIX-C4 adds: (xi) the explicit async fence interface (S10:
 *       fence-pending pages stay fully charged with zero reclaim
 *       credit until completion; completion releases exactly once
 *       through the shared release transition and only then does
 *       reclaim credit appear; double completion changes nothing;
 *       stale-generation completion is refused and the live
 *       allocation is untouched; cancellation is NOT a release;
 *       many fences completing out of order conserve exactly).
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

static void s7_snapshot(void){
  /* STRIX-C3 (viii): cached low-cardinality snapshot. */
  ma_page_pool_t pool=mkpool(64,64); CHECK(pool!=0);
  ma_pp_region_t r=0; void*base=0;
  CHECK(ma_pp_region_reserve(pool,4ull*PB,&r,&base)==MA_PP_OK);
  ma_pp_snapshot_t sn; ma_pp_pool_stats_t ps;
  /* before any refresh: honest empty observation, approximate label on */
  CHECK(ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK && (sn.flags&MA_PP_SNAPSHOT_FLAG_APPROXIMATE) && sn.field_count==MA_PP_SNAPSHOT_FIELD_COUNT && sn.taken_pages==0 && sn.source_sequence==0);
  uint64_t taken=0;
  CHECK(ma_pp_region_ensure(r,0,2ull*PB,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_OK && taken==2);
  /* no refresh yet: the cached snapshot does NOT follow live state */
  CHECK(ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK && sn.taken_pages==0);
  CHECK(ma_pp_pool_snapshot_refresh(pool)==MA_PP_OK);
  CHECK(ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK);
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK);
  /* exact at quiescence: every snapshot field equals the authoritative counter */
  CHECK(sn.taken_pages==ps.taken_pages && sn.promised_bytes==ps.promised_bytes && sn.cap_bytes==ps.cap_bytes && sn.region_count==ps.region_count);
  CHECK(sn.state_virtual_reserved_pages==ps.state_virtual_reserved_pages && sn.state_permission_enabled_pages==ps.state_permission_enabled_pages && sn.state_logically_live_pages==ps.state_logically_live_pages && sn.state_pending_retire_pages==ps.state_pending_retire_pages && sn.state_actually_released_pages==ps.state_actually_released_pages && sn.state_first_touched_pages==ps.state_first_touched_pages);
  CHECK(sn.source_sequence==ps.sequence && sn.reclaimable_pages==0);
  /* growth-only mid-flight: the stale snapshot never exceeds the authoritative counters */
  CHECK(ma_pp_region_ensure(r,2ull*PB,2ull*PB,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_OK && taken==2);
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==4);
  CHECK(ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK && sn.taken_pages==2 && sn.taken_pages<=ps.taken_pages && sn.state_logically_live_pages<=ps.state_logically_live_pages);
  CHECK(ma_pp_pool_snapshot_refresh(pool)==MA_PP_OK);
  CHECK(ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK && sn.taken_pages==4);
  CHECK(ma_pp_region_destroy(r)==MA_PP_OK);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
  /* cardinality constant across region counts: same struct, same field count */
  ma_page_pool_t p1=mkpool(256,256); CHECK(p1!=0);
  ma_page_pool_t p8=mkpool(256,256); CHECK(p8!=0);
  ma_pp_region_t rr=0; void*bb=0;
  CHECK(ma_pp_region_reserve(p1,PB,&rr,&bb)==MA_PP_OK);
  ma_pp_region_t rs8[8];
  for(int i=0;i<8;i++){ rs8[i]=0; void*b8=0; CHECK(ma_pp_region_reserve(p8,PB,&rs8[i],&b8)==MA_PP_OK); }
  ma_pp_snapshot_t s1,s8;
  CHECK(ma_pp_pool_snapshot_refresh(p1)==MA_PP_OK && ma_pp_pool_snapshot_refresh(p8)==MA_PP_OK);
  CHECK(ma_pp_pool_snapshot(p1,&s1)==MA_PP_OK && ma_pp_pool_snapshot(p8,&s8)==MA_PP_OK);
  CHECK(s1.field_count==s8.field_count && s1.field_count==MA_PP_SNAPSHOT_FIELD_COUNT && sizeof(s1)==sizeof(s8));
  CHECK(s1.region_count==1 && s8.region_count==8); /* the count is data; the SHAPE never grows */
  CHECK(ma_pp_region_destroy(rr)==MA_PP_OK);
  for(int i=0;i<8;i++) CHECK(ma_pp_region_destroy(rs8[i])==MA_PP_OK);
  CHECK(ma_pp_pool_destroy(p1)==MA_PP_OK && ma_pp_pool_destroy(p8)==MA_PP_OK);
  /* admission NEVER reads the snapshot: stale snapshot claims a free
   * budget and zero promised; authoritative counters still refuse. */
  pool=mkpool(4,2); CHECK(pool!=0); /* cap 4 pages, page budget 2 */
  CHECK(ma_pp_pool_snapshot_refresh(pool)==MA_PP_OK);
  CHECK(ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK && sn.taken_pages==0 && sn.promised_bytes==0);
  r=0; base=0;
  CHECK(ma_pp_region_reserve(pool,4ull*PB,&r,&base)==MA_PP_OK); /* promised now 4 pages; snapshot still says 0 */
  ma_pp_region_t rx=0; void*bx=0;
  CHECK(ma_pp_region_reserve(pool,PB,&rx,&bx)==MA_PP_ERR_OVER_CAP); /* cap enforced from authoritative promised, not the snapshot */
  CHECK(ma_pp_region_ensure(r,0,2ull*PB,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_OK && taken==2);
  CHECK(ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK && sn.taken_pages==0); /* still stale */
  CHECK(ma_pp_region_ensure(r,2ull*PB,PB,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_ERR_NO_PAGE && taken==0); /* budget enforced authoritatively */
  CHECK(ma_pp_region_destroy(r)==MA_PP_OK);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
}
static void s8_reclaim_trim(void){
  /* STRIX-C3 (ix): reclaim credit only after acknowledgement; trim
   * latency tracked separately from bytes. */
  ma_page_pool_t pool=mkpool(64,64); CHECK(pool!=0);
  ma_pp_region_t r=0; void*base=0;
  CHECK(ma_pp_region_reserve(pool,4ull*PB,&r,&base)==MA_PP_OK);
  uint64_t taken=0,mv=0,rel=0,ret=0;
  CHECK(ma_pp_region_ensure(r,0,4ull*PB,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_OK && taken==4);
  ma_pp_snapshot_t sn;
  CHECK(ma_pp_pool_snapshot_refresh(pool)==MA_PP_OK && ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK);
  CHECK(sn.reclaimable_pages==0 && sn.reclaimable_bytes==0 && sn.reclaim_acked_total_pages==0 && sn.trim_ops==0); /* live pages: no credit */
  /* pending retire earns NO credit (still charged, C2 rule) */
  CHECK(ma_pp_region_retire_begin(r,0,2ull*PB,&mv)==MA_PP_OK && mv==2);
  CHECK(ma_pp_pool_snapshot_refresh(pool)==MA_PP_OK && ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK);
  CHECK(sn.state_pending_retire_pages==2 && sn.reclaimable_pages==0 && sn.reclaim_acked_total_pages==0);
  /* acknowledgement = release completion: credit appears exactly now */
  CHECK(ma_pp_region_retire_complete(r,&rel)==MA_PP_OK && rel==2);
  CHECK(ma_pp_pool_snapshot_refresh(pool)==MA_PP_OK && ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK);
  CHECK(sn.reclaimable_pages==2 && sn.reclaimable_bytes==2*PB && sn.reclaim_acked_total_pages==2);
  CHECK(sn.trim_ops==1 && sn.trim_pages_total==2);
  uint64_t bsum=0; for(int i=0;i<MA_PP_TRIM_BUCKETS;i++) bsum+=sn.trim_latency_bucket[i];
  CHECK(bsum==sn.trim_ops); /* every trim op lands in exactly one fixed bucket */
  /* reuse consumes reclaimable credit (created-page commits) */
  ma_pp_region_t r2=0; void*b2=0;
  CHECK(ma_pp_region_reserve(pool,2ull*PB,&r2,&b2)==MA_PP_OK);
  CHECK(ma_pp_region_ensure(r2,0,2ull*PB,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_OK && taken==2);
  CHECK(ma_pp_pool_snapshot_refresh(pool)==MA_PP_OK && ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK);
  CHECK(sn.reclaimable_pages==0 && sn.reclaim_acked_total_pages==2); /* acked is cumulative; current credit was consumed */
  /* decommit is also an acknowledging trim op */
  CHECK(ma_pp_region_decommit(r2,0,PB,&ret)==MA_PP_OK && ret==1);
  CHECK(ma_pp_pool_snapshot_refresh(pool)==MA_PP_OK && ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK);
  CHECK(sn.reclaimable_pages==1 && sn.reclaim_acked_total_pages==3 && sn.trim_ops==2 && sn.trim_pages_total==3);
  /* keyed release acknowledges too */
  ma_pp_alloc_token_t tok={0,0};
  CHECK(ma_pp_region_ensure_keyed(r,0,PB,MA_PP_ENSURE_FOREGROUND,&tok,&taken)==MA_PP_OK && taken==1); /* re-commit of r page 0 (released above) */
  CHECK(ma_pp_pool_snapshot_refresh(pool)==MA_PP_OK && ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK && sn.reclaimable_pages==0); /* the keyed commit consumed the credit */
  CHECK(ma_pp_region_decommit_keyed(r,tok,&ret)==MA_PP_OK && ret==1);
  CHECK(ma_pp_pool_snapshot_refresh(pool)==MA_PP_OK && ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK);
  CHECK(sn.reclaimable_pages==1 && sn.reclaim_acked_total_pages==4 && sn.trim_ops==3 && sn.trim_pages_total==4);
  bsum=0; for(int i=0;i<MA_PP_TRIM_BUCKETS;i++) bsum+=sn.trim_latency_bucket[i];
  CHECK(bsum==sn.trim_ops);
  CHECK(ma_pp_region_destroy(r)==MA_PP_OK);
  CHECK(ma_pp_region_destroy(r2)==MA_PP_OK);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
}
static void s9_bg_touch(void){
  /* STRIX-C3 (x): bounded background first-touch under a
   * generation-tagged grant with a deadline. */
  ma_page_pool_t pool=mkpool(64,64); CHECK(pool!=0);
  ma_pp_region_t r=0; void*base=0;
  CHECK(ma_pp_region_reserve(pool,6ull*PB,&r,&base)==MA_PP_OK);
  uint64_t taken=0,tch=999,ret=0;
  ma_pp_alloc_token_t tok={0,0};
  CHECK(ma_pp_region_ensure_keyed(r,0,6ull*PB,MA_PP_ENSURE_FOREGROUND,&tok,&taken)==MA_PP_OK && taken==6);
  ma_pp_region_stats_t rs;
  CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.state_first_touched_pages==0 && rs.state_resident_estimate_pages==0);
  ma_pp_bg_touch_grant_t g={0,0,0,0};
  CHECK(ma_pp_bg_touch_grant_issue(pool,r,tok,2,1000,&g)==MA_PP_OK && g.allocation_id==tok.allocation_id && g.generation==tok.generation && g.chunk_budget_pages==2 && g.deadline_ns==1000);
  /* exactly the chunk budget per tick; the resident estimate moves honestly */
  CHECK(ma_pp_bg_touch_tick(pool,&g,100,&tch)==MA_PP_OK && tch==2);
  CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.state_first_touched_pages==2 && rs.state_resident_estimate_pages==2);
  CHECK(ma_pp_bg_touch_tick(pool,&g,200,&tch)==MA_PP_OK && tch==2);
  CHECK(ma_pp_bg_touch_tick(pool,&g,300,&tch)==MA_PP_OK && tch==2);
  CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.state_first_touched_pages==6 && rs.state_resident_estimate_pages==6);
  /* grant complete: future ticks refuse and touch nothing */
  CHECK(ma_pp_bg_touch_tick(pool,&g,400,&tch)==MA_PP_ERR_STATE && tch==0);
  /* a forged grant copy cannot widen the stored budget */
  ma_pp_alloc_token_t tok2={0,0};
  CHECK(ma_pp_region_ensure_keyed(r,0,6ull*PB,MA_PP_ENSURE_FOREGROUND,&tok2,&taken)==MA_PP_OK && taken==0); /* nothing new: no token */
  CHECK(ma_pp_region_decommit(r,0,6ull*PB,&ret)==MA_PP_OK && ret==6);
  CHECK(ma_pp_region_ensure_keyed(r,0,4ull*PB,MA_PP_ENSURE_FOREGROUND,&tok2,&taken)==MA_PP_OK && taken==4);
  ma_pp_bg_touch_grant_t g2={0,0,0,0};
  CHECK(ma_pp_bg_touch_grant_issue(pool,r,tok2,1,1000,&g2)==MA_PP_OK);
  ma_pp_bg_touch_grant_t forged=g2; forged.chunk_budget_pages=99; forged.deadline_ns=999999;
  CHECK(ma_pp_bg_touch_tick(pool,&forged,100,&tch)==MA_PP_OK && tch==1); /* stored budget 1 governs, not the copy's 99 */
  /* deadline expiry stops future work, even for a later early clock */
  CHECK(ma_pp_bg_touch_tick(pool,&g2,1500,&tch)==MA_PP_ERR_STATE && tch==0);
  CHECK(ma_pp_bg_touch_tick(pool,&g2,200,&tch)==MA_PP_ERR_STATE && tch==0);
  CHECK(ma_pp_region_stats(r,&rs)==MA_PP_OK && rs.state_first_touched_pages==1);
  /* stale generation touches nothing: release, reuse, tick the old grant */
  ma_pp_region_t r3=0; void*b3=0;
  CHECK(ma_pp_region_reserve(pool,3ull*PB,&r3,&b3)==MA_PP_OK);
  ma_pp_alloc_token_t tokA={0,0},tokB={0,0};
  CHECK(ma_pp_region_ensure_keyed(r3,0,3ull*PB,MA_PP_ENSURE_FOREGROUND,&tokA,&taken)==MA_PP_OK && taken==3);
  ma_pp_bg_touch_grant_t gA={0,0,0,0};
  CHECK(ma_pp_bg_touch_grant_issue(pool,r3,tokA,3,1000,&gA)==MA_PP_OK);
  CHECK(ma_pp_region_decommit_keyed(r3,tokA,&ret)==MA_PP_OK && ret==3);
  CHECK(ma_pp_region_ensure_keyed(r3,0,3ull*PB,MA_PP_ENSURE_FOREGROUND,&tokB,&taken)==MA_PP_OK && taken==3);
  CHECK(tokB.allocation_id==tokA.allocation_id && tokB.generation!=tokA.generation); /* recycled slot, new generation */
  CHECK(ma_pp_bg_touch_tick(pool,&gA,100,&tch)==MA_PP_ERR_STATE && tch==0); /* stale grant touches nothing */
  CHECK(ma_pp_region_stats(r3,&rs)==MA_PP_OK && rs.state_first_touched_pages==0 && rs.committed_pages==3); /* B untouched and intact */
  /* issuing against a stale token is refused the same way */
  ma_pp_bg_touch_grant_t gx={0,0,0,0};
  CHECK(ma_pp_bg_touch_grant_issue(pool,r3,tokA,1,1000,&gx)==MA_PP_ERR_STATE);
  /* bg totals in the snapshot */
  ma_pp_snapshot_t sn;
  CHECK(ma_pp_pool_snapshot_refresh(pool)==MA_PP_OK && ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK);
  CHECK(sn.bg_grants_issued==3 && sn.bg_pages_touched_total==7 && sn.bg_stops_expired>=1 && sn.bg_stops_stale>=2 && sn.bg_ticks==4);
  CHECK(ma_pp_region_destroy(r)==MA_PP_OK);
  CHECK(ma_pp_region_destroy(r3)==MA_PP_OK);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
}
static void s10_fence(void){
  /* STRIX-C4 (xi): explicit async fence interface. */
  ma_page_pool_t pool=mkpool(64,64); CHECK(pool!=0);
  ma_pp_region_t r=0; void*base=0;
  CHECK(ma_pp_region_reserve(pool,6ull*PB,&r,&base)==MA_PP_OK);
  uint64_t taken=0,mv=999,rel=999,ret=999,un=999;
  CHECK(ma_pp_region_ensure(r,0,6ull*PB,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_OK && taken==6);
  ma_pp_pool_stats_t ps; ma_pp_snapshot_t sn; bool done=true;
  ma_pp_fence_t f0={0,0}, fbad={999,1};
  /* zero / unknown handles are INVALID everywhere */
  CHECK(ma_pp_fence_poll(pool,f0,&done)==MA_PP_ERR_INVALID);
  CHECK(ma_pp_fence_poll(pool,fbad,&done)==MA_PP_ERR_INVALID);
  CHECK(ma_pp_fence_submit(pool,r,f0,0,PB,&mv)==MA_PP_ERR_INVALID && mv==0);
  CHECK(ma_pp_fence_complete(pool,fbad,&rel)==MA_PP_ERR_INVALID && rel==0);
  /* create + submit 3 of 6 pages: pending retire, STILL CHARGED, no credit */
  ma_pp_fence_t f1={0,0};
  CHECK(ma_pp_fence_create(pool,&f1)==MA_PP_OK && f1.fence_id!=0 && f1.generation!=0);
  CHECK(ma_pp_fence_poll(pool,f1,&done)==MA_PP_OK && !done);
  CHECK(ma_pp_fence_submit(pool,r,f1,0,3ull*PB,&mv)==MA_PP_OK && mv==3);
  CHECK(ma_pp_fence_submit(pool,r,f1,0,3ull*PB,&mv)==MA_PP_OK && mv==0); /* re-submit binds nothing twice */
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==6 && ps.state_pending_retire_pages==3 && ps.state_logically_live_pages==3);
  CHECK(ma_pp_pool_snapshot_refresh(pool)==MA_PP_OK && ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK);
  CHECK(sn.fence_pending_pages==3 && sn.fence_pending_retirements==1 && sn.reclaimable_pages==0 && sn.reclaim_acked_total_pages==0 && sn.fence_completed_total==0);
  CHECK(sn.field_count==42 && sn.field_count==MA_PP_SNAPSHOT_FIELD_COUNT); /* C4: fixed shape grew by exactly the 4 fence fields */
  /* no other release path releases a fence-bound page */
  CHECK(ma_pp_region_retire_complete(r,&rel)==MA_PP_OK && rel==0);
  CHECK(ma_pp_region_decommit(r,0,PB,&ret)==MA_PP_OK && ret==0);
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==6 && ps.state_actually_released_pages==0);
  /* a fence that never completes never credits: still true after other churn */
  CHECK(ma_pp_region_decommit(r,5ull*PB,PB,&ret)==MA_PP_OK && ret==1); /* unfenced live page releases normally */
  CHECK(ma_pp_pool_snapshot_refresh(pool)==MA_PP_OK && ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK);
  CHECK(sn.fence_pending_pages==3 && sn.reclaimable_pages==1 && sn.reclaim_acked_total_pages==1); /* only the unfenced page acked */
  /* completion: releases exactly once, credit appears exactly now */
  CHECK(ma_pp_fence_complete(pool,f1,&rel)==MA_PP_OK && rel==3);
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==2 && ps.state_pending_retire_pages==0 && ps.state_actually_released_pages==4);
  CHECK(ma_pp_pool_snapshot_refresh(pool)==MA_PP_OK && ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK);
  CHECK(sn.fence_pending_pages==0 && sn.fence_pending_retirements==0 && sn.fence_completed_total==1 && sn.reclaimable_pages==4 && sn.reclaim_acked_total_pages==4); /* acked 4 (3 fence + 1 decommit), no created-page commit since, so credit == acked */
  CHECK(ma_pp_fence_poll(pool,f1,&done)==MA_PP_OK && done);
  /* double completion: refused, changes nothing */
  uint64_t refused_before=sn.fence_refusals_total;
  CHECK(ma_pp_fence_complete(pool,f1,&rel)==MA_PP_ERR_STATE && rel==0);
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==2 && ps.state_actually_released_pages==4);
  CHECK(ma_pp_pool_snapshot_refresh(pool)==MA_PP_OK && ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK && sn.fence_refusals_total==refused_before+1 && sn.reclaimable_pages==4);
  /* stale generation: recycle the slot, then complete with the OLD handle */
  ma_pp_fence_t f2={0,0};
  CHECK(ma_pp_fence_create(pool,&f2)==MA_PP_OK);
  CHECK(f2.fence_id==f1.fence_id && f2.generation!=f1.generation); /* terminal slot recycled, generation bumped */
  CHECK(ma_pp_fence_submit(pool,r,f2,3ull*PB,PB,&mv)==MA_PP_OK && mv==1); /* page 3 (still live) bound to the new fence */
  CHECK(ma_pp_fence_complete(pool,f1,&rel)==MA_PP_ERR_STATE && rel==0); /* stale handle releases nothing */
  CHECK(ma_pp_fence_poll(pool,f1,&done)==MA_PP_ERR_STATE);
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==2 && ps.state_pending_retire_pages==1); /* live allocation untouched */
  CHECK(ma_pp_fence_complete(pool,f2,&rel)==MA_PP_OK && rel==1);
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==1 && ps.state_actually_released_pages==5);
  CHECK(ma_pp_region_destroy(r)==MA_PP_OK);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
  /* cancel is NOT a release */
  pool=mkpool(64,64); CHECK(pool!=0);
  r=0; base=0;
  CHECK(ma_pp_region_reserve(pool,4ull*PB,&r,&base)==MA_PP_OK);
  CHECK(ma_pp_region_ensure(r,0,4ull*PB,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_OK && taken==4);
  ma_pp_fence_t f3={0,0};
  CHECK(ma_pp_fence_create(pool,&f3)==MA_PP_OK);
  CHECK(ma_pp_fence_submit(pool,r,f3,0,2ull*PB,&mv)==MA_PP_OK && mv==2);
  CHECK(ma_pp_fence_cancel(pool,f3,&un)==MA_PP_OK && un==2);
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==4 && ps.state_pending_retire_pages==2 && ps.state_actually_released_pages==0); /* still charged, still pending */
  CHECK(ma_pp_pool_snapshot_refresh(pool)==MA_PP_OK && ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK && sn.reclaimable_pages==0 && sn.fence_pending_pages==0 && sn.fence_pending_retirements==0);
  CHECK(ma_pp_fence_complete(pool,f3,&rel)==MA_PP_ERR_STATE && rel==0); /* a cancelled fence can never complete */
  CHECK(ma_pp_fence_cancel(pool,f3,&un)==MA_PP_ERR_STATE && un==0); /* double cancel refused too */
  CHECK(ma_pp_region_retire_complete(r,&rel)==MA_PP_OK && rel==2); /* unfenced again: ordinary completion releases at once (no-fence backend behaviour) */
  CHECK(ma_pp_pool_snapshot_refresh(pool)==MA_PP_OK && ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK && sn.reclaimable_pages==2);
  CHECK(ma_pp_region_destroy(r)==MA_PP_OK);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
  /* keyed submit + stale C1 token */
  pool=mkpool(64,64); CHECK(pool!=0);
  r=0; base=0;
  CHECK(ma_pp_region_reserve(pool,3ull*PB,&r,&base)==MA_PP_OK);
  ma_pp_alloc_token_t tokA={0,0},tokB={0,0};
  CHECK(ma_pp_region_ensure_keyed(r,0,3ull*PB,MA_PP_ENSURE_FOREGROUND,&tokA,&taken)==MA_PP_OK && taken==3);
  ma_pp_fence_t f4={0,0};
  CHECK(ma_pp_fence_create(pool,&f4)==MA_PP_OK);
  CHECK(ma_pp_fence_submit_keyed(pool,r,tokA,f4,&mv)==MA_PP_OK && mv==3);
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==3 && ps.state_pending_retire_pages==3);
  CHECK(ma_pp_region_decommit_keyed(r,tokA,&ret)==MA_PP_OK && ret==0); /* keyed release cannot release fence-bound pages */
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==3);
  CHECK(ma_pp_fence_complete(pool,f4,&rel)==MA_PP_OK && rel==3); /* releases through the shared transition; allocation slot retires inside it */
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==0 && ps.state_actually_released_pages==3);
  CHECK(ma_pp_region_ensure_keyed(r,0,3ull*PB,MA_PP_ENSURE_FOREGROUND,&tokB,&taken)==MA_PP_OK && taken==3);
  CHECK(tokB.allocation_id==tokA.allocation_id && tokB.generation!=tokA.generation);
  ma_pp_fence_t f5={0,0};
  CHECK(ma_pp_fence_create(pool,&f5)==MA_PP_OK);
  CHECK(ma_pp_fence_submit_keyed(pool,r,tokA,f5,&mv)==MA_PP_ERR_STATE && mv==0); /* stale token binds nothing */
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==3 && ps.state_pending_retire_pages==0 && ps.state_logically_live_pages==3); /* B untouched */
  CHECK(ma_pp_region_decommit_keyed(r,tokB,&ret)==MA_PP_OK && ret==3);
  CHECK(ma_pp_region_destroy(r)==MA_PP_OK);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
  /* borrowed pages: unlent only at fence completion */
  pool=mkpool(64,1); CHECK(pool!=0); /* page budget 1: the rest must be borrowed */
  Lender L={4,0,0}; CHECK(ma_pp_pool_set_lender(pool,&L,lend,unlend)==MA_PP_OK);
  r=0; base=0;
  CHECK(ma_pp_region_reserve(pool,3ull*PB,&r,&base)==MA_PP_OK);
  CHECK(ma_pp_region_ensure(r,0,3ull*PB,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_OK && taken==3);
  ma_pp_fence_t f6={0,0};
  CHECK(ma_pp_fence_create(pool,&f6)==MA_PP_OK);
  CHECK(ma_pp_fence_submit(pool,r,f6,0,3ull*PB,&mv)==MA_PP_OK && mv==3);
  CHECK(L.returned==0); /* borrowed NOT yet unlent while fence-pending */
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.borrowed_pages_outstanding==3 && ps.taken_pages==3);
  CHECK(ma_pp_fence_complete(pool,f6,&rel)==MA_PP_OK && rel==3);
  CHECK(L.returned==3); /* budget 1 forced all 3 pages to be borrowed; all 3 unlent exactly at completion, none before */
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.borrowed_pages_outstanding==0 && ps.taken_pages==0);
  CHECK(ma_pp_region_destroy(r)==MA_PP_OK);
  CHECK(ma_pp_pool_destroy(pool)==MA_PP_OK);
  /* many fences, out-of-order completion, exact conservation at each step */
  pool=mkpool(64,64); CHECK(pool!=0);
  r=0; base=0;
  CHECK(ma_pp_region_reserve(pool,12ull*PB,&r,&base)==MA_PP_OK);
  CHECK(ma_pp_region_ensure(r,0,12ull*PB,MA_PP_ENSURE_FOREGROUND,&taken)==MA_PP_OK && taken==12);
  ma_pp_fence_t fa={0,0},fb={0,0},fc={0,0};
  CHECK(ma_pp_fence_create(pool,&fa)==MA_PP_OK && ma_pp_fence_create(pool,&fb)==MA_PP_OK && ma_pp_fence_create(pool,&fc)==MA_PP_OK);
  CHECK(ma_pp_fence_submit(pool,r,fa,0,4ull*PB,&mv)==MA_PP_OK && mv==4);
  CHECK(ma_pp_fence_submit(pool,r,fb,4ull*PB,4ull*PB,&mv)==MA_PP_OK && mv==4);
  CHECK(ma_pp_fence_submit(pool,r,fc,8ull*PB,4ull*PB,&mv)==MA_PP_OK && mv==4);
  CHECK(ma_pp_pool_snapshot_refresh(pool)==MA_PP_OK && ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK && sn.fence_pending_pages==12 && sn.fence_pending_retirements==3 && sn.reclaimable_pages==0);
  CHECK(ma_pp_fence_complete(pool,fb,&rel)==MA_PP_OK && rel==4); /* middle fence first */
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==8 && ps.state_pending_retire_pages==8 && ps.state_actually_released_pages==4);
  CHECK(ma_pp_pool_snapshot_refresh(pool)==MA_PP_OK && ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK && sn.fence_pending_pages==8 && sn.fence_pending_retirements==2 && sn.reclaimable_pages==4);
  CHECK(ma_pp_fence_complete(pool,fa,&rel)==MA_PP_OK && rel==4);
  CHECK(ma_pp_fence_complete(pool,fc,&rel)==MA_PP_OK && rel==4);
  CHECK(ma_pp_pool_stats(pool,&ps)==MA_PP_OK && ps.taken_pages==0 && ps.state_pending_retire_pages==0 && ps.state_actually_released_pages==12 && ps.state_logically_live_pages==0);
  CHECK(ma_pp_pool_snapshot_refresh(pool)==MA_PP_OK && ma_pp_pool_snapshot(pool,&sn)==MA_PP_OK && sn.fence_pending_pages==0 && sn.fence_pending_retirements==0 && sn.fence_completed_total==3 && sn.reclaimable_pages==12);
  CHECK(ma_pp_region_destroy(r)==MA_PP_OK);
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
  s7_snapshot();
  s8_reclaim_trim();
  s9_bg_touch();
  s10_fence();
  printf("checks=%d failures=%d gaps=%d\n",checks,failures,gaps);
  return (failures||gaps)?1:0;
}
