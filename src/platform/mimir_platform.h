/*
 * mimir_platform.h -- MimirAlloc L6 OS abstraction (platform layer).
 *
 * Slice C-002. This header is the published interface of the ONLY
 * layer permitted platform-specific code (B-006 S4/S5, layer L6).
 * It deliberately exposes no platform types: callers see only ISO C
 * types, so upper layers consume the primitive without naming any
 * OS facility (B-006 S9.1: L6 provides, upper layers consume --
 * never re-implement).
 *
 * Provided, and nothing else:
 *   1. Runtime system page size discovery (B-006 S3, design rule
 *      L6): obtained from the host at runtime via
 *      sysconf(_SC_PAGESIZE), checked for failure. NEVER a fixed
 *      constant: this Pi reports a 16384-byte system page size,
 *      other admitted targets report 4096; both are host facts,
 *      not assumptions (MA-6.2-041: every page quantity here is a
 *      system page size, never an internal logical page).
 *   2. OS mapping acquire/release: one all-or-nothing mapping per
 *      acquire (B-006 S5); size arithmetic is checked before it is
 *      evaluated, per B-007 Section A.
 *   3. One simple global lock (B-006 S9): a single coarse mutex
 *      provided by L6 through this interface. It guards allocator
 *      metadata only; it never guards user bytes (B-006 S9.2).
 *
 * Error posture (B-007 D.0/D.1): errno is NOT promised. The
 * bounded caller observation is the status return value below.
 *
 * Clean-room note: written from the banked MimirAlloc design
 * documents (B-006, B-007) and POSIX.1 / ISO C11 knowledge only.
 */

#ifndef MIMIR_PLATFORM_H
#define MIMIR_PLATFORM_H

#include <stddef.h>
#include <stdint.h>

/* Status codes returned by every function in this interface. */
enum mimir_platform_status {
    MIMIR_PLATFORM_OK            =  0, /* success                     */
    MIMIR_PLATFORM_ERR_INVALID   = -1, /* null out-param, zero size,
                                          zero length, null base      */
    MIMIR_PLATFORM_ERR_OVERFLOW  = -2, /* checked size arithmetic
                                          rejected the request before
                                          any evaluation (B-007 A)    */
    MIMIR_PLATFORM_ERR_PAGESIZE  = -3, /* runtime system page size
                                          discovery failed or the
                                          host value was not admitted */
    MIMIR_PLATFORM_ERR_MAP       = -4, /* OS mapping acquire failed   */
    MIMIR_PLATFORM_ERR_UNMAP     = -5, /* OS mapping release failed   */
    MIMIR_PLATFORM_ERR_LOCK      = -6, /* global lock operation failed*/
    MIMIR_PLATFORM_ERR_BUSY      = -7  /* global trylock found the lock
                                          already held (ALLFIX-L6: the
                                          distinct BUSY code the MA5-W13
                                          spec requires; returned ONLY by
                                          mimir_platform_global_trylock) */
};

/*
 * Discover the host system page size at runtime and store it in
 * *out_page_size (bytes). The value is queried from the OS on
 * every call; nothing is cached and nothing is hardcoded.
 * Admission (B-007 A2, platform F-3): the queried value must be
 * positive, fit in size_t, be a power of two, and be at least
 * 4096 bytes, else ERR_PAGESIZE. The admitted-host page-size
 * contract is therefore exactly: a runtime-discovered system
 * page size of >= 4096 bytes that is a power of two. Every
 * alignment statement in this header that says "system-page
 * aligned" refers to that admitted page size, and the core's
 * reserve-page bound (>= 4096 on every admitted host) rests on
 * this floor.
 */
int mimir_platform_page_size(size_t *out_page_size);

