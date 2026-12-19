# PORT_ATOMICS.md - Atomics and Memory-Model Deep Dive (MA2 W9)

Crew MA2 (MimirAlloc x86-64 port), slice W9: ATOMICS and MEMORY MODEL.
Base: remote main 6e327086500ea8aa1cd0850d82373f3cd6ffab7b (fetched and
remote-diffed before work; ls-remote confirms that hash governs).
Scope audited: all of src/ and include/ at that commit:

- src/api/mimir_alloc.c (364 lines)
- src/api/mimir_interpose.c (146 lines) - pure forwarding, no synchronisation
- src/core/mimir_core.c (8552 lines)
- src/core/mimir_core.h (857 lines) - declarations and contracts only
- src/platform/mimir_platform.c (329 lines)
- src/platform/mimir_platform.h (197 lines) - declarations only
- include/mimir_alloc.h (470 lines) - NO atomics, no locks: public ABI clean

Method: exhaustive grep for __atomic builtins, _Atomic, C11 atomic
functions, atomic_flag, pthread/C11 locks, call_once/tss, _Thread_local,
spin/wait constructs, fences, volatile, alignment/padding; then a hand
read of every synchronisation-bearing region. Reading only; no builds
run on Mimir (Pi) for this slice.

## Headline verdict

The allocator is LOCK-CENTRIC, not lock-free. One coarse pthread mutex
(platform layer) serialises the central allocator in production builds;
the small-object fast path is a per-thread TLS cache whose bins are only
ever touched by their owning thread. The genuinely cross-thread,
lock-free surface is small and enumerable:

1. Relaxed telemetry/audit counters (the overwhelming majority).
2. The diagnostic-channel re-entrancy guard (one exchange).
3. The TLS owner table (the one real lock-free data structure).
4. The MIMIR_LOCK_SHARD research build: shard mutexes, per-shard
   tallies, and a CAS-loop peak sampler.

Mechanical census (grep, this commit): 142 __atomic builtin call sites
(64 fetch_add, 58 load_n, 10 store_n, 7 add_fetch, 2 compare_exchange_n,
1 exchange_n). Memory orders requested across those sites: 128 RELAXED,
5 ACQUIRE, 5 RELEASE, 2 ACQ_REL, 0 explicit SEQ_CST. Zero atomic_flag,
zero C11 atomic_ library functions (all atomics are GCC __atomic
builtins, plus _Atomic types in the SHARD build only), zero
__sync_ builtins, zero thread_fence/signal_fence, zero volatile
synchronisation, zero spin loops, zero pause/yield/wait instructions
anywhere in src/ or include/.

ARM to x86 direction of risk: TSO is strictly stronger than the ARM64
model for load/load, load/store and store/store ordering, so code that
is correct on ARM64 stays correct on x86-64. The port hazards found are
therefore NOT x86 correctness breaks. They are: (a) one publication
protocol that is wrong on ARM64 and merely MASKED by TSO - the port
would hide a live ARM bug, and any future ARM run or a stricter
compiler/TSan pass on x86 will expose it; (b) no spin loops exist, so
there is nothing to retune for PAUSE; (c) all false-sharing geometry is
built on a 64 B line assumption, which is exact on x86-64 and on the
Pi-class ARM64 hosts, and only a performance (never correctness) issue
on 128 B-line ARM parts.

## Per-site table

Columns: Site (file:line) / Primitive / Requested order / Order the
algorithm actually needs / ARM64 verdict / x86-64 verdict.
Counter families with identical shape are one row listing every line.

### A. Platform locks (src/platform/mimir_platform.c, .h)

