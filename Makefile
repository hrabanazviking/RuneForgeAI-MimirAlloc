# MimirAlloc - Phase 3 build (slices C-001..C-007).
# Plain Makefile per D-006: portable C11 core, C ABI.
# C-001: public header, stub, contract smoke test.
# C-002: L6 platform layer (src/platform/), exercised by its
#        own standalone test under tests/platform/.
# C-003: real mapping-backed core (src/core/) behind the L1
#        boundary (src/api/); `make test` builds the API, core
#        and platform objects, runs the contract smoke test
#        and the core test under tests/core/.
# C-004: B-007 completeness audit - the audit test under
#        tests/core/ (test_b007.c) runs in `make test`;
#        the audit itself is tests/core/AUDIT_B007_C004.md.
# C-005: calloc/realloc per B-008 - the evidence test under
#        tests/core/ (test_c005.c) runs in `make test`;
#        the slice record is tests/core/NOTES_C005.md.
# C-006: section 6.3 startup / error-path audit - the
#        evidence test under tests/core/ (test_c006.c) runs
#        in `make test`; the audit itself is
#        tests/core/AUDIT_6_3_C006.md. No src/ change.
# C-007: portable unit/contract suite per B-009 - the suite
#        under tests/contract/ (test_c007.c) runs in `make test`
#        and standalone via `make test-c007`; the slice record
#        is tests/contract/NOTES_C007.md.
# D-003: page-size portability proof - the evidence test
#        under tests/platform/ (test_d003.c) runs standalone
#        via `make test-d003`; the audit itself is
#        docs/PAGE_SIZE_PORTABILITY.md and the recorded run
#        is tests/platform/recorded_run_d003.txt.
# C-008: B-008 unsupported-behaviour audit + roadmap S9.3
#        controlled-failure tests - the evidence test under
#        tests/core/ (test_c008.c) runs in `make test`; the
#        audit itself is tests/core/AUDIT_B008_C008.md and
#        the slice record is tests/core/NOTES_C008.md.
#        No src/ change.
# D-004: physical multithread allocate/fill/free test -
#        the evidence test under tests/concurrency/
#        (test_d004.c) runs in `make test` and standalone
#        via `make test-d004`; the summary is
#        docs/PHASE_4_MULTITHREAD_RUN.md and the recorded
#        run is tests/concurrency/recorded_run_d004.txt.

CC      = cc
CFLAGS  = -std=c11 -Wall -Wextra -Werror -pthread -Iinclude -Isrc -O3
# K-004 (Phase 11): -O2 added to the shipped CFLAGS on measured
# evidence only (docs/PHASE_11_PERFORMANCE_K004.md; bench
# tests/core/bench_k004.c, recorded run tests/core/
# recorded_run_k004.txt): small64 median 168->86 ns/op,
# burst256 1488->661 ns/op, large4096 flat (mmap-bound).
# This discharges the INC-K002-02 comparison leg by making
# the optimised flavour the shipped flavour. No source,
# ABI or flag other than -O2 changes.
# Z-035 (Z13 line): -flto added to the shipped CFLAGS on measured
# evidence only (tests/perf/recorded_run_z13_z035.txt; runner
# tests/perf/run_z035.sh, bench tests/perf/bench_k002.c mimir
# leg, allocator objects only, bench TU -O2 in every leg):
# small_churn median 34.18->27.87 ns/op (+18.5%), mixed_batch
# 223.22->148.03 (+33.7%), mixed_lifecycle +11.2%, large_batch
# TIE; replicated in a second interleaved run. -O3 and
# -march=native measured TIE on every workload in both runs
# and are NOT adopted. The four .so link lines also gain -flto
# so the shared libraries link the same LTO objects they are
# compiled from. Note: the static archive now holds LTO
# objects - link it with -flto in CFLAGS (every in-tree
# consumer does); Z-096 re-trials the flag set on the
# near-final core. No source or ABI change.
# Z-096 (Z13 line): final flag matrix on the near-final core
# (tests/perf/recorded_run_z13_z096.txt; runner tests/perf/
# run_z096.sh, summarizer tests/perf/summarize_z096.py; bench
# tests/perf/bench_k002.c mimir leg, allocator objects only,
# bench TU -O2 in every leg; full 2x2x2 factorial over
# -O2/-O3 x -march=native x -flto, 9 reps interleaved, two
# clean runs agree; a third run under co-tenant load agrees
# on adoption and is cited as corroboration only): -O3
# ADOPTED (small_churn 33.72->29.55 ns/op +12.4%,
# mixed_batch 30.79->28.68 +6.9% vs -O2 in run A2, replicated
# +12.5%/+8.6% in run A3; large_batch and mixed_lifecycle
# TIE; vs the old shipped -O2 -flto set -O3 is WIN on both
# small-path workloads, +11.1%/+8.1%). -march=native NOT
# adopted (mixed_batch -6.7% LOSS in A2, -4.8% in A3).
# -flto NOT re-adopted: its Z-035 small-path wins are gone
# on this core (isolated LTO leg TIE on every workload in
# both clean runs), so CFLAGS drop -flto and the five .so
# link lines lose -flto with it; the static archive again
# holds plain objects. The Z-064/Z-065 leaf objects keep
# their -fno-lto (a no-op under this set) and their
# comments record the pre-Z-096 build fact. Shipped set:
# -O3. No source or ABI change.
# J-004 debug flavour (docs/PHASE_10_FOUNDATION_PLAN.md S5.1;
# docs/PHASE_10_DEBUG_REDZONES.md): `make DEBUG=1` adds
# -DMIMIR_DEBUG=1 and directs ALL objects to build-debug/,
# so a debug object can never be linked into a production
# artifact by stale-file accident. Default (no DEBUG) is
# production, byte-for-byte the banked build: BUILD=build
# and CFLAGS unchanged. No runtime flag exists in either
# flavour. `make DEBUG=1 test-debug` runs the full suite
# plus test-j004 under the debug build.
ifeq ($(DEBUG),1)
BUILD   = build-debug
CFLAGS += -DMIMIR_DEBUG=1
else
BUILD   = build
endif

LIBOBJS = $(BUILD)/mimir_alloc.o $(BUILD)/mimir_core.o \
          $(BUILD)/mimir_platform.o $(BUILD)/mimir_arena.o

# ALLFIX H3 (PORT_AUDIT_BUILD H3): build stamp. Objects carry
# no arch/compiler stamp in the old tree, so a CC/CFLAGS/arch
# switch silently reused stale objects. The stamp records
# CC + CFLAGS + target triplet in $(BUILD)/.build-stamp;
# LIBOBJS depend on it and the recipe rewrites it ONLY when
# the content changes, so a stamp change rebuilds the library
# objects and an unchanged stamp rebuilds nothing.
BUILD_STAMP = $(BUILD)/.build-stamp
FORCE:
.PHONY: FORCE
$(BUILD_STAMP): FORCE | $(BUILD)
	@printf '%s|%s|%s\n' '$(CC)' '$(CFLAGS)' '$(shell $(CC) -dumpmachine 2>/dev/null)' > $@.tmp; \
	if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; fi
$(LIBOBJS): $(BUILD_STAMP)

all: $(BUILD)/test_smoke $(BUILD)/test_core $(BUILD)/test_b007 $(BUILD)/test_c005 $(BUILD)/test_c006 $(BUILD)/test_c007 $(BUILD)/test_c008 $(BUILD)/test_d004

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/mimir_alloc.o: src/api/mimir_alloc.c include/mimir_alloc.h src/core/mimir_core.h | $(BUILD)
	$(CC) $(CFLAGS) -c src/api/mimir_alloc.c -o $@

$(BUILD)/mimir_arena.o: src/core/mimir_arena.c include/mimir_arena.h src/core/mimir_core.h | $(BUILD)
	$(CC) $(CFLAGS) -c src/core/mimir_arena.c -o $@

$(BUILD)/mimir_core.o: src/core/mimir_core.c src/core/mimir_core.h src/platform/mimir_platform.h | $(BUILD)
	$(CC) $(CFLAGS) -c src/core/mimir_core.c -o $@

$(BUILD)/mimir_platform.o: src/platform/mimir_platform.c src/platform/mimir_platform.h | $(BUILD)
	$(CC) $(CFLAGS) -c src/platform/mimir_platform.c -o $@

$(BUILD)/test_smoke.o: tests/contract/test_smoke.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/contract/test_smoke.c -o $@

$(BUILD)/test_core.o: tests/core/test_core.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_core.c -o $@

$(BUILD)/test_b007.o: tests/core/test_b007.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_b007.c -o $@

$(BUILD)/test_c005.o: tests/core/test_c005.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_c005.c -o $@

$(BUILD)/test_c006.o: tests/core/test_c006.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_c006.c -o $@

$(BUILD)/test_c007.o: tests/contract/test_c007.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/contract/test_c007.c -o $@

$(BUILD)/test_c008.o: tests/core/test_c008.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_c008.c -o $@

$(BUILD)/test_d004.o: tests/concurrency/test_d004.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/concurrency/test_d004.c -o $@

$(BUILD)/test_smoke: $(LIBOBJS) $(BUILD)/test_smoke.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_smoke.o -o $@

$(BUILD)/test_core: $(LIBOBJS) $(BUILD)/test_core.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_core.o -o $@

$(BUILD)/test_b007: $(LIBOBJS) $(BUILD)/test_b007.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_b007.o -o $@

$(BUILD)/test_c005: $(LIBOBJS) $(BUILD)/test_c005.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_c005.o -o $@

$(BUILD)/test_c006: $(LIBOBJS) $(BUILD)/test_c006.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_c006.o -o $@

$(BUILD)/test_c007: $(LIBOBJS) $(BUILD)/test_c007.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_c007.o -o $@

$(BUILD)/test_c008: $(LIBOBJS) $(BUILD)/test_c008.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_c008.o -o $@

$(BUILD)/test_d004: $(LIBOBJS) $(BUILD)/test_d004.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_d004.o -o $@

test: $(BUILD)/test_smoke $(BUILD)/test_core $(BUILD)/test_b007 $(BUILD)/test_c005 $(BUILD)/test_c006 $(BUILD)/test_c007 $(BUILD)/test_c008 $(BUILD)/test_d004
	./$(BUILD)/test_smoke
	./$(BUILD)/test_core
	./$(BUILD)/test_b007
	./$(BUILD)/test_c005
	./$(BUILD)/test_c006
	./$(BUILD)/test_c007
	./$(BUILD)/test_c008
	./$(BUILD)/test_d004

test-c007: $(BUILD)/test_c007
	./$(BUILD)/test_c007

clean:
	rm -rf build build-debug build-hardened

.PHONY: all test test-c007 test-d003 test-d004 test-d005 test-d006 test-d007 test-d008 clean

$(BUILD)/test_d003.o: tests/platform/test_d003.c include/mimir_alloc.h src/platform/mimir_platform.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/platform/test_d003.c -o $@

$(BUILD)/test_d003: $(LIBOBJS) $(BUILD)/test_d003.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_d003.o -o $@

test-d003: $(BUILD)/test_d003
	./$(BUILD)/test_d003

test-d004: $(BUILD)/test_d004
	./$(BUILD)/test_d004

# ALLFIX-ATFORK (R-02): fork-coverage proof -- quiescent fork,
# fork under contention, fork+exec, nested fork in the child.
# Standalone on purpose (like test-d003/test-d004): `make test`
# composition is unchanged. The binary carries an alarm(90)
# self-guard and the run is wrapped in timeout so a wedged
# child is a visible FAIL, never a silent hang.
$(BUILD)/test_allfix_atfork.o: tests/concurrency/test_allfix_atfork.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/concurrency/test_allfix_atfork.c -o $@

$(BUILD)/test_allfix_atfork: $(LIBOBJS) $(BUILD)/test_allfix_atfork.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_allfix_atfork.o -o $@

test-allfix-atfork: $(BUILD)/test_allfix_atfork
	timeout 120 ./$(BUILD)/test_allfix_atfork

.PHONY: test-allfix-atfork

# D-005: cross-compilation probe - builds and runs the
# freestanding x86-64 probe (tests/cross/probe_freestanding.c)
# via clang --target=x86_64-linux-gnu + ld.gold, executed
# under Box64/binfmt (scripts/cross/build_x86_64_
# freestanding_probe.sh). Standalone on purpose: it is NOT
# part of `make test` and proves nothing about running the
# allocator itself on x86-64 - no x86-64 libc sysroot exists
# on the Pi. See docs/PHASE_4_CROSS_COMPILATION_AND_CI.md.
test-d005:
	@if [ "$(shell uname -m)" = "x86_64" ]; then \
		echo "test-d005: native x86-64 host - the ARM-host freestanding cross probe is not applicable here; the native suite is 'make test' (PORT_AUDIT_BUILD M2)."; \
	else \
		./scripts/cross/build_x86_64_freestanding_probe.sh; \
	fi

# D-006: Android toolchain readiness probe - runs the
# read-only probe (scripts/android/probe_android_
# toolchain.sh) and reports PRESENT/ABSENT for every
# component of an Android NDK build road on this host.
# Standalone on purpose: it is NOT part of `make test`
# and proves nothing about building or running the
# allocator for Android - no Android NDK exists on the
# Pi. See docs/PHASE_4_ANDROID_BUILD_PLAN.md.
test-d006:
	./scripts/android/probe_android_toolchain.sh

# D-007: Android physical-device test program - the
# on-device test under tests/android/ (test_d007.c),
# built and run NATIVELY here as a logic check only.
# Standalone on purpose: it is NOT part of `make test`
# and a native PASS is NOT an Android result - the
# on-device run on the Samsung SM-X400 is OWED until an
# NDK build road (D-006) and a device road exist. See
# docs/PHASE_4_ANDROID_DEVICE_PACKET.md.
$(BUILD)/test_d007.o: tests/android/test_d007.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/android/test_d007.c -o $@

$(BUILD)/test_d007: $(LIBOBJS) $(BUILD)/test_d007.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_d007.o -o $@

test-d007: $(BUILD)/test_d007
	./$(BUILD)/test_d007

# D-008: libc / alignment compatibility probe - the
# evidence test under tests/compat/ (test_d008.c) measures
# returned-pointer alignment for the four public symbols
# across odd, boundary and large sizes and the calloc /
# realloc paths, checked against _Alignof(max_align_t).
# Standalone on purpose via `make test-d008`: it is NOT
# part of `make test`. See
# docs/LIBC_ALIGNMENT_COMPATIBILITY.md and the recorded
# run tests/compat/recorded_run_d008.txt.
$(BUILD)/test_d008.o: tests/compat/test_d008.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/compat/test_d008.c -o $@

$(BUILD)/test_d008: $(LIBOBJS) $(BUILD)/test_d008.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_d008.o -o $@

test-d008: $(BUILD)/test_d008
	./$(BUILD)/test_d008

# E-002: shared-library build with controlled symbol
# visibility - libmimiralloc.so is built from DEDICATED PIC
# objects under build/pic/ (the banked objects are compiled
# without -fPIC; see INC-D002-03) and linked with the export
# contract in src/api/mimir_alloc.map. The API object is
# compiled with -fvisibility=default (its only definitions
# are the four public entry points); the core and platform
# objects are compiled with -fvisibility=hidden, and the
# version script additionally binds every non-public symbol
# local, so the defined dynamic exports are exactly
# mimir_malloc, mimir_free, mimir_calloc and mimir_realloc.
# The consumer evidence test under tests/abi/ (test_e002.c)
# links against the .so and runs standalone via
# `make test-e002`; the recorded inspection is
# tests/abi/recorded_run_e002.txt and the slice record is
# docs/SHARED_LIBRARY_BUILD.md. Standalone on purpose: `lib`
# and `test-e002` are NOT part of `make test`, whose
# composition is unchanged by this slice.
PICDIR  = $(BUILD)/pic
PICOBJS = $(PICDIR)/mimir_alloc_pic.o $(PICDIR)/mimir_core_pic.o \
          $(PICDIR)/mimir_platform_pic.o
MAPFILE = src/api/mimir_alloc.map

$(PICDIR):
	mkdir -p $(PICDIR)

$(PICDIR)/mimir_alloc_pic.o: src/api/mimir_alloc.c include/mimir_alloc.h src/core/mimir_core.h | $(PICDIR)
	$(CC) $(CFLAGS) -fPIC -fvisibility=default -c src/api/mimir_alloc.c -o $@

$(PICDIR)/mimir_core_pic.o: src/core/mimir_core.c src/core/mimir_core.h src/platform/mimir_platform.h | $(PICDIR)
	$(CC) $(CFLAGS) -fPIC -fvisibility=hidden -c src/core/mimir_core.c -o $@

$(PICDIR)/mimir_platform_pic.o: src/platform/mimir_platform.c src/platform/mimir_platform.h | $(PICDIR)
	$(CC) $(CFLAGS) -fPIC -fvisibility=hidden -c src/platform/mimir_platform.c -o $@

$(BUILD)/libmimiralloc.so: $(PICOBJS) $(MAPFILE) | $(BUILD)
	$(CC) -shared -Wl,--version-script=$(MAPFILE) -o $@ $(PICOBJS) -pthread

lib: $(BUILD)/libmimiralloc.so

$(BUILD)/test_e002.o: tests/abi/test_e002.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/test_e002.c -o $@

$(BUILD)/test_e002: $(BUILD)/libmimiralloc.so $(BUILD)/test_e002.o
	$(CC) $(CFLAGS) $(BUILD)/test_e002.o -L$(BUILD) -lmimiralloc -Wl,-rpath,'$$ORIGIN' -o $@

test-e002: $(BUILD)/test_e002
	./$(BUILD)/test_e002

.PHONY: lib test-e002

# ------------------------------------------------------------------
# ALLFIX E7: R3 consumer route (dlopen/dlsym) proof -
# tests/abi/test_r3_dlopen.c, untested by decision since
# Phase 5 (LIMITATIONS O-11). The consumer links NOTHING of
# MimirAlloc (only -ldl): it dlopens the built default and
# interpose libraries, resolves all thirteen public symbols
# with dlsym, and runs alloc/free cycles through the
# resolved pointers. Standalone via make test-r3-dlopen;
# NOT part of make test (standing gate counts untouched).
# ------------------------------------------------------------------
$(BUILD)/test_r3_dlopen.o: tests/abi/test_r3_dlopen.c | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/test_r3_dlopen.c -o $@

$(BUILD)/test_r3_dlopen: $(BUILD)/test_r3_dlopen.o $(BUILD)/libmimiralloc.so $(BUILD)/libmimiralloc_interpose.so
	$(CC) $(CFLAGS) $(BUILD)/test_r3_dlopen.o -ldl -o $@

test-r3-dlopen: $(BUILD)/test_r3_dlopen
	./$(BUILD)/test_r3_dlopen $(CURDIR)/$(BUILD)/libmimiralloc.so $(CURDIR)/$(BUILD)/libmimiralloc_interpose.so

.PHONY: test-r3-dlopen

# E-003: static library + static/dynamic link-route proof -
# the archive target under build/libmimiralloc.a packages
# the three banked library objects (LIBOBJS) with ar. The
# consumer under tests/abi/ (test_e003.c) exercises the
# full allocation lifecycle through the four public
# symbols only. R1 (static) is proven by the standalone
# `make test-e003` target and the recorded run
# tests/abi/recorded_run_e003.txt; R2 (dynamic) is OWED
# to E-002's shared library - no .so target exists at
# this base. Standalone on purpose: `make test`
# composition is unchanged. See
# docs/PHASE_5_LINK_ROUTES_E003.md.
STATICLIB = $(BUILD)/libmimiralloc.a

$(BUILD)/libmimiralloc.a: $(LIBOBJS)
	ar rcs $@ $(LIBOBJS)

static-lib: $(BUILD)/libmimiralloc.a

$(BUILD)/test_e003_static: tests/abi/test_e003.c $(BUILD)/libmimiralloc.a | $(BUILD)
	$(CC) $(CFLAGS) tests/abi/test_e003.c $(BUILD)/libmimiralloc.a -o $@ -Wl,-Map,$(BUILD)/test_e003_static.map

test-e003: $(BUILD)/test_e003_static
	./$(BUILD)/test_e003_static

.PHONY: static-lib test-e003

# E-004: independent test executable binding proof -
# the consumer under tests/abi/ (test_e004.c) is a new,
# independent program linked ONLY against the shared
# library built by `make lib` (build/libmimiralloc.so).
# It proves at run time that its undefined mimir_*
# references bind to libmimiralloc.so (nm/readelf, ldd
# and LD_DEBUG=bindings evidence in
# tests/abi/recorded_run_e004.txt) and passes the full
# allocation lifecycle through that dynamically bound
# library. This slice also closes INC-E003-01 by running
# the R2 proving commands E-003 recorded. Standalone via
# `make test-e004`; NOT part of `make test`, whose
# composition is unchanged. See
# docs/PHASE_5_BINDING_PROOF_E004.md.
$(BUILD)/test_e004.o: tests/abi/test_e004.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/test_e004.c -o $@

