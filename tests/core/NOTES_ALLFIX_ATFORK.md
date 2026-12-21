# NOTES_ALLFIX_ATFORK -- R-02: real pthread_atfork coverage (ALLFIX B3)

Ledger item B3 / audit R-02 (PORT_RUNTIME.md S R-02, SWEEP_C2_PORT
item 3): at base 6c7af65c there was no pthread_atfork anywhere in
the allocator; the disclaimers at src/api/mimir_alloc.c and
include/mimir_alloc.h said no fork-safety was claimed, and posture
L-08 supported fork only quiescent / fork+exec. This slice closes
the gap with real atfork coverage and restates the documents to
exactly the guarantee proven by tests/concurrency/test_allfix_atfork.c.

## Hazard map (from the code at 6c7af65c)

1. THE ONE GLOBAL LOCK (src/platform/mimir_platform.c):
   `static pthread_mutex_t mimir_global_lock` (normal type,
   PTHREAD_MUTEX_INITIALIZER) guards all core allocator metadata:
   span lists, the mapping registry, size-class state, the binned
   tally, statistics. The Z-076 contention tally beside it is a
   relaxed atomic counter -- no hazard (atomics cross fork whole).
   HAZARD: fork while another thread holds the mutex (or is
   mid-mutation under it) leaves the child a mutex owned by a
   dead thread: every later allocator call in the child blocks
   forever, and the metadata may be half-mutated.
   HANDLING: prepare takes the mutex, so at fork time no thread
   is mid-mutation and the metadata is at a quiescent point;
   parent releases it; child REINITIALISES the mutex storage
   with pthread_mutex_init (never waits on the dead owner's
   lock). The metadata itself is NOT touched: it is consistent
   (prepare saw to that) and the child's heap stays valid.

2. SHARD LOCKS (MIMIR_LOCK_SHARD builds only): four mutexes in
   mimir_shard_locks[] plus the TLS held-mask. Production builds
   have none of this. HANDLING (shard builds): prepare takes
   shards 0..3 in the campaign's fixed order BEFORE the global
   lock (the order shard_lock_global_all uses); parent releases
   global then shards in reverse; child reinitialises all four
   and zeroes the surviving thread's held-mask (its mask bits
   described wrapper acquisitions whose unlocks will never run
   in the child; other threads' masks die with them).

3. ARENA MUTEX + REGISTRY (src/core/mimir_arena.c, static-lib
   surface): `static pthread_mutex_t g_arena_lock` guards the
   arena registry (g_arenas list, per-arena block/tomb lists,
   charges). Documented lock order: g_arena_lock BEFORE the core
   global lock; the core never calls this layer.
   HANDLING: this TU registers its own atfork triple. Its
   prepare takes g_arena_lock; its parent releases it; its
   child reinitialises it. The registry and every arena/block/
   tomb record are preserved untouched. Registration ORDER is
   load-bearing and is enforced, not hoped for: the platform
   constructor carries priority 101 and the arena constructor
   priority 102, so the platform triple is registered first and
   the arena triple second; pthread_atfork runs prepare
   handlers in REVERSE registration order (arena prepare first:
   arena lock, then platform prepare: shards, global lock --
   exactly the documented lock order), parent handlers in
   registration order (global released before arena -- unlock
   order cannot deadlock), child handlers in registration
   order (both mutexes reinitialised; order immaterial).

