# NOTES MA5-W15 - consumer harness (governor seat)

Worker MA5-W15, branch yrsa/ma5-w15-harness, base origin/main
6e327086500ea8aa1cd0850d82373f3cd6ffab7b. Worktree
~/mimiralloc-ma5-w15 on Mimir (homelink-c2ba12). Seat checkout
~/mimiralloc-forge untouched.

## Deliverables (only these are committed)
- tests/core/test_ma5_consumer.c - the harness (two legs).
- tests/core/mimir_arena_ma5.h - test-only header declaring
  the proposed MA5 per-arena surface (shape-(b) style).
- tests/core/recorded_run_ma5_w15.txt - the recorded run.
- this notes file.
No public header, symbol map, or README touched. No allocator
function stubbed anywhere (no mock mode).

## Leg GLOBAL-Z079 - PROVEN end-to-end today
Runs against the shipped Z-079 global budget. Recorded run
(MemAvailable 12143520 kB checked first; build+run under
flock /tmp/mimiralloc-build.lock, one build at a time):
page=16384 (runtime sysconf on this Pi - never hardcoded),
block request 4 pages = 65536 B, measured block mapped cost
81920 B, budget = baseline + 2 blocks = 163840 B, exactly 2
blocks admitted, 3rd NULL, refused_budget 0->1, mapped frozen
at 163840 on refusal, pressure half_bp=5000 cap_bp=10000,
free->pool-reuse alloc succeeds, teardown mapped back to
baseline 0 and budget restored to 0. checks=15 failures=0 PASS.

## Leg ARENA-MA5 - surface MISSING everywhere (honest status)
Sibling check at writing time: `git fetch origin` +
`git ls-remote origin refs/heads/yrsa/ma5-*` returned NO
ma5 branches; local branch yrsa/ma5-w11-arena-core exists
only at the base commit 6e32708 (no commits); w12/w13/w14
branches do not exist locally or remotely. So option (a)
(scratch merge) was impossible and option (b) applies.
Missing symbols (all 6, declared in mimir_arena_ma5.h):
  mimir_arena_configure, mimir_arena_snapshot,
  mimir_arena_alloc, mimir_arena_free,
  mimir_arena_pressure_poll, mimir_arena_shed
(6 distinct names; snapshot repeats in the error output).
Proof: compiling the SAME harness with
-DMIMIR_MA5_ARENA_AVAILABLE and linking against the LIBOBJS
fails at link (exit 1) with, verbatim (first lines):
  undefined reference to `mimir_arena_configure'
  undefined reference to `mimir_arena_snapshot'
  undefined reference to `mimir_arena_pressure_poll'
  undefined reference to `mimir_arena_alloc'
  undefined reference to `mimir_arena_shed'
  undefined reference to `mimir_arena_free'
  collect2: error: ld returned 1 exit status
The arena leg in the harness implements the full assigned
scenario (64-page budget; 4-page blocks; governor poll loop;
refusal at cap with mapped frozen; bounded shed of exactly
2 blocks expecting NEED_MET; pressure at empty/half/cap;
teardown live 0 cached 0) and will run unchanged once any
W11-W14 branch provides these symbols: rebuild with
-DMIMIR_MA5_ARENA_AVAILABLE against that branch's objects.
Caveat for the merger: the header's names/shapes are W15's
proposal from the MA5 design spine; if W11-W14 land with
different names, adapt ONLY the header + call sites.

## Build/run commands used
  make -j1 build/mimir_alloc.o build/mimir_core.o build/mimir_platform.o
  cc -std=c11 -Wall -Wextra -Werror -pthread -Iinclude -Isrc -Itests/core -O2 -c tests/core/test_ma5_consumer.c -o /tmp/ma5w15.o
  cc build/mimir_alloc.o build/mimir_core.o build/mimir_platform.o /tmp/ma5w15.o -pthread -o /tmp/test_ma5_consumer && /tmp/test_ma5_consumer

## INTEGRATION ADDENDUM (MA10-R4, Wave 2 C5, 2026-12-19)
The caveat to the merger above proved exact: W11-W14 landed
with different names. The landed surface is the
mimir_core_arena_* family declared in src/core/mimir_core.h
(create/configure/destroy/snapshot/alloc +
set_thresholds/pressure_poll + mimir_core_shed_retained
with a request struct), reached through the landed thin
tests/core/mimir_arena_ma5.h (the W11 form, a pure include
of the core header). At integration: (1) the add/add header
conflict was resolved to the LANDED thin header -- the
proposed header above is superseded and its
snapshot/pressure/shed struct shapes were NOT adopted;
(2) the arena leg of test_ma5_consumer.c was adapted to
the landed surface and its expectations restated as the
landed contract invariants (the as-written leg scenario
numbers -- 64-page budget of 4-page large blocks shed
while live -- do not describe the landed spans-only shed
semantics); (3) a make test-ma5-consumer target was added
to the Makefile. The GLOBAL-Z079 leg is byte-identical.
Result on Mimir at the C5 merge: MA5 consumer checks=2037
failures=0 PASS -- arena leg: fresh arena at a 32-page
budget, 992 span-served blocks admitted to mapped ==
budget exactly, refusal counted exactly once per refused
alloc and moving no bytes, pressure 0 bp empty / 5000 bp
band 1 at half / 10000 bp band 2 at cap, post-free
retained 32768 B, bounded shed of 32768 B returned
NEED_MET, shed-all CACHE_EXHAUSTED, teardown
live/cached/mapped all 0, destroy ok. Verbatim output
appended to recorded_run_ma5_w15.txt. One behavioural
note for consumers: freeing all blocks released most
spans at free time (per-class retention bound); only
32768 B stayed retained-cached for the shed legs -- the
shed surface itself behaved exactly per its contract on
what was retained.