$(BUILD)/test_e004: $(BUILD)/libmimiralloc.so $(BUILD)/test_e004.o
	$(CC) $(CFLAGS) $(BUILD)/test_e004.o -L$(BUILD) -lmimiralloc -Wl,-rpath,'$$ORIGIN' -o $@

test-e004: $(BUILD)/test_e004
	./$(BUILD)/test_e004

.PHONY: test-e004

# E-005: visible allocation counter / explicit audit hook -
# the internal audit counters in src/api/mimir_alloc.c
# (L1 call counters) and src/core/mimir_core.c (mapping
# published/retired counters) are INC-E001-07 shape (b):
# readable only through a test-only build, never exported
# from libmimiralloc.so (proven in the recorded run by
# nm -D staying at exactly 4 and by an audit-reference
# link probe against the .so failing). Two standalone
# legs: `make test-e005` links the library OBJECTS into
# tests/abi/test_e005.c and checks the counters exactly
# across a lifecycle script with a libc-bypass negative
# phase; `make test-e005-dyn` links tests/abi/
# test_e005_dyn.c against the .so only and proves the
# same call path from outside via descriptor validation
# and mapped-bytes accounting (shape (a) leg). The slice
# record is docs/PHASE_5_AUDIT_HOOK_E005.md and the
# recorded run is tests/abi/recorded_run_e005.txt.
# Standalone on purpose: neither target is part of
# `make test`, whose composition is unchanged.
$(BUILD)/test_e005.o: tests/abi/test_e005.c tests/abi/mimir_audit_e005.h include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/test_e005.c -o $@

$(BUILD)/test_e005: $(LIBOBJS) $(BUILD)/test_e005.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_e005.o -o $@

test-e005: $(BUILD)/test_e005
	./$(BUILD)/test_e005

$(BUILD)/test_e005_dyn.o: tests/abi/test_e005_dyn.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/test_e005_dyn.c -o $@

$(BUILD)/test_e005_dyn: $(BUILD)/libmimiralloc.so $(BUILD)/test_e005_dyn.o
	$(CC) $(CFLAGS) $(BUILD)/test_e005_dyn.o -L$(BUILD) -lmimiralloc -Wl,-rpath,'$$ORIGIN' -o $@

test-e005-dyn: $(BUILD)/test_e005_dyn
	./$(BUILD)/test_e005_dyn

.PHONY: test-e005 test-e005-dyn

# E-006: aligned-allocation surface assessment -
# the evidence test under tests/abi/ (test_e006.c) is
# linked ONLY against the shared library built by
# `make lib` (build/libmimiralloc.so), in the E-004
# route, and measures the actual alignment of pointers
# returned by the four public symbols across sizes and
# through the calloc/realloc lifecycles: the contract
# floor (_Alignof(max_align_t)) as checks, the page
# modulus as printed observations only (INC-D008-08).
# Standalone via `make test-e006`; NOT part of
# `make test`, whose composition is unchanged. No
# aligned-allocation entry point is added by this
# slice (hard law: no silent ABI expansion). See
# docs/PHASE_5_ALIGNED_SURFACE_E006.md and the recorded
# run tests/abi/recorded_run_e006.txt.
$(BUILD)/test_e006.o: tests/abi/test_e006.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/test_e006.c -o $@

$(BUILD)/test_e006: $(BUILD)/libmimiralloc.so $(BUILD)/test_e006.o
	$(CC) $(CFLAGS) $(BUILD)/test_e006.o -L$(BUILD) -lmimiralloc -Wl,-rpath,'$$ORIGIN' -o $@

test-e006: $(BUILD)/test_e006
	./$(BUILD)/test_e006

.PHONY: test-e006

# E-007: C++ consumption variants - the consumer under
# tests/abi/ (test_e007.cpp) is a C++ translation unit
# that includes include/mimir_alloc.h under its existing
# extern "C" guards and exercises the full allocation
# lifecycle through the four public symbols only, linked
# ONLY against the shared library built by `make lib`
# (build/libmimiralloc.so), in the R2 dynamic route named
# by E-004. Its undefined mimir_* references leave the
# C++ object UNMANGLED and bind to the C library (binding
# evidence in tests/abi/recorded_run_e007.txt). The two
# header-only TUs (header_only_e007.cpp / .c) are compiled
# to objects by the same target as the standing header
# C++-clean / C11-clean proof. No C++ native surface is
# added: no operator new/delete, no C++-name entry point;
# the dynamic exports stay exactly the four C symbols.
# Standalone via `make test-e007`; NOT part of `make test`,
# whose composition is unchanged. See
# docs/PHASE_5_CPP_CONSUMPTION_E007.md.
CXX      = c++
CXXFLAGS = -std=c++17 -Wall -Wextra -Werror -pthread -Iinclude

$(BUILD)/test_e007.o: tests/abi/test_e007.cpp include/mimir_alloc.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -c tests/abi/test_e007.cpp -o $@

$(BUILD)/test_e007: $(BUILD)/libmimiralloc.so $(BUILD)/test_e007.o
	$(CXX) $(CXXFLAGS) $(BUILD)/test_e007.o -L$(BUILD) -lmimiralloc -Wl,-rpath,'$$ORIGIN' -o $@

$(BUILD)/header_only_e007_cpp.o: tests/abi/header_only_e007.cpp include/mimir_alloc.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -c tests/abi/header_only_e007.cpp -o $@

$(BUILD)/header_only_e007_c.o: tests/abi/header_only_e007.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/header_only_e007.c -o $@

test-e007: $(BUILD)/test_e007 $(BUILD)/header_only_e007_cpp.o $(BUILD)/header_only_e007_c.o
	./$(BUILD)/test_e007

.PHONY: test-e007

# E-008: startup ordering + cross-module ownership -
# the peer module under tests/abi/ (test_e008_peer.c) is
# built as its OWN shared library, build/libe008peer.so,
# linked against build/libmimiralloc.so, so the main
# consumer (test_e008_main.c) and the peer are two
# distinct ELF modules whose mimir_* references both
# bind to the one libmimiralloc.so instance (DT_NEEDED
# on both, LD_DEBUG evidence in
# tests/abi/recorded_run_e008.txt). The peer's
# constructor allocates through mimir_malloc before
# main; its destructor verifies and frees that block
# after main. Three companion programs complete the
# slice: test_e008_first.c (allocation as the very
# first MimirAlloc call of a program),
# test_e008_threads.c (first calls raced from 8
# threads, foundation plan T8's second startup case),
# and test_e008_mixed.c (the mixed-allocator SAFE
# probes: E-005 audit counters prove libc calls move
# no MimirAlloc counter; NO foreign pointer is ever
# passed to a mimir_* entry point - foreign free is
# contract UB with no promised rejection, INC-E008-01).
# Standalone via `make test-e008`; NOT part of
# `make test`, whose composition is unchanged. See
# docs/PHASE_5_STARTUP_OWNERSHIP_E008.md.
PEERLIB = $(BUILD)/libe008peer.so

$(PICDIR)/test_e008_peer_pic.o: tests/abi/test_e008_peer.c tests/abi/test_e008_peer.h include/mimir_alloc.h | $(PICDIR)
	$(CC) $(CFLAGS) -fPIC -c tests/abi/test_e008_peer.c -o $@

$(PEERLIB): $(BUILD)/libmimiralloc.so $(PICDIR)/test_e008_peer_pic.o
	$(CC) -shared $(PICDIR)/test_e008_peer_pic.o -L$(BUILD) -lmimiralloc -Wl,-rpath,'$$ORIGIN' -o $@

$(BUILD)/test_e008_main.o: tests/abi/test_e008_main.c tests/abi/test_e008_peer.h include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/test_e008_main.c -o $@

$(BUILD)/test_e008: $(PEERLIB) $(BUILD)/test_e008_main.o
	$(CC) $(CFLAGS) $(BUILD)/test_e008_main.o -L$(BUILD) -le008peer -lmimiralloc -Wl,-rpath,'$$ORIGIN' -o $@

$(BUILD)/test_e008_first.o: tests/abi/test_e008_first.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/test_e008_first.c -o $@

$(BUILD)/test_e008_first: $(BUILD)/libmimiralloc.so $(BUILD)/test_e008_first.o
	$(CC) $(CFLAGS) $(BUILD)/test_e008_first.o -L$(BUILD) -lmimiralloc -Wl,-rpath,'$$ORIGIN' -o $@

$(BUILD)/test_e008_threads.o: tests/abi/test_e008_threads.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/test_e008_threads.c -o $@

$(BUILD)/test_e008_threads: $(BUILD)/libmimiralloc.so $(BUILD)/test_e008_threads.o
	$(CC) $(CFLAGS) $(BUILD)/test_e008_threads.o -L$(BUILD) -lmimiralloc -Wl,-rpath,'$$ORIGIN' -o $@

$(BUILD)/test_e008_mixed.o: tests/abi/test_e008_mixed.c tests/abi/mimir_audit_e005.h include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/test_e008_mixed.c -o $@

$(BUILD)/test_e008_mixed: $(LIBOBJS) $(BUILD)/test_e008_mixed.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_e008_mixed.o -o $@

test-e008: $(BUILD)/test_e008_first $(BUILD)/test_e008_threads $(BUILD)/test_e008_mixed $(BUILD)/test_e008
	./$(BUILD)/test_e008_first
	./$(BUILD)/test_e008_threads
	./$(BUILD)/test_e008_mixed
	./$(BUILD)/test_e008

.PHONY: test-e008

# F-003: Mojo boundary wiring (B2+B1) - the generated Mojo
# program under tests/mojo/ (test_f003.mojo) calls the four
# namespaced mimir_* symbols explicitly from Mojo via
# std.ffi external_call, with build/libmimiralloc.so placed
# on its link line through mojo build's documented -Xlinker
# flags (F-001 boundary B2). Standalone via
# `make test-f003`; NOT part of `make test`, whose
# composition is unchanged, and `make test` does not depend
# on Mojo being present - this target is the only one that
# invokes mojo, using the `mojo` found on PATH (on the Pi,
# the pixi wrapper). See docs/PHASE_6_BOUNDARY_WIRING_F003.md
# and tests/mojo/recorded_run_f003.txt.
MOJO ?= mojo

$(BUILD)/test_f003: tests/mojo/test_f003.mojo $(BUILD)/libmimiralloc.so | $(BUILD)
	$(MOJO) build -o $@ tests/mojo/test_f003.mojo -Xlinker -L$(BUILD) -Xlinker -lmimiralloc -Xlinker -rpath -Xlinker '$$ORIGIN'

test-f003: $(BUILD)/test_f003
	./$(BUILD)/test_f003

.PHONY: test-f003

# F-004: minimal Mojo program run (Phase 6, T3) - the
# evidence program under tests/mojo/ (test_f004.mojo) is
# built with `mojo build` and run natively via the
# standalone target `make test-f004-mojo`. Mojo-guarded on
# purpose: when no `mojo` is on PATH the target prints a
# skip line and exits 0, so the C suite never depends on
# Mojo. Standalone on purpose: it is NOT part of
# `make test`, whose composition is unchanged. The WITH
# (MimirAlloc-wired) leg is OWED to F-003's banked boundary
# (see docs/PHASE_6_MINIMAL_MOJO_RUN_F004.md); this target
# runs the WITHOUT baseline leg only. The recorded run is
# tests/mojo/recorded_run_f004.txt.
test-f004-mojo:
	@if command -v mojo >/dev/null 2>&1; then \
		mkdir -p $(BUILD); \
		timeout 180 mojo build tests/mojo/test_f004.mojo -o $(BUILD)/test_f004_mojo && ./$(BUILD)/test_f004_mojo; \
	else \
		echo "test-f004-mojo: mojo not on PATH - SKIPPED (Mojo-guarded standalone target)"; \
	fi

.PHONY: test-f004-mojo

# F-005: allocator-use proof on the Mojo path (binding
# grade) - the two generated Mojo programs under
# tests/mojo/ upgrade F-003's verdict+linkage proof to
# binding grade, adapting E-004's binding proof and
# E-005's two legs to the Mojo path. DYNAMIC leg:
# tests/mojo/test_f005.mojo is linked against
# build/libmimiralloc.so (the F-003 B2 boundary) plus the
# test-only observer build/libf005probe.so (from
# tests/mojo/f005_probe.c: descriptor validation +
# /proc/self/maps mapped-bytes accounting, E-005 dynamic
# leg); the recorded run adds LD_DEBUG=bindings evidence
# (E-004's shape). STATIC leg:
# tests/mojo/test_f005_audit.mojo links the library
# OBJECTS and the getter object build/f005_audit.o (from
# tests/mojo/f005_audit.c) directly, so the program reads
# the six internal E-005 audit counters its own mimir_*
# calls move, exactly as `make test-e005` does in C.
# Standalone via `make test-f005`; NOT part of `make
# test`, whose composition is unchanged, and `make test`
# does not depend on Mojo being present - this target is
# (with test-f003) one of the only ones that invoke mojo,
# using the `mojo` found on PATH. See
# docs/PHASE_6_ALLOCATOR_USE_PROOF_F005.md and
# tests/mojo/recorded_run_f005.txt.
$(BUILD)/libf005probe.so: tests/mojo/f005_probe.c | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -fPIC -shared tests/mojo/f005_probe.c -o $@

$(BUILD)/test_f005: tests/mojo/test_f005.mojo $(BUILD)/libmimiralloc.so $(BUILD)/libf005probe.so | $(BUILD)
	$(MOJO) build -o $@ tests/mojo/test_f005.mojo -Xlinker -L$(BUILD) -Xlinker -lmimiralloc -Xlinker -lf005probe -Xlinker -rpath -Xlinker '$$ORIGIN'

$(BUILD)/f005_audit.o: tests/mojo/f005_audit.c | $(BUILD)
	$(CC) $(CFLAGS) -c tests/mojo/f005_audit.c -o $@

$(BUILD)/test_f005_audit: tests/mojo/test_f005_audit.mojo $(LIBOBJS) $(BUILD)/f005_audit.o | $(BUILD)
	$(MOJO) build -o $@ tests/mojo/test_f005_audit.mojo -Xlinker $(BUILD)/mimir_alloc.o -Xlinker $(BUILD)/mimir_core.o -Xlinker $(BUILD)/mimir_platform.o -Xlinker $(BUILD)/f005_audit.o -Xlinker -lpthread

test-f005: $(BUILD)/test_f005 $(BUILD)/test_f005_audit
	./$(BUILD)/test_f005
	./$(BUILD)/test_f005_audit

.PHONY: test-f005

# F-006: representative program repeated-compile comparison
# (Phase 6, tasks T4+T6) - the harness under tests/mojo/
# (run_f006_compare.sh) runs a bounded repeated series
# (5 builds + 5 runs per leg) for the WITHOUT leg
# (tests/mojo/test_f004.mojo, F-004 baseline, no boundary)
# and the WITH leg (tests/mojo/test_f005.mojo dynamic leg,
# the F-003 B2 boundary as proven binding-grade by F-005),
# on this tree's revision, and prints the full record.
# Standalone via `make test-f006`; NOT part of `make test`,
# whose composition is unchanged, and `make test` does not
# depend on Mojo being present - this target is (with
# test-f003/test-f004-mojo/test-f005) one of the only ones
# that invoke mojo, using the `mojo` found on PATH. The
# recorded run is tests/mojo/recorded_run_f006.txt; the
# slice record is
# docs/PHASE_6_REPEATED_COMPILE_COMPARISON_F006.md.
test-f006: $(BUILD)/libmimiralloc.so $(BUILD)/libf005probe.so
	bash tests/mojo/run_f006_compare.sh

.PHONY: test-f006

# F-007: relevant upstream test execution record (Phase 6,
# task T5) - the probe under tests/mojo/
# (run_f007_upstream_probe.sh) re-verifies, read-only and in
# seconds, what F-007 established by execution: the installed
# package ships no upstream tests; Mojo 1.1.0 has no `mojo
# test` subcommand but `mojo run` (with the documented -I
# package path for test_utils) executes a relevant subset of
# the 1.2.0.dev stdlib test files from the operator-local
# checkout against the installed 1.1.0 stdlib (112 tests, all
# passed at F-007); the rest of the subset is compile-blocked
# by version skew, and the lit / C++ unit suites cannot run
# (no lit, no same-source built toolchain). The probe prints
# PRESENT/ABSENT-style verdicts per component and exits 0
# when the probe itself completes (D-006 probe shape).
# Standalone via `make test-f007`; NOT part of `make test`,
# whose composition is unchanged. The full execution record
# is tests/mojo/recorded_run_f007.txt; the slice record is
# docs/PHASE_6_UPSTREAM_TESTS_F007.md.
test-f007:
	bash tests/mojo/run_f007_upstream_probe.sh

.PHONY: test-f007

# G-001: Phase 3 baseline micro-probe - the probe under
# tests/perf/ (probe_g001.c) measures allocation latency
# distribution and retained memory (VmRSS) for the banked
# mapping-per-allocation allocator (mimir leg) and for the
# platform allocator in the identical shape (libc leg).
# Standalone via make test-g001; NOT part of make test,
# whose composition is unchanged. Recorded run:
# tests/perf/recorded_run_g001.txt; slice record:
# docs/PHASE_7_FOUNDATION_PLAN.md.
$(BUILD)/probe_g001.o: tests/perf/probe_g001.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/perf/probe_g001.c -o $@

$(BUILD)/probe_g001: $(LIBOBJS) $(BUILD)/probe_g001.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/probe_g001.o -o $@

test-g001: $(BUILD)/probe_g001
	./$(BUILD)/probe_g001 mimir
	./$(BUILD)/probe_g001 libc

.PHONY: test-g001

# G-003: Phase 7 small-object path evidence test - the
# test under tests/core/ (test_g003.c) exercises the
# size-class span path of docs/PHASE_7_SIZE_CLASSES_G002.md
# as implemented in src/core/mimir_core.c: R-1 routing via
# the E-005 mapping counters and the G-003 span/object
# counters (tests/core/mimir_small_g003.h), alignment,
# pattern/non-overlap, bounded reuse, the two-registry
# free path (R-4), calloc class-extent zeroing (R-2),
# realloc cases (R-3 / B-008), and a G-001-shaped latency
# leg. Standalone via `make test-g003`; NOT part of
# `make test`, whose composition is unchanged. Recorded
# run: tests/core/recorded_run_g003.txt; slice record:
# docs/PHASE_7_SMALL_OBJECT_PATH_G003.md.
$(BUILD)/test_g003.o: tests/core/test_g003.c include/mimir_alloc.h tests/core/mimir_small_g003.h tests/abi/mimir_audit_e005.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_g003.c -o $@

$(BUILD)/test_g003: $(LIBOBJS) $(BUILD)/test_g003.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_g003.o -o $@

test-g003: $(BUILD)/test_g003
	./$(BUILD)/test_g003

.PHONY: test-g003

# G-004: Phase 7 central fallback integration evidence
# test - the test under tests/core/ (test_g004.c) audits
# the integration of the G-003 size-class span path with
# the Phase 3 mapping-per-allocation central fallback:
# R-1 boundary routing via both counter sets, span
# exhaustion, retirement beyond the retention bound, the
# two-registry free path (R-4) interleaved and under
# posture probes, the realloc matrix (R-3), calloc (R-2)
# and defined failures. Standalone via `make test-g004`;
# NOT part of `make test`, whose composition is
# unchanged. Recorded run: tests/core/
# recorded_run_g004.txt; slice record:
# docs/PHASE_7_CENTRAL_FALLBACK_G004.md.
$(BUILD)/test_g004.o: tests/core/test_g004.c include/mimir_alloc.h tests/core/mimir_small_g003.h tests/abi/mimir_audit_e005.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_g004.c -o $@

$(BUILD)/test_g004: $(LIBOBJS) $(BUILD)/test_g004.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_g004.o -o $@

test-g004: $(BUILD)/test_g004
	./$(BUILD)/test_g004

.PHONY: test-g004

# G-005: Phase 7 reclaim policy + idle-thread retained-
# memory measurement - the evidence test under tests/core/
# (test_g005.c) verifies the reclaim policy defined in
# docs/PHASE_7_RECLAIM_POLICY_G005.md (RP-1..RP-5) as
# implemented by G-003 in src/core/mimir_core.c: per-class
# empty-span retention bound (2), synchronous release of
# the span that exceeds the bound at free time, churn
# stability, and the idle-thread case (no thread-local
# cache exists, so idle threads retain nothing beyond the
# global per-class bound). It reads the G-003 span/object
# counters via tests/core/mimir_small_g003.h and VmRSS as
# a process-level cross-check only. Standalone via
# `make test-g005`; NOT part of `make test`, whose
# composition is unchanged. Recorded run:
# tests/core/recorded_run_g005.txt.
$(BUILD)/test_g005.o: tests/core/test_g005.c include/mimir_alloc.h tests/core/mimir_small_g003.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_g005.c -o $@

$(BUILD)/test_g005: $(LIBOBJS) $(BUILD)/test_g005.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_g005.o -o $@

test-g005: $(BUILD)/test_g005
	./$(BUILD)/test_g005

.PHONY: test-g005

