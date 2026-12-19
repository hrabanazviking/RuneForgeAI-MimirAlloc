/* mimir_arena_ma5.h - TEST-ONLY declarations for the MA5
 * per-arena budget / pressure-enforcement surface (crew MA5,
 * MimirAlloc MEMORY SWARM, 2026-12-18). Shape-(b) style, like
 * tests/core/mimir_budget_z079.h: NOT installed, NOT part of
 * the public surface (include/mimir_alloc.h unchanged), NOT
 * a contract. These are the governor-facing entry points the
 * MA5 design spine calls for, as being built by W11-W14:
 *   W11 arena core      - per-arena state over the banked
 *                         MIMIR_ARENA_CCD mimir_arena_slot table
 *   W12 admission       - per-arena hard budget on mapped
 *                         bytes (live + retained-cached),
 *                         equality admitted; admission sheds
 *                         own retained empty spans stop-at-
 *                         need, then refuses NULL + counter
 *   W13 snapshot        - fixed-size consistent snapshot +
 *                         pressure poll with caller thresholds
 *   W14 shed            - bounded shed returning actuals +
 *                         stop_reason
 * STATUS AT W15 WRITING TIME: none of these symbols exists
 * on origin/main 6e32708 or on any fetchable W11-W14 branch
 * (see NOTES_MA5_W15.md for the exact link error proving
 * it). This header declares the expected surface so the
 * consumer harness compiles against it the moment a sibling
 * branch lands; it declares NOTHING that exists today and
 * the harness never stubs these functions.
 */
#ifndef MIMIR_ARENA_MA5_H
#define MIMIR_ARENA_MA5_H
#include <stddef.h>
#include <stdint.h>
#define MIMIR_ARENA_MA5_SNAPSHOT_VERSION 1u
struct mimir_arena_snapshot {
    uint32_t struct_version;
    uint32_t struct_size;
    uint64_t budget_bytes;   /* configured hard budget, 0=unset */
    uint64_t mapped_bytes;   /* live + retained-cached */
    uint64_t live_bytes;
    uint64_t cached_bytes;   /* retained-cached part of mapped */
    uint64_t refused_budget; /* Q-REFUSED-BUDGET for this arena */
};
/* Configure one arena's hard budget on mapped bytes.
 * Returns 0 on success, negative on failure. */
int mimir_arena_configure(size_t arena, size_t budget_bytes);
/* Fixed-size consistent snapshot. 0 ok, negative failure. */
int mimir_arena_snapshot(size_t arena, struct mimir_arena_snapshot *out);
/* Arena allocation: NULL exactly on budget refusal (counted
 * in the snapshot's refused_budget) or ordinary failure. */
void *mimir_arena_alloc(size_t arena, size_t size);
void mimir_arena_free(size_t arena, void *ptr);
/* Pressure poll: used_basis_points = mapped*10000/budget
 * (0 when budget unset); band 0 below warn, 1 at/above warn,
 * 2 at/above shed threshold (caller-supplied, in bp). */
struct mimir_arena_pressure {
    uint32_t used_basis_points;
    uint32_t warn_basis_points;
    uint32_t shed_basis_points;
    int band;
};
int mimir_arena_pressure_poll(size_t arena, uint32_t warn_bp,
                              uint32_t shed_bp,
                              struct mimir_arena_pressure *out);
/* Bounded shed: release this arena's retained empty spans
 * until target_bytes are released or nothing releasable
 * remains; reports actuals + why it stopped. */
enum mimir_arena_shed_stop {
    MIMIR_ARENA_SHED_NEED_MET = 0,
    MIMIR_ARENA_SHED_EXHAUSTED = 1,
    MIMIR_ARENA_SHED_NOTHING_RETAINED = 2,
    MIMIR_ARENA_SHED_LOCK_FAILED = 3
};
struct mimir_arena_shed_result {
    uint64_t spans_released;
    uint64_t bytes_released;
    int stop_reason; /* enum mimir_arena_shed_stop */
};
int mimir_arena_shed(size_t arena, size_t target_bytes,
                     struct mimir_arena_shed_result *out);
#endif