| Site | Primitive | Requested | Needed | ARM64 | x86-64 |
|---|---|---|---|---|---|
| mimir_platform.c:190 global lock | pthread_mutex_t, PTHREAD_MUTEX_INITIALIZER, normal type | mutex semantics (acquire on lock, release on unlock, full synchronisation) | acquire/release pair | OK | OK - identical POSIX semantics both archs |
| mimir_platform.c:208-217 global_lock | trylock, on EBUSY relaxed fetch_add, then blocking lock | RELAXED counter; mutex for the lock itself | RELAXED counter (telemetry only) | OK | OK - trylock-then-block is arch-neutral; no spinning, futex wait in kernel both archs |
| mimir_platform.c:198,202 contention tally | plain uint64_t + __atomic_load_n / fetch_add | RELAXED | RELAXED (exact count, no ordering payload) | OK | OK |
| mimir_platform.c:245-258 shard lock slot (SHARD build) | struct { _Alignas(64) pthread_mutex_t mutex; char padding[64]; } | n/a (geometry) | one lock per cache line | See geometry section: stride is 128 B on glibc (40 B mutex + 64 B pad, 64 B alignment rounds 104 to 128) | Same 128 B stride; 2 lines per lock, safe |
| mimir_platform.c:260-307 shard locks + held-mask (SHARD build) | pthread mutexes x4; _Thread_local held-mask; plain arrays mimir_shard_acq / mimir_shard_violations via __atomic RELAXED add/load | RELAXED counters; mutex ordering | RELAXED | OK | OK |
| mimir_platform.c:32 page_size | sysconf query per call, no cache, no static | n/a | n/a | OK - no racy lazy-init cache exists | OK |

### B. L1 audit counters (src/api/mimir_alloc.c)

| Site | Primitive | Requested | Needed | ARM64 | x86-64 |
|---|---|---|---|---|---|
| mimir_alloc.c:115-118,122,129,136,143 (malloc/calloc/realloc/free) and :161-166,174,193,197,214,235,302-307,314,331-333,347,354,361 (aligned/posix/usable/stats/trim/reallocarray/memalign/valloc/pvalloc) | plain unsigned long globals, _Alignas(64) each; __atomic_fetch_add 1 | RELAXED | RELAXED - pure call counts, read only by test-only static builds | OK | OK - fetch_add is LOCK XADD on x86, LDADD/STADD on ARMv8.1 LSE hosts, LL/SC loop on baseline ARMv8.0 (Pi Cortex-A72): correct all, cost differs only |

Interpose TU (mimir_interpose.c, whole file): no atomics, no locks, no
statics - pure forwarding. No port action.

### C. Core counters - production build (src/core/mimir_core.c)

Design rule in the code (E-005 discipline): counters that can move
without the lock are updated with relaxed __atomic builtins on PLAIN
(non-_Atomic) objects; counters that only move under the global lock
are plain variables with plain accesses. The __atomic-on-plain-type
form is a GNU extension posture: the builtin operations themselves are
atomic and correctly ordered as requested on both archs; strict C11
would want _Atomic types. Flagged once as L6 below, not per row.

