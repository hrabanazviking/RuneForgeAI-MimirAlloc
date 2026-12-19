/* mimir_arena_stub.c -- TEST-ONLY parent stub (see mimir_arena.h in
 * this directory). Cap accounting only: try_charge succeeds iff
 * charged + bytes <= cap. [WAITING-W9] Not a parent implementation.
 */
#include "mimir_arena.h"

#include <stdlib.h>

struct mimir_arena {
    uint64_t cap;
    uint64_t charged;
    uint64_t high_water;
    uint64_t cap_failures;
};

mimir_arena_result_t mimir_arena_create(uint64_t cap_bytes,
                                        mimir_arena_t **out_arena)
{
    if (!out_arena || cap_bytes == 0) return MIMIR_ARENA_INVALID;
    mimir_arena_t *a = calloc(1, sizeof *a);
    if (!a) return MIMIR_ARENA_NO_MEMORY;
    a->cap = cap_bytes;
    *out_arena = a;
    return MIMIR_ARENA_OK;
}

mimir_arena_result_t mimir_arena_destroy(mimir_arena_t *a)
{
    if (!a) return MIMIR_ARENA_INVALID;
    if (a->charged > 0) return MIMIR_ARENA_BUSY;
    free(a);
    return MIMIR_ARENA_OK;
}

mimir_arena_result_t mimir_arena_try_charge(mimir_arena_t *a, uint64_t bytes)
{
    if (!a) return MIMIR_ARENA_INVALID;
    if (bytes > a->cap - a->charged) {
        a->cap_failures++;
        return MIMIR_ARENA_OVER_CAP;
    }
    a->charged += bytes;
    if (a->charged > a->high_water) a->high_water = a->charged;
    return MIMIR_ARENA_OK;
}

mimir_arena_result_t mimir_arena_release_charge(mimir_arena_t *a,
                                                uint64_t bytes)
{
    if (!a || bytes > a->charged) return MIMIR_ARENA_INVALID;
    a->charged -= bytes;
    return MIMIR_ARENA_OK;
}

mimir_arena_result_t mimir_arena_stats(mimir_arena_t *a,
                                       mimir_arena_stats_t *out)
{
    if (!a || !out) return MIMIR_ARENA_INVALID;
    out->cap_bytes = a->cap;
    out->charged_bytes = a->charged;
    out->high_water_bytes = a->high_water;
    out->cap_failures = a->cap_failures;
    out->live_blocks = 0;
    out->sequence = 0;
    return MIMIR_ARENA_OK;
}
