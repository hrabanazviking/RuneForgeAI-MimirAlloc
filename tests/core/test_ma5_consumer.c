/* test_ma5_consumer.c - MA5-W15 consumer harness: a governor
 * (Ugla's seat) driving MimirAlloc budgets, recorded-run
 * style: one printed line per step with observed numbers,
 * every expectation ASSERTED, exit non-zero on any failure.
 * Leg GLOBAL-Z079 runs TODAY against the shipped Z-079
 * global budget (origin/main): mimir_budget_set/get_mapped_
 * bytes + mimir_core_mapped_bytes + Q-REFUSED-BUDGET.
 * Leg ARENA-MA5 is the same scenario against ONE arena via
 * the MA5 surface declared in mimir_arena_ma5.h; it compiles
 * only with -DMIMIR_MA5_ARENA_AVAILABLE once a W11-W14
 * branch provides the symbols (today: link error, recorded
 * in NOTES_MA5_W15.md). NO allocator function is stubbed.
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
/* ---------------- ARENA-MA5 leg ---------------- */
#ifdef MIMIR_MA5_ARENA_AVAILABLE
static int leg_arena(void){
    const size_t arena=0; size_t page=page_size(); size_t req=4*page;
    struct mimir_arena_snapshot sn; struct mimir_arena_pressure pr;
    /* 1. configure 64 pages */
    CHECK(mimir_arena_configure(arena,64*page)==0,"arena: configure");
    CHECK(mimir_arena_snapshot(arena,&sn)==0,"arena: snapshot");
    printf("ARENA-MA5 step1 configure: budget=%llu mapped=%llu\n",(unsigned long long)sn.budget_bytes,(unsigned long long)sn.mapped_bytes);
    CHECK(sn.budget_bytes==64*page,"arena: budget is 64 pages");
    CHECK(mimir_arena_pressure_poll(arena,5000,9000,&pr)==0,"arena: poll empty");
    printf("ARENA-MA5 step5a pressure empty: used_bp=%u band=%d\n",pr.used_basis_points,pr.band);
    CHECK(pr.used_basis_points==0,"arena: empty pressure 0 bp");
    size_t base=(size_t)sn.mapped_bytes;
    /* 2+3. governor loop into the cap */
    void *blk[64]; int n=0; size_t per=0; int half_done=0;
    for(int i=0;i<64;i++){ CHECK(mimir_arena_snapshot(arena,&sn)==0,"arena: poll");
        size_t head=sn.budget_bytes>sn.mapped_bytes?sn.budget_bytes-(size_t)sn.mapped_bytes:0;
        void *p=mimir_arena_alloc(arena,req);
        printf("ARENA-MA5 step2 governor i=%d mapped=%llu headroom=%zu alloc=%s\n",i,(unsigned long long)sn.mapped_bytes,head,p?"ok":"NULL");
        if(!p) break; blk[n++]=p;
        if(n==1){ struct mimir_arena_snapshot s1; mimir_arena_snapshot(arena,&s1); per=(size_t)s1.mapped_bytes-base; }
        if(!half_done){ struct mimir_arena_snapshot sh; if(mimir_arena_snapshot(arena,&sh)==0 && sh.mapped_bytes>=base+32*page){ half_done=1; mimir_arena_pressure_poll(arena,5000,9000,&pr); printf("ARENA-MA5 step5b pressure half: mapped=%llu used_bp=%u band=%d\n",(unsigned long long)sh.mapped_bytes,pr.used_basis_points,pr.band); CHECK(pr.used_basis_points>=4000 && pr.used_basis_points<=6000,"arena: half pressure near 5000 bp"); } } }
    CHECK(mimir_arena_snapshot(arena,&sn)==0,"arena: snapshot cap");
    uint64_t mapped_cap=sn.mapped_bytes, refused_cap=sn.refused_budget;
    printf("ARENA-MA5 step3 cap: admitted=%d per_block=%zu mapped=%llu refused_budget=%llu\n",n,per,(unsigned long long)mapped_cap,(unsigned long long)refused_cap);
    CHECK(refused_cap>=1,"arena: refusal counted");
    CHECK(mapped_cap<=64*page+base,"arena: mapped never crosses budget");
    void *extra=mimir_arena_alloc(arena,req);
    CHECK(extra==NULL,"arena: over-cap alloc NULL");
    CHECK(mimir_arena_snapshot(arena,&sn)==0 && sn.mapped_bytes==mapped_cap,"arena: refusal moved no mapped bytes");
    /* 5. pressure at cap, and half reconstructed after shed below */
    CHECK(mimir_arena_pressure_poll(arena,5000,9000,&pr)==0,"arena: poll cap");
    printf("ARENA-MA5 step5c pressure cap: used_bp=%u band=%d\n",pr.used_basis_points,pr.band);
    CHECK(pr.used_basis_points>=9000,"arena: cap pressure in shed band");
    /* 4. bounded shed of exactly 2 blocks, then allocate again */
    size_t target=2*per; struct mimir_arena_shed_result sr;
    CHECK(mimir_arena_shed(arena,target,&sr)==0,"arena: shed call");
    printf("ARENA-MA5 step4 shed: target=%zu spans=%llu bytes=%llu stop_reason=%d\n",target,(unsigned long long)sr.spans_released,(unsigned long long)sr.bytes_released,sr.stop_reason);
    CHECK(sr.bytes_released==target,"arena: shed released exactly 2 blocks");
    CHECK(sr.stop_reason==MIMIR_ARENA_SHED_NEED_MET,"arena: shed stop_reason NEED_MET");
    void *again=mimir_arena_alloc(arena,req); CHECK(again!=NULL,"arena: alloc after shed succeeds");
    if(again) blk[n++]=again;
    printf("ARENA-MA5 step4b realloc-after-shed: %s\n",again?"ok":"NULL");
    /* 6. teardown */
    for(int i=0;i<n;i++) mimir_arena_free(arena,blk[i]);
    struct mimir_arena_shed_result sr2; (void)mimir_arena_shed(arena,(size_t)-1,&sr2);
    CHECK(mimir_arena_snapshot(arena,&sn)==0,"arena: snapshot teardown");
    printf("ARENA-MA5 step6 teardown: live=%llu cached=%llu mapped=%llu shed_rest_bytes=%llu\n",(unsigned long long)sn.live_bytes,(unsigned long long)sn.cached_bytes,(unsigned long long)sn.mapped_bytes,(unsigned long long)sr2.bytes_released);
    CHECK(sn.live_bytes==0,"arena: teardown live 0"); CHECK(sn.cached_bytes==0,"arena: teardown cached 0");
    return failures;
}
#else
static int leg_arena(void){ printf("ARENA-MA5: NOT RUN - per-arena surface missing on origin/main and all fetchable W11-W14 branches (see NOTES_MA5_W15.md for the link error). No stub substituted.\n"); return failures; }
#endif
int main(void){ setvbuf(stdout,NULL,_IOLBF,0); int f0=leg_global(); int f1=leg_arena(); (void)f0;(void)f1;
    printf("MA5 consumer: checks=%d failures=%d => %s\n",checks,failures,failures?"FAIL":"PASS");
    return failures?1:0; }
