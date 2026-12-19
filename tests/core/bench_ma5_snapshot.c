/* bench_ma5_snapshot.c -- MA5-W13 cost bench for the W17
 * ceilings: per-call latency of mimir_core_arena_snapshot
 * and mimir_core_arena_pressure_poll, empty arena and with
 * ~1000 live 64 B blocks in the arena. W17 method shape:
 * 2,000-iteration warmup, n=20,000 per workload, 3 reps,
 * median + p99 of per-call ns (CLOCK_MONOTONIC). Evidence
 * only; not a test. */
#define _POSIX_C_SOURCE 200809L
#include "mimir_alloc.h"
#include "mimir_arena_ma5.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
static int cmp_u64(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y ? 1 : 0;
}
static void bench(const char *label, int poll, uint32_t arena,
                  uint64_t *samples)
{
    struct mimir_arena_stats st;
    struct mimir_arena_pressure pr;
    int i;
    for (i = 0; i < 2000; i++) {
        if (poll) { (void)mimir_core_arena_pressure_poll(arena, &pr); }
        else { (void)mimir_core_arena_snapshot(arena, &st); }
    }
    for (i = 0; i < 20000; i++) {
        uint64_t t0 = now_ns();
        if (poll) { (void)mimir_core_arena_pressure_poll(arena, &pr); }
        else { (void)mimir_core_arena_snapshot(arena, &st); }
        samples[i] = now_ns() - t0;
    }
    qsort(samples, 20000, sizeof(uint64_t), cmp_u64);
    printf("%s: median %llu ns, p99 %llu ns\n", label,
           (unsigned long long)samples[10000],
           (unsigned long long)samples[19799]);
}
int main(void)
{
    static uint64_t samples[20000];
    void *blocks[1000];
    int arena = mimir_core_arena_create(0);
    int rep, i;
    if (arena <= 0) { printf("arena create failed\n"); return 1; }
    for (rep = 0; rep < 3; rep++) {
        bench("snapshot empty", 0, (uint32_t)arena, samples);
        bench("poll empty", 1, (uint32_t)arena, samples);
    }
    for (i = 0; i < 1000; i++) {
        blocks[i] = mimir_core_arena_alloc((uint32_t)arena, 64);
        if (blocks[i] == NULL) { printf("alloc failed\n"); return 1; }
    }
    for (rep = 0; rep < 3; rep++) {
        bench("snapshot 1000 live", 0, (uint32_t)arena, samples);
        bench("poll 1000 live", 1, (uint32_t)arena, samples);
    }
    for (i = 0; i < 1000; i++) { mimir_free(blocks[i]); }
    (void)mimir_core_arena_destroy((uint32_t)arena);
    return 0;
}
