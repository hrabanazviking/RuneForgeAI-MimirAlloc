# MA4-W12 — Contract tests for the Ugla integration surface: slice record + clause scaffold

Crew MA4 (MimirAlloc Memory Swarm), worker W12 (contract tests),
2026-12-18. Base: origin/main 6e327086500ea8aa1cd0850d82373f3cd6ffab7b
(worktree ~/mimiralloc-ma4-w12, branch yrsa/ma4-contract-tests).
The seat checkout was NOT used as the base and was not pulled or
reset (coordinator correction, W18 verification: seat HEAD was 336
commits behind remote main; this worktree was created from
origin/main after a fetch-only update).

## Honesty banner

[PROPOSED] No symbol in mimir_ma4_surface.h exists in this tree.
The three contract documents this suite was commissioned against —
W4 (arena), W5 (page pool), W6 (KV spill) — and W16 (failure model)
had NOT landed in the MA4 goal tree when the suite was written
(checked 2026-12-18 ~23:59 EST: only W1, W2, W3, W7, W8, INDEX
present). Per the W12 brief, the clauses below are a SCAFFOLD: the
clause inventory expected from those contracts, derived from the
shared interface note (W7: A1-A7, B1-B6, C1-C6 + Q1/Q4/Q5/Q7/Q9
defaults) and the mandatory case checklist in the contract-style
recon (W3 section 4.2). When W4/W5/W6 land, any clause that differs
from this scaffold is a contract change: the affected tests are
updated in a follow-up slice, and the difference is recorded, never
silently absorbed.

## Files

| File | Role |
|---|---|
| tests/contract/mimir_ma4_surface.h | Test-only declarations (INC-E001-07 shape b), failure vocabulary, per-call contract comments |
| tests/contract/test_ma4_arena_contract.c | Surface A suite: 74 checks (8 regression always-real + 66 surface) |
| tests/contract/test_ma4_pagepool_contract.c | Surface B suite: 61 checks (3 regression + 58 surface) |
| tests/contract/test_ma4_kvspill_contract.c | Surface C suite: 54 checks (4 regression + 50 surface) |
| tests/contract/run_ma4.sh | Runner: builds lib objects + suites, runs them, nm-proof; takes ~/ma4-build.lock itself (flock -w 600) |
| tests/contract/recorded_run_ma4.txt | Recorded run at banking time (surface absent) |

Harness style matches tests/contract/test_z092_batch_contract.c
exactly: weak symbols, per-phase fail_planned(n) so an absent
surface records its planned checks FAILED (never green), public-API
regression legs that run for real on every core, deterministic
(no timing, no sleeps, no randomness), standalone (not in make test).

## Clause scaffold — Surface A (arena), from W7 A1-A7

AR-01 create with explicit cap > 0 succeeds; query reports the cap.
AR-02 create cap == 0 is INVALID (A1 + Q1 default: reject; no
  UNLIMITED arena type on this surface).
AR-03 create with NULL out is INVALID; failure leaves *out untouched.
AR-04 a charge landing exactly at the cap succeeds (equality admits).
AR-05 cap+1 fails with AT_CAP: no partial charge, *out untouched,
  charged unchanged, cap_failures += 1 exactly.
AR-06 zero-size alloc is INVALID (MA4 surface defines the case the
  core surface leaves at U-09).
AR-07 NULL arena / NULL out on any call is INVALID.
AR-08 free returns the charge exactly once.
AR-09 double free is a defined INVALID, not UB (A6); no accounting change.
AR-10 foreign pointer and another arena's block are INVALID on free.
AR-11 free(NULL) is a defined no-op returning OK.
AR-12 lowering the cap below current charges succeeds, blocks only
  new claims; live blocks stay valid and writable; charges resume
  once charged < cap (A3).
AR-13 raising the cap takes effect for the next charge; cap re-issue
  is live, no recreation (A4).
AR-14 set_cap 0 is INVALID: a capped arena never decays to unlimited.
AR-15 destroy with live blocks is IN_USE; arena untouched and usable;
  destroy of an empty arena is OK; destroy NULL is INVALID.
