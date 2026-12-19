# MA5-W14 notes -- bounded per-arena shed (crew MA5, slice D)

Replacement worker W14R (the first W14 died in a daemon
restart with no output; disk check at muster found NO
w14 worktree, branch, or commits -- this slice starts
clean from W11's tree). Base: W11 commit
fbe31af8a5b303984ab82d737d5e9c2392dfe950 (branch
yrsa/ma5-w11-arena-core), itself on origin/main 6e327086.
Branch: yrsa/ma5-w14-shed, worktree ~/mimiralloc-ma5-w14
on Mimir (homelink-c2ba12).

Governing design: hidden_files/ma5/W10_SHED_DESIGN.md
(T1..T10), graded against the coordinator arbitration of
2026-12-19 00:08 EST (swarm state file), NOT the
withdrawn original brief rule. The arbitrated rules as
implemented:

- bytes_released <= max_bytes ALWAYS: shed_some_locked
  checks victim->mapping_length <= max_bytes -
  bytes_released BEFORE span_release_locked; undershoot
  < 1 page. No first-span exception exists in the code.
- max_bytes == 0 releases nothing (probe).
- stop_reason precedence: LOCK_UNAVAILABLE -> NEED_MET
  -> BYTE_BUDGET_SPENT -> CACHE_EXHAUSTED, with the one
  refinement W10 S1.2/S4.2 fix: a zero ask against a
  NON-empty cache is BYTE_BUDGET_SPENT; a zero ask
  against an empty cache is NEED_MET (bytes == max == 0
  and nothing remains). An empty-cache positive ask is
  CACHE_EXHAUSTED, never NEED_MET.
- Lock failure: return 0, spans/bytes 0,
  bytes_still_cached = (size_t)-1 (G-007), stop
  LOCK_UNAVAILABLE, Z-065 trim lock-failure tally +1.
- Only the caller's arena's retained EMPTY spans are
  touched: the trim walk's victim predicate gains
  uarena_of_key(span) == req->arena (W11's owner table).
  Live spans, live mappings, pooled mappings and foreign
  arenas are never released (proven in T1/T3/T4).
- Every call reports actuals: spans_released,
  bytes_released, bytes_still_cached (that arena's
  retained EMPTY span bytes, read in the SAME locked
  section after the walk) + stop_reason.
- Surface: INC-E001-07 shape (b), exactly like W11's:
  declared in src/core/mimir_core.h, reached by tests
  through tests/core/mimir_arena_ma5.h, bound local.
  Fresh `make lib` + `nm -D build/libmimiralloc.so` =
  exactly 13 T symbols, zero shed/arena symbols exported
  (verified this session). include/mimir_alloc.h, the
  symbol map and README untouched.
- Request struct deviation from W10 S1.1, recorded: the
  arena field is uint32_t (W11's built surface uses
  uint32_t arena ids throughout) and a must-be-zero
  reserved word follows flags. Semantics unchanged.

## INCLUDE_POOL verdict -- from the code as built

Spans-only. In W11's tree the Z-048 pool is ONE global
list (mimir_pool_head, src/core/mimir_core.c) whose
entries carry W11 owner tags; there are NO per-arena
pool lists. Per the brief's condition (lists must
actually exist) and W10 S5.3's ruling, pooled mappings
do NOT join the shed: MIMIR_SHED_F_INCLUDE_POOL is a
contract violation (-1, nothing released, *out
untouched) until per-arena pool lists land. T4 proves
the flag-clear shed leaves pool_bytes byte-exact while
draining the span cache, and that the W11 snapshot's
cached_bytes then equals exactly the pooled term --
the definitional split W10 S5.3 fixes (the shed's
bytes_still_cached is span-only, Q-RETAINED; the
snapshot's cached_bytes includes pooled bytes).
MIMIR_SHED_F_TRY_LOCK is likewise -1: no L6 try-lock
primitive exists in this tree (the W5/W8/W13 flag);
a blocking call wearing the flag would be a lie.

## INC-MA5W14-01 -- the preamble deviation (flagged, not hidden)

W10 S4.3 describes the shed entry inheriting the trim
family's preamble (tls_flush_locked + tls_drain_all_locked).
As built, the drain CANNOT be inherited: tls_drain_all_locked
ends in tls_retention_sweep_locked, which releases every
over-bound touched span of EVERY arena (the retention
bound is a global per-class count). Measured on the
first build: a shed of arena A released one of arena
B's spans, and a max_bytes == 0 probe visibly shrank
caches it reported nothing about -- both forbidden by
the arbitration (this-arena-only; bytes reported ==
bytes this call released). The shipped trim entries can
afford the drain; the bounded shed cannot.
Resolution: the entry runs tls_flush_locked plus
shed_settle_bins_locked -- the drain's own loop minus
its sweep and counters (tls_return_one_locked never
releases; it only relinks the block and drops the
tally), so bin-held EMPTY spans become walk-releasable
while the shed walk remains the ONLY release path of
this entry (I-002 S5.1 holds). Guarded #ifndef
MIMIR_DEBUG exactly like the family's drain. Spans in
other threads' bins stay bin-held and are excluded by
the walk's Z-043 tally predicate, as in the shipped
walk; in the single-threaded governor/test case the
settle makes the walk's reach exactly the snapshot's
EMPTY count (T1 reconciles to the byte).

## Bug found and fixed in W11's destroy (bug law)

test_ma5_shed's first green run segfaulted AFTER
RESULT: PASS, in tls_drain_all_locked from
tls_tss_destructor at unload (gdb backtrace on core,
this session). Root cause: mimir_core_arena_destroy's
span-release loop selected victims on live_count == 0
alone, with no Z-043 bin guard -- a span whose blocks
sit in the calling thread's TLS bin reads live_count ==
0 after destroy's flush, so destroy released it out
from under the bin and the unload drain later walked
the bin into the unmapped span. Every other release
path in the tree carries the guard (free path, tally
path, retention sweep, trim walk). Fix, in this slice:
destroy takes the trim family's own preamble (flush +
tls_drain_all_locked(1), #ifndef MIMIR_DEBUG) before
its live check, so no span it releases can be bin-held.
After the fix the test binary exits 0. W11's own suite
(test-ma5-arena, incl. its destroy legs) stays green.
MA10/W11: this change rides on the w14 branch; fold it
with the slice or cherry-pick it ahead of W12/W13 if
their destroy use grows teeth first.

## Proof (all under flock /tmp/mimiralloc-build.lock, Mimir, page 16384)

- make test-ma5-shed: CHECKS 132, FAILURES 0,
  RESULT: PASS, exit 0. T1..T10 all present:
  T1 full-shed reconciliation to the byte (A cache
  180224 B = 11 pages released; B's 49152 B unchanged;
  Q-MAPPED and Q-RETAINED each dropped by exactly
  bytes_released; span_retired delta == spans_released;
  empty-cache positive ask CACHE_EXHAUSTED; empty-cache
  zero ask NEED_MET). T2 probe/sub-page/exact-page
  steps. T3 class fairness (2 spans, 2 distinct classes,
  per-class empty deltas from the J-002 stats snapshot)
  + 1-of-2-pages CACHE_EXHAUSTED with B untouched.
  T4 live small+large patterns byte-intact, pooled
  mapping survives flag-clear shed byte-exact. T5
  one-page convergence to the fixed point + identical
  re-warm (no ratchet). T6 usability probes after every
  variant. T7 lock failure via the I-004 shim's lock
  channel: LOCK_UNAVAILABLE, (size_t)-1, tally +1,
  retained identical, allocator usable after. T8 driver
  equivalence on arena 0: governor shed (0, 2 pages) vs
  the shipped Z-079 admission gate shedding to admit a
  150000-byte mapping (sized to miss T4's pooled length;
  pool reuse is never budget-checked) -- identical
  retained drop (2 pages), identical class-512 empty
  delta (-2), Q-MAPPED reconciles to the byte. (Per-
  arena admission is W12's slice and is not in this
  tree; arena 0's Z-079 driver is the banked one-path
  counterpart, which is what T8 can honestly prove
  here.) T9 per-arena empty sums == global retained
  count; B's spans never absorbed by arena 0. T10
  NULL/bad-arena/destroyed-arena/bad-flag/INCLUDE_POOL/
  TRY_LOCK/reserved violations: -1, *out poison-untouched,
  nothing released.
- Neighbours: make test exit 0 (4590/0 summary);
  make test-i003 exit 0; make test-ma5-arena exit 0.
- Pre-existing failures NOT this slice (unchanged):
  make test-i004 fails 248/52 -- byte-identical to MA6's
  clean-base classification of the span-retirement
  regression family at 6e327086 (swarm state file,
  2026-12-19 00:31 EST); test-j002/test-z079 16 KiB-page
  failures per W11's stash A/B note.
