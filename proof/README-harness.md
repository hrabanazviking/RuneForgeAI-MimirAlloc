# Proof battery harness — notes (MA3)

`proof/run-battery.sh` is the portable harness for the MimirAlloc
x86-64 proof battery (crew MA3, 2026-12-18): it runs the project's
full test battery on the host it is invoked on and writes a
canonical results file that can be compared line-by-line against a
run on another architecture (the ARM64 baseline on Mimir vs. the
x86-64 run on purpleraider).

This file is harness documentation only. It does not replace, and
does not modify, the repository `README.md`.

## Usage

```sh
proof/run-battery.sh                 # full battery, default output
proof/run-battery.sh --list          # discovered targets, one per line
proof/run-battery.sh --dry-run       # show what would run, run nothing
proof/run-battery.sh --only 'test-z07' --output /tmp/one-arch.txt
proof/run-battery.sh --timeout 600 --keep-logs proof/logs
```

Default output: `proof/battery-results.txt` in the repo.
Exit code: `0` = no FAIL, `1` = at least one FAIL, `2` = harness error.
Environment overrides: `BATTERY_OUTPUT`, `BATTERY_TIMEOUT` (seconds
per target, default 900), `BATTERY_ONLY`, `BATTERY_EXCLUDE`,
`BATTERY_DATE`, plus the usual `CC` / `MAKE`.

## What counts as "the full battery"

The battery is **discovered from the Makefile at run time**, not
hardcoded in the harness: every top-level target named `test` or
`test-*`, deduplicated and sorted under `LC_ALL=C`. At the commit
this harness was authored against (`6e327086`) that is 90 targets,
including the aggregate `make test`, the debug/hardened flavours
(`test-debug`, `test-j005`, `test-j008`) and the standalone
Z-series runners that shell out to `tests/**/run_*.sh`.

Consequences, by design:

- A new `test-*` target joins the battery automatically; the two
  architectures can only drift if their commits differ, and the
  header records the commit.
- **No target is silently excluded.** Environment-gated targets
  stay in and report honestly: a target that prints a `SKIPPED` /
  `not on PATH` line and exits 0 (e.g. the Mojo-guarded
  `test-f004-mojo` on a host without Mojo) is recorded as `SKIP`
  with that line, not as a fake `PASS`. A target whose
  prerequisites are absent and which therefore fails is recorded
  as `FAIL` with its first failure line — that difference between
  hosts is exactly what the proof battery exists to surface.
- If a comparison run genuinely needs a subset, the caller names
  it explicitly (`--only` / `--exclude`, or the `BATTERY_*`
  equivalents) and that choice belongs to the run, never to a
  default buried in the harness.
- Benchmark targets (`bench-*`, `probe-*`) are not tests and are
  not discovered; several are however exercised indirectly by
  the `test-*` targets that depend on them.

## Canonical results format (v1)

```
# mimiralloc-battery: v1
# arch: aarch64
# os: Linux
# kernel: <uname -r>
# commit: <full git HEAD hash>
# date: <commit date of HEAD, ISO-8601>
# toolchain-cc: <cc --version, first line, normalized>
# toolchain-make: <make --version, first line, normalized>
# summary: pass=N fail=N skip=N total=N
test            PASS
test-c007       PASS
test-z086       FAIL    exit=2 make: *** [Makefile:...: test-z086] Error 1
```

(The lines above are illustrative and space-aligned for reading;
the real file is TAB-separated, one line per test, sorted under
`LC_ALL=C`.)

- One line per test: `name <TAB> verdict [<TAB> detail]`.
  Verdicts are exactly `PASS`, `FAIL` or `SKIP`.
- `FAIL` detail is `exit=<rc>` plus the first output line matching
  `FAIL|error|assert|segmentation|abort|core dumped`
  (case-insensitive), or the last non-empty output line if none
  matches. `SKIP` detail is the skip line itself.
- **Normalization**, applied to every detail line and to the
  toolchain header lines: the repo-root path and `$HOME` are
  replaced, hex addresses become `0xADDR`, ISO timestamps become
  `<DATE>`, durations (`12.3 ms`, `4 s`, ...) become `<TIME>`,
  PIDs become `<PID>`, whitespace runs collapse to one space, and
  the line is truncated to 200 characters. Timings, paths and
  addresses therefore never make two otherwise-identical runs
  differ.
- **The header `date:` is the commit date of HEAD, not wall-clock
  time.** Two runs of the same commit on the same architecture
  therefore produce a byte-identical results file unless a test
  genuinely changes verdict. Set `BATTERY_DATE` only if a
  wall-clock stamp is deliberately wanted.
- Header lines other than the test lines are expected to differ
  across architectures (`arch:`, `kernel:`, `toolchain-*:`).

## Comparing two architectures

```sh
# on Mimir (aarch64) and on purpleraider (x86-64), same commit:
proof/run-battery.sh --output proof/battery-results-$(uname -m).txt

# test-line comparison (headers intentionally differ):
diff <(grep -v '^#' battery-results-aarch64.txt) \
     <(grep -v '^#' battery-results-x86_64.txt)
```

An empty diff means the two architectures agree on every test
verdict and every normalized failure detail.

## Portability and house rules

- POSIX `sh`; only `make`, `cc`, `git`, `grep`, `sed`, `sort`,
  `timeout` (optional — the harness still runs without it) are
  assumed, all found on `PATH`. The repo root is derived from the
  script's own location, so the same file runs unchanged from any
  checkout on `aarch64`, `x86_64` or elsewhere.
- No hardcoded IP addresses, host names, arch names or absolute
  tool paths. No Docker. No services or timers: the harness is a
  plain foreground process and leaves nothing running.
- Targets run **sequentially**: they share `build/`,
  `build-debug/` and `build-hardened/`, so parallel `make`
  invocations would race. Per-target wall time is bounded by
  `--timeout` (default 900 s, matching the baseline runs).
- Raw per-test output is discarded unless `--keep-logs DIR` is
  given; the canonical file is the comparison artifact.
- `--clean` runs `make clean` first. It is off by default so a
  harness run can share a warm build tree with neighbouring work;
  a from-scratch proof run should pass `--clean` (and say so).

## Authoring / verification note

Authored on Mimir (aarch64) in worktree `~/mimiralloc-ma3-w3`,
branch `yrsa/ma3-battery-harness`, from `origin/main` at
`6e327086`. At authoring time the ARM64 baseline run (crew MA3
W2) held the machine's heavy slot, so this harness was verified
with `sh -n`, `--list` and `--dry-run` only — no live battery run
was started from this slice. The first live runs are the baseline
and x86-64 proof runs themselves.
