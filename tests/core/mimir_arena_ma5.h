/* mimir_arena_ma5.h - TEST-ONLY declarations for MA5-W11.
 *
 * This header lives under tests/core/ on purpose. It is NOT
 * installed, NOT part of the public surface, and NOT a
 * contract document: the public header include/mimir_alloc.h
 * declares exactly the thirteen public entry points and is
 * unchanged by MA5-W11. The functions declared here are the
 * per-arena registry/accounting surface of slice MA5-W11:
 * internal core entry points in the INC-E001-07 shape (b)
 * (the Z-079 budget pair's shape), reachable only by linking
 * the library OBJECTS directly, as `make test-ma5-arena`
 * does. The shared library compiles the core object with
 * hidden visibility and the version script binds every
 * non-public symbol local, so none of them appears in
 * libmimiralloc.so's dynamic symbol table (nm -D stays
 * exactly 13, the W18-verified surface at base 6e327086).
 *
 * The struct definition itself lives in the internal core
 * header src/core/mimir_core.h; this header includes it by
 * relative path so there is exactly one definition of the
 * layout in the tree (the J-002 pattern, INC-J002-03).
 */
#ifndef MIMIR_ARENA_MA5_H
#define MIMIR_ARENA_MA5_H

#include "../../src/core/mimir_core.h"

#endif /* MIMIR_ARENA_MA5_H */
