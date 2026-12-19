/* mimir_ma4_surface.h - TEST-ONLY declarations for MA4.
 *
 * Slice MA4-W12 (contract tests): the contract surface of
 * the Ugla integration facilities - budget arenas
 * (Surface A), the state-page pool (Surface B), and the
 * KV host-spill arena (Surface C) - as specified by the
 * shared interface note (W7: A1-A7, B1-B6, C1-C6, with
 * the Q1/Q5/Q9 defaults) and the mandatory case checklist
 * in the contract-style recon (W3 section 4.2).
 *
 * STATUS: the three contract documents this header is
 * written against (W4 arena, W5 page-pool, W6 KV-spill)
 * had NOT landed when this suite was written; the clause
 * inventory in NOTES_MA4.md is a scaffold derived from
 * W7 + W3, marked as such. No implementation of any
 * symbol below exists in this tree. That is expected:
 * contract-first means the tests are written against the
 * contracts, and the suites report the surface absent
 * (planned checks failed, never passed) until W9/W10/W11
 * land an implementation.
 *
 * This header lives under tests/contract/ on purpose. It
 * is NOT installed, NOT part of the public surface
 * (include/mimir_alloc.h declares the public entry
 * points; the MA4 packaging default, W7 Q7, is a separate
 * integration surface that does not touch the existing
 * library's export list), and NOT an ABI: it is the
 * INC-E001-07 shape (b) test-only redeclaration pattern
 * used by every internal surface in this tree (see
 * mimir_batch_z092.h). The runner (run_ma4.sh) proves
 * the negative: nm -D on libmimiralloc.so shows no
 * mimir_arena_* / mimir_pagepool_* / mimir_region_* /
 * mimir_spill_* name.
 *
 * Failure vocabulary (W7 Q9 default: a distinct result
 * type on the new surface, because the governor must
 * react differently to "shed" vs "die"): every call
 * returns one of the mimir_ma4_result values below.
 * AT_CAP, OS_FAILURE and INVALID are distinct values and
 * the suites assert that observably, per facility.
 */
#ifndef MIMIR_MA4_SURFACE_H
#define MIMIR_MA4_SURFACE_H

#include <stddef.h>
#include <stdint.h>

enum mimir_ma4_result {
    MIMIR_MA4_OK         = 0, /* success                          */
    MIMIR_MA4_AT_CAP     = 1, /* refused: hard cap / capacity     */
    MIMIR_MA4_OS_FAILURE = 2, /* refused: OS / host failure       */
    MIMIR_MA4_INVALID    = 3, /* refused: invalid argument/handle */
    MIMIR_MA4_IN_USE     = 4, /* refused: live blocks outstanding */
    MIMIR_MA4_NOT_FOUND  = 5  /* refused: no such key / block     */
};

/* ------------------------------------------------------------------ */
/* Surface A - budget arena (W7 section 1.1, A1-A7)                    */
/* ------------------------------------------------------------------ */

typedef struct mimir_arena mimir_arena_t;

struct mimir_arena_stats {
    uint64_t cap_bytes;       /* current hard cap               */
    uint64_t charged_bytes;   /* sum of live charges            */
    uint64_t peak_bytes;      /* high-water mark of charged     */
    uint64_t cap_failures;    /* AT_CAP refusals so far         */
};

/* Create an arena with an explicit hard cap in bytes.
 * cap_bytes == 0 is INVALID (W7 A1 + Q1 default: reject;
 * cap 0 is never a synonym for unlimited, and no
 * UNLIMITED arena type exists on this surface).
 * out == NULL is INVALID. On failure *out is untouched. */
int mimir_arena_create(size_t cap_bytes, mimir_arena_t **out);

/* Destroy an arena with no live blocks: OK. With live
 * blocks outstanding: IN_USE and the arena is untouched
 * and fully usable. arena == NULL is INVALID. */
int mimir_arena_destroy(mimir_arena_t *arena);

/* Allocate size bytes charged against the arena cap.
 * The charge is the requested size in bytes (scaffold
 * decision, NOTES_MA4.md). charged + size <= cap admits
 * (equality admits: a charge landing exactly on the cap
 * succeeds); charged + size > cap refuses whole with
 * AT_CAP: no partial charge, *out untouched, charged
 * unchanged, cap_failures += 1 (A2, A5). size == 0 is
 * INVALID. arena == NULL or out == NULL is INVALID.
 * A size so large the charge arithmetic would overflow
 * is INVALID, charged unchanged. On success *out holds
 * a distinct, 16-byte-aligned, writable block owned by
 * the caller until mimir_arena_free. */
int mimir_arena_alloc(mimir_arena_t *arena, size_t size, void **out);