| Site | Primitive | Requested | Needed | ARM64 | x86-64 |
|---|---|---|---|---|---|
| core.c:446-455 mimir_live_bytes decl | _Atomic size_t ONLY under MIMIR_LOCK_SHARD (duplicated nested ifdef, see L4 note); plain size_t in production | n/a | production: lock serialises all access | OK | OK |
| core.c:518-535,539-553 decls; increments :567,573,609,633 and snapshot loads :6059,6630,6656-6702,6754-6778 | pre/post-lock failure tallies (alloc_failures, posture_nulls, unlock/drain/trim/free lock failures, budget_failures :602,609) - plain uint64_t, _Alignas(64) each, __atomic_fetch_add / __atomic_load_n | RELAXED | RELAXED - telemetry, snapshot tolerates skew by design | OK | OK |
| core.c:520-522,1563,1722 audit published; :1341,1355 mapping retired; :2809,3135 span published/retired; :4088,4141,4175,5303,5383,5424,5553,5619,5773 small alloc/free | plain unsigned long globals + __atomic_fetch_add, mostly under lock, small-path pair (audit_small_alloc/free, :2220-2221, _Alignas(64)) also on the lock-free TLS hit path | RELAXED | RELAXED | OK | OK |
| core.c:753-766,783,801,815,860,870,1291,1295-1296 metadata / double-free / poison detection tallies | _Atomic uint64_t (real _Atomic even in production) + __atomic_fetch_add; getters :1023-1041 atomic loads | RELAXED | RELAXED | OK | OK - the cleanest-typed counters in the file |
| core.c:3289-3290,3303,3307,3387,3393 live-release detection tallies | _Atomic uint64_t + relaxed fetch_add / load_n; note refusal state (bad span/sig) is plain and lock-held | RELAXED | RELAXED | OK | OK |
| core.c:192-342 Z-019 lock histograms (MIMIR_LOCK_HIST builds only) | shared hist struct updated ONLY under the global lock (plain); anomalies/lock_failures via relaxed fetch_add off-lock (:280,309,316,332); snapshot :344-352 copies the whole struct with NO lock and reset :353 memsets with no lock | RELAXED for the two counters; none for the struct | counters RELAXED OK; struct copy needs the lock it does not take | Debug-only race, both archs equally (L6) | Same; x86 TSan in CI is where this will be seen first |
| core.c:8463-8467,8483-8549 batch counters | plain uint64_t x5, ALL accesses via __atomic (add_fetch / load_n) | RELAXED | RELAXED | OK | OK |
| core.c:4371-4382 with :5452-5453 TLS exit-drain counters | plain uint64_t; writers do plain += UNDER the global lock in the TSS destructor; getters are lock-free __atomic_load_n | RELAXED load; plain locked write | writer serialisation by the lock; reader needs only a non-torn value | Practically OK (aligned 64-bit), strict-C11 mixed plain-write/atomic-read race (L6) | Same practical OK; TSan flags it |
| core.c:2489,2493,2764 mimir_span_page_size | _Atomic size_t; store in span_acquire_locked, load in span_length_is_true | RELAXED store and load | RELAXED suffices: the store is idempotent (same page size every span), happens under the lock, and the value orders nothing else - span fields are ordered by the mutex | OK | OK |
| core.c:2638-2667 peak sampler, production branch | plain reads and plain max-write, all under the global lock | none (lock) | lock | OK | OK |

### D. Diagnostic channel guard (core.c:665-668, 948-1017)

| Site | Primitive | Requested | Needed | ARM64 | x86-64 |
|---|---|---|---|---|---|
| core.c:948 mimir_diag_guard claim | __atomic_exchange_n(guard, 1) on plain int | ACQ_REL | ACQ_REL - it is a try-lock: winner must acquire prior reporter state and release its own writes on clear | OK | OK - LOCK XCHG on x86 is stronger than needed, harmless |
| core.c:1000 guard clear | __atomic_store_n(guard, 0) | RELEASE | RELEASE | OK | OK |
| core.c:953,994,997 emitted/suppressed counts | __atomic_fetch_add on plain uint64_t | RELAXED | RELAXED | OK | OK |
| core.c:957-958 max_depth_seen | PLAIN write (guard = 1) inside the guard; atomic load at :1017 outside it | plain write vs RELAXED load | an atomic store, for strict correctness | Benign in practice both archs (aligned word, value only ever 0 then 1); strict race, see L5 | Same |
| core.c:657-663 mimir_diag_last_cause | _Thread_local ONLY in SHARD build; PLAIN shared int in production, written under lock or at pre-lock gates, read by the failing thread after unlock | none | thread-local (as the SHARD build already has it) | Real cross-thread label race, production build, both archs - impact is a mislabelled diag line only; see L3 | Same - TSO does not fix a same-address write/write race on a label |

Note: the guard is NOT a spinlock. A nested or concurrent report is
counted (suppressed) and dropped; nothing loops on it. No PAUSE/YIELD
question arises.

### E. TLS owner table - the one lock-free data structure (core.c:4436-4650)

