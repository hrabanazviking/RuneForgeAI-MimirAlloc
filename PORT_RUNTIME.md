# PORT_RUNTIME — MA2/W13-R Per-Item Runtime Audit (Interposition, Tunables, Init, Fork, dlopen)

- Repo: hrabanazviking/RuneForgeAI-MimirAlloc
- Base: remote main 6e327086500ea8aa1cd0850d82373f3cd6ffab7b (fetched, verified in this worktree)
- Branch: yrsa/ma2-port-runtime — Worktree: ~/mimiralloc-ma2-w13 on Mimir (homelink-c2ba12)
- Host measured: Mimir / purpleviking1, aarch64, Debian GNU/Linux 12 (bookworm),
  ldd (Debian GLIBC 2.36-9+rpt2+deb12u15) 2.36, getconf PAGESIZE = 16384.
- purpleraider (x86-64) glibc: **OWED — W7 to measure. Not measured here, not invented.**
  Every x86-64 verdict below is a code-level verdict (same glibc family, same Linux
  syscalls), not a measured-host verdict, unless it says otherwise.
- Scope read first-hand: src/platform/mimir_platform.{h,c}, src/api/mimir_alloc.c,
  src/api/mimir_alloc.map, src/api/mimir_interpose.{c,map}, include/mimir_alloc.h,
  plus targeted greps over src/, include/, Makefile and docs/ for mallopt / tunables /
  sbrk / mmap / errno / constructor / fork / dlopen / LD_PRELOAD.
- Builds on, does not redo: first W13 headline (Phase 13 packet) and W3 ABI audit
  (commit 30d973e, PORT_AUDIT_ABI.md).

## 1. Reconciled interposition inventory — read this first

Three different tallies circulate in this tree. They are NOT three counts of one thing:

| Tally | What it actually measures | Where |
|---|---|---|
| 4 | mimir_malloc, mimir_free, mimir_calloc, mimir_realloc — the original quartet. This is the `nm -D --defined-only` result recorded in docs/PHASE_13_EXIT_EVIDENCE.md:24-25 for a fresh `make lib` **at that packet's own base 83125d6**, whose src/api/mimir_alloc.map global list contains exactly those 4 names (verified: `git show 83125d6:src/api/mimir_alloc.map`). SRC-18 is graded MET there as "opt-in only" (packet line 54). | Phase 13 packet, base 83125d6 |
| 13 | The full namespaced library API at THIS audit's base: header declarations = mimir_alloc.c definitions = mimir_alloc.map globals (13 = 13 = 13, per W3). mimir_malloc, mimir_free, mimir_calloc, mimir_realloc, mimir_reallocarray, mimir_trim, mimir_aligned_alloc, mimir_posix_memalign, mimir_memalign, mimir_valloc, mimir_pvalloc, mimir_usable_size, mimir_stats_snapshot (src/api/mimir_alloc.map:33-45). tests/abi/run_z105.sh:70-73 expects exactly 13 defined dynamic symbols from both the versioned and the default .so. | Base 6e32708 |
| 20 (opt-in only) | The SEPARATE interposing variant build/libmimiralloc_interpose.so (Makefile target lib-interpose): 10 standard names + 10 namespaced names under src/api/mimir_interpose.map:38-58. This — not the default library — is the interposition surface. | Z-082, D-015 |

Precise reconciled statement:

> **No default global interposition exists or is claimed.** The default
> libmimiralloc.so (src/api/mimir_alloc.map) exports **zero standard malloc-family
> names**; it exports only the namespaced mimir_* API — 13 names at base 6e32708.
> The Phase 13 "exactly 4" nm tally is true only of its own earlier base (83125d6,
> map = 4 names); it is **stale at 6e32708** and must not be quoted as the current
> default export count. Interposition exists only in the opt-in Z-082 variant,
> which exports 20 names (10 standard + 10 namespaced) and is never linked into
> the default library, the static archive, or any LIBOBJS consumer
> (src/api/mimir_interpose.c:5-14). SRC-18's grade (MET, opt-in only) survives
> this reconciliation; SRC-02's "exactly 4" evidence does not, at this base.