# G-006: Phase 7 thread exit handling - the evidence
# test under tests/core/ (test_g006.c) verifies the
# thread-exit posture scoped by INC-G005-04: the core
# holds no per-thread state (no _Thread_local / __thread
# / pthread-key state in src/), so thread exit drains
# nothing and allocations outlive their allocating
# thread in the global registries. It proves by
# execution: exit-while-holding small + large blocks
# freed afterwards from the main thread via the
# two-registry free path, exits concurrent with other
# threads allocating/freeing, many short-lived churning
# threads, and pthread_exit vs return equivalence. It
# reads the E-005 mapping counters and the G-003
# span/object counters at quiescent (post-join) points
# only. Standalone via `make test-g006`; NOT part of
# `make test`, whose composition is unchanged. Recorded
# run: tests/core/recorded_run_g006.txt; slice record:
# docs/PHASE_7_THREAD_EXIT_G006.md.
$(BUILD)/test_g006.o: tests/core/test_g006.c include/mimir_alloc.h tests/core/mimir_small_g003.h tests/abi/mimir_audit_e005.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_g006.c -o $@

$(BUILD)/test_g006: $(LIBOBJS) $(BUILD)/test_g006.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_g006.o -o $@

test-g006: $(BUILD)/test_g006
	./$(BUILD)/test_g006

.PHONY: test-g006

# G-007: Phase 7 tuning parameters evidence test - the
# test under tests/core/ (test_g007.c) verifies the
# tuning surface of docs/PHASE_7_TUNING_PARAMETERS_G007.md:
# the G-005 RP-2 per-class empty-span retention bound is
# configurable through the test-only setter/getter pair of
# tests/core/mimir_tune_g007.h (INC-E001-07 shape (b)),
# with invalid values refused and the previous value kept,
# the effective value readable back exactly, and the
# unconfigured default (2) reproducing the G-005 P1 shape
# exactly, all counted via the G-003 span counters
# (tests/core/mimir_small_g003.h). Standalone via
# `make test-g007`; NOT part of `make test`, whose
# composition is unchanged. Recorded run:
# tests/core/recorded_run_g007.txt.
$(BUILD)/test_g007.o: tests/core/test_g007.c include/mimir_alloc.h tests/core/mimir_small_g003.h tests/core/mimir_tune_g007.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_g007.c -o $@

$(BUILD)/test_g007: $(LIBOBJS) $(BUILD)/test_g007.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_g007.o -o $@

test-g007: $(BUILD)/test_g007
	./$(BUILD)/test_g007

.PHONY: test-g007

# G-008: Phase 7 repeated load/unload + multitasking
# responsiveness record - the harness under tests/core/
# (test_g008.c) consumes build/libmimiralloc.so ONLY via
# dlopen/dlsym/dlclose (it links -ldl, never the library
# objects), running 50 bounded load/unload cycles with a
# small synthetic workload per cycle, /proc/self/maps +
# VmRSS state-carry-over evidence, and an orphan probe;
# its churn mode is driven by the responsiveness probe
# script tests/core/run_g008_probe.sh (Samtal HTTP +
# /bin/true latency, baseline vs 2-thread bounded churn).
# Standalone via `make test-g008`; NOT part of
# `make test`, whose composition is unchanged. Recorded
# run: tests/core/recorded_run_g008.txt; slice record:
# docs/PHASE_7_LOAD_UNLOAD_RESPONSIVENESS_G008.md.
$(BUILD)/test_g008.o: tests/core/test_g008.c | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_g008.c -o $@

$(BUILD)/test_g008: $(BUILD)/libmimiralloc.so $(BUILD)/test_g008.o
	$(CC) $(CFLAGS) $(BUILD)/test_g008.o -o $@ -ldl

test-g008: $(BUILD)/test_g008
	./$(BUILD)/test_g008 $(BUILD)/libmimiralloc.so
	bash tests/core/run_g008_probe.sh

.PHONY: test-g008

# H-001: Phase 7 unload drain evidence test - the test
# under tests/core/ (test_h001.c) verifies the drain of
# docs/PHASE_7_UNLOAD_DRAIN_H001.md (commissioned fix for
# INC-G008-02) in two legs in one binary: a DLOPEN leg
# consuming build/libmimiralloc.so only via
# dlopen/dlsym/dlclose in the G-008 harness shape
# (50 cycles, same workload), which must now record
# anonymous rw growth of exactly 0 B per cycle and
# img_after_close=0 throughout, plus the live-at-unload
# probe (INC-G008-03: a block still live at dlclose is
# deliberately NOT drained; its span and pattern
# survive); and a DIRECT leg linking the library objects
# (LIBOBJS), which reads the G-003 span counters
# (tests/core/mimir_small_g003.h), the E-005 mapping
# counters (tests/abi/mimir_audit_e005.h) and the drain
# entry point itself (tests/core/mimir_drain_h001.h) to
# prove the drain semantics exactly: only EMPTY spans
# released, live blocks and mappings untouched,
# idempotent, allocator usable afterwards. Standalone
# via `make test-h001`; NOT part of `make test`, whose
# composition is unchanged. Recorded run:
# tests/core/recorded_run_h001.txt; slice record:
# docs/PHASE_7_UNLOAD_DRAIN_H001.md.
$(BUILD)/test_h001.o: tests/core/test_h001.c include/mimir_alloc.h tests/core/mimir_small_g003.h tests/core/mimir_drain_h001.h tests/abi/mimir_audit_e005.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_h001.c -o $@

$(BUILD)/test_h001: $(LIBOBJS) $(BUILD)/libmimiralloc.so $(BUILD)/test_h001.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_h001.o -o $@ -ldl

test-h001: $(BUILD)/test_h001
	./$(BUILD)/test_h001 $(BUILD)/libmimiralloc.so

.PHONY: test-h001

# H-002: Phase 8 cross-thread/contention baseline probe -
# standalone via make test-h002; NOT part of make test.
# Recorded run: tests/perf/recorded_run_h002.txt.
$(BUILD)/probe_h002.o: tests/perf/probe_h002.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/perf/probe_h002.c -o $@

$(BUILD)/probe_h002: $(LIBOBJS) $(BUILD)/probe_h002.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/probe_h002.o -o $@

test-h002: $(BUILD)/probe_h002
	./$(BUILD)/probe_h002

.PHONY: test-h002

# Z-013: THP under madvise probe - standalone via make
# test-z013; NOT part of make test. Host/kernel probe
# (no allocator under test). Recorded run:
# tests/perf/recorded_run_z13_thp.txt.
$(BUILD)/probe_z013: tests/perf/probe_z013.c | $(BUILD)
	$(CC) $(CFLAGS) tests/perf/probe_z013.c -o $@

test-z013: $(BUILD)/probe_z013
	./$(BUILD)/probe_z013

.PHONY: test-z013

# Z-017: alignment audit probe - dual-leg (bench_k002
# pattern): glibc leg (-DLEG_GLIBC) and MimirAlloc leg
# (production LIBOBJS) built from tests/perf/probe_z017.c.
# Standalone via make test-z017; NOT part of make test.
# Recorded run: tests/perf/recorded_run_z13_z017.txt.
$(BUILD)/probe_z017_glibc.o: tests/perf/probe_z017.c | $(BUILD)
	$(CC) $(CFLAGS) -DLEG_GLIBC -c tests/perf/probe_z017.c -o $@

$(BUILD)/probe_z017_glibc: $(BUILD)/probe_z017_glibc.o
	$(CC) $(CFLAGS) $(BUILD)/probe_z017_glibc.o -o $@

$(BUILD)/probe_z017_mimir.o: tests/perf/probe_z017.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/perf/probe_z017.c -o $@

$(BUILD)/probe_z017_mimir: $(LIBOBJS) $(BUILD)/probe_z017_mimir.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/probe_z017_mimir.o -o $@

test-z017: $(BUILD)/probe_z017_glibc $(BUILD)/probe_z017_mimir
	./$(BUILD)/probe_z017_glibc
	./$(BUILD)/probe_z017_mimir

.PHONY: test-z017

# Z-025: calloc and realloc anatomy probe - dual-leg
# (probe_z017 pattern): glibc leg (-DLEG_GLIBC) and
# MimirAlloc leg (production LIBOBJS) built from
# tests/perf/probe_z025.c. Standalone via make test-z025;
# NOT part of make test. Recorded run:
# tests/perf/recorded_run_z13_z025.txt. Runner:
# tests/perf/run_z025.sh (Z-004 protocol).
$(BUILD)/probe_z025_glibc.o: tests/perf/probe_z025.c | $(BUILD)
	$(CC) $(CFLAGS) -DLEG_GLIBC -c tests/perf/probe_z025.c -o $@

$(BUILD)/probe_z025_glibc: $(BUILD)/probe_z025_glibc.o
	$(CC) $(CFLAGS) $(BUILD)/probe_z025_glibc.o -o $@

$(BUILD)/probe_z025_mimir.o: tests/perf/probe_z025.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/perf/probe_z025.c -o $@

$(BUILD)/probe_z025_mimir: $(LIBOBJS) $(BUILD)/probe_z025_mimir.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/probe_z025_mimir.o -o $@

test-z025: $(BUILD)/probe_z025_glibc $(BUILD)/probe_z025_mimir
	./$(BUILD)/probe_z025_glibc > /dev/null
	./$(BUILD)/probe_z025_mimir > /dev/null

.PHONY: test-z025

# Z-030: cross-thread frees into TLS-owned blocks - the
# remote-free queue suite under tests/concurrency/
# (test_z030_remote_queue.c + mimir_remote_queue_z030.h),
# built against the production LIBOBJS (test-only static
# link, like run_z028.sh). Standalone via make test-z030;
# NOT part of make test (standing gate counts untouched).
# Recorded run: tests/perf/recorded_run_z13_z030.txt.
$(BUILD)/test_z030_remote_queue.o: tests/concurrency/test_z030_remote_queue.c tests/concurrency/mimir_remote_queue_z030.h include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -Itests/concurrency -c tests/concurrency/test_z030_remote_queue.c -o $@

$(BUILD)/test_z030_remote_queue: $(LIBOBJS) $(BUILD)/test_z030_remote_queue.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_z030_remote_queue.o -o $@

test-z030: $(BUILD)/test_z030_remote_queue
	./$(BUILD)/test_z030_remote_queue

.PHONY: test-z030

# Z-043: producer/consumer free storm - the storm suite
# under tests/concurrency/ (test_z043_free_storm.c),
# built against the production LIBOBJS (test-only static
# link, like run_z030.sh). Standalone via make test-z043;
# NOT part of make test (standing gate counts untouched).
# Recorded run: tests/perf/recorded_run_z13_z043.txt.
$(BUILD)/test_z043_free_storm.o: tests/concurrency/test_z043_free_storm.c tests/concurrency/mimir_remote_queue_z030.h include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -Itests/concurrency -c tests/concurrency/test_z043_free_storm.c -o $@

$(BUILD)/test_z043_free_storm: $(LIBOBJS) $(BUILD)/test_z043_free_storm.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_z043_free_storm.o -o $@

test-z043: $(BUILD)/test_z043_free_storm
	./$(BUILD)/test_z043_free_storm

.PHONY: test-z043

# Z-048: mapping-cache churn cases - the churn suite
# under tests/core/ (test_z048_pool.c), built against the
# production LIBOBJS (test-only static link, like
# test-z043). Standalone via make test-z048; NOT part of
# make test (standing gate counts untouched). Recorded
# run: tests/perf/recorded_run_z13_z048.txt.
$(BUILD)/test_z048_pool.o: tests/core/test_z048_pool.c tests/core/mimir_pool_z048.h tests/core/mimir_stats_j002.h tests/core/mimir_trim_i003.h tests/core/mimir_drain_h001.h tests/core/mimir_integrity_j006.h tests/abi/mimir_audit_e005.h include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -Itests/core -c tests/core/test_z048_pool.c -o $@

$(BUILD)/test_z048_pool: $(LIBOBJS) $(BUILD)/test_z048_pool.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_z048_pool.o -o $@

test-z048: $(BUILD)/test_z048_pool
	./$(BUILD)/test_z048_pool

.PHONY: test-z048

# Z-050: trim policy under pressure - the policy suite
# under tests/core/ (test_z050_trim_policy.c) plus the
# RSS pressure-cycle probe under tests/perf/ (probe_z050.c),
# built against the production LIBOBJS (test-only static
# link, like test-z043). Standalone via make test-z050;
# NOT part of make test (standing gate counts untouched).
# Recorded run: tests/perf/recorded_run_z13_z050.txt.
$(BUILD)/test_z050_trim_policy.o: tests/core/test_z050_trim_policy.c tests/core/mimir_trim_i003.h tests/core/mimir_tune_g007.h include/mimir_alloc.h src/core/mimir_core.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_z050_trim_policy.c -o $@

$(BUILD)/test_z050_trim_policy: $(LIBOBJS) $(BUILD)/test_z050_trim_policy.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_z050_trim_policy.o -o $@

test-z050: $(BUILD)/test_z050_trim_policy
	./$(BUILD)/test_z050_trim_policy

.PHONY: test-z050

$(BUILD)/probe_z050.o: tests/perf/probe_z050.c tests/core/mimir_trim_i003.h tests/core/mimir_tune_g007.h include/mimir_alloc.h src/core/mimir_core.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/perf/probe_z050.c -o $@

$(BUILD)/probe_z050: $(LIBOBJS) $(BUILD)/probe_z050.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/probe_z050.o -o $@

probe-z050: $(BUILD)/probe_z050

.PHONY: probe-z050
# ------------------------------------------------------------------
# Z-052 mremap growth contract test (tests/core/
# test_z052_mremap.c), built against the internal query
# headers exactly like test-z048. Standalone via
# make test-z052; NOT part of make test.
# Recorded evidence: tests/perf/recorded_run_z13_z052.txt.
# ------------------------------------------------------------------
$(BUILD)/test_z052_mremap.o: tests/core/test_z052_mremap.c tests/core/mimir_pool_z048.h tests/core/mimir_trim_i003.h tests/core/mimir_integrity_j006.h include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -Itests/core -c tests/core/test_z052_mremap.c -o $@

$(BUILD)/test_z052_mremap: $(LIBOBJS) $(BUILD)/test_z052_mremap.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_z052_mremap.o -o $@

test-z052: $(BUILD)/test_z052_mremap
	./$(BUILD)/test_z052_mremap

.PHONY: test-z052


# H-003: Phase 8 cross-thread frees evidence test -
# the test under tests/core/ (test_h003.c) verifies
# cross-thread frees on the span and mapping paths,
# cross-thread calloc/realloc, and the H-001 drain
# interplay, with exact audit-counter reconciliation
# after every phase (E-005 discipline). Standalone
# via make test-h003; NOT part of make test, whose
# composition is unchanged. Recorded run:
# tests/core/recorded_run_h003.txt; slice record:
# docs/PHASE_8_CROSS_THREAD_FREES_H003.md.
$(BUILD)/test_h003.o: tests/core/test_h003.c include/mimir_alloc.h tests/core/mimir_small_g003.h tests/core/mimir_drain_h001.h tests/abi/mimir_audit_e005.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_h003.c -o $@

$(BUILD)/test_h003: $(LIBOBJS) $(BUILD)/test_h003.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_h003.o -o $@

test-h003: $(BUILD)/test_h003
	./$(BUILD)/test_h003

.PHONY: test-h003

# H-004: Phase 8 contention controls probe - test-only
# harness under tests/perf/ (probe_h004.c) measuring the
# status quo (real allocator, H-002 Phase B shape) against
# two lock/queue MODELS (striped shards, bounded remote-
# free queue) over a fixed slot pool. Standalone via
# `make test-h004`; NOT part of `make test`, whose
# composition is unchanged. No src/ change. Recorded run:
# tests/perf/recorded_run_h004.txt; slice record:
# docs/PHASE_8_CONTENTION_CONTROLS_H004.md.
$(BUILD)/probe_h004.o: tests/perf/probe_h004.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/perf/probe_h004.c -o $@

$(BUILD)/probe_h004: $(LIBOBJS) $(BUILD)/probe_h004.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/probe_h004.o -o $@

test-h004: $(BUILD)/probe_h004
	./$(BUILD)/probe_h004

.PHONY: test-h004

# H-005: Phase 8 owner-death evidence test -
# the test under tests/core/ (test_h005.c) verifies
# owner death under contention: victims die (return
# and pthread_exit) mid-churn holding span and mapping
# blocks while churners work, and survivors verify and
# free the dead blocks cross-thread under renewed
# contention, with exact audit-counter reconciliation
# at quiescent points. Standalone via make test-h005;
# NOT part of make test, whose composition is
# unchanged. Recorded run:
# tests/core/recorded_run_h005.txt; slice record:
# docs/PHASE_8_OWNER_DEATH_H005.md.
$(BUILD)/test_h005.o: tests/core/test_h005.c include/mimir_alloc.h tests/core/mimir_small_g003.h tests/abi/mimir_audit_e005.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_h005.c -o $@

$(BUILD)/test_h005: $(LIBOBJS) $(BUILD)/test_h005.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_h005.o -o $@

test-h005: $(BUILD)/test_h005
	./$(BUILD)/test_h005

.PHONY: test-h005

# H-006: Phase 8 thread cancellation + teardown evidence
# test - tests/core/test_h006.c exercises cancellation
# between allocator calls, cancellation with consumer
# cleanup handlers that free allocator blocks, teardown
# shapes (leftovers freed cross-thread, churn, H-001
# drain) and fork probes in disposable child processes
# (quiescent fork, fork+exec, mid-churn fork and async
# cancellation under parent timeouts), plus a dlclose
# teardown leg against the .so. Standalone via
# `make test-h006`; NOT part of `make test`, whose
# composition is unchanged. No src/ change. Recorded run:
# tests/core/recorded_run_h006.txt; slice record:
# docs/PHASE_8_CANCELLATION_TEARDOWN_H006.md.
$(BUILD)/test_h006.o: tests/core/test_h006.c include/mimir_alloc.h tests/core/mimir_small_g003.h tests/core/mimir_drain_h001.h tests/abi/mimir_audit_e005.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_h006.c -o $@

$(BUILD)/test_h006: $(LIBOBJS) $(BUILD)/libmimiralloc.so $(BUILD)/test_h006.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_h006.o -o $@ -ldl

test-h006: $(BUILD)/test_h006
	./$(BUILD)/test_h006 $(BUILD)/libmimiralloc.so

.PHONY: test-h006
# H-007: Phase 8 stress probe - tests/perf/probe_h007.c
# Standalone via make test-h007; NOT part of make test.
# Recorded run: tests/perf/recorded_run_h007.txt.
$(BUILD)/probe_h007.o: tests/perf/probe_h007.c include/mimir_alloc.h tests/core/mimir_small_g003.h tests/abi/mimir_audit_e005.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/perf/probe_h007.c -o $@

$(BUILD)/probe_h007: $(LIBOBJS) $(BUILD)/probe_h007.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/probe_h007.o -o $@

test-h007: $(BUILD)/probe_h007
	./$(BUILD)/probe_h007

.PHONY: test-h007

# H-008: Phase 8 latency + memory-under-contention probe -
# tests/perf/probe_h008.c (per-op percentiles, H-002 Phase B
# shape; held-set memory reconciliation at quiescent barrier
# points against the E-005/G-003 counters). Standalone via
# make test-h008; NOT part of make test, whose composition
# is unchanged. No src/ change. Recorded run:
# tests/perf/recorded_run_h008.txt; slice record:
# docs/PHASE_8_LATENCY_MEMORY_H008.md.
$(BUILD)/probe_h008.o: tests/perf/probe_h008.c include/mimir_alloc.h tests/core/mimir_small_g003.h tests/abi/mimir_audit_e005.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/perf/probe_h008.c -o $@

$(BUILD)/probe_h008: $(LIBOBJS) $(BUILD)/probe_h008.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/probe_h008.o -o $@

test-h008: $(BUILD)/probe_h008
	./$(BUILD)/probe_h008

.PHONY: test-h008

# I-003: Phase 9 trim / cache-release evidence test -
# the test under tests/core/ (test_i003.c) verifies the
# on-demand trim of docs/PHASE_9_TRIM_IMPLEMENTATION.md
# (semantics per I-002 Section 5) against the I-003
# test-only surface (tests/core/mimir_trim_i003.h):
# retained bytes before trim, exact released counts
# reconciled at quiescent points against Q-RETAINED /
# Q-MAPPED, the G-003/E-005 counters and the OS-side
# anonymous figure, live blocks byte-identical after
# trim, class-fair partial trims, trim-again no-op, and
# the H-001 drain unregressed on the shared walk.
# Standalone via `make test-i003`; NOT part of
# `make test`, whose composition is unchanged. Recorded
# run: tests/core/recorded_run_i003.txt; slice record:
# docs/PHASE_9_TRIM_IMPLEMENTATION.md.
$(BUILD)/test_i003.o: tests/core/test_i003.c include/mimir_alloc.h tests/core/mimir_small_g003.h tests/core/mimir_trim_i003.h tests/core/mimir_tune_g007.h tests/core/mimir_drain_h001.h tests/abi/mimir_audit_e005.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_i003.c -o $@

$(BUILD)/test_i003: $(LIBOBJS) $(BUILD)/test_i003.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_i003.o -o $@

