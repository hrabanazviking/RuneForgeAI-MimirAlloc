/* fragpath_ma8.h - MA8-S3 fragmentation sampler (PROTOTYPE, mimir leg only).
 * No arena/handle exists in MimirAlloc: public API is mimir_malloc/free/
 * calloc/realloc only (include/mimir_alloc.h). The handle parameter is a
 * reserved void* (pass NULL) so a future arena API can be bound without
 * changing call sites. Stats come ONLY from the internal snapshot
 *   int mimir_core_stats_snapshot(struct mimir_stats *out);
 * in src/core/mimir_core.h, reached via tests/core/mimir_stats_j002.h
 * by linking LIBOBJS directly -- never via libmimiralloc.so (4 symbols).
 * There is NO largest-free-block, usable-size, or free-list-walk API:
 * exact external fragmentation 1-largest_free/total_free is NOT computable.
 */
#ifndef FRAGPATH_MA8_H
#define FRAGPATH_MA8_H
#include <stdint.h>
#include <stdio.h>
#include "../core/mimir_stats_j002.h"
typedef struct {
    struct mimir_stats stats;
    long rss_kb; long hwm_kb;
    uint64_t total_spans; uint64_t empty_spans; uint64_t capacity_objects;
    double retained_ratio;        /* PROXY ext-frag: bytes_cached/bytes_mapped */
    double empty_span_ratio;      /* PROXY: empty_spans/total_spans */
    double span_utilisation;      /* live_small_objects/capacity, -1 if n/a */
    double internal_overhead_cum; /* EXACT cum: (alloc-req)/req */
    double mapped_over_live;      /* PROXY: mapped/(live_span+live_mapping bytes), -1 if n/a */
    int64_t rss_gap_bytes;        /* PROXY: VmRSS*1024 - bytes_mapped (incl. non-alloc RSS) */
} ma8_frag_row;
int ma8_frag_read_rss(long *rss_kb, long *hwm_kb); /* /proc/self/status, 0 ok */
int ma8_frag_sample(ma8_frag_row *out);            /* 0 ok, -1 snapshot fail */
void ma8_frag_csv_header(FILE *out);
int ma8_frag_csv_emit(FILE *out, const char *label, uint64_t ops, const ma8_frag_row *row);
int ma8_frag_csv_sample(FILE *out, void *arena_unused, const char *label, uint64_t ops);
#endif
