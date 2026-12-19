#include "fragpath_ma8.h"
#include <string.h>
#include <unistd.h>
int ma8_frag_read_rss(long *rss_kb, long *hwm_kb){
    /* RSS per MA8 methodology S0/S3.2: /proc/self/statm field 2 (resident pages) x page size. VmHWM is taken from /proc/self/status as an extra. */
    long r=-1,h=-1; long pagesz=sysconf(_SC_PAGESIZE); if(pagesz<=0) return -1;
    FILE *f=fopen("/proc/self/statm","r"); if(!f) return -1;
    long total=0,resident=0; int n=fscanf(f,"%ld %ld",&total,&resident); fclose(f); if(n!=2) return -1; r=(resident*pagesz)/1024;
    FILE *g=fopen("/proc/self/status","r"); if(g){ char line[256]; while(fgets(line,sizeof line,g)){ if(sscanf(line,"VmHWM: %ld kB",&h)==1) break; } fclose(g); }
    if(r<0) return -1;
    *rss_kb=r; *hwm_kb=h; return 0;
}
int ma8_frag_sample(ma8_frag_row *out){
    memset(out,0,sizeof *out);
    if(mimir_core_stats_snapshot(&out->stats)!=0) return -1;
    long r=-1,h=-1; if(ma8_frag_read_rss(&r,&h)!=0){r=-1;h=-1;} out->rss_kb=r; out->hwm_kb=h;
    for(int i=0;i<MIMIR_STATS_CLASS_COUNT;i++){ out->total_spans+=out->stats.span_total_spans[i]; out->empty_spans+=out->stats.span_empty_spans[i]; out->capacity_objects+=out->stats.span_capacity_objects[i]; }
    const struct mimir_stats *s=&out->stats;
    out->retained_ratio = s->bytes_mapped ? (double)s->bytes_cached/(double)s->bytes_mapped : 0.0;
    out->empty_span_ratio = out->total_spans ? (double)out->empty_spans/(double)out->total_spans : 0.0;
    out->span_utilisation = out->capacity_objects ? (double)s->live_small_objects/(double)out->capacity_objects : -1.0;
    out->internal_overhead_cum = s->bytes_requested ? (double)(s->bytes_allocated-s->bytes_requested)/(double)s->bytes_requested : 0.0;
    uint64_t live_est=s->live_span_bytes+s->live_mapping_bytes;
    out->mapped_over_live = live_est ? (double)s->bytes_mapped/(double)live_est : -1.0;
    out->rss_gap_bytes = (r>=0) ? (int64_t)(r*1024)-(int64_t)s->bytes_mapped : 0;
    return 0;
}
void ma8_frag_csv_header(FILE *o){ fprintf(o,"label,ops,bytes_requested_cum,bytes_allocated_cum,bytes_mapped,bytes_cached,bytes_released_cum,peak_mapped,live_mappings,live_spans,live_small_objects,live_mapping_bytes,live_span_bytes,total_spans,empty_spans,capacity_objects,retained_ratio_proxy,empty_span_ratio_proxy,span_utilisation,internal_overhead_cum_exact,mapped_over_live_proxy,rss_kb,hwm_kb,rss_gap_bytes_proxy,page_size_bytes\n"); }
int ma8_frag_csv_emit(FILE *o,const char *label,uint64_t ops,const ma8_frag_row *w){
    const struct mimir_stats *s=&w->stats;
    return fprintf(o,"%s,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%.6f,%.6f,%.6f,%.6f,%.6f,%ld,%ld,%lld,%llu\n",label,(unsigned long long)ops,(unsigned long long)s->bytes_requested,(unsigned long long)s->bytes_allocated,(unsigned long long)s->bytes_mapped,(unsigned long long)s->bytes_cached,(unsigned long long)s->bytes_released,(unsigned long long)s->peak_mapped,(unsigned long long)s->live_mappings,(unsigned long long)s->live_spans,(unsigned long long)s->live_small_objects,(unsigned long long)s->live_mapping_bytes,(unsigned long long)s->live_span_bytes,(unsigned long long)w->total_spans,(unsigned long long)w->empty_spans,(unsigned long long)w->capacity_objects,w->retained_ratio,w->empty_span_ratio,w->span_utilisation,w->internal_overhead_cum,w->mapped_over_live,w->rss_kb,w->hwm_kb,(long long)w->rss_gap_bytes,(unsigned long long)s->page_size_bytes); }
int ma8_frag_csv_sample(FILE *o,void *arena_unused,const char *label,uint64_t ops){ (void)arena_unused; ma8_frag_row w; if(ma8_frag_sample(&w)!=0) return -1; return ma8_frag_csv_emit(o,label,ops,&w); }
