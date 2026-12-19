# MimirAlloc — Freestanding / Cross / Android Scope Audit (MA2 W12)

Base: remote `main` = `6e327086500ea8aa1cd0850d82373f3cd6ffab7b` (fetch +
remote-diff first; the seat checkout `~/mimiralloc-forge` is dirty against
that main, so every line below was read from `origin/main` via `git show` /
`git grep origin/main`, never from the dirty working tree).
Scope: what of the non-Linux-ARM surface is in, or out of, the x86-64
Linux port's way. Reading only; no source changed, README untouched.

## 1. How the build selects platform behaviour

There is **no platform-selection mechanism in the usual sense**: no
per-arch or per-OS source files, no build-system platform branch, and
no runtime arch/OS detection that changes allocator behaviour. The same
three translation units are compiled for every target —
`src/api/mimir_alloc.c`, `src/core/mimir_core.c`,
`src/platform/mimir_platform.c` (plus opt-in `src/api/mimir_interpose.c`) —
and the target is chosen entirely by **which compiler / sysroot the
caller points at them**, plus a small set of compile-time feature macros
that are orthogonal to architecture. Page size — the one host property
that varies across the named targets (16 KiB Pi, 4 KiB x86-64/Android) —
is **runtime-detected**, not compiled in.

### 1.1 Switch-point inventory — platform / arch / OS relevant

Total preprocessor conditionals in `src/` + `include/` at this base:
**157** (`git grep -c '^\s*#(if|ifdef|ifndef|elif)' origin/main -- src
include`: mimir_core.c 142, mimir_core.h 6, mimir_alloc.h 3,
mimir_platform.c 3, mimir_platform.h 3). Almost all are feature flags
(MIMIR_DEBUG, MIMIR_OOL_META, MIMIR_LOCK_SHARD, MIMIR_ARENA_CCD,
MIMIR_DFREE_*, header guards). Exactly **18 switch points** touch
platform, architecture, OS, libc, or target selection:

