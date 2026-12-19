#!/bin/sh
# MimirAlloc proof battery harness (MA3, 2026-12-18)
#
# Builds and runs the project's full test battery and emits a
# CANONICAL results file that can be compared line-by-line
# across architectures (aarch64 / x86-64 / any other).
#
# Design notes live in proof/README-harness.md. Short version:
#   * The battery is DISCOVERED from the Makefile, not hardcoded:
#     every top-level `test` / `test-*` target, sorted with
#     LC_ALL=C. New test targets join the battery automatically;
#     no target is silently excluded (see --exclude / BATTERY_EXCLUDE
#     for an explicit, caller-owned exclusion).
#   * Targets run SEQUENTIALLY, one `make` at a time: they all
#     share the same build directories (build/, build-debug/,
#     build-hardened/), so parallel runs would race.
#   * One sorted line per test:  name <TAB> verdict [<TAB> detail]
#     Verdicts: PASS / FAIL / SKIP. FAIL detail is the exit code
#     plus the first failure-looking output line, normalized.
#     SKIP is decided from the suite's RESULT/verdict line, NOT
#     from per-case skip lines: a suite may print per-case
#     'SKIP <case> ...' lines (test_c007 prints 70) yet end with
#     'RESULT: PASS' -- that suite is a PASS. SKIP is reserved
#     for a target with NO RESULT line whose output reports
#     SKIPPED / not-on-PATH (a genuine environment skip, e.g. a
#     tool-guarded target exiting 0). [Fix for the defect found
#     by W11R's determinism proof: the old rule classified any
#     target with any SKIPPED line as SKIP, losing PASS/FAIL
#     discrimination for suites with per-case skips.]
#   * Normalization (applied to every detail line): repo path,
#     $HOME, hex addresses, timings/durations, ISO timestamps and
#     PIDs are replaced with placeholders; whitespace is collapsed;
#     the line is truncated to 200 chars. Raw timings and paths
#     therefore never leak into verdict lines.
#   * The header `date:` line is the COMMIT date of HEAD, not the
#     wall clock, so two runs of the same commit on the same arch
#     produce a byte-identical file (modulo a test genuinely
#     changing verdict). Override with BATTERY_DATE if a wall
#     clock stamp is ever wanted instead.
#   * Arch-portable by construction: no arch names, no machine
#     names, no IP addresses and no absolute tool paths are baked
#     in. Tools (make, cc, git, timeout) are found on PATH; the
#     repo root is derived from this script's own location.
#
# Usage:
#   proof/run-battery.sh [--output FILE] [--timeout SECONDS]
#                        [--only REGEX] [--exclude REGEX]
#                        [--keep-logs DIR] [--clean] [--dry-run]
#   proof/run-battery.sh --list        # print discovered targets
#
# Environment overrides: BATTERY_OUTPUT, BATTERY_TIMEOUT,
# BATTERY_ONLY, BATTERY_EXCLUDE, BATTERY_DATE, CC, MAKE.
#
# Exit code: 0 = no FAIL, 1 = at least one FAIL, 2 = harness error.

set -u
export LC_ALL=C

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
REPO_ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
cd "$REPO_ROOT" || exit 2

[ -f Makefile ] || { echo "run-battery: no Makefile in $REPO_ROOT" >&2; exit 2; }

MAKE=${MAKE:-make}
CC=${CC:-cc}
OUTPUT=${BATTERY_OUTPUT:-"$REPO_ROOT/proof/battery-results.txt"}
TIMEOUT=${BATTERY_TIMEOUT:-900}
ONLY=${BATTERY_ONLY:-}
EXCLUDE=${BATTERY_EXCLUDE:-}
KEEP_LOGS=
DO_CLEAN=0
DRY_RUN=0
LIST_ONLY=0