test-i003: $(BUILD)/test_i003
	./$(BUILD)/test_i003

.PHONY: test-i003

# I-004: Phase 9 genuine allocation-failure evidence test -
# the test under tests/core/ (test_i004.c) verifies the
# failure-handling contract of docs/PHASE_9_FAILURE_HANDLING.md
# (contract per I-002 Section 6.3, FC-1..FC-6) against the
# test-only fault-injection shim
# (tests/core/mimir_fault_shim_i004.c, declared in
# tests/core/mimir_fault_i004.h): the shim object is linked
# ONLY into this binary, with -Wl,--wrap on the four L6
# platform entries, so the Nth mapping / release / lock /
# page-size call can be failed on demand (roadmap S9.3).
# No production object is changed and no other binary is
# wrapped. Standalone via `make test-i004`; NOT part of
# `make test`, whose composition is unchanged. Recorded
# run: tests/core/recorded_run_i004.txt; slice record:
# docs/PHASE_9_FAILURE_HANDLING.md.
$(BUILD)/mimir_fault_shim_i004.o: tests/core/mimir_fault_shim_i004.c tests/core/mimir_fault_i004.h src/platform/mimir_platform.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/mimir_fault_shim_i004.c -o $@

$(BUILD)/test_i004.o: tests/core/test_i004.c include/mimir_alloc.h tests/core/mimir_fault_i004.h tests/core/mimir_small_g003.h tests/core/mimir_trim_i003.h tests/core/mimir_tune_g007.h tests/core/mimir_drain_h001.h tests/abi/mimir_audit_e005.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_i004.c -o $@

$(BUILD)/test_i004: $(LIBOBJS) $(BUILD)/mimir_fault_shim_i004.o $(BUILD)/test_i004.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/mimir_fault_shim_i004.o $(BUILD)/test_i004.o -Wl,--wrap=mimir_platform_map_acquire -Wl,--wrap=mimir_platform_map_release -Wl,--wrap=mimir_platform_global_lock -Wl,--wrap=mimir_platform_page_size -o $@

test-i004: $(BUILD)/test_i004
	./$(BUILD)/test_i004

.PHONY: test-i004

# I-005: Phase 9 constrained-memory evidence test -
# the test under tests/core/ (test_i005.c) runs the
# designed Phase 9 constrained runs of
# docs/PHASE_9_CONSTRAINED_RUNS.md (exit item X5):
# forked children calibrate a per-process RLIMIT_AS from
# their own measured VmSize baseline plus a headroom in
# exact page arithmetic, then prove clean-NULL refusal,
# non-overlap, smaller-request service, realloc failure
# atomicity, trim under pressure (I-003 surface) and a
# raw-mmap fragmentation leg under the real OS limit,
# with a 30 s per-child wall bound enforced by the
# parent. Standalone via `make test-i005`; NOT part of
# `make test`, whose composition is unchanged. Recorded
# run: tests/core/recorded_run_i005.txt; slice record:
# docs/PHASE_9_CONSTRAINED_RUNS.md.
$(BUILD)/test_i005.o: tests/core/test_i005.c include/mimir_alloc.h tests/core/mimir_trim_i003.h tests/core/mimir_tune_g007.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_i005.c -o $@

$(BUILD)/test_i005: $(LIBOBJS) $(BUILD)/test_i005.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_i005.o -o $@

test-i005: $(BUILD)/test_i005
	./$(BUILD)/test_i005

.PHONY: test-i005

# I-006: Phase 9 fragmentation and reclaim-overhead
# measurement test - the test under tests/core/
# (test_i006.c) measures fragmentation and reclaim
# overhead against the definitions of
# docs/PHASE_9_BUDGET_AND_TELEMETRY_DESIGN.md S6.2
# (F-1..F-6), using the I-003 test-only trim surface
# (tests/core/mimir_trim_i003.h): a stated fragmented
# state across classes 64 / 256 / 1024, F-3 / F-1(b) /
# F-2 figures and the R-EXT / R-INT ratios from measured
# quantities only, cross-class unusability proof,
# free-path / partial / full / no-op reclaim costs with
# exact span and byte deltas (wall time reported as
# timing-never-an-oracle), hit-vs-miss follow-on cost,
# live blocks byte-identical across every reclaim step.
# Standalone via `make test-i006`; NOT part of
# `make test`, whose composition is unchanged. Recorded
# run: tests/core/recorded_run_i006.txt; slice record:
# docs/PHASE_9_FRAGMENTATION_AND_RECLAIM.md.
$(BUILD)/test_i006.o: tests/core/test_i006.c include/mimir_alloc.h tests/core/mimir_small_g003.h tests/core/mimir_trim_i003.h tests/core/mimir_tune_g007.h tests/core/mimir_drain_h001.h tests/abi/mimir_audit_e005.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_i006.c -o $@

$(BUILD)/test_i006: $(LIBOBJS) $(BUILD)/test_i006.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_i006.o -o $@

test-i006: $(BUILD)/test_i006
	./$(BUILD)/test_i006

.PHONY: test-i006

# I-007: Phase 9 telemetry separation proof -
# the test under tests/core/ (test_i007.c) proves the
# I-002 separation of allocator-managed quantities
# (Q-MAPPED / Q-RETAINED, locked snapshots via the I-003
# test-only surface) from process-wide figures (VmSize /
# VmRSS / smaps_rollup / maps) with measured legs in both
# directions and a quiescent reconciliation. Standalone
# via `make test-i007`; NOT part of `make test`, whose
# composition is unchanged. Recorded run:
# tests/core/recorded_run_i007.txt; slice record:
# docs/PHASE_9_TELEMETRY_SEPARATION.md.
$(BUILD)/test_i007.o: tests/core/test_i007.c include/mimir_alloc.h tests/core/mimir_small_g003.h tests/core/mimir_trim_i003.h tests/abi/mimir_audit_e005.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_i007.c -o $@

$(BUILD)/test_i007: $(LIBOBJS) $(BUILD)/test_i007.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_i007.o -o $@

test-i007: $(BUILD)/test_i007
	./$(BUILD)/test_i007

.PHONY: test-i007

# I-008: Phase 9 repeated pressure cycles +
# responsiveness under pressure test - the test under
# tests/core/ (test_i008.c) runs 10 stated pressure
# cycles in one RLIMIT_AS-calibrated child (I-005 form,
# 128-page headroom, parent-enforced 30 s wall bound):
# each cycle allocates exactly 1200 x 64 B (5 spans),
# frees to exactly 5 retained spans, fills large 4096 B
# blocks to the clean NULL (exactly 61), probes
# responsiveness under pressure (small alloc + local
# health check, timing-never-an-oracle), releases and
# trims back to an exactly reconciled quiescent point;
# all 10 cycle tuples must be identical (no ratchet).
# The parent samples Samtal HTTP before, during and
# after the cycles (G-008 house form). Standalone via
# `make test-i008`; NOT part of `make test`, whose
# composition is unchanged. Recorded run:
# tests/core/recorded_run_i008.txt; slice record:
# docs/PHASE_9_PRESSURE_CYCLES.md.
$(BUILD)/test_i008.o: tests/core/test_i008.c include/mimir_alloc.h tests/core/mimir_trim_i003.h tests/core/mimir_tune_g007.h tests/core/mimir_small_g003.h tests/abi/mimir_audit_e005.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_i008.c -o $@

$(BUILD)/test_i008: $(LIBOBJS) $(BUILD)/test_i008.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_i008.o -o $@

test-i008: $(BUILD)/test_i008
	./$(BUILD)/test_i008

.PHONY: test-i008

# J-002: Phase 10 statistics counters evidence test -
# the test under tests/core/ (test_j002.c) verifies the
# Phase 10 statistics surface of
# docs/PHASE_10_STATISTICS.md against the J-002 test-only
# header (tests/core/mimir_stats_j002.h): ONE locked
# snapshot whose counters move by exactly the scripted
# amounts for stated small / large / calloc / realloc
# workloads (definitions written before the run),
# Q-MAPPED / Q-RETAINED cross-reads against the I-003
# surface, a failure leg through the I-004 --wrap shim
# proving alloc_failures counts genuine failures while
# posture NULLs are counted separately, span occupancy
# per class, cross-thread frees (PARTIAL: mapping path),
# lock contention honestly ABSENT, and snapshot
# invariants under concurrent churn. The I-004 shim
# object is linked ONLY into this binary, exactly as in
# test-i004. Standalone via `make test-j002`; NOT part
# of `make test`, whose composition is unchanged.
# Recorded run: tests/core/recorded_run_j002.txt;
# slice record: docs/PHASE_10_STATISTICS.md.
$(BUILD)/test_j002.o: tests/core/test_j002.c include/mimir_alloc.h tests/core/mimir_stats_j002.h tests/core/mimir_trim_i003.h tests/core/mimir_drain_h001.h tests/core/mimir_small_g003.h tests/core/mimir_fault_i004.h tests/abi/mimir_audit_e005.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_j002.c -o $@

$(BUILD)/test_j002: $(LIBOBJS) $(BUILD)/mimir_fault_shim_i004.o $(BUILD)/test_j002.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/mimir_fault_shim_i004.o $(BUILD)/test_j002.o -Wl,--wrap=mimir_platform_map_acquire -Wl,--wrap=mimir_platform_map_release -Wl,--wrap=mimir_platform_global_lock -Wl,--wrap=mimir_platform_page_size -o $@

test-j002: $(BUILD)/test_j002
	./$(BUILD)/test_j002

.PHONY: test-j002

# MA5-W11: per-arena registry + accounting core against
# the test-only header tests/core/mimir_arena_ma5.h:
# two arenas' counters stay separate under interleaved
# large alloc/free, pooled frees move live -> cached per
# arena, a full trim moves the shed counters per arena,
# destroy-with-live is refused with nothing released,
# snapshot refuses NULL/unknown with *out untouched, and
# the default arena's totals reconcile with the global
# J-002 snapshot at quiescent points. Standalone via
# `make test-ma5-arena`; NOT part of `make test`, whose
# composition is unchanged.
$(BUILD)/test_ma5_arena.o: tests/core/test_ma5_arena.c include/mimir_alloc.h tests/core/mimir_arena_ma5.h tests/core/mimir_stats_j002.h tests/core/mimir_budget_z079.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_ma5_arena.c -o $@

$(BUILD)/test_ma5_arena: $(LIBOBJS) $(BUILD)/test_ma5_arena.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_ma5_arena.o -o $@

test-ma5-arena: $(BUILD)/test_ma5_arena
	./$(BUILD)/test_ma5_arena

.PHONY: test-ma5-arena

# MA5-W12: per-arena admission enforcement against the
# test-only header tests/core/mimir_arena_ma5.h: a
# non-default arena is driven into its cap (equality
# admitted, shed-then-rejudge rescue, honest refusal with
# refused_budget +1 exactly and mapped frozen, own-arena
# pool leg, neighbour arena never shed). Standalone via
# `make test-ma5-admission`; NOT part of `make test`,
# whose composition is unchanged.
$(BUILD)/test_ma5_admission.o: tests/core/test_ma5_admission.c include/mimir_alloc.h tests/core/mimir_arena_ma5.h tests/core/mimir_budget_z079.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_ma5_admission.c -o $@

$(BUILD)/test_ma5_admission: $(LIBOBJS) $(BUILD)/test_ma5_admission.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_ma5_admission.o -o $@

test-ma5-admission: $(BUILD)/test_ma5_admission
	./$(BUILD)/test_ma5_admission

.PHONY: test-ma5-admission
# MA5-W13: per-arena snapshot (O(1) four-term accounting)
# + pressure poll (basis points, caller band thresholds,
# last-refusal facts, shed estimate) against the test-only
# header tests/core/mimir_arena_ma5.h. Standalone via
# `make test-ma5-snapshot`; NOT part of `make test`.
$(BUILD)/test_ma5_snapshot.o: tests/core/test_ma5_snapshot.c include/mimir_alloc.h tests/core/mimir_arena_ma5.h tests/core/mimir_stats_j002.h tests/core/mimir_budget_z079.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_ma5_snapshot.c -o $@

$(BUILD)/test_ma5_snapshot: $(LIBOBJS) $(BUILD)/test_ma5_snapshot.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_ma5_snapshot.o -o $@

test-ma5-snapshot: $(BUILD)/test_ma5_snapshot
	./$(BUILD)/test_ma5_snapshot

.PHONY: test-ma5-snapshot

# MA5-W13 cost bench (W17 ceilings): snapshot + pressure
# poll per-call latency, throwaway evidence, NOT a test.
$(BUILD)/bench_ma5_snapshot.o: tests/core/bench_ma5_snapshot.c include/mimir_alloc.h tests/core/mimir_arena_ma5.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/bench_ma5_snapshot.c -o $@

$(BUILD)/bench_ma5_snapshot: $(LIBOBJS) $(BUILD)/bench_ma5_snapshot.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/bench_ma5_snapshot.o -o $@

bench-ma5-snapshot: $(BUILD)/bench_ma5_snapshot
	./$(BUILD)/bench_ma5_snapshot

.PHONY: bench-ma5-snapshot
# ALLFIX-L6: L6 try-lock primitive evidence test --
# mimir_platform_global_trylock (OK/BUSY/ERROR, state
# untouched on BUSY, Z-076 tally pairing), the MA5-W13
# snapshot/poll try variants (-2 LOCK_UNAVAILABLE, *out
# poison-untouched) and the MA5-W14 shed TRY_LOCK leg
# (lock-failure channel on contention). Standalone via
# `make test-ma5-trylock`; NOT part of `make test`.
$(BUILD)/test_ma5_trylock.o: tests/core/test_ma5_trylock.c include/mimir_alloc.h tests/core/mimir_arena_ma5.h tests/core/mimir_stats_j002.h src/platform/mimir_platform.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_ma5_trylock.c -o $@

$(BUILD)/test_ma5_trylock: $(LIBOBJS) $(BUILD)/test_ma5_trylock.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_ma5_trylock.o -o $@

test-ma5-trylock: $(BUILD)/test_ma5_trylock
	./$(BUILD)/test_ma5_trylock

.PHONY: test-ma5-trylock
# MA5-W14: bounded per-arena shed evidence test -- the
# test under tests/core/ (test_ma5_shed.c) proves W10's
# T1..T10 against the 2026-12-19 00:08 arbitration:
# bytes_released <= max_bytes always (stop BEFORE the
# exceeding span), max_bytes == 0 is a probe, empty-cache
# positive ask is CACHE_EXHAUSTED, stop-reason precedence,
# G-007 lock-failure surface ((size_t)-1), foreign-arena
# immunity, class fairness, and equivalence with the
# Z-079 admission driver on arena 0. The I-004 fault shim
# is linked ONLY into this binary (lock channel armed for
# the T7 leg), with -Wl,--wrap on the four L6 platform
# entries, exactly as test-i004 does. Standalone via
# `make test-ma5-shed`; NOT part of `make test`, whose
# composition is unchanged.
$(BUILD)/test_ma5_shed.o: tests/core/test_ma5_shed.c include/mimir_alloc.h tests/core/mimir_arena_ma5.h tests/core/mimir_stats_j002.h tests/core/mimir_budget_z079.h tests/core/mimir_small_g003.h tests/core/mimir_fault_i004.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_ma5_shed.c -o $@

$(BUILD)/test_ma5_shed: $(LIBOBJS) $(BUILD)/mimir_fault_shim_i004.o $(BUILD)/test_ma5_shed.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/mimir_fault_shim_i004.o $(BUILD)/test_ma5_shed.o -Wl,--wrap=mimir_platform_map_acquire -Wl,--wrap=mimir_platform_map_release -Wl,--wrap=mimir_platform_global_lock -Wl,--wrap=mimir_platform_page_size -o $@

test-ma5-shed: $(BUILD)/test_ma5_shed
	./$(BUILD)/test_ma5_shed

.PHONY: test-ma5-shed

# MA5-W15 (integrated at Wave 2 C5, MA10): consumer harness
# -- a governor driving the landed MA5 surface end-to-end
# (tests/core/test_ma5_consumer.c): GLOBAL-Z079 leg against
# the shipped global gate; ARENA-MA5 leg against one arena
# via mimir_core_arena_* (configure/drive/refuse/pressure/
# shed/re-admit/teardown). Standalone via
# `make test-ma5-consumer`; NOT part of `make test`.
$(BUILD)/test_ma5_consumer.o: tests/core/test_ma5_consumer.c include/mimir_alloc.h tests/core/mimir_arena_ma5.h tests/core/mimir_stats_j002.h tests/core/mimir_budget_z079.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_ma5_consumer.c -o $@

$(BUILD)/test_ma5_consumer: $(LIBOBJS) $(BUILD)/test_ma5_consumer.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_ma5_consumer.o -o $@

test-ma5-consumer: $(BUILD)/test_ma5_consumer
	./$(BUILD)/test_ma5_consumer

.PHONY: test-ma5-consumer
# MA5-W16R: adversarial + concurrency proof for the MA5
# budget hooks (tests/core/test_ma5_adversarial.c):
# GLOBAL-Z079 hammer / saturation / lowered-budget legs
# against the shipped global gate, ARENA-MA5 concurrency,
# isolation, destroy-under-load and torn-snapshot legs
# against the W11 test-header surface; per-arena
# admission/shed legs probe-and-label PENDING until the
# W12R/W14R sibling surfaces land. Standalone via
# `make test-ma5-adversarial`; NOT part of `make test`.
$(BUILD)/test_ma5_adversarial.o: tests/core/test_ma5_adversarial.c include/mimir_alloc.h tests/core/mimir_arena_ma5.h tests/core/mimir_stats_j002.h tests/core/mimir_budget_z079.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_ma5_adversarial.c -o $@

$(BUILD)/test_ma5_adversarial: $(LIBOBJS) $(BUILD)/test_ma5_adversarial.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_ma5_adversarial.o -o $@

test-ma5-adversarial: $(BUILD)/test_ma5_adversarial
	./$(BUILD)/test_ma5_adversarial

.PHONY: test-ma5-adversarial

# J-003: Phase 10 statistics BALANCE PROOF -- the test
# under tests/core/ (test_j003.c) proves the J-001
# contract identities R1-R12 (docs/
# PHASE_10_FOUNDATION_PLAN.md S4.4) EXACTLY at quiescent
# points against the J-002 locked snapshot, across
# workloads: small/large churn with calloc/realloc,
# per-entry-point call accounting (R9), a fault leg
# through the I-004 --wrap shim (incl. a rolled-back
# release), I-003-shape trim cycles, cross-thread frees
# incl. the disclosed realloc transfer-retire narrowing
# asserted as documented, an exact peak high-water leg,
# and an I-008-style RLIMIT_AS pressure cycle in a
# forked child. Identities that cannot be asserted
# exactly (D-LOCK, D-FAIL-BUDGET, R10 free-slots,
# Tier-2 cross-thread) are recorded NOT-PROVABLE in the
# slice doc, never silently skipped. The I-004 shim
# object is linked ONLY into this binary, exactly as in
# test-j002. Standalone via `make test-j003`; NOT part
# of `make test`, whose composition is unchanged.
# Recorded run: tests/core/recorded_run_j003.txt;
# slice record: docs/PHASE_10_BALANCE_PROOF.md.
$(BUILD)/test_j003.o: tests/core/test_j003.c include/mimir_alloc.h tests/core/mimir_stats_j002.h tests/core/mimir_trim_i003.h tests/core/mimir_drain_h001.h tests/core/mimir_small_g003.h tests/core/mimir_fault_i004.h tests/core/mimir_tune_g007.h tests/abi/mimir_audit_e005.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_j003.c -o $@

$(BUILD)/test_j003: $(LIBOBJS) $(BUILD)/mimir_fault_shim_i004.o $(BUILD)/test_j003.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/mimir_fault_shim_i004.o $(BUILD)/test_j003.o -Wl,--wrap=mimir_platform_map_acquire -Wl,--wrap=mimir_platform_map_release -Wl,--wrap=mimir_platform_global_lock -Wl,--wrap=mimir_platform_page_size -o $@

test-j003: $(BUILD)/test_j003
	./$(BUILD)/test_j003

.PHONY: test-j003

# J-004: Phase 10 debug-only red zones + canaries evidence
# test - the test under tests/core/ (test_j004.c) verifies
# the debug flavour of docs/PHASE_10_DEBUG_REDZONES.md:
# in disposable child processes it overwrites a post-zone
# and a pre-zone by a stated amount and proves detection
# fires (SIGABRT + the fixed fd-2 record), proves the
# realloc leg, the on-demand verify-all leg, counter
# semantics unchanged (J-002 snapshot), debug span
# capacities at the exact layout arithmetic, and a bench
# leg (timing-never-an-oracle). Run via
# `make DEBUG=1 test-j004` (objects in build-debug/);
# `make DEBUG=1 test-debug` runs the whole `make test`
# suite plus this test under the debug build. In a
# production build the binary runs only the flavour leg
# (production capacities, no debug entry point) and the
# committed recorded run is the DEBUG=1 one. Standalone;
# NOT part of `make test`, whose composition is unchanged.
# Recorded run: tests/core/recorded_run_j004.txt; slice
# record: docs/PHASE_10_DEBUG_REDZONES.md.
$(BUILD)/test_j004.o: tests/core/test_j004.c include/mimir_alloc.h tests/core/mimir_debug_j004.h tests/core/mimir_stats_j002.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_j004.c -o $@

