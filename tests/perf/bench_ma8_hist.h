#ifndef BENCH_MA8_HIST_H
#define BENCH_MA8_HIST_H
#include <stdint.h>
#include <stddef.h>
/* Log-linear histogram: 64 octaves x 32 sub-buckets = 2048 (W7 S2.3) */
#define MA8_HIST_BUCKETS 2048
struct ma8_lat {
    uint64_t n, min_ns, max_ns; unsigned __int128 sum_ns;
    uint64_t argmax_seq, argmax_ts, argmax_size;
    uint64_t nulls;
    uint64_t *hist;   /* MA8_HIST_BUCKETS, preallocated or NULL in array mode */
    uint64_t *arr; size_t arr_cap, arr_n; /* array mode */
};
void ma8_lat_init(struct ma8_lat *l, uint64_t *hist, uint64_t *arr, size_t arr_cap);
void ma8_lat_record(struct ma8_lat *l, uint64_t lat, uint64_t seq, uint64_t ts, uint64_t size, int is_null);
uint64_t ma8_hist_bucket_upper(int idx);
uint64_t ma8_lat_percentile(struct ma8_lat *l, double p); /* nearest-rank; hist: bucket upper bound */
int ma8_hist_idx(uint64_t v);
#endif
