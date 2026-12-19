# MA2 W4 — Portability Audit: Build System (x86-64 port)

- **Slice:** MA2 (MimirAlloc x86-64 port), worker W4 — build system only.
- **Base:** remote `main` = `6e327086500ea8aa1cd0850d82373f3cd6ffab7b` (fetched and remote-diffed before work; `git ls-remote origin main` matches).
- **Seat / method:** Mimir (purpleviking1, aarch64). Read-only inspection of the tree at that base plus `make -n` dry runs only — no heavy build was run on the Pi, per orders. A native x86-64 execution proof is MA3's job; nothing below claims one.
- **Files in scope:** top-level `Makefile` (2,671 lines), `docs/REPRODUCIBLE_BUILD.md` (119 lines), and every build script in tree: `scripts/cross/build_x86_64.sh`, `scripts/cross/build_x86_64_freestanding_probe.sh`, `scripts/cross/probe_toolchains.sh`, `scripts/android/build_android.sh`, `scripts/android/probe_android_toolchain.sh`, `scripts/z13/run_gate.sh`, `scripts/z13/host_truth.sh`, `scripts/z13/run_measured.sh`, `scripts/failure_capture.py`. There are **no** `*.mk`, `*.cmake`, or `CMakeLists.txt` files in the tree (find-verified) — the Makefile and these scripts are the whole build system.
- **Verdict in one line:** the shipped Makefile recipes are genuinely arch-neutral C11 and a native x86-64 `make` attempt is structurally sound — but the *only documented x86-64 build road* (the cross script) produces a different, weaker artifact than the native build, the reproducible-build contract is Pi-only and actively misleading on x86-64, and `make clean` + timestamp-only rebuilds can silently mix foreign-arch objects.

## Findings by severity

Counts: **HIGH 3 · MEDIUM 5 · LOW 5** (13 findings), plus a verified-clean list (§3).

### HIGH

#### H1 — The only x86-64 build road builds a different allocator than `make` does, and refuses a native x86-64 host
- **Where:** `scripts/cross/build_x86_64.sh:49` (CFLAGS), `:54` and `:64` (suite list), `:29-44` (preflight/runner gate).
- **Assumption:** x86-64 is only ever reached *from* the ARM64 Pi, via a Debian cross compiler and an emulator runner.
- **Evidence:** the script's `CFLAGS="-std=c11 -Wall -Wextra -Werror -pthread -Iinclude -Isrc"` carries **no optimisation flag at all** (so `-O0`), while the shipped native set is `-O3` (`Makefile:43`). Its suite list is 7 binaries — `test_d004` (the concurrency leg of `make test`, `Makefile:169-177`) is omitted. It builds no library at all: no `lib`, `static-lib`, `lib-versioned`, or `lib-interpose` equivalent. And its preflight *requires* `x86_64-linux-gnu-gcc` plus `/usr/x86_64-linux-gnu` (`:31-32`) and a `qemu-x86_64`/`box64` runner (`:39-44`), exiting 3 otherwise — on a native x86-64 machine, where plain `cc` and direct execution are the correct road, this script is unusable.
- **x86-64 verdict:** FAIL — silent contract divergence. An x86-64 artifact produced by the documented road is an `-O0`, library-less, concurrency-untested build; nothing in its output says so.
- **Proposed fix:** make the script source its flags from the Makefile set (single source of truth, incl. `-O3`), add `test_d004` to both loops, add library targets or state plainly it is a suite-only probe, and add a native short-circuit: if `uname -m` is `x86_64`, direct the builder to plain `make` (see §4) instead of demanding a cross toolchain and an emulator.

