/* mimir_arena.h -- TEST-ONLY stub of W4's contracted parent surface.
 *
 * [WAITING-W9] W9's real include/mimir_arena.h has not landed. This
 * file lives under tests/core/ ONLY so W11's battery can build
 * standalone; it declares exactly the W4-contracted spellings W11
 * consumes (mimir_arena_t, mimir_arena_try_charge,
 * mimir_arena_release_charge) plus create/destroy/stats for the
 * stub. It is test scaffolding, NOT W9's implementation, and must
 * never be installed or shipped as the parent surface.
 */
#ifndef MIMIR_ARENA_H_TEST_STUB
#define MIMIR_ARENA_H_TEST_STUB

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct mimir_arena mimir_arena_t;

typedef enum mimir_arena_result {
    MIMIR_ARENA_OK = 0,
    MIMIR_ARENA_OVER_CAP,
    MIMIR_ARENA_NO_MEMORY,
    MIMIR_ARENA_INVALID,
    MIMIR_ARENA_BUSY,
    MIMIR_ARENA_WRONG_ARENA
} mimir_arena_result_t;

typedef struct mimir_arena_stats {
    uint64_t cap_bytes;
    uint64_t charged_bytes;
    uint64_t high_water_bytes;
    uint64_t cap_failures;
    uint64_t live_blocks;
    uint64_t sequence;
} mimir_arena_stats_t;

mimir_arena_result_t mimir_arena_create(uint64_t cap_bytes,
                                        mimir_arena_t **out_arena);
mimir_arena_result_t mimir_arena_destroy(mimir_arena_t *arena);
mimir_arena_result_t mimir_arena_try_charge(mimir_arena_t *arena,
                                            uint64_t bytes);
mimir_arena_result_t mimir_arena_release_charge(mimir_arena_t *arena,
                                                uint64_t bytes);
mimir_arena_result_t mimir_arena_stats(mimir_arena_t *arena,
                                       mimir_arena_stats_t *out_stats);

#ifdef __cplusplus
}
#endif

#endif /* MIMIR_ARENA_H_TEST_STUB */