while [ $# -gt 0 ]; do
  case "$1" in
    -o|--output) OUTPUT=$2; shift 2 ;;
    --timeout) TIMEOUT=$2; shift 2 ;;
    --only) ONLY=$2; shift 2 ;;
    --exclude) EXCLUDE=$2; shift 2 ;;
    --keep-logs) KEEP_LOGS=$2; shift 2 ;;
    --clean) DO_CLEAN=1; shift ;;
    --dry-run) DRY_RUN=1; shift ;;
    --list) LIST_ONLY=1; shift ;;
    -h|--help) sed -n '2,$p' "$0" | grep '^#' | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "run-battery: unknown argument: $1" >&2; exit 2 ;;
  esac
done

command -v "$MAKE" >/dev/null 2>&1 || { echo "run-battery: $MAKE not on PATH" >&2; exit 2; }

# --- discover the battery -------------------------------------------
# Top-level make targets named `test` or `test-*`. grep -o keeps this
# independent of recipe contents; sort -u gives the canonical order.
TARGETS=$(grep -oE '^test[A-Za-z0-9_-]*:' Makefile | tr -d ':' | sort -u)
[ -n "$ONLY" ] && TARGETS=$(printf '%s\n' "$TARGETS" | grep -E "$ONLY" || true)
[ -n "$EXCLUDE" ] && TARGETS=$(printf '%s\n' "$TARGETS" | grep -vE "$EXCLUDE" || true)
[ -n "$TARGETS" ] || { echo "run-battery: no test targets discovered" >&2; exit 2; }

if [ "$LIST_ONLY" -eq 1 ]; then
  printf '%s\n' "$TARGETS"
  exit 0
fi
if [ "$DRY_RUN" -eq 1 ]; then
  echo "run-battery: dry-run: repo=$REPO_ROOT arch=$(uname -m) timeout=${TIMEOUT}s"
  printf '%s\n' "$TARGETS" | sed 's/^/run-battery: would run: make /'
  exit 0
fi

# --- normalization ----------------------------------------------------
normalize() {
  printf '%s' "$1" | sed -E \
    -e "s|$REPO_ROOT|.|g" \
    -e "s|$HOME|~|g" \
    -e 's/0x[0-9a-fA-F]+/0xADDR/g' \
    -e 's/[0-9]{4}-[0-9]{2}-[0-9]{2}[T ][0-9:.]+([+-][0-9:]+|Z)?/<DATE>/g' \
    -e 's/[0-9]+(\.[0-9]+)?[[:space:]]*(ns|us|ms|secs|sec|s|min|h)\b/<TIME>/g' \
    -e 's/\b(pid|PID)[= ]*[0-9]+/\1=<PID>/g' \
    -e 's/[[:space:]]+/ /g' \
    -e 's/^ //; s/ $//' | cut -c1-200
}

first_line() { # first_line <file> <grep-pattern>
  grep -iE "$2" "$1" 2>/dev/null | head -n 1
}
last_line() {
  grep -v '^[[:space:]]*$' "$1" 2>/dev/null | tail -n 1
}

# --- run --------------------------------------------------------------
WORK=$(mktemp -d "${TMPDIR:-/tmp}/mimiralloc-battery.XXXXXX") || exit 2
trap 'rm -rf "$WORK"' EXIT INT TERM
LINES="$WORK/lines.txt"; : > "$LINES"
[ -n "$KEEP_LOGS" ] && mkdir -p "$KEEP_LOGS"

if [ "$DO_CLEAN" -eq 1 ]; then
  "$MAKE" --no-print-directory clean >/dev/null 2>&1 || true
fi

HAVE_TIMEOUT=0
command -v timeout >/dev/null 2>&1 && HAVE_TIMEOUT=1