#### H2 — Reproducible-build contract is Pi-only; on x86-64 its own verification step guarantees a false failure, and the doc is stale against the x86-64 runner
- **Where:** `docs/REPRODUCIBLE_BUILD.md:15-19` (claim scope), `:27-28` (pinned device/compiler: "Raspberry Pi Mimir (purpleviking1), aarch64, Debian 12", gcc 12.2.0), `:35` (SOURCE_DATE_EPOCH = 1794084216), and the closing durability text directing comparison against committed `release/SHA256SUMS` (which are aarch64 hashes).
- **Assumption:** reproducibility is only ever claimed or checked on the Pi.
- **Evidence:** the doc is honest that "no cross-machine claim is made" — but it never tells an x86-64 builder what *to* expect, while its durability mechanism ("comparing against release/SHA256SUMS") will mismatch on every artifact on x86-64. Worse, the tree already contains the x86-64 restatement: `tests/abi/run_z105.sh` (header + S6/S7) ran the same proof on purpleraider (x86-64), with a *different* SOURCE_DATE_EPOCH (1794577930) and an EXPECTED-DIFFER verdict against the Pi hashes. The doc was never updated to point at it, so the two sources disagree about what the procedure even is.
- **x86-64 verdict:** FAIL (documentation bug, real) — a porter following the doc exactly gets four hash mismatches and no in-doc explanation; a porter following Z-105 gets a different epoch than the doc pins.
- **Proposed fix:** add an x86-64 section to `docs/REPRODUCIBLE_BUILD.md`: same-host-only claim restated for x86-64, pointer to `tests/abi/run_z105.sh` as the x86-64 procedure, one canonical SOURCE_DATE_EPOCH rule (committer time of the tree state being built), and an explicit "committed SHA256SUMS are aarch64; differing hashes on x86-64 are expected, not a defect" line. MA10 to reconcile doc vs Z-105.

#### H3 — `make clean` cleans one directory only, and objects carry no arch/compiler stamp: stale foreign-arch objects are silently reused
- **Where:** `Makefile:182-183` (`clean: rm -rf $(BUILD)` — the only `rm -rf` recipe in the Makefile), flavour dirs at `Makefile:98` (`build-debug`), `Makefile:1632` (`build-hardened`), `scripts/cross/build_x86_64.sh:47` (`build-x86_64`), `scripts/android/build_android.sh:54` (`build-android`).
- **Assumption:** one builder, one arch, one compiler, forever; timestamps are a sufficient rebuild trigger.
- **Evidence:** plain `make clean` leaves `build-debug/` and `build-hardened/` untouched (verified in the banked tree: all three dirs coexist on the Pi). No object rule depends on `$(CC)`/`$(CFLAGS)` or any arch stamp file, so `make CC=x86_64-linux-gnu-gcc test` followed by `make test` (or any flag/arch switch) reuses whichever objects are newest-timestamped, regardless of the arch they were compiled for — the failure, when it comes, is a linker/exec-format error far from its cause, and a same-arch flag switch reuses silently with no error at all.
- **x86-64 verdict:** FAIL — this is exactly the accident a port invites: the first thing a porter does is try compilers and flags in one tree.
- **Proposed fix:** extend `clean` to remove `build`, `build-debug`, and `build-hardened` unconditionally (the cross/android scripts already `rm -rf` their own dirs), and add a build-stamp: write `$(CC) $(CFLAGS) $(shell $(CC) -dumpmachine)` to `$(BUILD)/.build-stamp` and make LIBOBJS depend on it (rebuild-all on stamp change). Minimal version if MA10 prefers: document "always `make clean` after changing CC/CFLAGS/arch" in the doc — but the stamp is the real fix.

### MEDIUM

