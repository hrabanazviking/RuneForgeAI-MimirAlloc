# MA5-W16R — adversarial + concurrency proof for the MA5 budget hooks

Worker MA5-W16R (replacement for W16, lost in the 2026-12-19
~01:29 EST daemon restart with no output). First disk check:
the dead W16 left NO worktree, NO branch and NO commits
(`git worktree list` / branch list on Mimir, 2026-12-19
~01:31 EST) — this slice starts clean from W11's landed
tree. Sibling replacements W12R/W13R/W14R had worktrees at
the same clean base fbe31af with no commits at check time,
so the per-arena admission/shed legs below are written
against W11's test-header surface and label themselves
honestly (see Pending).

Base: fbe31af8a5b303984ab82d737d5e9c2392dfe950
(yrsa/ma5-w11-arena-core) on origin/main 6e327086.
Branch: yrsa/ma5-w16-adversarial, worktree
~/mimiralloc-ma5-w16 on Mimir (homelink-c2ba12).
Host facts: aarch64 Pi, page size 16,384 B measured at
runtime via sysconf; test block 200,000 B (large path),
exact mapping length 229,376 B computed by the test.
All runs under `flock /tmp/mimiralloc-build.lock` after a
load/MemAvailable check (load ~1.3, MemAvailable ~13 GB).
No allocator function is stubbed or mocked; the binary
links the library OBJECTS and drives only the shipped
Z-079 global surface and W11's arena surface.

## Files
- tests/core/test_ma5_adversarial.c (new, 587 lines)
- tests/core/NOTES_MA5_W16.md (this file)
- tests/core/recorded_run_ma5_w16.txt (verbatim run)
- Makefile: standalone `make test-ma5-adversarial` target
  (test-ma5-arena pattern; NOT part of `make test`)

## Results (two consecutive runs, identical verdicts)
`make test-ma5-adversarial` (three consecutive runs): checks=65 failures=0
pending=2, RESULT: PASS, exit 0.

### GLOBAL-Z079 legs (runnable today, all PASS)
- Leg A — concurrency hammer: 8 threads x 25 large allocs
  against a global budget admitting exactly 4 blocks.
  Observed: succ=4, nulls=196, attempts fully accounted
  (succ+nulls=200); refused_budget delta == 196 exactly
  (the post-unlock consume pattern loses and doubles
  NOTHING under contention — the brief's prime suspect is
  cleared on this evidence); alloc_failures delta == 0;
  quiescent mapped == baseline + 4 x 229,376 and <= budget;
  a reader thread took 34,523-68,942 locked snapshots during the
  hammer with 0 violations: mapped never exceeded budget
  in flight, the pooled remainder stayed page-aligned,
  bytes_cached never exceeded live_span_bytes.
- Leg B — overflow: with a held 1,000,000 B block making
  mapped >= one page, a request of SIZE_MAX - 2*page + 1
  passes the call-site round-up guard (checked in-test)
  while its projected cost exceeds SIZE_MAX - mapped, so
  the gate must saturate. Observed: NULL returned,
  budget_failures +1 exactly, alloc_failures +0, mapped
  unchanged — Z-079's SATURATING projection holds; no
  wrap-to-small-cost admission path exists on this route.
  Companion: calloc(2, SIZE_MAX/2 + 1) returns NULL with
  alloc_failures +1 and budget_failures +0 (arithmetic
  rejection stays OS-side, disjoint, per W7 K4 / W6 C7).
  NO CONFLICT found: shipped behaviour matches W7 E4.
- Leg C — budget lowered below mapped (W7 E1): three
  blocks held, budget set to mapped - L. Setter performed
  no release (mapped byte-identical after set); new growth
  refused (+1 exactly); after freeing one block its pooled
  mapping re-served the same-size request with NO refusal
  counted (reuse is never budget-checked); realloc shrink
  served over budget (+0); after frees + trim, mapped
  returned exactly to baseline, and at a fresh budget of
  baseline + L exactly one block admitted, second refused
  (+1).

### ARENA-MA5 legs (against W11's landed tree)
- Leg E — arena 0 identity: arena 0 snapshot's
  refused_budget == mimir_core_budget_failures() and its
  mapped == global Q-MAPPED with no other arenas live;
  a legacy refusal at global budget 1 moves both counters
  together (+1).
- Leg D — concurrency/isolation: arenas A and B hammered
  by 4 threads each x 30 large allocs (all 120 + 120
  admitted, budgets unset); a reader took 17,380-55,148 arena snapshots across runs during churn with 0 torn
  reads — the four-term identity live_bytes + cached_bytes
  == mapped_bytes (live_map + live_span + retained_span +
  pooled_map, W6 I3) held at every read, peak >= mapped,
  headroom == UINT64_MAX for unset budgets. Quiescent:
  A mapped == 120 x L, B mapped == 120 x L, cached == 0,
  refused == 0 in both, and A + B + arena 0 mapped ==
  global Q-MAPPED exactly (W6 I1 — no cross-arena leakage
  of bytes or counters). Destroy-with-live under load:
  arena C churned by 2 threads (200 alloc/free cycles)
  behind a held anchor block while the main thread made
  314 (run 1) / 283 (run 2) destroy attempts — every one
  refused (-1), anchor mapping never lost; drained arena
  then destroyed cleanly (0). Quiescent destroy-with-live
  on A likewise -1 with nothing released.

### Pending (honest, not failures)
- D4 per-arena ADMISSION: probe arena given 2 blocks
  (mapped 2L), budget lowered to L, third alloc ADMITTED
  on W11's tree — W11 is accounting-only by its own header
  ("no per-arena admission enforcement (W12)"), so the leg
  prints PENDING-W12R and does not fail. The leg is
  written to assert the full W7 E1 semantics (NULL,
  refused_budget(arena) +1 exactly, mapped unchanged)
  unchanged once W12R's admission lands on this surface.
- Per-arena SHED: W11's header declares no per-arena shed
  entry point at all, so there is no real surface to call;
  the leg prints PENDING-W14R (grade against the 00:08
  arbitration: no overshoot ever, spans-only by default).
  Nothing was stubbed to fake either leg.

## Neighbour proof (same flock session)
- `make test-ma5-arena` (W11's own): 54 checks, 0 failures, PASS.
- `make test`: CHECKS 4590 run, 0 failed, PASS (exit 0).
- `make test-z079`: 70 run, 6 failed — exactly the
  pre-existing 16 KiB-page failures recorded at clean base
  (W11 notes / swarm state); its own budget accounting
  still reads budget_failures=8 (expected 8). No new
  failures added by this slice (this slice adds no core
  code at all — test + Makefile target only).

## Bugs / conflicts
None found. The post-unlock refusal consume, the
saturating projection, and the arena snapshot's four-term
accounting all held under contention on this host.

## INTEGRATION ADDENDUM (MA10-R4, Wave 2 C6, 2026-12-19)
Merged last in Wave 2, after all siblings landed. The D4
per-arena admission leg lit up unchanged (66 checks). The
shed leg was a hard-coded PENDING in this tree (no shed
entry point existed when W16R was written); at integration
it was replaced by a real D5 leg against the landed
mimir_core_shed_retained: fresh arena, 256 span-served
blocks freed to retained cache, bounded shed of one page
with no overshoot, snapshot/result agreement, shed-all
drains to zero, destroy ok. Final at the C6 merge:
checks=74 failures=0 pending=0 PASS. The Makefile
conflict at this merge was insertion-order only; all six
MA5 target blocks (arena/admission/snapshot/shed/
consumer/adversarial) are present.