The standard names in the opt-in variant (src/api/mimir_interpose.c:81-91 decls,
93-146 definitions; mimir_interpose.map:49-58): malloc, free, cfree, calloc,
realloc, reallocarray, aligned_alloc, posix_memalign, malloc_usable_size,
malloc_trim. Each is a pure forwarder to the mimir_* entry of the same shape
(mimir_interpose.c:16-24) — no logic, no errno handling, no fallback of its own.

## 2. Per-item findings

### R-01 HIGH — Interpose variant is stale post-Z-083: mixed-allocator exposure under preload
- mimir_interpose.map:39-48 lists only 10 mimir_* names, omitting mimir_memalign,
  mimir_valloc, mimir_pvalloc (added to the default API by Z-083, mimir_alloc.map:43-45).
  mimir_interpose.c defines no standard memalign / valloc / pvalloc either.
  The .map preamble (lines 5-22) and Makefile Z-082 block still claim the default
  list "stays exactly the ten namespaced names" — false at this base (it is 13).
  (Same finding as W3 F-05, confirmed independently from the runtime side.)
- Runtime consequence: under LD_PRELOAD of the interpose .so, a consumer calling
  standard memalign/valloc/pvalloc is served by **glibc**, while its free() is
  served by **MimirAlloc** — a glibc-owned pointer handed to mimir_free is
  foreign-pointer UB by this family's own contract (include/mimir_alloc.h,
  free notes). The gap is named as Z-083's assignment in mimir_interpose.c:55-60,
  but at this base Z-083 has landed for the namespaced API and not for this variant.
- x86-64 verdict: identical code, identical gap. Do NOT preload this variant into
  a general x86-64 program until the trio (namespaced + standard) is added or the
  exclusion is documented as a preload contract.

