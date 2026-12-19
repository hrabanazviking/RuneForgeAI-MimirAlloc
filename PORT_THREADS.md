# PORT_THREADS.md — MA2 W14-R: Threading & TLS Portability Audit, RE-VERIFIED (ARM64 → x86-64)

**Verification basis:** every citation in this document was re-checked by
W14-R directly against the governing tree — remote `main`
`6e327086500ea8aa1cd0850d82373f3cd6ffab7b` of
`hrabanazviking/RuneForgeAI-MimirAlloc`, fetched on Mimir
(device homelink-c2ba12) and checked out in worktree
`~/mimiralloc-ma2-w14` on branch `yrsa/ma2-port-threads`.
This document replaces the first W14 audit, which was written against the
stale local checkout `776ca8c` (336 commits behind). Where the governing
tree contradicts the first audit, this document says so plainly and the
governing tree wins.

**Scope:** all of `src/` + `include/`, one lens only: per-thread state
(TLS storage, thread lifecycle, thread caches, exit cleanup, bootstrap
reentrancy, fork-safety of per-thread state). Atomic orderings are W9's
lens, except where W1's already-banked finding is referenced (see §8).
File sizes at 6e327086: `src/api/mimir_alloc.c` 364 lines,
`src/api/mimir_interpose.c` 146, `src/core/mimir_core.c` 8552,
`src/core/mimir_core.h` 857, `src/platform/mimir_platform.c` 329,
`src/platform/mimir_platform.h` 197, `include/mimir_alloc.h` 470,
`Makefile` 2671.

## Headline verdict — CORRECTED

**The first W14 headline ("there is no per-thread state to port") is
false at the governing tree.** Between 776ca8c and 6e327086 the tree
gained a complete per-thread cache (Z-029, implementing the Z-028
contract in `tests/contract/mimir_tls_cache_z028.h`), C11 thread-specific
storage for its exit drain, `call_once` initialisation, an optional
sharded-lock geometry (Z-039, `MIMIR_LOCK_SHARD` builds only), and a
shared owner table (Z-029/Z-040). Per-thread state exists, is
substantial, and had to be audited — which is what the corrected
sections below do.

The port conclusion nevertheless survives in weakened form: **no
threading/TLS mechanism in the governing tree behaves differently on
x86-64 than on ARM64**, so no code change is required for x86-64
correctness. The reasons are entirely different from the first audit's:
the TLS that exists uses the compiler-default dynamic TLS model under
`-fPIC` (the `dlopen`-safe model on both arches), thread identity is
carried only through the opaque C11 `thrd_t` API plus two static asserts
that hold identically on LP64 glibc, and every lock is statically
initialised. Revised counts: **16 sites — port-correctness differences
0 · performance 1 · none 15** (first audit: 14 sites, perf 2, on a tree
that no longer exists). One threading-relevant defect is carried by
reference, not counted as a port difference: W1's F-01 (see §8).

## Per-claim verification of the first W14 audit (8 items)

1. **"Zero `__thread`/`_Thread_local` and zero `pthread_key_*` in
   src/+include/" — CORRECTED (half false).** `pthread_key_*`: still
   zero hits (grep, governing tree). `_Thread_local`: **present, 12
   declarations** — `src/core/mimir_core.c:256-258` (Z-19 lock-hold
   tracking), `:603`, `:657`/`:660` (diag cause, debug/non-debug
   branches), `:756`, `:767`, `:2037` (shard hint), `:3293`, `:4710`
   (the Z-029 cache state itself), and
   `src/platform/mimir_platform.c:260` (shard held-mask, shard builds
   only). `__thread` (GNU spelling): zero hits; the C11 spelling is used
   throughout.
