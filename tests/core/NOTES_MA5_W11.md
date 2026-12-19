# MA5-W11 notes — arena registry + accounting core (crew MA5, slice A)

Slice MA5-W11 implements the governor-facing registry and
accounting core of MimirAlloc's per-arena budget spine
(MA5 design spine, binding: budget quantity = per-arena
mapped bytes — live mappings + live spans + retained-
cached spans/pooled mappings attributable to the arena;
budget 0 = unset/unlimited). This slice is registry +
accounting ONLY: no per-arena admission enforcement
(that is W12's slice) and no shed policy (W14's). Origin
record: Phase 9 budget was designed (I-002) and the GLOBAL
budget was implemented by Z-079 (docs/Z13_BUDGET_Z079.md)
but never enforced per-arena (INC-I001-14); trim (I-003)
and stats (J-002) are the working precedents.

Evidence: `tests/core/test_ma5_arena.c`, run on Mimir via
`make test-ma5-arena` (54 checks, 0 failures, RESULT:
PASS) under the build lock; neighbour suite `make test`
exit 0 (all suites PASS); `make test-i003` PASS (72
checks). Fresh `make lib` + `nm -D` proof below.

## How each piece maps to the banked precedents (coordinator-directed)

1. Attribution — GENERALISES the Z-037 CCD slot table,
   does not invent a parallel mechanism. The CCD
   prototype (mimir_core.c, struct mimir_arena_slot)
   records span owners in an open-addressed side table:
   key = span pointer, hash ((uintptr_t)key >> 12) &
   (SLOTS-1), NULL empty / (void*)-1 tombstone, all under
   the one global lock, owner fixed at span creation.
   MA5-W11's table (struct mimir_uarena_slot) is that
   exact shape with two generalisations: the key is ANY
   allocator-owned base pointer (span header OR mapping
   descriptor — both sit at their mapping base and are
   page-aligned, so the same hash serves both), and the
   value is a USER arena id instead of a CCD index. The
   CCD table itself cannot be reused literally: it is
   compiled only under MIMIR_ARENA_CCD and its values are
   CCD indices (a different dimension — a CCD build keeps
   both tables, consistently, since they answer different
   questions). Table size is priced at 16384 slots x 16 B
   = 256 KiB BSS (the CCD table is 65536 x 16 B = 1 MiB in
   flag builds); at table-full a key stays unregistered
   and reads as arena 0 — the CCD table's defensive
   default posture (INC-MA5W11-01).
2. NO header bits are stolen. Descriptor flags and
   reserved[24] are C1.4-zero on publication and
   J-006-audited; the span header's 96 bytes are fully
   assigned (G-002 S7) and spans have no in-page scratch
   (the J-002 owner-thread record lives in the mapping
   reserve page past the descriptor, a room spans do not
   have). W4 priced and rejected header growth. The side
   table is therefore the only lawful room — the same
   conclusion Z-037 and Z-034 (OOL side page) reached.
3. Budget — the Z-079 global budget BECOMES the default
   arena's budget. The scalar `mimir_budget_mapped_bytes`
   now names `mimir_u_arenas[0].budget_mapped_bytes`
   through a macro, so budget_admit_locked, the shipped
   mimir_budget_set/get_mapped_bytes pair, and the J-002
   snapshot's budget fields all keep working unchanged
   against arena 0 (the test proves the equivalence in
   both directions: Z-079 setter -> arena 0 snapshot).
   The Z-079 retention precedent is likewise carried:
   just as the CCD prototype splits the G-007 retention
   bound per-arena by floor division, arena records are
   fixed-size static storage (16 arenas, ids 0..15)
   under the one lock — no allocation in the registry
   itself.
4. Counters — the Z-079 counter split is carried
   per-arena: refused_budget stays disjoint from
   refused_os, exactly as Q-REFUSED-BUDGET is disjoint
   from Q-FAILED-OS. For arena 0 the snapshot reports the
   Z-079/J-002 global tallies themselves; for other
   arenas refused_os is counted at the
   mimir_core_arena_alloc wrapper (a NULL there is a
   legacy-path failure; no per-arena admission exists yet
   to refuse by budget — W12 owns that) and
   refused_budget stays 0 until W12.
5. Surface shape — INC-E001-07 shape (b), copied from
   Z-079 itself: declared in src/core/mimir_core.h,
   test-only redeclaration header
   tests/core/mimir_arena_ma5.h (which includes the core
   header, the J-002 pattern, so the struct layout exists
   exactly once), bound local in the shared library.
   include/mimir_alloc.h, the symbol map and README are
   untouched.

## The nm invariant — corrected figure (coordinator correction #2)

The brief's "nm -D stays exactly 4" was the STALE seat's
surface. W18's audit at origin/main 6e327086 (this
slice's base) proves the dynamic surface is THIRTEEN:
src/api/mimir_alloc.map lists 13 globals and
include/mimir_alloc.h declares exactly those 13. The
seat's build*/libmimiralloc.so files are Nov 7 stale
artefacts showing 4; no .so built from 6e327086 existed
before this slice. This slice ran the first fresh
`make lib` at this base and verified: `nm -D
build/libmimiralloc.so` shows exactly 13 `T` symbols
(the 13 public names, no arena symbol among them).

