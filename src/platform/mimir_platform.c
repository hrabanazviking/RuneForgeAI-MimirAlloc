/*
 * mimir_platform.c -- MimirAlloc L6 OS abstraction, Linux/POSIX form.
 *
 * Slice C-002. Implements mimir_platform.h from the banked design
 * documents only: B-006 (Phase 3 minimal allocator design, S3/S5/S9)
 * and B-007 (checked arithmetic, Section A), plus POSIX.1 knowledge.
 * Clean-room: no existing allocator's code was consulted or copied.
 *
 * This file is the only one in the slice that names OS facilities.
 */

#define _POSIX_C_SOURCE 200809L
/* MAP_ANONYMOUS is POSIX.1-2024; glibc exposes it under the
 * default feature set, so request that alongside POSIX 200809. */
#define _DEFAULT_SOURCE 1
/* _GNU_SOURCE is unconditional since Z-052: mremap (the
 * in-place growth primitive below) is a GNU extension on
 * this libc, as is sched_getcpu (Z-037, arena builds). */
#define _GNU_SOURCE 1

#include "mimir_platform.h"

#include <stdint.h>
#include <sys/mman.h>
#include <unistd.h>
#include <errno.h>
#include <pthread.h>
#ifdef MIMIR_ARENA_CCD
#include <sched.h>
#endif

int mimir_platform_page_size(size_t *out_page_size)
{
    long queried;

    if (out_page_size == NULL) {
        return MIMIR_PLATFORM_ERR_INVALID;
    }
    *out_page_size = 0;

    /* Runtime discovery, checked for failure (B-006 S3, rule L6). */
    queried = sysconf(_SC_PAGESIZE);
    if (queried <= 0) {
        return MIMIR_PLATFORM_ERR_PAGESIZE;
    }
    /* Admission (B-007 A2): must fit size_t and be a power of two.
     * Floor (platform F-3): the value must also be at least 4096.
     * The core's reserve page assumes a system page of at least
     * 4096 bytes on every admitted host (the _Static_assert on
     * the reserve-page descriptor bound in mimir_core.c), so a
     * smaller reported page size is not admitted here; it takes
     * the same ERR_PAGESIZE posture as every other admission
     * failure above, with *out_page_size left at 0. */
    if ((uintmax_t)queried > (uintmax_t)SIZE_MAX) {
        return MIMIR_PLATFORM_ERR_PAGESIZE;
    }
    if ((queried & (queried - 1)) != 0) {
        return MIMIR_PLATFORM_ERR_PAGESIZE;
    }
    if (queried < 4096) {
        return MIMIR_PLATFORM_ERR_PAGESIZE;
    }
    *out_page_size = (size_t)queried;
    return MIMIR_PLATFORM_OK;
}

/*
 * page_round_up_checked -- B-007 A5 + A6, both forms satisfied so
 * no unchecked step exists on either reading:
 *   A5 (addition form): x <= SIZE_MAX - (page_size - 1) is tested
 *       BEFORE x + (page_size - 1) is evaluated.
 *   A6 (count form): page_count = ceil(x / page_size) by division
 *       first; the final multiply is tested as
 *       page_count <= SIZE_MAX / page_size BEFORE it is evaluated.
 * page_size is an admitted value from mimir_platform_page_size
 * (nonzero), so page_size - 1 and the division are safe.
 */
static int page_round_up_checked(size_t x, size_t page_size,
                                 size_t *out_rounded)
{
    size_t page_count;

    if (x > SIZE_MAX - (page_size - 1)) {          /* A5, pre-check */
        return MIMIR_PLATFORM_ERR_OVERFLOW;
    }
    page_count = (x + (page_size - 1)) / page_size; /* A6, division */
    if (page_count > SIZE_MAX / page_size) {        /* A6, pre-check */
        return MIMIR_PLATFORM_ERR_OVERFLOW;
    }
    *out_rounded = page_count * page_size;
    return MIMIR_PLATFORM_OK;
}

