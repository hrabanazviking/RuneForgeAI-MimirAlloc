#!/bin/sh
# run_x86_suite.sh -- x86-64 neighbour-suite runner for MimirAlloc (MA3)
#
# Staged by MA2/W17 on Mimir (ARM64); to be EXECUTED by MA3 on
# purpleraider (x86-64) only. See tools/RUNBOOK_X86_SUITE.md.
#
# This script does NOT decide that the box is calm. It prints the
# gate readings (uptime, load, MemAvailable) and refuses to run
# (exit 2) unless the caller -- a human / coordinator who has read
# the readings against the gates -- confirms by exporting
# MIMIRALLOC_GATES_OK=1. Gates: uptime >= 30 min, MemAvailable
# > 100 GiB. See the runbook gate checklist.
#
# POSIX sh. No Docker. No hardcoded IP addresses. No service is
# installed or left running by this script.

set -u

# ----------------------------------------------------------------
# Parameterised Makefile targets -- names as they exist in the
# Makefile at remote main 6e327086500ea8aa1cd0850d82373f3cd6ffab7b.
# Override any of these from the environment if the Makefile moves.
#
#   CORE_TARGET      "test"        Makefile line 169:
#                    test: $(BUILD)/test_smoke $(BUILD)/test_core
#                    $(BUILD)/test_b007 $(BUILD)/test_c005
#                    $(BUILD)/test_c006 $(BUILD)/test_c007
#                    $(BUILD)/test_c008 $(BUILD)/test_d004
#                    (core suite: tests/core/ + contract smoke;
#                     there is no separate "check" target and no
#                     separate core-only target in this Makefile)
#   CONTRACT_TARGET  "test-c007"   Makefile line 179:
#                    test-c007: $(BUILD)/test_c007
#                    (contract suite standalone: tests/contract/)
#   ABI_TARGETS      Makefile lines: test-e002 302, test-e003 329,
#                    test-e004 354, test-e005 384, test-e005-dyn 393,
#                    test-e006 419, test-e007 457, test-e008 518
#                    (ABI suite family: tests/abi/)
# ----------------------------------------------------------------
CORE_TARGET=${CORE_TARGET:-test}
CONTRACT_TARGET=${CONTRACT_TARGET:-test-c007}
ABI_TARGETS=${ABI_TARGETS:-"test-e002 test-e003 test-e004 test-e005 test-e005-dyn test-e006 test-e007 test-e008"}
MAKE=${MAKE:-make}
LOCK_FILE=${LOCK_FILE:-"$HOME/src/.gufo-sr-gpu.lock"}
RESULTS_BASE=${RESULTS_BASE:-results/x86-suite}

# Repo root = parent of this script's tools/ directory.
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
REPO_ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
cd "$REPO_ROOT" || { echo "ERROR: cannot cd to repo root $REPO_ROOT" >&2; exit 2; }

# ----------------------------------------------------------------
# Gate readings -- printed always, judged by the caller, never
# by this script.
# ----------------------------------------------------------------
echo "=== MimirAlloc x86-64 neighbour suite -- gate readings ==="
echo "host:        $(hostname 2>/dev/null || echo unknown)"
echo "date:        $(date -u '+%Y-%m-%dT%H:%M:%SZ' 2>/dev/null || date)"
if command -v uptime >/dev/null 2>&1; then
    echo "uptime:      $(uptime)"
else
    echo "uptime:      UNAVAILABLE (no uptime command)"
fi
if [ -r /proc/loadavg ]; then
    echo "loadavg:     $(cat /proc/loadavg)"
else
    echo "loadavg:     UNAVAILABLE (no /proc/loadavg)"
fi
if [ -r /proc/meminfo ]; then
    MEMAVAIL=$(awk '/^MemAvailable:/ {print $2, $3}' /proc/meminfo)
    echo "MemAvailable: $MEMAVAIL"
else
    echo "MemAvailable: UNAVAILABLE (no /proc/meminfo)"
fi
echo "gates (caller-judged): uptime >= 30 min AND MemAvailable > 100 GiB"
echo "==========================================================="

