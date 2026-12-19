#include "bench_ma8_hist.h"
#include <string.h>
int ma8_hist_idx(uint64_t v){ if(v==0) return 0; int e=63-__builtin_clzll(v); int sh=e-5; if(sh<0)sh=0; uint64_t sub=(v>>sh)&31ull; return e*32+(int)sub; }
uint64_t ma8_hist_bucket_upper(int idx){ int e=idx/32; int sub=idx%32; int sh=e-5; if(sh<0)sh=0; uint64_t base; if(e==0&&sh==0) base=0; else base=(1ull<<e); uint64_t w=1ull<<sh; return base + (uint64_t)(sub+1)*w - 1; }
void ma8_lat_init(struct ma8_lat *l, uint64_t *hist, uint64_t *arr, size_t cap){ memset(l,0,sizeof *l); l->min_ns=UINT64_MAX; l->hist=hist; l->arr=arr; l->arr_cap=cap; if(hist) memset(hist,0,MA8_HIST_BUCKETS*sizeof(uint64_t)); }
void ma8_lat_record(struct ma8_lat *l, uint64_t lat, uint64_t seq, uint64_t ts, uint64_t size, int is_null){
    l->n++; l->sum_ns+=lat; if(is_null)l->nulls++;
    if(lat<l->min_ns)l->min_ns=lat;
    if(lat>l->max_ns){l->max_ns=lat;l->argmax_seq=seq;l->argmax_ts=ts;l->argmax_size=size;}
    if(l->hist) l->hist[ma8_hist_idx(lat)]++;
    if(l->arr && l->arr_n<l->arr_cap) l->arr[l->arr_n++]=lat;
}
static int cmp_u64(const void *a,const void *b){ uint64_t x=*(const uint64_t*)a,y=*(const uint64_t*)b; return (x>y)-(x<y); }
#include <stdlib.h>
#include <math.h>
uint64_t ma8_lat_percentile(struct ma8_lat *l, double p){
    if(l->n==0) return 0;
    uint64_t rank=(uint64_t)ceil(p/100.0*(double)l->n); if(rank==0)rank=1; if(rank>l->n)rank=l->n;
    if(l->arr){ qsort(l->arr,l->arr_n,sizeof(uint64_t),cmp_u64); return l->arr[rank-1]; }
    uint64_t acc=0; for(int i=0;i<MA8_HIST_BUCKETS;i++){ acc+=l->hist[i]; if(acc>=rank) return ma8_hist_bucket_upper(i); } return l->max_ns;
}