int mimir_platform_map_acquire(size_t requested_bytes,
                               void **out_base,
                               size_t *out_length)
{
    size_t page_size;
    size_t mapped_length;
    void *base;
    int status;

    if (out_base == NULL || out_length == NULL) {
        return MIMIR_PLATFORM_ERR_INVALID;
    }
    *out_base = NULL;
    *out_length = 0;

    if (requested_bytes == 0) {
        return MIMIR_PLATFORM_ERR_INVALID;
    }

    status = mimir_platform_page_size(&page_size);
    if (status != MIMIR_PLATFORM_OK) {
        return status;
    }

    /* B-006 S6 granularity: a whole number of system pages. */
    status = page_round_up_checked(requested_bytes, page_size,
                                   &mapped_length);
    if (status != MIMIR_PLATFORM_OK) {
        return status;
    }

    /* B-006 S5 acquire form. All-or-nothing: one call either
     * acquires the whole extent or acquires nothing. */
    base = mmap(NULL, mapped_length, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (base == MAP_FAILED) {
        return MIMIR_PLATFORM_ERR_MAP;
    }

    *out_base = base;
    *out_length = mapped_length;
    return MIMIR_PLATFORM_OK;
}

int mimir_platform_map_release(void *base, size_t length)
{
    if (base == NULL || length == 0) {
        return MIMIR_PLATFORM_ERR_INVALID;
    }
    /* B-006 S5 release form: exactly the acquired address/length. */
    if (munmap(base, length) != 0) {
        return MIMIR_PLATFORM_ERR_UNMAP;
    }
    return MIMIR_PLATFORM_OK;
}

/*
 * Z-052 mremap growth (see the header for the contract and
 * for why the no-relocation form is not offered). mremap
 * with MREMAP_MAYMOVE: the kernel extends the mapping at
 * its address when the room above it is free and otherwise
 * relocates the whole mapping by moving page-table entries
 * -- in neither case is any byte copied by the kernel or
 * by this layer, which is the entire point beside the
 * acquire + copy + release sequence it replaces. The grown
 * extent arrives as readable/writable anonymous pages with
 * the same protection as the old mapping, matching the
 * acquire form above. Length admission mirrors the layer's
 * checked discipline: both lengths must be whole system
 * pages and the growth strict, tested before the call.
 */
int mimir_platform_map_grow(void *base, size_t old_length,
                            size_t new_length, void **out_base)
{
    size_t page_size;
    void *result;
    int status;

    if (base == NULL || out_base == NULL || old_length == 0 ||
        new_length <= old_length) {
        return MIMIR_PLATFORM_ERR_INVALID;
    }
    *out_base = NULL;
    status = mimir_platform_page_size(&page_size);
    if (status != MIMIR_PLATFORM_OK) {
        return status;
    }
    if (old_length % page_size != 0 || new_length % page_size != 0) {
        return MIMIR_PLATFORM_ERR_INVALID;
    }
    result = mremap(base, old_length, new_length, MREMAP_MAYMOVE);
    if (result == MAP_FAILED) {
        return MIMIR_PLATFORM_ERR_MAP;
    }
    *out_base = result;
    return MIMIR_PLATFORM_OK;
}

/*
 * The one simple global lock (B-006 S9.1): a POSIX pthread mutex,
 * normal/default type, statically initialised -- no allocation and
 * no constructor dependency (bootstrap constraint, B-006 S10 F-08
 * as cited in S9.1). The object lives in static storage owned by
 * this layer, never in a mapping and never in allocator-obtained
 * storage (MA-6.3-002 / MA-6.3-012, via B-006 S9.1).
 */
static pthread_mutex_t mimir_global_lock = PTHREAD_MUTEX_INITIALIZER;

/* Z-076 (INC-J002-02): contention tally for the probe in
 * mimir_platform_global_lock below -- incremented ONLY on
 * the contended path (an acquisition that found the mutex
 * held), so an uncontended acquisition pays one trylock
 * and no atomic traffic. Own cache line (the Z-016 rule),
 * relaxed atomics (the E-005 / Z-039 discipline). */
_Alignas(64) static uint64_t mimir_lock_contention;

uint64_t mimir_platform_lock_contention(void)
{
    return __atomic_load_n(&mimir_lock_contention,
                           __ATOMIC_RELAXED);
}

int mimir_platform_global_lock(void)
{
    int rc = pthread_mutex_trylock(&mimir_global_lock);

    if (rc == EBUSY) {
        /* Z-076: this acquisition found the lock held by
         * another thread -- the one truthful contention
         * event this layer can observe. Count it, then
         * block exactly as before. */
        __atomic_fetch_add(&mimir_lock_contention, 1ULL,
                           __ATOMIC_RELAXED);
        rc = pthread_mutex_lock(&mimir_global_lock);
    }
    if (rc != 0) {
        return MIMIR_PLATFORM_ERR_LOCK;
    }
    return MIMIR_PLATFORM_OK;
}

/*
 * ALLFIX-L6: the non-blocking form of the one global lock
 * (spec: tests/core/NOTES_MA5_W13.md). One attempt, never
 * a wait: OK with the lock held, ERR_BUSY with the lock
 * state untouched (another thread holds it; this call
 * acquired nothing and releases nothing), ERR_LOCK when
 * the attempt itself failed. The BUSY case is the same
 * truthful contention event the blocking form's Z-076
 * probe counts, so it feeds the same tally.
 */
int mimir_platform_global_trylock(void)
{
    int rc = pthread_mutex_trylock(&mimir_global_lock);

    if (rc == 0) {
        return MIMIR_PLATFORM_OK;
    }
    if (rc == EBUSY) {
        __atomic_fetch_add(&mimir_lock_contention, 1ULL,
                           __ATOMIC_RELAXED);
        return MIMIR_PLATFORM_ERR_BUSY;
    }
    return MIMIR_PLATFORM_ERR_LOCK;
}

int mimir_platform_global_unlock(void)
{
    if (pthread_mutex_unlock(&mimir_global_lock) != 0) {
        return MIMIR_PLATFORM_ERR_LOCK;
    }
    return MIMIR_PLATFORM_OK;
}


#ifdef MIMIR_LOCK_SHARD
/*
 * Z-039 geometry B shard locks: K mutexes, each in its own
 * cache-line-sized slot (the Z-016 padding rule: a lock word
 * never shares a line with another lock word), statically
 * initialised like the global lock above. The audit state is
 * two atomic counters plus a per-thread held-mask in TLS:
 * taking shard s while a higher shard is held (or while s
 * itself is already held) is an order violation and is
 * counted, never hidden; the acquisition still proceeds, so
 * a violation is evidence, not a new failure mode.
 */
struct mimir_shard_lock {
    _Alignas(64) pthread_mutex_t mutex;
    char padding[64];
};

static struct mimir_shard_lock
    mimir_shard_locks[MIMIR_PLATFORM_SHARD_COUNT] = {
        { PTHREAD_MUTEX_INITIALIZER, { 0 } },
        { PTHREAD_MUTEX_INITIALIZER, { 0 } },
        { PTHREAD_MUTEX_INITIALIZER, { 0 } },
        { PTHREAD_MUTEX_INITIALIZER, { 0 } }
    };

static uint64_t mimir_shard_acq[MIMIR_PLATFORM_SHARD_COUNT];
static uint64_t mimir_shard_violations;
static _Thread_local unsigned int mimir_shard_held_mask;

int mimir_platform_shard_lock(size_t shard)
{
    unsigned int bit;

    if (shard >= MIMIR_PLATFORM_SHARD_COUNT) {
        return MIMIR_PLATFORM_ERR_LOCK;
    }
    bit = 1u << shard;
    if ((mimir_shard_held_mask & bit) != 0 ||
        (mimir_shard_held_mask & (~0u << (shard + 1))) != 0) {
        __atomic_fetch_add(&mimir_shard_violations, 1ULL,
                           __ATOMIC_RELAXED);
    }
    if (pthread_mutex_lock(&mimir_shard_locks[shard].mutex) != 0) {
        return MIMIR_PLATFORM_ERR_LOCK;
    }
    mimir_shard_held_mask |= bit;
    __atomic_fetch_add(&mimir_shard_acq[shard], 1ULL,
                       __ATOMIC_RELAXED);
    return MIMIR_PLATFORM_OK;
}

int mimir_platform_shard_unlock(size_t shard)
{
    if (shard >= MIMIR_PLATFORM_SHARD_COUNT) {
        return MIMIR_PLATFORM_ERR_LOCK;
    }
    if (pthread_mutex_unlock(&mimir_shard_locks[shard].mutex) != 0) {
        return MIMIR_PLATFORM_ERR_LOCK;
    }
    mimir_shard_held_mask &= ~(1u << shard);
    return MIMIR_PLATFORM_OK;
}

uint64_t mimir_platform_shard_acquisitions(size_t shard)
{
    if (shard >= MIMIR_PLATFORM_SHARD_COUNT) {
        return 0;
    }
    return __atomic_load_n(&mimir_shard_acq[shard],
                           __ATOMIC_RELAXED);
}

uint64_t mimir_platform_shard_order_violations(void)
{
    return __atomic_load_n(&mimir_shard_violations,
                           __ATOMIC_RELAXED);
}
#endif /* MIMIR_LOCK_SHARD */

/*
 * ALLFIX-ATFORK (R-02): fork coverage for the one global lock
 * (design: tests/core/NOTES_ALLFIX_ATFORK.md). The handlers
 * use the raw pthread calls, never the wrappers above: prepare
 * is not an allocator acquisition (it must not feed the Z-076
 * contention tally, and in shard builds it must not touch the
 * wrapper's TLS held-mask bookkeeping), and the child handler
 * must never BLOCK on the copied mutex -- a mutex whose owner
 * thread does not exist in the child is reinitialised in
 * place, never waited on. All allocator metadata guarded by
 * the lock is preserved untouched across the fork: prepare
 * guarantees it was at a quiescent point (no thread was
 * mid-mutation) when the copy was made, so the child's heap
 * -- including blocks allocated before the fork, by any
 * thread -- stays valid and freeable in the child.
 */
static void mimir_atfork_prepare(void)
{
#ifdef MIMIR_LOCK_SHARD
    size_t s;
    for (s = 0; s < MIMIR_PLATFORM_SHARD_COUNT; s++) {
        (void)pthread_mutex_lock(&mimir_shard_locks[s].mutex);
    }
#endif
    (void)pthread_mutex_lock(&mimir_global_lock);
}

static void mimir_atfork_parent(void)
{
    (void)pthread_mutex_unlock(&mimir_global_lock);
#ifdef MIMIR_LOCK_SHARD
    {
        size_t s = MIMIR_PLATFORM_SHARD_COUNT;
        while (s > 0) {
            s--;
            (void)pthread_mutex_unlock(&mimir_shard_locks[s].mutex);
        }
    }
#endif
}

static void mimir_atfork_child(void)
{
    /* Reinitialise the lock storage in place: the copied mutex
     * may record an owner (the thread prepare ran on, or any
     * holder prepare waited for) whose unlock will never run
     * in this process. pthread_mutex_init on a statically
     * initialised, currently-unlocked-in-this-process mutex
     * restores the exact PTHREAD_MUTEX_INITIALIZER state. */
    (void)pthread_mutex_init(&mimir_global_lock, NULL);
#ifdef MIMIR_LOCK_SHARD
    {
        size_t s;
        for (s = 0; s < MIMIR_PLATFORM_SHARD_COUNT; s++) {
            (void)pthread_mutex_init(&mimir_shard_locks[s].mutex,
                                     NULL);
        }
        /* The surviving thread's mask described wrapper
         * acquisitions whose unlocks will never run here. */
        mimir_shard_held_mask = 0;
    }
#endif
}

static void mimir_atfork_register_once(void)
{
    (void)pthread_atfork(mimir_atfork_prepare,
                         mimir_atfork_parent,
                         mimir_atfork_child);
}

static pthread_once_t mimir_atfork_once = PTHREAD_ONCE_INIT;

int mimir_platform_atfork_register(void)
{
    if (pthread_once(&mimir_atfork_once,
                     mimir_atfork_register_once) != 0) {
        return MIMIR_PLATFORM_ERR_LOCK;
    }
    return MIMIR_PLATFORM_OK;
}

/*
 * Registration at load: constructors run before user threads
 * exist in every ordinary load path (executable start, dlopen,
 * LD_PRELOAD), and the pthread_once above makes the
 * registration exactly-once even if this entry is reached
 * again. The priority is LOAD-BEARING relative to the arena
 * layer's constructor (102 in src/core/mimir_arena.c): this
 * triple must be registered FIRST so that prepare handlers
 * (which run in reverse registration order) take the arena
 * mutex before this layer's locks -- the documented lock
 * order. See NOTES_ALLFIX_ATFORK.md hazard 3.
 */
__attribute__((constructor(101)))
static void mimir_platform_atfork_ctor(void)
{
    (void)mimir_platform_atfork_register();
}

#ifdef MIMIR_ARENA_CCD
/* Z-037: current logical CPU of the calling thread. */
int mimir_platform_current_cpu(size_t *out_cpu)
{
    int cpu;

    if (out_cpu == NULL) {
        return MIMIR_PLATFORM_ERR_INVALID;
    }
    *out_cpu = 0;
    cpu = sched_getcpu();
    if (cpu < 0) {
        return -7; /* prototype-local failure status */
    }
    *out_cpu = (size_t)cpu;
    return MIMIR_PLATFORM_OK;
}
#endif /* MIMIR_ARENA_CCD */

/* ---- MA4-W10 additive L6 functions (see header) ---- */
#include <stdio.h>
int mimir_platform_map_reserve(size_t length, size_t alignment, void **out_base, size_t *out_length)
{
    size_t page_size, total; void *raw, *base; int st;
    if (!out_base || !out_length) return MIMIR_PLATFORM_ERR_INVALID;
    *out_base=NULL; *out_length=0;
    if (length==0 || alignment==0 || (alignment&(alignment-1))!=0) return MIMIR_PLATFORM_ERR_INVALID;
    st=mimir_platform_page_size(&page_size); if (st!=MIMIR_PLATFORM_OK) return st;
    if (alignment%page_size!=0 || length%page_size!=0) return MIMIR_PLATFORM_ERR_INVALID;
    if (length>SIZE_MAX-alignment) return MIMIR_PLATFORM_ERR_OVERFLOW;
    total=length+alignment;
    raw=mmap(NULL,total,PROT_NONE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    if (raw==MAP_FAILED) return MIMIR_PLATFORM_ERR_MAP;
    base=(void*)(((uintptr_t)raw + (alignment-1)) & ~(uintptr_t)(alignment-1));
    if (base!=raw) munmap(raw,(size_t)((char*)base-(char*)raw));
    { size_t tail=total-(size_t)((char*)base-(char*)raw)-length; if (tail) munmap((char*)base+length,tail); }
    *out_base=base; *out_length=length; return MIMIR_PLATFORM_OK;
}
int mimir_platform_map_commit(void *base, size_t length)
{
    if (!base || length==0) return MIMIR_PLATFORM_ERR_INVALID;
    if (mprotect(base,length,PROT_READ|PROT_WRITE)!=0) return MIMIR_PLATFORM_ERR_MAP;
    return MIMIR_PLATFORM_OK;
}
int mimir_platform_map_decommit(void *base, size_t length)
{
    if (!base || length==0) return MIMIR_PLATFORM_ERR_INVALID;
    if (madvise(base,length,MADV_DONTNEED)!=0) return MIMIR_PLATFORM_ERR_MAP;
    if (mprotect(base,length,PROT_NONE)!=0) return MIMIR_PLATFORM_ERR_MAP;
    return MIMIR_PLATFORM_OK;
}
int mimir_platform_host_available_bytes(uint64_t *out_bytes)
{
    FILE *f; char line[256]; unsigned long long kb=0; int found=0;
    if (!out_bytes) return MIMIR_PLATFORM_ERR_INVALID;
    *out_bytes=0;
    f=fopen("/proc/meminfo","r"); if(!f) return MIMIR_PLATFORM_ERR_MAP;
    while (fgets(line,sizeof line,f)) { if (sscanf(line,"MemAvailable: %llu kB",&kb)==1){found=1;break;} }
    fclose(f);
    if (!found) return MIMIR_PLATFORM_ERR_MAP;
    *out_bytes=(uint64_t)kb*1024ull; return MIMIR_PLATFORM_OK;
}
/*
 * MA4-W11: aligned acquire (see mimir_platform.h). The over-map
 * and both trims happen here in L6; callers see only the aligned
 * exact pair. All-or-nothing: any failure leaves nothing mapped.
 */
int mimir_platform_map_acquire_aligned(size_t requested_bytes,
                                       size_t alignment,
                                       void **out_base,
                                       size_t *out_length)
{
    size_t page_size;
    size_t rounded;
    size_t total;
    uintptr_t raw_addr, aligned_addr;
    void *raw;
    int status;

    if (out_base == NULL || out_length == NULL) {
        return MIMIR_PLATFORM_ERR_INVALID;
    }
    *out_base = NULL;
    *out_length = 0;
    if (requested_bytes == 0 || alignment == 0 ||
        (alignment & (alignment - 1)) != 0) {
        return MIMIR_PLATFORM_ERR_INVALID;
    }
    status = mimir_platform_page_size(&page_size);
    if (status != MIMIR_PLATFORM_OK) {
        return status;
    }
    if (alignment < page_size) {
        return MIMIR_PLATFORM_ERR_INVALID;
    }
    status = page_round_up_checked(requested_bytes, page_size, &rounded);
    if (status != MIMIR_PLATFORM_OK) {
        return status;
    }
    /* Over-map by one alignment unit: enough to contain an
     * aligned window of `rounded` bytes from any raw base. */
    if (rounded > SIZE_MAX - alignment) {
        return MIMIR_PLATFORM_ERR_OVERFLOW;
    }
    total = rounded + alignment;
    raw = mmap(NULL, total, PROT_READ | PROT_WRITE,
               MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (raw == MAP_FAILED) {
        return MIMIR_PLATFORM_ERR_MAP;
    }
    raw_addr = (uintptr_t)raw;
    aligned_addr = (raw_addr + (alignment - 1)) & ~(uintptr_t)(alignment - 1);
    if (aligned_addr > raw_addr) { /* trim head */
        if (munmap(raw, (size_t)(aligned_addr - raw_addr)) != 0) {
            (void)munmap(raw, total);
            return MIMIR_PLATFORM_ERR_MAP;
        }
    }
    {
        size_t tail_off = (size_t)(aligned_addr - raw_addr) + rounded;
        if (tail_off < total) { /* trim tail */
            if (munmap((void *)(raw_addr + tail_off), total - tail_off) != 0) {
                (void)munmap((void *)aligned_addr, rounded);
                return MIMIR_PLATFORM_ERR_MAP;
            }
        }
    }
    *out_base = (void *)aligned_addr;
    *out_length = rounded;
    return MIMIR_PLATFORM_OK;
}

/*
 * MA4-W11: decommit-in-place (see mimir_platform.h). Whole-system-
 * page granularity only; the mapping itself is never released here
 * and stays accessible (pages re-fault as zero). Distinct from
 * mimir_platform_map_decommit above (W10 page pool: MADV_DONTNEED
 * + PROT_NONE, access removed) - the two operations shared one
 * name in the W10/W11 branches; renamed at Wave 3 E4 integration
 * (MA10-R5) so neither surface silently gets the other's semantics.
 */
int mimir_platform_map_decommit_inplace(void *base, size_t length)
{
    size_t page_size;
    int status;

    if (base == NULL || length == 0) {
        return MIMIR_PLATFORM_ERR_INVALID;
    }
    status = mimir_platform_page_size(&page_size);
    if (status != MIMIR_PLATFORM_OK) {
        return status;
    }
    if (length % page_size != 0) {
        return MIMIR_PLATFORM_ERR_INVALID;
    }
    if (madvise(base, length, MADV_DONTNEED) != 0) {
        return MIMIR_PLATFORM_ERR_MAP;
    }
    return MIMIR_PLATFORM_OK;
}
