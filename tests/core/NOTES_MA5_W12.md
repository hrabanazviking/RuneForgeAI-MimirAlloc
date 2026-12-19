# MA5-W12 notes — per-arena admission enforcement (crew MA5, slice B)

Replacement worker MA5-W12R (the first W12 died in a daemon
restart with no output; a seat check this session found NO
W12 worktree, branch, or commit anywhere on Mimir — this
slice starts clean from W11's tree). Base: W11 commit
fbe31af8a5b303984ab82d737d5e9c2392dfe950 (branch
yrsa/ma5-w11-arena-core), itself on origin/main 6e327086.
Worktree: ~/mimiralloc-ma5-w12, branch
yrsa/ma5-w12-admission.

## What was built

The shipped Z-079 gate `budget_admit_locked` is generalised
so the SAME procedure judges the CALLER's arena (W7
normative G0–G4; costs W6 C1–C7, update points U1–U8):

- Signature: `budget_admit_locked(uint32_t arena, size_t
  new_length, int may_reclaim)`. It reads `budget(a)` and
  the arena record's incremental `mapped_bytes(a)` —
  W11's four-term quantity (live mappings + live spans +
  retained spans + pooled mappings attributable to a,
  W6 §1.2) — under the one global lock. G1 unset admits;
  G2 saturating projection, equality admitted; G3 shed;
  G4 refuse.
- Call sites thread the caller's arena: alloc_locked and
  alloc_aligned_locked pass the serving hint
  (mimir_uarena_hint — the arena the call will publish
  under, exactly the arena W11's accounting charges);
  span_acquire_locked likewise (may_reclaim 0 under
  MIMIR_LOCK_SHARD unchanged, delta D-d); grow_mremap_
  locked passes the mapping's RECORDED OWNER arena
  (uarena_of_key(desc)) on the DELTA only (K6) — a legacy
  realloc of an arena block is judged against its owner's
  budget, not the caller's hint-0. Reuse paths (span
  free-list, TLS bin, pool hit) never reach the gate
  (cost 0, R1–R3); calloc's checked product routes
  through the same alloc sites (K4); realloc stay/shrink
  never reaches the gate (K5); realloc move is judged at
  the inner alloc sites at full new cost (K7).
- G3 shed, own-arena only (W7 §3): the ONE trim walk gains
  an arena-filtered form (trim_some_filtered_locked;
  trim_some_locked is its unfiltered wrapper, so trim /
  drain / tune callers keep the shipped process-wide
  walk). Victims: only arena a's retained EMPTY spans,
  full shipped eligibility (live_count 0, no TLS-binned
  blocks, no quarantine, live audit), class-fair, one at
  a time, re-judged after each release, stop exactly at
  need. Pool leg: new pool_release_arena_locked releases
  arena a's pooled mappings WHOLE (the per-arena form of
  pool_release_all_locked, same unlink-account-release
  discipline) and re-judges once. No other arena's span
  or pooled mapping is released, counted, or consulted.
- G4 refusal accounting: the thread-local refusal flag
  now CARRIES the arena (set by the gate, the only place
  that knows it). The post-unlock consume step
  (budget_consume_refusal, the shipped Z-079 pattern)
  increments refused_budget(a) exactly once via an atomic
  add on the arena record, PLUS the shipped global
  Q-REFUSED-BUDGET tally — so the global value stays the
  partition sum (W6 invariant I6) and arena 0's snapshot
  (which reports the global tally) is unchanged in
  meaning. The arena snapshot now reads a non-default
  arena's refused_budget with an atomic load to match.
- W11 wrapper fix (bug law): mimir_core_arena_alloc
  counted EVERY NULL from a non-default arena as
  refused_os; with enforcement live that would double-
  count every budget refusal in both counters, breaking
  W6 §4.3 disjointness. The wrapper now compares the
  calling thread's consumed-refusal count before/after
  the call: a NULL with a refusal consumed is counted
  ONLY in refused_budget; a NULL with none consumed keeps
  W11's refused_os counting.