/*
 * Acquire one OS mapping of at least requested_bytes bytes.
 * The mapped length is requested_bytes rounded up to a whole
 * number of system pages (B-006 S6), computed with the checked
 * arithmetic of B-007 A5/A6 (check before evaluate). On success
 * *out_base is the mapping base (aligned by the OS to the
 * admitted system page size: runtime-discovered, >= 4096 bytes,
 * a power of two -- see mimir_platform_page_size above) and
 * *out_length is the exact mapped length, which the caller
 * must hand back unchanged to mimir_platform_map_release
 * (B-006 S5: release over exactly the acquired address/length).
 * Acquire form (B-006 S5): null hint address, read/write
 * protection, private anonymous mapping, no fixed placement --
 * the layer never overwrites an existing mapping and never
 * demands a specific address. All-or-nothing: on any failure
 * *out_base is NULL, *out_length is 0, and nothing is mapped.
 * requested_bytes == 0 is ERR_INVALID.
 */
int mimir_platform_map_acquire(size_t requested_bytes,
                               void **out_base,
                               size_t *out_length);

/*
 * Admitted-host requirement (platform F-1): mapping budget.
 * Every acquire above is one OS mapping, and each OS mapping
 * consumes one kernel virtual memory area (VMA), accounted on
 * Linux against the host's vm.max_map_count. The core takes
 * one system page per span/reserve, and spans and large
 * mappings each consume one VMA, so the number of VMAs a given
 * mapped volume costs is inversely proportional to the page
 * size: a 4096-byte-page host spends about four times the VMAs
 * of a 16384-byte-page host on the same volume (at the Linux
 * default vm.max_map_count ceiling of 65530, one-page spans
 * alone exhaust the budget at about 65530 x 4096 = 256 MiB of
 * span mappings on a 4 KiB host, versus about 1 GiB on a
 * 16 KiB host). An admitted 4 KiB host must therefore provide
 * a mapping budget consistent with that default 65530 ceiling
 * -- i.e. vm.max_map_count must not be set below the default,
 * and a workload whose span-plus-large-mapping count would
 * exceed the ceiling needs the ceiling raised on the host.
 * This layer installs no runtime guard for the ceiling:
 * exhausting it surfaces as an ordinary mapping failure
 * (ERR_MAP) from the acquire that crosses it.
 */

/*
 * Release exactly one mapping previously returned by
 * mimir_platform_map_acquire: base and length must be the exact
 * acquired pair. NULL base or zero length is ERR_INVALID and no
 * OS call is made. After a successful release the caller must
 * not touch the region again (B-006 S7.1).
 */
int mimir_platform_map_release(void *base, size_t length);

/*
 * Z-052: grow one live mapping to a larger exact length by
 * mremap: base must be a mapping previously returned by
 * mimir_platform_map_acquire, old_length its exact acquired
 * length, and new_length a whole number of system pages
 * strictly greater than old_length (both lengths are exact:
 * this layer performs no rounding here -- the caller owns
 * the checked page arithmetic, exactly as release owns the
 * exact acquired pair). The kernel either extends the
 * mapping at its existing address (when the address room
 * above it is free) or relocates it whole -- page tables
 * only, the contents are never copied by anyone -- and
 * *out_base receives the resulting base, which equals the
 * input base exactly in the extension case. After a
 * successful call the old address is invalid whenever
 * *out_base differs from base, exactly as after a release.
 * On any failure the status is non-OK, *out_base is NULL,
 * and the original mapping is untouched at its old length
 * and old address. A no-relocation variant of this call
 * was measured and rejected on this host before this form
 * was chosen: the kernel's top-down placement packs every
 * fresh mapping directly against the VMA above it, so an
 * in-place-only extension of a fresh mapping is refused
 * (ENOMEM) essentially always -- the audit and the maps
 * evidence are recorded in docs/Z13_MREMAP_GROWTH.md.
 * This is the only facility in the layer that can change
 * a live mapping's length, and it exists for realloc's
 * growth path (MIMIRALLOC_Z13_ROADMAP.md Z-052).
 */
int mimir_platform_map_grow(void *base, size_t old_length,
                            size_t new_length, void **out_base);

