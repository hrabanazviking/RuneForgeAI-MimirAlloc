# MimirAlloc — x86-64 Proof Battery Runbook (MA3)

Crew: MA3 (MimirAlloc MEMORY SWARM, 200 agents, Volmarr's order
2026-12-18). Slice: W12, proof-battery runbook.
Base commit grounded against:
`6e327086500ea8aa1cd0850d82373f3cd6ffab7b` (`origin/main` at authoring).
Repo: `hrabanazviking/RuneForgeAI-MimirAlloc`.

This is the exact, copy-pasteable procedure for one full proof
cycle: capture the ARM64 baseline on Mimir, run the same battery
on x86-64 on purpleraider, compare the two canonical results
files, handle divergences, and bank the evidence. It is an
operator document only — it does not replace, and does not
modify, the repository `README.md`.

## 0. Pieces, owners, and grounding status

| Piece | Path | Owner | Status at authoring |
|---|---|---|---|
| Battery harness | `proof/run-battery.sh` | MA3-W3, branch `yrsa/ma3-battery-harness` | Authored in W3's worktree (`~/mimiralloc-ma3-w3` on Mimir), read from disk for this runbook; not yet banked to `origin/main` at authoring time. Steps that call it are grounded in that file verbatim. |
| Harness notes | `proof/README-harness.md` | MA3-W3 | Same worktree / status as above. |
| Compare tool | `proof/compare-results.sh` | MA3-W6, branch `yrsa/ma3-diff-tool` | Authored in W6's worktree (`~/mimiralloc-ma3-w6` on Mimir), read from disk for this runbook; not yet banked at authoring time. |
| Canonical record format | `proof/BASELINE_FORMAT.md` | MA3-W4, branch `yrsa/ma3-proof-records` | Authored in W4's worktree (`~/mimiralloc-ma3-w4` on Mimir), read from disk for this runbook; not yet banked at authoring time. |
| Divergence ledger | `proof/DIVERGENCE_LEDGER.md` | MA3-W4 | **PENDING** — named and specified by W4's format (§5.2, §5.4) but not present in W4's worktree at authoring time. Ledger-filing steps below follow W4's format; the ledger file itself lands with W4's slice. |
| ARM64 baseline run | branch `yrsa/ma3-arm64-baseline` | MA3-W2 | **PENDING** — worktree `~/mimiralloc-ma3-arm64` on Mimir still at the base commit, no `proof/` results at authoring time. Step 1 below is the procedure that run follows. |

Rule for the operator: if `proof/run-battery.sh` or
`proof/compare-results.sh` is not yet on the branch you are
running, fetch the owning crew branch first (see §1.0 / §2.3) —
do not substitute a hand-rolled `make test` loop and call it the
battery. A run not produced by the harness is not a proof record.

## 1. Step 1 — ARM64 baseline capture on Mimir

Seat: Mimir (hostname `purpleviking1`, `aarch64`, 4 cores).
Repo seat: `~/mimiralloc-forge`. Work in the baseline worktree,
never in the seat checkout itself:

```sh
cd ~/mimiralloc-forge
git fetch origin
git worktree list            # expect ~/mimiralloc-ma3-arm64 on yrsa/ma3-arm64-baseline
cd ~/mimiralloc-ma3-arm64
git fetch origin
git rev-parse HEAD           # must equal the commit under proof, full 40-hex
uname -m                     # must print: aarch64
```

### 1.0 Get the harness onto this branch (until it banks to main)

```sh
# W3's harness, still unbanked at runbook authoring:
cp ~/mimiralloc-ma3-w3/proof/run-battery.sh proof/run-battery.sh
cp ~/mimiralloc-ma3-w3/proof/README-harness.md proof/README-harness.md
chmod +x proof/run-battery.sh
sh -n proof/run-battery.sh && proof/run-battery.sh --list | head
```

Once W3's branch has banked, this step is a plain
`git fetch origin && git merge --ff-only origin/main` (or a
rebase of the baseline branch onto it) instead — same result,
no copy.

### 1.1 Gate checks — Mimir (ALL must pass before starting)

Mimir is a small shared seat (it also serves Samtal): one heavy
build at a time, and never starve the machine.