2. **"No thread cache — cache size 0 (mimir_core.c:807, INC-G003-04)" —
   CORRECTED (false).** The cited comment survives, moved:
   `src/core/mimir_core.c:1743` still says "no thread-local cache exists
   in this slice (INC-G003-04)" — but that is the G-003 span-path
   comment, and it is now stale relative to the same file. The Z-029
   cache at `mimir_core.c:4651-4710` is real: `struct tls_state` with
   bins of 20 classes × 16 blocks (`MIMIR_TLS_CLASS_COUNT` 20,
   `MIMIR_TLS_BIN_CAPACITY` 16, defined in
   `tests/contract/mimir_tls_cache_z028.h`, included at
   `mimir_core.c:4360`), worst-case cached free bytes 102,400 per thread
   (contract header), and the core object's `.tbss` measures 0x1610 =
   5,648 bytes of TLS per thread (measured by W14-R: `cc -fPIC` compile
   of `mimir_core.c` at 6e327086 on the ARM64 host, `readelf -S`).
3. **"Single global mutex, PTHREAD_MUTEX_INITIALIZER
   (mimir_platform.c:140)" — CORRECTED (line moved; "single" now
   qualified).** The global lock stands at
   `src/platform/mimir_platform.c:190`:
   `static pthread_mutex_t mimir_global_lock = PTHREAD_MUTEX_INITIALIZER;`
   (comment :183-189; header restatement `mimir_platform.h:126`).
   It remains the only lock in a default build. A `MIMIR_LOCK_SHARD`
   build adds 4 shard mutexes, likewise statically initialised
   (`mimir_platform.c:250-256`, `MIMIR_PLATFORM_SHARD_COUNT` 4,
   `mimir_platform.h:173`); no Makefile line defines `MIMIR_LOCK_SHARD`,
   so the sharded geometry is opt-in, not the shipped default.
4. **"J-002 owner-thread record via thrd_t memcpy + thrd_equal
   (mimir_core.c:241-256, 744-749, 2957-2972)" — CONFIRMED in mechanism,
   lines corrected.** Definition and assert:
   `mimir_core.c:431-433` (`MIMIR_OWNER_THREAD_OFFSET` 96;
   `_Static_assert(sizeof(thrd_t) <= 4096 - 96)`). Recorded via
   `thrd_current()` + `memcpy` at `:1541-1543` and `:1714-1716`;
   read back and compared with `thrd_equal` at `:8264-8271`. The
   governing tree additionally counts the small-object half through the
   Z-029 owner table (§8) and asserts the stronger
   `sizeof(thrd_t) == sizeof(uint64_t)` at `:4364`. Both asserts hold on
   LP64 glibc ARM64 and x86-64 (`thrd_t` = `pthread_t` = 8 bytes).
5. **"No constructor/pthread_once in the allocator (mimir_core.c:79-82)"
   — CORRECTED (half false).** `pthread_once`: zero hits, and there is
   still no `__attribute__((constructor))`. But the C11 equivalent of
   pthread_once exists: `static once_flag tls_once = ONCE_FLAG_INIT`
   (`mimir_core.c:4714`), `call_once(&tls_once, tls_register_key)` at
   `:4731`, registering a C11 `tss_t` key (`tss_create` :4718, `tss_set`
   :4732) whose destructor drains the cache at thread exit. The cited
   header comment survives at `mimir_core.c:85-88` ("No allocation, no
   constructor, no init step…") but now describes only the
   registry/global-lock bootstrap; read alone it misleads about the TLS
   path (noted, not edited — this audit does not change source).
   Registry anchors themselves are at `mimir_core.c:436-443`.
6. **"Fork-safety not claimed (src/api/mimir_alloc.c:78,
   include/mimir_alloc.h:120)" — CONFIRMED, lines corrected.**
   `src/api/mimir_alloc.c:80`: "No async-signal-safety and no
   fork-safety is claimed." `include/mimir_alloc.h:177`: "No fork-safety
   claim is made (U-17..U-21 remain open)." `pthread_atfork`: zero hits.
   The hazard is now broader than the first audit described (a forked
   child also inherits one thread's TLS cache image while other threads'
   binned blocks stay tally-counted in the core), but it remains
   disclosed, unclaimed, and arch-identical.
7. **"Makefile has no -ftls-model (Makefile:43, 247-256)" — CONFIRMED
   as to the flag, lines corrected, conclusion reversed (see §TLS).**
   Grep for `ftls-model` and for `tls` in the Makefile: zero hits.
   `CFLAGS` is at `Makefile:43`
   (`-std=c11 -Wall -Wextra -Werror -pthread -Iinclude -Isrc -O3`);
   shared objects add `-fPIC -fvisibility=default/hidden` at
   `Makefile:283-289` (duplicated for the DCFLAGS/HCFLAGS variants at
   :1475-1481 and :1654-1660).
