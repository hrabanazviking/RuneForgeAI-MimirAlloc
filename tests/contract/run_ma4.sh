#!/usr/bin/env bash
# MA4 contract runner (W12): budget arena + state-page
# pool + KV host-spill arena suites.
# Builds the three contract suites against the production
# library OBJECTS (test-only static link, the shape every
# internal surface in this tree uses), runs them, and
# proves the packaging gate (W7 Q7 default): the MA4
# surface is NOT a public symbol of libmimiralloc.so -
# nm -D shows no mimir_arena_* / mimir_pagepool_* /
# mimir_region_* / mimir_spill_* name.
# NOT part of `make test`; the standing gate
# (scripts/z13/run_gate.sh) is untouched by this slice.
#
# House gate for this campaign: builds/test runs on the
# Pi are serialised box-wide through ~/ma4-build.lock
# (flock -w 600). This script takes the lock itself.
# Expected on a tree WITHOUT the MA4 implementation
# (the state at W12 banking time): each suite prints
# "surface: absent", its regression leg passes, every
# planned surface check is recorded FAILED, RESULT: FAIL,
# exit 1 - honestly not-yet-runnable, never green.
# Expected once W9/W10/W11 land: surface: present,
# 0 failed, RESULT: PASS, exit 0, NM-PROOF: PASS.
if [ -z "${MA4_FLOCKED:-}" ]; then
  exec flock -w 600 "$HOME/ma4-build.lock" env MA4_FLOCKED=1 bash "$0" "$@"
fi
set -u
cd "$(dirname "$0")/../.."
mkdir -p build hidden_files
LOG=hidden_files/ma4_contract_run.log
{
  echo "# MA4 contract run: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
  echo "# host: $(uname -a)"
  echo "# head: $(git rev-parse HEAD)"
  echo "# loadavg: $(cat /proc/loadavg)"
  grep -E 'MemAvailable' /proc/meminfo | sed 's/^/# /'
} > "$LOG"
make build/mimir_alloc.o build/mimir_core.o build/mimir_platform.o >> "$LOG" 2>&1 || { echo "BUILD FAILED (library objects)" | tee -a "$LOG"; exit 2; }
OVERALL=0
for suite in arena pagepool kvspill; do
  cc -std=c11 -Wall -Wextra -Werror -pthread -Iinclude -Isrc -Itests/contract -O2 -c tests/contract/test_ma4_${suite}_contract.c -o build/test_ma4_${suite}_contract.o >> "$LOG" 2>&1 || { echo "BUILD FAILED (contract suite ${suite})" | tee -a "$LOG"; exit 2; }
  cc -std=c11 -Wall -Wextra -Werror -pthread -Iinclude -Isrc -O2 build/mimir_alloc.o build/mimir_core.o build/mimir_platform.o build/test_ma4_${suite}_contract.o -o build/test_ma4_${suite}_contract >> "$LOG" 2>&1 || { echo "BUILD FAILED (link ${suite})" | tee -a "$LOG"; exit 2; }
  echo "# --- suite: ${suite} ---" >> "$LOG"
  ./build/test_ma4_${suite}_contract >> "$LOG" 2>&1
  RC=$?
  echo "# ${suite} exit code: $RC" >> "$LOG"
  if [ "$RC" -ne 0 ]; then OVERALL=1; fi
done
make lib >> "$LOG" 2>&1 || { echo "BUILD FAILED (shared library)" | tee -a "$LOG"; exit 2; }
EXPORTS=$(nm -D --defined-only build/libmimiralloc.so | grep -c ' T ')
MA4EXP=$(nm -D --defined-only build/libmimiralloc.so | grep -cE 'mimir_(arena|pagepool|region|spill)_' || true)
echo "# nm -D defined T exports: $EXPORTS" >> "$LOG"
echo "# nm -D MA4-surface exports: $MA4EXP (expected 0)" >> "$LOG"
if [ "$MA4EXP" -eq 0 ]; then
  echo "NM-PROOF: PASS (MA4 surface is not a public symbol)" >> "$LOG"
  NMRC=0
else
  echo "NM-PROOF: FAIL" >> "$LOG"
  NMRC=1
fi
cat "$LOG"
cp "$LOG" tests/contract/recorded_run_ma4.txt
if [ "$OVERALL" -ne 0 ]; then exit $OVERALL; fi
exit $NMRC