```sh
uptime
cat /proc/loadavg
grep -E 'MemTotal|MemAvailable' /proc/meminfo
nproc                        # 4 on Mimir at authoring
pgrep -af 'run-battery|make|cc1' || echo "no heavy build running"
```

Gate rules:

- **Load:** the 1-minute load average should be below the core
  count (`4`). If load is at or above core count, wait — do not
  stack a battery on top of other work.
- **MemAvailable:** record the value in the run record. Do not
  start if memory is already tight (as a working floor: at
  least 2 GiB `MemAvailable` free); the baseline authoring seat
  showed `MemAvailable: 12977200 kB` of `MemTotal: 16602672 kB`
  on 2026-12-18, which is a healthy start point.
- **One-heavy-build rule:** exactly one battery / heavy `make`
  run on Mimir at a time. If `pgrep` above shows another
  battery, build, or crew slice already running, this run waits
  its turn — sequential, never parallel. (This is also why the
  harness itself runs its targets sequentially: they share
  `build/`, `build-debug/` and `build-hardened/`.)
- **No massive test on a just-booted machine:** if `uptime`
  shows the seat has only just come up, let it settle first.

If any gate fails: stop, note which gate and the observed
values in the run record, and retry later. A skipped gate is a
failed run, not a shortcut.

### 1.2 Capture the baseline

```sh
cd ~/mimiralloc-ma3-arm64
proof/run-battery.sh --list        # sanity: discovered targets (90 at 6e327086)
proof/run-battery.sh --clean \
  --output proof/battery-results-aarch64.txt \
  --keep-logs proof/logs-aarch64
echo "harness exit: $?"            # 0 = no FAIL, 1 = at least one FAIL, 2 = harness error
```

Notes grounded in the harness itself:

- The battery is **discovered from the Makefile**, not
  hardcoded: every top-level `test` / `test-*` target, sorted
  under `LC_ALL=C`. At `6e327086` that is 90 targets.
- Default per-target timeout is 900 s (`--timeout SECONDS`,
  env `BATTERY_TIMEOUT`). Default output, if `--output` is
  omitted, is `proof/battery-results.txt`.