$(BUILD)/test_j004: $(LIBOBJS) $(BUILD)/test_j004.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_j004.o -o $@

test-j004: $(BUILD)/test_j004
	./$(BUILD)/test_j004

# test-debug runs every `make test` binary plus test-j004
# under the current flavour's build dir and REPORTS each
# binary's exit status without masking any of them (the
# loop's own exit is the echo's). Grading of the debug
# flavour lives in tests/core/recorded_run_j004.txt and
# docs/PHASE_10_DEBUG_REDZONES.md INC-J004-02: three banked
# checks encode production layout arithmetic exactly and
# diverge under debug BY DESIGN (plan S5.2); every other
# check must pass and no run may abort.
test-debug: $(BUILD)/test_smoke $(BUILD)/test_core $(BUILD)/test_b007 $(BUILD)/test_c005 $(BUILD)/test_c006 $(BUILD)/test_c007 $(BUILD)/test_c008 $(BUILD)/test_d004 $(BUILD)/test_j004
	@for t in test_smoke test_core test_b007 test_c005 test_c006 test_c007 test_c008 test_d004 test_j004; do ./$(BUILD)/$$t >/dev/null 2>&1; echo "test-debug $(BUILD)/$$t exit=$$?"; done

.PHONY: test-j004 test-debug

# J-005: Phase 10 debug flavour -- poisoning + quarantine
# of freed blocks (docs/PHASE_10_POISON_QUARANTINE.md;
# plan docs/PHASE_10_FOUNDATION_PLAN.md S5.1). The debug
# flavour is the ONE flag MIMIR_DEBUG: every debug object
# is compiled with -DMIMIR_DEBUG=1 into the SEPARATE
# directory build-debug/, so no debug object can be
# linked into a production artifact by stale-file
# accident, and the production targets above are
# untouched (plain make / make test / make lib build
# exactly the banked production objects; `make DEBUG=1
# test-j005` is accepted and identical, the flavour
# being carried by these targets themselves). The debug
# shared library (make lib-debug) is built from PIC
# objects under build-debug/pic/ with the same version
# script, so nm -D is exactly 4 in both flavours.
# Standalone via `make test-j005`; NOT part of
# `make test`, whose composition is unchanged.
# Recorded run: tests/core/recorded_run_j005.txt.
DBUILD  = build-debug
DCFLAGS = $(CFLAGS) -DMIMIR_DEBUG=1
DLIBOBJS = $(DBUILD)/mimir_alloc.o $(DBUILD)/mimir_core.o \
          $(DBUILD)/mimir_platform.o

$(DBUILD):
	mkdir -p $(DBUILD)

$(DBUILD)/mimir_alloc.o: src/api/mimir_alloc.c include/mimir_alloc.h src/core/mimir_core.h | $(DBUILD)
	$(CC) $(DCFLAGS) -c src/api/mimir_alloc.c -o $@

$(DBUILD)/mimir_core.o: src/core/mimir_core.c src/core/mimir_core.h src/platform/mimir_platform.h tests/core/mimir_quarantine_j005.h | $(DBUILD)
	$(CC) $(DCFLAGS) -c src/core/mimir_core.c -o $@

$(DBUILD)/mimir_platform.o: src/platform/mimir_platform.c src/platform/mimir_platform.h | $(DBUILD)
	$(CC) $(DCFLAGS) -c src/platform/mimir_platform.c -o $@

$(DBUILD)/test_j005.o: tests/core/test_j005.c include/mimir_alloc.h tests/core/mimir_quarantine_j005.h tests/core/mimir_stats_j002.h tests/core/mimir_trim_i003.h tests/core/mimir_drain_h001.h | $(DBUILD)
	$(CC) $(DCFLAGS) -c tests/core/test_j005.c -o $@

$(DBUILD)/test_j005: $(DLIBOBJS) $(DBUILD)/test_j005.o
	$(CC) $(DCFLAGS) $(DLIBOBJS) $(DBUILD)/test_j005.o -o $@

test-j005: $(DBUILD)/test_j005
	./$(DBUILD)/test_j005

DPICDIR  = $(DBUILD)/pic
DPICOBJS = $(DPICDIR)/mimir_alloc_pic.o $(DPICDIR)/mimir_core_pic.o \
          $(DPICDIR)/mimir_platform_pic.o

$(DPICDIR): | $(DBUILD)
	mkdir -p $(DPICDIR)

$(DPICDIR)/mimir_alloc_pic.o: src/api/mimir_alloc.c include/mimir_alloc.h src/core/mimir_core.h | $(DPICDIR)
	$(CC) $(DCFLAGS) -fPIC -fvisibility=default -c src/api/mimir_alloc.c -o $@

$(DPICDIR)/mimir_core_pic.o: src/core/mimir_core.c src/core/mimir_core.h src/platform/mimir_platform.h | $(DPICDIR)
	$(CC) $(DCFLAGS) -fPIC -fvisibility=hidden -c src/core/mimir_core.c -o $@

$(DPICDIR)/mimir_platform_pic.o: src/platform/mimir_platform.c src/platform/mimir_platform.h | $(DPICDIR)
	$(CC) $(DCFLAGS) -fPIC -fvisibility=hidden -c src/platform/mimir_platform.c -o $@

$(DBUILD)/libmimiralloc.so: $(DPICOBJS) $(MAPFILE) | $(DBUILD)
	$(CC) -shared -Wl,--version-script=$(MAPFILE) -o $@ $(DPICOBJS) -pthread

lib-debug: $(DBUILD)/libmimiralloc.so

.PHONY: test-j005 lib-debug

# J-006: Phase 10 metadata integrity + corrupted-metadata
# posture evidence test - the test under tests/core/
# (test_j006.c) inventories the allocator's metadata
# structures (in-mapping descriptor, span header,
# free lists, registries, counters) and probes each
# corruption class in DISPOSABLE CHILD PROCESSES ONLY:
# lookup-validation refusals, the test-only integrity
# walk (tests/core/mimir_integrity_j006.h), bounded
# registry/free-list walks, and the honestly silent
# classes (consistent field corruption, free_head naming
# a live object) recorded as INC-J006 items in
# docs/PHASE_10_METADATA_INTEGRITY.md. Standalone via
# `make test-j006`; NOT part of `make test`, whose
# composition is unchanged. Recorded run:
# tests/core/recorded_run_j006.txt; slice record:
# docs/PHASE_10_METADATA_INTEGRITY.md.
$(BUILD)/test_j006.o: tests/core/test_j006.c include/mimir_alloc.h tests/core/mimir_stats_j002.h tests/core/mimir_drain_h001.h tests/core/mimir_integrity_j006.h tests/core/mimir_diag_j007.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_j006.c -o $@

$(BUILD)/test_j006: $(LIBOBJS) $(BUILD)/test_j006.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_j006.o -o $@

test-j006: $(BUILD)/test_j006
	./$(BUILD)/test_j006

.PHONY: test-j006

# Z-066: INC-J006-02 consistent-length detection evidence
# (tests/core/test_z066_length.c), built against the
# internal stats / diag / integrity surfaces (shape (b)
# headers under tests/core/). Standalone target
# `make test-z066`; NOT part of `make test`.

$(BUILD)/test_z066_length.o: tests/core/test_z066_length.c include/mimir_alloc.h tests/core/mimir_stats_j002.h tests/core/mimir_diag_j007.h tests/core/mimir_integrity_j006.h | $(BUILD)
	$(CC) $(CFLAGS) -Itests/core -c tests/core/test_z066_length.c -o $@

$(BUILD)/test_z066_length: $(LIBOBJS) $(BUILD)/test_z066_length.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_z066_length.o -o $@

test-z066: $(BUILD)/test_z066_length
	./$(BUILD)/test_z066_length

.PHONY: test-z066
# Z-067: INC-J006-06 live_count release-path detection
# evidence (tests/core/test_z067_livecount.c), built
# against the internal stats / diag / integrity / drain /
# trim surfaces (shape (b) headers under tests/core/).
# Standalone target `make test-z067`; NOT part of
# `make test`.

$(BUILD)/test_z067_livecount.o: tests/core/test_z067_livecount.c include/mimir_alloc.h tests/core/mimir_stats_j002.h tests/core/mimir_diag_j007.h tests/core/mimir_integrity_j006.h tests/core/mimir_drain_h001.h tests/core/mimir_trim_i003.h | $(BUILD)
	$(CC) $(CFLAGS) -Itests/core -c tests/core/test_z067_livecount.c -o $@

$(BUILD)/test_z067_livecount: $(LIBOBJS) $(BUILD)/test_z067_livecount.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_z067_livecount.o -o $@

test-z067: $(BUILD)/test_z067_livecount
	./$(BUILD)/test_z067_livecount

.PHONY: test-z067

# Z-070: double-free detection evidence
# (tests/core/test_z070_dfree.c), built against the
# internal stats / diag surfaces (shape (b) headers
# under tests/core/). Standalone target
# `make test-z070`; NOT part of `make test`.

$(BUILD)/test_z070_dfree.o: tests/core/test_z070_dfree.c include/mimir_alloc.h tests/core/mimir_stats_j002.h tests/core/mimir_diag_j007.h | $(BUILD)
	$(CC) $(CFLAGS) -Itests/core -c tests/core/test_z070_dfree.c -o $@

$(BUILD)/test_z070_dfree: $(LIBOBJS) $(BUILD)/test_z070_dfree.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_z070_dfree.o -o $@

test-z070: $(BUILD)/test_z070_dfree
	./$(BUILD)/test_z070_dfree

.PHONY: test-z070

# Z-103: corruption chaos evidence
# (tests/core/test_z103_chaos.c), built against the
# internal stats / diag / integrity / drain / trim
# surfaces (shape (b) headers under tests/core/).
# Standalone target `make test-z103`; NOT part of
# `make test`.

$(BUILD)/test_z103_chaos.o: tests/core/test_z103_chaos.c include/mimir_alloc.h tests/core/mimir_stats_j002.h tests/core/mimir_diag_j007.h tests/core/mimir_integrity_j006.h tests/core/mimir_drain_h001.h tests/core/mimir_trim_i003.h | $(BUILD)
	$(CC) $(CFLAGS) -Itests/core -c tests/core/test_z103_chaos.c -o $@

$(BUILD)/test_z103_chaos: $(LIBOBJS) $(BUILD)/test_z103_chaos.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_z103_chaos.o -o $@ -lpthread

test-z103: $(BUILD)/test_z103_chaos
	./$(BUILD)/test_z103_chaos

.PHONY: test-z103

# J-007: Phase 10 allocation-free diagnostics evidence
# test - the test under tests/core/ (test_j007.c) verifies
# the diagnostics channel of docs/PHASE_10_DIAGNOSTICS.md
# against the J-007 test-only header
# (tests/core/mimir_diag_j007.h): fixed-format field-by-
# field usefulness on captured fd 2 bytes, ZERO malloc-
# family and ZERO L6 calls on the report path (counting
# interposer tests/core/mimir_diag_shim_j007.c, --wrap
# malloc/calloc/realloc/free/write, plus the I-004 fault
# shim's counters), recursion proof (a report attempted
# from inside a report's own write is suppressed; a
# report from inside an allocation failure adds zero
# acquires; max depth 1), wiring at the real failure
# points (calloc overflow, oversize, injected backing /
# lock / page-size, realloc grow backing), and silence
# for posture NULLs, successes and invalid-pointer
# realloc, with J-002 counter semantics intact. The two
# shim objects are linked ONLY into this binary, exactly
# as in test-j002. Standalone via `make test-j007`; NOT
# part of `make test`, whose composition is unchanged.
# Recorded run: tests/core/recorded_run_j007.txt;
# slice record: docs/PHASE_10_DIAGNOSTICS.md.
$(BUILD)/mimir_diag_shim_j007.o: tests/core/mimir_diag_shim_j007.c tests/core/mimir_diag_shim_j007.h src/core/mimir_core.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/mimir_diag_shim_j007.c -o $@

$(BUILD)/test_j007.o: tests/core/test_j007.c include/mimir_alloc.h tests/core/mimir_stats_j002.h tests/core/mimir_diag_j007.h tests/core/mimir_fault_i004.h tests/core/mimir_diag_shim_j007.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_j007.c -o $@

$(BUILD)/test_j007: $(LIBOBJS) $(BUILD)/mimir_fault_shim_i004.o $(BUILD)/mimir_diag_shim_j007.o $(BUILD)/test_j007.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/mimir_fault_shim_i004.o $(BUILD)/mimir_diag_shim_j007.o $(BUILD)/test_j007.o -Wl,--wrap=mimir_platform_map_acquire -Wl,--wrap=mimir_platform_map_release -Wl,--wrap=mimir_platform_global_lock -Wl,--wrap=mimir_platform_page_size -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc -Wl,--wrap=free -Wl,--wrap=write -o $@

test-j007: $(BUILD)/test_j007
	./$(BUILD)/test_j007

.PHONY: test-j007

# J-008: hardened build flavour + overflow/overhead evidence -
# a SEPARATE build directory (build-hardened/) so no hardened
# object can be linked into a production artefact by stale-
# file accident (the J-001 S5.1 directory-and-macro rule,
# carried to hardening). Flags probed on this Pi's toolchain
# (gcc 12.2 / glibc 2.36); per-flag verdicts and artefact
# evidence: docs/PHASE_10_HARDENED_BUILD.md. The default
# production build is untouched: no default target, flag or
# composition changes. Standalone via `make lib-hardened`,
# `make test-j008`, `make bench-j008`; NOT part of `make test`.
HARD    = build-hardened
HCFLAGS = $(CFLAGS) -O2 -D_FORTIFY_SOURCE=3 -fstack-protector-strong -fstack-clash-protection -Wformat -Wformat-security -Werror=format-security
HARDLINK = -Wl,-z,relro,-z,now,-z,noexecstack
HARDOBJS = $(HARD)/mimir_alloc.o $(HARD)/mimir_core.o $(HARD)/mimir_platform.o
HARDPIC  = $(HARD)/pic/mimir_alloc_pic.o $(HARD)/pic/mimir_core_pic.o $(HARD)/pic/mimir_platform_pic.o

$(HARD):
	mkdir -p $(HARD)

$(HARD)/pic: | $(HARD)
	mkdir -p $(HARD)/pic

$(HARD)/mimir_alloc.o: src/api/mimir_alloc.c include/mimir_alloc.h src/core/mimir_core.h | $(HARD)
	$(CC) $(HCFLAGS) -c src/api/mimir_alloc.c -o $@

$(HARD)/mimir_core.o: src/core/mimir_core.c src/core/mimir_core.h src/platform/mimir_platform.h | $(HARD)
	$(CC) $(HCFLAGS) -c src/core/mimir_core.c -o $@

$(HARD)/mimir_platform.o: src/platform/mimir_platform.c src/platform/mimir_platform.h | $(HARD)
	$(CC) $(HCFLAGS) -c src/platform/mimir_platform.c -o $@

$(HARD)/pic/mimir_alloc_pic.o: src/api/mimir_alloc.c include/mimir_alloc.h src/core/mimir_core.h | $(HARD)/pic
	$(CC) $(HCFLAGS) -fPIC -fvisibility=default -c src/api/mimir_alloc.c -o $@

$(HARD)/pic/mimir_core_pic.o: src/core/mimir_core.c src/core/mimir_core.h src/platform/mimir_platform.h | $(HARD)/pic
	$(CC) $(HCFLAGS) -fPIC -fvisibility=hidden -c src/core/mimir_core.c -o $@

$(HARD)/pic/mimir_platform_pic.o: src/platform/mimir_platform.c src/platform/mimir_platform.h | $(HARD)/pic
	$(CC) $(HCFLAGS) -fPIC -fvisibility=hidden -c src/platform/mimir_platform.c -o $@

$(HARD)/libmimiralloc.so: $(HARDPIC) $(MAPFILE) | $(HARD)
	$(CC) -shared $(HARDLINK) -Wl,--version-script=$(MAPFILE) -o $@ $(HARDPIC) -pthread

lib-hardened: $(HARD)/libmimiralloc.so

$(HARD)/test_j008.o: tests/core/test_j008.c include/mimir_alloc.h tests/core/mimir_stats_j002.h | $(HARD)
	$(CC) $(HCFLAGS) -fPIE -c tests/core/test_j008.c -o $@

$(HARD)/test_j008: $(HARDOBJS) $(HARD)/test_j008.o
	$(CC) $(HCFLAGS) -fPIE -pie $(HARDLINK) $(HARDOBJS) $(HARD)/test_j008.o -o $@

test-j008: $(HARD)/test_j008 $(HARD)/libmimiralloc.so
	./$(HARD)/test_j008

$(BUILD)/bench_j008.o: tests/core/bench_j008.c include/mimir_alloc.h tests/core/mimir_stats_j002.h | $(BUILD)
	$(CC) $(CFLAGS) -O2 -c tests/core/bench_j008.c -o $@

$(BUILD)/bench_j008: $(LIBOBJS) $(BUILD)/bench_j008.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/bench_j008.o -o $@

$(HARD)/bench_j008.o: tests/core/bench_j008.c include/mimir_alloc.h tests/core/mimir_stats_j002.h | $(HARD)
	$(CC) $(HCFLAGS) -c tests/core/bench_j008.c -o $@

$(HARD)/bench_j008: $(HARDOBJS) $(HARD)/bench_j008.o
	$(CC) $(HCFLAGS) $(HARDOBJS) $(HARD)/bench_j008.o -o $@

bench-j008: $(BUILD)/bench_j008 $(HARD)/bench_j008
	@echo production; ./$(BUILD)/bench_j008
	@echo production+stats; ./$(BUILD)/bench_j008 stats
	@echo hardened; ./$(HARD)/bench_j008
	@echo hardened+stats; ./$(HARD)/bench_j008 stats

.PHONY: lib-hardened test-j008 bench-j008

# K-002: Phase 11 baseline benchmark suite - one harness
# source (tests/perf/bench_k002.c) built twice: glibc leg
# (-DLEG_GLIBC, stdlib malloc/free) and MimirAlloc leg
# (banked LIBOBJS). Standalone via `make bench-k002`:
# it is NOT part of `make test`. The driver object is
# compiled -O2 (bench_j008 precedent); the allocator
# objects stay exactly the production build. The runner
# executes >= 5 repetitions per leg as separate processes.
$(BUILD)/bench_k002_glibc.o: tests/perf/bench_k002.c | $(BUILD)
	$(CC) $(CFLAGS) -O2 -DLEG_GLIBC -c tests/perf/bench_k002.c -o $@

$(BUILD)/bench_k002_glibc: $(BUILD)/bench_k002_glibc.o
	$(CC) $(CFLAGS) -O2 $(BUILD)/bench_k002_glibc.o -o $@

$(BUILD)/bench_k002_mimir.o: tests/perf/bench_k002.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -O2 -c tests/perf/bench_k002.c -o $@

$(BUILD)/bench_k002_mimir: $(LIBOBJS) $(BUILD)/bench_k002_mimir.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/bench_k002_mimir.o -o $@

bench-k002: $(BUILD)/bench_k002_glibc $(BUILD)/bench_k002_mimir
	./tests/perf/run_bench_k002.sh /tmp/k002_raw.txt 7
	python3 tests/perf/summarize_k002.py /tmp/k002_raw.txt

.PHONY: bench-k002

# K-004: build-flavour bench (docs/PHASE_11_PERFORMANCE_
# K004.md). Standalone via `make bench-k004`; NOT part of
# `make test`. Bench TU compiled -O2 (bench_j008 precedent);
# allocator objects carry the shipped CFLAGS.
$(BUILD)/bench_k004.o: tests/core/bench_k004.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -O2 -c tests/core/bench_k004.c -o $@
$(BUILD)/bench_k004: $(LIBOBJS) $(BUILD)/bench_k004.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/bench_k004.o -o $@
bench-k004: $(BUILD)/bench_k004
	./$(BUILD)/bench_k004
.PHONY: bench-k004

# K-005: locality bench - one harness (tests/perf/bench_k005.c)
# linked against banked LIBOBJS (-O0 shipped flavour; harness
# -O2, bench_k002 precedent). Standalone, NOT in `make test`.
$(BUILD)/bench_k005.o: tests/perf/bench_k005.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -O2 -c tests/perf/bench_k005.c -o $@
$(BUILD)/bench_k005: $(LIBOBJS) $(BUILD)/bench_k005.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/bench_k005.o -o $@
bench-k005: $(BUILD)/bench_k005
	./tests/perf/run_bench_k005.sh /tmp/k005_raw.txt 7
	python3 tests/perf/summarize_k005.py /tmp/k005_raw.txt
.PHONY: bench-k005