Open-addressing table, 65536 entries x 64 B, key = block pointer,
0 = empty, 1 = tombstone. It routes every small free: own-thread
records go to the caller's TLS bin lock-free; foreign records go to
the central locked path. Readers run WITHOUT the allocator lock
(core.c:4498ff get, :4556ff is_handed probe in free at :8078, hit path
in tls_alloc at :5508). This table is where the memory model bites.

| Site | Primitive | Requested | Needed | ARM64 | x86-64 |
|---|---|---|---|---|---|
| core.c:4498,4527,4556,4581,4614,4636 key probes (all five functions) | __atomic_load_n(key) | ACQUIRE | ACQUIRE on the key, IF the payload were published before the key (see L1: it is not) | Acquire load itself is right; the protocol it serves is broken (L1) | Same code, failure masked by TSO (L1) |
| core.c:4532-4542 owner_set CLAIM path | CAS key 0/tombstone to ptr, then store span, then store owner | CAS ACQ_REL (success) / RELAXED (failure); span RELAXED; owner RELEASE | Payload stored BEFORE the claiming release-CAS, or key store RELEASE after payload with readers acquiring - i.e. release publication | FAIL: stores after the CAS can be observed by a reader that already saw the key, with span/owner still 0 or stale (L1) | Masked: TSO orders store/store and the CAS is a full barrier, so payload lands after key in visibility order and reader loads stay in order - works by hardware grace, not by the code |
| core.c:4498-4502 owner_set EXISTING-record path | load key ACQUIRE; store span RELAXED; store owner RELEASE | span+owner as one consistent pair for concurrent relaxed readers | a pair order readers can pair with (acquire load of owner, or seqlock discipline) | FAIL (weaker form of L1): reader at :4562-4564 loads owner RELAXED then span RELAXED and can pair a NEW owner with an OLD span (or vice versa) | Masked by TSO load/load and store/store ordering in practice |
| core.c:4546-4568 owner_get | load key ACQUIRE; load owner RELAXED; load span RELAXED (bit 0 masked off) | ACQUIRE key; payload loads that synchronise with publication | ACQUIRE key only | Can return owner 0 / span NULL (or a previous lifecycle pair) for a live record; most callers fall back to tls_find_span_locked on NULL span, which bounds but does not erase the hazard - the free router at :8078 trusts a non-NULL pair to choose own-thread vs cross-thread course | Masked by TSO |
| core.c:4572-4593 owner_clear | store owner 0 RELAXED; store span 0 RELAXED; store key TOMBSTONE | last store RELEASE | RELEASE tombstone with payload zeroed before it | OK in isolation: release orders the zeroes before the tombstone is visible; a reader racing on the OLD key value can still read the zeroed pair - same fallback caveat as get | OK, same caveat |
| core.c:4627-4650 owner_set_handed | load span RELAXED, modify bit 0 in a register, store span | RELEASE store; load plain | an atomic RMW (fetch_or / fetch_and) - this is a read-modify-write shared with set and clear | LOST-UPDATE RACE, both archs (L2): a concurrent owner_set span store or owner_clear zeroing can be overwritten by the stale loaded value, resurrecting a span word (with or without the handed bit) after clear | ALSO BROKEN on x86: atomicity, not ordering - TSO does not make a separate load+store atomic |
| core.c:4605-4625 owner_is_handed | load key ACQUIRE; load span RELAXED, test bit 0 | as get | as get | Same masking story as get | Masked by TSO |

The header comment at core.c:4436-4445 states the protocol as claim
the key with a CAS, THEN store span and owner, and calls that the
publication order. That order is inverted for lock-free publication
on any weak model: the payload must be written before the pointer
that reveals it, with release semantics on the revealing store/CAS
and acquire on the consuming load. See L1.

### F. TLS cache, bins, tallies, thread handoff (core.c:4289-5840)

