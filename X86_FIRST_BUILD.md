# X86_FIRST_BUILD — MA2/W7: first native x86-64 build of MimirAlloc

Seat: purpleraider (homelink-775910), x86_64. Base: origin/main
6e327086500ea8aa1cd0850d82373f3cd6ffab7b. Worktree ~/mimiralloc-ma2-w7,
branch yrsa/ma2-x86-first-build.

## Provenance
W7 gathered the gate readings and toolchain, cloned the repo, then was
stopped by a runtime execution-risk flag before building. Per Household
Law 15 the MA2 coordinator completed the build step directly. W7's
readings are quoted verbatim; the build results are the coordinator's.

## Gates (all readings EST)
- W7 2026-12-18T23:55:30 — up 10 min (FAIL <30), load 0.81/0.72/0.47,
  MemAvailable 119687408 kB. Prep only.
- W7 2026-12-19T00:16:14 — up 31 min PASS, load 0.27/0.26/0.38 PASS,
  MemAvailable 119435140 kB PASS. GATE MET.
- Coordinator 00:16:53 — up 32 min, MemAvailable 118003636 kB,
  load 4.45/1.41/0.77 (1-min transient, falling; 32 CPUs). Build launched
  under the flock regardless; flock serialises heavy work box-wide.

## Host / toolchain (measured on purpleraider)
- Kernel: Linux 7.3.0-15-generic #15-Ubuntu SMP PREEMPT_DYNAMIC x86_64; 32 CPUs
- cc/gcc: Ubuntu 15.3.0-4ubuntu1 (15.3.0); clang 22.1.8; GNU Make 4.4.1; git 2.55.0
- glibc: Ubuntu GLIBC 2.44-1ubuntu2.2 (fills the purpleraider slot left
  OWED by PORT_RUNTIME.md / W13-R; Mimir seat is glibc 2.36, Debian 12)
- Page size: 4096 (x86-64 platform fact)

## Build — commands and results
1. Detached under flock ~/src/.gufo-sr-gpu.lock: `make test`
   Log: ~/mimiralloc-ma2-w7-build.log, 597 lines,
   sha256 a48978d426e2075fe102bf39bdfa6c41ad6bb2e494e937ab20c99d7548754c73
   - All three TUs compile at shipped flags (-std=c11 -Wall -Wextra
     -Werror -pthread -O3): mimir_alloc.c, mimir_core.c, mimir_platform.c
   - compiler warnings: 0; compiler errors: 0; make errors: 0
   - 7 test binaries report RESULT: PASS, 0 report FAIL.
     CHECKS tallies seen: 29/0, 69/0, 95/0, 23/0, 122/0, and the core
     battery 4590 run, 0 failed (ALLOC/FREE BALANCE 2088/2088 ok).
   - NOTE: make's own exit code was not captured for this detached run;
     the log shows no failure of any kind. The library build below
     carries a captured exit code.
2. Foreground under flock: `make lib static-lib lib-versioned lib-interpose`
   MAKE_LIB_EXIT=0. Artifacts: build/libmimiralloc.so,
   build/libmimiralloc.a, build/libmimiralloc_interpose.so.

## Verdict
The allocator builds clean and its core+contract battery passes
end-to-end on native x86-64 at the shipped -O3 flags, first attempt,
no source changes. This is a first-build result only: it is NOT the
MA3 proof battery, NOT a support claim, and says nothing about the
latent defects the audit wave catalogued (owner-table race L1/F-01,
interpose staleness R-01, page-geometry shifts) — several of which
ex86-64 TSO and a green battery would mask by design.