### R-02 HIGH — No fork handling: no pthread_atfork anywhere; fork-safety expressly not claimed
- Grep over src/ + include/: zero pthread_atfork, zero fork handling of any kind.
  The only mentions are disclaimers: src/api/mimir_alloc.c:80 ("No async-signal-safety
  and no fork-safety is claimed") and include/mimir_alloc.h:177 ("No fork-safety
  claim is made (U-17..U-21 remain open)").
- Runtime consequence: the allocator state is guarded by one global pthread mutex
  (src/platform/mimir_platform.c:190). If a thread forks while another thread holds
  that mutex, the child inherits a locked mutex whose owner no longer exists in the
  child — the child's first central-lock allocation can deadlock. Per-thread TLS
  cache state (src/core/mimir_core.c:4710) likewise crosses fork unreset.
  Phase 8's decided posture (fork-while-busy unsupported) is carried in the
  Phase 13 packet's owed register (docs/PHASE_13_EXIT_EVIDENCE.md, Section 6 item 12).
- x86-64 verdict: same code, same risk; x86-64 desktop/server programs fork more
  routinely than the Pi's test consumers, so treat this as a port gate, not a footnote.

### R-03 MEDIUM — Phase 13 nm tally and stale export-count comments misstate the current surface
- docs/PHASE_13_EXIT_EVIDENCE.md:24-25,43 (SRC-02 MET on "exactly 4"): true at
  83125d6, false at 6e32708 (13; see Section 1). Stale echoes at this base:
  Makefile E-002 block ("defined dynamic exports are exactly mimir_malloc,
  mimir_free, mimir_calloc and mimir_realloc"), Makefile debug block ("nm -D is
  exactly 4 in both flavours"), Makefile Z-082 block ("stays exactly the ten"),
  src/api/mimir_alloc.map:1-24 preamble (mangled, never records Z-076/Z-083;
  W3 F-03), src/api/mimir_interpose.map preamble ("exactly the ten").
- x86-64 verdict: a porter trusting any of these will write a wrong export
  check for x86-64 (expect 13 default / 20 interpose, per run_z105.sh:70-75).

### R-04 MEDIUM — errno divergence from glibc is deliberate, total, and preload-visible
- No file in src/ ever assigns errno (grep: no `errno =` in src/api, src/platform,
  src/core). Contract: include/mimir_alloc.h:132-147 (U-10/V-02, D-013) — errno is
  never a contract channel; checked refusals (overflow, invalid alignment,
  zero-size) leave errno exactly as on entry; on a genuine OS failure errno is
  unspecified/incidental. Platform layer converts OS failure to status codes
  instead (src/platform/mimir_platform.h:26-27,40-53; e.g. mmap failure ->
  MIMIR_PLATFORM_ERR_MAP at mimir_platform.c:119-121, never re-raised as errno).
  The one errno-adjacent surface is mimir_posix_memalign RETURNING EINVAL/ENOMEM
  as return values (src/core/mimir_core.c:7412-7429) — values, not the errno variable.
- x86-64 verdict: semantics identical (EINVAL/ENOMEM are 22/12 on both Linux
  ABIs, per W3 F-08). But under x86-64 preload, consumers that test errno==ENOMEM
  after malloc failure — a common glibc idiom — will read a stale errno. Documented
  and deliberate (D-013); still a real interposition divergence, not a port defect.

### R-05 MEDIUM — Init order: no constructor by design; one destructor, no priority, no .preinit_array
- Grep: zero __attribute__((constructor)), zero .preinit_array / preinit anywhere
  in src/, include/, Makefile. Initialisation is static-only: global lock is
  PTHREAD_MUTEX_INITIALIZER (src/platform/mimir_platform.c:190; header note
  mimir_platform.h:125-132 "no allocation, no constructor dependency"), shard
  locks likewise (mimir_platform.c:250-256), TLS cache is zero-initialised static
  _Thread_local with lazy call_once/tss_create registration on first touch
  (src/core/mimir_core.c:4710-4732). This is bootstrap-safe for a preloaded
  allocator: it can serve an allocation before any constructor could have run.
- The single lifecycle hook is a destructor: __attribute__((destructor))
  mimir_core_unload_drain (src/core/mimir_core.c:7075-7082), which drains the
  calling thread's TLS cache then releases retained empty spans. It carries **no
  destructor priority**, so its order against other libraries' destructors is
  plain link/load order. A consumer library whose destructor allocates or frees
  MimirAlloc memory after this drain has run is outside any tested ordering.
- x86-64 verdict: mechanism identical on glibc/x86-64 (static initialisers +
  .fini_array ordering are loader behaviour, not arch behaviour). The untested
  part is ordering against real x86-64 consumers — owed with R-06.

### R-06 MEDIUM — dlopen/dlsym consumer route (R3) still untested by decision; do not confuse the unload harness with it
- Grep: zero dlopen/dlsym/RTLD in src/ or include/ (they appear only in test
  harnesses, e.g. Makefile test_g008/test_h001 legs). Carried-owed, verbatim in
  three places at this base: docs/LIMITATIONS_AND_KNOWN_DEFECTS.md (O-11,
  "dlopen / R3 consumer route untested by decision since Phase 5"),
  docs/PHASE_13_FOUNDATION_PLAN.md:219-226, and docs/PHASE_13_EXIT_EVIDENCE.md
  Section 6 item 13. The G-008/H-001 dlopen/dlclose unload cycles exercise
  load/unload behaviour; the register states explicitly they are not an R3
  consumer-route proof (no dlsym-resolved consumer allocating through the
  dlopen'd handle as its route).
- x86-64 verdict: OWED on x86-64 as well — no dlopen-route or LD_PRELOAD-route
  run on purpleraider is recorded at this base. Discharge: a deliberately
  commissioned R3 slice (the register's own wording).

### R-07 LOW — mallopt / glibc tunables: none read, none honoured — silently ignored under preload
- Grep over src/ + include/: zero mallopt, zero mallinfo/mallinfo2/malloc_info/
  malloc_stats, zero M_* tunable constants (the only malloc_trim in the tree is
  the opt-in interpose forwarder, mimir_interpose.c:143-146 -> mimir_trim),
  zero GLIBC_TUNABLES, zero MALLOC_* environment reads. The single environment
  read in the allocator is its own diagnostic gate, getenv("MIMIRALLOC_DIAG")
  at src/core/mimir_core.c:944.
- x86-64 verdict: a preloaded x86-64 process setting GLIBC_TUNABLES=glibc.malloc.*
  or MALLOC_ARENA_MAX / MALLOC_MMAP_THRESHOLD_ etc. gets no error and no effect
  on MimirAlloc-served allocations. Behavioural divergence from glibc, by design
  (own trim entry mimir_trim / malloc_trim forwarder instead); document it in
  any x86-64 preload instructions.

### R-08 LOW — Link-time interposition claims in early docs are superseded; later docs are correct
- docs/PHASE_5_EXIT_EVIDENCE.md (R4 LD_PRELOAD "REJECTED... the library defines
  no standard-name symbols") and docs/PHASE_6_FOUNDATION_PLAN.md:377,397 were
  true when written and are stale after Z-082 (Wave 10) created the opt-in
  variant. The current, correct operational claims are: docs/Z13_Z089_ROLLBACK_
  NEVER_PRELOAD.md:67,171-173 (never export LD_PRELOAD, never write
  /etc/ld.so.preload; per-command environment only; rollback = unset and respawn)
  and docs/Z13_WAVE10_VERDICT.md:55,69,354-355. No doc at this base claims
  default/system-wide interposition, and no source or Makefile target installs
  a preload anywhere.
- x86-64 verdict: follow the Z-089/Z-105 documents only; the Phase 5/6 texts
  must not be used as the x86-64 integration guide.

### R-09 INFO (positive) — Memory acquisition is mmap-family only: no sbrk/brk anywhere
- Grep over src/: zero sbrk, zero brk(. All OS memory flows through the L6
  platform layer: mmap (src/platform/mimir_platform.c:117-118, PROT_READ|
  PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS), munmap (:134), and mremap with
  MREMAP_MAYMOVE (:174, _GNU_SOURCE noted at :16-19). Page size is runtime-
  queried via sysconf(_SC_PAGESIZE) (:42), never hardcoded — 16384 on this Pi.
  No madvise call exists in src/platform or src/api (THP/madvise probes live
  only in test targets, Makefile Z-013 block).
- x86-64 verdict: fully portable in principle — mmap/munmap/mremap have the
  same glibc signatures on x86-64, and because MimirAlloc never touches the
  brk heap, a preloaded process's remaining glibc allocations keep an
  uncontended sbrk arena. The x86-64 page size (4096) is absorbed by the
  runtime query, not by any constant in this layer.

### R-10 INFO (positive) — No early-init allocation or recursion trap in the interpose path
- src/api/mimir_interpose.c:62-70 records, and the code confirms: core/platform
  name no public malloc-family function (only the L6 OS wrappers and C11
  thread/TSS machinery), and the interpose TU is compiled -fno-builtin
  (Makefile Z-082 block) so the compiler cannot rewrite its definitions using
  builtin malloc assumptions. Combined with R-05's static-only init, a
  preloaded call cannot re-enter this TU through the allocator's own work.
- x86-64 verdict: same construction; the remaining x86-64 unknown is empirical
  (a real preload run), which is R-06's owed discharge, not a code finding.

## 3. Host facts (Mimir, measured this audit)

- ldd --version: ldd (Debian GLIBC 2.36-9+rpt2+deb12u15) 2.36
- /etc/os-release: Debian GNU/Linux 12 (bookworm); uname -m: aarch64
- getconf PAGESIZE: 16384 (the platform layer queries this at runtime;
  mimir_platform.c:42)
- purpleraider / x86-64 glibc version: **OWED (W7)** — slot deliberately left open.

## 4. Severity summary

| Severity | Count | Items |
|---|---|---|
| HIGH | 2 | R-01 interpose stale / mixed-allocator, R-02 no fork handling |
| MEDIUM | 4 | R-03 stale tallies, R-04 errno divergence, R-05 destructor ordering, R-06 R3 owed |
| LOW | 2 | R-07 tunables ignored, R-08 superseded early docs |
| INFO | 2 | R-09 mmap-only (positive), R-10 no recursion trap (positive) |
| Total | 10 | |

No finding is an x86-64 code blocker for the namespaced (direct-link) API:
the platform layer is syscall-portable and page-size-agnostic. Both HIGH
findings gate only the **preload/interpose** route on x86-64, and both are
visible, documented limitations at this base — not hidden defects.

*End of PORT_RUNTIME (MA2/W13-R).*
