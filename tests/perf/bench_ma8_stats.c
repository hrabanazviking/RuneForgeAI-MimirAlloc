/* bench_ma8_stats.c - fragmentation sampler.
 * PRIMARY (claim-bearing): PUBLIC mimir_stats_snapshot(struct mimir_stats_v1*)
 * from include/mimir_alloc.h at origin/main 6e327086 (Z-076 promotion).
 * CROSS-CHECK ONLY (labelled): internal mimir_core_stats_snapshot via
 * tests/core/mimir_stats_j002.h, linked from LIBOBJS; never the claim path.
 * In-use = live_span_bytes + live_mapping_bytes. bytes_requested/
 * bytes_allocated are cumulative, never in-use. live_requested_bytes is a
 * priced gap (live_requested_measured==0, value 0). No largest_free_block
 * and no total_free in either surface -> Metric A FRAG_UNSUPPORTED. */
#include "bench_ma8_stats.h"
#include "mimir_alloc.h"
#include "../core/mimir_stats_j002.h"
#include <stdio.h>
#include <string.h>
uint64_t ma8_rss_bytes(uint64_t page_size){ FILE *f=fopen("/proc/self/statm","r"); if(!f) return 0; unsigned long total=0,res=0; int ok=fscanf(f,"%lu %lu",&total,&res); fclose(f); if(ok!=2) return 0; return (uint64_t)res*page_size; }
int ma8_mimir_stats_snapshot(struct ma8_stats_out *out){
    struct mimir_stats_v1 s; memset(&s,0,sizeof s);
    if(mimir_stats_snapshot(&s)!=0) return -1;
    if(s.struct_version!=MIMIR_STATS_VERSION) return -1;
    out->valid=1;
    out->inuse_rounded_bytes=s.live_span_bytes+s.live_mapping_bytes;
    out->inuse_requested_bytes=0; /* priced gap: live_requested_measured==0 */
    out->bytes_cached=s.bytes_cached; out->bytes_mapped=s.bytes_mapped; out->peak_mapped=s.peak_mapped;
    uint64_t es=0,ts=0; for(int i=0;i<(int)MIMIR_PUBLIC_STATS_CLASS_COUNT;i++){ es+=s.span_empty_spans[i]; ts+=s.span_total_spans[i]; }
    out->empty_spans_sum=es; out->total_spans_sum=ts;
    out->alloc_failures=s.alloc_failures; out->alloc_posture_nulls=s.alloc_posture_nulls;
    /* optional cross-check (labelled internal-cross-check, not claim path) */
    struct mimir_stats cs; out->crosscheck_valid=0; out->crosscheck_mapped=0;
    if(mimir_core_stats_snapshot(&cs)==0){ out->crosscheck_valid=1; out->crosscheck_mapped=cs.bytes_mapped; }
    return 0;
}