- `--clean` runs `make clean` first. A from-scratch proof run
  passes `--clean` and says so in its record (W3's rule).
- The results file is canonical v1: a `#` header (`arch:`,
  `os:`, `kernel:`, `commit:`, `date:` = commit date of HEAD,
  `toolchain-cc:`, `toolchain-make:`, `summary:`) followed by
  one TAB-separated line per test, `name <TAB> PASS|FAIL|SKIP
  [<TAB> detail]`, with paths, hex addresses, timings,
  timestamps and PIDs normalised away.
- A harness exit of `1` is a result, not a run failure: it
  means at least one test genuinely FAILed, and that is exactly
  what the comparison step exists to examine. Exit `2` is a
  harness error — fix the harness invocation, do not file the
  output as a record.

### 1.3 File the baseline record (W4 format)

File the canonical record per W4's `proof/BASELINE_FORMAT.md`:

- Record file name:
  `proof/runs/<arch>__<commit12>__<YYYYMMDD-HHMMSS>__<seat>.md`
  — e.g. arch `aarch64` (the `uname -m` string verbatim), seat
  `purpleviking1`.
- Header block first line `mimiralloc-proof-record v1`, with
  every field of W4 §4.1 (`record_id`, `arch`, `commit`,
  `branch`, `date`, `seat`, `kernel`, `page_size` —
  `getconf PAGE_SIZE`, 16384 on Mimir — `toolchain`, `command`,
  `environment`, `evidence`, `battery_manifest`, `author`).
  A field that does not apply carries `none` / `not-run`,
  never a blank.
- Per-test lines and totals block exactly per W4 §4.2–§4.3;
  totals must reconcile with the lines or the record is
  invalid and is fixed before banking.
- Raw evidence banks with the record: the `--keep-logs`
  directory and/or a `tests/**/recorded_run_*.txt` raw run, with
  its sha256 named in the header's `evidence` field. A record
  with no raw evidence behind it is a claim, and MA3 does not
  bank claims (W4 §1).

## 2. Step 2 — x86-64 run on purpleraider

Seat: purpleraider (hostname `purpleraider`, `x86_64`,
Ryzen AI MAX+ 395). Repo seat on that machine:
`~/mimiralloc-z13-forge` (origin
`git@github.com:hrabanazviking/RuneForgeAI-MimirAlloc.git`).
Do the proof run in its **own clone**, not in the seat checkout
and not in any `~/mimiralloc-team-*` worktree.

### 2.1 Gate checks — purpleraider (VERBATIM, ALL must pass)

Do not start the run until every one of these holds:

1. **Up ≥ 30 min**
2. **Calm load**
3. **MemAvailable > 100 GiB**
4. **`flock ~/src/.gufo-sr-gpu.lock` held for the whole run**

Check them, in order:

```sh
uptime                       # uptime must be >= 30 minutes
cat /proc/loadavg            # calm: 1/5/15-min averages low and falling/flat, no build running
grep MemAvailable /proc/meminfo
awk '/MemAvailable/ { gib = $2/1024/1024; print gib " GiB"; \
  if (gib <= 100) { print "GATE FAIL: MemAvailable <= 100 GiB"; exit 1 } }' /proc/meminfo
pgrep -af 'run-battery|make|cc1' || echo "no heavy build running"
ls -l ~/src/.gufo-sr-gpu.lock
```

Worked example of a gate doing its job: at runbook authoring
(2026-12-18 ~23:58 EST) purpleraider reported `up 13 min` —
gate 1 fails, so no run starts, however calm the load
(`0.71, 0.71, 0.51`) and however ample the memory
(`MemAvailable: 119644832 kB`) were. Wait for the gate; never
waive it.

If any gate fails: stop, record which gate and the observed
values, and retry later. No massive test on a just-booted
machine, and no resource greed against Volmarr's own use of
the machine — if he wants the machine, the run yields.

### 2.2 Clone / fetch the branch under proof

The x86-64 side must run **the same full commit** as the ARM64
baseline (W4 pairing rule §5.1: same commit, neither side
dirty, same battery manifest). `$PORT_BRANCH` is the branch
under proof (the x86-64 port / proof branch named by the
coordinator for this cycle); `$BASE_COMMIT` is the full
40-hex commit the ARM64 baseline was captured at.

```sh
export PORT_BRANCH=<branch-under-proof>      # named by the coordinator for this cycle
export BASE_COMMIT=<full-40-hex-baseline-commit>

git clone git@github.com:hrabanazviking/RuneForgeAI-MimirAlloc.git ~/mimiralloc-ma3-proof
cd ~/mimiralloc-ma3-proof
git fetch origin
git checkout "$PORT_BRANCH"
git rev-parse HEAD           # must equal $BASE_COMMIT, else NOT COMPARABLE — stop
git status -sb               # tree must be clean; a dirty run is not comparable (W4 §5.1)
uname -m                     # must print: x86_64
getconf PAGE_SIZE            # 4096 on purpleraider at the base commit
```

If the clone already exists from a previous cycle, replace the
`git clone` with:

```sh
cd ~/mimiralloc-ma3-proof
git fetch origin
git checkout "$PORT_BRANCH"
git reset --hard "origin/$PORT_BRANCH"   # only in this throwaway proof clone
git rev-parse HEAD           # must equal $BASE_COMMIT
```

If the harness / compare tool are not yet on this branch,
bring them in exactly as in §1.0 (from the owning crew's
banked branch once banked; from their Mimir worktrees, via the
seat transfer, until then).

### 2.3 Run the battery — lock held for the whole run

The `flock` wrapper below holds `~/src/.gufo-sr-gpu.lock` for
the entire harness invocation and releases it only when the
harness exits. Nothing else may take that lock mid-run, and
the run does not start if the lock is already held:

```sh
cd ~/mimiralloc-ma3-proof
flock -n ~/src/.gufo-sr-gpu.lock \
  proof/run-battery.sh --clean \
    --output proof/battery-results-x86_64.txt \
    --keep-logs proof/logs-x86_64
echo "harness exit: $?"      # 0 = no FAIL, 1 = at least one FAIL, 2 = harness error
```

- `flock -n` fails immediately if the lock is held — that is a
  gate failure (see §2.1), not something to retry in a loop.
  Wait for the holder to finish.
- Same harness, same flags, same commit as §1.2 — that symmetry
  is what makes the two results files a comparable pair.
- File the x86-64 canonical record exactly as in §1.3, with
  arch `x86_64`, seat `purpleraider`, `page_size` 4096.

## 3. Step 3 — Comparison

Tool: W6's `proof/compare-results.sh`
(`<arm64-results> <x86_64-results>`, in that order).

Bring both canonical results files to one seat (Mimir is the
natural comparison seat) and run:

```sh
cd ~/mimiralloc-ma3-arm64        # or the seat holding both results files
proof/compare-results.sh \
  proof/battery-results-aarch64.txt \
  proof/battery-results-x86_64.txt \
  > proof/divergences.txt 2> proof/compare-summary.txt
echo "compare exit: $?"          # 0 = no divergences, 1 = divergences, 2 = usage/io error, 3 = input error (a file with zero recognized result rows; ALLFIX-A3)
cat proof/compare-summary.txt    # stderr summary: N ARM64 tests, M x86-64 tests, K divergence(s)
cat proof/divergences.txt
```

Output format (stdout, ledger-ready, one line per divergence,
sorted by test id):

```
DIV-001 | test=<id> | ARM64=<verdict> | x86-64=<verdict> | class=<CLASS>
```

Classes emitted by the tool: `VERDICT_CHANGED`,
`MISSING_ON_X86_64`, `MISSING_ON_ARM64`,
`FAILURE_CLASS_CHANGED` (for the last, the verdict fields carry
`FAIL:<class>`). The tool normalises hex addresses, absolute
paths and timings before comparing, so a test differing only in
those never diverges. It accepts both the harness's
`name <TAB> verdict` lines and `verdict name` lines, and ignores
`#` header and blank lines — the expected arch / kernel /
toolchain header differences are therefore not divergences.

Cross-check against W4's rules before filing:

- W4 §5.1 pairing first: same commit, same manifest, one
  `aarch64` + one `x86_64` record, neither invalid. If pairing
  fails, the outcome is `NOT COMPARABLE — <reason>` in the
  ledger notes — never "zero divergences".
- W4 §5.2 divergence kinds D1–D6 (verdict change, missing test,
  extra test, failure-text class change, check-count change,
  exit-form change) are the filing standard. The compare tool
  surfaces D1–D4 mechanically; D5 (check-count change with the
  same verdict) and D6 (exit-form change) are checked from the
  two canonical records' per-test lines — the tool does not
  parse the W4 record format, so the operator files D5/D6 by
  hand from the records if present.
- W4 §5.3 not-a-divergence list (timings, absolute paths,
  addresses, identity/housekeeping noise, expected header
  differences) is never filed.

### 3.1 Ledger filing (W4)

File every divergence the comparison surfaces in
`proof/DIVERGENCE_LEDGER.md` (W4's file — **pending at runbook
authoring**, see §0; until it lands, file into
`proof/divergences.txt` above plus a ledger stub in the same
commit, and move the entries into W4's ledger when it banks):

- One entry per `DIV-NNN` line, with the test id, both
  verdicts, the class, and the normalised failure text quoted
  from the evidence.
- Triage class per W4 §5.4: exactly one of `defect`,
  `honest-negative`, or `harness-artefact`; `untriaged` until
  triaged.
- No divergence is deleted because it was explained —
  explanation changes its class and status, never its
  existence (W4 §5.4).

## 4. Step 4 — Divergence handling (bug law)

House bug law: a found bug is fixed, not filed away.

1. **`defect`** — fixed by its owning crew (the crew that owns
   the failing test / port area), or carried as that crew's
   immediate next work. It is never left as a comment. After
   the fix, re-run the full cycle (Steps 1–3) at the new
   commit — a fix without a re-paired comparison is not proof.
2. **`honest-negative`** — banked as an honest negative: the
   divergence stands in the ledger with its evidence (both
   results files, the relevant `--keep-logs` output, and the
   reasoning), the class set to `honest-negative`, and the
   status closed as a proven difference between the
   architectures — not hidden, not rounded to a pass.
3. **`harness-artefact`** — the harness or compare tool, not
   the allocator, produced the difference. Fix the harness /
   tool with its owning crew (W3 / W6), re-run the affected
   leg, and update the ledger entry's class and status —
   the entry itself stays.
4. **`untriaged`** entries block nothing else (never block
   banking), but a cycle is not *complete* while any entry is
   untriaged: triage is part of the cycle, not a follow-up.

## 5. Step 5 — Banking

Bank each seat's work on its own branch, from its own
worktree, with explicit refspecs, and verify the push moved.
(Runbook slice itself banks the same way, §5.1.)

```sh
cd <worktree-for-this-slice>
git fetch origin
git diff origin/main --stat          # remote-diff before pushing: only this slice's files
git status -sb                       # nothing unrelated, no build/ output, no logs beyond evidence
git add proof/RUNBOOK.md             # add this slice's files explicitly, by name — never git add -A
git commit -m "MA3-W12: x86-64 proof battery runbook — proof/RUNBOOK.md"
git push origin HEAD:refs/heads/yrsa/ma3-proof-runbook
git ls-remote origin refs/heads/yrsa/ma3-proof-runbook   # must show the new HEAD hash
git rev-parse HEAD                                       # must match the ls-remote hash
```

Banking rules:

- **Explicit refspec always** (`HEAD:refs/heads/<branch>`);
  never a bare `git push`, never a push to `main` from a crew
  worktree — banking to `main` is the coordinator's merge,
  done in roadmap order.
- **Verify with `ls-remote`** that the push actually moved;
  a push command that printed no error is not verification.
- **README is never overwritten** — this runbook is a new file
  under `proof/`; no step in this procedure edits `README.md`.
- Results files, canonical records and raw evidence for a run
  bank **together in one commit** on the run's own branch
  (W4 §3: record and raw evidence bank together or not at all).
- One writer per worktree, one branch per slice. Do not bank
  another crew's uncommitted worktree files (e.g. W3's / W6's
  `proof/` files) as your own slice — they bank on their own
  branches, by their own slices.

### 5.1 This runbook's own banking (worked example)

```
worktree:  ~/mimiralloc-ma3-w12        (on Mimir)
branch:    yrsa/ma3-proof-runbook
base:      origin/main @ 6e327086500ea8aa1cd0850d82373f3cd6ffab7b
file:      proof/RUNBOOK.md            (new file only)
verify:    git ls-remote origin refs/heads/yrsa/ma3-proof-runbook == git rev-parse HEAD
```

## 6. Cycle checklist (tear-off)

- [ ] §1.1 Mimir gates passed and values recorded
- [ ] §1.2 ARM64 baseline captured (`battery-results-aarch64.txt`)
- [ ] §1.3 ARM64 canonical record filed, totals reconcile, evidence hashed
- [ ] §2.1 purpleraider gates passed — up ≥ 30 min, calm load,
      MemAvailable > 100 GiB, lock available
- [ ] §2.2 x86-64 clone at the same commit as the baseline, clean tree
- [ ] §2.3 x86-64 battery run under `flock ~/src/.gufo-sr-gpu.lock`,
      lock held for the whole run
- [ ] §1.3 (applied) x86-64 canonical record filed
- [ ] §3 comparison run; pairing checked (W4 §5.1) before divergences read
- [ ] §3.1 every divergence filed in the ledger, none dismissed by eye
- [ ] §4 every divergence triaged; defects fixed by owning crew or
      carried as its immediate next work; honest negatives banked with evidence
- [ ] §5 each slice banked on its own branch, explicit refspec,
      `ls-remote` verified

## 7. House rules carried by this runbook

No Docker, ever. No hardcoded IP addresses (none appear in this
procedure; all tools are found on `PATH`). No permanent
services, watchdogs or timers — the harness and this procedure
are plain foreground processes that leave nothing running.
Targets run sequentially on both seats. Verify from disk,
never from reports: every count in a record comes from the
results file and raw evidence on disk, not from memory.