4. TLS BINS + PENDING/HANDED LISTS (src/core/mimir_core.c,
   Z-029): per-thread freelist bins in static _Thread_local
   storage, with per-thread pending-accounting and handed lists.
   - The FORKING thread survives: its TLS is copied whole and
     stays coherent -- its bins hold free blocks of spans whose
     global binned tally is preserved, its pending/handed lists
     still describe its own unflushed transitions, and prepare
     held the global lock while the copy was made. PRESERVED,
     no action.
   - DEAD threads' bins/lists vanish with them. Their unflushed
     transitions are ABANDONED, never half-applied, and the
     accounting invariants survive the abandonment: a settled
     free-to-bin block whose pending -1 is lost stays counted
     in its span's live_count (the span is retained; the block
     is unreachable -- a bounded leak of already-free blocks,
     never corruption: free_nodes + live_count + tally ==
     carve_count still holds because the block is still counted
     exactly once, as live). A cache-hit block handed to a dead
     thread stays counted in the binned tally with its owner
     record's handed flag set; if the child frees it, the free
     path treats the dead owner exactly like the already-exited
     owner of Z-028 P7: it routes to the central core and
     returns the block against the tally. Spans under a nonzero
     tally are never released, so no span is unmapped from
     under a record the child can still reach.
   HANDLING: none required in the child handler; the design
   above is why. This is also the honest scope limit: the
   child can LEAK dead threads' binned blocks, it cannot be
   corrupted by them.

5. TLS OWNER TABLE: process-global lock-free atomic hash
   (HARDEN-1 publication discipline). Entries naming dead
   threads are a designed case (exited-owner frees, P7), not a
   fork defect: PRESERVED whole. One residual window prepare
   cannot close: the lock-free cache-hit path takes no lock,
   so a thread could be inside tls_owner_set's claim window
   (key == TLS_OWNER_CLAIMED) at the fork instant; the child
   could inherit a permanently claimed slot. Readers already
   treat that conservatively: tls_owner_key_wait is bounded
   (1e6 spins) and falls back to the locked span search, so
   the cost is one wasted slot and slower frees for blocks
   whose probe chain crosses it -- never a hang, never a
   wrong answer. Closing it would require locking the hit
   path, destroying the Z-029 design; it is scoped out in
   the guarantee wording instead.

6. TLS KEY REGISTRATION (call_once + tss_create): if the
   first-ever tls_ensure_init raced a fork, the child could
   copy a call_once flag mid-registration and wedge its own
   first call_once. HANDLING: a core constructor (priority
   103, non-debug builds) performs the call_once at load, so
   by the time user threads can exist the key is registered
   and the flag is complete. The surviving thread's tss value
   is preserved across fork by the C library, so its exit
   drain registration survives with it.

7. REGISTRIES AND GLOBAL STATE: the mapping registry, span
   lists, user-arena registry (MA5), retained/pool state and
   statistics all live in static storage guarded by the global
   lock: consistent at prepare's quiescent point, PRESERVED
   whole in the child -- this is what makes parent blocks
   freeable in the child. Audit counters (L1 + core) are
   relaxed atomics: preserved, still exact as call counts.
   In-flight state that is NOT preserved and does not need
   to be: other threads (gone by definition of fork), their
   stacks, and any operation they had not yet begun.

8. OUT OF SCOPE, stated so the guarantee is not over-read:
   the page-pool (src/pagepool) and KV-spill (src/spill)
   surfaces are separate libraries with their own per-object
   mutexes; they are not linked into libmimiralloc and are
   NOT covered. Arena-layer metadata allocated with libc
   malloc is protected by libc's own fork handling, not this
   slice. Fork from a thread that itself holds an allocator
   lock (signal handler, or a callback running under the
   lock -- the allocator has no user callbacks) deadlocks in
   prepare exactly as with the system allocator; not claimed.
   Async-signal-safety remains unclaimed, unchanged.

## Registration discipline

Registration is exactly-once and race-free with initialisation
itself: a prioritised constructor in the platform TU runs a
pthread_once that calls pthread_atfork. Constructors run at
load (executable start, dlopen, or LD_PRELOAD interpose load),
before user threads exist in every ordinary load path, and the
once flag makes any repeat a no-op. No public ABI changes:
the handlers are static, the register entry is internal
(mimir_platform_atfork_register, declared only in the internal
platform header), and nm -D on libmimiralloc.so stays 13.
