/* mimir_spill.h -- MimirAlloc KV host-spill arena surface (MA4, W11).
 *
 * Contract: W6_KVSPILL_CONTRACT.md (MA4-W6). Separate integration
 * surface per W7 Q7: NOT added to libmimiralloc's version script;
 * the exactly-4-exports invariant of the existing library is
 * untouched. Not a stable ABI.
 *
 * Parent composition (W6 COMP-02, FR-1): the parent type and charge
 * calls are W4's contracted spellings from mimir_arena.h --
 * mimir_arena_t, mimir_arena_try_charge / mimir_arena_release_charge.
 * [WAITING-W9] W9's mimir_arena.h has not landed yet; this header
 * only forward-declares the parent type and the spill TU consumes
 * the two charge calls. The full parent header is included by
 * callers that create parent arenas.
 *
 * Failure rule (W6 FAIL-01): on any failure return, no charge lands
 * or is released (except the eviction callback's own frees), no
 * block changes state, and no out-parameter is modified.
 */
#ifndef MIMIR_SPILL_H
#define MIMIR_SPILL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct mimir_arena mimir_arena_t; /* W4 parent, opaque here */

typedef struct mimir_spill_arena mimir_spill_arena_t; /* opaque */

typedef struct {
    uint32_t index;
    uint32_t generation; /* 12-bit arena tag || 20-bit slot counter */
} mimir_spill_block_t;

#define MIMIR_SPILL_BLOCK_INVALID ((mimir_spill_block_t){ UINT32_MAX, 0u })

/* MAP-01: every mapped block base satisfies this alignment. */
#define MIMIR_SPILL_BLOCK_ALIGNMENT ((uint64_t)2 * 1024 * 1024)

typedef enum mimir_spill_result {
    MIMIR_SPILL_OK = 0,
    MIMIR_SPILL_OVER_CAP,
    MIMIR_SPILL_FULL_ALL_PINNED,
    MIMIR_SPILL_HOST_OOM,
    MIMIR_SPILL_INVALID,
    MIMIR_SPILL_NOT_FOUND,
    MIMIR_SPILL_PINNED,
    MIMIR_SPILL_MAPPED,
    MIMIR_SPILL_BUSY,
    MIMIR_SPILL_WRONG_ARENA
} mimir_spill_result_t;

/* Pin ownership (FREEZE-E1-2.2, E4-AMEND implemented mechanism).
 * A pin owner is an opaque, caller-chosen 64-bit token. The token
 * is a capability: presenting it IS the proof of ownership -- the
 * arena stores it verbatim, never interprets it, and compares it
 * exactly. MIMIR_SPILL_PIN_OWNER_NONE (0) is not an owner: pin or
 * unpin with it fails MIMIR_SPILL_INVALID and changes nothing.
 * mimir_spill_block_pin(arena, block, owner) increments ONLY that
 * owner's per-block sub-count; mimir_spill_block_unpin(arena,
 * block, owner) decrements ONLY that owner's sub-count, and fails
 * MIMIR_SPILL_INVALID (total pin count unchanged) when the named
 * owner holds no pin on the block. A block's total pin count is
 * the sum of its owners' sub-counts; eviction/free treat the
 * total exactly as before (PIN-01..03 as qualified by
 * FREEZE-E1-2.2). At most MIMIR_SPILL_MAX_PIN_OWNERS distinct
 * owners may hold pins on one block at once; a pin by a further
 * distinct owner fails MIMIR_SPILL_INVALID, count unchanged.
 * The eviction callback receives no owner's token from the arena,
 * so it cannot unpin another owner's pin; if the callback itself
 * pinned a block earlier (outside the callback) under its own
 * token, it may unpin exactly that pin by presenting that token. */
typedef uint64_t mimir_spill_pin_owner_t;
#define MIMIR_SPILL_PIN_OWNER_NONE ((mimir_spill_pin_owner_t)0)
#define MIMIR_SPILL_MAX_PIN_OWNERS 8u

typedef enum mimir_spill_hint {
    MIMIR_SPILL_HINT_NONE = 0,
    MIMIR_SPILL_HINT_COLD,
    MIMIR_SPILL_HINT_WARM,
    MIMIR_SPILL_HINT_EVICT_FIRST
} mimir_spill_hint_t;

/* Callback contract (W6 CB-01..CB-07, FR-4): invoked at most once
 * per failing alloc/demote, only when at least one evictable block
 * exists. `evictable` handles are passed oldest-first (order carries
 * recency); owner tags are reachable inside the callback via
 * mimir_spill_block_info / mimir_spill_stats (queries are permitted).
 * Mutating re-entry is free/unpin only (unpin only with the
 * caller's own pin-owner token, FREEZE-E1-2.2); alloc/demote/evict_oldest/
 * set_cap/destroy/pin/map/write/read/touch/advise/promote from
 * inside the callback return MIMIR_SPILL_INVALID. Return OK to
 * request the single retry; report bytes actually freed via
 * out_bytes_freed_by_caller. */
typedef mimir_spill_result_t (*mimir_spill_evict_fn)(
    void *ctx, mimir_spill_arena_t *arena,
    uint64_t bytes_needed,
    const mimir_spill_block_t *evictable,
    size_t evictable_count,
    uint64_t *out_bytes_freed_by_caller);