# K-006: false-sharing + concurrency-scaling probe
# (docs/PHASE_11_FALSE_SHARING_SCALING.md). One source, two
# binaries (bench_k002 pattern): -DLEG_GLIBC and the shipped
# -O2 mimir leg. Standalone via `make bench-k006` (7 fresh-
# process reps); `make test-k006` is the 1-rep smoke form.
# Neither is part of `make test`.
$(BUILD)/bench_k006_glibc.o: tests/perf/probe_k006.c | $(BUILD)
	$(CC) $(CFLAGS) -O2 -DLEG_GLIBC -c tests/perf/probe_k006.c -o $@

$(BUILD)/bench_k006_glibc: $(BUILD)/bench_k006_glibc.o
	$(CC) $(CFLAGS) -O2 $(BUILD)/bench_k006_glibc.o -o $@

$(BUILD)/bench_k006_mimir.o: tests/perf/probe_k006.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -O2 -c tests/perf/probe_k006.c -o $@

$(BUILD)/bench_k006_mimir: $(LIBOBJS) $(BUILD)/bench_k006_mimir.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/bench_k006_mimir.o -o $@

bench-k006: $(BUILD)/bench_k006_glibc $(BUILD)/bench_k006_mimir
	./tests/perf/run_bench_k006.sh /tmp/k006_raw.txt 7
	python3 tests/perf/summarize_k006.py /tmp/k006_raw.txt

test-k006: $(BUILD)/bench_k006_glibc $(BUILD)/bench_k006_mimir
	./tests/perf/run_bench_k006.sh /tmp/k006_smoke.txt 1
	python3 tests/perf/summarize_k006.py /tmp/k006_smoke.txt

.PHONY: bench-k006 test-k006

# K-007: Phase 11 batching experiments - one harness
# (tests/perf/bench_k007.c) built twice: glibc leg
# (-DLEG_GLIBC, stdlib malloc/free) and MimirAlloc leg
# (banked LIBOBJS, shipped -O2 flavour per K-004; harness
# compiled -O2, bench_k002 precedent). Standalone via
# `make bench-k007`; NOT part of `make test`.
$(BUILD)/bench_k007_glibc.o: tests/perf/bench_k007.c | $(BUILD)
	$(CC) $(CFLAGS) -O2 -DLEG_GLIBC -c tests/perf/bench_k007.c -o $@
$(BUILD)/bench_k007_glibc: $(BUILD)/bench_k007_glibc.o
	$(CC) $(CFLAGS) -O2 $(BUILD)/bench_k007_glibc.o -o $@
$(BUILD)/bench_k007_mimir.o: tests/perf/bench_k007.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -O2 -c tests/perf/bench_k007.c -o $@
$(BUILD)/bench_k007_mimir: $(LIBOBJS) $(BUILD)/bench_k007_mimir.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/bench_k007_mimir.o -o $@
bench-k007: $(BUILD)/bench_k007_glibc $(BUILD)/bench_k007_mimir
	./tests/perf/run_bench_k007.sh /tmp/k007_raw.txt 7
	python3 tests/perf/summarize_k007.py /tmp/k007_raw.txt
.PHONY: bench-k007

# K-008: tail-latency + RSS/PSS + energy probe
# (docs/PHASE_11_TAIL_RSS_ENERGY_K008.md). One source, two
# binaries (bench_k002 pattern): -DLEG_GLIBC and the shipped
# -O2 mimir leg. Standalone via `make bench-k008` (5 fresh-
# process reps + PMIC energy phase); `make test-k008` is the
# 1-rep smoke form. Neither is part of `make test`.
$(BUILD)/bench_k008_glibc.o: tests/perf/probe_k008.c | $(BUILD)
	$(CC) $(CFLAGS) -O2 -DLEG_GLIBC -c tests/perf/probe_k008.c -o $@

$(BUILD)/bench_k008_glibc: $(BUILD)/bench_k008_glibc.o
	$(CC) $(CFLAGS) -O2 $(BUILD)/bench_k008_glibc.o -o $@

$(BUILD)/bench_k008_mimir.o: tests/perf/probe_k008.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -O2 -c tests/perf/probe_k008.c -o $@

$(BUILD)/bench_k008_mimir: $(LIBOBJS) $(BUILD)/bench_k008_mimir.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/bench_k008_mimir.o -o $@

bench-k008: $(BUILD)/bench_k008_glibc $(BUILD)/bench_k008_mimir
	./tests/perf/run_bench_k008.sh /tmp/k008_raw.txt 5
	python3 tests/perf/summarize_k008.py /tmp/k008_raw.txt

test-k008: $(BUILD)/bench_k008_glibc $(BUILD)/bench_k008_mimir
	./tests/perf/run_bench_k008.sh /tmp/k008_smoke.txt 1
	python3 tests/perf/summarize_k008.py /tmp/k008_smoke.txt

.PHONY: bench-k008 test-k008

# M-004: Phase 13 fuzzing harness (docs/PHASE_13_FUZZING_M004.md;
# roadmap S10). Standalone via `make test-fuzz-m004`: seeded,
# bounded sequences against an ownership model, linking the
# LIBOBJS directly so the test-visible stats (J-002) and trim
# (I-003) routes are reachable. NOT part of `make test`.
$(BUILD)/fuzz_m004.o: tests/fuzz/fuzz_m004.c include/mimir_alloc.h tests/core/mimir_stats_j002.h tests/core/mimir_trim_i003.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/fuzz/fuzz_m004.c -o $@

$(BUILD)/fuzz_m004: $(LIBOBJS) $(BUILD)/fuzz_m004.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/fuzz_m004.o -o $@

test-fuzz-m004: $(BUILD)/fuzz_m004
	./tests/fuzz/run_fuzz_m004.sh ./$(BUILD)/fuzz_m004

.PHONY: test-fuzz-m004

# M-007 (Phase 13): versioning, SONAME and install - see
# docs/PHASE_13_VERSIONING_AND_RELEASE_M007.md (decisions
# D1-D5) and docs/REPRODUCIBLE_BUILD.md. Purely additive:
# the banked lib/static-lib/test targets above are untouched;
# the versioned library is built from the same PIC objects
# alongside build/libmimiralloc.so. ABI_EPOCH is the D2 ABI
# version (the SONAME integer); MIMIR_VERSION comes from the
# VERSION file at the repository root (D1).
MIMIR_VERSION := $(shell cat VERSION)
ABI_EPOCH     := 0
VLIB          = $(BUILD)/libmimiralloc.so.$(MIMIR_VERSION)
VSONAME       = libmimiralloc.so.$(ABI_EPOCH)
PREFIX        ?= /usr/local
LIBDIR        = $(PREFIX)/lib
INCLUDEDIR    = $(PREFIX)/include

$(VLIB): $(PICOBJS) $(MAPFILE) VERSION | $(BUILD)
	$(CC) -shared -Wl,--version-script=$(MAPFILE) -Wl,-soname,$(VSONAME) -o $@ $(PICOBJS) -pthread

$(BUILD)/$(VSONAME): $(VLIB)
	ln -sf libmimiralloc.so.$(MIMIR_VERSION) $@

lib-versioned: $(VLIB) $(BUILD)/$(VSONAME)

print-version:
	@echo $(MIMIR_VERSION)

install: $(VLIB) include/mimir_alloc.h
	install -d $(DESTDIR)$(LIBDIR) $(DESTDIR)$(INCLUDEDIR)
	install -m 0755 $(VLIB) $(DESTDIR)$(LIBDIR)/libmimiralloc.so.$(MIMIR_VERSION)
	ln -sf libmimiralloc.so.$(MIMIR_VERSION) $(DESTDIR)$(LIBDIR)/$(VSONAME)
	ln -sf $(VSONAME) $(DESTDIR)$(LIBDIR)/libmimiralloc.so
	install -m 0644 include/mimir_alloc.h $(DESTDIR)$(INCLUDEDIR)/mimir_alloc.h
ifeq ($(DESTDIR),)
	ldconfig $(LIBDIR) 2>/dev/null || true
endif

.PHONY: lib-versioned print-version install

# ------------------------------------------------------------------
# Z-060: pressure cycles on this host - the cycle probe
# under tests/perf/ (probe_z060.c: cycles / caps / madv /
# ceiling / hog modes), built against the production
# LIBOBJS (test-only static link, like probe-z050).
# Standalone via make test-z060; NOT part of make test
# (standing gate counts untouched). Recorded run:
# tests/perf/recorded_run_z13_z060.txt.
# ------------------------------------------------------------------
$(BUILD)/probe_z060.o: tests/perf/probe_z060.c tests/core/mimir_trim_i003.h tests/core/mimir_tune_g007.h tests/core/mimir_pool_z048.h tests/core/mimir_stats_j002.h include/mimir_alloc.h src/core/mimir_core.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/perf/probe_z060.c -o $@

$(BUILD)/probe_z060: $(LIBOBJS) $(BUILD)/probe_z060.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/probe_z060.o -o $@

probe-z060: $(BUILD)/probe_z060

.PHONY: probe-z060

test-z060: $(BUILD)/probe_z060
	./$(BUILD)/probe_z060 cycles
	./$(BUILD)/probe_z060 caps
	./$(BUILD)/probe_z060 madv

.PHONY: test-z060

# ------------------------------------------------------------------
# Z-064: lock-failure observability (D-01) evidence test -
# tests/core/test_z064_unlock.c drives the Z-064 unlock
# tally through the test-only unlock shim
# (tests/core/mimir_unlock_shim_z064.c, the I-004 --wrap
# heritage extended to mimir_platform_global_unlock):
# control leg (no injection, tally stays 0), report leg
# (the real unlock is performed, a failure status is
# reported to the core; the tally moves and the process
# stays unwedged), and a true-failure leg in a forked
# child (the real unlock is NOT performed; the tally
# still moves and is read back through the lock-free
# getter). Standalone via make test-z064; NOT part of
# make test. Recorded run:
# tests/perf/recorded_run_z13_z064.txt.
# ------------------------------------------------------------------
$(BUILD)/mimir_unlock_shim_z064.o: tests/core/mimir_unlock_shim_z064.c tests/core/mimir_unlock_shim_z064.h src/platform/mimir_platform.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/mimir_unlock_shim_z064.c -o $@

$(BUILD)/test_z064_unlock.o: tests/core/test_z064_unlock.c include/mimir_alloc.h tests/core/mimir_unlock_shim_z064.h tests/core/mimir_stats_j002.h src/core/mimir_core.h | $(BUILD)
	$(CC) $(CFLAGS) -Itests/core -c tests/core/test_z064_unlock.c -o $@

# The platform object for this test is built -fno-lto: the
# production -flto build inlines the one-line L6 unlock
# wrapper into the core, leaving no call for --wrap to
# interpose on (proven in the slice build: shim attempts
# stayed 0 under the plain LIBOBJS link). The core object
# under test remains the production -flto object; only the
# leaf platform object is compiled without LTO, from the
# same source at the same -O2.
$(BUILD)/mimir_platform_z064.o: src/platform/mimir_platform.c src/platform/mimir_platform.h | $(BUILD)
	$(CC) $(CFLAGS) -fno-lto -c src/platform/mimir_platform.c -o $@

$(BUILD)/test_z064_unlock: $(filter-out $(BUILD)/mimir_platform.o,$(LIBOBJS)) $(BUILD)/mimir_platform_z064.o $(BUILD)/mimir_unlock_shim_z064.o $(BUILD)/test_z064_unlock.o
	$(CC) $(CFLAGS) $(filter-out $(BUILD)/mimir_platform.o,$(LIBOBJS)) $(BUILD)/mimir_platform_z064.o $(BUILD)/mimir_unlock_shim_z064.o $(BUILD)/test_z064_unlock.o -Wl,--wrap=mimir_platform_global_unlock -o $@

test-z064: $(BUILD)/test_z064_unlock
	./$(BUILD)/test_z064_unlock

.PHONY: test-z064
# Z-065 silent courses made distinguishable (D-02) contract
# suite (tests/core/test_z065_silent.c), built against the
# production LIBOBJS plus the I-004 fault-injection shim
# (tests/core/mimir_fault_shim_i004.c, --wrap on the four L6
# entries; only the lock channel is armed by this suite).
# Standalone via make test-z065; NOT part of make test
# (standing gate counts untouched). Recorded run:
# tests/perf/recorded_run_z13_z065.txt.
# The platform object for this test is built -fno-lto: the
# production -flto build can inline the one-line L6 lock
# wrapper into the core, leaving no call for --wrap to
# interpose on (the Z-064 build fact). The core object under
# test remains the production -flto object; only the leaf
# platform object is compiled without LTO, from the same
# source at the same -O2.
# ------------------------------------------------------------------
$(BUILD)/mimir_fault_shim_i004_z065.o: tests/core/mimir_fault_shim_i004.c tests/core/mimir_fault_i004.h src/platform/mimir_platform.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/mimir_fault_shim_i004.c -o $@

$(BUILD)/mimir_platform_z065.o: src/platform/mimir_platform.c src/platform/mimir_platform.h | $(BUILD)
	$(CC) $(CFLAGS) -fno-lto -c src/platform/mimir_platform.c -o $@

$(BUILD)/test_z065_silent.o: tests/core/test_z065_silent.c include/mimir_alloc.h tests/core/mimir_fault_i004.h tests/core/mimir_stats_j002.h tests/core/mimir_trim_i003.h tests/core/mimir_drain_h001.h src/core/mimir_core.h | $(BUILD)
	$(CC) $(CFLAGS) -Itests/core -c tests/core/test_z065_silent.c -o $@

$(BUILD)/test_z065_silent: $(filter-out $(BUILD)/mimir_platform.o,$(LIBOBJS)) $(BUILD)/mimir_platform_z065.o $(BUILD)/mimir_fault_shim_i004_z065.o $(BUILD)/test_z065_silent.o
	$(CC) $(CFLAGS) $(filter-out $(BUILD)/mimir_platform.o,$(LIBOBJS)) $(BUILD)/mimir_platform_z065.o $(BUILD)/mimir_fault_shim_i004_z065.o $(BUILD)/test_z065_silent.o -Wl,--wrap=mimir_platform_map_acquire -Wl,--wrap=mimir_platform_map_release -Wl,--wrap=mimir_platform_global_lock -Wl,--wrap=mimir_platform_page_size -o $@

test-z065: $(BUILD)/test_z065_silent
	./$(BUILD)/test_z065_silent

.PHONY: test-z065

# ------------------------------------------------------------------
# Z-074: aligned allocation ABI + contract evidence -- the
# static contract test (tests/abi/test_z074.c, LIBOBJS link
# so the appended E-005 audit counters are readable), the
# dynamic C consumer (test_z074_dyn.c) and the C++ consumer
# (test_z074_cpp.cpp), both linked ONLY against
# build/libmimiralloc.so in the E-002/E-007 route, and the
# header-only self-containment objects (C and C++).
# Standalone via `make test-z074`; NOT part of `make test`
# (standing gate counts untouched). The full ABI recorded
# run (nm -D, DT_NEEDED, undefined-symbol and absence
# proofs) is tests/abi/run_z074.sh, filed as
# tests/abi/recorded_run_z13_z074.txt.
# ------------------------------------------------------------------
$(BUILD)/test_z074.o: tests/abi/test_z074.c include/mimir_alloc.h tests/abi/mimir_audit_e005.h | $(BUILD)
	$(CC) $(CFLAGS) -Itests/abi -c tests/abi/test_z074.c -o $@

$(BUILD)/test_z074: $(LIBOBJS) $(BUILD)/test_z074.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_z074.o -o $@

$(BUILD)/test_z074_dyn.o: tests/abi/test_z074_dyn.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/test_z074_dyn.c -o $@

$(BUILD)/test_z074_dyn: $(BUILD)/libmimiralloc.so $(BUILD)/test_z074_dyn.o
	$(CC) $(CFLAGS) $(BUILD)/test_z074_dyn.o -L$(BUILD) -lmimiralloc -Wl,-rpath,'$$ORIGIN' -o $@

$(BUILD)/test_z074_cpp.o: tests/abi/test_z074_cpp.cpp include/mimir_alloc.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -c tests/abi/test_z074_cpp.cpp -o $@

$(BUILD)/test_z074_cpp: $(BUILD)/libmimiralloc.so $(BUILD)/test_z074_cpp.o
	$(CXX) $(CXXFLAGS) $(BUILD)/test_z074_cpp.o -L$(BUILD) -lmimiralloc -Wl,-rpath,'$$ORIGIN' -o $@

$(BUILD)/header_only_z074_c.o: tests/abi/header_only_z074.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/header_only_z074.c -o $@

$(BUILD)/header_only_z074_cpp.o: tests/abi/header_only_z074.cpp include/mimir_alloc.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -c tests/abi/header_only_z074.cpp -o $@

test-z074: $(BUILD)/test_z074 $(BUILD)/test_z074_dyn $(BUILD)/test_z074_cpp $(BUILD)/header_only_z074_c.o $(BUILD)/header_only_z074_cpp.o
	./$(BUILD)/test_z074
	./$(BUILD)/test_z074_dyn
	./$(BUILD)/test_z074_cpp

.PHONY: test-z074

# ------------------------------------------------------------------
# Z-075: usable size exactness + ABI evidence -- the static
# exactness test (tests/abi/test_z075.c, LIBOBJS link so the
# appended E-005 audit counter is readable), the dynamic C
# consumer (test_z075_dyn.c) and the C++ consumer
# (test_z075_cpp.cpp), both linked ONLY against
# build/libmimiralloc.so in the E-002/E-007 route, and the
# header-only self-containment objects (C and C++).
# Standalone via `make test-z075`; NOT part of `make test`
# (standing gate counts untouched). The full ABI recorded
# run (nm -D, DT_NEEDED, undefined-symbol and absence
# proofs, incl. malloc_usable_size NOT exported per
# decision D-012) is tests/abi/run_z075.sh, filed as
# tests/abi/recorded_run_z13_z075.txt.
# ------------------------------------------------------------------
$(BUILD)/test_z075.o: tests/abi/test_z075.c include/mimir_alloc.h tests/abi/mimir_audit_e005.h | $(BUILD)
	$(CC) $(CFLAGS) -Itests/abi -c tests/abi/test_z075.c -o $@

$(BUILD)/test_z075: $(LIBOBJS) $(BUILD)/test_z075.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_z075.o -o $@

$(BUILD)/test_z075_dyn.o: tests/abi/test_z075_dyn.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/test_z075_dyn.c -o $@

$(BUILD)/test_z075_dyn: $(BUILD)/libmimiralloc.so $(BUILD)/test_z075_dyn.o
	$(CC) $(CFLAGS) $(BUILD)/test_z075_dyn.o -L$(BUILD) -lmimiralloc -Wl,-rpath,'$$ORIGIN' -o $@

$(BUILD)/test_z075_cpp.o: tests/abi/test_z075_cpp.cpp include/mimir_alloc.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -c tests/abi/test_z075_cpp.cpp -o $@

$(BUILD)/test_z075_cpp: $(BUILD)/libmimiralloc.so $(BUILD)/test_z075_cpp.o
	$(CXX) $(CXXFLAGS) $(BUILD)/test_z075_cpp.o -L$(BUILD) -lmimiralloc -Wl,-rpath,'$$ORIGIN' -o $@

$(BUILD)/header_only_z075_c.o: tests/abi/header_only_z075.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/header_only_z075.c -o $@

$(BUILD)/header_only_z075_cpp.o: tests/abi/header_only_z075.cpp include/mimir_alloc.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -c tests/abi/header_only_z075.cpp -o $@

test-z075: $(BUILD)/test_z075 $(BUILD)/test_z075_dyn $(BUILD)/test_z075_cpp $(BUILD)/header_only_z075_c.o $(BUILD)/header_only_z075_cpp.o
	./$(BUILD)/test_z075
	./$(BUILD)/test_z075_dyn
	./$(BUILD)/test_z075_cpp

.PHONY: test-z075
# Z-076: public statistics ABI + behaviour evidence -- the
# static test (tests/abi/test_z076.c, LIBOBJS link route:
# public surface cross-read against the internal J-002
# snapshot, L1 audit counter, deterministic L6 contention
# leg), the dynamic C consumer (test_z076_dyn.c) and the
# C++ consumer (test_z076_cpp.cpp), both linked ONLY
# against build/libmimiralloc.so in the E-002/E-007 route,
# and the header-only self-containment objects (C and C++).
# Standalone via `make test-z076`; NOT part of `make test`
# (standing gate counts untouched). The full ABI recorded
# run (nm -D, DT_NEEDED, undefined-symbol and absence
# proofs) is tests/abi/run_z076.sh, filed as
# tests/abi/recorded_run_z13_z076.txt.
# ------------------------------------------------------------------
$(BUILD)/test_z076.o: tests/abi/test_z076.c include/mimir_alloc.h tests/abi/mimir_audit_e005.h tests/core/mimir_stats_j002.h src/core/mimir_core.h | $(BUILD)
	$(CC) $(CFLAGS) -Itests/abi -c tests/abi/test_z076.c -o $@

$(BUILD)/test_z076: $(LIBOBJS) $(BUILD)/test_z076.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_z076.o -o $@

$(BUILD)/test_z076_dyn.o: tests/abi/test_z076_dyn.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/test_z076_dyn.c -o $@