#### M1 — Toolchain selection is hard-assigned and there is no arch detection anywhere in the Makefile
- **Where:** `Makefile:42` (`CC = cc`), `Makefile:442` (`CXX = c++`) — hard `=`, not `?=`/`:=` from environment; contrast `Makefile:538` (`MOJO ?= mojo`). Verified by dry run: `CC=clang make -n` still prints `cc …` — the environment is ignored; only a command-line `make CC=…` overrides. A full grep finds no `uname`, `-dumpmachine`, `CROSS_COMPILE`, `TARGET_ARCH`, or triplet logic anywhere in the Makefile.
- **Assumption:** the host `cc` is always the intended native compiler.
- **x86-64 verdict:** WORKS-BY-ACCIDENT on a native x86-64 host (which is why §4 is viable), but the build has no way to *say* what it built for, and no guard if `cc` is a cross compiler or a different arch's clang. Combined with H3, a wrong-`cc` build is indistinguishable from a right one until it runs.
- **Proposed fix:** `CC ?= cc` / `CXX ?= c++` for consistency with `MOJO`, and echo `$(CC) -dumpmachine` + `uname -m` in a `print-version`-style info line so every recorded run names its target triplet. No arch *branching* is needed — the recipes are portable (see §3).

#### M2 — `make test-d005` is an ARM-host cross probe with no arch guard; on native x86-64 it is meaningless and can fail on a missing `ld.gold`
- **Where:** `Makefile:199-208` (target + comment), `scripts/cross/build_x86_64_freestanding_probe.sh:24` (`clang --target=x86_64-linux-gnu … -ffreestanding -nostdinc`), `:28` (`ld.gold -m elf_x86_64`), `:31+` (run via binfmt direct exec, then explicit `box64`).
- **Assumption:** the host is ARM64, x86-64 is foreign, gold and Box64/binfmt are the run road. The Makefile comment itself says the probe "proves nothing about running the allocator itself on x86-64".
- **x86-64 verdict:** MISLEADING / FRAGILE — on a native x86-64 host the target cross-compiles a freestanding toy for the machine it is already running on, links it with `ld.gold` (deprecated; absent from many current x86-64 distros, where GNU ld or lld is the only linker), and then "emulates" it with box64 if present. A failure here says nothing about the port; a pass proves nothing either.
- **Proposed fix:** guard the target: on `x86_64` hosts print "native host — freestanding cross probe not applicable, see `make test`" and exit 0 (the D-006 probe shape already used elsewhere in this tree); on ARM hosts, fall back `ld.gold` → `ld -m elf_x86_64` when gold is absent.

#### M3 — Hardened flavour's flag set was probed on aarch64 only; the x86-64 hardening contract silently differs
- **Where:** `Makefile:1622-1634` (comment: "Flags probed on this Pi's toolchain (gcc 12.2 / glibc 2.36)"; `HCFLAGS = $(CFLAGS) -O2 -D_FORTIFY_SOURCE=3 -fstack-protector-strong -fstack-clash-protection -Wformat -Wformat-security -Werror=format-security`, `HARDLINK = -Wl,-z,relro,-z,now,-z,noexecstack`).
- **Assumption:** one flag set, probed once on ARM, is "the hardened build" on every arch.
- **x86-64 verdict:** DIVERGENT-BY-OMISSION — every listed flag *works* on x86-64 gcc (verified by inspection; `-fstack-clash-protection` is supported on both), so the target will build and pass — but the set contains no x86-64 control-flow hardening (`-fcf-protection`, CET) because that flag does not exist on aarch64, and `_FORTIFY_SOURCE=3`'s glibc-version precondition is nowhere checked. An x86-64 "hardened" artifact is therefore hardened to the *ARM* baseline, silently.
- **Proposed fix:** add an arch-conditional in the Makefile (`ifeq` on `$(shell $(CC) -dumpmachine)` or `uname -m`): on x86-64 append `-fcf-protection=full` (gcc/clang both accept it there) — or, if MA10 prefers one contract, state in `docs/PHASE_10_HARDENED_BUILD.md` that the hardened set is deliberately the aarch64-probed baseline on all archs. Either is defensible; silence is not.

