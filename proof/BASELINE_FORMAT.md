# MimirAlloc Proof Battery — Canonical Baseline Record Format

Crew: MA3 (MimirAlloc MEMORY SWARM) — x86-64 proof battery.
Slice: W4, proof records + divergence ledger (this document).
Base commit this format was grounded against:
`6e327086500ea8aa1cd0850d82373f3cd6ffab7b` (origin/main at authoring).
Status: canonical for all MA3 battery runs. Any change to this
format is a new revision of this file, committed on its own;
records written under an older revision stay readable under it
and are never rewritten in place.

## 1. Purpose

MA3 runs the MimirAlloc test battery on x86-64 and compares it
line-by-line against the ARM64 (AArch64) results. A comparison is
only as good as the records it compares. This file fixes ONE
canonical record format for a battery run — header, per-test
lines, and comparison rules — so that:

- an ARM64 record and an x86-64 record of the same battery at the
  same commit can be diffed mechanically, line by line;
- every difference the diff surfaces is either filed in
  `proof/DIVERGENCE_LEDGER.md` or dismissed under an explicit
  not-a-divergence rule in section 5 — never dismissed by eye;
- a third reader can re-derive every verdict from the raw evidence
  file the record points at, without trusting the record author.

This format does not replace the repo's existing evidence
convention. Raw full-session output keeps living where it has
always lived — `tests/**/recorded_run_*.txt` (for example
`tests/abi/recorded_run_m009.txt`, `tests/core/recorded_run_g008.txt`,
`tests/recorded_run_z001.txt`) — and a canonical record is a
normalised index over one such raw run, never a substitute for it.
A canonical record with no raw evidence file behind it is not a
proof record; it is a claim, and MA3 does not bank claims.

## 2. The battery, as found on disk at the base commit

The battery is the repo's own test tree. Nothing in MA3 invents
new test names; the canonical test name (section 4) is derived
from what is already on disk:

- Test suites by directory under `tests/`: `abi`, `android`,
  `compat`, `concurrency`, `contract`, `core`, `cross`, `failure`,
  `fuzz`, `mojo`, `perf`, `platform`, plus top-level recorded runs
  directly under `tests/`.
- Test programs follow the on-disk naming already in use:
  `test_*.c` / `test_*.cpp` (e.g. `tests/contract/test_smoke.c`,
  `tests/core/test_core.c`, `tests/core/test_g008.c`,
  `tests/concurrency/test_d004.c`, `tests/platform/test_platform.c`),
  `probe_*.c` and `bench_*.c` under `tests/perf/` and
  `tests/core/`, harness/drill programs under `tests/abi/` such as
  the Z-089 rollback-drill set (`harness_z089.c`, `poison_z089.c`,
  `envdump_z089.c`, driven by `run_z089.sh`), the Mojo tests
  `tests/mojo/test_*.mojo`, the Python harness test
  `tests/failure/test_failure_capture.py`, and the `run_*.sh`
  runner scripts that drive the non-`make` legs.
- The hosted suite entry point is the Makefile: `make test`
  (targets `test_smoke`, `test_core`, `test_b007`, `test_c005`,
  `test_c006`, `test_c007`, `test_c008`, `test_d004` at the base
  commit) plus the per-slice `make test-<id>` targets
  (`test-e002` … `test-z103` family). A battery run records which
  of these it actually ran; it never implies the rest.
- Raw verdict forms already emitted by the battery, which the
  canonical verdict vocabulary in section 4 must losslessly map:
  per-check `PASS <text>` / `FAIL <text>` lines (smoke/contract
  style), per-check `  [ok] <text>` lines (core style),
  `CHECKS: <n> run, <m> failed` closing lines, per-binary
  `RESULT: PASS` / `RESULT: FAIL` lines, `SKIP <id> <reason>` and
  `SKIPPED/NOT-YET: <reason>` lines (the by-design skip posture,
  e.g. the C-007/C-008 fault-injection skips carrying INC- ids),
  and harness verdicts such as `HARNESS-RESULT: OK` /
  `HARNESS-RESULT: BROKEN`.
- Reference ARM64 totals on record at the base commit, for sanity
  only (never a substitute for a paired run): the AArch64 hosted
  suite closing line `CHECKS: 4590 run, 0 failed` on the Pi
  (16 KiB pages; see `docs/SUPPORTED_TARGETS.md`), and the x86-64
  Z-001 campaign baseline `4988 checks run, 0 failed, 77 by-design
  skips` on purpleraider — taken at a different commit, therefore
  NOT a comparable pair under section 5.1, and quoted here only to
  show why the pairing rule exists.

## 3. Canonical record: identity and file naming

One canonical record per battery run. File name:

```
proof/runs/<arch>__<commit12>__<YYYYMMDD-HHMMSS>__<seat>.md
```

- `<arch>` is the `uname -m` string verbatim: `aarch64` or
  `x86_64`. No other spelling (`arm64`, `amd64`, `x64`) is a
  valid record arch.
- `<commit12>` is the first 12 hex characters of the full commit
  in the header. Records at different commits are different
  batteries until re-paired (section 5.1).
- `<seat>` is the machine's hostname verbatim (e.g. `purpleviking1`
  for Mimir, `purpleraider` for the Z13). The seat is identity,
  not a variable: a seat difference alone is never a divergence.
- The raw evidence for the run is committed in the same change,
  under the repo's existing convention (`tests/**/recorded_run_*.txt`
  or a `proof/runs/` sibling `.txt` with the same stem), and the
  header names it. Record and raw evidence bank together or not
  at all.

## 4. Canonical record format

A canonical record is Markdown with exactly three parts, in this
order: the header block, the per-test lines, and the totals block.
No part is optional; a field that does not apply carries the
literal value `none` or `not-run`, never a blank.

### 4.1 Header fields

One `key: value` line per field, in this order, inside a fenced
block whose first line is `mimiralloc-proof-record v1`:

| Field | Content rule |
|---|---|
| `record_id` | `<arch>__<commit12>__<YYYYMMDD-HHMMSS>__<seat>`, identical to the file-name stem. |
| `arch` | `uname -m` verbatim: `aarch64` or `x86_64`. |
| `commit` | Full 40-hex commit the battery was built from. A dirty tree is recorded as `<commit>+dirty` and the run is not comparable (section 5.1). |
| `branch` | Branch checked out for the run, verbatim. |
| `date` | ISO 8601 with timezone, the moment the run started (the form the banked records already use, e.g. `2026-11-07T16:49:39-05:00`); a UTC `date_utc:` line may be added, never substituted silently. |
| `seat` | Hostname verbatim, plus machine class in parentheses where known (e.g. `purpleviking1 (Raspberry Pi 5)`, `purpleraider (Ryzen AI MAX+ 395)`). |
| `kernel` | `uname -a` verbatim, one line. |
| `page_size` | `getconf PAGE_SIZE` integer bytes (16384 on the Pi reference seat, 4096 on the x86-64 seat at the base commit). |
| `toolchain` | First line of `cc --version` verbatim, plus the C library identity/version where the seat reports one (e.g. Debian 12 / glibc 2.36 on the Pi; Ubuntu / glibc on purpleraider). |
| `command` | The exact command line(s) run, verbatim (e.g. `make clean && make test`, or the named `make test-<id>` / `run_*.sh` legs). |
| `environment` | Every environment fact the battery itself treats as load-bearing, one `key=value` per line: at minimum `LD_PRELOAD` (or `unset`), page-size-related overrides, and any fault-injection / shim selection. `none` if there are none beyond `LD_PRELOAD: unset`. |
| `evidence` | Repo-relative path of the raw recorded run this record normalises, plus its sha256. |
| `battery_manifest` | The ordered list source for the per-test lines: `make test` default set, or the explicit target/script list actually run. |
| `author` | Crew + slice that produced the record (e.g. `MA3-W4`). |

### 4.2 Per-test line format

One line per test program (binary, script leg, or Mojo/Python
harness) in battery-manifest order — never sorted, never grouped
by verdict — in exactly this pipe-delimited form:

```
TEST | <test-name> | <verdict> | checks=<run>/<failed> | skip=<n> | exit=<code> | failure="<failure text or empty>"
```

- `<test-name>` is the canonical name: the repo-relative source
  path without its final extension, e.g. `tests/contract/test_smoke`,
  `tests/core/test_g008`, `tests/concurrency/test_d004`,
  `tests/mojo/test_f005`, `tests/failure/test_failure_capture`,
  `tests/perf/probe_g001`. Runner-script legs are named by the
  program they prove, with the script named in the totals block
  notes if it is not obvious. Two tests never share a name; two
  names never denote the same test.
- `<verdict>` is exactly one of the canonical verdicts:
  - `PASS` — the test ran and every non-skipped check passed.
    Raw forms that map here: `RESULT: PASS`, a closing
    `CHECKS: n run, 0 failed`, `HARNESS-RESULT: OK`.
  - `FAIL` — the test ran and at least one check failed, or its
    own closing verdict is a failure. Raw forms: `RESULT: FAIL`,
    `CHECKS: n run, m failed` with m > 0, any per-check `FAIL` line.
  - `SKIP` — the test did not run its checks for a stated,
    by-design reason carried in the failure field as
    `skip-reason: <text>` (the `SKIP` / `SKIPPED/NOT-YET` posture,
    including reasons carrying an INC- id). A skip with no reason
    is not `SKIP`; it is `ERROR`.
  - `ERROR` — the test could not be run or judged: build failure,
    link failure, harness error, timeout kill, crash/signal, or a
    missing binary. The failure field states which.
  - `NOT-RUN` — the test is in the battery manifest for the other
    architecture's record but this run did not attempt it. Used
    only by the comparison step (section 5), never written by the
    runner of the record itself.