$(BUILD)/test_z076_dyn: $(BUILD)/libmimiralloc.so $(BUILD)/test_z076_dyn.o
	$(CC) $(CFLAGS) $(BUILD)/test_z076_dyn.o -L$(BUILD) -lmimiralloc -Wl,-rpath,'$$ORIGIN' -o $@

$(BUILD)/test_z076_cpp.o: tests/abi/test_z076_cpp.cpp include/mimir_alloc.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -c tests/abi/test_z076_cpp.cpp -o $@

$(BUILD)/test_z076_cpp: $(BUILD)/libmimiralloc.so $(BUILD)/test_z076_cpp.o
	$(CXX) $(CXXFLAGS) $(BUILD)/test_z076_cpp.o -L$(BUILD) -lmimiralloc -Wl,-rpath,'$$ORIGIN' -o $@

$(BUILD)/header_only_z076_c.o: tests/abi/header_only_z076.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/header_only_z076.c -o $@

$(BUILD)/header_only_z076_cpp.o: tests/abi/header_only_z076.cpp include/mimir_alloc.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -c tests/abi/header_only_z076.cpp -o $@

test-z076: $(BUILD)/test_z076 $(BUILD)/test_z076_dyn $(BUILD)/test_z076_cpp $(BUILD)/header_only_z076_c.o $(BUILD)/header_only_z076_cpp.o
	./$(BUILD)/test_z076
	./$(BUILD)/test_z076_dyn
	./$(BUILD)/test_z076_cpp

.PHONY: test-z076
# Z-077: trim and reallocarray ABI + contract evidence -- the
# static contract test (tests/abi/test_z077.c, LIBOBJS link
# so the appended E-005 audit counters and the internal
# trim/pool/stats queries are readable), the dynamic C
# consumer (test_z077_dyn.c) and the C++ consumer
# (test_z077_cpp.cpp), both linked ONLY against
# build/libmimiralloc.so in the E-002/E-007 route, and the
# header-only self-containment objects (C and C++).
# Standalone via `make test-z077`; NOT part of `make test`
# (standing gate counts untouched). The full ABI recorded
# run (nm -D, DT_NEEDED, undefined-symbol and absence
# proofs) is tests/abi/run_z077.sh, filed as
# tests/abi/recorded_run_z13_z077.txt.
# ------------------------------------------------------------------
$(BUILD)/test_z077.o: tests/abi/test_z077.c include/mimir_alloc.h tests/abi/mimir_audit_e005.h tests/core/mimir_trim_i003.h tests/core/mimir_pool_z048.h tests/core/mimir_stats_j002.h src/core/mimir_core.h | $(BUILD)
	$(CC) $(CFLAGS) -Itests/abi -Itests/core -c tests/abi/test_z077.c -o $@

$(BUILD)/test_z077: $(LIBOBJS) $(BUILD)/test_z077.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_z077.o -o $@

$(BUILD)/test_z077_dyn.o: tests/abi/test_z077_dyn.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/test_z077_dyn.c -o $@

$(BUILD)/test_z077_dyn: $(BUILD)/libmimiralloc.so $(BUILD)/test_z077_dyn.o
	$(CC) $(CFLAGS) $(BUILD)/test_z077_dyn.o -L$(BUILD) -lmimiralloc -Wl,-rpath,'$$ORIGIN' -o $@

$(BUILD)/test_z077_cpp.o: tests/abi/test_z077_cpp.cpp include/mimir_alloc.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -c tests/abi/test_z077_cpp.cpp -o $@

$(BUILD)/test_z077_cpp: $(BUILD)/libmimiralloc.so $(BUILD)/test_z077_cpp.o
	$(CXX) $(CXXFLAGS) $(BUILD)/test_z077_cpp.o -L$(BUILD) -lmimiralloc -Wl,-rpath,'$$ORIGIN' -o $@

$(BUILD)/header_only_z077_c.o: tests/abi/header_only_z077.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/header_only_z077.c -o $@

$(BUILD)/header_only_z077_cpp.o: tests/abi/header_only_z077.cpp include/mimir_alloc.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -c tests/abi/header_only_z077.cpp -o $@

test-z077: $(BUILD)/test_z077 $(BUILD)/test_z077_dyn $(BUILD)/test_z077_cpp $(BUILD)/header_only_z077_c.o $(BUILD)/header_only_z077_cpp.o
	./$(BUILD)/test_z077
	./$(BUILD)/test_z077_dyn
	./$(BUILD)/test_z077_cpp

.PHONY: test-z077

# ------------------------------------------------------------------
# Z-078 (Wave 9, decision D-013): zero-size and errno
# contract closure (L-09). No library code changes and
# no new public symbol: the slice settles U-09 / U-12 /
# U-10 in the public header and the DECISION_LEDGER, and
# this suite pins the contract -- every zero-size form
# (exactly NULL / ENOMEM-with-*memptr-unchanged, counted
# as posture nulls, never failures), realloc-to-zero
# preservation on both paths, and errno untouched on
# every checked refusal (sentinel-pinned). Standalone
# via `make test-z078`; NOT part of `make test`
# (standing gate counts untouched). The full ABI
# recorded run (nm -D, DT_NEEDED, undefined-symbol and
# absence proofs) is tests/abi/run_z078.sh, filed as
# tests/abi/recorded_run_z13_z078.txt.
# ------------------------------------------------------------------
$(BUILD)/test_z078.o: tests/abi/test_z078.c include/mimir_alloc.h tests/abi/mimir_audit_e005.h tests/core/mimir_stats_j002.h src/core/mimir_core.h | $(BUILD)
	$(CC) $(CFLAGS) -Itests/abi -Itests/core -c tests/abi/test_z078.c -o $@

$(BUILD)/test_z078: $(LIBOBJS) $(BUILD)/test_z078.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_z078.o -o $@

$(BUILD)/test_z078_dyn.o: tests/abi/test_z078_dyn.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/test_z078_dyn.c -o $@

$(BUILD)/test_z078_dyn: $(BUILD)/libmimiralloc.so $(BUILD)/test_z078_dyn.o
	$(CC) $(CFLAGS) $(BUILD)/test_z078_dyn.o -L$(BUILD) -lmimiralloc -Wl,-rpath,'$$ORIGIN' -o $@

$(BUILD)/test_z078_cpp.o: tests/abi/test_z078_cpp.cpp include/mimir_alloc.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -c tests/abi/test_z078_cpp.cpp -o $@

$(BUILD)/test_z078_cpp: $(BUILD)/libmimiralloc.so $(BUILD)/test_z078_cpp.o
	$(CXX) $(CXXFLAGS) $(BUILD)/test_z078_cpp.o -L$(BUILD) -lmimiralloc -Wl,-rpath,'$$ORIGIN' -o $@

$(BUILD)/header_only_z078_c.o: tests/abi/header_only_z078.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/header_only_z078.c -o $@

$(BUILD)/header_only_z078_cpp.o: tests/abi/header_only_z078.cpp include/mimir_alloc.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -c tests/abi/header_only_z078.cpp -o $@

test-z078: $(BUILD)/test_z078 $(BUILD)/test_z078_dyn $(BUILD)/test_z078_cpp $(BUILD)/header_only_z078_c.o $(BUILD)/header_only_z078_cpp.o
	./$(BUILD)/test_z078
	./$(BUILD)/test_z078_dyn
	./$(BUILD)/test_z078_cpp

.PHONY: test-z078

# Z-079: budget enforcement evidence
# (tests/core/test_z079_budget.c), built against the
# internal budget / stats surfaces (shape (b) headers
# under tests/core/). Standalone target
# `make test-z079`; NOT part of `make test`.

$(BUILD)/test_z079_budget.o: tests/core/test_z079_budget.c include/mimir_alloc.h tests/core/mimir_stats_j002.h tests/core/mimir_budget_z079.h | $(BUILD)
	$(CC) $(CFLAGS) -Itests/core -c tests/core/test_z079_budget.c -o $@

$(BUILD)/test_z079_budget: $(LIBOBJS) $(BUILD)/test_z079_budget.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_z079_budget.o -o $@

test-z079: $(BUILD)/test_z079_budget
	./$(BUILD)/test_z079_budget

.PHONY: test-z079
# ------------------------------------------------------------------
# Z-080: SONAME, versioning, install (D-07) -- the M-007
# versioned library (above) proven on this host against the
# current ten-symbol surface, plus the consumer route that
# records the versioned name. The consumer under tests/abi/
# (test_z080_dyn.c) links ONLY against the versioned library
# file build/libmimiralloc.so.$(MIMIR_VERSION), whose SONAME
# is libmimiralloc.so.$(ABI_EPOCH): its DT_NEEDED therefore
# names the SONAME -- the versioned identity -- never the
# unversioned build-tree name the E-002 route records. It
# runs through an $ORIGIN rpath, resolving the SONAME
# symlink the lib-versioned target lays down beside it.
# Standalone via `make test-z080`; NOT part of `make test`
# (standing gate counts untouched). The full recorded run
# (staging-prefix install, the staged ldconfig proof, and
# the staged consumer) is tests/abi/run_z080.sh, filed as
# tests/abi/recorded_run_z13_z080.txt; the ldconfig story is
# written down in docs/SHARED_LIBRARY_BUILD.md (Z-080
# section).
# ------------------------------------------------------------------
$(BUILD)/test_z080_dyn.o: tests/abi/test_z080_dyn.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/test_z080_dyn.c -o $@

$(BUILD)/test_z080_dyn: $(VLIB) $(BUILD)/$(VSONAME) $(BUILD)/test_z080_dyn.o
	$(CC) $(CFLAGS) $(BUILD)/test_z080_dyn.o $(VLIB) -Wl,-rpath,'$$ORIGIN' -o $@

test-z080: $(BUILD)/test_z080_dyn
	./$(BUILD)/test_z080_dyn

.PHONY: test-z080

# ------------------------------------------------------------------
# Z-081 (Wave 9, D-10): contracts appendix and ABI audit.
# The static audit test (tests/abi/test_z081.c, LIBOBJS
# link so all ten E-005 audit counters are readable and
# reconciled one-per-public-symbol), the dynamic C
# consumer (test_z081_dyn.c) and the C++ consumer
# (test_z081_cpp.cpp), both linked ONLY against
# build/libmimiralloc.so in the E-002/E-007 route, and
# the header-only self-containment objects (C and C++),
# which take all ten prototypes by address. Standalone
# via `make test-z081`; NOT part of `make test`
# (standing gate counts untouched). The full ABI
# recorded run (nm -D, three-way agreement, absence
# proofs, and the Appendix A documentation gate) is
# tests/abi/run_z081.sh, filed as
# tests/abi/recorded_run_z13_z081.txt; the audit report
# is docs/Z13_Z081_ABI_AUDIT.md.
# ------------------------------------------------------------------
$(BUILD)/test_z081.o: tests/abi/test_z081.c include/mimir_alloc.h tests/abi/mimir_audit_e005.h | $(BUILD)
	$(CC) $(CFLAGS) -Itests/abi -c tests/abi/test_z081.c -o $@

$(BUILD)/test_z081: $(LIBOBJS) $(BUILD)/test_z081.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_z081.o -o $@

$(BUILD)/test_z081_dyn.o: tests/abi/test_z081_dyn.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/test_z081_dyn.c -o $@

$(BUILD)/test_z081_dyn: $(BUILD)/libmimiralloc.so $(BUILD)/test_z081_dyn.o
	$(CC) $(CFLAGS) $(BUILD)/test_z081_dyn.o -L$(BUILD) -lmimiralloc -Wl,-rpath,'$$ORIGIN' -o $@

$(BUILD)/test_z081_cpp.o: tests/abi/test_z081_cpp.cpp include/mimir_alloc.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -c tests/abi/test_z081_cpp.cpp -o $@

$(BUILD)/test_z081_cpp: $(BUILD)/libmimiralloc.so $(BUILD)/test_z081_cpp.o
	$(CXX) $(CXXFLAGS) $(BUILD)/test_z081_cpp.o -L$(BUILD) -lmimiralloc -Wl,-rpath,'$$ORIGIN' -o $@

$(BUILD)/header_only_z081_c.o: tests/abi/header_only_z081.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/header_only_z081.c -o $@

$(BUILD)/header_only_z081_cpp.o: tests/abi/header_only_z081.cpp include/mimir_alloc.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -c tests/abi/header_only_z081.cpp -o $@

test-z081: $(BUILD)/test_z081 $(BUILD)/test_z081_dyn $(BUILD)/test_z081_cpp $(BUILD)/header_only_z081_c.o $(BUILD)/header_only_z081_cpp.o
	./$(BUILD)/test_z081
	./$(BUILD)/test_z081_dyn
	./$(BUILD)/test_z081_cpp

.PHONY: test-z081

# ------------------------------------------------------------------
# Z-082 (Wave 10, L-01's opt-in route; decision D-015):
# the interposing variant -- an OPT-IN build whose library
# interposes the malloc family. src/api/mimir_interpose.c
# defines the ten standard names with direct namespaced
# counterparts (malloc, free, cfree, calloc, realloc,
# reallocarray, aligned_alloc, posix_memalign,
# malloc_usable_size, malloc_trim) as pure forwarders to
# the L1 mimir_* entries, and is linked ONLY into
# build/libmimiralloc_interpose.so under its own version
# script (src/api/mimir_interpose.map: exactly 20 exports
# -- the 10 namespaced + the 10 standard names). The
# default libmimiralloc.so is untouched: its export list
# stays exactly the ten namespaced names and it interposes
# nothing (L-01 stands for the default build). The symbol
# audit against this host's glibc set -- every missing
# symbol a named list entry -- is filed in
# docs/Z13_Z082_INTERPOSING_VARIANT.md S4 and
# tests/abi/recorded_run_z13_z082.txt S4 (generated by
# tests/abi/run_z082.sh). The interpose object and the
# Z-082 test objects are compiled -fno-builtin so no
# builtin malloc-family assumption can rewrite the
# interposed definitions or fold the probes. The
# LD_PRELOAD probe consumer (test_z082_pre.c) links NO
# MimirAlloc artifact; the run script and test-z082 run
# it plain (glibc verdict) and preloaded (MimirAlloc
# verdict). Standalone via `make lib-interpose` /
# `make test-z082`; NOT part of `make test` (standing
# gate counts untouched).
# ------------------------------------------------------------------
IPOLIB = $(BUILD)/libmimiralloc_interpose.so
IPOMAP = src/api/mimir_interpose.map

$(PICDIR)/mimir_interpose_pic.o: src/api/mimir_interpose.c include/mimir_alloc.h $(IPOMAP) | $(PICDIR)
	$(CC) $(CFLAGS) -fno-builtin -fPIC -fvisibility=default -c src/api/mimir_interpose.c -o $@

$(IPOLIB): $(PICOBJS) $(PICDIR)/mimir_interpose_pic.o $(IPOMAP) | $(BUILD)
	$(CC) -shared -Wl,--version-script=$(IPOMAP) -o $@ $(PICOBJS) $(PICDIR)/mimir_interpose_pic.o -pthread

lib-interpose: $(IPOLIB)

$(BUILD)/mimir_interpose.o: src/api/mimir_interpose.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -fno-builtin -c src/api/mimir_interpose.c -o $@

$(BUILD)/test_z082.o: tests/abi/test_z082.c include/mimir_alloc.h tests/abi/mimir_audit_e005.h | $(BUILD)
	$(CC) $(CFLAGS) -fno-builtin -Itests/abi -c tests/abi/test_z082.c -o $@

$(BUILD)/test_z082: $(LIBOBJS) $(BUILD)/mimir_interpose.o $(BUILD)/test_z082.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/mimir_interpose.o $(BUILD)/test_z082.o -o $@

$(BUILD)/test_z082_dyn.o: tests/abi/test_z082_dyn.c | $(BUILD)
	$(CC) $(CFLAGS) -fno-builtin -c tests/abi/test_z082_dyn.c -o $@

$(BUILD)/test_z082_dyn: $(IPOLIB) $(BUILD)/test_z082_dyn.o
	$(CC) $(CFLAGS) $(BUILD)/test_z082_dyn.o -L$(BUILD) -lmimiralloc_interpose -Wl,-rpath,'$$ORIGIN' -o $@

$(BUILD)/test_z082_cpp.o: tests/abi/test_z082_cpp.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -fno-builtin -c tests/abi/test_z082_cpp.cpp -o $@

$(BUILD)/test_z082_cpp: $(IPOLIB) $(BUILD)/test_z082_cpp.o
	$(CXX) $(CXXFLAGS) $(BUILD)/test_z082_cpp.o -L$(BUILD) -lmimiralloc_interpose -Wl,-rpath,'$$ORIGIN' -o $@

$(BUILD)/test_z082_pre.o: tests/abi/test_z082_pre.c | $(BUILD)
	$(CC) $(CFLAGS) -fno-builtin -c tests/abi/test_z082_pre.c -o $@

$(BUILD)/test_z082_pre: $(BUILD)/test_z082_pre.o
	$(CC) $(CFLAGS) $(BUILD)/test_z082_pre.o -o $@

test-z082: $(BUILD)/test_z082 $(BUILD)/test_z082_dyn $(BUILD)/test_z082_cpp $(BUILD)/test_z082_pre
	./$(BUILD)/test_z082
	./$(BUILD)/test_z082_dyn
	./$(BUILD)/test_z082_cpp
	./$(BUILD)/test_z082_pre | grep -q 'PRELOAD-VERDICT: GLIBC'
	LD_PRELOAD=$(CURDIR)/$(IPOLIB) ./$(BUILD)/test_z082_pre | grep -q 'PRELOAD-VERDICT: MIMIR'

.PHONY: lib-interpose test-z082

# ------------------------------------------------------------------
# Z-083: memalign-family ABI + contract evidence -- the
# static contract test (tests/abi/test_z083.c, LIBOBJS link
# so the appended E-005 audit counters and the internal
# J-002 stats snapshot are readable), the dynamic C
# consumer (test_z083_dyn.c) and the C++ consumer
# (test_z083_cpp.cpp), both linked ONLY against
# build/libmimiralloc.so in the E-002/E-007 route, and the
# header-only self-containment objects (C and C++).
# Standalone via `make test-z083`; NOT part of `make test`
# (standing gate counts untouched). The full ABI recorded
# run (nm -D, DT_NEEDED, undefined-symbol and absence
# proofs, plus the host glibc allocation-symbol inventory
# the gap list is built from) is tests/abi/run_z083.sh,
# filed as tests/abi/recorded_run_z13_z083.txt.
# ------------------------------------------------------------------
$(BUILD)/test_z083.o: tests/abi/test_z083.c include/mimir_alloc.h tests/abi/mimir_audit_e005.h tests/core/mimir_stats_j002.h src/core/mimir_core.h | $(BUILD)
	$(CC) $(CFLAGS) -Itests/abi -Itests/core -c tests/abi/test_z083.c -o $@

$(BUILD)/test_z083: $(LIBOBJS) $(BUILD)/test_z083.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_z083.o -o $@

$(BUILD)/test_z083_dyn.o: tests/abi/test_z083_dyn.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/test_z083_dyn.c -o $@

$(BUILD)/test_z083_dyn: $(BUILD)/libmimiralloc.so $(BUILD)/test_z083_dyn.o
	$(CC) $(CFLAGS) $(BUILD)/test_z083_dyn.o -L$(BUILD) -lmimiralloc -Wl,-rpath,'$$ORIGIN' -o $@

$(BUILD)/test_z083_cpp.o: tests/abi/test_z083_cpp.cpp include/mimir_alloc.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -c tests/abi/test_z083_cpp.cpp -o $@

$(BUILD)/test_z083_cpp: $(BUILD)/libmimiralloc.so $(BUILD)/test_z083_cpp.o
	$(CXX) $(CXXFLAGS) $(BUILD)/test_z083_cpp.o -L$(BUILD) -lmimiralloc -Wl,-rpath,'$$ORIGIN' -o $@

$(BUILD)/header_only_z083_c.o: tests/abi/header_only_z083.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/abi/header_only_z083.c -o $@

$(BUILD)/header_only_z083_cpp.o: tests/abi/header_only_z083.cpp include/mimir_alloc.h | $(BUILD)
	$(CXX) $(CXXFLAGS) -c tests/abi/header_only_z083.cpp -o $@

test-z083: $(BUILD)/test_z083 $(BUILD)/test_z083_dyn $(BUILD)/test_z083_cpp $(BUILD)/header_only_z083_c.o $(BUILD)/header_only_z083_cpp.o
	./$(BUILD)/test_z083
	./$(BUILD)/test_z083_dyn
	./$(BUILD)/test_z083_cpp

.PHONY: test-z083
# ------------------------------------------------------------------
# Z-086: desktop battery (tests/abi/run_z086.sh) - KDE
# applications under the Z-082 interposing variant inside
# a contained session (private HOME/XDG root, private
# dbus-run-session, headless Qt platform); the script is
# the battery and its stdout is the recorded run
# (tests/abi/recorded_run_z13_z086.txt). Standalone via
# `make test-z086`; NOT part of `make test` (standing gate
# counts untouched).

test-z086: $(IPOLIB)
	bash tests/abi/run_z086.sh

