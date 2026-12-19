# MimirAlloc Proof Battery — Divergence Ledger (ARM64 vs x86-64)

Crew: MA3 (MimirAlloc MEMORY SWARM) — x86-64 proof battery.
Companion format: `proof/BASELINE_FORMAT.md` (canonical record
format + comparison rules D1–D6). This ledger is the living
record of every divergence those rules surface.
Base commit at creation:
`6e327086500ea8aa1cd0850d82373f3cd6ffab7b` (origin/main).
Status at creation: **no entries filed.** No same-commit,
same-manifest ARM64/x86-64 record pair had been compared under
the canonical format when this ledger was created, so filing any
entry would have been inventing a result. The first entries land
with the first valid paired comparison (BASELINE_FORMAT.md §5.1).

## 1. How an entry is born

1. A comparable pair of canonical records exists (same full
   commit, same battery manifest, one `aarch64` reference record,
   one `x86_64` proof record — BASELINE_FORMAT.md §5.1). If the
   pair is not comparable, the outcome is written in §5 (Notes)
   as `NOT COMPARABLE — <reason>`; it never becomes an entry and
   never counts as parity.
2. The line-by-line comparison finds a difference that is a
   divergence under rules D1–D6 and is not normalised away by
   §5.3 (timings, absolute paths, addresses, identity noise, and
   the expected header differences are NOT divergences).
3. The entry is appended with the next free `DIV-NNN` id, both
   verdicts, class `untriaged`, and status `OPEN`. Filing is
   mechanical: if the rule says it is a divergence, it is filed,
   however well understood it already is.
4. Triage (§2) assigns exactly one real class and an owning crew.
   Under the house bug law, a `defect` entry is fixed by its
   owning crew or carried as that crew's immediate next work;
   it is never left as a comment and never silently dropped.

## 2. Classes

| Class | Meaning |
|---|---|
| `untriaged` | Filed, not yet classified. Every entry starts here; no entry may be closed while `untriaged`. |
| `defect` | A real behavioural difference in the allocator (or its headers/build) between architectures: the same test, at the same commit, genuinely behaves differently on x86-64 than on ARM64, and the difference is in the code under proof — e.g. an alignment, page-size, atomics, ordering, or ABI assumption that does not hold on x86-64. A defect can also resolve against the ARM64 side (the reference record was wrong); the class names the existence of a real defect, not which side owns it — the owning-crew column names that. |
| `honest-negative` | A real, correctly-measured difference that is the true expected result on that architecture, not a bug: e.g. a test whose correct outcome differs by page size (16 KiB vs 4 KiB), by a documented platform posture, or a workload the allocator genuinely and measurably loses — proven, explained, and evidenced. An honest negative is a result, not an excuse: it requires the same evidence standard as a defect fix. |
| `harness-artefact` | The divergence is in the measuring apparatus, not the allocator: a runner script, build flag, environment assumption, path/seat assumption, missing fixture, or a test that is itself architecture-specific in a way its author did not record. Fixing a harness-artefact means fixing the harness or the record, and re-running the pair — the entry closes only on the re-run's evidence, never on the explanation alone. |

## 3. Status vocabulary

| Status | Meaning |
|---|---|
| `OPEN` | Filed, awaiting or under triage. |
| `TRIAGED` | Class and owning crew assigned; fix or proof work not yet started. |
| `IN-FIX` | Owning crew is actively fixing (defect / harness-artefact) or assembling the proof (honest-negative). |
| `FIXED-UNVERIFIED` | Fix or proof landed; the paired re-run that must confirm it has not yet been compared. |
| `CLOSED` | Confirmed by a paired re-run at a named commit in which this test no longer diverges (defect / harness-artefact), or by the filed evidence itself (honest-negative). The closing commit + record ids are written in the entry's evidence path cell or in §5. |

No other status words are used. An entry is never deleted;
closure is a status change with evidence, not a removal.

## 4. The ledger

Columns: `ARM64 verdict` and `x86-64 verdict` are the canonical
verdicts of BASELINE_FORMAT.md §4.2 (`PASS` / `FAIL` / `SKIP` /
`ERROR` / `NOT-RUN`), with the rule id (D1–D6) in parentheses.
`Evidence path` is the repo-relative path of the paired records
and/or raw recorded runs that prove both sides, in the form
`<arm64 record> + <x86-64 record>` (raw `tests/**/recorded_run_*.txt`
paths may follow after a `;`). `Owning crew` is the crew that
owns the fix or the proof (MA3 slice crew, or the crew that owns
the implicated subsystem once triage names it).

| ID | Test name | ARM64 verdict | x86-64 verdict | Class | Owning crew | Evidence path | Status |
|---|---|---|---|---|---|---|---|
| — | *(no entries yet — see Status at creation, above)* | — | — | — | — | — | — |

## 5. Notes

- 2026-12-18 (MA3-W4, at base `6e327086`): ledger created empty,
  deliberately. Pre-existing cross-architecture numbers on record
  in the repo — e.g. the ARM64 hosted-suite closing line
  `CHECKS: 4590 run, 0 failed` (Pi, 16 KiB pages;
  `docs/SUPPORTED_TARGETS.md`) and the x86-64 Z-001 campaign
  baseline `4988 checks run, 0 failed, 77 by-design skips`
  (purpleraider, 4 KiB pages; `tests/recorded_run_z001.txt`) —
  were taken at different commits with different battery
  composition. Under BASELINE_FORMAT.md §5.1 they are
  NOT COMPARABLE, so no divergence is inferred from them here,
  in either direction.
- 2026-12-18 (MA3-W4): the known ARM64 G-008 leg recorded in the
  M-009 packet as `214/1 known` (and `make test-g008` marked
  known-stale, SRC-08, in `tests/abi/recorded_run_m009.txt`) is
  an ARM64-side fact awaiting its paired x86-64 line, not a
  divergence. It becomes an entry only if a valid paired
  comparison surfaces it under D1/D4/D5.
- New notes are appended, dated, and signed with the crew/slice
  that wrote them. Notes never edit or remove earlier notes;
  a correction is a new note that names the one it corrects.
