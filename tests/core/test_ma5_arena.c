/*
 * test_ma5_arena.c -- evidence test for slice MA5-W11
 * (MEMORY SWARM crew MA5, slice A: arena registry +
 * accounting core; slice notes:
 * tests/core/NOTES_MA5_W11.md).
 *
 * Run standalone via `make test-ma5-arena` (NOT part of
 * `make test`, whose composition is unchanged -- the
 * test-i003/test-j002 pattern).
 *
 * The binary links the library OBJECTS (LIBOBJS) and reads
 * the MA5 arena surface (tests/core/mimir_arena_ma5.h),
 * the J-002 snapshot and the Z-079 budget pair -- all
 * INC-E001-07 shape (b).
 *
 * Method: every workload block is LARGE (> 1024-byte
 * cutoff), so each takes the mapping path and its mapping
 * length is known exactly from the page size discovered
 * at runtime: round_up(page + size, page). Expected
 * per-arena mapped totals are accumulated by the test
 * itself from that arithmetic, never copied from a
 * snapshot. All checks run at quiescent points.
 *
 * Exit status 0 and a final "RESULT: PASS" line only if
 * every check passed. Prints only facts it observed.
 */

#define _POSIX_C_SOURCE 200809L

#include "mimir_alloc.h"
#include "mimir_arena_ma5.h"
#include "mimir_stats_j002.h"
#include "mimir_budget_z079.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int failures = 0;
static int checks = 0;

static void check(int condition, const char *label)
{
    checks++;
    printf("  [%s] %s\n", condition ? "ok" : "FAIL", label);
    if (!condition) {
        failures++;
    }
}

static void check_u64(uint64_t got, uint64_t want,
                      const char *label)
{
    checks++;
    printf("  [%s] %s (got %llu, want %llu)\n",
           got == want ? "ok" : "FAIL", label,
           (unsigned long long)got,
           (unsigned long long)want);
    if (got != want) {
        failures++;
    }
}

static uint64_t mapping_len(uint64_t page, uint64_t size)
{
    uint64_t total = page + size;
    return (total + page - 1) / page * page;
}