.PHONY: test-z086

# ------------------------------------------------------------------
# Z-087: Aesir boundary trial (tests/abi/run_z087.sh) - the
# Aesir CPU engine on this host (source run via the Aesir
# seat's canonical pixi/mojo road, read-only toward the
# Aesir forge) plain vs under the Z-082 interposing variant;
# the script is the trial and its stdout is the recorded run
# (tests/abi/recorded_run_z13_z087.txt). Standalone via
# `make test-z087`; NOT part of `make test` (standing gate
# counts untouched).

test-z087: $(IPOLIB)
	bash tests/abi/run_z087.sh

.PHONY: test-z087
# ------------------------------------------------------------------
# Z-088 (Wave 10): failure drills under preload
# (tests/abi/run_z088.sh) -- corruption and kill drills
# inside processes preloaded with the Z-082 interposing
# variant; the victim (tests/abi/drill_z088.c) is an
# ordinary glibc consumer linked against no MimirAlloc
# artifact (-ldl only, for the dlsym-resolved public
# statistics snapshot), compiled -fno-builtin so no
# builtin malloc-family assumption can rewrite the
# drill calls. The runner is the battery and its stdout
# is the recorded run
# (tests/abi/recorded_run_z13_z088.txt). Standalone via
# `make test-z088`; NOT part of `make test` (standing
# gate counts untouched).
# ------------------------------------------------------------------
$(BUILD)/drill_z088.o: tests/abi/drill_z088.c | $(BUILD)
	$(CC) $(CFLAGS) -fno-builtin -c tests/abi/drill_z088.c -o $@

$(BUILD)/drill_z088: $(BUILD)/drill_z088.o
	$(CC) $(CFLAGS) $(BUILD)/drill_z088.o -o $@ -ldl

test-z088: $(IPOLIB) $(BUILD)/drill_z088
	bash tests/abi/run_z088.sh

.PHONY: test-z088
# Z-089: rollback and never-preload packet
# (tests/abi/run_z089.sh) - one-variable rollback proven
# from a broken state: a harness process spawned by the
# script, preloaded with a deliberately poisoned
# allocator (tests/abi/poison_z089.c), fails with rc 3;
# the identical command with LD_PRELOAD unset is healthy
# and byte-identical to the glibc control. The script is
# the drill and its stdout is the recorded run
# (tests/abi/recorded_run_z13_z089.txt). The never-
# preload ops doc is docs/Z13_Z089_ROLLBACK_NEVER_PRELOAD.md.
# Standalone via `make test-z089`; NOT part of `make test`
# (standing gate counts untouched).

test-z089: $(IPOLIB)
	bash tests/abi/run_z089.sh

.PHONY: test-z089
# ------------------------------------------------------------------
# Z-092: batch API prototype contract
# (tests/contract/run_z092.sh) -- bulk same-class
# alloc/free over the Wave-4 TLS cache, shaped by
# Z-091's F-4 verdict; contract header
# tests/contract/mimir_batch_z092.h, slice doc
# docs/Z13_Z092_BATCH_API_PROTOTYPE.md. The runner
# builds the suite against the library OBJECTS
# (test-only static link), runs it, and proves the
# prototype is not a public symbol (nm -D: exactly
# the 10 public exports, zero mimir_batch_* names).
# Standalone via `make test-z092`; NOT part of
# `make test` (standing gate counts untouched).
# ------------------------------------------------------------------
test-z092:
	bash tests/contract/run_z092.sh

.PHONY: test-z092
# ------------------------------------------------------------------
# Z-094: real workload traces
# (tests/perf/mimir_trace_z094.c) -- audit-hook
# LD_PRELOAD tracer shim forwarding to glibc and
# logging every malloc-family call; canonical traces
# in tests/perf/traces/ (python import storm, git
# object churn, Ollama session) are captured once by
# tests/perf/capture_z094.sh and verified by replay
# (tests/perf/replay_z094.py) on glibc and mimir legs
# via tests/perf/run_z094.sh. Slice doc
# docs/Z13_Z094_REAL_WORKLOAD_TRACES.md.
# Standalone via `make test-z094`; NOT part of
# `make test` (standing gate counts untouched).
# ------------------------------------------------------------------
$(BUILD)/libmimirtrace_z094.so: tests/perf/mimir_trace_z094.c | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -O2 -shared -fPIC -fno-builtin tests/perf/mimir_trace_z094.c -o $@ -ldl

trace-lib-z094: $(BUILD)/libmimirtrace_z094.so

.PHONY: trace-lib-z094

test-z094:
	bash tests/perf/run_z094.sh

.PHONY: test-z094

# ------------------------------------------------------------------
# Z-102: memory-pressure chaos (tests/perf/probe_z102.c,
# modes dense / small / poll / budget / heritage; runner
# tests/perf/run_z102.sh) -- cgroup ceilings (4 GiB,
# 16 GiB, systemd user scopes holding only the probe)
# over allocation storms on both allocator legs
# (probe_z102_mimir links the production LIBOBJS;
# probe_z102_glibc is the -DLEG_GLIBC control, the
# bench_k002 pattern). The runner is the battery and
# its stdout is the recorded run
# (tests/perf/recorded_run_z13_z102.txt); the slice
# report is docs/Z13_Z102_MEMORY_PRESSURE_CHAOS.md.
# Standalone via `make test-z102`; NOT part of
# `make test` (standing gate counts untouched).
# ------------------------------------------------------------------
$(BUILD)/probe_z102.o: tests/perf/probe_z102.c include/mimir_alloc.h src/core/mimir_core.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/perf/probe_z102.c -o $@

$(BUILD)/probe_z102_mimir: $(LIBOBJS) $(BUILD)/probe_z102.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/probe_z102.o -o $@

$(BUILD)/probe_z102_glibc.o: tests/perf/probe_z102.c | $(BUILD)
	$(CC) $(CFLAGS) -DLEG_GLIBC -c tests/perf/probe_z102.c -o $@

$(BUILD)/probe_z102_glibc: $(BUILD)/probe_z102_glibc.o
	$(CC) $(CFLAGS) $(BUILD)/probe_z102_glibc.o -o $@

probe-z102: $(BUILD)/probe_z102_mimir $(BUILD)/probe_z102_glibc

.PHONY: probe-z102

test-z102: probe-z102
	bash tests/perf/run_z102.sh

.PHONY: test-z102

# ------------------------------------------------------------------
# Z-104: sanitizer and warning matrix (tests/abi/run_z104.sh)
# -- ASan/UBSan/both builds of the full suite plus the M-003
# extended warning gates on the three shipped flavours on
# x86-64, with detection controls (tests/abi/probe_z104.c)
# proving the sanitizers can see and measuring the ASan
# coverage boundary for mimir-served spans. Slice doc
# docs/Z13_Z104_SANITIZER_WARNING_MATRIX.md; recorded run
# tests/abi/recorded_run_z13_z104.txt. Standalone via
# `make test-z104`; NOT part of `make test` (standing gate
# counts untouched).
# ------------------------------------------------------------------------
test-z104:
	bash tests/abi/run_z104.sh

.PHONY: test-z104
# ------------------------------------------------------------------
# Z-105: release engineering (tests/abi/run_z105.sh) --
# the version-packet evidence and reproducible-build
# proof on this host: two full clean builds staged
# outside the tree, compared hash by hash; surface
# proofs (13 default / 20 interpose exports, SONAME,
# batch prototype not public); staged install + E-004
# consumer proof; sha256sum -c from a fresh directory.
# Slice doc docs/Z13_Z105_RELEASE_ENGINEERING.md;
# decision D-017. Standalone via `make test-z105`;
# NOT part of `make test` (standing gate counts
# untouched).
# ------------------------------------------------------------------
test-z105:
	bash tests/abi/run_z105.sh

.PHONY: test-z105
# ------------------------------------------------------------------
# Z-109: Wave 13 reserve (pool choice: API fuzz at scale) --
# libFuzzer-style harness over the FULL public surface
# (tests/fuzz/fuzz_z109.c; slice doc
# docs/Z13_Z109_API_FUZZ.md; recorded run
# tests/fuzz/recorded_run_z13_z109.txt). Two binaries from
# one source: the plain harness and an injection build
# (-DZ109_INJECT) linked with the I-004 fault shim under
# -Wl,--wrap on the four L6 entries, arming single-shot
# mmap refusals (the D-09 coverage gap). The shim object
# rule above (test-i004) is reused, not duplicated.
# Standalone via `make test-fuzz-z109`; NOT part of
# `make test` (standing gate counts untouched).
# ------------------------------------------------------------------
$(BUILD)/fuzz_z109.o: tests/fuzz/fuzz_z109.c include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/fuzz/fuzz_z109.c -o $@

$(BUILD)/fuzz_z109: $(LIBOBJS) $(BUILD)/fuzz_z109.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/fuzz_z109.o -o $@

$(BUILD)/fuzz_z109_inject.o: tests/fuzz/fuzz_z109.c include/mimir_alloc.h tests/core/mimir_fault_i004.h | $(BUILD)
	$(CC) $(CFLAGS) -DZ109_INJECT -c tests/fuzz/fuzz_z109.c -o $@

$(BUILD)/fuzz_z109_inject: $(LIBOBJS) $(BUILD)/mimir_fault_shim_i004.o $(BUILD)/fuzz_z109_inject.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/mimir_fault_shim_i004.o $(BUILD)/fuzz_z109_inject.o -Wl,--wrap=mimir_platform_map_acquire -Wl,--wrap=mimir_platform_map_release -Wl,--wrap=mimir_platform_global_lock -Wl,--wrap=mimir_platform_page_size -o $@

test-fuzz-z109: $(BUILD)/fuzz_z109 $(BUILD)/fuzz_z109_inject
	./tests/fuzz/run_fuzz_z109.sh ./$(BUILD)/fuzz_z109 ./$(BUILD)/fuzz_z109_inject

.PHONY: test-fuzz-z109
# ------------------------------------------------------------------
# Z-113: Wave 13 reserve (pool choice: GPU-shared UMA pool
# behaviour) -- banked bench_k002 workloads under two phases
# (tests/perf/probe_z113.c wraps bench_k002.c UNMODIFIED,
# the probe_z005 pattern; runner tests/perf/run_z113.sh;
# summariser tests/perf/summarize_z113.py; slice doc
# docs/Z13_Z113_GPU_SHARED_UMA.md; recorded run
# tests/perf/recorded_run_z13_z113.txt). Two binaries from
# one source: glibc leg (-DLEG_GLIBC) and mimiralloc leg.
# Standalone via `make test-z113`; NOT part of `make test`
# (standing gate counts untouched). The runner builds the
# probes itself if absent, following run_perf_z005.sh.
# ------------------------------------------------------------------
test-z113:
	./tests/perf/run_z113.sh tests/perf/raw_z113.txt 5
	python3 tests/perf/summarize_z113.py tests/perf/raw_z113.txt

.PHONY: test-z113
# ------------------------------------------------------------------
# Z-115: Wave 13 reserve (pool choice: Aesir KV-cache-shaped
# allocation specialisation) -- synthetic KV-cache pattern
# (tests/perf/probe_z115.c: kv_append realloc growth,
# kv_blocks resident pool + churn, kv_mixed serving mix)
# measured on this allocator vs both glibc columns (default
# and the Z-098 gcombo_cache tuned string, engagement proven
# by the banked probe_z098); Aesir tree read-only, Z-087
# blockers re-checked in the runner. Runner
# tests/perf/run_z115.sh; summariser
# tests/perf/summarize_z115.py; slice doc
# docs/Z13_Z115_KV_CACHE_AESIR.md; recorded run
# tests/perf/recorded_run_z13_z115.txt. Standalone via
# `make test-z115`; NOT part of `make test` (standing gate
# counts untouched).
# ------------------------------------------------------------------
test-z115:
	./tests/perf/run_z115.sh tests/perf/raw_z115.txt 5

.PHONY: test-z115

# MA4-W9: budget arena evidence test (tests/core/test_ma4_arena.c).
# Standalone target like the other slice tests; not in `make test`.
$(BUILD)/test_ma4_arena.o: tests/core/test_ma4_arena.c include/mimir_arena.h | $(BUILD)
	$(CC) $(CFLAGS) -c tests/core/test_ma4_arena.c -o $@

$(BUILD)/test_ma4_arena: $(LIBOBJS) $(BUILD)/test_ma4_arena.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/test_ma4_arena.o -o $@

test-ma4-arena: $(BUILD)/test_ma4_arena
	./$(BUILD)/test_ma4_arena

.PHONY: test-ma4-arena
# MA4-W10 (Surface B page pool, W5 contract): standalone target; the
# pool is a separate integration surface, NOT part of LIBOBJS / the
# 4-function libmimiralloc ABI (W7 Q7).
test-pagepool: | $(BUILD)
	$(CC) $(CFLAGS) -c src/platform/mimir_platform.c -o $(BUILD)/pp_platform.o
	$(CC) $(CFLAGS) -c src/pagepool/mimir_pagepool.c -o $(BUILD)/pp_pool.o
	$(CC) $(CFLAGS) tests/core/test_ma4_pagepool.c $(BUILD)/pp_pool.o $(BUILD)/pp_platform.o -o $(BUILD)/test_ma4_pagepool
	./$(BUILD)/test_ma4_pagepool

# ALLFIX-A1: foreground-commit fault-injection proof (munmap hole).
test-pagepool-fault: | $(BUILD)
	$(CC) $(CFLAGS) -c src/platform/mimir_platform.c -o $(BUILD)/pp_platform.o
	$(CC) $(CFLAGS) -c src/pagepool/mimir_pagepool.c -o $(BUILD)/pp_pool.o
	$(CC) $(CFLAGS) tests/core/test_ma4_pagepool_fault.c $(BUILD)/pp_pool.o $(BUILD)/pp_platform.o -o $(BUILD)/test_ma4_pagepool_fault
	./$(BUILD)/test_ma4_pagepool_fault

.PHONY: test-pagepool-fault

# STRIX-STUDY SLICE B: pagepool admission/retirement conservation proof
# (fault injection at every chunk boundary + reference-ledger model check).
test-pagepool-strix: | $(BUILD)
	$(CC) $(CFLAGS) -c src/platform/mimir_platform.c -o $(BUILD)/pp_platform.o
	$(CC) $(CFLAGS) -c src/pagepool/mimir_pagepool.c -o $(BUILD)/pp_pool.o
	$(CC) $(CFLAGS) tests/core/test_strix_pagepool_conservation.c $(BUILD)/pp_pool.o $(BUILD)/pp_platform.o -o $(BUILD)/test_strix_pagepool_conservation
	./$(BUILD)/test_strix_pagepool_conservation

.PHONY: test-pagepool-strix

# MA4-W12 contract suites (tests/contract/test_ma4_*_contract.c),
# reconciled to the landed W9/W10/W11 APIs by MA10-R6/W12-RECON.
# Standalone via the runner (which self-locks through
# /tmp/mimiralloc-build.lock); NOT part of `make test`.
test-ma4-contract:
	./tests/contract/run_ma4.sh

.PHONY: test-ma4-contract
# MA8 (churn harness, slice MA8-S3): one binary, CLI backend select.
# Bench TUs at -O2; allocator objects keep shipped CFLAGS via $(LIBOBJS).
# Standalone, NOT in `make test`.
MA8OBJS = $(BUILD)/bench_ma8.o $(BUILD)/bench_ma8_hist.o $(BUILD)/bench_ma8_stats.o $(BUILD)/bench_ma8_wl_statepage.o $(BUILD)/bench_ma8_wl_statepage_adapter.o $(BUILD)/bench_ma8_wl_kvspill.o
$(BUILD)/bench_ma8.o: tests/perf/bench_ma8.c tests/perf/bench_ma8_core.h tests/perf/bench_ma8_hist.h tests/perf/bench_ma8_stats.h | $(BUILD)
	$(CC) $(CFLAGS) -O2 -c tests/perf/bench_ma8.c -o $@
$(BUILD)/bench_ma8_hist.o: tests/perf/bench_ma8_hist.c tests/perf/bench_ma8_hist.h | $(BUILD)
	$(CC) $(CFLAGS) -O2 -c tests/perf/bench_ma8_hist.c -o $@
$(BUILD)/bench_ma8_stats.o: tests/perf/bench_ma8_stats.c tests/perf/bench_ma8_stats.h tests/core/mimir_stats_j002.h src/core/mimir_core.h | $(BUILD)
	$(CC) $(CFLAGS) -O2 -c tests/perf/bench_ma8_stats.c -o $@
$(BUILD)/bench_ma8_wl_statepage.o: tests/perf/bench_ma8_wl_statepage.c tests/perf/bench_ma8_wl_statepage.h tests/perf/bench_ma8_core.h | $(BUILD)
	$(CC) $(CFLAGS) -O2 -c tests/perf/bench_ma8_wl_statepage.c -o $@
$(BUILD)/bench_ma8_wl_statepage_adapter.o: tests/perf/bench_ma8_wl_statepage_adapter.c tests/perf/bench_ma8_core.h | $(BUILD)
	$(CC) $(CFLAGS) -O2 -c tests/perf/bench_ma8_wl_statepage_adapter.c -o $@
$(BUILD)/bench_ma8_wl_kvspill.o: tests/perf/bench_ma8_wl_kvspill.c tests/perf/bench_ma8_core.h | $(BUILD)
	$(CC) $(CFLAGS) -O2 -c tests/perf/bench_ma8_wl_kvspill.c -o $@
$(BUILD)/bench_ma8: $(LIBOBJS) $(MA8OBJS)
	$(CC) $(CFLAGS) $(LIBOBJS) $(MA8OBJS) -o $@ -lm
bench-ma8: $(BUILD)/bench_ma8
	./tests/perf/run_bench_ma8.sh
.PHONY: bench-ma8
test-ma8: $(BUILD)/bench_ma8
	./tests/perf/run_bench_ma8.sh --smoke
.PHONY: test-ma8
# ALLFIX-A2: run_ma8.sh timeout kills the whole bench process group.
test-ma8-timeout:
	./bench/test_run_ma8_timeout.sh
.PHONY: test-ma8-timeout
# ------------------------------------------------------------------
# MA8-W10 (crew MA8, slice MA8-S3): arena-pattern fill-to-cap
# workload + Z-079 budget cap probes (tests/perf/bench_ma8_wl_arena.c;
# slice doc tests/perf/bench_ma8_wl_arena.md). One binary, CLI backend
# select (W7 S1.2: mimir symbols are namespaced, no interposition, so
# both legs live in one process). Bench TU at -O2 (K-002 precedent);
# allocator objects keep shipped CFLAGS via $(LIBOBJS) -- the stats
# and budget surfaces are internal-only and reachable only through
# the objects. Standalone, NOT in `make test`.
# ------------------------------------------------------------------
$(BUILD)/bench_ma8_wl_arena.o: tests/perf/bench_ma8_wl_arena.c tests/core/mimir_stats_j002.h tests/core/mimir_budget_z079.h include/mimir_alloc.h | $(BUILD)
	$(CC) $(CFLAGS) -O2 -c tests/perf/bench_ma8_wl_arena.c -o $@

$(BUILD)/bench_ma8_wl_arena: $(LIBOBJS) $(BUILD)/bench_ma8_wl_arena.o
	$(CC) $(CFLAGS) $(LIBOBJS) $(BUILD)/bench_ma8_wl_arena.o -o $@

bench-ma8-arena: $(BUILD)/bench_ma8_wl_arena
	./$(BUILD)/bench_ma8_wl_arena --out-dir /tmp/ma8_arena_out --allocator-commit $(shell git rev-parse HEAD) --benchmark-commit $(shell git rev-parse HEAD)
.PHONY: bench-ma8-arena

test-ma8-arena: $(BUILD)/bench_ma8_wl_arena
	./$(BUILD)/bench_ma8_wl_arena --smoke --out-dir /tmp/ma8_arena_smoke --allocator-commit $(shell git rev-parse HEAD) --benchmark-commit $(shell git rev-parse HEAD)
.PHONY: test-ma8-arena
# MA7-S1: Mojo bindings module consumer proof - the program
# under bindings/mojo/ (test_bindings.mojo) imports the shipped
# bindings module bindings/mojo/mimir_alloc.mojo and exercises
# the four exported mimir_* symbols THROUGH THE MODULE, with
# build/libmimiralloc.so placed on its link line through mojo
# build -Xlinker flags (F-003 recipe shape). Standalone via
# `make test-bindings`; NOT part of `make test`, whose
# composition is unchanged. Uses $(MOJO) as defined above.
# See bindings/mojo/recorded_run_s1.txt.
$(BUILD)/test_bindings: bindings/mojo/test_bindings.mojo bindings/mojo/mimir_alloc.mojo $(BUILD)/libmimiralloc.so | $(BUILD)
	$(MOJO) build -o $@ bindings/mojo/test_bindings.mojo -I bindings/mojo -Xlinker -L$(BUILD) -Xlinker -lmimiralloc -Xlinker -rpath -Xlinker '$$ORIGIN'

test-bindings: $(BUILD)/test_bindings
	./$(BUILD)/test_bindings

.PHONY: test-bindings
