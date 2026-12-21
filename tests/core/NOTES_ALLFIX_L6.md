# ALLFIX-L6 notes -- the L6 try-lock primitive

Campaign: MimirAlloc all-fixes (Volmarr Wyrd's order,
2026-12-21 ~09:54 EST), ledger item C3. Base:
0585c5cd072101bcbff87a104d1e3c6e03ee0e3f on Mimir
(homelink-c2ba12), branch yrsa/allfix-l6-trylock.

## The gap

NOTES_MA5_W13.md ("TRY variant: BLOCKED-ON-PRIMITIVE")
specified mimir_platform_global_trylock but no such
primitive existed: the platform layer published only the
blocking global lock/unlock, so neither
mimir_core_arena_snapshot_try nor a poll try variant was
shipped, and MA5-W14's shed flag MIMIR_SHED_F_TRY_LOCK
was an honest -1 contract refusal.

## What landed

1. Platform (src/platform/mimir_platform.h/.c):
   mimir_platform_global_trylock() -- one
   pthread_mutex_trylock on the same static global mutex.
   MIMIR_PLATFORM_OK with the lock held (release via the
   existing mimir_platform_global_unlock);
   MIMIR_PLATFORM_ERR_BUSY (-7, a NEW distinct code in
   the platform enum) when another thread holds it, with
   the lock state exactly as before the call;
   MIMIR_PLATFORM_ERR_LOCK on any other failure, so BUSY
   is always distinguishable from ERROR. A BUSY result
   feeds the same Z-076 contention tally the blocking
   form's probe feeds (it is the same truthful contention
   event). Internal surface only: declared in the
   platform header, in no public header and no version
   script -- nm -D on the built library stays exactly 13.
2. Core try variants (src/core/mimir_core.c/.h): the
   snapshot and pressure-poll bodies were split into
   lock-held helpers (arena_snapshot_locked /
   arena_pressure_poll_locked) shared verbatim by the
   blocking entries and the new
   mimir_core_arena_snapshot_try /
   mimir_core_arena_pressure_poll_try. Try contract, per
   the W13 spec: 0 on success; -2 LOCK_UNAVAILABLE on
   contention with *out untouched; -1 with *out untouched
   on NULL out, an out-of-range/not-in-use id, or a lock
   ERROR. In a MIMIR_LOCK_SHARD build the try variants
   return -1: the shard composite has no try form and
   taking the raw global mutex alone would break the
   shard acquisition order.
3. Shed TRY_LOCK (MA5-W14): MIMIR_SHED_F_TRY_LOCK is
   now supported instead of refused. The shed makes one
   non-blocking attempt; contention (or a lock ERROR)
   reports through the existing lock-failure channel --
   return 0, spans/bytes 0, bytes_still_cached
   (size_t)-1 (G-007), stop LOCK_UNAVAILABLE, Z-065 trim
   lock-failure tally +1 -- factored into
   shed_report_lock_unavailable, shared with the blocking
   form's failure path. In a shard build the flag stays
   refused (-1), as above. MIMIR_SHED_F_INCLUDE_POOL is
   unchanged (still -1: no per-arena pool lists exist).

## Proof (Mimir, aarch64, page 16384, under the build flock)

- make test-ma5-trylock (NEW, tests/core/test_ma5_trylock.c):
  41 checks, 0 failures, PASS. P1 primitive uncontended/
  held/BUSY-distinct/unlock-clean; S1 try == blocking
  byte-exact (snapshot and poll); S3 contract -1 legs;
  P2/S2/H1 contended legs against a holder thread on the
  blocking entry: trylock BUSY, snapshot_try/poll_try -2
  with *out poison-untouched, shed TRY_LOCK through the
  lock-failure channel with the Z-065 tally +1 exactly,
  holder unlocks cleanly afterwards, blocking path
  unaffected.
- make test-ma5-shed: 132 checks, 0 failures, PASS
  (T10's TRY_LOCK leg updated from the blocked-on-
  primitive -1 expectation to the supported behaviour;
  check count unchanged).
- make test-ma5-snapshot: 99 checks, 0 failures, PASS
  (unchanged count vs the W13 record).
- make test-ma5-arena: 54 checks, 0 failures, PASS.
- make test: see the campaign FIX_L6_REPORT (full-suite
  result at this head).
- nm -D build/libmimiralloc.so: exactly 13 T symbols.