- `checks=<run>/<failed>` are the test's own closing counts
  verbatim (`CHECKS: 4590 run, 0 failed` becomes
  `checks=4590/0` at suite level; a per-binary line carries that
  binary's own counts). A test that reports no counts carries
  `checks=none/none` — counts are never estimated.
- `skip=<n>` counts that test's by-design skip lines; `skip=0`
  when there are none.
- `exit=<code>` is the process exit code; a signal death is
  written `exit=signal:<name>` (e.g. `exit=signal:SIGSEGV`).
- `failure="..."` is empty (`failure=""`) for `PASS`. For every
  other verdict it carries the FIRST failure line verbatim from
  the raw evidence, truncated at 300 characters with a trailing
  `...` if longer, with the normalisations of section 5.3 already
  applied. Further failures of the same test are counted in the
  totals block notes, not inlined.

Check-level detail is not duplicated into the canonical record:
the per-check `PASS` / `[ok]` / `FAIL` lines live in the raw
evidence file, and the canonical line's job is to make the
test-level outcome diffable. Where a single check inside an
otherwise passing test is the known ARM64 behaviour (for example
the G-008 leg recorded as `214/1 known` in the M-009 packet), the
test's verdict is what the test's own closing lines say it is —
the record never upgrades or downgrades it — and the known-check
fact is stated in the totals block notes so the comparison step
can apply section 5.2 rule D4 honestly.

### 4.3 Totals block

After the per-test lines, a fenced block:

```
totals: tests=<n> pass=<n> fail=<n> skip=<n> error=<n>
checks: run=<n> failed=<n> skipped=<n>
make_exit: <code or not-applicable>
notes: <free text, one fact per line, each prefixed "- ">
```

Totals are sums over the per-test lines of the same record and
must reconcile exactly; a record whose totals do not reconcile
with its own lines is invalid and is fixed before banking, never
banked with an apology in the notes.

## 5. Comparison rules

### 5.1 Pairing — what may be compared at all

Two records are a comparable pair only if ALL of these hold:

1. Same `commit` (full 40-hex, neither side `+dirty`).
2. Same battery manifest (same tests, same order, same commands;
   the `command` fields may differ only in the seat's own paths,
   normalised under section 5.3).
3. One record is `arch: aarch64` (the reference baseline) and the
   other is `arch: x86_64` (the proof side). ARM64 is the
   reference because it is the only VERIFIED-RUN platform at the
   base commit; the x86-64 side is the side under proof. This is
   a statement about evidence on record, not about which
   architecture is "correct" — a divergence can resolve to
   "the ARM64 record was wrong" (section 5.4).
4. Neither record is invalid under section 4.3.

If any condition fails, the comparison stops and the outcome is
recorded as `NOT COMPARABLE — <reason>` in the ledger's notes,
not as zero divergences. An unpaired run is evidence owed, never
evidence of parity. (The 4590-check ARM64 totals and the
4988-check Z-001 x86-64 totals quoted in section 2 are exactly
this case: different commits, different battery composition —
not comparable, and no divergence may be inferred from the
count difference.)

### 5.2 What IS a divergence

Comparing a valid pair line-by-line, in manifest order, each of
the following is a divergence and MUST be filed in
`proof/DIVERGENCE_LEDGER.md`:

- **D1 — Verdict change.** The same test name carries different
  canonical verdicts on the two sides, in either direction:
  `PASS`↔`FAIL`, `PASS`↔`SKIP`, `PASS`↔`ERROR`, `FAIL`↔`SKIP`,
  and every other unequal pair. There is no "close enough"
  verdict pair.
- **D2 — Missing test.** A test name present in one record is
  absent from the other. On the side where it is absent it is
  treated as `NOT-RUN` for the comparison, and D2 is filed
  regardless of what its verdict was on the side that ran it.
- **D3 — Extra test.** The mirror of D2, filed separately rather
  than merged: a test that exists only on the x86-64 side is an
  extra test, not proof the ARM64 side is missing something, until
  triage decides which. D2 and D3 are never netted off against
  each other.
- **D4 — Failure-text class change.** Both sides fail (or skip)
  the same test, but the failure belongs to a different class.
  Failure-text classes, assigned from the normalised first
  failure line: `assert-count` (a check-count / expectation
  mismatch), `null-return` (an allocation or call returned NULL
  where the other side's text says otherwise, or vice versa),
  `alignment`, `overlap` (live blocks overlapping / pattern
  corruption), `count-mismatch` (closing `CHECKS:` totals for the
  test differ while the verdict is unchanged — including a
  differing known-failure count such as a `214/1` leg),
  `crash-signal`, `timeout`, `build-fail`, `link-fail`,
  `skip-reason` (the by-design reason itself differs, including
  a different INC- id), and `other` (verbatim text preserved in
  the ledger evidence; `other` vs `other` with different
  normalised text is still D4). Same verdict + same class +
  same normalised text is not a divergence; same verdict +
  different class always is.
- **D5 — Check-count change.** The same test, same verdict, but
  `checks=<run>` differs between sides. A run-count difference
  means the two sides did not execute the same checks, which is
  a fact about the battery or the port — either way it is filed,
  never silently absorbed. (A `checks_failed` difference with
  the same verdict is D4/`count-mismatch`, or D1 if it crosses a
  verdict boundary.)
- **D6 — Exit-form change.** The same test, same verdict, but the
  exit form differs in kind: clean exit vs `signal:*`, or a
  timeout kill on one side only. A differing numeric exit code
  with the same verdict and the same failure class is D4, not D6.

### 5.3 What is explicitly NOT a divergence

The following differences are normalised away BEFORE comparison,
and on their own never file a ledger entry. If normalising one of
them would also erase a section 5.2 difference, the 5.2
difference stands and is filed with the un-normalised text in
the evidence.

- **Timings.** Wall-clock durations, per-operation ns/ms figures,
  medians, latency percentiles, throughput, load averages,
  timestamps and dates inside the run body, and the order in
  which timed samples are reported. Timing is never an oracle in
  this repo (the banked records say so in their own words) and it
  is never a divergence here. A timeout that changes a verdict
  is not a timing difference — it is D1/D4 (`timeout` class).
- **Absolute paths.** Seat-specific prefixes: home directories
  (`/home/pi/...` vs `/home/volmarr/...`), build directories,
  `mktemp` containment roots, and worktree paths. Paths are
  normalised to their repo-relative form before comparison. A
  path that exists on one seat and not the other, where the test
  depends on it, is not a path difference — it is D1/D2 or a
  harness-artefact triage, with the path quoted in the evidence.
- **Addresses.** Pointer values, ASLR-dependent addresses, mmap
  base addresses, stack/heap addresses, and checksums or hashes
  whose input includes an address. Byte counts, span counts, and
  size deltas are NOT addresses and are never normalised away:
  a differing retained-bytes figure is D4/D5 material.
- **Identity and housekeeping noise.** Hostname/seat name (already
  a header field), PIDs, thread ids, temporary file names,
  free-memory snapshots, and the interleaving order of concurrent
  output lines where the same set of lines is present on both
  sides (the set is compared; the interleave is not). A missing
  line is not interleaving — it is D2/D4 as applicable.
- **Header-field differences that are the point of the exercise.**
  `arch`, `seat`, `kernel`, `page_size`, and `toolchain` are
  EXPECTED to differ between the paired records. Their difference
  is the comparison's premise, never its result. What is filed is
  a test outcome that differs, not the fact that the machines do.

### 5.4 Triage classes (applied in the ledger, not here)

Filing a divergence is not a verdict on its cause. Every filed
divergence is triaged in the ledger into exactly one class —
`defect`, `honest-negative`, or `harness-artefact` — under the
definitions in `proof/DIVERGENCE_LEDGER.md`. Until triage, its
class is `untriaged`. No divergence is deleted from the ledger
because it was explained; explanation changes its class and
status, never its existence. Under the house bug law, a
divergence triaged `defect` is fixed by its owning crew or
carried as that crew's immediate next work — it is never left as
a comment.

## 6. Worked miniature (illustrative, not a real run)

Header excerpt and two per-test lines, in canonical form:

```
mimiralloc-proof-record v1
record_id: x86_64__6e327086500e__20261218-235900__purpleraider
arch: x86_64
commit: 6e327086500ea8aa1cd0850d82373f3cd6ffab7b
...
TEST | tests/contract/test_smoke | PASS | checks=18/0 | skip=0 | exit=0 | failure=""
TEST | tests/core/test_g008 | FAIL | checks=214/1 | skip=0 | exit=1 | failure="FAIL <first failure line, normalised>"
```

If the paired ARM64 record carries `test_smoke` as `PASS` with
`checks=18/0` and `test_g008` as `PASS` with `checks=214/0`, the
comparison files exactly one divergence: D1 on `test_g008`
(verdict change `PASS`→`FAIL`). If instead both sides carried
`test_g008` as `FAIL checks=214/1` with the same failure class,
it would file none.
