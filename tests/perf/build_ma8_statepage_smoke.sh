#!/bin/sh
# Build the state-page workload smoke binary (MA8-S3 W8). Single small
# target; allocator objects keep shipped CFLAGS via the repo Makefile
# variables replicated here. Run under the MA8 bench flock:
#   flock ~/mimiralloc-forge/.ma8-bench.lock ./tests/perf/build_ma8_statepage_smoke.sh
set -e
cd "$(dirname "$0")/../.."
SHA=$(git rev-parse HEAD)
mkdir -p build
cc -std=c11 -Wall -Wextra -Werror -pthread -Iinclude -Isrc -O2 -c src/api/mimir_alloc.c -o build/mimir_alloc.o
cc -std=c11 -Wall -Wextra -Werror -pthread -Iinclude -Isrc -O2 -c src/core/mimir_core.c -o build/mimir_core.o
cc -std=c11 -Wall -Wextra -Werror -pthread -Iinclude -Isrc -O2 -c src/platform/mimir_platform.c -o build/mimir_platform.o
cc -std=c11 -Wall -Wextra -Werror -pthread -Iinclude -Isrc -O2 -DSPW_WITH_STATS -DSPW_ALLOCATOR_COMMIT=\"$SHA\" -c tests/perf/bench_ma8_wl_statepage_smoke.c -o build/bench_ma8_wl_statepage_smoke.o
cc -std=c11 -Wall -Wextra -Werror -pthread -Iinclude -Isrc -O2 -c tests/perf/bench_ma8_wl_statepage.c -o build/bench_ma8_wl_statepage.o -lm
cc -std=c11 -pthread build/mimir_alloc.o build/mimir_core.o build/mimir_platform.o build/bench_ma8_wl_statepage.o build/bench_ma8_wl_statepage_smoke.o -o build/bench_ma8_wl_statepage_smoke -lm
echo "built build/bench_ma8_wl_statepage_smoke at $SHA"