/*
 * The one simple global lock of B-006 S9: a single coarse mutex,
 * statically initialised in the implementation (no allocation, no
 * constructor dependency; B-006 S9.1). Lock/unlock return OK or
 * ERR_LOCK. The lock is never held across a return to the caller
 * of any allocator entry point (B-006 S9.4) -- that discipline
 * belongs to the owning layer; this interface only provides the
 * primitive.
 */
int mimir_platform_global_lock(void);
int mimir_platform_global_unlock(void);

/*
 * ALLFIX-L6 (MA5-W13 spec, tests/core/NOTES_MA5_W13.md):
 * one non-blocking attempt on the same global lock.
 * Returns MIMIR_PLATFORM_OK with the lock held (release it
 * with mimir_platform_global_unlock, exactly as for the
 * blocking form), MIMIR_PLATFORM_ERR_BUSY when another
 * thread holds the lock -- in which case the lock state is
 * exactly as it was before the call, nothing was acquired
 * and nothing is released -- or MIMIR_PLATFORM_ERR_LOCK
 * when the attempt itself failed, so a caller can always
 * distinguish BUSY from ERROR. A BUSY result is a truthful
 * contention observation, so it feeds the same Z-076
 * contention tally the blocking form's probe feeds. This
 * entry is internal surface, like every entry in this
 * header: it is declared in no public header and appears
 * in no version script, so nm -D on the built library is
 * unchanged by its existence.
 */
int mimir_platform_global_trylock(void);

/*
 * ALLFIX-ATFORK (R-02): exactly-once registration of this
 * layer's pthread_atfork triple for the one global lock (and,
 * in a MIMIR_LOCK_SHARD build, the shard locks): prepare
 * acquires the lock(s) so no thread is mid-mutation at fork,
 * parent releases them, child reinitialises the lock storage
 * in place (a mutex owned by a thread that does not exist in
 * the child is never waited on) while preserving all guarded
 * metadata. Registration normally happens at load from a
 * prioritised constructor in the implementation; this entry
 * is the idempotent road to the same pthread_once, declared
 * here for completeness of the internal surface. It appears
 * in no version script, like every entry in this header.
 * Design: tests/core/NOTES_ALLFIX_ATFORK.md.
 */
int mimir_platform_atfork_register(void);

/*
 * Z-076 (INC-J002-02 closure): the contention tally of the
 * one global lock. mimir_platform_global_lock probes with
 * a trylock first; an acquisition that finds the mutex
 * already held increments this tally (a single relaxed
 * atomic add, on the contended path only) and then takes
 * the lock by the ordinary blocking call, so the return
 * contract above is unchanged in every case. The tally
 * therefore counts exactly the acquisitions that arrived
 * while another thread held the lock -- never a duration,
 * never a fabricated figure. The counting precedent in
 * this layer is the Z-039 shard acquisition counters
 * below. Lock-free read: a single atomic load.
 */
uint64_t mimir_platform_lock_contention(void);

#ifdef MIMIR_LOCK_SHARD
/*
 * Z-039 geometry B (lock-sharding, slice Z-039 follow-up):
 * K shard locks beside the global lock. This declaration
 * block exists ONLY in a MIMIR_LOCK_SHARD build; a production
 * build of this header is unchanged. The shard locks are
 * statically initialised in the implementation, exactly like
 * the global lock (no allocation, no constructor dependency).
 * mimir_platform_shard_acquisitions / _order_violations are
 * the lock-order audit surface: the implementation counts
 * every shard acquisition per shard and every acquisition
 * that violates the campaign's fixed order (a shard may be
 * taken only while no strictly higher shard is held by the
 * calling thread; the global lock is taken last, after all
 * shards -- the platform layer cannot see that step, so the
 * audit covers the shard-to-shard order, and the core's
 * acquisition helpers are the only road to the global lock
 * in a shard build).
 */
