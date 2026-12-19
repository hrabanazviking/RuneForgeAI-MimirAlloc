# MA7-S1 - MimirAlloc Mojo bindings module.
#
# contract = include/mimir_alloc.h; bindable surface = the 4 symbols exported by src/api/mimir_alloc.map; the other 9 declared functions are NOT bound (not exported by the .so).
#
# This module wraps EXACTLY the four exported symbols:
#   mimir_malloc, mimir_calloc, mimir_realloc, mimir_free
# via Mojo's std.ffi external_call, signatures mirrored from
# include/mimir_alloc.h:
#   void *mimir_malloc(size_t size);
#   void *mimir_calloc(size_t nmemb, size_t size);
#   void *mimir_realloc(void *ptr, size_t size);
#   void mimir_free(void *ptr);
#
# Type mapping (C ABI -> Mojo), proven in tests/mojo/test_f003.mojo
# on Mojo 1.1.0: void* -> Pointer[UInt8, MutUntrackedOrigin],
# size_t -> UInt64, void return -> NoneType.
# Null checks use the address-test idiom Int(ptr) == 0, as in
# test_f003.mojo (Pointer is non-null by design on this toolchain).

from std.ffi import external_call
from std.memory import Pointer
from std.origin import MutUntrackedOrigin


def mimir_malloc(size: UInt64) -> Pointer[UInt8, MutUntrackedOrigin]:
    return external_call[
        "mimir_malloc", Pointer[UInt8, MutUntrackedOrigin], UInt64
    ](size)


def mimir_calloc(
    nmemb: UInt64, size: UInt64
) -> Pointer[UInt8, MutUntrackedOrigin]:
    return external_call[
        "mimir_calloc",
        Pointer[UInt8, MutUntrackedOrigin],
        UInt64,
        UInt64,
    ](nmemb, size)


def mimir_realloc(
    ptr: Pointer[UInt8, MutUntrackedOrigin], size: UInt64
) -> Pointer[UInt8, MutUntrackedOrigin]:
    return external_call[
        "mimir_realloc",
        Pointer[UInt8, MutUntrackedOrigin],
        Pointer[UInt8, MutUntrackedOrigin],
        UInt64,
    ](ptr, size)


def mimir_free(ptr: Pointer[UInt8, MutUntrackedOrigin]):
    external_call[
        "mimir_free", NoneType, Pointer[UInt8, MutUntrackedOrigin]
    ](ptr)
