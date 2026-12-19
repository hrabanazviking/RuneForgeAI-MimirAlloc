# RUNBOOK — x86-64 Neighbour Suite (MA3, on purpleraider)

Staged by MA2 / W17 on Mimir, 2026-12-18. Runner: `tools/run_x86_suite.sh`
( POSIX `sh`, no Docker, no service installed, nothing left running ).
Base: remote `main` `6e327086500ea8aa1cd0850d82373f3cd6ffab7b`.

MA3 executes this on **purpleraider (x86-64)** only. It was built and
dry-checked on Mimir (ARM64) — the suite itself was **not** run on
Mimir, and must not be reported as run until MA3 runs it on purpleraider.

## 1. What it runs, in order

Parameterised at the top of `tools/run_x86_suite.sh` (override from the
environment if the Makefile moves). Names and lines are from the
Makefile at the base commit above:

| Order | Suite | Make target(s) | Makefile line(s) |
|---|---|---|---|
| 1 | core (+ contract smoke) | `test` | 169 |
| 2 | contract (standalone) | `test-c007` | 179 |
| 3 | ABI family | `test-e002`, `test-e003`, `test-e004`, `test-e005`, `test-e005-dyn`, `test-e006`, `test-e007`, `test-e008` | 302, 329, 354, 384, 393, 419, 457, 518 |

Notes: there is **no** `check` target and no separate core-only target
in this Makefile — `test` (line 169) is the core+contract battery
(`test_smoke`, `test_core`, `test_b007`, `test_c005`, `test_c006`,
`test_c007`, `test_c008`, `test_d004`). `test-c007` re-runs the
contract suite standalone so a contract failure is separable from a
core failure in the logs.

## 2. Gate checklist — caller judges, script does not

The script prints uptime, load (`/proc/loadavg`) and `MemAvailable`
(`/proc/meminfo`), then **refuses with exit 2** unless the caller
exports `MIMIRALLOC_GATES_OK=1`. The script never decides the box
is calm — you do, against these gates:

- [ ] Box has been up **>= 30 minutes** (read the printed uptime).
- [ ] Printed `MemAvailable` is **> 100 GiB** (purpleraider scale;
      Mimir's ~13 GiB would fail this gate — that is expected, this
      runbook is for purpleraider).
- [ ] Load is acceptable to you for a heavy build+test run
      (no numeric gate is imposed by the script; record your call).
- [ ] No other heavy run is holding or about to take the flock (§3).
- [ ] You are in a clean checkout of the intended commit on
      purpleraider; `git rev-parse HEAD` recorded.

Only then:

```sh
cd <mimiralloc checkout on purpleraider>
MIMIRALLOC_GATES_OK=1 sh tools/run_x86_suite.sh
```

## 3. Flock — one heavy run box-wide

The script re-execs itself under:

```
flock ~/src/.gufo-sr-gpu.lock
```

(`LOCK_FILE` defaults to `$HOME/src/.gufo-sr-gpu.lock`; override only
if the lock has genuinely moved.) This lock is **shared with the Ugla
memory campaign** — it is a box-wide mutex for heavy runs, not a
MimirAlloc-private lock. If `flock` blocks, another heavy run is in
progress: wait, do not delete the lock file, do not run a second copy
unlocked, and do not kill the other campaign's run.

## 4. Where results land

```
results/x86-suite/<UTC timestamp>/
    environment.txt   host, stamp, uptime, load, MemAvailable,
                      lock file, target list
    summary.txt       one line per target: PASS/FAIL + exit code + log
    test.log          full log of the core target (make test)
    test-c007.log     full log of the contract target
    test-e002.log ... test-e008.log   full log per ABI target
```

The same summary table is printed to stdout. Overall script exit is
`0` only if every target exited 0, `1` if any target failed, `2` for
gate refusal / setup failure (no flock, unreadable environment).
Every target is attempted even if an earlier one fails — a partial
red run still yields complete evidence for the remaining suites.

## 5. Pairing x86-64 results with the ARM64 recorded runs

The ARM64 reference runs live in the repo as:

```
tests/abi/recorded_run_<slice>.txt        e.g. recorded_run_e002.txt,
                                          recorded_run_e003.txt, ...
                                          recorded_run_e008.txt,
                                          recorded_run_m002.txt, ...
tests/abi/recorded_run_z13_<slice>.txt    e.g. recorded_run_z13_z074.txt
tests/recorded_run_<slice>.txt            top-level recorded runs
```

Pairing procedure, per ABI target:

1. Map target -> recorded file by slice id: `test-e002` pairs with
   `tests/abi/recorded_run_e002.txt`, `test-e003` with
   `recorded_run_e003.txt`, and so on through `test-e008`.
2. Compare outcome (pass/fail and the test's own counters/verdict
   lines), not raw byte identity: host, compiler, timestamps, paths
   and addresses legitimately differ between ARM64 and x86-64.
3. For core/contract (`test`, `test-c007`) there is no per-target
   recorded_run file in `tests/abi/`; pair against the ARM64 suite
   verdict recorded for that slice / the `make test` battery, and
   say so explicitly in the MA3 report rather than inventing a file.
4. In the MA3 report, present a two-column table: ARM64 recorded
   result vs x86-64 result (from `summary.txt`), per target, with
   any divergence quoted from the x86 log.
5. Do **not** overwrite any `recorded_run_*.txt` with x86 output.
   x86 results land only under `results/x86-suite/<timestamp>/`
   (and in MA3's report) unless Volmarr orders a new recorded-run
   naming for x86.

## 6. Honest-failure rule

**A red suite is evidence, banked as-is.**

- Never re-run a failing target until it goes green and then report
  only the green run as the result.
- Never edit a log, trim a failure out of `summary.txt`, or drop a
  failing target from `ABI_TARGETS` to make the table pass.
- Bank the full timestamped results directory exactly as produced,
  report the failing target(s) with their exit codes, and quote the
  first real failure from the log.
- A re-run is legitimate only as a *new, additional* run (new
  timestamp, e.g. after a fix is committed) — both runs are reported,
  in order, with what changed between them.

## 7. Dry-check proof (Mimir, 2026-12-19 — refusal, not a suite run)

On Mimir: `sh -n tools/run_x86_suite.sh` exited **0** (syntax OK).
Running the script **without** the gates flag refused, as designed:

```
$ env -u MIMIRALLOC_GATES_OK sh tools/run_x86_suite.sh
=== MimirAlloc x86-64 neighbour suite -- gate readings ===
host:        purpleviking1
date:        2026-12-19T05:01:23Z
uptime:       00:01:23 up 18:22,  2 users,  load average: 4.37, 3.18, 2.32
loadavg:     4.37 3.18 2.32 4/588 1560742
MemAvailable: 13182144 kB
gates (caller-judged): uptime >= 30 min AND MemAvailable > 100 GiB
===========================================================
REFUSED: MIMIRALLOC_GATES_OK is not set to 1.
This script does not decide the box is calm. Read the
readings above against the gates; if and only if they
pass, re-run as:  MIMIRALLOC_GATES_OK=1 sh tools/run_x86_suite.sh
(exit code: 2)
```

That is the complete dry-check. The suite was **not** run on Mimir,
and no x86-64 result exists until MA3 runs §2 on purpleraider.
