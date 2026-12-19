/* abi_probe.c - Cross-arch ABI verification harness for MimirAlloc.
 * Crew MA2 W10, corrected by W10-R (2026-12-19).
 * Same source on ARM64 and x86-64: no arch #ifdef.
 * Prints stable, sorted, diff-able KEY=VALUE lines for every public
 * type, struct field, enum, constant/macro and alignment promise in
 * include/mimir_alloc.h at governing main
 * 6e327086500ea8aa1cd0850d82373f3cd6ffab7b (470 lines).
 *
 * CORRECTION: the first W10 version probed a stale local checkout
 * header (171 lines, 4 functions, no structs) while claiming
 * governing-main verification. The governing header declares 13
 * public functions and defines struct mimir_stats_v1 plus two
 * public value macros. This version covers that true surface.
 * Genuinely empty classes at governing main (public enums, public
 * typedefs, public unions) keep count=0 loud-diff lines so a future
 * header addition changes the diff loudly.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include "mimir_alloc.h"

typedef void *mimir_malloc_fn(size_t);
typedef void mimir_free_fn(void *);
typedef void *mimir_calloc_fn(size_t, size_t);
typedef void *mimir_realloc_fn(void *, size_t);
typedef void *mimir_reallocarray_fn(void *, size_t, size_t);
typedef int mimir_trim_fn(size_t);
typedef void *mimir_aligned_alloc_fn(size_t, size_t);
typedef int mimir_posix_memalign_fn(void **, size_t, size_t);
typedef void *mimir_memalign_fn(size_t, size_t);
typedef void *mimir_valloc_fn(size_t);
typedef void *mimir_pvalloc_fn(size_t);
typedef size_t mimir_usable_size_fn(const void *);
typedef int mimir_stats_snapshot_fn(struct mimir_stats_v1 *);

_Static_assert(sizeof(size_t) == sizeof(sizeof(int)), "size_t sane");
_Static_assert(_Alignof(max_align_t) >= _Alignof(void *), "fundamental alignment covers void*");
_Static_assert(_Alignof(max_align_t) >= _Alignof(long long), "fundamental alignment covers long long");
_Static_assert(_Alignof(max_align_t) >= _Alignof(double), "fundamental alignment covers double");
_Static_assert(_Alignof(max_align_t) >= _Alignof(long double), "fundamental alignment covers long double");
_Static_assert(sizeof(mimir_malloc_fn *) == sizeof(void *), "function pointer size == generic pointer size");
_Static_assert(sizeof(mimir_free_fn *) == sizeof(mimir_malloc_fn *), "all function pointers same size");
_Static_assert(sizeof(mimir_calloc_fn *) == sizeof(mimir_malloc_fn *), "all function pointers same size");
_Static_assert(sizeof(mimir_realloc_fn *) == sizeof(mimir_malloc_fn *), "all function pointers same size");
_Static_assert(sizeof(mimir_reallocarray_fn *) == sizeof(mimir_malloc_fn *), "all function pointers same size");
_Static_assert(sizeof(mimir_trim_fn *) == sizeof(mimir_malloc_fn *), "all function pointers same size");
_Static_assert(sizeof(mimir_aligned_alloc_fn *) == sizeof(mimir_malloc_fn *), "all function pointers same size");
_Static_assert(sizeof(mimir_posix_memalign_fn *) == sizeof(mimir_malloc_fn *), "all function pointers same size");
_Static_assert(sizeof(mimir_memalign_fn *) == sizeof(mimir_malloc_fn *), "all function pointers same size");
_Static_assert(sizeof(mimir_valloc_fn *) == sizeof(mimir_malloc_fn *), "all function pointers same size");
_Static_assert(sizeof(mimir_pvalloc_fn *) == sizeof(mimir_malloc_fn *), "all function pointers same size");
_Static_assert(sizeof(mimir_usable_size_fn *) == sizeof(mimir_malloc_fn *), "all function pointers same size");
_Static_assert(sizeof(mimir_stats_snapshot_fn *) == sizeof(mimir_malloc_fn *), "all function pointers same size");
_Static_assert(_Generic(mimir_malloc, mimir_malloc_fn *: 1, default: 0), "mimir_malloc signature");
_Static_assert(_Generic(mimir_free, mimir_free_fn *: 1, default: 0), "mimir_free signature");
_Static_assert(_Generic(mimir_calloc, mimir_calloc_fn *: 1, default: 0), "mimir_calloc signature");
_Static_assert(_Generic(mimir_realloc, mimir_realloc_fn *: 1, default: 0), "mimir_realloc signature");
_Static_assert(_Generic(mimir_reallocarray, mimir_reallocarray_fn *: 1, default: 0), "mimir_reallocarray signature");
_Static_assert(_Generic(mimir_trim, mimir_trim_fn *: 1, default: 0), "mimir_trim signature");
_Static_assert(_Generic(mimir_aligned_alloc, mimir_aligned_alloc_fn *: 1, default: 0), "mimir_aligned_alloc signature");
_Static_assert(_Generic(mimir_posix_memalign, mimir_posix_memalign_fn *: 1, default: 0), "mimir_posix_memalign signature");
_Static_assert(_Generic(mimir_memalign, mimir_memalign_fn *: 1, default: 0), "mimir_memalign signature");
_Static_assert(_Generic(mimir_valloc, mimir_valloc_fn *: 1, default: 0), "mimir_valloc signature");
_Static_assert(_Generic(mimir_pvalloc, mimir_pvalloc_fn *: 1, default: 0), "mimir_pvalloc signature");
_Static_assert(_Generic(mimir_usable_size, mimir_usable_size_fn *: 1, default: 0), "mimir_usable_size signature");
_Static_assert(_Generic(mimir_stats_snapshot, mimir_stats_snapshot_fn *: 1, default: 0), "mimir_stats_snapshot signature");
/* Cross-check against MA2 W3 published audit of mimir_stats_v1. */
_Static_assert(sizeof(struct mimir_stats_v1) == 1056, "W3 audit: sizeof(mimir_stats_v1)==1056");
_Static_assert(_Alignof(struct mimir_stats_v1) == 8, "W3 audit: alignof(mimir_stats_v1)==8");
_Static_assert(offsetof(struct mimir_stats_v1, struct_version) == 0, "W3 audit: struct_version@0");
_Static_assert(offsetof(struct mimir_stats_v1, struct_size) == 4, "W3 audit: struct_size@4");
_Static_assert(offsetof(struct mimir_stats_v1, bytes_requested) == 8, "W3 audit: bytes_requested@8");
_Static_assert(offsetof(struct mimir_stats_v1, page_size_bytes) == 136, "W3 audit: page_size_bytes@136");
_Static_assert(offsetof(struct mimir_stats_v1, span_class_size) == 144, "W3 audit: span_class_size@144");
_Static_assert(offsetof(struct mimir_stats_v1, unlock_failures) == 944, "W3 audit: unlock_failures@944");
_Static_assert(offsetof(struct mimir_stats_v1, cross_thread_small_frees) == 1024, "W3 audit: cross_thread_small_frees@1024");
_Static_assert(offsetof(struct mimir_stats_v1, live_requested_measured) == 1048, "W3 audit: live_requested_measured@1048");
_Static_assert(MIMIR_STATS_VERSION == 1u, "MIMIR_STATS_VERSION==1");
_Static_assert(MIMIR_PUBLIC_STATS_CLASS_COUNT == 20u, "MIMIR_PUBLIC_STATS_CLASS_COUNT==20");

