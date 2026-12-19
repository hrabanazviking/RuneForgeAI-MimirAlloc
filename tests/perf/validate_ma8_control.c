/* validate_ma8_control.c - MA8-S3 (W13) control-backend validation.
 * Implements the backend-switch contract of MA8_W7_HARNESS_DESIGN.md
 * section 1.2 exactly: ONE binary, backend chosen at runtime from
 * --backend <mimiralloc|system> via a function-pointer table.
 * MimirAlloc does not interpose standard names, so both legs live in
 * one process image with zero symbol collision; the mimir leg links
 * LIBOBJS (production objects), the system leg is libc malloc/free/
 * calloc/realloc (glibc 2.36 on the grounded Pi). No LD_PRELOAD.
 *
 * Runs one fixed tiny deterministic pattern (splitmix64, fixed seed;
 * op sequence depends only on the seed - never addresses/time/backend)
 * and prints a canonical TRACE. Both legs MUST produce byte-identical
 * TRACE lines (except the align16 column, which is backend truth and
 * is reported, not asserted). A TRACE difference in sizes, op order,
 * result class, touch checksum, or live accounting is a methodology
 * bug in the harness design, not an allocator result.
 *
 * Timing parity: every allocator call is bracketed by exactly two
 * clock_gettime(CLOCK_MONOTONIC_RAW) calls (methodology section 4.1);
 * the program counts them and asserts clock_calls == 2*timed_ops in
 * both legs. Latency sum is printed for smoke only - this program
 * validates methodology; its numbers back NO performance claim.
 *
 * PROBE lines exercise edge semantics where the backends are known
 * to differ (see MA8_W13_CONTROL.md): malloc(0), realloc(ptr,0),
 * calloc overflow errno, alignment census, usable-size rounding,
 * telemetry shape. PROBE differences are expected and classified;
 * the harness hard rules (W7 section 8.4) keep them out of workloads.
 */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#include <malloc.h> /* glibc leg telemetry + malloc_usable_size */
#include "mimir_alloc.h"

struct backend {
    const char *name;
    void *(*alloc)(size_t);
    void (*dealloc)(void *);
    void *(*calloc_)(size_t, size_t);
    void *(*realloc_)(void *, size_t);
    size_t (*usable)(const void *);
};
static size_t sys_usable(const void *p) { return malloc_usable_size((void *)p); }
static const struct backend BE_MIMIR = {
    "mimiralloc", mimir_malloc, mimir_free, mimir_calloc, mimir_realloc,
    mimir_usable_size
};
static const struct backend BE_SYSTEM = {
    "system", malloc, free, calloc, realloc, sys_usable
};