/* Release a block obtained from this arena: the charge
 * is returned exactly once (A6). ptr == NULL is a
 * defined no-op returning OK. A pointer not from this
 * arena (foreign, another arena's, or interior) and a
 * second free of the same block are INVALID - a defined
 * error on this surface, not UB (A6) - and change no
 * accounting. arena == NULL is INVALID. */
int mimir_arena_free(mimir_arena_t *arena, void *ptr);

/* Re-issue the cap live, without recreating the arena
 * or disturbing live blocks (A4). Lowering below the
 * current charged bytes succeeds and blocks only new
 * charges: live blocks stay valid and writable, and
 * charges resume once releases bring charged below the
 * new cap (A3). Raising takes effect for the next
 * charge. new_cap == 0 is INVALID: a capped arena can
 * never decay to cap 0 (A1). arena == NULL is INVALID. */
int mimir_arena_set_cap(mimir_arena_t *arena, size_t new_cap);

/* Snapshot cap / charged / peak / cap_failures (A7).
 * Cheap and allocation-free; taking a snapshot moves no
 * counter. arena == NULL or out == NULL is INVALID. */
int mimir_arena_query(mimir_arena_t *arena,
                      struct mimir_arena_stats *out);

/* ------------------------------------------------------------------ */
/* Surface B - state-page pool (W7 section 1.2, B1-B6)                 */
/* ------------------------------------------------------------------ */

/* The house's measured page size: 2 MiB (B2). Not
 * configurable down. */
#define MIMIR_PAGEPOOL_PAGE_BYTES ((size_t)2097152)

typedef struct mimir_pagepool mimir_pagepool_t;
typedef struct mimir_pool_region mimir_pool_region_t;

struct mimir_region_stats {
    uint64_t promised_bytes;   /* ledger extent reserved (B3)  */
    uint64_t committed_pages;  /* physical pages taken (B1)    */
    uint64_t committed_bytes;  /* committed_pages * PAGE_BYTES */
};

/* Lend hook for the borrow-below-floor protocol (B5,
 * W7 Q4 default: MimirAlloc owns the protocol, Ugla
 * owns the cache). When a foreground ensure cannot be
 * satisfied from free pages above the floor, the pool
 * MUST call this hook - requesting pages_needed pages -
 * BEFORE it fails the ensure. The hook returns how many
 * pages it lent; lent pages become pool pages. The hook
 * is never called when free pages suffice. */
typedef size_t (*mimir_pagepool_lend_fn)(void *ctx,
                                         size_t pages_needed);

/* Create a pool whose total promised bytes are bounded
 * by the Surface-A hard cap budget_cap (B3: the cap
 * applies to the promise at admission), and which may
 * hold at most max_pages physical pages of its own:
 * page need beyond max_pages is met only by borrowing
 * through the lend hook (B5). budget_cap == 0 or
 * max_pages == 0 is INVALID (A1 by reference).
 * out == NULL is INVALID. */
int mimir_pagepool_create(size_t budget_cap, size_t max_pages,
                          mimir_pagepool_t **out);

/* Destroy a pool with no live regions: OK. With live
 * regions: IN_USE, pool untouched. NULL is INVALID. */
int mimir_pagepool_destroy(mimir_pagepool_t *pool);

/* Install (or, with fn == NULL, clear) the lend hook.
 * pool == NULL is INVALID. */
int mimir_pagepool_set_lend_hook(mimir_pagepool_t *pool,
                                 mimir_pagepool_lend_fn fn,
                                 void *ctx);

/* Reserve address extent for bytes of session state
 * (rounded up to whole pages): the promise is charged
 * against the pool cap at admission - a reservation
 * that would exceed the cap fails whole with AT_CAP
 * and creates no region (B3). Reserving takes ZERO
 * physical pages: a fresh region reports
 * committed_pages == 0 (B1, reserve != take). bytes == 0,
 * pool == NULL or out == NULL is INVALID. */
int mimir_pagepool_reserve(mimir_pagepool_t *pool, size_t bytes,
                           mimir_pool_region_t **out);

/* Demand-commit: take the physical pages covering the
 * first bytes of the region, only as rows are written
 * (B1). Commits exactly ceil(bytes / PAGE) pages;
 * ensuring an already-committed range is a no-op OK.
 * bytes beyond the reservation is INVALID. If free
 * pages above the floor cannot cover the need, the
 * borrow-below-floor order runs (B5): the lend hook is
 * called first; only after borrowing is exhausted does
 * the ensure fail, with AT_CAP, committing nothing
 * partial for the failed page run. region == NULL is
 * INVALID. */