#include <stdint.h>
#define MIMIR_PLATFORM_SHARD_COUNT ((size_t)4)
int mimir_platform_shard_lock(size_t shard);
int mimir_platform_shard_unlock(size_t shard);
uint64_t mimir_platform_shard_acquisitions(size_t shard);
uint64_t mimir_platform_shard_order_violations(void);
#endif /* MIMIR_LOCK_SHARD */

#ifdef MIMIR_ARENA_CCD
/*
 * Z-037 per-CCD arena prototype (MIMIRALLOC_Z13_ROADMAP.md
 * Wave 5): the calling thread's current logical CPU index,
 * discovered from the OS on every call (sched_getcpu on the
 * Linux/POSIX form). This declaration exists ONLY in a
 * MIMIR_ARENA_CCD build; a production build of this header
 * is unchanged. Returns MIMIR_PLATFORM_OK and stores the
 * index; MIMIR_PLATFORM_ERR_INVALID for a NULL out-param;
 * a failed OS query returns -7 in THIS function's own
 * return domain (a prototype-local status; the arena caller treats every
 * non-OK status as CPU-unknown and falls back to arena 0,
 * so no banked status needed a second meaning).
 */
int mimir_platform_current_cpu(size_t *out_cpu);
#endif /* MIMIR_ARENA_CCD */


/*
 * MA4-W10 additive L6 functions for the state-page pool surface
 * (W5 contract, W15 R9): reserve / commit / decommit / host-free.
 * These are NEW additive functions; the banked four-function
 * surface above is unchanged. All mmap/mprotect/madvise for the
 * page pool goes through here -- surface code names no OS
 * facility itself.
 */
/* Reserve address extent of length bytes (whole system pages),
 * aligned to alignment (power of two, multiple of system page),
 * with NO access permission and no physical backing: unwritten
 * ranges cost zero physical pages. Release with map_release
 * over the exact returned pair. */
int mimir_platform_map_reserve(size_t length, size_t alignment,
                               void **out_base, size_t *out_length);
/* Commit a whole-system-page sub-range of a reservation:
 * make it readable/writable (physical pages arrive on write). */
int mimir_platform_map_commit(void *base, size_t length);
/* Decommit a whole-system-page sub-range: discard contents
 * (MADV_DONTNEED form) and remove access, reservation survives. */
int mimir_platform_map_decommit(void *base, size_t length);
/* Live host available bytes (MemAvailable form), read at call
 * time, never cached. */
int mimir_platform_host_available_bytes(uint64_t *out_bytes);
/*
 * MA4-W11 (additive, W15 R9): aligned mapping acquire for the KV
 * host-spill arena. Over-maps and trims head/tail INSIDE L6 and
 * returns a base aligned to `alignment` (a power of two, at least
 * the system page size) with *out_length the exact page-rounded
 * length of requested_bytes; the returned pair is releasable by
 * mimir_platform_map_release unchanged. Upper layers never call
 * mmap/madvise themselves. Failures: ERR_INVALID (bad arguments,
 * alignment not a power of two >= page size), ERR_OVERFLOW
 * (checked arithmetic), ERR_PAGESIZE, ERR_MAP (OS acquire or a
 * trim release failed; nothing remains mapped on failure).
 */
int mimir_platform_map_acquire_aligned(size_t requested_bytes,
                                       size_t alignment,
                                       void **out_base,
                                       size_t *out_length);

/*
 * MA4-W11 (additive, W15 R9): decommit a live mapping's pages in
 * place (MADV_DONTNEED semantics): the mapping and its address
 * range survive, the pages' contents are discarded and re-fault
 * as zero. base must be non-NULL and length a non-zero whole
 * number of system pages (the granularity of this facility).
 * Failures: ERR_INVALID, ERR_PAGESIZE, ERR_MAP (OS call failed;
 * the mapping is unchanged in extent either way).
 */
int mimir_platform_map_decommit_inplace(void *base, size_t length);

#endif /* MIMIR_PLATFORM_H */
