#!/usr/bin/env bash
# MA4 contract runner (W12, reconciled by MA10-R6/W12-RECON):
# budget arena + state-page pool + KV host-spill arena suites,
# built against the LANDED W9/W10/W11 APIs
# (include/mimir_arena.h, include/mimir_pagepool.h,
# include/mimir_spill.h) and the production sources.
#
# The suites are no longer weak-symbol scaffold probes:
# they include the landed headers directly and link the
# landed implementation objects, so a missing or changed
# API fails the BUILD, and a behavioural regression fails
# the RUN - neither can pass silently.
#
# Packaging gate (W7 Q7): the MA4 integration surfaces are
# NOT public symbols of libmimiralloc.so - nm -D shows no
# mimir_arena_* / mimir_pagepool_* / mimir_region_* /
# mimir_spill_* / ma_pp_* name.
# NOT part of `make test`; also reachable via
# `make test-ma4-contract`.
#
# Serialised box-wide through /tmp/mimiralloc-build.lock
# (flock -w 600). This script takes the lock itself.
if [ -z "${MA4_FLOCKED:-}" ]; then
  exec flock -w 600 /tmp/mimiralloc-build.lock env MA4_FLOCKED=1 bash "$0" "$@"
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
CFLAGS="-std=c11 -Wall -Wextra -Werror -pthread -Iinclude -Isrc -O2"
make build/mimir_alloc.o build/mimir_core.o build/mimir_platform.o build/mimir_arena.o >> "$LOG" 2>&1 || { echo "BUILD FAILED (library objects)" | tee -a "$LOG"; exit 2; }
cc $CFLAGS -c src/pagepool/mimir_pagepool.c -o build/ma4_pagepool.o >> "$LOG" 2>&1 || { echo "BUILD FAILED (pagepool object)" | tee -a "$LOG"; exit 2; }
cc $CFLAGS -c src/spill/mimir_spill.c -o build/ma4_spill.o >> "$LOG" 2>&1 || { echo "BUILD FAILED (spill object)" | tee -a "$LOG"; exit 2; }
COREOBJS="build/mimir_alloc.o build/mimir_core.o build/mimir_platform.o"
OVERALL=0
run_suite() {
  suite=$1; shift
  cc $CFLAGS -Itests/contract -c tests/contract/test_ma4_${suite}_contract.c -o build/test_ma4_${suite}_contract.o >> "$LOG" 2>&1 || { echo "BUILD FAILED (contract suite ${suite})" | tee -a "$LOG"; exit 2; }
  cc $CFLAGS "$@" build/test_ma4_${suite}_contract.o -o build/test_ma4_${suite}_contract >> "$LOG" 2>&1 || { echo "BUILD FAILED (link ${suite})" | tee -a "$LOG"; exit 2; }
  echo "# --- suite: ${suite} ---" >> "$LOG"
  ./build/test_ma4_${suite}_contract >> "$LOG" 2>&1
  RC=$?
  echo "# ${suite} exit code: $RC" >> "$LOG"
  if [ "$RC" -ne 0 ]; then OVERALL=1; fi
}
run_suite arena $COREOBJS build/mimir_arena.o
run_suite pagepool $COREOBJS build/ma4_pagepool.o
run_suite kvspill $COREOBJS build/mimir_arena.o build/ma4_spill.o
make lib >> "$LOG" 2>&1 || { echo "BUILD FAILED (shared library)" | tee -a "$LOG"; exit 2; }
EXPORTS=$(nm -D --defined-only build/libmimiralloc.so | grep -c ' T ')
MA4EXP=$(nm -D --defined-only build/libmimiralloc.so | grep -cE 'mimir_(arena|pagepool|region|spill)_|ma_pp_' || true)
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