| Site | Primitive | Requested | Needed | ARM64 | x86-64 |
|---|---|---|---|---|---|
| core.c:4710 tls state | static _Thread_local _Alignas(64) struct tls_state (bins, bin_len, bin_settled, pending, handed, counters) | TLS (no ordering) | TLS only - bins are touched solely by the owning thread; cross-thread frees never touch a foreign bin, they go through the owner table plus the central lock | OK - the design's load-bearing invariant, arch-independent | OK |
| core.c:4713-4732 TSS key registration | once_flag + call_once(tls_register_key); tss_set per thread; tls.initialized is a TLS plain flag | C11 call_once (implementation synchronises, effectively seq_cst) | exactly-once key creation | OK | OK |
| core.c:5434-5460 TSS destructor / exit drain | takes the global lock, flushes and drains the exiting thread's bins, plain += on exit counters under that lock (see C row) | mutex | mutex | OK | OK - thread-exit handoff is lock-mediated, no lock-free migration of bins exists or is needed |
| core.c:4741-4800 binned tally (tls_tally; per-shard tables in SHARD build) | plain struct array, accessed ONLY in _locked functions | none | the central (or owning shard) lock, which every call site holds | OK | OK |
| core.c:1765-1854, 3577, 3741, 4035-4038, 4162-4167, 4267, 5069-5072, 5133-5134, 5297-5298 span free lists | intrusive singly-linked list via first word of each free block; push and pop in small_alloc_locked, small_free_locked, tls_take_one_locked, tls_return_one_locked and kin | plain loads/stores | the central (or shard) lock - every push/pop site is in a _locked function; the TLS bins that feed them are thread-private arrays, NOT this list | OK both archs: there is NO lock-free free-list push/pop anywhere in the allocator (no Treiber stack, no CAS on free_head) | OK |
| core.c:8078-8160 cross-thread free routing | lock-free owner_get probe, then global lock, find_span under lock, small_free under lock, owner_clear, unlock | probe RELAXED/ACQUIRE mix (section E); handoff itself mutex | mutex for the handoff; probe only needs to be conservative (a missed record falls to the legacy locked path at :8164) | Handoff OK; probe subject to L1/L2 | Handoff OK; probe masked |
| core.c:256,258,603,756,767,3293,2037 TLS scalars (z19 tag/stamps, budget_refused, z066/z067/z070 labels, shard hint) | _Thread_local plain ints | none | none - setter and consumer are the same call on the same thread, by documented design | OK | OK |

### G. SHARD research build only (MIMIR_LOCK_SHARD; not production)

| Site | Primitive | Requested | Needed | ARM64 | x86-64 |
|---|---|---|---|---|---|
| core.c:2086-2137 shard_lock_all / unlock_all / global composite | shard mutexes in ascending index, global LAST; rollback unwinds in reverse | mutex order discipline | fixed global order (deadlock freedom) | OK | OK |
| core.c:539-541,2203-2210,446 shard-build _Atomic shared totals (bytes requested/allocated/released, live_spans, live_span_bytes, live_small_objects, live_bytes) | declared _Atomic, but updated with PLAIN C operators (about 35 sites: :1324,1352,1562,1569-1570,1721,1724-1725,2807-2808,3110-3120,4083-4087,4140,4174,4876-4877,4898-4902,5270-5272,5368-5369,5422,5545-5548,5614-5616,5740,5754,7677,7682-7683) | implicit SEQ_CST (plain RMW on a C11 _Atomic object) | RELAXED would suffice - every update sits under a shard or global lock; only cross-shard visibility of totals needs atomicity | Correct but expensive: seq_cst RMW on AArch64 lowers to barriered LL/SC or LSE atomics with full ordering - the shard build pays seq_cst prices for relaxed work | Correct, cheaper relatively: LOCK XADD / LOCK-prefixed ops; still far costlier than the plain locked updates the production build uses |
| core.c:2647-2659 peak sampler, SHARD branch | loads live_bytes, live_span_bytes (both _Atomic here) and mimir_pool_bytes (PLAIN size_t, :495) via __atomic_load_n; CAS loop on mimir_stats_peak_mapped (PLAIN uint64_t, :547) | all loads RELAXED; CAS strong (weak flag 0), RELAXED success and failure, in a retry loop | RELAXED is fine for a telemetry max; the ADDRESSED OBJECTS should be _Atomic or lock-covered | Mixed plain/atomic access to pool_bytes and peak_mapped: pool_bytes is written with plain += / -= at :1086,1102 under the global set while a single-shard sampler can load it atomically - strict data race, SHARD build only (L4) | Same strict race; hardware-benign (aligned words), TSan-visible |
| core.c:6655 stats snapshot peak read | plain read of peak_mapped | none | in SHARD build the snapshot holds all shards plus global, which excludes CAS writers - practically ordered by the locks | OK in practice | OK in practice |