int mimir_region_ensure(mimir_pool_region_t *region, size_t bytes);

/* Base pointer of the region's committed prefix, for
 * content checks; NULL region yields NULL. Pages are
 * zero-filled when first committed (Ugla's recycled-
 * page contract: new pages are zero, W2 Site 1). */
void *mimir_region_base(mimir_pool_region_t *region);

/* Report promised vs committed as two distinct numbers
 * (B3). region == NULL or out == NULL is INVALID. */
int mimir_region_query(mimir_pool_region_t *region,
                       struct mimir_region_stats *out);

/* Give back every committed page beyond keep_bytes and
 * reduce the promise to keep_bytes rounded up to whole
 * pages (B6): trim must not be a no-op that retains
 * pages invisibly. keep_bytes beyond the reservation
 * is INVALID. region == NULL is INVALID. */
int mimir_region_trim(mimir_pool_region_t *region,
                      size_t keep_bytes);

/* Release a region: all its pages return to the pool
 * (and un-borrow, B5/B6) and its promise is uncharged,
 * without pool teardown. Releasing twice, or releasing
 * NULL, is INVALID - a defined error, not UB. Release
 * from a different thread than the reserving thread is
 * defined and OK (cross-thread release). */
int mimir_region_release(mimir_pool_region_t *region);

/* ------------------------------------------------------------------ */
/* Surface C - KV host-spill arena (W7 section 1.3, C1-C6)             */
/* ------------------------------------------------------------------ */

typedef struct mimir_spill mimir_spill_t;

struct mimir_spill_stats {
    uint64_t cap_bytes;       /* Surface-A hard cap (C1)      */
    uint64_t charged_bytes;   /* page-rounded live charges    */
    uint64_t blocks;          /* live blocks                  */
    uint64_t pinned_blocks;   /* live pinned blocks           */
    uint64_t cap_failures;    /* AT_CAP refusals so far       */
};

/* Create a host-only spill arena under a Surface-A hard
 * cap (C1: A1-A7 apply in full; cap 0 is INVALID).
 * Spill extents are whole 2 MiB pages, 2 MiB-aligned
 * (C3 + Q5 default): a block of len bytes charges
 * ceil(len / 2 MiB) * 2 MiB. out == NULL is INVALID. */
int mimir_spill_create(size_t cap_bytes, mimir_spill_t **out);

/* Destroy the arena and every block in it: OK (spill
 * blocks have no owner outside the arena). NULL is
 * INVALID. */
int mimir_spill_destroy(mimir_spill_t *spill);

/* Write len bytes under key. pinned != 0 marks the
 * block pinned: it survives every eviction pass (the
 * pin guarantee). Writing an existing key replaces the
 * block and its charge exactly - no double charge.
 * A write that would exceed the cap fails whole with
 * AT_CAP: no partial block is stored, the key stays
 * absent (or keeps its previous block on overwrite),
 * charged is unchanged, cap_failures += 1 (C1/A5).
 * data == NULL with len > 0, len == 0, or spill == NULL
 * is INVALID. Host memory only: no block is ever backed
 * by managed/GPU-visible memory (C2). */
int mimir_spill_write(mimir_spill_t *spill, uint64_t key,
                      const void *data, size_t len, int pinned);

/* Read the block stored under key into buf (capacity
 * cap bytes); on success *out_len is the block length.
 * An absent or evicted key is NOT_FOUND - distinct
 * from INVALID (NULL arguments). A buffer too small is
 * INVALID and *out_len reports the needed length. */
int mimir_spill_read(mimir_spill_t *spill, uint64_t key,
                     void *buf, size_t cap, size_t *out_len);

/* Evict exactly the one block Ugla names (C4: order is
 * Ugla's, execution is MimirAlloc's; MimirAlloc never
 * chooses a victim). Evicting a pinned block by name is
 * OK - the name is the owner's explicit order. An
 * absent key is NOT_FOUND. NULL spill is INVALID. */
int mimir_spill_evict_key(mimir_spill_t *spill, uint64_t key);

/* One eviction pass over the whole arena: every
 * unpinned block is evicted; every pinned block
 * survives with its contents intact (pin guarantee).
 * *evicted_out, when non-NULL, receives the number of
 * blocks evicted. NULL spill is INVALID. */
int mimir_spill_evict_all(mimir_spill_t *spill,
                          size_t *evicted_out);

/* Snapshot cap / charged / blocks / pinned / failures
 * (A7 via C1). Cheap, allocation-free, moves nothing.
 * NULL arguments are INVALID. */
int mimir_spill_query(mimir_spill_t *spill,
                      struct mimir_spill_stats *out);

#endif /* MIMIR_MA4_SURFACE_H */
