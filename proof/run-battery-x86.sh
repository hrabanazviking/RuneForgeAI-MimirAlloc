#!/usr/bin/env bash
# MimirAlloc x86-64 PROOF BATTERY runner (MA3 / W13)
# Usage: run-battery-x86.sh [BRANCH] [REMOTE]
#   BRANCH  optional git branch to fetch+checkout before running
#           (default: run at current HEAD, no checkout)
#   REMOTE  git remote for fetch/poll (default: github)
# Gates (all must pass, checked before the run, re-checked under lock):
#   uptime >= 1800 s; MemAvailable > 100 GiB; load1 < nproc (calm)
# The whole battery runs holding flock on ~/src/.gufo-sr-gpu.lock
# (shared with the Ugla campaign: one heavy run box-wide).
# Writes proof/x86-64-results-<shortcommit>.txt + a full run log.
set -u
cd "$(dirname "$0")/.." || exit 10
BRANCH="${1:-}"
REMOTE="${2:-github}"
LOCK="$HOME/src/.gufo-sr-gpu.lock"
BINARIES="test_smoke test_core test_b007 test_c005 test_c006 test_c007 test_c008 test_d004"

gate_check() {
  UP=$(cut -d. -f1 /proc/uptime)
  MEMKB=$(awk '/MemAvailable/{print $2}' /proc/meminfo)
  LOAD1=$(awk '{print $1}' /proc/loadavg)
  NPROC=$(nproc)
  echo "gate: uptime_s=$UP (need >=1800)"
  echo "gate: MemAvailable_kB=$MEMKB (need >104857600)"
  echo "gate: load1=$LOAD1 nproc=$NPROC (need load1 < nproc)"
  [ "$UP" -ge 1800 ] || { echo "GATE FAIL: uptime"; return 1; }
  [ "$MEMKB" -gt 104857600 ] || { echo "GATE FAIL: MemAvailable"; return 1; }
  awk -v l="$LOAD1" -v n="$NPROC" 'BEGIN{exit !(l<n)}' || { echo "GATE FAIL: load"; return 1; }
  echo "gate: ALL PASS"
  return 0
}

gate_check || exit 3

# Take the box-wide heavy-run lock for the whole battery (non-blocking:
# if Ugla holds it, we fail honestly instead of piling on).
exec 9>"$LOCK"
if ! flock -n 9; then echo "LOCK BUSY: $LOCK held by another heavy run"; exit 4; fi
echo "lock: held on $LOCK"
gate_check || exit 3

if [ -n "$BRANCH" ]; then
  echo "fetch: $REMOTE $BRANCH"
  git fetch "$REMOTE" "$BRANCH" || exit 5
  git checkout -f FETCH_HEAD || exit 5
  git checkout -B yrsa/ma3-x86-run FETCH_HEAD 2>/dev/null || true
fi

COMMIT=$(git rev-parse HEAD)
SHORT=$(git rev-parse --short=12 HEAD)
ARCH=$(uname -m)
RESULTS="proof/x86-64-results-$SHORT.txt"
LOG="proof/x86-64-run-$SHORT.log"
{
  echo "# MimirAlloc x86-64 proof battery — MA3/W13"
  echo "arch: $ARCH"
  echo "commit: $COMMIT"
  echo "branch-param: ${BRANCH:-<current HEAD>}"
  echo "date: $(date -Is)"
  echo "host: $(hostname)"
  echo "gcc: $(gcc --version | head -1)"
  echo "clang: $(clang --version | head -1)"
  echo "make: $(make --version | head -1)"
  echo "cmake: $(cmake --version | head -1)"
  echo "uptime_s: $(cut -d. -f1 /proc/uptime)"
  echo "MemAvailable_kB: $(awk '/MemAvailable/{print $2}' /proc/meminfo)"
  echo "loadavg: $(cat /proc/loadavg)"
} > "$RESULTS"

# Canonical battery: make clean && make test (full log kept).
make clean >>"$LOG" 2>&1
make test >>"$LOG" 2>&1
MAKE_EXIT=$?
echo "make_test_exit: $MAKE_EXIT" >> "$RESULTS"

# Per-binary exit codes + CHECKS lines (binaries already built by make test).
TOTAL_RUN=0; TOTAL_FAIL=0
for b in $BINARIES; do
  OUT=$("./build/$b" 2>&1); EX=$?
  LINE=$(printf '%s\n' "$OUT" | grep -E 'CHECKS:' | tail -1)
  [ -z "$LINE" ] && LINE=$(printf '%s\n' "$OUT" | grep -iE 'checks' | tail -1)
  echo "$b: exit=$EX | $LINE" >> "$RESULTS"
  R=$(printf '%s' "$LINE" | sed -n 's/.*CHECKS: *\([0-9][0-9]*\) run.*/\1/p')
  F=$(printf '%s' "$LINE" | sed -n 's/.*run, *\([0-9][0-9]*\) failed.*/\1/p')
  [ -n "$R" ] && TOTAL_RUN=$((TOTAL_RUN + R))
  [ -n "$F" ] && TOTAL_FAIL=$((TOTAL_FAIL + F))
done
echo "TOTAL (summed per-binary): CHECKS: $TOTAL_RUN run, $TOTAL_FAIL failed" >> "$RESULTS"

# Known ARM64 failure candidate, run standalone for comparison:
make test-g008 >>"$LOG" 2>&1
G008_EXIT=$?
G008_LINE=$(./build/test_g008 build/libmimiralloc.so 2>&1 | grep -E 'load-unload:' | tail -1)
echo "test_g008: make_exit=$G008_EXIT | $G008_LINE" >> "$RESULTS"

echo "results written: $RESULTS (make_test_exit=$MAKE_EXIT)"
cat "$RESULTS"
