# ABI notes - x86-64 (Wave 4, MA2 P-13)

Scope: the x86-64 ABI surface of MimirAlloc as proven by the Z13
recorded runs on purpleraider and re-verified at the Wave 4
integration head. Entry condition (P-10 verification) is the Z13
ABI line: recorded runs z074-z105 and the header-only C/C++
probes (tests/abi/header_only_z074.c/.cpp through
header_only_z083.*), all in tree. Grades never exceed their
artifacts; the Phase 13 exit verdict (PARTIAL / NOT MET) stands
and nothing here upgrades it.

## Export surface (nm -D, defined only)

- Default library (src/api/mimir_alloc.map): exactly 13
  namespaced symbols - mimir_malloc, mimir_free, mimir_calloc,
  mimir_realloc, mimir_aligned_alloc, mimir_posix_memalign,
  mimir_usable_size, mimir_stats_snapshot, mimir_trim,
  mimir_reallocarray, mimir_memalign, mimir_valloc,
  mimir_pvalloc. Re-verified at every Wave 4 merge gate on
  Mimir (AArch64): nm -D count 13 throughout. The version
  script node is anonymous by design (no symbol-version or
  ABI-stability promise; the namespaced API is [UNRESOLVED:
  U-03], Proposed, not a stable ABI).
- Opt-in interposing variant (src/api/mimir_interpose.map):
  exactly 26 names since Wave 4 INTERPOSE-1 - the same 13
  namespaced symbols plus 13 standard names (malloc, free,
  cfree, calloc, realloc, reallocarray, aligned_alloc,
  posix_memalign, malloc_usable_size, malloc_trim, memalign,
  valloc, pvalloc). Before INTERPOSE-1 the variant exported
  20 and lacked the Z-083 memalign family (runtime R-01);
  the Z13 addendum in docs/SUPPORTED_PLATFORMS.md carries the
  correction. Proof at the Wave 4 head on Mimir: interpose
  nm -D = 26, default nm -D = 13, test-z082 and test-z083
  PASS, standing gate GREEN.

## Data layout (LP64, identical on x86-64 and AArch64)

- struct mimir_descriptor is 96 bytes and struct
  mimir_span_header is 96 bytes, both _Static_assert-guarded
  (src/core/mimir_core.c); MIMIR_SPAN_HEADER_SIZE is 96.
  No class, header, or alignment number differs between the
  two LP64 hosts (geometry audit, MA2 port plan P-05).
- Alignment: the largest alignment guarantee is the host's
  page-grade alignment for the valloc family, expressed
  against the RUNTIME page size, never a literal: x86-64
  hosts in the record run 4096-byte pages, the AArch64 seat
  runs 16384-byte pages, and mimir_platform_page_size()
  discovers the size at runtime (admission: power of two,
  at least 4096 - platform F-3 floor, Wave 4 HARDEN-2).

## Host facts behind these notes

- purpleraider (Z13 host): x86-64, page size 4096 measured
  live, Ubuntu 26.10, kernel 7.3.0 series, glibc 2.44,
  gcc 15.3.0; standing gate 4988 checks / 0 failed / 77
  by-design skips, repeatedly (docs/SUPPORTED_PLATFORMS.md
  Z13 addendum governs the scoped claim).
- Mimir (AArch64 seat): page size 16384 measured live;
  the same gate reads GREEN 4988/0/77 at the Wave 4
  integration head after every D6 merge.

## Wave 4 hardening that touches this surface

- HARDEN-1 (P-04): TLS owner-table publication order fixed
  (payload before key publication; handed bit is an atomic
  fetch_or/fetch_and RMW). No ABI change; the defect was
  masked on x86-64 by TSO and live on AArch64 - P-08 closes
  only on the dual-arch re-proof recorded in the Wave 4
  record.
- HASH-1 (core F-02): span-hash shift derives from the
  runtime page size at all three sites; on a 4096 host the
  hashes are bit-identical to the pre-fix form.
- vm.max_map_count is an admitted-host requirement on
  4096-byte-page hosts (one page per span/reserve = one VMA;
  see src/platform/mimir_platform.h, platform F-1 note).