AR-16 query reports cap / charged / peak / cap_failures; peak is a
  high-water mark; a snapshot moves no counter (A7).
AR-17 concurrent charges cannot race past the cap (A2 atomicity):
  exactly cap-many unit charges succeed under an 8-thread race.
AR-18 failure classes are observably distinct: AT_CAP != OS_FAILURE
  != INVALID != OK as values, and behaviourally (invalid argument
  reports INVALID, over-cap reports AT_CAP).
AR-19 [UNTESTED-WHY] OS_FAILURE behavioural leg: no portable way to
  force an OS/host failure from the host API without a fault-
  injection hook; enum distinctness is tested (AR-18), the
  behavioural OS-failure row awaits a W16 failure-model hook.
AR-20 accounting overflow: a SIZE_MAX request is INVALID via checked
  arithmetic; charged unchanged.
AR-21 [UNTESTED-WHY] no silent fallback to managed/system memory on
  cap failure (A5/C2 negative promise): not observable from the
  host-side API alone; the observable proxy (NULL-equivalent: no
  block, no charge, AT_CAP) is tested in AR-05. Full proof needs
  HIP-level instrumentation on the Ugla side.

Scaffold decision recorded: arena charges are REQUESTED bytes.
(W1 section 5.5 warns mapped bytes inflate; if W4 contracts mapped
bytes instead, P2/P3/P5 expectations change with it — follow-up
slice, flagged here in advance.)

## Clause scaffold — Surface B (page pool), from W7 B1-B6

PP-01 create succeeds; create cap == 0 / max_pages == 0 / NULL out
  is INVALID.
PP-02 reserve of a large region: promised == reserved extent and
  committed_pages == 0 and committed_bytes == 0 until ensure (B1).
PP-03 ensure commits exactly ceil(bytes / 2 MiB) pages (B1).
PP-04 ensure of an already-committed range is a no-op OK.
PP-05 promised and committed are two distinct reported numbers (B3).
PP-06 the cap applies to the promise at admission: reserve past the
  cap is AT_CAP and creates no region (B3).
PP-07 ensure beyond the reservation is INVALID and commits nothing.
PP-08 borrow-below-floor ordering (B5): with the pool's own pages
  exhausted, the lend hook is called BEFORE the ensure fails; when
  the hook lends, the ensure succeeds; the hook is not called when
  committed pages suffice (B4/B5). Modelled with max_pages == 1.
PP-09 [UNTESTED-WHY] background page creation gate (B4 background
  half): background pre-creation timing is not deterministically
  observable from a contract test; the foreground ordering it
  protects is covered by PP-08.
PP-10 trim returns committed pages beyond the keep point and reduces
  the promise; trim is never an invisible no-op (B6).
PP-11 release returns the full promise: the same extent can be
  reserved again under the same cap (B6).
PP-12 double release and release NULL are defined INVALID, not UB.
PP-13 cross-thread release of a region is defined and OK.
PP-14 freshly committed pages are zero-filled (Ugla recycled-page
  contract, W2 Site 1).
PP-15 failure classes distinct on this surface too: NULL/bounds
  cases report INVALID, capacity cases report AT_CAP.

## Clause scaffold — Surface C (KV spill), from W7 C1-C6

SP-01 create cap > 0 succeeds; cap == 0 is INVALID (C1 via A1).
SP-02 write then read returns the exact bytes and length.
SP-03 charges count against the Surface-A cap (C1): charge at cap
  succeeds; the next block is AT_CAP with no partial block stored,
  no partial charge, cap_failures += 1.
SP-04 PIN GUARANTEE: pinned blocks survive a full-arena eviction
  pass with contents intact; unpinned blocks are evicted.
SP-05 full-and-all-pinned fails honestly: next write is AT_CAP, an
  eviction pass frees 0, all pinned blocks remain readable.
SP-06 eviction reports the count actually evicted (C4 accounting).
SP-07 read of an absent/evicted key is NOT_FOUND, distinct from
  INVALID (NULL arguments, too-small buffer).