NPASS=0; NFAIL=0; NSKIP=0; NTOTAL=0
for t in $TARGETS; do
  NTOTAL=$((NTOTAL + 1))
  LOG="$WORK/$t.log"
  if [ "$HAVE_TIMEOUT" -eq 1 ]; then
    timeout "$TIMEOUT" "$MAKE" --no-print-directory "$t" >"$LOG" 2>&1
  else
    "$MAKE" --no-print-directory "$t" >"$LOG" 2>&1
  fi
  rc=$?
  [ -n "$KEEP_LOGS" ] && cp "$LOG" "$KEEP_LOGS/$t.log"
  if [ "$rc" -eq 0 ]; then
    # Verdict line first: a RESULT: PASS/FAIL decides the verdict
    # even when per-case SKIP lines are present (see header).
    result_line=$(first_line "$LOG" 'RESULT:[[:space:]]*(PASS|FAIL)')
    if printf '%s' "$result_line" | grep -qiE 'RESULT:[[:space:]]*FAIL'; then
      printf '%s\tFAIL\texit=%s %s\n' "$t" "$rc" "$(normalize "$result_line")" >> "$LINES"
      NFAIL=$((NFAIL + 1))
    elif [ -n "$result_line" ]; then
      printf '%s\tPASS\n' "$t" >> "$LINES"
      NPASS=$((NPASS + 1))
    else
      # No RESULT line: only now may SKIPPED / not-on-PATH mark a
      # genuine environment SKIP; otherwise the target passed.
      skip_line=$(first_line "$LOG" 'SKIPPED|not on PATH')
      if [ -n "$skip_line" ]; then
        printf '%s\tSKIP\t%s\n' "$t" "$(normalize "$skip_line")" >> "$LINES"
        NSKIP=$((NSKIP + 1))
      else
        printf '%s\tPASS\n' "$t" >> "$LINES"
        NPASS=$((NPASS + 1))
      fi
    fi
  else
    fail_line=$(first_line "$LOG" 'FAIL|error|assert|segmentation|abort|core dumped')
    [ -n "$fail_line" ] || fail_line=$(last_line "$LOG")
    [ -n "$fail_line" ] || fail_line="(no output)"
    printf '%s\tFAIL\texit=%s %s\n' "$t" "$rc" "$(normalize "$fail_line")" >> "$LINES"
    NFAIL=$((NFAIL + 1))
  fi
done

# --- header + canonical file -----------------------------------------
ARCH=$(uname -m)
OS=$(uname -s)
KERNEL=$(uname -r)
if git rev-parse HEAD >/dev/null 2>&1; then
  COMMIT=$(git rev-parse HEAD)
  CDATE=$(git log -1 --format=%cI 2>/dev/null || printf 'unknown')
else
  COMMIT=unknown; CDATE=unknown
fi
DATE=${BATTERY_DATE:-$CDATE}
CC_VER=$("$CC" --version 2>/dev/null | head -n 1); [ -n "$CC_VER" ] || CC_VER=unknown
MAKE_VER=$("$MAKE" --version 2>/dev/null | head -n 1); [ -n "$MAKE_VER" ] || MAKE_VER=unknown

OUT_TMP="$WORK/results.txt"
{
  printf '# mimiralloc-battery: v1\n'
  printf '# arch: %s\n' "$ARCH"
  printf '# os: %s\n' "$OS"
  printf '# kernel: %s\n' "$KERNEL"
  printf '# commit: %s\n' "$COMMIT"
  printf '# date: %s\n' "$DATE"
  printf '# toolchain-cc: %s\n' "$(normalize "$CC_VER")"
  printf '# toolchain-make: %s\n' "$(normalize "$MAKE_VER")"
  printf '# summary: pass=%s fail=%s skip=%s total=%s\n' "$NPASS" "$NFAIL" "$NSKIP" "$NTOTAL"
  sort "$LINES"
} > "$OUT_TMP"

mkdir -p "$(dirname -- "$OUTPUT")"
cp "$OUT_TMP" "$OUTPUT"
echo "run-battery: wrote $OUTPUT (pass=$NPASS fail=$NFAIL skip=$NSKIP total=$NTOTAL)"
[ "$NFAIL" -eq 0 ] && exit 0 || exit 1