### H. Everything else swept, with negative results

- No atomic_flag / test-and-set spinlock anywhere (grep: zero hits).
- No CAS loop anywhere except the SHARD peak max (G row) - and it is
  a strong CAS (weak parameter 0), so no spurious-failure handling
  question arises on ARM LL/SC.
- No hand-rolled spin/wait loop: the only for(;;) in the tree
  (core.c:5979) is the budget reclaim loop inside budget_admit_locked,
  which makes progress by trimming and exits on refusal - it is
  lock-held work iteration, not a synchronisation wait.
- No barrier/fence instructions hand-written; the single fence in the
  tree is _mm_lfence before __rdtsc at core.c:242, inside the
  MIMIR_LOCK_HIST stamp function, already guarded by
  defined(__x86_64__) / defined(__i386__) with a CLOCK_MONOTONIC_RAW
  fallback for other hosts - i.e. the one x86-ism present is already
  arch-conditional and compiles on ARM. TSC artefact handling
  (negative or 2^48-plus deltas dropped as anomalies) is a
  measurement concern, not synchronisation.
- Headers (mimir_core.h, mimir_platform.h, mimir_alloc.h): no atomic
  types cross the ABI; snapshot structs are plain data filled under
  locks or from atomic loads at the .c sites tabled above.

## Spin loops, wait hints, and TSO behaviour (hazard class b)

There are no spin loops to port. Every contended wait in the allocator
blocks in the kernel on a pthread mutex (futex on Linux, both archs):
the global lock, the four SHARD mutexes, and nothing else. The global
lock path (platform :208-217) does one trylock purely as a contention
PROBE, then blocks - it never retries in userspace. The diag guard
never retries either (section D). Consequences for the port:

- No ARM yield instruction and no x86 PAUSE instruction exists or is
  needed; adding one would require first adding a spin loop, which
  would be a design change, not a port fix.
- TSO vs weak-model spin behaviour (lock-stepping, store-buffer
  fairness) is moot here.
- The one timing loop-adjacent facility, the Z-019 rdtsc stamp, is
  already arch-guarded (section H).

## False-sharing geometry (hazard class c)

All padding/alignment in the tree assumes a 64 B cache line (the
code's Z-016 / Z-040 rule: a lock word or hot counter never shares a
line). Verdicts:

- x86-64: line size is 64 B on every admitted host class. Every
  _Alignas(64) counter (api :115-118 and siblings; core :548-553,
  :602, :2220-2221; platform :198) sits exactly on its own line.
  Geometry is EXACT - no change needed, no benefit available from
  128 B padding on x86.
- ARM64, Pi-class (Cortex-A72/A76) and Neoverse N1/N2/V-series: 64 B
  lines - same exact fit. This is the geometry the code was proven
  under, and it carries over unchanged.
- ARM64 with 128 B lines (Apple Silicon; a minority of server parts):
  pairs of adjacent _Alignas(64) counters share one line, and two
  adjacent tls_owner_entry records (exactly 64 B each, asserted at
  core.c:4458) share one line. PERFORMANCE ONLY: the owner table is
  65536 x 64 B = 4 MiB and hash-scattered, so co-line entries are
  rarely hot together; the audit counters are one writer-class each.
  No correctness exposure on either model - atomics stay atomic
  regardless of line sharing. Flag for a future perf slice, not a
  port blocker, and NOT to be fixed by inflating entries to 128 B:
  that would double the owner table to 8 MiB for a host class the
  allocator does not currently target.