#define P_SIZEOF(label, type) printf("type.sizeof.%s=%zu\n", label, sizeof(type))
#define P_ALIGNOF(label, type) printf("type.alignof.%s=%zu\n", label, _Alignof(type))
#define P_BOTH(label, type) do { P_SIZEOF(label, type); P_ALIGNOF(label, type); } while (0)
#define P_OFF(field) printf("struct.mimir_stats_v1.offsetof.%s=%zu\n", #field, offsetof(struct mimir_stats_v1, field))

int main(void) {
    printf("abi_probe.version=2\n");
    printf("alignment.guarantee.claim=suitably-aligned-for-any-object-type-with-fundamental-alignment-requirement (non-numeric, U-15)\n");
    printf("alignment.guarantee.value.max_align_t=%zu\n", _Alignof(max_align_t));
    printf("constant.count=2\n");
    printf("constant.MIMIR_PUBLIC_STATS_CLASS_COUNT=%u\n", (unsigned)MIMIR_PUBLIC_STATS_CLASS_COUNT);
    printf("constant.MIMIR_STATS_VERSION=%u\n", (unsigned)MIMIR_STATS_VERSION);
    printf("enum.count=0\n");
    printf("enum.note=no public enum in mimir_alloc.h\n");
    printf("function.count=13\n");
    P_BOTH("fnptr.mimir_aligned_alloc", mimir_aligned_alloc_fn *);
    P_BOTH("fnptr.mimir_calloc", mimir_calloc_fn *);
    P_BOTH("fnptr.mimir_free", mimir_free_fn *);
    P_BOTH("fnptr.mimir_malloc", mimir_malloc_fn *);
    P_BOTH("fnptr.mimir_memalign", mimir_memalign_fn *);
    P_BOTH("fnptr.mimir_posix_memalign", mimir_posix_memalign_fn *);
    P_BOTH("fnptr.mimir_pvalloc", mimir_pvalloc_fn *);
    P_BOTH("fnptr.mimir_realloc", mimir_realloc_fn *);
    P_BOTH("fnptr.mimir_reallocarray", mimir_reallocarray_fn *);
    P_BOTH("fnptr.mimir_stats_snapshot", mimir_stats_snapshot_fn *);
    P_BOTH("fnptr.mimir_trim", mimir_trim_fn *);
    P_BOTH("fnptr.mimir_usable_size", mimir_usable_size_fn *);
    P_BOTH("fnptr.mimir_valloc", mimir_valloc_fn *);
    printf("function.signature.mimir_aligned_alloc=void* (size_t, size_t)\n");
    printf("function.signature.mimir_calloc=void* (size_t, size_t)\n");
    printf("function.signature.mimir_free=void (void*)\n");
    printf("function.signature.mimir_malloc=void* (size_t)\n");
    printf("function.signature.mimir_memalign=void* (size_t, size_t)\n");
    printf("function.signature.mimir_posix_memalign=int (void**, size_t, size_t)\n");
    printf("function.signature.mimir_pvalloc=void* (size_t)\n");
    printf("function.signature.mimir_realloc=void* (void*, size_t)\n");
    printf("function.signature.mimir_reallocarray=void* (void*, size_t, size_t)\n");
    printf("function.signature.mimir_stats_snapshot=int (struct mimir_stats_v1*)\n");
    printf("function.signature.mimir_trim=int (size_t)\n");
    printf("function.signature.mimir_usable_size=size_t (const void*)\n");
    printf("function.signature.mimir_valloc=void* (size_t)\n");
    printf("function.checks.signature_conformance=compile-time-_Generic-asserts-passed\n");
    printf("function.checks.w3_stats_offsets=compile-time-_Static_asserts-passed\n");
#ifdef MIMIR_ALLOC_H
    printf("macro.MIMIR_ALLOC_H.defined=1\n");
#else
    printf("macro.MIMIR_ALLOC_H.defined=0\n");
#endif
    printf("macro.MIMIR_PUBLIC_STATS_CLASS_COUNT=%u\n", (unsigned)MIMIR_PUBLIC_STATS_CLASS_COUNT);
    printf("macro.MIMIR_STATS_VERSION=%u\n", (unsigned)MIMIR_STATS_VERSION);
    printf("macro.count.public_value_macros=2\n");
    printf("macro.count.total_defines_including_guard=3\n");
    printf("struct.count=1\n");
    printf("struct.field.count=38\n");
    P_BOTH("struct.mimir_stats_v1", struct mimir_stats_v1);
    P_OFF(struct_version);
    P_OFF(struct_size);
    P_OFF(bytes_requested);
    P_OFF(bytes_allocated);
    P_OFF(bytes_cached);
    P_OFF(bytes_mapped);
    P_OFF(bytes_released);
    P_OFF(peak_mapped);
    P_OFF(alloc_failures);
    P_OFF(alloc_posture_nulls);
    P_OFF(cross_thread_frees);
    P_OFF(lock_contention);
    P_OFF(lock_contention_measured);
    P_OFF(live_mappings);
    P_OFF(live_spans);
    P_OFF(live_small_objects);
    P_OFF(live_mapping_bytes);
    P_OFF(live_span_bytes);
    P_OFF(page_size_bytes);
    P_OFF(span_class_size);
    P_OFF(span_live_objects);
    P_OFF(span_total_spans);
    P_OFF(span_empty_spans);
    P_OFF(span_capacity_objects);
    P_OFF(unlock_failures);
    P_OFF(drain_lock_failures);
    P_OFF(trim_lock_failures);
    P_OFF(free_lock_failures);
    P_OFF(metadata_detections);
    P_OFF(metadata_collateral_refusals);
    P_OFF(live_release_detections);
    P_OFF(live_release_collateral_refusals);
    P_OFF(double_free_detections);
    P_OFF(poison_detections);
    P_OFF(cross_thread_small_frees);
    P_OFF(small_frees_unrecorded);
    P_OFF(live_requested_bytes);
    P_OFF(live_requested_measured);
    printf("struct.mimir_stats_v1.array.span_capacity_objects.count=%zu\n", sizeof(((struct mimir_stats_v1 *)0)->span_capacity_objects) / sizeof(uint64_t));
    printf("struct.mimir_stats_v1.array.span_class_size.count=%zu\n", sizeof(((struct mimir_stats_v1 *)0)->span_class_size) / sizeof(uint64_t));
    printf("struct.mimir_stats_v1.array.span_empty_spans.count=%zu\n", sizeof(((struct mimir_stats_v1 *)0)->span_empty_spans) / sizeof(uint64_t));
    printf("struct.mimir_stats_v1.array.span_live_objects.count=%zu\n", sizeof(((struct mimir_stats_v1 *)0)->span_live_objects) / sizeof(uint64_t));
    printf("struct.mimir_stats_v1.array.span_total_spans.count=%zu\n", sizeof(((struct mimir_stats_v1 *)0)->span_total_spans) / sizeof(uint64_t));
    P_BOTH("char", char);
    P_BOTH("double", double);
    P_BOTH("float", float);
    P_BOTH("int", int);
    P_BOTH("intptr_t", intptr_t);
    P_BOTH("long", long);
    P_BOTH("long_double", long double);
    P_BOTH("long_long", long long);
    P_BOTH("max_align_t", max_align_t);
    P_BOTH("ptrdiff_t", ptrdiff_t);
    P_BOTH("short", short);
    P_BOTH("size_t", size_t);
    P_BOTH("uint32_t", uint32_t);
    P_BOTH("uint64_t", uint64_t);
    P_BOTH("uintptr_t", uintptr_t);
    P_BOTH("void_ptr", void *);
    printf("typedef.count.public=0\n");
    printf("typedef.note=no public typedef in mimir_alloc.h; size_t comes from <stddef.h>, uint32_t/uint64_t from <stdint.h>\n");
    printf("union.count=0\n");
    printf("union.note=no public union in mimir_alloc.h\n");
    return 0;
}
