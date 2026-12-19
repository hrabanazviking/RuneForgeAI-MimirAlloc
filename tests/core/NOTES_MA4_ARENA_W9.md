# NOTES MA4-W9 -- budget arena core slice record

- Branch yrsa/ma4-arena-core, base origin/main
  6e327086500ea8aa1cd0850d82373f3cd6ffab7b (see W9_ARENA_IMPL.md
  in the goal tree for the seat-divergence record).
- Files: include/mimir_arena.h (new), src/core/mimir_arena.c
  (new TU), Makefile (arena object + test-ma4-arena target),
  tests/core/test_ma4_arena.c (this slice's evidence test).
- Contract: W4_ARENA_CONTRACT.md governs. Frictions and the
  execution-risk note are in the W9 record in the goal tree.
- Threading: one arena-layer mutex; cap check+charge+alloc
  are one locked act; arena lock precedes the core global lock.