- Shard lock slot (platform :245-249): as tabled in section A, the
  struct stride is 128 B on glibc (40 B mutex + 64 B pad, rounded up
  by the 64 B alignment) - so on x86 each shard mutex actually gets
  two lines to itself, and on a 128 B-line ARM part exactly one. The
  comment at :235-237 says cache-line-sized slot; the arithmetic
  overshoots on 64 B-line hosts. Harmless, worth a comment correction
  in a later slice.
- struct tls_state (core.c:4710): _Alignas(64) thread-local. TLS
  blocks are large (bins alone are 20 classes x 16 pointers) and
  allocator-placed per thread; the alignment guarantees a thread's
  hot counters do not share their FIRST line with a neighbour's TLS
  block on 64 B-line hosts. On 128 B-line hosts the guarantee halves
  in the usual way. No action.
- Span headers and descriptors are lock-guarded, so their field
  layout has no false-sharing exposure beyond lock-line contention
  on the mutexes themselves (covered above).

## Latent ordering bugs (either arch) - FLAGGED, NOT FIXED in this slice

Per the bug law these are reported plainly; this slice changes no
code. Ordered worst first.

- L1 (WORST; ARM-live, x86-masked) TLS owner table publication is
  inverted. tls_owner_set (core.c:4532-4542 claim path; :4498-4502
  existing-record path) publishes the key with an ACQ_REL CAS and
  only THEN stores the payload (span RELAXED, owner RELEASE), while
  readers (owner_get :4546-4568, is_handed :4605-4625, and the
  lock-free callers in tls_alloc and mimir_core_free) load the key
  ACQUIRE and the payload RELAXED. No happens-before edge runs from
  the payload stores to a reader that observed the key: on ARM64 a
  cross-thread free can read owner 0 or span 0/stale for a record
  whose key is already visible, and can pair a new owner with an old
  span on the update path. Most call sites fall back to a locked
  span search on a NULL span, which is why this has not bitten in
  the recorded ARM runs - but the free router at core.c:8078 trusts
  a non-NULL (owner, span) pair to pick the own-thread course, so a
  torn pair is a correctness exposure, not just telemetry skew.
  x86-64 TSO masks it completely (store/store and load/load are
  ordered, the CAS is fully fenced): THE PORT HIDES THIS BUG, IT
  DOES NOT FIX IT. Any x86-only validation of the port will pass
  over it; it will resurface on ARM, under TSan on x86, or under a
  compiler that exploits the C11 race. Correct shape (for the owning
  slice, not this one): store span and owner first, then publish
  the key with a RELEASE store/CAS; readers keep ACQUIRE on the key
  and may then read the payload RELAXED.
- L2 (both archs; atomicity, not ordering) tls_owner_set_handed
  (core.c:4642-4645) is a non-atomic read-modify-write of the span
  word (load RELAXED, flip bit 0, store RELEASE) racing the plain
  atomic stores of tls_owner_set and the zeroing stores of
  tls_owner_clear. The comment at :4595-4604 claims exactly one
  writer per lifecycle phase, but the cross-thread freer is a second
  writer by design (it clears the record at core.c:7976/8100/8140
  courses). A set_handed store landing after a clear resurrects the
  span word inside a tombstoned entry; a set store landing between
  the load and store silently drops the handed bit (or the reverse).
  TSO does not help: the load and store are separate operations on
  every architecture. Needs an atomic fetch_or/fetch_and discipline
  or a lock-side rule, in the owning slice.
- L3 (both archs; benign impact) mimir_diag_last_cause is a plain
  shared int in the production build (core.c:663) while the SHARD
  build correctly makes it _Thread_local (:658). Writers set it
  under the lock or at pre-lock gates; the reader is the same
  thread after unlock - but another thread's failing call can
  overwrite it in between, and pre-lock writers race each other
  outright. Worst case is a mislabelled diagnostic line (the value
  is documented as never a decision input), so impact is cosmetic;
  it is still a genuine C11 data race the port carries unchanged.