if [ "${MIMIRALLOC_GATES_OK:-}" != "1" ]; then
    echo "REFUSED: MIMIRALLOC_GATES_OK is not set to 1." >&2
    echo "This script does not decide the box is calm. Read the" >&2
    echo "readings above against the gates; if and only if they" >&2
    echo "pass, re-run as:  MIMIRALLOC_GATES_OK=1 sh tools/run_x86_suite.sh" >&2
    exit 2
fi

# ----------------------------------------------------------------
# Flock -- one heavy run box-wide. The lock file is shared with
# the Ugla memory campaign: ~/src/.gufo-sr-gpu.lock
# Re-exec the whole suite under flock(1) exactly once.
# ----------------------------------------------------------------
if [ "${MIMIRALLOC_UNDER_FLOCK:-}" != "1" ]; then
    command -v flock >/dev/null 2>&1 || { echo "ERROR: flock(1) not found" >&2; exit 2; }
    LOCK_DIR=$(dirname -- "$LOCK_FILE")
    mkdir -p "$LOCK_DIR" || { echo "ERROR: cannot create $LOCK_DIR" >&2; exit 2; }
    echo "Acquiring flock: $LOCK_FILE"
    exec flock "$LOCK_FILE" env MIMIRALLOC_UNDER_FLOCK=1 MIMIRALLOC_GATES_OK=1 "$0" "$@"
fi
echo "Running under flock: $LOCK_FILE"

# ----------------------------------------------------------------
# Results directory -- timestamped, one log per target.
# ----------------------------------------------------------------
STAMP=$(date -u '+%Y%m%dT%H%M%SZ')
RESULTS_DIR="$RESULTS_BASE/$STAMP"
mkdir -p "$RESULTS_DIR" || { echo "ERROR: cannot create $RESULTS_DIR" >&2; exit 2; }
RESULTS_DIR_ABS=$(CDPATH= cd -- "$RESULTS_DIR" && pwd)
echo "results dir: $RESULTS_DIR_ABS"
{
    echo "host: $(hostname 2>/dev/null || echo unknown)"
    echo "stamp_utc: $STAMP"
    echo "uptime: $(uptime 2>/dev/null || echo UNAVAILABLE)"
    echo "loadavg: $(cat /proc/loadavg 2>/dev/null || echo UNAVAILABLE)"
    echo "MemAvailable: $(awk '/^MemAvailable:/ {print $2, $3}' /proc/meminfo 2>/dev/null || echo UNAVAILABLE)"
    echo "lock_file: $LOCK_FILE"
    echo "core_target: $CORE_TARGET"
    echo "contract_target: $CONTRACT_TARGET"
    echo "abi_targets: $ABI_TARGETS"
} > "$RESULTS_DIR/environment.txt"

SUMMARY_FILE="$RESULTS_DIR/summary.txt"
: > "$SUMMARY_FILE"
OVERALL=0

run_target() {
    _target=$1
    _log="$RESULTS_DIR/$_target.log"
    echo "--- running: $MAKE $_target  (log: $_log)"
    "$MAKE" "$_target" > "$_log" 2>&1
    _code=$?
    if [ "$_code" -eq 0 ]; then _status=PASS; else _status=FAIL; OVERALL=1; fi
    printf '%-16s %-6s exit=%s log=%s\n' "$_target" "$_status" "$_code" "$_log" | tee -a "$SUMMARY_FILE"
    return 0
}

# Order: core first, then contract, then ABI family in Makefile order.
run_target "$CORE_TARGET"
run_target "$CONTRACT_TARGET"
# Word-splitting of ABI_TARGETS is intentional (POSIX sh, target names have no spaces/globs).
# shellcheck disable=SC2086
for _t in $ABI_TARGETS; do
    run_target "$_t"
done

echo "=== summary ==="
cat "$SUMMARY_FILE"
echo "results dir: $RESULTS_DIR_ABS"
if [ "$OVERALL" -eq 0 ]; then
    echo "OVERALL: PASS (all targets exit 0)"
else
    echo "OVERALL: FAIL (at least one target non-zero -- bank the logs as-is; see runbook honest-failure rule)"
fi
exit "$OVERALL"
