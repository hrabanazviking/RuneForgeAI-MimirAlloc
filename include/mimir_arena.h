/* mimir_arena.h -- MimirAlloc budget arena surface (MA4-W9).
 *
 * Contract: hidden MA4 deliverable W4_ARENA_CONTRACT.md governs;
 * where code and contract disagree, the contract wins and the
 * friction is recorded in tests/core/NOTES_MA4_ARENA_W9.md.
 * Separate header per W4 S2.0: include/mimir_alloc.h declares
 * exactly four symbols and is untouched. Not a stable ABI; no
 * ABI version assigned. errno is NOT promised by any row.
 *
 * Result classes distinguish OVER_CAP (cap is the cause) from
 * NO_MEMORY (host allocation failed) from INVALID (bad
 * argument / checked-arithmetic overflow) -- W4 S2, W7 A5.
 * cap == 0 is rejected at create and at set_cap: a zero cap is
 * never unlimited, never a platform default. This surface
 * offers NO unlimited mode in v1 (W4 MA-ARENA-002: an arena
 * holds a positive cap at every instant of its life), which
 * deletes Ugla's StateLedger cap==0 => always-succeeds defect
 * (ledger.hpp TryCharge) by construction.
 *
 * Accounting basis (FREEZE-E1-7.1/7.2/7.3, replacing
 * MA-ARENA-004): caps charge PROJECTED MAPPED COST, not
 * requested bytes. Charged bytes are the arena's mapped
 * bytes (live mappings + live spans + retained spans +
 * pooled mappings, the MA5 four-term quantity) plus
 * outstanding try-charge claims. A fresh large mapping
 * charges its full page-rounded mapping length (reserve
 * page included); a fresh small-path span charges the
 * whole span page; reuse of already-mapped backing charges
 * 0. Admission judges charged + full projected cost <=
 * cap (equality admitted), after reclaim of the arena's
 * own cached backing. realloc grow is judged at the full
 * projected cost of the new block. try_charge bytes are a
 * caller-projected mapped-cost amount.
 *
 * Thread safety (MA-ARENA-050): every call is safe from any
 * thread. The arena layer has ONE mutex of its own, distinct
 * from the core's global lock; the cap check and its charge
 * are one atomic act under that mutex (no hook-side pre-check,
 * no TOCTOU window). The arena mutex is always acquired
 * BEFORE the core global lock (inside mimir_core_*), never
 * the reverse; the core never calls into this layer.
 * No async-signal-safety is claimed (MA-ARENA-051).
 * Fork-safety (ALLFIX-ATFORK): this layer registers its own
 * pthread_atfork triple at load; prepare takes g_arena_lock
 * (before the core global lock, per the lock order above),
 * parent releases it, and the child reinitialises it in
 * place with the registry and all arena records preserved,
 * so arenas remain usable in the child. Design:
 * tests/core/NOTES_ALLFIX_ATFORK.md hazard 3.
 */
#ifndef MIMIR_ARENA_H
#define MIMIR_ARENA_H

#include <stddef.h>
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

typedef struct mimir_arena_stats_ma4 { /* E6 (MA10-R5): tag renamed - MA5 Wave 2 owns struct mimir_arena_stats in mimir_core.h; this is a distinct facade struct, typedef name unchanged */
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
void *mimir_arena_alloc(mimir_arena_t *arena, size_t size);
void *mimir_arena_alloc_aligned(mimir_arena_t *arena, size_t size,
                                size_t alignment);
void *mimir_arena_calloc(mimir_arena_t *arena, size_t nmemb, size_t size);
void *mimir_arena_realloc(mimir_arena_t *arena, void *ptr, size_t new_size);
mimir_arena_result_t mimir_arena_free(mimir_arena_t *arena, void *ptr);
mimir_arena_result_t mimir_arena_try_charge(mimir_arena_t *arena,
                                            uint64_t bytes);
mimir_arena_result_t mimir_arena_release_charge(mimir_arena_t *arena,
                                                uint64_t bytes);
mimir_arena_result_t mimir_arena_set_cap(mimir_arena_t *arena,
                                         uint64_t new_cap);
mimir_arena_result_t mimir_arena_get_cap(mimir_arena_t *arena,
                                         uint64_t *out_cap);
mimir_arena_result_t mimir_arena_stats(mimir_arena_t *arena,
                                       mimir_arena_stats_t *out_stats);
mimir_arena_result_t mimir_arena_reset_high_water(mimir_arena_t *arena);
mimir_arena_result_t mimir_arena_last_error(void);

/* ---- MA5 seam (W8): ma_arena_stats_t, exactly as specified ----
 * used_bytes / cap_bytes / high_water_bytes / pinned_bytes /
 * alloc_failures / shed_bytes_total / arena_id / flags /
 * sequence. pinned_bytes and shed_bytes_total are 0 in this
 * slice: pin (S10) and shed execution (S9) are MA5-seam
 * controls not implemented by W9; no policy lives here. */
typedef struct ma_arena_stats {
    uint64_t used_bytes;
    uint64_t cap_bytes;
    uint64_t high_water_bytes;
    uint64_t pinned_bytes;
    uint64_t alloc_failures;
    uint64_t shed_bytes_total;
    uint32_t arena_id;
    uint32_t flags;
    uint64_t sequence;
} ma_arena_stats_t;

typedef struct mimir_arena ma_arena_t;

/* W8 shape: 0 on success, -1 on invalid arena_id / NULL out. */
int ma_arena_get_stats(uint32_t arena_id, ma_arena_stats_t *out);
int ma_arena_get_stats_for(const ma_arena_t *arena, ma_arena_stats_t *out);
uint32_t ma_arena_id(const ma_arena_t *arena);

/* ---- W13 compatibility aliases (status-returning, out-pointer
 * shape, as declared in w13_tests/test_ma4_arena_core.c).
 * NOTE: w13's test-local stats struct (cap/charged/peak_charged/
 * cap_failures) is NOT ma_arena_stats_t above; ma_arena_stats()
 * below fills exactly that 4-field layout and is declared only
 * here with its own struct type to avoid the name collision.
 * Friction recorded in the W9 notes. */
typedef enum ma_result {
    MA_OK = 0, MA_ERR_INVALID, MA_ERR_OVER_CAP, MA_ERR_OOM, MA_ERR_STATE
} ma_result_t;
typedef struct ma_arena_stats_w13 {
    uint64_t cap, charged, peak_charged, cap_failures;
} ma_arena_stats_w13_t;
ma_result_t ma_arena_create(uint64_t cap, ma_arena_t **out);
ma_result_t ma_arena_destroy(ma_arena_t *arena);
ma_result_t ma_arena_alloc(ma_arena_t *arena, uint64_t size, void **out);
ma_result_t ma_arena_free(ma_arena_t *arena, void *ptr);
ma_result_t ma_arena_realloc(ma_arena_t *arena, void *ptr,
                             uint64_t new_size, void **out);
ma_result_t ma_arena_set_cap(ma_arena_t *arena, uint64_t new_cap);
ma_result_t ma_arena_stats(ma_arena_t *arena, ma_arena_stats_w13_t *out);

#ifdef __cplusplus
}
#endif
#endif /* MIMIR_ARENA_H */