- Arena 0: its budget field IS the shipped Z-079 scalar
  (W11's macro), its spans/mappings are every legacy
  span/mapping, so mapped_bytes(0) equals the shipped
  Q-MAPPED sum term for term in a legacy-only process and
  its filtered walk is the shipped walk — legacy
  behaviour byte-for-byte. Surface stays shape (b)
  internal/test-visible; no public symbol added.

## Proof (real, no mocks; Mimir, 16,384 B pages, under
## flock /tmp/mimiralloc-build.lock, load/MemAvailable
## checked first)

- `make test-ma5-admission` — NEW cap-drive test
  (tests/core/test_ma5_admission.c, 82 checks, 0 failures,
  RESULT: PASS). Leg 1 drives non-default arena A to its
  cap with large blocks: admissions up to and including
  EQUALITY, then NULL with refused_budget +1 exactly,
  refused_os 0, mapped frozen; arena 0's mapped/budget
  untouched; unbudgeted arena B admits while A is capped.
  Leg 2 (arena C, budget 3 pages): worker-warmed retained
  EMPTY span is shed by an over-cap large admission
  (exactly 1 page of shed_bytes, stop-at-need) and the
  admission lands at equality; the next growth refuses
  honestly; a reuse-served small alloc is still served
  at mapped == budget. Leg 3 (arenas D/E): D's over-cap
  admission sheds D's OWN pooled mapping whole (shed_bytes
  += L1, mapped drops by exactly L1) and still refuses;
  neighbour E's retained EMPTY span is never touched;
  D re-admits at equality post-shed. Global tally rose
  by exactly 3 across the whole run (one per refusal).
- `make test` — PASS (4590 checks, 0 failed).
- `make test-i003` — PASS (72 checks).
- `make test-ma5-arena` — PASS (54 checks) — W11's own
  battery unharmed.
- Fresh `make lib` + `nm -D build/libmimiralloc.so`:
  exactly 13 `T` symbols (the 13 public names; no arena
  or budget symbol exported). The invariant holds.
- Pre-existing failures on this 16 KiB-page host,
  UNCHANGED by this slice (verified this session):
  test-j002 40 failures, test-z079 6 failures — both
  4 KiB-page-assumption suites (W11 INC-MA5W11-03,
  stash-A/B proven at W11; counts re-measured here).

## Findings / flags (no silent divergence from W7/W6)

- No conflict with W7's procedure or W6's accounting was
  found; the generalisation needed no design change.
- Pool-leg equivalence note: Z-079 re-judges once after
  the pool release whenever the GLOBAL pool is non-empty;
  the per-arena form re-judges only when the arena's own
  pool release actually released at least one mapping. A
  zero-release changes no byte, so the re-judge would be
  identical — outcome-equivalent, stated here rather
  than left implicit.
- Sheddability is narrower than "retained EMPTY": a span
  holding blocks in a live thread's TLS bin is never a
  victim (shipped Z-029 eligibility, inside W7 §3 rule
  1's "full trim eligibility test"). A cap-drive that
  frees a small block on the main thread and expects the
  shed to take its span will be REFUSED instead — the
  span is bin-held, not sheddable. The house pattern is
  Z-079 leg 4's: warm the span on a worker thread whose
  exit drain empties its bins. This test does exactly
  that, and drains the main thread's bins
  (mimir_tls_cache_drain_thread) before destroying an
  arena whose spans the main thread binned blocks from.
- Realloc-move charging: the gate judges the arena the
  inner construction publishes under (the serving hint),
  which is also the arena W11's accounting charges —
  gate and accounting can never disagree. W11's surface
  has no arena realloc wrapper, so a legacy-API realloc
  move of an arena block publishes under hint 0 (the
  destination is arena 0 by the caller's own API choice);
  the mremap course, which keeps the block in place, is
  judged on its owner. Flagged for W13/W15 surface work
  if an arena realloc wrapper is ever added.
- Inherited W11 posture (INC-MA5W11-01): an owner-table-
  full span reads as arena 0, so arena 0's walk could
  shed it and its owner's walk could not. Not changed
  here; the table is 16384 slots and no test approaches
  it.
