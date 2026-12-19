#!/bin/sh
# run_bench_ma8.sh - MA8 repetition driver: N fresh processes (methodology S7).
# Usage: run_bench_ma8.sh [--smoke] [extra bench_ma8 args...]
set -eu
cd "$(dirname "$0")/../.."
BIN=${MA8_BIN:-build/bench_ma8}
OUT=${MA8_OUT:-$HOME/bench/mimiralloc/results}
LOCK=${MA8_BENCH_LOCK:-$HOME/bench/mimiralloc/bench.lock}
mkdir -p "$OUT" "$(dirname "$LOCK")"
export MA8_ALLOCATOR_COMMIT="$(git rev-parse HEAD)"
export MA8_BENCHMARK_COMMIT="$(git rev-parse HEAD)"
export MA8_BENCH_LOCK="$LOCK"
if [ "${1:-}" = "--smoke" ]; then
  mkdir -p "$OUT/null/smoke"
  "$BIN" --workload null --backend mimiralloc --out-dir "$OUT/null/smoke" --repetition-index 0 --repetitions-planned 1 --seed 1 --ceiling-mb 512 --ops-budget 0 --max-live 16 --warmup-min-sec 0 --warmup-min-ops 0 --window-min-sec 0 --window-min-ops 0 --calib-pairs 10000 --bench-lock "$LOCK"
  exit 0
fi
REPS=${MA8_REPS:-3}; WL=${MA8_WORKLOAD:-null}; BE=${MA8_BACKEND:-mimiralloc}
DAY=$(date -u +%Y%m%d); mkdir -p "$OUT/$WL/$DAY"
i=0; while [ $i -lt $REPS ]; do "$BIN" --workload "$WL" --backend "$BE" --out-dir "$OUT/$WL/$DAY" --repetition-index $i --repetitions-planned $REPS --bench-lock "$LOCK" "$@"; i=$((i+1)); done