| # | Location (file:line at 6e32708) | Kind | What it switches |
|---|---|---|---|
| 1 | `src/core/mimir_core.c:238` | compile-time, arch | `#if defined(__x86_64__) || defined(__i386__)` — rdtsc/LFENCE stamp (`<x86intrin.h>`, `_mm_lfence`, `__rdtsc`) vs portable `clock_gettime(CLOCK_MONOTONIC_RAW)` fallback. **The only arch conditional in all of `src/`+`include/`.** |
| 2 | `src/core/mimir_core.c:236` | compile-time, opt-in | `#ifdef MIMIR_LOCK_HIST` — gates switch point 1; off by default, not set by the Makefile or any script at this base. |
| 3 | `src/platform/mimir_platform.c:12` | compile-time, libc | `#define _POSIX_C_SOURCE 200809L` (unconditional). |
| 4 | `src/platform/mimir_platform.c:15` | compile-time, libc | `#define _DEFAULT_SOURCE 1` — exposes `MAP_ANONYMOUS` under glibc (see tests/platform/NOTES.md item 1). |
| 5 | `src/platform/mimir_platform.c:19` | compile-time, libc | `#define _GNU_SOURCE 1` (unconditional since Z-052) — exposes GNU `mremap` and `sched_getcpu`. This is a Linux/glibc assumption, held inside L6 only. |
| 6 | `src/platform/mimir_platform.c:28` | compile-time, opt-in | `#ifdef MIMIR_ARENA_CCD` — includes `<sched.h>`. |
| 7 | `src/platform/mimir_platform.c:233` | compile-time, opt-in | `#ifdef MIMIR_LOCK_SHARD` — shard-lock block. |
| 8 | `src/platform/mimir_platform.c:312` | compile-time, opt-in | `#ifdef MIMIR_ARENA_CCD` — `mimir_platform_current_cpu()` via `sched_getcpu()` (line 322). |
| 9 | `src/platform/mimir_platform.h:153` | compile-time, opt-in | `#ifdef MIMIR_LOCK_SHARD` — shard declarations. |
| 10 | `src/platform/mimir_platform.h:180` | compile-time, opt-in | `#ifdef MIMIR_ARENA_CCD` — current-CPU declaration. |
| 11 | `src/platform/mimir_platform.c:42` | **runtime detection** | `sysconf(_SC_PAGESIZE)`, queried on **every** call to `mimir_platform_page_size()`, admitted only if positive, fits `size_t`, power of two. No page-size constant exists in the allocator. |
| 12 | `include/mimir_alloc.h:185` and `:466` | compile-time, language | `#ifdef __cplusplus` extern-C guards — the only conditional in the public header; no arch/OS conditional. |
| 13 | `Makefile:42-43` | build selection | `CC = cc`, `CFLAGS = -std=c11 -Wall -Wextra -Werror -pthread -Iinclude -Isrc -O3`. Target selection = overriding `CC` (e.g. the proposed CI job's `make test CC=aarch64-linux-gnu-gcc`, `.github/workflows/cross-x86_64.yml:50`). No arch flags, no `-march` (measured and explicitly NOT adopted, Makefile Z-096 comment). |
| 14 | `Makefile:97-102` | build selection | `ifeq ($(DEBUG),1)` → `-DMIMIR_DEBUG=1`, objects to `build-debug/`. Flavour, not platform. |
| 15 | `scripts/cross/build_x86_64.sh:29,32` | build selection | `CROSS_CC=${CROSS_CC:-x86_64-linux-gnu-gcc}` + sysroot preflight on `/usr/x86_64-linux-gnu`; refuses (exit 3) if absent. Status header: PROPOSED / UNEXECUTED. |
| 16 | `scripts/cross/build_x86_64_freestanding_probe.sh:24-28` | build selection | `clang --target=x86_64-linux-gnu -ffreestanding -nostdinc` + `ld.gold -m elf_x86_64`. Executed on the Pi 2026-11-06 (D-005). |
| 17 | `scripts/android/build_android.sh:33-50` | build selection | `ANDROID_API` (default 24), `ANDROID_NDK_HOME`/`ANDROID_HOME`, `NDK_TOOLCHAIN`/`NDK_HOST_TAG`, driver `aarch64-linux-android${API}-clang`, output `build-android/`. Status header: PROPOSED / UNEXECUTED. |
| 18 | `Makefile` targets `test-d005` / `test-d006` / `test-d007` | build selection | The freestanding probe, the Android toolchain probe, and the Android device test are standalone targets, deliberately NOT part of `make test`. |

Explicit negatives (grep-verified at this base): **zero** occurrences of
`__aarch64__`, `__arm__`, `__ANDROID__`, `__linux__`, `__APPLE__`,
`_WIN32`, any endianness macro, or any inline asm in `src/`+`include/`
outside switch point 1. Atomics are GCC/Clang `__atomic_*` builtins
throughout core and platform (arch-neutral source, both named compilers
implement them). One implicit arch assumption does exist and is worth
naming: `_Alignas(64)` cache-line separation (28 hits in src/include) —
a hardcoded 64-byte line. x86-64 also uses 64-byte lines, so it is in
the port's favour, not its way, but it is an assumption, not a discovery.

## 2. Seam verdict: NATURAL SEAM (for OS), arch barely present at all

**Verdict: natural seam.** The port does not need to cut a new one.

Evidence:

- The platform layer is exactly one file pair —
  `src/platform/mimir_platform.h` / `mimir_platform.c` — and its header
  states the rule it keeps: it is "the published interface of the ONLY
  layer permitted platform-specific code" (mimir_platform.h:4-5), it
  "exposes no platform types: callers see only ISO C types" (h:6-8),
  and `docs/ARCHITECTURE_LAYERS.md` §9 repeats it: "L6 is the ONLY
  layer with platform-specific code."
- Every OS facility the allocator uses lives in that one .c file:
  `mmap`/`munmap` (c:117,134), `mremap` (c:174), `sysconf` (c:42),
  `pthread_mutex_*` (c:190-307), `sched_getcpu` (c:322, opt-in only).
  `git grep` for those names over `src/api`, `src/core`, `include`
  returns only comments — plus one real leak, next bullet.
- The one leak is small and portable: `src/core/mimir_core.c` calls
  `clock_gettime` directly (include at c:170; uses at c:249 — the
  LOCK_HIST fallback — and c:6564, `CLOCK_MONOTONIC`). It bypasses L6
  but is plain POSIX, identical on AArch64 and x86-64 Linux; it is a
  layering untidiness, not a port blocker.
- Architecture is **not smeared across the core**: there is exactly one
  arch conditional in the whole library (switch point 1), it sits
  inside an opt-in diagnostics facility that is off by default, and it
  already carries its own portable fallback. Remove LOCK_HIST and the
  library sources contain no arch-specific code at all.
- The freestanding probe confirms the shape from the other side:
  `tests/cross/probe_freestanding.c` is a standalone 37-line program
  (raw x86-64 `syscall` asm, `_start`, no libc, exit 42) that shares
  **no code** with the allocator. Its own header says it "is NOT the
  allocator" and "proves nothing about running MimirAlloc on x86-64";
  it proved only clang x86-64 codegen + gold link + Box64 execution,
  and isolated the then-missing leg as the x86-64 libc sysroot. On
  purpleraider (a native x86-64 host) even that gap does not exist.
- Cross/Android builds reuse the identical three TUs into separate
  build directories (`build-x86_64/`, `build-android/`, never the
  native `build/`), so a port build cannot contaminate the ARM build.

Caveat that belongs to the Android line, not to x86-64 Linux: L6's
unconditional `_GNU_SOURCE` + `mremap` (switch point 5) is a
glibc/Linux-ism. On x86-64 Linux it is native. For bionic it is the
one place a future Android port would have to negotiate — inside the
same single file, which is precisely what the seam is for.

## 3. Android boundary

**One line: the x86-64 Linux port and the Android path share the same
three source files and public header but no build, no target, and no
evidence — Android here is ARM64/bionic-only, is BLOCKED/OWED and has
never been built or run, so the port must not disturb it only in the
weak sense of keeping the shared sources inside their current
C11 + POSIX surface; there is no Android binary, build tree, or result
in the repo for the port to break.**

Evidence:

- Android is defined ARM64-first everywhere it appears:
  `scripts/android/build_android.sh:50,53` hardcodes the
  `aarch64-linux-android${API}-clang` driver and `abi: arm64-v8a`;
  `docs/SUPPORTED_PLATFORMS.md` grades "Android, ARM64, bionic"
  BLOCKED (reference device Samsung SM-X400, Android 16 / API 36);
  `docs/SUPPORTED_TARGETS.md` §8 states the Z13 x86-64 refresh
  "changes no grade for musl, Android, Termux or proot". No x86-64
  Android (x86_64 ABI) target is named anywhere in the repo.
- No Android-specific code exists to share or to disturb: zero
  `__ANDROID__` / bionic conditionals in `src/`+`include/` (§1). The
  Android build, if an NDK ever lands, compiles the unmodified
  `src/api/mimir_alloc.c`, `src/core/mimir_core.c`,
  `src/platform/mimir_platform.c` (build_android.sh:57-62) into
  `build-android/`.
- The Android test is likewise shared-source, separate-evidence:
  `tests/android/test_d007.c` is "portable C11 + POSIX … against
  include/mimir_alloc.h only", logic-checked natively on the Pi via
  `make test-d007`, and its header + the Makefile both warn that a
  native PASS "is NOT an Android result"; the on-device run is OWED.
- Toolchain probes (`scripts/android/probe_android_toolchain.sh`,
  `make test-d006`) are read-only PRESENT/ABSENT reports; at the last
  banked probe every NDK/SDK/adb component was ABSENT on the Pi.
- Practical rule for the port crew: any x86-64 change that stays
  within ISO C11 + the POSIX calls L6 already makes cannot regress
  Android, because Android's claim on those files is design-analogy
  only (contract U-03 open, per SUPPORTED_TARGETS.md). Any change
  that adds a new OS facility outside L6, or a new glibc-only call
  inside it, spends Android's analogy — flag it, don't land it
  silently.

## 4. Compiler-claim matrix (what the repo claims, not what was measured here)

The repo makes **no minimum/maximum compiler-version claim anywhere**.
Its claim is a language-and-flags claim, plus a set of evidenced
compilers in recorded runs. W7 measures purpleraider's actual
toolchain; this section is the claim it will be measured against.

| Claim / evidence | Source at 6e32708 | Status |
|---|---|---|
| Language: portable C11 core, C ABI; C++17 for the C++ consumption proof | Makefile:2, :43 (`-std=c11`), :443 (`CXXFLAGS = -std=c++17 …`) | Claimed for all targets |
| Flags: `-std=c11 -Wall -Wextra -Werror -pthread -Iinclude -Isrc -O3`; compiler is caller's `cc` unless overridden | Makefile:42-43 | Claimed; no `-march` (rejected on measurement, Z-096) |
| GCC 12.2.0 + Clang 14.0.6, Debian 12, glibc 2.36, AArch64 Pi | SUPPORTED_TARGETS.md §5.1/§5.2, recorded_run_m006.txt | VERIFIED-RUN (native suite) |
| Clang 14 `--target=x86_64-linux-gnu` + ld.gold, freestanding only | scripts/cross/build_x86_64_freestanding_probe.sh; PHASE_4_CROSS_COMPILATION_AND_CI.md | Executed (probe only, emulated run) |
| `gcc-x86-64-linux-gnu` (Debian bookworm) + qemu-user/Box64 for the hosted x86-64 suite | scripts/cross/build_x86_64.sh header; SUPPORTED_TARGETS.md x86-64 row | PROPOSED / UNEXECUTED on the Pi |
| GCC 15.3.0, Ubuntu 26.10, glibc 2.44, x86-64, 4 KiB pages (purpleraider / Z13) | SUPPORTED_PLATFORMS.md Z13 addendum; SUPPORTED_TARGETS.md §8 (4988 checks / 0 failed / 77 skips, sanitizers clean, reproducible on that host) | **VERIFIED-RUN, scoped to that one host and tree** |
| Android NDK clang, `aarch64-linux-android24`+ (API default 24) | scripts/android/build_android.sh:33,50 | PROPOSED / UNEXECUTED; NDK version never named |
| Termux Clang 21.1.8, default target `aarch64-unknown-linux-android24` | SUPPORTED_TARGETS.md §4/§5 (field notes) | Environment fact only; MimirAlloc never compiled there |
| Warning-gate sweep: six extra warning flags, "gcc 12.2 supports all six for C11" | docs/PHASE_13_WARNING_GATES_M003.md:93-94 | Evidenced on the Pi compiler only |
| Proposed CI: ubuntu-24.04 hosted gcc/clang, manual `workflow_dispatch` only | .github/workflows/cross-x86_64.yml | UNEXECUTED proposal |

**Does an x86-64 gcc/clang on purpleraider fall inside the claimed
matrix? Yes — doubly.** (a) By the claim as written: the claim is
"any C11 compiler that accepts the shipped flag set, invoked as
`$(CC)`"; it names no version floor or ceiling, so no purpleraider
gcc/clang can fall outside it on version grounds. (b) By evidence:
the Z13 addendum already records GCC 15.3.0 on purpleraider itself as
VERIFIED-RUN for the full gate — so for that specific compiler the
question is not prospective at all at this base; what remains OWED
(general x86-64 row, SUPPORTED_PLATFORMS.md) is every *other* x86-64
host/kernel/glibc combination, and clang-on-purpleraider specifically
(no clang x86-64 hosted run is recorded; clang's only x86-64 evidence
is the freestanding probe on the Pi).

## 5. Bottom line for the port

- In the way: nothing structural. One L6 file pair to re-verify, one
  opt-in rdtsc conditional that already has a fallback, runtime page
  size that already handles 4 KiB, a separate cross build script
  whose preflight (cross compiler + sysroot) is moot on a native
  x86-64 host.
- Out of scope / do not touch: the Android script, test, and grades;
  the freestanding probe (a toolchain proof, not allocator code);
  the proposed CI workflow (manual-only, unexecuted).
- Watch items: `_Alignas(64)` as an assumed cache line (fine on
  x86-64, still an assumption); `clock_gettime` called from the core
  outside L6 (fine on Linux, a seam leak in principle); any new
  glibc-only facility would spend the Android analogy (§3).
