#ifndef BENCH_MA8_STATS_H
#define BENCH_MA8_STATS_H
#include "bench_ma8_core.h"
#include <stdint.h>
uint64_t ma8_rss_bytes(uint64_t page_size); /* /proc/self/statm field2 x page */
int ma8_mimir_stats_snapshot(struct ma8_stats_out *out); /* LIBOBJS route via mimir_stats_j002.h */
#endif