static uint64_t rng_state;
static uint64_t rng_next(void)
{
    uint64_t z = (rng_state += UINT64_C(0x9E3779B97F4A7C15));
    z = (z ^ (z >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94D049BB133111EB);
    return z ^ (z >> 31);
}

static uint64_t clock_calls;
static uint64_t now_raw_ns(void)
{
    struct timespec ts;
    clock_calls++;
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

/* touch: first/middle/last byte write+readback, identical both legs */
static unsigned touch(void *p, size_t n, unsigned seed)
{
    unsigned char *b = (unsigned char *)p;
    if (n == 0) return 0;
    b[0] = (unsigned char)(seed & 0xFFu);
    b[n / 2] = (unsigned char)((seed >> 4) & 0xFFu);
    b[n - 1] = (unsigned char)((seed >> 8) & 0xFFu);
    return (unsigned)(b[0] ^ b[n / 2] ^ b[n - 1]);
}

/* mimir small classes (<=1024, cutoff MIMIR_SMALL_CUTOFF=1024 on
 * origin/main), the 1024/1025 boundary, and large sizes straddling
 * glibc's default M_MMAP_THRESHOLD (131072). Size 0 and realloc-to-0
 * are NOT in the timed pattern (W7 section 8.4 rule 2). */
static const size_t sizes[] = {
    16, 32, 48, 64, 80, 96, 112, 128, 160, 192, 224, 256,
    320, 384, 448, 512, 640, 768, 896, 1024,
    1025, 2048, 8192, 16384, 65536, 131072, 262144, 1048576
};
#define NSIZES (sizeof(sizes) / sizeof(sizes[0]))
#define SLOTS 32
#define ITERS 512
static void *slot_ptr[SLOTS];
static size_t slot_sz[SLOTS];

int main(int argc, char **argv)
{
    const struct backend *be;
    uint64_t chk = 0, lat_sum = 0, timed_ops = 0, live_bytes = 0;
    long live_blocks = 0;
    int seq = 0, i;
    static const char *env_names[] = {
        "MALLOC_ARENA_MAX", "MALLOC_MMAP_THRESHOLD_", "MALLOC_MMAP_MAX_",
        "MALLOC_TRIM_THRESHOLD_", "MALLOC_TOP_PAD_", "MALLOC_PERTURB_",
        "MALLOC_CHECK_", "MALLOC_TRACE", "GLIBC_TUNABLES", "LD_PRELOAD",
        NULL
    };
    if (argc != 3 || strcmp(argv[1], "--backend") != 0) {
        fprintf(stderr, "usage: %s --backend <mimiralloc|system>\n", argv[0]);
        return 2;
    }
    if (strcmp(argv[2], "mimiralloc") == 0) be = &BE_MIMIR;
    else if (strcmp(argv[2], "system") == 0) be = &BE_SYSTEM;
    else { fprintf(stderr, "unknown backend %s\n", argv[2]); return 2; }

    printf("LEG %s\n", be->name);
    for (i = 0; env_names[i]; i++) {
        const char *v = getenv(env_names[i]);
        printf("ENV %s=%s\n", env_names[i], v ? v : "<unset>");
    }

    /* ================= main timed pattern (TRACE) ================= */
    rng_state = UINT64_C(0xA8115EED);
    memset(slot_ptr, 0, sizeof(slot_ptr));
    memset(slot_sz, 0, sizeof(slot_sz));
    for (i = 0; i < ITERS; i++) {
        int s = i % SLOTS;
        uint64_t r = rng_next();
        if (slot_ptr[s]) {
            uint64_t t0 = now_raw_ns();
            be->dealloc(slot_ptr[s]);
            uint64_t t1 = now_raw_ns();
            lat_sum += t1 - t0; timed_ops++;
            live_blocks--; live_bytes -= slot_sz[s];
            printf("TRACE %d free %zu ok %ld %llu\n", seq++, slot_sz[s],
                   live_blocks, (unsigned long long)live_bytes);
            slot_ptr[s] = NULL; slot_sz[s] = 0;
        }
        {
            size_t n = sizes[r % NSIZES];
            uint64_t t0 = now_raw_ns();
            void *p = (r & 0x100) ? be->calloc_(1, n) : be->alloc(n);
            uint64_t t1 = now_raw_ns();
            lat_sum += t1 - t0; timed_ops++;
            if (!p) {
                printf("TRACE %d alloc %zu NULL %ld %llu\n", seq++, n,
                       live_blocks, (unsigned long long)live_bytes);
                continue;
            }
            chk += touch(p, n, (unsigned)i);
            slot_ptr[s] = p; slot_sz[s] = n;
            live_blocks++; live_bytes += n;
            printf("TRACE %d alloc %zu ok a16=%d c=%u %ld %llu\n", seq++, n,
                   (int)((uintptr_t)p % 16 == 0), (unsigned)(chk & 0xFF),
                   live_blocks, (unsigned long long)live_bytes);
        }
        if ((i % 7) == 3 && slot_ptr[s]) {
            size_t n2 = sizes[(r >> 8) % NSIZES];
            uint64_t t0 = now_raw_ns();
            void *q = be->realloc_(slot_ptr[s], n2);
            uint64_t t1 = now_raw_ns();
            lat_sum += t1 - t0; timed_ops++;
            if (q) {
                chk += touch(q, n2, (unsigned)(i + 999));
                live_bytes = live_bytes - slot_sz[s] + n2;
                slot_ptr[s] = q; slot_sz[s] = n2;
                printf("TRACE %d realloc %zu ok a16=%d c=%u %ld %llu\n",
                       seq++, n2, (int)((uintptr_t)q % 16 == 0),
                       (unsigned)(chk & 0xFF), live_blocks,
                       (unsigned long long)live_bytes);
            } else {
                printf("TRACE %d realloc %zu NULL c=%u %ld %llu\n", seq++,
                       n2, (unsigned)(chk & 0xFF), live_blocks,
                       (unsigned long long)live_bytes);
            }
        }
    }
    for (i = 0; i < SLOTS; i++)
        if (slot_ptr[i]) { be->dealloc(slot_ptr[i]); slot_ptr[i] = NULL; }
    printf("TRACE_END ops=%d checksum=%llu timed_ops=%llu "
           "clock_calls=%llu lat_sum_ns=%llu\n", seq,
           (unsigned long long)chk, (unsigned long long)timed_ops,
           (unsigned long long)clock_calls, (unsigned long long)lat_sum);
    if (clock_calls != 2 * timed_ops)
        printf("PARITY_FAIL clock_calls != 2*timed_ops\n");

    /* ================= edge-semantics PROBEs ====================== */
    {
        void *z = be->alloc(0);
        printf("PROBE malloc0 result=%s\n", z ? "nonnull" : "null");
        if (z) be->dealloc(z);
    }
    {
        void *p = be->alloc(64);
        void *q = be->realloc_(p, 0);
        /* glibc: realloc(p,0) FREES p, returns NULL.
         * mimir (U-12 SETTLED, header on origin/main): returns NULL,
         * p stays LIVE and caller-owned (deviation recorded D-013).
         * A workload that reallocs to 0 diverges in live-set, leak,
         * and every later latency - hence W7 section 8.4 rule 2. */
        printf("PROBE realloc0 result=%s original_live=%s\n",
               q ? "nonnull" : "null",
               be == &BE_MIMIR ? "yes" : "no");
        if (be == &BE_MIMIR && p) be->dealloc(p);
        (void)q;
    }
    {
        errno = 0;
        void *o = be->calloc_(SIZE_MAX / 2 + 1, 4);
        printf("PROBE calloc_overflow result=%s errno_set=%s\n",
               o ? "nonnull" : "null", errno != 0 ? "yes" : "no");
        if (o) be->dealloc(o);
    }
    {
        unsigned char *c = (unsigned char *)be->calloc_(64, 1);
        int zeroed = 1, k;
        if (c) { for (k = 0; k < 64; k++) if (c[k]) zeroed = 0; }
        printf("PROBE calloc_zeroed %s\n", (c && zeroed) ? "yes" : "no");
        if (c) be->dealloc(c);
    }
    be->dealloc(NULL);
    printf("PROBE free_null ok\n");
    {
        int aligned16 = 0, total = 0, k;
        uint64_t usable_sum = 0;
        for (k = 0; k < 20; k++) {
            void *p = be->alloc(sizes[k]);
            if (p) {
                total++;
                if ((uintptr_t)p % 16 == 0) aligned16++;
                usable_sum += be->usable(p);
                be->dealloc(p);
            }
        }
        printf("PROBE align16_small %d/%d usable_sum_small=%llu "
               "requested_sum_small=%d\n", aligned16, total,
               (unsigned long long)usable_sum,
               16+32+48+64+80+96+112+128+160+192+224+256+320+384+448+512+640+768+896+1024);
    }

    /* ================= telemetry asymmetry ======================== */
    if (be == &BE_SYSTEM) {
        struct mallinfo2 mi = mallinfo2();
        printf("TELEMETRY arena=%llu ordblks=%llu fordblks=%llu "
               "uordblks=%llu keepcost=%llu hblks=%llu hblkhd=%llu\n",
               (unsigned long long)mi.arena, (unsigned long long)mi.ordblks,
               (unsigned long long)mi.fordblks,
               (unsigned long long)mi.uordblks,
               (unsigned long long)mi.keepcost,
               (unsigned long long)mi.hblks,
               (unsigned long long)mi.hblkhd);
        printf("TELEMETRY largest_free_block=UNSUPPORTED "
               "(mallinfo2 reports fordblks total only)\n");
    } else {
        struct mimir_stats_v1 st;
        memset(&st, 0, sizeof(st));
        if (mimir_stats_snapshot(&st) == 0)
            printf("TELEMETRY mapped=%llu retained_bytes=%llu "
                   "peak_mapped=%llu live_span_bytes=%llu "
                   "live_mapping_bytes=%llu "
                   "largest_free_block=UNSUPPORTED "
                   "(no such field in mimir_stats_v1)\n",
                   (unsigned long long)st.bytes_mapped,
                   (unsigned long long)st.bytes_cached,
                   (unsigned long long)st.peak_mapped,
                   (unsigned long long)st.live_span_bytes,
                   (unsigned long long)st.live_mapping_bytes);
        else
            printf("TELEMETRY stats_snapshot FAILED\n");
    }
    printf("DONE leg=%s\n", be->name);
    return 0;
}