#### M4 — Archive and link determinism are distro defaults, not Makefile guarantees
- **Where:** `Makefile:321-322` (`ar rcs $@ $(LIBOBJS)` — no deterministic-mode `D` flag, no `ARFLAGS`, no `ZERO_AR_DATE`); no `--build-id` setting and no `SOURCE_DATE_EPOCH` handling anywhere in the Makefile (the epoch exists only as a doc instruction for the tarball step, `docs/REPRODUCIBLE_BUILD.md:35`).
- **Assumption:** GNU ar's deterministic mode and the linker's build-id behaviour on Debian/aarch64 are universal.
- **x86-64 verdict:** AT-RISK — on Debian x86-64 the defaults happen to match (Z-105 proved same-host reproducibility there), but the *Makefile* guarantees nothing: a toolchain whose `ar` defaults to non-deterministic mode embeds timestamps/uid/gid into `libmimiralloc.a`, and the reproducible claim (H2) breaks with no build error. This is precisely a "silently different artifact contract".
- **Proposed fix:** `ar rcsD` (or set `ARFLAGS = rcsD`) and add `-Wl,--build-id=sha1` explicitly or document build-id as content-hash-determined; move the SOURCE_DATE_EPOCH rule from prose into a Makefile variable with the doc referencing it.

#### M5 — No artifact-architecture verification exists in any Makefile rule; test rules exec binaries blind
- **Where:** passim — e.g. `Makefile:169-177` (`test` execs `./$(BUILD)/…` directly), `:302-303`, `:2365-2370` (incl. the `LD_PRELOAD` leg), and every library rule (`:291-292`, `:1853-1854`, `:2333-2334`). Contrast `scripts/cross/build_x86_64.sh:58`, which *does* check `file "$B/$n" | grep -q x86-64`.
- **Assumption:** whatever is in `build/` is for this machine.
- **x86-64 verdict:** GAP — the cross script's one good guard never made it into the Makefile. After any cross experiment in the main tree (H3's scenario), `make test` fails with bare `Exec format error` per binary, and `make lib` can hand a consumer a wrong-arch `.so` whose failure surfaces in *their* link, not this build. On a clean native build this never fires — it is a porting-accident guard, and porting is the current campaign.
- **Proposed fix:** a cheap `check-arch` prerequisite for `test`/`lib`/`lib-versioned`/`lib-interpose`: `readelf -h` machine field vs `uname -m` (aarch64↔AArch64, x86_64↔X86-64), failing with a sentence naming both. Five lines of make, borrowed pattern already in-tree.

### LOW

#### L1 — `install` hardcodes `$(PREFIX)/lib`; no multiarch/libdir notion
- **Where:** `Makefile:1849-1851` (`PREFIX ?= /usr/local`, `LIBDIR = $(PREFIX)/lib`), `:1870-1872` (`ldconfig … || true`).
- **Verdict:** WORKS on both archs for `/usr/local`; on a distro-packaged x86-64 install it ignores the `lib/x86_64-linux-gnu` multiarch dir and `lib64` conventions, and a failed `ldconfig` is silently swallowed. Fix: `LIBDIR ?= $(PREFIX)/lib` so packagers can override — one character of intent (`=` → `?=`).

#### L2 — Android build script hardcodes the x86_64 NDK host tag and repeats H1's flag drift
- **Where:** `scripts/android/build_android.sh:45` (`TOOLCHAIN="$NDK/toolchains/llvm/prebuilt/linux-x86_64"`), `:56` (CFLAGS with no `-O`, same drift as H1).
- **Verdict:** OUT-OF-NATIVE-SCOPE but noted: the hardcode is mitigated in-file (`NDK_TOOLCHAIN` override, `:49`; comment `:46-48`), and the target is aarch64-android regardless of host — on an x86-64 host the tag is actually correct. Severity low; fix alongside H1 by sourcing flags once.

