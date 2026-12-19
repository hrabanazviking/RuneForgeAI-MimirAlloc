# PORT_AUDIT_ABI — MA2/W3 Portability Audit of the Public API/ABI Surface

- Repo: hrabanazviking/RuneForgeAI-MimirAlloc, base: remote main
  6e327086500ea8aa1cd0850d82373f3cd6ffab7b (fetched + verified in worktree).
- Scope (owned files): include/mimir_alloc.h, src/api/mimir_alloc.c,
  src/api/mimir_alloc.map. Context read-only: src/core/, src/platform/,
  src/api/mimir_interpose.{c,map}.
- Method: static layout arithmetic from the header text, verified empirically
  on the host (aarch64, gcc: sizeof=1056, align=8, offsets below) and by a
  freestanding replica-struct _Static_assert battery compiled with
  clang --target for BOTH x86_64-linux-gnu and aarch64-linux-gnu
  (REPLICA_STATIC_ASSERTS_PASS on both). No heavy build run (Pi).
- Campaign law applied: contract-first API/ABI identical across architectures;
  any necessary difference must be an explicit ABI note, never silent.

## Verdict in one line
The binary layout surface is fully portable: the single public struct is
byte-identical on x86-64 and ARM64, and the symbol list matches across
header / implementation / version script (13 = 13 = 13). The portability
failures are in the CONTRACT TEXT: a hardcoded 4096 page size in the valloc
contract that the implementation does not honour (it uses the runtime page
size, 16384 on this Pi), plus stale/mangled export-count commentary in all
three owned files.

## Struct-by-struct table (the only public struct)

Both targets are LP64 Linux: sizeof(void*)=8, sizeof(size_t)=8,
sizeof(long)=8, sizeof(int)=4, sizeof(uint32_t)=4, sizeof(uint64_t)=8,
alignment uint64_t = 8 (SysV x86-64 and AAPCS64 agree; verified, not assumed).

### struct mimir_stats_v1 (include/mimir_alloc.h:423-463) — IDENTICAL
Arithmetic: 2 x uint32_t = 8 B (offsets 0,4; no padding, next field is 8-aligned
at offset 8). 17 x uint64_t scalar fields (lines 426-442) = 136 B -> offset 144.
5 arrays x 20 x uint64_t (lines 443-447) = 800 B -> offset 944.
10 x uint64_t (lines 448-457) = 80 B -> offset 1024.
4 appended x uint64_t (lines 459-462) = 32 B -> total 1056 B.
Alignment = 8 (largest member alignment; no member needs more on either ABI).
Tail padding = 0 (1056 is a multiple of 8).
Key offsets (both ABIs): struct_version 0, struct_size 4, bytes_requested 8,
page_size_bytes 136, span_class_size 144, unlock_failures 944,
cross_thread_small_frees 1024, live_requested_measured 1048, sizeof 1056.
Empirical: native aarch64 run printed exactly these values; clang replica
_Static_asserts passed for x86_64-linux-gnu and aarch64-linux-gnu.
There are NO other public structs, unions, enums, typedefs, bitfields, or
callback/function-pointer types in the header (grep-verified) — so there is
no enum-width, bitfield-ordering, or packing surface to diverge.

### Function surface — IDENTICAL (13 entry points)
All parameters/returns are void*, size_t, int, or const void* — register-passed
identically in effect under SysV AMD64 (RDI/RSI/RDX) and AAPCS64 (x0-x2);
no struct-by-value, no floating point, no varargs, no va_list, no long double:
no PCS divergence is possible. mimir_stats_snapshot takes the struct BY
POINTER only (header:464), so the struct layout above is the whole question.
Header declarations (13) = mimir_alloc.c definitions (13) = mimir_alloc.map
globals (13): mimir_malloc, mimir_free, mimir_calloc, mimir_realloc,
mimir_reallocarray, mimir_trim, mimir_aligned_alloc, mimir_posix_memalign,
mimir_memalign, mimir_valloc, mimir_pvalloc, mimir_usable_size,
mimir_stats_snapshot. MATCH — no missing or extra export.

## Findings

### F-01 HIGH — header hardcodes page size 4096; implementation uses runtime page size (16384 here)
- include/mimir_alloc.h:340-343: mimir_valloc is "aligned to this host's page
  size (4096, recorded at Z-002)"; :351-353 repeats "this host's page size"
  for mimir_pvalloc rounding.
