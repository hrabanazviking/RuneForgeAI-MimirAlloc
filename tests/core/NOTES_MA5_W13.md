# NOTES — MA5-W13 (slice C): per-arena snapshot + pressure poll

Worker MA5-W13R (replacement; the first W13 died in a daemon
restart — no worktree, branch, or commit of its existed on
Mimir when checked 2026-12-19 ~01:31 EST, so this slice was
built fresh). Base: W11's commit
fbe31af8a5b303984ab82d737d5e9c2392dfe950 (branch
yrsa/ma5-w11-arena-core), worktree ~/mimiralloc-ma5-w13,
branch yrsa/ma5-w13-snapshot. Designs: W8 (snapshot), W9
(pressure poll), W6 (four-term accounting — binding per the
coordinator's 00:12 arbitration (1)).

## What was built

1. **O(1) snapshot.** W11's `mimir_core_arena_snapshot`
   walked the descriptor/pool/span registries under the lock
   to fill live/cached fields. W13 makes the W8 form real:
   the arena record now carries the four W6 terms of
   mapped_bytes as incrementally maintained counters —
   `live_map_bytes`, `live_span_bytes`,
   `retained_span_bytes`, `pooled_map_bytes` — plus
   live_objects / live_mappings / live_spans / empty_spans
   counters. Update points (all under the one global lock,
   each beside the existing global twin's move, W6 S3.4):
   descriptor publication (alloc_locked incl. pool
   republication, alloc_aligned_locked), retire_locked
   (pooled and unmap branches), pool_insert_locked /
   pool_remove_locked (the only pool mutators — the pooled
   term is hooked inside them, so pool_release_all_locked,
   destroy, and the alloc failure re-inserts are covered by
   construction), grow_mremap_locked (delta, count unchanged),
   span publication (born empty: enters the retained term,
   W6 U4), span_release_locked success path only (W6 U5),
   and one helper `uarena_span_delta_locked` called
   immediately after every live_count mutation in the tree
   (the complete set, grep-verified: small_alloc_locked,
   both small_free_locked courses, tls_flush_locked pending
   and handed courses, tls_account_publication_locked,
   tls_retire_locked, both tls_free_local direct-account
   fallbacks — W6 U6). The snapshot fill is now a counter
   copy: at most 15 scalar loads and 4 arithmetic
   operations, 0 syscalls, 0 allocations, 0 walks;
   mapped_bytes is DERIVED as the four-term sum, never a
   fifth stored quantity. Field meanings are W11's
   published ones (live_bytes = live_map + live_span;
   cached_bytes = retained_span + pooled_map). headroom
   saturating, UINT64_MAX when budget unset. *out untouched
   on NULL out / unknown or destroyed id / lock failure.
2. **Pressure poll** (`mimir_core_arena_pressure_poll`): an
   EXTENSION of the snapshot — the snapshot struct is
   embedded and filled by the same locked fill, never a
   second snapshot. Adds: used_basis_points
   (floor(mapped*10000/budget), unsigned __int128 widened,
   saturating at UINT64_MAX, unclamped past 10000; budget
   unset => 0 by definition, branch-on-budget-first);
   caller-registered band thresholds
   (`mimir_core_arena_set_thresholds` / `_get_thresholds`,
   N=8, bp strictly increasing in (0, UINT64_MAX], bands
   0..3 non-decreasing, all validation failures change
   nothing; equality belongs to the upper band; bands are
   facts, no hysteresis/dwell/policy in the allocator);
   last-refusal facts (seq, requested, cost, mapped_before,
   post-shed projected, budget, shed_bytes, reason) — the
   shipped Z-079 gate now writes arena 0's record under the
   lock at its refusal exit and tracks the bytes it shed;
   refusal_seq is a process-wide monotone counter, NO
   timestamp (L6 has no clock, W6 S4.4). Gate call sites
   record the requesting size on a TLS word before judging
   (span sites record the class size — span_acquire_locked
   receives no request size; stated in the code comment).
   shed_available_bytes = cached_bytes restated (a stated
   UPPER bound on sheddable bytes, W9 S1.5);
   excess_over_budget_bytes and shed_shortfall_bytes are
   saturating derivations. Non-default arenas' last_refusal
   stays empty (reason NONE, seq 0) until W12's per-arena
   admission lands — there is no per-arena gate yet to
   refuse; nothing is fabricated.
   NOT built from W9: the edge ring and the optional
   callback. The brief's build list for this slice is the
   poll struct; the ring/callback remain W9 design on
   record for a later slice.
3. **Bug fix (bug law), found by this slice's test:**
   W11's `mimir_core_arena_destroy` released an arena's
   retained spans while the calling thread's TLS bins could
   still hold freed blocks of those spans; the thread-exit
   drain then dereferenced the unmapped span (segfault at
   exit in tls_drain_all_locked, reproduced under gdb).
   Destroy now drains the calling thread's bins
   (tls_drain_all_locked(0)) after the TLS flush and before
   any release: cache-only, live_count unmoved. Other
   threads' bins remain the caller's quiescence obligation,
   as before.

## TRY variant: BLOCKED-ON-PRIMITIVE

No try-lock primitive exists at this base (W8 S0 / W5:
grep-verified over origin/main — the platform layer,
src/platform/mimir_platform.h, publishes only the blocking
global lock). Neither `mimir_core_arena_snapshot_try` nor a
poll try variant is shipped, and nothing blocking is
labelled as one. The exact primitive needed, from L6:

    /* mimir_platform_global_trylock: one non-blocking
     * attempt on the same global lock, returning
     * MIMIR_PLATFORM_OK / a distinct BUSY code /
     * MIMIR_PLATFORM_ERROR, so the try variant can return
     * -2 LOCK_UNAVAILABLE on contention with *out
     * untouched and distinguish BUSY from ERROR. */

With that one primitive, both try variants are the
blocking bodies with the lock call swapped — the fills are
already lock-agnostic. Owned by MA4/L6 per W8 S6.

## Proof (Mimir, aarch64, page 16384, under the build flock)

- `make test-ma5-snapshot`: **99 checks, 0 failures, PASS**
  (four-term states empty/half/full isolated per term;
  bp exact at 0% (unset), 50%, 100%, 40000 past 100%;
  band equality to the upper band; threshold validation
  leaves the in-force list unchanged; refusal record exact
  against the J-002 global snapshot read immediately
  before, seq monotone; excess/shortfall exact;
  *out byte-identical on every error path).
- `make test-ma5-arena` (W11 neighbour): **54/54 PASS**.
- `make test`: **exit 0** (final suite 4590 run, 0 failed).
- `make test-i003`: 72/72 PASS. `make test-z079`: 70 run,
  **6 failed — identical to the clean-base count** on this
  16 KiB-page host (pre-existing, not this slice;
  budget_failures=8 as expected, so the gate's counting is
  unchanged). `make test-j002`: **40 failed — identical to
  clean base** (pre-existing 4 KiB-page assumption).
- Cost (bench_ma5_snapshot, W17 method: 2,000 warmup,
  n=20,000, 3 reps, medians identical across reps):
  snapshot median **74 ns** / p99 **75 ns** empty and with
  ~1000 live blocks (flat vs history — the O(1) proof);
  poll median **74 ns** / p99 **93 ns**. W17 ceilings:
  snapshot <= 93 median / <= 112 p99 empty, <= 130 p99 at
  ~1000 live — MET with margin; poll <= snapshot + the
  extension's arithmetic — MET (same median; p99 one timer
  step over snapshot's, still under the J-002 p99).
- ABI: fresh `make lib`; `nm -D build/libmimiralloc.so`
  shows **exactly 13 T symbols**; no arena/pressure symbol
  exported. Surface stays shape (b) internal/test-visible.

## Conflicts / notes flagged, not hidden

- W11's header comment described its snapshot in terms
  that implied the walk was the design; the walk is gone
  but W11's field meanings were kept exactly, so W15's
  harness expectations are unaffected.
- The gate now reads the page size (one L6 call) only when
  a budget is set, to price shed spans for the refusal
  record; the unset-budget path is untouched. W12 owns
  admission performance from here.
- In MIMIR_DEBUG builds a quarantine-held empty span sits
  in neither live_span nor retained_span under W6's
  definition; this slice follows the production partition
  (live_count == 0 => retained), the same posture as the
  counters' global twins. W6 S1.2/S5 I3 debug exception
  stands as the governing note.