#### L3 — Failure-capture manifests are host-bound (arch + page size) with an `arm64-linux` default
- **Where:** `scripts/failure_capture.py:345` (`env_class … or "arm64-linux"`), `:418-419` (verify checks `uname.machine` and `page_size_bytes` equality against the *current* host).
- **Verdict:** BY-DESIGN but undocumented for porters: an ARM64-recorded manifest can never verify on x86-64. MA3 must re-record failure cases natively, not replay Pi manifests. One doc line in the failure-capture README/recorded-run header suffices.

#### L4 — Page size: the Makefile is clean, but the recorded gate baselines are 16 KiB-page numbers — UNVERIFIED risk for MA3
- **Where:** host fact — this Pi reports `getconf PAGESIZE` = **16384** (also the SUPPORTED_TARGETS headline: "Raspberry Pi 5, 16 KiB pages"); x86-64 native is 4096. The Makefile itself bakes in **no** page size (runtime `mimir_platform_page_size`, `--wrap`-injected in tests, e.g. `Makefile:1205`) — that part is a PASS. The risk is downstream of the build: `scripts/z13/run_gate.sh` baselines (77 by-design skips; low-water 4500 checks) and `tests/abi/run_z104.sh`'s exact `4988/0/77` expectation were recorded on the 16 KiB-page ARM64 host.
- **Verdict:** UNVERIFIED — this audit did not (and per orders could not) run the suite on x86-64, so no count divergence is asserted. Flagged plainly so MA3 re-baselines counts on x86-64 *before* treating any count mismatch as a code regression.

#### L5 — Stale LTO comments in the Z-064/Z-065 rules misdescribe the shipped build
- **Where:** `Makefile:1924-1931` and `:1950+` ("the production -flto build inlines…", "same -O2") vs the Z-096 block at `Makefile:66-87` which *removed* `-flto` and shipped `-O3`. The `-fno-lto` leaf rules themselves (`:1933`, `:1962`) are harmless no-ops on both archs today.
- **Verdict:** DOC-ONLY — no functional divergence, but a porter reasoning from these comments will misjudge why `--wrap` interposition works. Fix: refresh the two comment blocks to the post-Z-096 flag set.

## 3. Verified clean (checked, no finding)