- Assumption checked: page size is an architecture constant. FALSE.
  src/platform/mimir_platform.h:14-16 states the platform layer queries
  sysconf(_SC_PAGESIZE) and that "this Pi reports a 16384-byte system page
  size, other admitted targets report 4096"; src/core/mimir_core.c:7493ff
  (mimir_core_valloc/pvalloc) uses the queried page_size. Host check on
  Mimir: getconf PAGESIZE = 16384.
- x86-64 verdict: on x86-64 Linux the page size is 4096, so the header text
  happens to be true there and false on the ARM64 host it was written on.
  valloc alignment and pvalloc round-up therefore DIFFER between the two
  targets in observable behaviour — a real ABI-visible difference that is
  currently documented as a false constant instead of an ABI note.
- Proposed fix (header text, ABI note): replace "(4096, recorded at Z-002)"
  with: "ABI NOTE (page size): page alignment means the runtime system
  page size reported by the platform layer (sysconf(_SC_PAGESIZE)):
  4096 bytes on x86-64 Linux, 16384 bytes on this ARM64 host. The value
  is a runtime host fact, never a compile-time constant; callers needing
  it can read page_size_bytes from mimir_stats_snapshot. mimir_pvalloc
  rounds up to a multiple of the same runtime page size."

### F-02 MEDIUM — mimir_trim contract ties pad rounding to "one page on this host"
- include/mimir_alloc.h:257-263: "spans are exactly one page on this host,
  so the kept amount is pad rounded UP to whole spans".
- Same defect class as F-01: the retained amount for a given pad differs
  between a 4096-page and a 16384-page host. Behaviour is defensible;
  the silence is not.
- Proposed ABI note: "ABI NOTE: span granularity equals the runtime page
  size (see F-01 note); the byte amount retained for pad > 0 therefore
  varies by host page size. pad == 0 (full trim) is page-size independent."