8. **TLS owner table (added by the coordinator from W1's core audit,
   fa57ac7) — see §8.** The mechanism stands at 6e327086 essentially as
   W1 cited it.

## TLS model finding — CORRECTED (no longer moot)

TLS exists, so the model question is live — and the answer is benign.
No `-ftls-model` is requested anywhere, so the `-fPIC` shared objects
use the compiler default for PIC: the dynamic model. Evidence from the
governing tree compiled on the ARM64 host (W14-R, command in §basis):
`mimir_core.o` carries `R_AARCH64_TLSDESC_*` relocations — ARM64's
dynamic-TLS form; the x86-64 equivalent is global-dynamic
(`__tls_get_addr`). Neither arch gets initial-exec for these objects,
so the classic early-init/`dlopen` surplus-DTV hazard does not arise.
The static (non-PIC) objects use the local-exec model for the library's
own TLS, which is also safe for a statically linked consumer. Forward
note retained from the first audit, now as a guard rather than a
hypothetical: do not add `-ftls-model=initial-exec` to the shared build;
with a real cache in TLS it would become a live `dlopen` failure mode,
identical in shape on both arches.

## Bootstrap-trap verdict — PASS, by mechanism (reasoning reversed)

The first audit passed this because there was nothing to bootstrap.
The governing tree passes it because the bootstrap that exists is
built to be recursion-safe (contract S9, summarised at
`mimir_core.c:4295-4302`):

1. Cache storage is zero-initialised static TLS — the empty cache needs
   no allocation and no setup before first use (`mimir_core.c:4710`,
   `tls_ensure_init` :4726-4733).
2. The only first-touch act is `call_once` + `tss_create`/`tss_set`,
   explicitly "never under the central lock and never through a public
   entry point" (:4723-4725).
3. The locks are statically initialised (global :190; shard :250-256).
4. Registry anchors/counters remain static storage in their defined
   starting state (`mimir_core.c:85-88`, registry at :436-443).
5. No constructor exists. The one image destructor
   (`mimir_core.c:7075`) first drains the calling thread's TLS cache
   (`tls_unload_drain`, contract S6 ordering) and then releases retained
   empty spans; it allocates nothing.

## Per-site table (corrected; all lines at 6e327086)

