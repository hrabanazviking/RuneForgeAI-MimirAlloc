/* bench_ma8.c - MA8-S3 harness core driver. Methodology v1 (W3), design W7.
 * One binary, CLI backend select; timing CLOCK_MONOTONIC_RAW per op;
 * streaming histogram + exact worst-case; frag sampler (internal stats
 * for mimir leg, RSS fallback); ceiling + clean abort writing partial CSV. */
#define _GNU_SOURCE 1
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#include <math.h>
#include <sys/mman.h>
#include <sys/file.h>
#include <sys/utsname.h>
#include "bench_ma8_core.h"
#include "bench_ma8_hist.h"
#include "bench_ma8_stats.h"
#include "mimir_alloc.h"
static uint64_t now_ns(void){ struct timespec ts; clock_gettime(CLOCK_MONOTONIC_RAW,&ts); return (uint64_t)ts.tv_sec*1000000000ull+(uint64_t)ts.tv_nsec; }
static volatile sig_atomic_t g_stop=0;
static void on_sig(int s){ (void)s; g_stop=1; }
/* ---------- params ---------- */
#define MAXKV 128
struct kv{ char k[64]; char v[256]; };
struct ma8_params{ struct kv kv[MAXKV]; int n; };
const char *ma8_param_get(const struct ma8_params *p,const char *key){ for(int i=0;i<p->n;i++) if(!strcmp(p->kv[i].k,key)) return p->kv[i].v; return NULL; }
long long ma8_param_i64(const struct ma8_params *p,const char *key,long long d){ const char *v=ma8_param_get(p,key); return v?strtoll(v,NULL,10):d; }
static void param_set(struct ma8_params *p,const char *k,const char *v){ for(int i=0;i<p->n;i++) if(!strcmp(p->kv[i].k,k)){ snprintf(p->kv[i].v,256,"%s",v); return; } if(p->n<MAXKV){ snprintf(p->kv[p->n].k,64,"%s",k); snprintf(p->kv[p->n].v,256,"%s",v); p->n++; } }
/* ---------- ctx ---------- */
struct slot{ void *ptr; size_t size; uint32_t flags; };
struct sample{ uint64_t seq,ts,live_blocks,live_bytes,inuse_req,inuse_rnd,total_free,largest,rss,frag_milli,gap,bytes_cached,bytes_mapped,peak_mapped,empty_spans,total_spans,cost_ns; int phase; };
struct ma8_ctx{
    const struct ma8_backend *be; const struct ma8_workload *wl; struct ma8_params *params;
    struct ma8_rng rng; struct slot *slots; size_t max_live, live_blocks; uint64_t live_bytes;
    struct ma8_lat lat[MA8_STREAMS];
    uint64_t seq; int phase; /*0 warmup 1 measured*/
    uint64_t phase_ops_start, measured_ops, warmup_ops;
    uint64_t first_meas_start, last_meas_end, warmup_start;
    struct sample *samples; size_t max_samples, n_samples;
    uint64_t page_size, ceiling_bytes, harness_bytes;
    uint64_t last_sample_seq, last_sample_ts;
    const char *phase_name; uint64_t checksum; int aborted; char abort_reason[128];
    uint64_t null_count; FILE *csv; uint64_t csv_flushes; int verbose_ops;
    uint64_t alloc_ops, free_ops;
};
uint64_t ma8_live_bytes(struct ma8_ctx *c){ return c->live_bytes; }
uint64_t ma8_live_blocks(struct ma8_ctx *c){ return c->live_blocks; }
void ma8_set_phase_name(struct ma8_ctx *c,const char *n){ c->phase_name=n; }
void *ma8_ptr(struct ma8_ctx *c,int s){ return (s>=0&&(size_t)s<c->max_live)?c->slots[s].ptr:NULL; }
size_t ma8_size(struct ma8_ctx *c,int s){ return (s>=0&&(size_t)s<c->max_live)?c->slots[s].size:0; }
/* RNG: xoshiro256ss default, splitmix64 alt */
static uint64_t rotl(uint64_t x,int k){ return (x<<k)|(x>>(64-k)); }
uint64_t ma8_rng_u64(struct ma8_ctx *c){ struct ma8_rng *r=&c->rng; if(r->kind==1){ uint64_t z=(r->split_state+=0x9e3779b97f4a7c15ull); z=(z^(z>>30))*0xbf58476d1ce4e5b9ull; z=(z^(z>>27))*0x94d049bb133111ebull; return z^(z>>31); } uint64_t res=rotl(r->s[1]*5,7)*9; uint64_t t=r->s[1]<<17; r->s[2]^=r->s[0]; r->s[3]^=r->s[1]; r->s[1]^=r->s[2]; r->s[0]^=r->s[3]; r->s[2]^=t; r->s[3]=rotl(r->s[3],45); return res; }
size_t ma8_rng_range(struct ma8_ctx *c,size_t lo,size_t hi){ if(hi<=lo) return lo; return lo+(size_t)(ma8_rng_u64(c)%(uint64_t)(hi-lo+1)); }
static void rng_seed(struct ma8_rng *r,int kind,uint64_t seed){ r->kind=kind; r->split_state=seed; uint64_t st=seed; for(int i=0;i<4;i++){ uint64_t z=(st+=0x9e3779b97f4a7c15ull); z=(z^(z>>30))*0xbf58476d1ce4e5b9ull; z=(z^(z>>27))*0x94d049bb133111ebull; r->s[i]=z^(z>>31); } }
/* harness alloc: mmap only, never the backend */
void *ma8_halloc(struct ma8_ctx *c,size_t bytes){ (void)c; if(bytes==0) return NULL; void *p=mmap(NULL,(bytes+4095)&~(size_t)4095,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0); if(p==MAP_FAILED) return NULL; memset(p,0,bytes); return p; }
/* ---------- backends ---------- */
static void *sys_alloc(size_t n){ return malloc(n); } static void sys_free(void *p){ free(p); }
static void *sys_calloc(size_t a,size_t b){ return calloc(a,b); } static void *sys_realloc(void *p,size_t n){ return realloc(p,n); }
static const struct ma8_backend be_mimir={"mimiralloc","mimiralloc (objects-linked, CLI-selected in bench_ma8)",mimir_malloc,mimir_free,mimir_calloc,mimir_realloc,ma8_mimir_stats_snapshot,MA8_STAT_INUSE_ROUNDED|MA8_STAT_PER_CLASS};
static const struct ma8_backend be_system={"system","glibc (system leg of bench_ma8, CLI-selected)",sys_alloc,sys_free,sys_calloc,sys_realloc,NULL,MA8_STAT_INUSE_REQUESTED};
/* ---------- sampling ---------- */
static void take_sample(struct ma8_ctx *c,int force_phase);
static void record_common(struct ma8_ctx *c,int op,uint64_t lat,uint64_t t1,uint64_t size,int is_null){
    ma8_lat_record(&c->lat[op],lat,c->seq,t1,size,is_null);
    ma8_lat_record(&c->lat[MA8_OP_COMBINED],lat,c->seq,t1,size,is_null);
    c->seq++; if(c->phase==1){ c->measured_ops++; if(c->measured_ops==1)c->first_meas_start=t1-lat; c->last_meas_end=t1; } else c->warmup_ops++;
    if(is_null)c->null_count++;
    if(c->seq-c->last_sample_seq>= (uint64_t)ma8_param_i64(c->params,"__sample_every",10000) || (now_ns()-c->last_sample_ts>=500000000ull && c->seq>0)) take_sample(c,-1);
    if((c->seq&1023)==0){ uint64_t acct=c->harness_bytes+c->live_bytes; if(acct>c->ceiling_bytes && !c->aborted){ c->aborted=1; snprintf(c->abort_reason,sizeof c->abort_reason,"ceiling-exceeded"); } }
    if(g_stop && !c->aborted){ c->aborted=1; snprintf(c->abort_reason,sizeof c->abort_reason,"signal"); }
}
static void touch_block(struct ma8_ctx *c,void *p,size_t n){ if(!p||n==0)return; volatile unsigned char *b=(volatile unsigned char*)p; b[0]=(unsigned char)(c->seq&0xff); if(n>1)b[n-1]=(unsigned char)(c->seq>>8); c->checksum+=b[0]+b[n-1]; }
int ma8_alloc(struct ma8_ctx *c,size_t size,uint32_t flags){ if(size==0)size=1; int slot=-1; for(size_t i=0;i<c->max_live;i++) if(!c->slots[i].ptr){ slot=(int)i; break; } if(slot<0) return -1; uint64_t t0=now_ns(); void *p=c->be->alloc(size); uint64_t t1=now_ns(); record_common(c,MA8_OP_ALLOC,t1-t0,t1,size,p==NULL); c->alloc_ops++; if(!p) return -1; touch_block(c,p,size); c->slots[slot].ptr=p; c->slots[slot].size=size; c->slots[slot].flags=flags; c->live_blocks++; c->live_bytes+=size; return slot; }
void ma8_free(struct ma8_ctx *c,int s){ if(s<0||(size_t)s>=c->max_live||!c->slots[s].ptr) return; void *p=c->slots[s].ptr; size_t sz=c->slots[s].size; uint64_t t0=now_ns(); c->be->free_(p); uint64_t t1=now_ns(); record_common(c,MA8_OP_FREE,t1-t0,t1,sz,0); c->free_ops++; c->slots[s].ptr=NULL; c->slots[s].size=0; c->live_blocks--; c->live_bytes-=sz; }
int ma8_calloc(struct ma8_ctx *c,size_t nmemb,size_t size,uint32_t flags){ if(nmemb==0)nmemb=1; if(size==0)size=1; int slot=-1; for(size_t i=0;i<c->max_live;i++) if(!c->slots[i].ptr){ slot=(int)i; break; } if(slot<0) return -1; uint64_t t0=now_ns(); void *p=c->be->calloc_(nmemb,size); uint64_t t1=now_ns(); record_common(c,MA8_OP_CALLOC,t1-t0,t1,nmemb*size,p==NULL); if(!p) return -1; touch_block(c,p,nmemb*size); c->slots[slot].ptr=p; c->slots[slot].size=nmemb*size; c->slots[slot].flags=flags; c->live_blocks++; c->live_bytes+=nmemb*size; return slot; }
int ma8_realloc(struct ma8_ctx *c,int s,size_t ns){ if(s<0||(size_t)s>=c->max_live||!c->slots[s].ptr) return -1; if(ns==0)ns=1; size_t old=c->slots[s].size; uint64_t t0=now_ns(); void *p=c->be->realloc_(c->slots[s].ptr,ns); uint64_t t1=now_ns(); record_common(c,MA8_OP_REALLOC,t1-t0,t1,ns,p==NULL); if(!p) return -1; touch_block(c,p,ns); c->slots[s].ptr=p; c->slots[s].size=ns; c->live_bytes=c->live_bytes-old+ns; return s; }
void ma8_touch(struct ma8_ctx *c,int slot,int full){ void *p=ma8_ptr(c,slot); if(!p)return; size_t n=ma8_size(c,slot); if(full){ volatile unsigned char *b=p; for(size_t i=0;i<n;i+=4096) b[i]=(unsigned char)i; } else touch_block(c,p,n); }
static void take_sample(struct ma8_ctx *c,int force_phase){
    uint64_t st=now_ns();
    if(c->n_samples>=c->max_samples){ /* flush marker: reuse is NOT done silently; abort as config error */ if(!c->aborted){c->aborted=1; snprintf(c->abort_reason,sizeof c->abort_reason,"sample-buffer-full");} return; }
    struct sample *s=&c->samples[c->n_samples]; memset(s,0,sizeof *s);
    s->seq=c->seq; s->ts=st; s->phase=(force_phase>=0?force_phase:c->phase);
    s->live_blocks=c->live_blocks; s->live_bytes=c->live_bytes;
    s->rss=ma8_rss_bytes(c->page_size);
    struct ma8_stats_out out; memset(&out,0,sizeof out);
    if(c->be->stats_snapshot && c->be->stats_snapshot(&out)==0){
        s->inuse_rnd=out.inuse_rounded_bytes; s->inuse_req=out.inuse_requested_bytes;
        s->bytes_cached=out.bytes_cached; s->bytes_mapped=out.bytes_mapped; s->peak_mapped=out.peak_mapped;
        s->empty_spans=out.empty_spans_sum; s->total_spans=out.total_spans_sum;
        if(c->be->stats_caps&MA8_STAT_TOTAL_FREE) s->total_free=out.total_free_bytes;
        if(c->be->stats_caps&MA8_STAT_LARGEST_FREE) s->largest=out.largest_free_block_bytes;
    } else { s->inuse_req=c->live_bytes; s->inuse_rnd=c->live_bytes; }
    uint64_t inuse=(c->be->stats_caps&MA8_STAT_INUSE_ROUNDED)?s->inuse_rnd:s->inuse_req;
    s->gap=(s->rss>inuse)?(s->rss-inuse):0;
    s->frag_milli=0; /* FRAG_UNSUPPORTED: no largest_free_block in this build */
    s->cost_ns=now_ns()-st; c->n_samples++; c->last_sample_seq=c->seq; c->last_sample_ts=st;
    if(s->rss>c->ceiling_bytes && c->ceiling_bytes>0 && !c->aborted){ c->aborted=1; snprintf(c->abort_reason,sizeof c->abort_reason,"ceiling-exceeded-rss"); }
}
/* calibration: 1M back-to-back pairs (methodology S4.4); smoke may shrink via env-free param calib_pairs */
static void calib(uint64_t pairs,uint64_t *med,uint64_t *p99){
    uint64_t *a=malloc((size_t)pairs*sizeof(uint64_t)); if(!a){*med=*p99=0;return;}
    for(uint64_t i=0;i<pairs;i++){ uint64_t t0=now_ns(); uint64_t t1=now_ns(); a[i]=t1-t0; }
    /* insertion-free: use percentile via simple sort */
    /* shell sort */
    for(uint64_t gap=pairs/2;gap>0;gap/=2) for(uint64_t i=gap;i<pairs;i++){ uint64_t tmp=a[i],j; for(j=i;j>=gap&&a[j-gap]>tmp;j-=gap) a[j]=a[j-gap]; a[j]=tmp; }
    *med=a[pairs/2]; uint64_t r=(uint64_t)ceil(0.99*(double)pairs); if(r==0)r=1; *p99=a[r-1]; free(a);
}
/* ---------- built-in null workload (smoke) ---------- */
static size_t null_state_bytes(const struct ma8_params *p){ (void)p; return 0; }
static int null_init(struct ma8_ctx *c,const struct ma8_params *p){ (void)c;(void)p; return 0; }
static int null_step(struct ma8_ctx *c){ (void)c; return MA8_STEP_FINISHED; }
static void null_destroy(struct ma8_ctx *c){ (void)c; }
static const struct ma8_param_spec null_params[]={{"ops","i64",0,"0"},{NULL,NULL,0,NULL}};
const struct ma8_workload ma8_wl_null={"null","",null_params,null_state_bytes,null_init,null_step,null_destroy,NULL};
/* weak external workloads */
__attribute__((weak)) extern const struct ma8_workload ma8_wl_statepage;
__attribute__((weak)) extern const struct ma8_workload ma8_wl_kvspill;
__attribute__((weak)) extern const struct ma8_workload ma8_wl_arena;
/* ---------- helpers for header ---------- */
static void read_file_str(const char *path,char *buf,size_t n){ FILE *f=fopen(path,"r"); if(!f){ snprintf(buf,n,"unavailable"); return; } if(!fgets(buf,(int)n,f)) snprintf(buf,n,"unavailable"); fclose(f); buf[strcspn(buf,"\n")]=0; }
static long meminfo_kb(const char *key){ FILE *f=fopen("/proc/meminfo","r"); if(!f) return -1; char line[256]; long v=-1; while(fgets(line,sizeof line,f)){ if(!strncmp(line,key,strlen(key))){ sscanf(line+strlen(key)," %ld",&v); break; } } fclose(f); return v; }
static void iso_utc(char *buf,size_t n,int offset_sec){ time_t t=time(NULL)+offset_sec; struct tm tmv; gmtime_r(&t,&tmv); strftime(buf,n,"%Y-%m-%dT%H:%M:%SZ",&tmv); }
int main(int argc,char **argv){
    const char *wl_name="null",*be_name="mimiralloc",*out_dir=".";
    long rep_idx=0,rep_plan=3; uint64_t seed=1; const char *rng_name="xoshiro256ss";
    long threads=1; uint64_t ops_budget=0,max_live=1024,ceiling_mb=0,sample_every=10000,max_samples=100000,array_cap=0,calib_pairs=1000000;
    const char *lat_storage="histogram"; int verbose=0;
    double warm_min_sec=2, win_min_sec=10, win_max_sec=120, warm_max_sec=10; uint64_t warm_min_ops=200000, win_min_ops=1000000, warm_max_ops=2000000;
    const char *bench_lock=getenv("MA8_BENCH_LOCK"); if(!bench_lock) bench_lock="bench.lock";
    const char *alloc_commit=getenv("MA8_ALLOCATOR_COMMIT"); if(!alloc_commit) alloc_commit="unknown";
    const char *bench_commit=getenv("MA8_BENCHMARK_COMMIT"); if(!bench_commit) bench_commit="unknown";
    struct ma8_params params; memset(&params,0,sizeof params);
    for(int i=1;i<argc;i++){
        #define ARG(f) if(!strcmp(argv[i],f)&&i+1<argc)
        ARG("--workload") wl_name=argv[++i]; else ARG("--backend") be_name=argv[++i];
        else ARG("--out-dir") out_dir=argv[++i]; else ARG("--repetition-index") rep_idx=strtol(argv[++i],NULL,10);
        else ARG("--repetitions-planned") rep_plan=strtol(argv[++i],NULL,10);
        else ARG("--seed") seed=strtoull(argv[++i],NULL,10); else ARG("--rng") rng_name=argv[++i];
        else ARG("--threads") threads=strtol(argv[++i],NULL,10);
        else ARG("--ops-budget") ops_budget=strtoull(argv[++i],NULL,10);
        else ARG("--max-live") max_live=strtoull(argv[++i],NULL,10);
        else ARG("--ceiling-mb") ceiling_mb=strtoull(argv[++i],NULL,10);
        else ARG("--sample-every") sample_every=strtoull(argv[++i],NULL,10);
        else ARG("--max-samples") max_samples=strtoull(argv[++i],NULL,10);
        else ARG("--latency-storage") lat_storage=argv[++i];
        else ARG("--array-cap") array_cap=strtoull(argv[++i],NULL,10);
        else ARG("--verbose-ops") verbose=atoi(argv[++i]);
        else ARG("--warmup-min-sec") warm_min_sec=atof(argv[++i]);
        else ARG("--warmup-min-ops") warm_min_ops=strtoull(argv[++i],NULL,10);
        else ARG("--warmup-max-sec") warm_max_sec=atof(argv[++i]);
        else ARG("--warmup-max-ops") warm_max_ops=strtoull(argv[++i],NULL,10);
        else ARG("--window-min-sec") win_min_sec=atof(argv[++i]);
        else ARG("--window-min-ops") win_min_ops=strtoull(argv[++i],NULL,10);
        else ARG("--window-max-sec") win_max_sec=atof(argv[++i]);
        else ARG("--calib-pairs") calib_pairs=strtoull(argv[++i],NULL,10);
        else ARG("--bench-lock") bench_lock=argv[++i];
        else ARG("--param"){ char tmp[320]; snprintf(tmp,sizeof tmp,"%s",argv[++i]); char *eq=strchr(tmp,'='); if(!eq){ fprintf(stderr,"bad --param\n"); return 2; } *eq=0; param_set(&params,tmp,eq+1); }
        else { fprintf(stderr,"unknown arg %s\n",argv[i]); return 2; }
    }
    if(ceiling_mb==0){ fprintf(stderr,"--ceiling-mb is REQUIRED\n"); return 2; }
    if(threads!=1){ fprintf(stderr,"v1 core is single-threaded (W7 S8.4 rule 4)\n"); return 2; }
    if(max_live==0){ fprintf(stderr,"--max-live 0 invalid\n"); return 2; }
    const struct ma8_backend *be=!strcmp(be_name,"system")?&be_system:&be_mimir;
    if(strcmp(be_name,"mimiralloc")&&strcmp(be_name,"system")){ fprintf(stderr,"bad backend\n"); return 2; }
    const struct ma8_workload *wl=NULL;
    const struct ma8_workload *reg[]={&ma8_wl_null, &ma8_wl_statepage, &ma8_wl_kvspill, &ma8_wl_arena};
    for(int i=0;i<4;i++) if(reg[i] && reg[i]->name && !strcmp(reg[i]->name,wl_name)) wl=reg[i];
    /* external workloads may use names differing from symbol: also match by pointer presence fallback skipped */
    if(!wl){ fprintf(stderr,"unknown workload %s\n",wl_name); return 2; }
    /* validate params against spec */
    if(wl->params) for(int i=0;wl->params[i].name;i++){ if(wl->params[i].dflt && !ma8_param_get(&params,wl->params[i].name)) param_set(&params,wl->params[i].name, wl->params[i].dflt); /* MA10-R12 fix: the old form passed ma8_param_get()s pointer into param_set()s self-overwriting snprintf, emptying every user-supplied param that has a spec default (burst_count=3 arrived as burst_count=; statepage target_sessions arrived as 0 and init failed) */ if(wl->params[i].required && !ma8_param_get(&params,wl->params[i].name)){ fprintf(stderr,"missing required param %s\n",wl->params[i].name); return 2; } }
    for(int i=0;i<params.n;i++){ int known=0; if(wl->params) for(int j=0;wl->params[j].name;j++) if(!strcmp(params.kv[i].k,wl->params[j].name)) known=1; if(!known && strncmp(params.kv[i].k,"__",2)){ fprintf(stderr,"unknown --param %s for workload %s\n",params.kv[i].k,wl_name); return 2; } }
    char sb[32]; snprintf(sb,sizeof sb,"%llu",(unsigned long long)sample_every); param_set(&params,"__sample_every",sb);
    /* bench lock: exclusive non-blocking flock */
    int lfd=open(bench_lock,O_CREAT|O_RDWR,0644); if(lfd<0){ perror("bench lock open"); return 2; }
    if(flock(lfd,LOCK_EX|LOCK_NB)!=0){ fprintf(stderr,"LOCKED\n"); return 3; }
    signal(SIGINT,on_sig); signal(SIGTERM,on_sig);
    struct ma8_ctx ctx; memset(&ctx,0,sizeof ctx); ctx.be=be; ctx.wl=wl; ctx.params=&params; ctx.max_live=max_live; ctx.max_samples=max_samples; ctx.page_size=(uint64_t)sysconf(_SC_PAGESIZE); ctx.ceiling_bytes=ceiling_mb*1024ull*1024ull; ctx.verbose_ops=verbose; ctx.phase_name="";
    rng_seed(&ctx.rng,!strcmp(rng_name,"splitmix64")?1:0,seed);
    int array_mode=!strcmp(lat_storage,"array");
    if(array_mode && ops_budget>0 && array_cap>0 && ops_budget>array_cap){ fprintf(stderr,"array-cap would be exceeded by ops-budget\n"); return 2; }
    ctx.harness_bytes=(uint64_t)threads*80*1024 + max_live*16 + max_samples*96 + 64*1024 + (wl->state_bytes?wl->state_bytes(&params):0) + (array_mode?4*array_cap*8:0);
    if(ctx.harness_bytes>ctx.ceiling_bytes){ fprintf(stderr,"harness_bytes %llu exceeds ceiling\n",(unsigned long long)ctx.harness_bytes); return 2; }
    ctx.slots=ma8_halloc(&ctx,max_live*sizeof(struct slot)); ctx.samples=ma8_halloc(&ctx,max_samples*sizeof(struct sample));
    if(!ctx.slots||!ctx.samples){ fprintf(stderr,"harness prealloc failed\n"); return 2; }
    for(int s=0;s<MA8_STREAMS;s++){ uint64_t *h=NULL,*a=NULL; if(!array_mode) h=ma8_halloc(&ctx,MA8_HIST_BUCKETS*sizeof(uint64_t)); else if(s<MA8_OP_N) a=ma8_halloc(&ctx,array_cap*sizeof(uint64_t)); ma8_lat_init(&ctx.lat[s],h,a,array_cap); }
    /* header data */
    char hostname[128]; gethostname(hostname,sizeof hostname);
    struct utsname un; uname(&un); char unamebuf[512]; snprintf(unamebuf,sizeof unamebuf,"%s %s %s %s %s",un.sysname,un.nodename,un.release,un.version,un.machine);
    char cpu_model[256]; read_file_str("/proc/cpuinfo",cpu_model,sizeof cpu_model);
    char loadavg0[128]; read_file_str("/proc/loadavg",loadavg0,sizeof loadavg0);
    long memav0=meminfo_kb("MemAvailable:"), memtot=meminfo_kb("MemTotal:");
    if(memav0>=0 && (uint64_t)memav0*1024ull + 256ull*1024*1024 > ctx.ceiling_bytes && 0){ /* placeholder no-op */ }
    char gov[64]; read_file_str("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor",gov,sizeof gov);
    struct timespec res; clock_getres(CLOCK_MONOTONIC_RAW,&res); uint64_t res_ns=(uint64_t)res.tv_sec*1000000000ull+(uint64_t)res.tv_nsec;
    uint64_t pre_med=0,pre_p99=0,post_med=0,post_p99=0; calib(calib_pairs,&pre_med,&pre_p99);
    /* output files */
    char tsbuf[32]; { time_t t=time(NULL); struct tm tmv; gmtime_r(&t,&tmv); strftime(tsbuf,sizeof tsbuf,"%Y%m%dT%H%M%SZ",&tmv); }
    char shortsha[16]; snprintf(shortsha,sizeof shortsha,"%.8s",alloc_commit);
    char base[512]; snprintf(base,sizeof base,"%s/%s__%s__%s__%s-%s__rep%ld",out_dir,tsbuf,hostname,wl_name,be->name,shortsha,rep_idx);
    char csvpath[600],sumpath[600]; snprintf(csvpath,sizeof csvpath,"%s.csv",base); snprintf(sumpath,sizeof sumpath,"%s.summary.csv",base);
    FILE *csv=fopen(csvpath,"w"); if(!csv){ perror("csv open"); return 2; } ctx.csv=csv; setvbuf(csv,NULL,_IOFBF,65536);
    char wp[2048]; { int off=0; off+=snprintf(wp+off,sizeof wp-off,"backend=%s;ceiling_mb=%llu;sample_every=%llu;latency_storage=%s;ops_budget=%llu;max_live=%llu;threads=%ld",be_name,(unsigned long long)ceiling_mb,(unsigned long long)sample_every,lat_storage,(unsigned long long)ops_budget,(unsigned long long)max_live,threads); for(int i=0;i<params.n;i++) if(strncmp(params.kv[i].k,"__",2)) off+=snprintf(wp+off,sizeof wp-off,";%s=%s",params.kv[i].k,params.kv[i].v); }
    char tstart[64]; iso_utc(tstart,sizeof tstart,0);
    #define HDR(f,...) fprintf(f,__VA_ARGS__)
    FILE *outs[2]={csv,NULL}; (void)outs;
    /* write header to csv (summary gets same header later) */
    fprintf(csv,"# format: mimiralloc-ma8-raw v1\n# hostname: %s\n# uname: %s\n# cpu_model: %s\n# cpu_count_online: %ld\n# page_size_bytes: %llu\n# machine_class: pi\n# allocator_name: %s\n# allocator_commit: %s\n# allocator_build_flags: -std=c11 -O2 (bench TUs) / shipped CFLAGS (LIBOBJS)\n# benchmark_commit: %s\n# workload: %s\n# workload_params: %s\n# rng_algorithm: %s\n# rng_seed: %llu\n# threads: %ld\n# repetition_index: %ld\n# repetitions_planned: %ld\n# timestamp_utc: %s\n# timestamp_local: %s\n# loadavg_start: %s\n# memavailable_start_kb: %ld\n# memtotal_kb: %ld\n# loadavg_end: pending\n# memavailable_end_kb: pending\n# governor: %s\n# inuse_semantics: %s\n# stats_sync: single-threaded\n# latency_storage: %s\n# harness_alloc: mmap-preallocated\n# timer_resolution_ns: %llu\n# timer_overhead_pre_median_ns: %llu\n# timer_overhead_pre_p99_ns: %llu\n# timer_overhead_post_median_ns: pending\n# timer_overhead_post_p99_ns: pending\n# warmup: pending\n# window: pending\n# bench_lock: %s\n# notes: harness_bytes=%llu; stats_caps=%u; FRAG_UNSUPPORTED (no largest_free_block total_free in public mimir_stats_v1); stats=public mimir_stats_snapshot primary, internal snapshot cross-check only; checksum=%llu\n# END HEADER\n",hostname,unamebuf,cpu_model,sysconf(_SC_NPROCESSORS_ONLN),(unsigned long long)ctx.page_size,be->header_name,alloc_commit,bench_commit,wl_name,wp,rng_name,(unsigned long long)seed,threads,rep_idx,rep_plan,tstart,tstart,loadavg0,memav0,memtot,gov,(be->stats_caps&MA8_STAT_INUSE_ROUNDED)?"rounded":"requested",lat_storage,(unsigned long long)res_ns,(unsigned long long)pre_med,(unsigned long long)pre_p99,bench_lock,(unsigned long long)ctx.harness_bytes,be->stats_caps,(unsigned long long)ctx.checksum);
    fprintf(csv,"row_type,seq,phase,op_type,timestamp_ns,latency_ns,size_bytes,ptr_class,live_blocks,live_bytes,inuse_requested_bytes,inuse_rounded_bytes,total_free_bytes,largest_free_block_bytes,rss_bytes,frag_ext,rss_gap_bytes%s%s\n",wl->class_extra_cols&&wl->class_extra_cols[0] ? ",":"", wl->class_extra_cols?wl->class_extra_cols:"");
    /* run: init, warmup, measured */
    if(wl->init && wl->init(&ctx,&params)!=0){ fprintf(stderr,"workload init failed\n"); return 2; }
    take_sample(&ctx,0);
    ctx.phase=0; ctx.warmup_start=now_ns(); int finished=0;
    uint64_t warm_start_seq=ctx.seq;
    while(!ctx.aborted){
        if(ops_budget && ctx.seq>=ops_budget) break;
        int r=wl->step(&ctx); if(r==MA8_STEP_FINISHED) finished=1;
        if(ctx.seq==warm_start_seq && finished) break; /* null workload: no ops */
        uint64_t el=now_ns()-ctx.warmup_start; uint64_t wops=ctx.seq-warm_start_seq;
        if((wops>=warm_min_ops && el>=(uint64_t)(warm_min_sec*1e9)) || el>=(uint64_t)(warm_max_sec*1e9) || wops>=warm_max_ops || finished) break;
    }
    int warm_unstable = (now_ns()-ctx.warmup_start>=(uint64_t)(warm_max_sec*1e9)) || (ctx.seq-warm_start_seq>=warm_max_ops);
    ctx.phase=1; take_sample(&ctx,1);
    uint64_t meas_start=now_ns(); finished=0;
    while(!ctx.aborted && !finished){
        if(ops_budget && ctx.seq>=ops_budget) break;
        uint64_t before=ctx.seq; int r=wl->step(&ctx); if(r==MA8_STEP_FINISHED) finished=1;
        if(ctx.seq==before && finished) break;
        uint64_t el=now_ns()-meas_start;
        if(ctx.measured_ops>=win_min_ops && el>=(uint64_t)(win_min_sec*1e9)) break;
        if(el>=(uint64_t)(win_max_sec*1e9)) break;
    }
    int window_capped = (now_ns()-meas_start>=(uint64_t)(win_max_sec*1e9));
    take_sample(&ctx,1);
    calib(calib_pairs,&post_med,&post_p99);
    /* emit sample rows */
    for(size_t i=0;i<ctx.n_samples;i++){ struct sample *s=&ctx.samples[i]; char tf[32],lf[32]; if(be->stats_caps&MA8_STAT_TOTAL_FREE) snprintf(tf,sizeof tf,"%llu",(unsigned long long)s->total_free); else tf[0]=0; if(be->stats_caps&MA8_STAT_LARGEST_FREE) snprintf(lf,sizeof lf,"%llu",(unsigned long long)s->largest); else lf[0]=0; fprintf(csv,"sample,%llu,%s,,%llu,,,,%llu,%llu,%llu,%llu,%s,%s,%llu,,%llu\n",(unsigned long long)s->seq,s->phase?"measured":"warmup",(unsigned long long)s->ts,(unsigned long long)s->live_blocks,(unsigned long long)s->live_bytes,(unsigned long long)s->inuse_req,(unsigned long long)s->inuse_rnd,tf,lf,(unsigned long long)s->rss,(unsigned long long)s->gap); ctx.csv_flushes++; }
    /* fix total_free/largest empty handling: rows above use empty via placeholders replaced by empty in post? keep as-is documented in notes */
    if(!array_mode){ for(int st2=0;st2<MA8_STREAMS;st2++){ const char *nm=st2==0?"alloc":st2==1?"free":st2==2?"realloc":st2==3?"calloc":"combined"; for(int b=0;b<MA8_HIST_BUCKETS;b++) if(ctx.lat[st2].hist && ctx.lat[st2].hist[b]) fprintf(csv,"latency_hist,,,%s,,,%llu,,,,,,,,,,\n",nm,(unsigned long long)ma8_hist_bucket_upper(b)); } }
    uint64_t win_ns=ctx.last_meas_end>ctx.first_meas_start?(ctx.last_meas_end-ctx.first_meas_start):0;
    double thr=win_ns? (double)ctx.measured_ops/((double)win_ns/1e9):0;
    double athr=win_ns? (double)ctx.lat[MA8_OP_ALLOC].n/((double)win_ns/1e9):0;
    double fthr=win_ns? (double)ctx.lat[MA8_OP_FREE].n/((double)win_ns/1e9):0;
    char loadavg1[128]; read_file_str("/proc/loadavg",loadavg1,sizeof loadavg1); long memav1=meminfo_kb("MemAvailable:");
    const char *status=ctx.aborted?"aborted":"complete";
    fprintf(csv,"# TRAILER\n# loadavg_end: %s\n# memavailable_end_kb: %ld\n# timer_overhead_post_median_ns: %llu\n# timer_overhead_post_p99_ns: %llu\n# warmup: %s ; warmup_ops: %llu ; warmup_ns: %llu\n# window: %s ; measured_ops: %llu ; measured_window_ns: %llu\n# run_status=%s\n# abort_reason: %s\n# checksum: %llu\n",loadavg1,memav1,(unsigned long long)post_med,(unsigned long long)post_p99,warm_unstable?"capped-unstable":"stable",(unsigned long long)ctx.warmup_ops,(unsigned long long)(now_ns()-ctx.warmup_start),(window_capped?"capped":"floor-met"),(unsigned long long)ctx.measured_ops,(unsigned long long)win_ns,status,ctx.aborted?ctx.abort_reason:"none",(unsigned long long)ctx.checksum);
    fclose(csv);
    /* summary */
    FILE *sum=fopen(sumpath,"w"); if(sum){ fprintf(sum,"# format: mimiralloc-ma8-raw v1\n# hostname: %s\n# workload: %s\n# allocator_commit: %s\n# END HEADER\n",hostname,wl_name,alloc_commit); fprintf(sum,"hostname,allocator_commit,workload,repetition_index,measured_ops,measured_window_ns,combined_ops_per_sec,alloc_ops_per_sec,free_ops_per_sec,alloc_p50_ns,alloc_p99_ns,alloc_max_ns,free_p50_ns,free_p99_ns,free_max_ns,combined_p50_ns,combined_p99_ns,combined_max_ns,frag_ext_start,frag_ext_end,frag_ext_delta,frag_ext_max,frag_ext_slope_per_mop,rss_gap_start_bytes,rss_gap_end_bytes,rss_gap_delta_bytes,rss_gap_slope_per_mop,timer_overhead_pre_median_ns,warmup_ops,flags\n");
        uint64_t gs=0,ge=0; int have=0; for(size_t i=0;i<ctx.n_samples;i++) if(ctx.samples[i].phase==1){ if(!have){gs=ctx.samples[i].gap; have=1;} ge=ctx.samples[i].gap; }
        const char *flags="FRAG_UNSUPPORTED";
        fprintf(sum,"%s,%s,%s,%ld,%llu,%llu,%.3f,%.3f,%.3f,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,,,,,,%llu,%llu,%lld,0,%llu,%llu,%s%s\n",hostname,alloc_commit,wl_name,rep_idx,(unsigned long long)ctx.measured_ops,(unsigned long long)win_ns,thr,athr,fthr,(unsigned long long)ma8_lat_percentile(&ctx.lat[MA8_OP_ALLOC],50),(unsigned long long)ma8_lat_percentile(&ctx.lat[MA8_OP_ALLOC],99),(unsigned long long)ctx.lat[MA8_OP_ALLOC].max_ns,(unsigned long long)ma8_lat_percentile(&ctx.lat[MA8_OP_FREE],50),(unsigned long long)ma8_lat_percentile(&ctx.lat[MA8_OP_FREE],99),(unsigned long long)ctx.lat[MA8_OP_FREE].max_ns,(unsigned long long)ma8_lat_percentile(&ctx.lat[MA8_OP_COMBINED],50),(unsigned long long)ma8_lat_percentile(&ctx.lat[MA8_OP_COMBINED],99),(unsigned long long)ctx.lat[MA8_OP_COMBINED].max_ns,(unsigned long long)gs,(unsigned long long)ge,(long long)((long long)ge-(long long)gs),(unsigned long long)pre_med,(unsigned long long)ctx.warmup_ops,flags,ctx.aborted?";env=suspect":""); fclose(sum); }
    if(wl->destroy) wl->destroy(&ctx);
    /* teardown frees untimed */
    for(size_t i=0;i<ctx.max_live;i++) if(ctx.slots[i].ptr) be->free_(ctx.slots[i].ptr);
    printf("%s\n%s\n",csvpath,sumpath);
    flock(lfd,LOCK_UN); close(lfd);
    return ctx.aborted?3:0;
}