typedef struct mimir_spill_config {
    uint64_t block_bytes;         /* multiple of 2 MiB, > 0 */
    uint64_t block_count;         /* > 0 */
    uint64_t cap_bytes;           /* > 0, <= block_count*block_bytes */
    uint64_t owner_tag_namespace; /* recorded, uninterpreted (U-KVS-06) */
} mimir_spill_config_t;

typedef struct mimir_spill_stats {
    uint64_t cap_bytes;
    uint64_t charged_bytes; /* == live_blocks * block_bytes */
    uint64_t peak_charged_bytes;
    uint64_t live_blocks;
    uint64_t pinned_blocks;
    uint64_t pinned_bytes; /* <= charged_bytes */
    uint64_t mapped_blocks;
    uint64_t cap_failures;
    uint64_t full_all_pinned_failures;
    uint64_t eviction_callbacks;
    uint64_t evicted_blocks;
    uint64_t evicted_bytes;
    uint64_t demote_count, demote_bytes;
    uint64_t promote_count, promote_bytes;
} mimir_spill_stats_t;

/* FR-3: defined per W6 STATS-03 rows. */
typedef struct mimir_spill_block_info {
    uint32_t live;          /* 1 when the handle names a live block */
    uint32_t pin_count;
    uint32_t map_count;
    uint32_t reserved;
    uint64_t owner_tag;
    mimir_spill_hint_t hint;
    uint64_t recency;       /* arena sequence stamp; larger = newer */
    uint64_t written_bytes; /* FR-2: arena-tracked written length */
    uint32_t pin_owner_count; /* E4-AMEND: distinct owners holding
                                 pins on this block (0..8) */
    uint32_t reserved2;
} mimir_spill_block_info_t;

mimir_spill_result_t mimir_spill_arena_create(
    mimir_arena_t *parent, const mimir_spill_config_t *config,
    mimir_spill_arena_t **out_arena);
mimir_spill_result_t mimir_spill_arena_destroy(mimir_spill_arena_t *arena);
mimir_spill_result_t mimir_spill_arena_set_cap(mimir_spill_arena_t *arena,
                                               uint64_t new_cap_bytes);

mimir_spill_result_t mimir_spill_block_alloc(mimir_spill_arena_t *arena,
                                             uint64_t owner_tag,
                                             mimir_spill_block_t *out_block);
mimir_spill_result_t mimir_spill_block_free(mimir_spill_arena_t *arena,
                                            mimir_spill_block_t block);
mimir_spill_result_t mimir_spill_block_pin(mimir_spill_arena_t *arena,
                                           mimir_spill_block_t block,
                                           mimir_spill_pin_owner_t owner);
mimir_spill_result_t mimir_spill_block_unpin(mimir_spill_arena_t *arena,
                                             mimir_spill_block_t block,
                                             mimir_spill_pin_owner_t owner);
mimir_spill_result_t mimir_spill_block_map(mimir_spill_arena_t *arena,
                                           mimir_spill_block_t block,
                                           void **out_ptr, uint64_t *out_len);
mimir_spill_result_t mimir_spill_block_unmap(mimir_spill_arena_t *arena,
                                             mimir_spill_block_t block);
mimir_spill_result_t mimir_spill_block_write(mimir_spill_arena_t *arena,
                                             mimir_spill_block_t block,
                                             uint64_t offset, const void *src,
                                             uint64_t len);
mimir_spill_result_t mimir_spill_block_read(mimir_spill_arena_t *arena,
                                            mimir_spill_block_t block,
                                            uint64_t offset, void *dst,
                                            uint64_t len);

mimir_spill_result_t mimir_spill_demote(mimir_spill_arena_t *arena,
                                        uint64_t owner_tag, const void *src,
                                        uint64_t len,
                                        mimir_spill_block_t *out_block);
mimir_spill_result_t mimir_spill_promote(mimir_spill_arena_t *arena,
                                         mimir_spill_block_t block, void *dst,
                                         uint64_t dst_capacity,
                                         uint64_t *out_len);

mimir_spill_result_t mimir_spill_block_touch(mimir_spill_arena_t *arena,
                                             mimir_spill_block_t block);
mimir_spill_result_t mimir_spill_block_advise(mimir_spill_arena_t *arena,
                                              mimir_spill_block_t block,
                                              mimir_spill_hint_t hint);
mimir_spill_result_t mimir_spill_evict_oldest(mimir_spill_arena_t *arena,
                                              uint64_t bytes_target,
                                              uint64_t *out_freed_bytes,
                                              uint64_t *out_freed_blocks);

mimir_spill_result_t mimir_spill_set_eviction_callback(
    mimir_spill_arena_t *arena, mimir_spill_evict_fn fn, void *ctx);

mimir_spill_result_t mimir_spill_stats(mimir_spill_arena_t *arena,
                                       mimir_spill_stats_t *out_stats);
mimir_spill_result_t mimir_spill_block_info(mimir_spill_arena_t *arena,
                                            mimir_spill_block_t block,
                                            mimir_spill_block_info_t *out_info);

#ifdef __cplusplus
}
#endif

#endif /* MIMIR_SPILL_H */