SP-08 [UNTESTED-WHY] restore/promote (C5): the promote target is
  the hot tier, which has no host-side MA4 API yet; the clause
  (failed restore leaves the spilled copy intact) is recorded here
  and gets its test when a promote call is contracted.
SP-09 [UNTESTED-WHY] host-only backing (C2): not observable from
  the host API; requires HIP-level instrumentation (see AR-21).
SP-10 extents are whole 2 MiB pages (C3 + Q5 default): a 100-byte
  block charges exactly one page.
SP-11 overwriting a key replaces block and charge exactly.
SP-12 destroy with live blocks is OK (blocks have no outside owner).
SP-13 named eviction (C4): evict_key removes exactly the named
  block, pinned or not (the name is the owner's explicit order);
  unnamed blocks survive; absent key is NOT_FOUND.

## Run evidence

See tests/contract/recorded_run_ma4.txt (produced by
tests/contract/run_ma4.sh, which self-locks via
flock -w 600 ~/ma4-build.lock). At banking time the surface is
absent: regression legs pass, all 174 planned surface checks are
recorded failed, RESULT: FAIL, exit 1 — the honest
not-yet-runnable state, per house convention. The full coverage
matrix (clause -> test) is filed at
~/workspace/goals/mimiralloc-forge/hidden_files/ma4/W12_CONTRACT_TESTS.md.

---

## Addendum — MA10-R6 / W12-RECON reconciliation (2026-12-19)

The three suites were rewritten against the landed W9/W10/W11
APIs (include/mimir_arena.h, include/mimir_pagepool.h,
include/mimir_spill.h). The scaffold header
mimir_ma4_surface.h is superseded: no suite includes it any
more (it is kept in-tree as the historical scaffold record).
The runner now links the landed implementation objects and
fails the build if an API moves. Principal divergences,
asserted in landed form in the suites (never weakened):

- Arena: alloc returns void* (failure = NULL +
  mimir_arena_last_error()); query -> mimir_arena_stats with
  high_water_bytes; AT_CAP -> OVER_CAP, OS_FAILURE ->
  NO_MEMORY, IN_USE -> BUSY; cross-arena free is
  WRONG_ARENA (foreign pointer stays INVALID);
  destroy(NULL) is OK (DESTROY-03), not INVALID.
- PagePool: config-struct create; initial_page_budget 0
  means no separate budget (not INVALID); ensure is
  (offset, length, mode, &pages_taken); no trim - decommit
  returns pages without shrinking the reservation; page
  exhaustion is ERR_NO_PAGE, promise admission is
  ERR_OVER_CAP; pool destroy with live regions is
  ERR_STATE; lender is a lend/unlend pair.
- Spill: no key/value model - block handles with
  owner_tags, demote/promote for data, evict_oldest for
  eviction; create requires a real parent arena and
  charges its cap at create; full-and-all-pinned is the
  distinct FULL_ALL_PINNED class counted in
  full_all_pinned_failures; named free of a pinned block
  is PINNED (no pin override); destroy with live blocks
  is BUSY and double destroy is NOT_FOUND. SP-08
  (promote) is now tested, no longer [UNTESTED-WHY].
  Still [UNTESTED-WHY]: AR-19/AR-21 and SP-09 (host-failure
  and managed-memory negative promises need fault/HIP
  instrumentation) and PP-09 (background timing).

Full record: hidden_files/ma10/W12_RECON_RECORD.md in the
mimiralloc-forge goal tree.

Mapped-cost amendment interaction (same day, later): the
sibling FREEZE-E1-7.1/7.2/7.3 amendment landed in this tree
during the reconciliation and changed the arena accounting
basis from requested bytes (MA-ARENA-004) to projected
mapped cost. The arena suite was re-reconciled against the
new basis before its final run (fresh large mapping
600000 B -> 622592 B; fresh small span 16384 B; reuse of
retained backing charges 0; free does not reduce charged,
live_blocks is the exact per-block counter; try_charge
claims remain exact). See W12_RECON_RECORD.md.
