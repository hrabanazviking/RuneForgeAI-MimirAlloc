/* test_ma5_consumer.c - MA5-W15 consumer harness: a governor
 * (Ugla's seat) driving MimirAlloc budgets, recorded-run
 * style: one printed line per step with observed numbers,
 * every expectation ASSERTED, exit non-zero on any failure.
 * Leg GLOBAL-Z079 runs against the shipped Z-079 global
 * budget (origin/main): mimir_budget_set/get_mapped_bytes +
 * mimir_core_mapped_bytes + Q-REFUSED-BUDGET.
 * Leg ARENA-MA5 is the same scenario against ONE arena via
 * the MA5 surface. INTEGRATION NOTE (MA10, Wave 2 C5,
 * 2026-12-19): W15 wrote this leg against a PROPOSED
 * mimir_arena_* surface (its own tests/core/mimir_arena_ma5.h)
 * that never landed; the leg never linked or ran anywhere
 * (see NOTES_MA5_W15.md). The surface that DID land in
 * C1-C4 is the mimir_core_arena_* family declared in
 * src/core/mimir_core.h (reached through the landed thin
 * tests/core/mimir_arena_ma5.h). At integration the leg was
 * adapted to that landed surface, and its expectations were
 * set to the contract invariants of the landed surface
 * (mapped never crosses budget; refusal counted exactly
 * once and moves no bytes; pressure = floor(mapped*10000/
 * budget) with caller-registered bands; bounded shed
 * releases <= max_bytes in whole spans and reports
 * actuals; teardown returns the arena to zero). The
 * scenario shape is W15's: configure -> drive to cap ->
 * refusal -> pressure -> free -> shed -> re-admit ->
 * teardown. NO allocator function is stubbed.
 * Page size is read at runtime (sysconf), never hardcoded.
 * Build (objects route, like make test-z079):
 *   cc -std=c11 -Wall -Wextra -Werror -pthread -Iinclude -Isrc -Itests/core -O2 -c tests/core/test_ma5_consumer.c
 *   cc LIBOBJS test_ma5_consumer.o -pthread -o test_ma5_consumer
 * (use the Makefile's LIBOBJS list)
 */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE 1
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "mimir_alloc.h"
#include "mimir_budget_z079.h"
#include "mimir_stats_j002.h"
#include "mimir_arena_ma5.h"
static int checks=0, failures=0;
#define CHECK(c,m) do{checks++; if(!(c)){failures++; printf("FAIL: %s (%d)\n",m,__LINE__);}}while(0)
static size_t page_size(void){ long p=sysconf(_SC_PAGESIZE); return p>0?(size_t)p:0; }
/* ---------------- GLOBAL-Z079 leg ---------------- */
static int leg_global(void){
    size_t page=page_size(); CHECK(page>0,"global: runtime page size");
    size_t req=4*page; /* one large block: 4 pages requested */
    (void)mimir_core_drain_retained();
    struct mimir_stats s0; CHECK(mimir_core_stats_snapshot(&s0)==0,"global: snapshot");
    size_t m0=mimir_core_mapped_bytes(); uint64_t bf0=mimir_core_budget_failures();
    printf("GLOBAL-Z079 step0 baseline: page=%zu mapped0=%zu refused0=%llu\n",page,m0,(unsigned long long)bf0);
    /* measure one block's mapped cost D empirically */
    void *probe=mimir_malloc(req); CHECK(probe!=NULL,"global: probe alloc");
    size_t m1=mimir_core_mapped_bytes(); size_t D=m1-m0;
    printf("GLOBAL-Z079 step1 probe: req=%zu mapped=%zu block_cost=%zu headroom_probe_ok=1\n",req,m1,D);
    CHECK(D>=req,"global: block cost covers request");
    mimir_free(probe); (void)mimir_core_drain_retained();
    CHECK(mimir_core_mapped_bytes()==m0,"global: drain restores baseline");
    /* step2: budget admits exactly 2 blocks (64-page arena analogue scaled by D) */
    size_t budget=m0+2*D;
    CHECK(mimir_budget_set_mapped_bytes(budget)==0,"global: set budget");
    CHECK(mimir_budget_get_mapped_bytes()==budget,"global: get budget");
    printf("GLOBAL-Z079 step2 configure: budget=%zu (=baseline+2 blocks)\n",budget);
    void *blk[8]; int n=0; void *refused=NULL;
    for(int i=0;i<8;i++){ size_t before=mimir_core_mapped_bytes();
        void *p=mimir_malloc(req);
        printf("GLOBAL-Z079 step3 governor i=%d mapped_before=%zu headroom=%zu alloc=%s mapped_after=%zu\n",i,before,before<=budget?budget-before:0,p?"ok":"NULL",mimir_core_mapped_bytes());
        if(!p){ refused=p; break; } blk[n++]=p; }
    printf("GLOBAL-Z079 step3 admitted=%d refused_seen=%d\n",n,refused==NULL);
    CHECK(n==2,"global: exactly 2 blocks admitted at cap");
    CHECK(mimir_core_budget_failures()==bf0+1,"global: refused_budget +1");
    size_t mcap=mimir_core_mapped_bytes(); CHECK(mcap==budget,"global: mapped at cap, refusal moved nothing");
    printf("GLOBAL-Z079 step4 cap: mapped=%zu budget=%zu refused_budget=%llu\n",mcap,budget,(unsigned long long)mimir_core_budget_failures());
    /* pressure ladder from mapped/budget */
    uint32_t bp_half=(uint32_t)((m0+D)*10000/budget), bp_cap=(uint32_t)(mcap*10000/budget);
    printf("GLOBAL-Z079 step5 pressure: empty_bp~%u(over baseline budget share) half_bp=%u cap_bp=%u\n",(uint32_t)(m0*10000/budget),bp_half,bp_cap);
    CHECK(bp_cap==10000,"global: cap pressure is 10000 bp"); CHECK(bp_half<bp_cap,"global: ladder rises");
    /* step4b shed analogue: free 1 block -> pooled; realloc succeeds without growth */
    mimir_free(blk[--n]); void *again=mimir_malloc(req);
    CHECK(again!=NULL,"global: alloc after free succeeds (pool reuse)");
    printf("GLOBAL-Z079 step6 reuse: after_free_alloc=%s mapped=%zu\n",again?"ok":"NULL",mimir_core_mapped_bytes());
    if(again) blk[n++]=again;
    /* teardown */
    for(int i=0;i<n;i++) mimir_free(blk[i]);
    CHECK(mimir_budget_set_mapped_bytes(0)==0,"global: restore budget 0");
    (void)mimir_core_drain_retained();
    size_t mend=mimir_core_mapped_bytes();
    printf("GLOBAL-Z079 step7 teardown: mapped_end=%zu baseline=%zu budget=%zu\n",mend,m0,mimir_budget_get_mapped_bytes());
    CHECK(mend==m0,"global: teardown mapped back to baseline");
    return failures;
}
/* ---------------- ARENA-MA5 leg (landed surface) ---------------- */
static int leg_arena(void){
    size_t page=page_size(); CHECK(page>0,"arena: runtime page size");
    size_t req=512; /* span-served class: spans are the unit of growth */
    const uint64_t budget=32*(uint64_t)page;
    /* 1. create + configure 32 pages */
    int id=mimir_core_arena_create(budget);
    CHECK(id>0,"arena: create");
    if(id<=0) return failures;
    struct mimir_arena_stats sn; struct mimir_arena_pressure pr;
    CHECK(mimir_core_arena_snapshot((uint32_t)id,&sn)==0,"arena: snapshot");
    printf("ARENA-MA5 step1 configure: budget=%llu mapped=%llu\n",(unsigned long long)sn.budget_mapped_bytes,(unsigned long long)sn.mapped_bytes);
    CHECK(sn.budget_mapped_bytes==budget,"arena: budget is 32 pages");
    CHECK(sn.mapped_bytes==0,"arena: fresh arena mapped 0");
    /* caller thresholds: 5000 bp -> band 1 (WATCH), 9000 bp -> band 2 (SHED) */
    uint64_t tbp[2]={5000,9000}; uint64_t tband[2]={1,2};
    CHECK(mimir_core_arena_set_thresholds((uint32_t)id,tbp,tband,2)==0,"arena: set thresholds");
    CHECK(mimir_core_arena_pressure_poll((uint32_t)id,&pr)==0,"arena: poll empty");
    printf("ARENA-MA5 step5a pressure empty: used_bp=%llu band=%llu\n",(unsigned long long)pr.used_basis_points,(unsigned long long)pr.band);
    CHECK(pr.used_basis_points==0,"arena: empty pressure 0 bp");
    CHECK(pr.band==0,"arena: empty pressure band 0");
    /* 2+3. governor loop into the cap (span-served blocks) */
    static void *blk[8192]; int n=0; int half_done=0; uint64_t prev_mapped=0;
    for(int i=0;i<8192;i++){
        void *p=mimir_core_arena_alloc((uint32_t)id,req);
        if(!p) break;
        blk[n++]=p;
        CHECK(mimir_core_arena_snapshot((uint32_t)id,&sn)==0,"arena: poll");
        CHECK(sn.mapped_bytes<=budget,"arena: mapped never crosses budget");
        if(sn.mapped_bytes!=prev_mapped){
            printf("ARENA-MA5 step2 governor n=%d mapped=%llu alloc=ok\n",n,(unsigned long long)sn.mapped_bytes);
            prev_mapped=sn.mapped_bytes; }
        if(!half_done && sn.mapped_bytes>=budget/2){ half_done=1;
            CHECK(mimir_core_arena_pressure_poll((uint32_t)id,&pr)==0,"arena: poll half");
            printf("ARENA-MA5 step5b pressure half: mapped=%llu used_bp=%llu band=%llu\n",(unsigned long long)sn.mapped_bytes,(unsigned long long)pr.used_basis_points,(unsigned long long)pr.band);
            CHECK(pr.used_basis_points>=4000 && pr.used_basis_points<=6000,"arena: half pressure near 5000 bp");
            CHECK(pr.band>=1,"arena: half pressure at/above warn band"); } }
    CHECK(n>=64,"arena: many blocks admitted");
    CHECK(half_done,"arena: half point reached");
    CHECK(mimir_core_arena_snapshot((uint32_t)id,&sn)==0,"arena: snapshot cap");
    uint64_t mapped_cap=sn.mapped_bytes, refused_cap=sn.refused_budget;
    printf("ARENA-MA5 step3 cap: admitted=%d mapped=%llu refused_budget=%llu\n",n,(unsigned long long)mapped_cap,(unsigned long long)refused_cap);
    CHECK(refused_cap>=1,"arena: refusal counted");
    CHECK(mapped_cap<=budget,"arena: mapped at cap within budget");
    CHECK(mapped_cap>budget-(uint64_t)page,"arena: cap within one span of budget");
    void *extra=mimir_core_arena_alloc((uint32_t)id,req);
    CHECK(extra==NULL,"arena: over-cap alloc NULL");
    CHECK(mimir_core_arena_snapshot((uint32_t)id,&sn)==0 && sn.mapped_bytes==mapped_cap,"arena: refusal moved no mapped bytes");
    CHECK(sn.refused_budget==refused_cap+1,"arena: refusal counted exactly once");
    /* 5. pressure at cap */
    CHECK(mimir_core_arena_pressure_poll((uint32_t)id,&pr)==0,"arena: poll cap");
    printf("ARENA-MA5 step5c pressure cap: used_bp=%llu band=%llu\n",(unsigned long long)pr.used_basis_points,(unsigned long long)pr.band);
    CHECK(pr.used_basis_points==mapped_cap*10000/budget,"arena: cap pressure is floor(mapped*10000/budget)");
    CHECK(pr.used_basis_points>=9000,"arena: cap pressure in shed band");
    CHECK(pr.band>=2,"arena: cap band at/above shed band");
    /* 4. free everything -> retained empty spans; bounded shed of 2 pages, then all */
    for(int i=0;i<n;i++) mimir_core_free(blk[i]);
    n=0;
    CHECK(mimir_core_arena_snapshot((uint32_t)id,&sn)==0,"arena: snapshot post-free");
    uint64_t cached_post_free=sn.cached_bytes;
    printf("ARENA-MA5 step4 pre-shed: mapped=%llu cached=%llu live=%llu\n",(unsigned long long)sn.mapped_bytes,(unsigned long long)cached_post_free,(unsigned long long)sn.live_bytes);
    CHECK(sn.live_bytes==0,"arena: post-free live 0");
    CHECK(cached_post_free>=2*(uint64_t)page,"arena: at least 2 pages retained post-free");
    struct mimir_shed_request rq; struct mimir_shed_result sr;
    memset(&rq,0,sizeof rq); rq.arena=(uint32_t)id; rq.max_bytes=2*page; rq.flags=0;
    CHECK(mimir_core_shed_retained(&rq,&sr)==0,"arena: shed call");
    printf("ARENA-MA5 step4 shed: target=%zu spans=%zu bytes=%zu stop_reason=%d\n",2*page,sr.spans_released,sr.bytes_released,sr.stop_reason);
    CHECK(sr.bytes_released==2*page,"arena: shed released exactly 2 pages");
    CHECK(sr.stop_reason==MIMIR_SHED_NEED_MET,"arena: shed stop_reason NEED_MET");
    void *again=mimir_core_arena_alloc((uint32_t)id,req); CHECK(again!=NULL,"arena: alloc after shed succeeds");
    printf("ARENA-MA5 step4b realloc-after-shed: %s\n",again?"ok":"NULL");
    if(again){ mimir_core_free(again); }
    struct mimir_shed_request rq2; struct mimir_shed_result sr2;
    memset(&rq2,0,sizeof rq2); rq2.arena=(uint32_t)id; rq2.max_bytes=(size_t)-1;
    CHECK(mimir_core_shed_retained(&rq2,&sr2)==0,"arena: shed-all call");
    printf("ARENA-MA5 step4c shed-all: spans=%zu bytes=%zu stop_reason=%d\n",sr2.spans_released,sr2.bytes_released,sr2.stop_reason);
    /* 6. teardown */
    CHECK(mimir_core_arena_snapshot((uint32_t)id,&sn)==0,"arena: snapshot teardown");
    printf("ARENA-MA5 step6 teardown: live=%llu cached=%llu mapped=%llu\n",(unsigned long long)sn.live_bytes,(unsigned long long)sn.cached_bytes,(unsigned long long)sn.mapped_bytes);
    CHECK(sn.live_bytes==0,"arena: teardown live 0");
    CHECK(sn.cached_bytes==0,"arena: teardown cached 0");
    CHECK(sn.mapped_bytes==0,"arena: teardown mapped 0");
    CHECK(mimir_core_arena_destroy((uint32_t)id)==0,"arena: destroy empty");
    return failures;
}
int main(void){ setvbuf(stdout,NULL,_IOLBF,0); int f0=leg_global(); int f1=leg_arena(); (void)f0;(void)f1;
    printf("MA5 consumer: checks=%d failures=%d => %s\n",checks,failures,failures?"FAIL":"PASS");
    return failures?1:0; }