- L4 (SHARD build only; strict race, telemetry impact)
  mimir_stats_peak_update_locked's SHARD branch (core.c:2647-2659)
  performs __atomic loads/CAS on two objects declared PLAIN:
  mimir_pool_bytes (:495, plain-written at :1086/:1102 under the
  global set, concurrently loadable by a single-shard sampler) and
  mimir_stats_peak_mapped (:547). Hardware-benign on both archs;
  formally a data race; the fix is declaration hygiene (_Atomic on
  both, or sampler under the global set) in the SHARD slice.
- L5 (both archs; benign) mimir_diag_max_depth_seen (core.c:668)
  is written with a plain store at :957-958 (inside the diag guard)
  and read with an atomic load at :1017 (outside it). Aligned-word
  tearing is impossible on either arch and the value is monotone
  0-to-1, so the practical risk is nil; formally it is the same
  mixed-discipline race as L6.
- L6 (discipline family; both archs) Mixed plain/atomic access to
  the same objects: (i) the E-005 counter family uses __atomic
  builtins on non-_Atomic plain objects throughout (legal GNU
  practice, correct codegen on ARM64 and x86-64, but outside strict
  C11 - a -fsanitize=thread build on x86 will report these);
  (ii) TLS exit counters: plain += under the lock (:5452-5453) vs
  lock-free atomic loads (:4376,4382); (iii) Z-019 histogram
  snapshot/reset (core.c:344-360) copy and memset the shared struct
  with no lock while lock-held writers and off-lock atomic anomaly
  counters move it (MIMIR_LOCK_HIST builds only). None of these can
  produce a wrong allocation decision (Invariant 8: counters drive
  no decisions); all are telemetry-grade. They matter to the port
  for one reason: x86 CI is where TSan runs cheapest, and a port
  validation that turns TSan on will light up this family first.
  Triage them as known-benign or fix the types in a follow-up;
  do not let them be mistaken for L1/L2, which are real.

Also noted, NOT bugs: the triplicated nested ifdef ladders at
core.c:446-455, :657-663 and :2203-2213 (the inner MIMIR_LOCK_SHARD
test repeats the outer one verbatim) are dead-branch clutter that
happens to select the right declarations today; a cleanup slice
should flatten them before someone edits only one copy.

## Port action summary

- Required for x86-64 correctness: NONE. No site needs a stronger
  order, a fence, a PAUSE, or a geometry change to run correctly on
  TSO; every ARM-proven ordering is sufficient, and POSIX mutex/TSS
  semantics are arch-identical.
- Required for honesty of the port: L1 and L2 must be carried as
  known latent bugs on BOTH architectures - x86 test passes must
  not be cited as evidence they are gone. L1 is the single worst
  finding of this audit.
- Recommended follow-ups (other slices): fix L1 publication order
  and L2 RMW in the TLS-owner slice; make diag_last_cause
  _Thread_local in production (L3, matches the SHARD build);
  _Atomic-type the SHARD peak objects (L4) and the E-005 counter
  family when TSan enters CI (L6); correct the shard-slot comment
  (128 B stride, not one 64 B line).
- Perf watch on x86 only: relaxed fetch_add counters lower to LOCK
  XADD - on the TLS hit path (audit_small_alloc/free) that is one
  locked op per hit where ARM LSE hosts pay a plain LDADD; if the
  x86 perf wave profiles the hit path as counter-bound, that is a
  batching question for the perf slice, not an ordering question.

End of W9 atomics audit. Site rows tabled: 40 grouped rows covering
all 142 __atomic call sites, 2 mutex families, the C11 once/TSS
machinery, every _Thread_local, every free-list push/pop family, and
all alignment/padding sites in src/ + include/.