| # | file:line | mechanism | ARM64 verdict | x86-64 verdict | class |
|---|-----------|-----------|---------------|----------------|-------|
| 1 | `src/core/mimir_core.c:256-258, 603, 657, 660, 756, 767, 2037, 3293, 4710`; `src/platform/mimir_platform.c:260` | `_Thread_local` declarations: **12 exist** (first audit said none) | TLS storage, dynamic model under -fPIC | Identical | none |
| 2 | whole tree | `pthread_key_*`: none. C11 `tss_t` instead: `mimir_core.c:4712-4732` | No pthread key; tss key created via call_once | Identical | none |
| 3 | `Makefile:43, 283-289` | TLS model: none requested; `-fPIC` only | Default dynamic TLS (TLSDESC relocs measured) | Default global-dynamic; equally dlopen-safe | none |
| 4 | `src/platform/mimir_platform.c:190` | Global lock: `PTHREAD_MUTEX_INITIALIZER`, default/NORMAL, static storage | Statically usable from first concurrent call | Identical semantics; `pthread_mutex_t` size differs by arch but is never exposed or offset-assumed | none |
| 5 | `src/core/mimir_core.c:4651-4710`; contract header `tests/contract/mimir_tls_cache_z028.h` | **Thread cache EXISTS (Z-029)**: 20 classes × 16 blocks/thread, batch 8, ≤102,400 cached free bytes/thread, .tbss 5,648 B/thread (core object) | Cache hits are lock-free; refill/drain take the central lock once per batch | Identical design and constants | none |
| 6 | `src/platform/mimir_platform.c:190` + mapping path | Single coarse mutex still serialises everything not served from a bin: mapping allocations, refills, drains, flushes | Correct; contention ceiling is the design's known price for the non-cached path | Same correctness; ceiling reached sooner at higher thread counts — throughput only | perf |
| 7 | `src/core/mimir_core.c:431-433, 1541-1543, 1714-1716, 8264-8271` | J-002 mapping-path owner record: `thrd_current()` memcpy'd at offset 96 past the descriptor; `thrd_equal` on free; assert `sizeof(thrd_t) <= 4096-96` | Holds (thrd_t 8 B) | Holds identically | none |
| 8 | `src/core/mimir_core.c:4448-4645` (§8) | Z-029 small-path owner table: shared static hash, thrd_t bits as uint64_t; assert `sizeof(thrd_t) == sizeof(uint64_t)` at :4364 | Holds | Holds identically | none |
| 9 | `src/core/mimir_core.c:436-443` | Registry head and live counters: process-global statics under the lock (two pre-lock counters atomic — W9's lens) | No per-thread copy to diverge | Identical | none |
| 10 | `src/core/mimir_core.c:665, 948-1000` | Diagnostic recursion guard: still a **global** atomic (`mimir_diag_guard`, `__atomic_exchange_n` ACQ_REL); a concurrent thread's report is suppressed and counted | Works as designed | Identical | none |
| 11 | `src/core/mimir_core.c:85-88, 4710-4733` | Bootstrap: static storage + statically initialised lock + zero-init TLS + call_once/tss first touch; no constructor, no pthread_once | First call safe from any thread, incl. a foreign constructor (E-008 peer) | Identical | none |
| 12 | `src/core/mimir_core.c:7075-7082` | Image destructor: drains the calling thread's TLS cache first, then retained empty spans; no live block touched; idempotent | Safe under the documented consumer duty at unload | Identical; ELF/glibc ordering, not arch | none |
| 13 | `src/core/mimir_core.c:4712-4732, 5434-5467` | **Thread exit now has a cleanup handler** (first audit said none): tss destructor flushes and drains the exiting thread's bins exactly once (`exit_drained` flag set before draining) and bumps global exit counters under the lock | Exit-while-holding is drained, not leaked; blocks remain freeable | Identical | none |
| 14 | `src/api/mimir_alloc.c:80`; `include/mimir_alloc.h:177`; no `pthread_atfork` | Fork-safety: explicitly not claimed (U-17..U-21 open). Hazard: child inherits a possibly-locked NORMAL mutex with no owner, plus a single thread's TLS image while other threads' bins stay tally-counted | Hazard present, disclosed, unclaimed | Identical | none |
| 15 | `src/platform/mimir_platform.c:235-315`; `mimir_core.h:785-806` | Shard locks (Z-039 geometry B): 4 statically initialised mutexes + TLS held-mask — **only under `MIMIR_LOCK_SHARD`**, which no Makefile line defines | Opt-in variant; not the shipped build | Identical in the variant | none |
| 16 | `src/api/mimir_interpose.c` (whole file, new since 776ca8c) | Interpose layer: no TLS, no pthread key, no constructor of its own found by grep | Nothing to port | Identical | none |

**Site count by class: port-correctness differences 0 · performance 1
(site 6) · none 15. Total 16 sites.** The first audit's two perf sites
collapse into one: the thread cache whose absence was perf site 5 now
exists, and the coarse mutex (site 6) remains the contention story only
for what the cache does not serve.

## §8 — The TLS owner table (verification item 8, from W1's audit)

Framing correction first, because the first W14 audit conflated two
different claims. "No compiler-TLS variables" and "no per-thread state"
are different statements. At the governing tree **both are false for
the allocator as a whole** (the Z-029 bins are `_Thread_local`,
§claim 1/5). But for the owner-table mechanism specifically, the true
statement is narrower: **the table itself uses no compiler TLS and no
pthread/C11 key at all** — per-thread ownership is implemented through
a shared table plus `thrd_t` identity bits. The doc now claims only
that.

The mechanism as it stands at 6e327086:

- **Storage class of the table itself:** plain process-global static —
  `static struct tls_owner_entry tls_owner_table[TLS_OWNER_SLOTS];`
  (`mimir_core.c:4459`), 65,536 slots × 64 B entries
  (`struct tls_owner_entry`, :4451-4456, `_Alignas(64)`, one entry per
  cache line, Z-040) = 4 MiB of shared static storage. It is *not*
  `_Thread_local`; every thread reads and writes the same table,
  lock-free, through C11 atomics.
- **How a thread's identity is obtained:** `tls_self_bits`
  (`mimir_core.c:4461-4467`) calls `thrd_current()` and `memcpy`s the
  `thrd_t` into a `uint64_t` — a fixed 8-byte copy, guarded by
  `_Static_assert(sizeof(thrd_t) == sizeof(uint64_t))` at :4364 and, for
  the J-002 reserve-page record, by
  `_Static_assert(sizeof(thrd_t) <= 4096 - 96)` at :432. Both hold on
  LP64 glibc ARM64 and x86-64. The bits are compared as integers on the
  small path (the mapping path uses `thrd_equal`, site 7).
- **Publication protocol:** `tls_owner_set` (:4477-4544) scans the probe
  chain first (probe bound 256, :4449), then claims an empty/tombstone
  slot by CAS on `key` (`__ATOMIC_ACQ_REL`, :4530-4537 in the claim
  block; the already-present-key fast path is :4496-4506), then stores
  `span` RELAXED and `owner` RELEASE (:4538-4541). Readers —
  `tls_owner_get` :4546, `tls_owner_clear` :4572,
  `tls_owner_is_handed` :4605, `tls_owner_set_handed` :4627 (the
  handed flag is bit 0 of the span word) — load `key` ACQUIRE and the
  payload words RELAXED.
- **Threading-relevant defect, carried by reference:** W1's core audit
  (branch `yrsa/ma2-port-audit-core`, commit fa57ac7) records **F-01
  (HIGH): a publication-ordering race in this protocol**. It is W1's
  finding to carry and fix; this audit references it as the
  threading-relevant defect of the governing tree and does not
  re-derive it. It is arch-independent (it does not arise from, and
  would not be cured by, the x86-64 port), so it is not counted in the
  port-difference tally above — but no reader should leave this
  document believing the threading story is defect-free.

## Thread-test inventory — status at 6e327086

The test files the first audit listed all still exist at the same paths
(`tests/abi/test_e008_threads.c`, `test_e008_first.c`, `test_e008_main.c`,
`test_e008_peer.c/.h`, `test_e008_mixed.c`, `tests/core/test_g006.c`,
`tests/concurrency/test_d004.c`, `tests/core/test_h005.c`,
`tests/core/test_h006.c`) and remain arch-neutral. W14-R did **not**
re-run them; their recorded results belong to the stale tree and are not
re-asserted here. Two cautions the first audit could not have known:

- The E-008/G-006 results predate the Z-029 cache; they prove the
  bootstrap and lock discipline of the core path, not cache behaviour.
  The cache has its own contract surface
  (`tests/contract/mimir_tls_cache_z028.h`) and Z-series tests.
- G-006's header claim that the no-per-thread-state posture "is proven
  by source inspection" is superseded: the posture itself changed.
  Thread-exit behaviour is now proven (if at all) by tests of the tss
  drain, not by absence.

**What no thread test proves, on either arch:** fork-safety (unclaimed;
H-006 D3 only observes the hazard), async-signal-safety (unclaimed),
and contention scalability beyond bounded thread counts. An x86-64 run
should raise thread counts deliberately before any scalability claim —
a new test decision, not a port defect.

## Bottom line for the port

Port as-is for correctness. The first audit's destination was right and
its map was wrong: the governing tree has real TLS, a real thread
cache, a real once/tss bootstrap, and a real thread-exit drain — and
every one of them is arch-neutral C11/POSIX whose asserts hold
identically on LP64 x86-64. Do not add a TLS-model flag (the default
dynamic model is the safe one, now that there is TLS for it to act on).
The one perf site is the pre-existing single-lock design for the
non-cached path. The one threading defect on the books is W1's F-01,
arch-independent, carried by W1.