- **Shipped compiler flags** (`Makefile:43`): `-std=c11 -Wall -Wextra -Werror -pthread -Iinclude -Isrc -O3` — no `-march`, `-mcpu`, `-mtune`, `-mabi`, no ARM-only warning or codegen flag anywhere in any recipe. `-march=native` appears only in comments recording that it was measured and **not adopted** (`Makefile:59`, `:78-79`) — note the measurement itself was aarch64-only, so "-march=native on x86-64" remains unmeasured, not disproven; the *decision* is portable.
- **Linker contract:** `--version-script` on every shared-library rule (`Makefile:292`, `:1484`, `:1663`, `:1854`, `:2334`), `-soname` on the versioned library (`:1854`), `-Wl,--wrap=…` fault-injection legs (`:1205` and siblings), `-z relro,now,noexecstack` in the hardened link (`:1634`), `-fPIC`/`-fvisibility` PIC rules, and `$ORIGIN` rpaths (`:300` and siblings) are all GNU-ELF mechanisms that behave identically on x86-64 Linux with gcc/binutils. No emulation (`-m elf_…`) or ABI flag is passed in the Makefile itself — the only `-m elf_x86_64` in tree is the freestanding probe script (M2).
- **No hardcoded toolchain paths or triplets in the Makefile** (grep-verified): the only triplet/path hardcodes in tree are in the cross/android scripts, where a triplet is the subject (H1, L2, and `scripts/cross/probe_toolchains.sh`, which is a read-only PRESENT/ABSENT probe and is arch-honest).
- **No endianness or page-size probe is baked into any build rule** (grep-verified): both are runtime concerns of the platform layer; x86-64 and aarch64 Linux are both little-endian, and page size is queried at runtime (see L4 for the one place page size leaks — recorded baselines, not the build).
- **Dry-run attempt:** `make -n test`, `make -n lib-versioned static-lib lib lib-interpose lib-hardened lib-debug` all expand cleanly from this tree with the plain recipes above — the build *attempts* cleanly for a foreign arch in the sense that nothing in the recipe graph is ARM-specific; the same command lines are valid x86-64 gcc invocations verbatim. (Expansion verified on the Pi; native execution is MA3's proof, not claimed here.)

## 4. x86-64 target sequence

### 4a. MA2 port build — native x86-64 host, in order

Run on the x86-64 machine, in a fresh worktree from `origin/main`. Do **not** use `scripts/cross/build_x86_64.sh` (H1) and do **not** run `make test-d005` (M2) on the native host.

1. `make clean` — plus, per H3, `rm -rf build-debug build-hardened` by hand until `clean` is fixed.
2. `make test` — builds LIBOBJS + the 8 gate binaries and runs them (contract `test_smoke`/`test_c007`, core `test_core`/`test_b007`/`test_c005`/`test_c006`/`test_c008`, concurrency `test_d004`). First proof the port compiles and the gate composition runs.
3. `make lib` — unversioned `build/libmimiralloc.so` (version script, exactly the public exports).
4. `make static-lib` — `build/libmimiralloc.a` (see M4).
5. `make lib-versioned` — `build/libmimiralloc.so.0.1.0` + SONAME symlink `libmimiralloc.so.0`.
6. `make lib-interpose` — `build/libmimiralloc_interpose.so` (20-export variant).
7. `make lib-hardened` — hardened flavour in `build-hardened/` (see M3).
8. `make lib-debug` — debug flavour in `build-debug/`.
9. `make print-version` — sanity: prints the `VERSION` file value (0.1.0 at this base).
10. Optional staging only: `make install DESTDIR=<staging>` (see L1) — never a system install as part of the port proof.

### 4b. MA3 proof battery — native x86-64 host, in order

1. `scripts/z13/run_gate.sh` — the standing gate: its own `make clean` + `make test`, counts parsed (re-baseline per L4 before grading count deltas).
2. `make test-d003` — page-size portability proof; the single most arch-relevant standalone (16 KiB → 4 KiB host change).
3. `make test-d008` — libc/alignment compatibility probe.
4. ABI consumers, in Makefile order: `make test-e002 test-e003 test-e004 test-e005 test-e005-dyn test-e006 test-e007 test-e008`.
5. Debug flavour: `make DEBUG=1 test-debug` and `make test-j005` (with `make lib-debug` from 4a).
6. Hardened flavour: `make test-j008` (with `make lib-hardened` from 4a).
7. Interpose/preload family: `make test-z082 test-z083 test-z086 test-z087 test-z088 test-z089` (the `LD_PRELOAD` legs live here).
8. Wrap/fault-injection legs: `make test-i004 test-j002 test-j003 test-j007 test-z064 test-z065`.
9. Fuzz: `make test-fuzz-m004` and `make test-fuzz-z109`.
10. `make test-z104` — sanitizer + warning matrix (ASan/UBSan legs; its recorded exact counts are ARM-era — grade per L4).
11. `make test-z105` — on-host release engineering / two-clean-build reproducibility (the x86-64 restatement of the H2 contract).
12. `docs/REPRODUCIBLE_BUILD.md` steps 1–7 by hand, x86-64-adapted per H2's fix — until the fix lands, record hashes as *this-host* values and do not grade against `release/SHA256SUMS`.

Excluded from the battery on purpose: `make test-d005` (M2, ARM-host cross probe), `make test-d006` (Android toolchain probe), the Mojo targets `test-f003`/`test-f004-mojo`/`test-f005`/`test-f006`/`test-f007` (host-toolchain dependent, not arch evidence), and all `bench-*` targets (performance, not proof).

---
*W4, crew MA2. One file delivered; no source, Makefile, README, or doc was modified by this audit. Integration is MA10's.*