int main(void)
{
    long ps = sysconf(_SC_PAGESIZE);
    uint64_t page;
    struct mimir_arena_stats sa, sb, s0;
    struct mimir_stats global;
    int arena_a, arena_b, arena_c;
    void *a1, *a2, *b1, *legacy;
    uint64_t la1, la2, lb1, lleg;
    unsigned char sentinel[sizeof(struct mimir_arena_stats)];
    unsigned char before[sizeof(struct mimir_arena_stats)];

    check(ps > 0, "page size discovered");
    if (ps <= 0) {
        printf("RESULT: FAIL\n");
        return 1;
    }
    page = (uint64_t)ps;
    la1 = mapping_len(page, 200000);
    la2 = mapping_len(page, 150000);
    lb1 = mapping_len(page, 300000);
    lleg = mapping_len(page, 250000);

    /* Snapshot posture: NULL out and unknown id refuse
     * with *out untouched (J-002 posture). */
    check(mimir_core_arena_snapshot(0, NULL) == -1,
          "snapshot NULL out refused");
    memset(&sa, 0xA5, sizeof sa);
    memcpy(before, &sa, sizeof sa);
    check(mimir_core_arena_snapshot(999, &sa) == -1,
          "snapshot unknown id refused");
    check(memcmp(before, &sa, sizeof sa) == 0,
          "snapshot unknown id leaves *out untouched");
    memset(sentinel, 0xA5, sizeof sentinel);

    /* The default arena exists from the start and its
     * budget is the Z-079 scalar, in both directions. */
    check(mimir_core_arena_snapshot(0, &s0) == 0,
          "default arena snapshot ok");
    check_u64(s0.arena_id, 0, "default arena id 0");
    check(mimir_budget_set_mapped_bytes(777) == 0,
          "Z-079 setter ok");
    check(mimir_core_arena_snapshot(0, &s0) == 0,
          "default snapshot after Z-079 set");
    check_u64(s0.budget_mapped_bytes, 777,
              "arena 0 budget IS the Z-079 scalar");
    check(mimir_budget_set_mapped_bytes(0) == 0,
          "Z-079 budget unset again");
    check(mimir_core_arena_destroy(0) == -1,
          "default arena destroy refused");

    /* Create + configure. */
    arena_a = mimir_core_arena_create(0);
    arena_b = mimir_core_arena_create(1048576);
    check(arena_a > 0 && arena_b > 0 && arena_a != arena_b,
          "two arenas created with distinct ids");
    check(mimir_core_arena_configure((uint32_t)arena_b,
                                     2097152) == 0,
          "configure arena B ok");
    check(mimir_core_arena_snapshot((uint32_t)arena_b,
                                    &sb) == 0,
          "snapshot B ok");
    check_u64(sb.budget_mapped_bytes, 2097152,
              "arena B budget configured");
    check_u64(sb.headroom_bytes, 2097152,
              "arena B headroom saturating at budget");

    /* Interleaved alloc/free across two arenas + legacy. */
    a1 = mimir_core_arena_alloc((uint32_t)arena_a, 200000);
    b1 = mimir_core_arena_alloc((uint32_t)arena_b, 300000);
    a2 = mimir_core_arena_alloc((uint32_t)arena_a, 150000);
    legacy = mimir_malloc(250000);
    check(a1 != NULL && b1 != NULL && a2 != NULL &&
              legacy != NULL,
          "interleaved allocations all succeed");
    memset(a1, 0x11, 200000);
    memset(b1, 0x22, 300000);
    memset(a2, 0x33, 150000);
    memset(legacy, 0x44, 250000);

    check(mimir_core_arena_snapshot((uint32_t)arena_a,
                                    &sa) == 0,
          "snapshot A ok");
    check(mimir_core_arena_snapshot((uint32_t)arena_b,
                                    &sb) == 0,
          "snapshot B ok");
    check(mimir_core_arena_snapshot(0, &s0) == 0,
          "snapshot default ok");
    check_u64(sa.mapped_bytes, la1 + la2,
              "arena A mapped = its two mappings");
    check_u64(sa.live_mappings, 2, "arena A live mappings");
    check_u64(sa.live_bytes, la1 + la2,
              "arena A live bytes");
    check_u64(sa.cached_bytes, 0, "arena A cached empty");
    check(sb.mapped_bytes == lb1 && sb.live_mappings == 1,
          "arena B counters separate from A");
    check_u64(s0.mapped_bytes, lleg,
              "default mapped = legacy mapping only");
    check(sa.peak_mapped >= sa.mapped_bytes &&
              sb.peak_mapped >= sb.mapped_bytes,
          "peaks at least current mapped");

    /* Global reconciliation at a quiescent point: the
     * per-arena mapped totals sum to the J-002 global
     * Q-MAPPED exactly. */
    check(mimir_core_stats_snapshot(&global) == 0,
          "global J-002 snapshot ok");
    check_u64(sa.mapped_bytes + sb.mapped_bytes +
                  s0.mapped_bytes,
              global.bytes_mapped,
              "arena mapped sum reconciles with global");
    check_u64(s0.live_mappings, global.live_mappings - 3,
              "default live mappings reconcile");

    /* Free one A block: it retires to the pool, so A stays
     * mapped but moves live -> cached; B is untouched. */
    mimir_free(a1);
    check(mimir_core_arena_snapshot((uint32_t)arena_a,
                                    &sa) == 0,
          "snapshot A after free ok");
    check_u64(sa.mapped_bytes, la1 + la2,
              "A mapped unchanged by pooled free");
    check_u64(sa.live_mappings, 1, "A live mappings drop");
    check_u64(sa.cached_bytes, la1,
              "A cached = pooled mapping");
    check(mimir_core_arena_snapshot((uint32_t)arena_b,
                                    &sb) == 0 &&
              sb.mapped_bytes == lb1 &&
              sb.live_mappings == 1,
          "B untouched by A free");

    /* Destroy with live blocks: refused, nothing released. */
    check(mimir_core_arena_destroy((uint32_t)arena_a) == -1,
          "destroy A with live block refused");
    check(mimir_core_arena_snapshot((uint32_t)arena_a,
                                    &sa) == 0 &&
              sa.mapped_bytes == la1 + la2 &&
              sa.live_mappings == 1,
          "refused destroy released nothing");

    /* Shed leg: free B's block (pooled), then a full
     * public trim releases every pooled mapping through
     * the existing release path -- the per-arena shed
     * counters must move by exactly the pooled lengths. */
    mimir_free(b1);
    check(mimir_trim(0) == 1, "full trim released pooled");
    check(mimir_core_arena_snapshot((uint32_t)arena_b,
                                    &sb) == 0,
          "snapshot B after trim ok");
    check_u64(sb.shed_bytes, lb1, "B shed bytes = its pooled mapping");
    check_u64(sb.shed_events, 1, "B shed events");
    check_u64(sb.mapped_bytes, 0, "B mapped drained by shed");
    check(mimir_core_arena_snapshot((uint32_t)arena_a,
                                    &sa) == 0 &&
              sa.shed_bytes == la1 && sa.cached_bytes == 0 &&
              sa.mapped_bytes == la2,
          "A shed counted its pooled mapping too");

    /* Free everything, then destroy the empty arenas:
     * their retained (pooled) bytes are released. */
    mimir_free(a2);
    check(mimir_core_arena_destroy((uint32_t)arena_a) == 0,
          "destroy empty A ok");
    memset(&sa, 0xA5, sizeof sa);
    memcpy(before, &sa, sizeof sa);
    check(mimir_core_arena_snapshot((uint32_t)arena_a,
                                    &sa) == -1 &&
              memcmp(before, &sa, sizeof sa) == 0,
          "destroyed arena snapshot refused, out untouched");
    check(mimir_core_arena_destroy((uint32_t)arena_b) == 0,
          "destroy empty B ok");

    /* After the destroys, only the legacy mapping (now
     * freed, pooled under the default arena) remains:
     * default totals reconcile with the global snapshot. */
    mimir_free(legacy);
    check(mimir_core_arena_snapshot(0, &s0) == 0,
          "final default snapshot ok");
    check(mimir_core_stats_snapshot(&global) == 0,
          "final global snapshot ok");
    check_u64(s0.mapped_bytes, global.bytes_mapped,
              "default mapped reconciles with global");
    check_u64(s0.live_mappings, global.live_mappings,
              "default live mappings reconcile with global");
    /* Default cached identity: the pooled legacy mapping.
     * (Global bytes_cached is span-only per J-002 and this
     * workload made no spans, so it must read 0 here.) */
    check_u64(global.bytes_cached, 0,
              "global cached is span-only, none made");
    check_u64(s0.cached_bytes, lleg,
              "default cached = pooled legacy mapping");
    (void)lb1;

    /* A fresh arena with no traffic destroys cleanly. */
    arena_c = mimir_core_arena_create(12345);
    check(arena_c > 0, "arena C created");
    check(mimir_core_arena_destroy((uint32_t)arena_c) == 0,
          "destroy untouched C ok");

    printf("checks=%d failures=%d\n", checks, failures);
    printf("RESULT: %s\n", failures == 0 ? "PASS" : "FAIL");
    return failures == 0 ? 0 : 1;
}
