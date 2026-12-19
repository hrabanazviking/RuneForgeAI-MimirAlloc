# ABI probe — expected notes (MA2 W10, corrected by W10-R)

Header probed: `include/mimir_alloc.h` at governing main 6e327086500ea8aa1cd0850d82373f3cd6ffab7b — 470 lines (verified from disk in this worktree).

## CORRECTION NOTE (W10-R, 2026-12-19)

The first version of this probe (commit 67bcb42) probed the WRONG HEADER: it read a stale local checkout's `include/mimir_alloc.h` (171 lines, 4 functions, no structs) while claiming governing-main verification. That version's claims — `function.count=4`, `struct.count=0`, `constant.count=0`, "no public struct/union", "no public compile-time constant macro" — were true of the stale header and false of governing main. This corrected version probes the true governing header (470 lines) in this worktree. History is not rewritten: commit 67bcb42 stands as the erroneous first version; this correction is a new commit on top of it.

## Public surface found at governing main (exhaustive)

- Functions (13): `mimir_malloc`, `mimir_free`, `mimir_calloc`, `mimir_realloc`, `mimir_reallocarray`, `mimir_trim`, `mimir_aligned_alloc`, `mimir_posix_memalign`, `mimir_memalign`, `mimir_valloc`, `mimir_pvalloc`, `mimir_usable_size`, `mimir_stats_snapshot`. The probe prints a function-pointer sizeof/alignof pair and a signature line for each, and enforces each signature with a compile-time `_Generic` _Static_assert.
- Public structs (1): `struct mimir_stats_v1` — sizeof 1056, alignof 8, 38 named fields. The probe prints `offsetof` for EVERY field, plus element counts (20) for its five `uint64_t[MIMIR_PUBLIC_STATS_CLASS_COUNT]` arrays. Fields in order: struct_version, struct_size, bytes_requested, bytes_allocated, bytes_cached, bytes_mapped, bytes_released, peak_mapped, alloc_failures, alloc_posture_nulls, cross_thread_frees, lock_contention, lock_contention_measured, live_mappings, live_spans, live_small_objects, live_mapping_bytes, live_span_bytes, page_size_bytes, span_class_size[20], span_live_objects[20], span_total_spans[20], span_empty_spans[20], span_capacity_objects[20], unlock_failures, drain_lock_failures, trim_lock_failures, free_lock_failures, metadata_detections, metadata_collateral_refusals, live_release_detections, live_release_collateral_refusals, double_free_detections, poison_detections, cross_thread_small_frees, small_frees_unrecorded, live_requested_bytes, live_requested_measured.
- Public compile-time constants / value macros (2): `MIMIR_STATS_VERSION` = 1, `MIMIR_PUBLIC_STATS_CLASS_COUNT` = 20. Total `#define`s in the header including the `MIMIR_ALLOC_H` include guard: 3.
- Public enums: none (`enum.count=0` — genuinely empty at governing main). Public typedefs: none (`typedef.count.public=0`). Public unions: none (`union.count=0`). These count=0 lines are kept deliberately as loud-diff tripwires.
- `size_t` comes from `<stddef.h>`; `uint32_t`/`uint64_t` from `<stdint.h>`; neither is defined by this header.

## W3 cross-check (built into the harness)

`abi_probe.c` carries _Static_asserts tying it to MA2 W3's published audit of `mimir_stats_v1`: sizeof == 1056, and offsets struct_version 0, struct_size 4, bytes_requested 8, page_size_bytes 136, span_class_size 144, unlock_failures 944, cross_thread_small_frees 1024, live_requested_measured 1048. The corrected probe compiled with `-std=c11 -Wall -Wextra -Werror` on Mimir (AArch64) — all asserts PASSED. Full recorded offsets from the run: span_live_objects 304, span_total_spans 464, span_empty_spans 624, span_capacity_objects 784, small_frees_unrecorded 1032, live_requested_bytes 1040 (see `recorded_abi_probe_arm64.txt`, 138 lines).

## Alignment guarantee promised by the header

Non-numeric only (U-15 / V-07): a successful allocation is "suitably aligned for any object type with a fundamental alignment requirement". No numeric default alignment value is claimed. The probe records `_Alignof(max_align_t)` as the platform's fundamental-alignment yardstick, not as a header-claimed number. Page-aligned entry points (`mimir_valloc`/`mimir_pvalloc`) refer to this host's page size as recorded in the header comments; the probe does not treat that comment value as an ABI constant.

## Cross-arch expectations (ARM64 vs x86-64, both LP64)

Expected IDENTICAL on AArch64 Linux and x86-64 Linux (both LP64): all `type.sizeof.*` / `type.alignof.*` lines, all function-pointer sizes, all struct offsets and sizeof/alignof for `mimir_stats_v1`, all constant/macro values, and all count/signature lines. Known legitimate divergence risk, to be flagged as an ABI note if MA3's x86-64 run shows it — never silently: `long double` (16 bytes / align 16 on both Linux AArch64 and x86-64 SysV, but implementations could differ) and `max_align_t`. Any other differing line is a contract-first ABI divergence and must be documented, not branched around.

## Arch-branch finding

None. The corrected probe needed no `#ifdef` architecture branch; the only `#ifdef` in the source tests the header's own include guard (`MIMIR_ALLOC_H`). C11 `sizeof`/`_Alignof`/`offsetof`/`_Static_assert` covered every property. If a future port appears to need an arch branch in this harness, that is a finding to report, not a branch to add.

## How MA3 runs it (both arches, same source)

`cc -std=c11 -Wall -Wextra -Werror -Iinclude tests/abi/abi_probe.c -o /tmp/abi_probe` then run it, linking standalone (signature conformance and the W3 offset cross-check are compile-time-only via unevaluated _Generic and _Static_asserts, so no allocator library is needed), and `diff` the output against `recorded_abi_probe_arm64.txt` (138 lines, abi_probe.version=2). MA3 expectations: (1) the x86-64 build must compile with the same flags — a W3-offset assert failure on x86-64 is a real ABI divergence, not a harness bug to patch around; (2) the x86-64 run output must diff clean against the ARM64 record except for any explicitly documented divergence (see cross-arch expectations above); (3) any new header surface (function, field, macro, enum, typedef, union) must appear as a diff because the count lines and exhaustive field/function lists are pinned in the source.