### F-03 MEDIUM (BUG, documentation) — .map preamble is mangled and its counts are stale
- src/api/mimir_alloc.map:6-15: the sentence interleaves two drafts
  ("...seven from Z-075, which added mimir_usable_size... after Z-074 added
  exported (four through Z-073; eight from Z-077 (six from Z-074...") and
  never records Z-076 (mimir_stats_snapshot, 8th) or Z-083
  (mimir_memalign/valloc/pvalloc, 11th-13th). Line 24 still argues from
  "exactly the four public symbols".
- The machine-readable list itself (lines 32-45) is CORRECT: 13 globals,
  exactly the header set. This is a contract-documentation bug, not an
  export bug — flagged plainly per the bug law; fixing the list is NOT
  needed, fixing the preamble is.
- Proposed fix: rewrite preamble to the single true sequence
  4 (Z-073) -> 6 (Z-074) -> 7 (Z-075) -> 8 (Z-076) -> 10 (Z-077) ->
  13 (Z-083), and change line 24 to "exactly the thirteen public symbols".

### F-04 MEDIUM (BUG, documentation) — header scope preamble contradicts the header itself
- include/mimir_alloc.h:9-33: interleaved drafts state both "plus
  mimir_stats_snapshot / mimir_trim / mimir_reallocarray" and "Nothing else
  is declared: no standard-name replacement, no statistics, trim, or
  reallocarray entry point" / "no usable-size or statistics entry point".
  A porter reading only the preamble would conclude 4-7 entry points.
- Proposed fix: replace lines 9-33 scope text with one current sentence:
  the header declares exactly the 13 entry points listed in
  src/api/mimir_alloc.map; no standard names are declared.

### F-05 MEDIUM (adjacent, not an owned file) — interpose variant's export claims are stale post-Z-083
- src/api/mimir_interpose.map preamble claims the interposing library
  exports "the ten public namespaced entry points" and that the default
  map "stays exactly the ten namespaced names"; it lists 10 mimir_* names,
  omitting mimir_memalign, mimir_valloc, mimir_pvalloc, and
  src/api/mimir_interpose.c defines none of the three. Either the
  interpose variant deliberately lags Z-083 (then it needs an ABI note
  saying so) or it is an unrecorded omission. Flagged for MA10 / the
  interpose owner; not fixed here (outside W3's files).

### F-06 LOW — stale export-count comments in mimir_alloc.c
- src/api/mimir_alloc.c:101 ("still declares exactly the four entry
  points"), :158-159 ("exactly the six ... after Z-074"), :190-191
  ("exactly the seven ... after Z-075"), :210-212 ("exactly the seven
  ... after Z-076" — should be eight), :299-300 ("exactly the eight
  ... after Z-077" — should be ten). Only :328-329 ("thirteen after
  Z-083") is current. Same drift pattern as F-03/F-04; the audit counters
  themselves are correctly local-bound by the map's local: *.
- Proposed fix: update the five counts or delete the counts and refer to
  the .map as the single source of truth.

### F-07 LOW — no compile-time layout guard in the public header
- Nothing in include/mimir_alloc.h pins sizeof/offsetof of
  mimir_stats_v1, although mimir_stats_snapshot stamps struct_size at
  runtime (src/api/mimir_alloc.c:244, a safe (uint32_t) cast: 1056 << 2^32).
  The layout is identical today on both ABIs (see table) but an accidental
  future edit (e.g. inserting a uint32_t, or reordering an array) would
  change it silently on both — and a mixed-ABI consumer would never know.
- Proposed fix: add to the header (or a private ABI-check TU):
  _Static_assert(sizeof(struct mimir_stats_v1) == 1056, ...);
  _Static_assert(offsetof(struct mimir_stats_v1, span_class_size) == 144, ...);
  plus the sentence: "The v1 layout is fixed at 1056 bytes, alignment 8,
  on every LP64 target; fields are only ever appended (header:458)."

### F-08 LOW — errno values EINVAL/ENOMEM are arch-portable on Linux but not OS-portable; header is silent
- include/mimir_alloc.h:306-316 returns POSIX EINVAL/ENOMEM numbers from
  mimir_posix_memalign. On Linux these are 22/12 under both the x86-64 and
  the asm-generic (ARM64) errno tables — identical. They differ on some
  non-Linux systems. Since the values come from <errno.h> macros at the
  call site, code is portable; only a caller hardcoding 22/12 would break.
- Proposed ABI note: "Return values are the host C library's EINVAL /
  ENOMEM macro values; compare symbolically, never numerically."

### F-09 INFO — alignment floor deliberately unnumbered; underlying value is in fact identical
- include/mimir_alloc.h:152-154 (U-15) claims no numeric default alignment.
  Underlying fact: max_align_t alignment is 16 on both SysV x86-64 and
  AAPCS64 Linux, and _Alignas(64) audit counters in src/api/mimir_alloc.c
  (:115-118 and appends) are internal, local-bound, and 64-byte-aligned
  identically on both (unsigned long is 8 B on both LP64 ABIs). No 16/64/
  4096-byte promise is made anywhere in the header except the page-size
  text of F-01. No change required; optionally record "fundamental
  alignment is 16 bytes on both audited targets" as a non-normative note.

### F-10 INFO — endianness and signedness: no divergence, one silence
- All struct fields are fixed-width unsigned (uint32_t/uint64_t); no signed,
  long, enum, bool, or wchar field exists, so no signedness/width divergence
  is possible. The struct is an in-memory, same-process surface only and is
  never serialised by any owned code, so endianness is out of scope today;
  both targets run little-endian Linux in practice. If the struct is ever
  persisted or sent over a wire, that needs its own ABI note.

### F-11 INFO — no platform leakage besides F-01/F-02
- The header includes only <stddef.h> and <stdint.h> (:182-183), has an
  extern "C" guard (:185-187, :466-468), uses no OS headers, no
  __x86_64__/__aarch__ conditionals, no compiler extensions, and no
  platform type names. Callback surface: none — no function pointers are
  declared anywhere in the public API, so there is no callback calling-
  convention or context-pointer divergence to audit.

## Severity summary
- HIGH: 1 (F-01)  MEDIUM: 4 (F-02, F-03, F-04, F-05)  LOW: 3 (F-06, F-07, F-08)
  INFO: 3 (F-09, F-10, F-11). Total findings: 11.
- Binary ABI (layouts, widths, symbols, calling conventions): IDENTICAL on
  x86-64 and ARM64 for every public item. All divergence found is in
  contract text (page-size semantics) and stale documentation counts.