## Accounting points (all under the one global lock)

mapped_bytes (the budget quantity) and peak_mapped are
maintained INCREMENTALLY at the existing publication /
retirement points, and nowhere else:

- alloc_locked publication (fresh mapping: += length
  under the serving hint's arena; pooled republication:
  the previous owner's total is decremented first, then
  the new owner's incremented — a pooled mapping is
  counted exactly once at every instant);
- the aligned variant's identical publication;
- retire_locked (pooled retire: mapped unchanged, the
  mapping is still mapped; direct unmap: -= length and
  the owner entry is unregistered; the release-failure
  rollback moves nothing, mirroring the F-06 counters);
- span_acquire_locked (+= one page, registered under the
  hint) and span_release_locked (-= one page, shed
  counters += page, unregister — on success only; the
  rollback path moves nothing);
- pool_release_all_locked (per mapping: -= length, shed
  counters += length, unregister);
- grow_mremap_locked (+= delta under the recorded owner;
  the owner entry is re-keyed when the descriptor rides
  the mapping to a new base).

live_bytes / cached_bytes and the live counts are filled
by the snapshot's locked registry walk — the J-002
snapshot's own method for bytes_cached and the live_*
fields — summing registry, pool and span lists by
recorded owner, and stored back into the arena record.
shed_events / shed_bytes move only where bytes actually
return to the OS through the retained-release path
(span_release_locked, pool_release_all_locked, and
arena_destroy's per-entry pool release).

## Semantics fixed by this slice

- Arena 0 is the DEFAULT arena: created statically,
  backs the legacy global path (serving hint defaults to
  0; every legacy entry point is byte-identical for
  existing callers), and mimir_core_arena_destroy(0)
  is refused (-1).
- mimir_core_arena_create(budget) returns an id > 0 or
  -1 (registry full / lock failure).
  mimir_core_arena_configure(id, budget): 0 ok, -1
  unknown id, -2 lock failure; performs NO release
  (I-002 S3.4 carried per-arena).
- mimir_core_arena_alloc(id, size): mimir_core_alloc
  with the calling thread's serving hint set to id for
  the call's duration (the Z-037 mimir_arena_hint
  pattern, user-arena dimension). Frees route by the
  recorded owner (mimir_core_free / mimir_free,
  unchanged), never by the freeing call. A small block
  served from an existing span is attributed to that
  SPAN's arena in the live-object counts; a span a call
  creates is attributed to the call's arena
  (INC-MA5W11-02: per-object arena override for small
  blocks would need a per-object record small objects do
  not carry — INC-G003-03's priced gap, carried).
- mimir_core_arena_snapshot(id, out): blocking lock;
  -1 with *out untouched on NULL out, unknown/destroyed
  id, or lock failure (J-002 posture). headroom_bytes is
  saturating: budget - mapped floored at 0, UINT64_MAX
  when the budget is unset.
- mimir_core_arena_destroy(id): with live blocks (a live
  mapping of the arena, or a span of the arena with
  live_count > 0 after the Z-029 TLS flush) returns -1
  and releases NOTHING. On an empty arena it releases
  the arena's retained spans through the existing
  span_release_locked path and its pooled mappings
  through the pool release operation, tombstones any
  residual owner entries, frees the record, returns 0.

## Pre-existing neighbour failures on this host (not this slice)

`make test-j002` and `make test-z079` FAIL at the clean
base 6e327086 on this host with failure signatures
identical to this slice's tree (J-002: 40 failures clean
vs 39 here — the one differing check is a legF
concurrency invariant that passed here; Z-079: 6 failures
in both). Root cause on record in the tests themselves:
both suites are written for a 4 KiB-page host
(test_z079_budget.c leg0 asserts it outright) and this
host's page size is 16384. Verified by git-stash A/B runs
this session (INC-MA5W11-03, carried to MA10: the
recorded runs for those suites were made on a 4 KiB
host; re-running them there is the owed proof, not a
fix in this slice). `make test` — the neighbour suite
named in the brief — is fully green, as is test-i003.

## Incidents / carried items

- INC-MA5W11-01: owner table sized 16384 (256 KiB BSS)
  vs the CCD table's 65536; table-full falls back to
  arena 0 attribution. Raising it is a one-line change
  if a future slice prices the BSS differently.
- INC-MA5W11-02: small-block live-object attribution is
  by serving span's arena (see above).
- INC-MA5W11-03: J-002 / Z-079 suites fail identically
  at base on this 16 KiB-page host (see above).
- Execution-risk flag: a runtime flag fired on a device
  tool result during this slice; per Household Law 15 it
  was noted and ordered work on Volmarr's own data
  continued.
