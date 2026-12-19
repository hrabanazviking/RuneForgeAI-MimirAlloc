# Portability Audit — Platform Layer (MA2 / W2)

- **Scope:** `src/platform/mimir_platform.c` (156 lines) and `src/platform/mimir_platform.h` (104 lines) ONLY, plus read-only cross-checks of how `src/core/mimir_core.c` consumes the exported facts.
- **Base:** remote `main` = `6e327086500ea8aa1cd0850d82373f3cd6ffab7b` (fetched and remote-diffed on Mimir before audit; worktree branched from `origin/main`).
- **Host facts (verified on Mimir, 2026-12-18):** `uname -m` = `aarch64`, `getconf PAGESIZE` = `16384`, `getconf LONG_BIT` = `64`. Target: x86-64 Linux, 4096-byte pages, LP64, little-endian.
- **Method:** full read of both files + targeted greps over `src/`+`include/` for asm/intrinsics, `mmap`/`mprotect`/`madvise`, syscalls, `/proc`/`/sys`, fixed page literals, alignment masks. No builds run (Pi seat, light work only).

## Summary

The platform layer is unusually clean: no assembly, no intrinsics, no raw syscalls, no arch macros, runtime page-size discovery done correctly. **No finding blocks the x86-64 port.** The hazards are contract-level: facts that are true at 16K pages on aarch64 and silently weaker at 4K pages on x86-64.

| Severity | Count |
|---|---|
| HIGH | 1 |
| MEDIUM | 2 |
| LOW | 4 |
| Survives / verified-clean (informational) | 9 |

---

## F-1 — HIGH — One page per span/reserve × 4K pages quadruples mapping count; `vm.max_map_count` ceiling arrives 4× sooner

- **Where:** `src/platform/mimir_platform.c:109-110` (one `mmap` per `mimir_platform_map_acquire` call, length = requested bytes rounded up to whole system pages); contract at `src/platform/mimir_platform.h:63-71`.
- **Assumption:** the platform exports exactly one mapping per acquire and no batching/arena primitive. The core builds on it with exactly one system page per small span (`mimir_core.c:1251`, `map_acquire(page_size, …)`) and exactly one reserve page per large mapping (`mimir_core.c:667`, `usable_offset = page_size`).
- **Why it breaks on x86-64:** page size drops 16384 → 4096. The same live bytes need ~4× as many spans, hence ~4× as many VMAs. Linux `vm.max_map_count` (commonly 65530) is a hard per-process ceiling; a workload comfortably inside it on the Pi can hit it on x86-64 and start receiving `MIMIR_PLATFORM_ERR_MAP` failures that reproduce on no aarch64 test. Failure is graceful (defined error, nothing half-mapped) but it is a real, load-dependent port failure mode.
- **Proposed fix (MA10 decision, not this slice):** prefer a platform acquire that can take a multi-page extent for spans (core-side batching), or document the 4K mapping-count budget in the platform header and add a 4K-page test that drives span count toward the ceiling. At minimum, record `vm.max_map_count` as an admitted-host requirement for x86-64.

## F-2 — MEDIUM — Mapping-base alignment guarantee weakens 16K → 4K; the header does not say so

- **Where:** `src/platform/mimir_platform.h:68` — "*out_base is the mapping base (system-page aligned by the OS)".
- **Assumption:** "system-page aligned" is the whole contract. On the development host that phrase means 16384-byte alignment; on x86-64 it means 4096-byte alignment.
- **Why it matters on x86-64:** any present or future consumer that (even tacitly) relies on the low 14 bits of a mapping base being zero — pointer tagging, aligned span lookup by masking, placing a 16K-aligned structure at base — works on the Pi and corrupts on x86-64. **Verified today:** the core does NOT do this — it queries `mimir_platform_page_size` at every use (`mimir_core.c:663`, `:1237`, `:2298`) and keeps no fixed page mask (grep for `& ~` page masks: none). This is a latent contract hazard, not a live bug.
- **Proposed fix:** amend the header comment to state the guarantee is exactly `page_size` alignment and nothing more, and that consumers must derive masks from `mimir_platform_page_size()` at runtime. One sentence; closes the trap for future slices.

## F-3 — MEDIUM — Page-size admission has no floor, but the core trusts a 4096 floor the platform never promised

- **Where:** `src/platform/mimir_platform.c:38-44` — admission is only: positive, fits `size_t`, power of two. A host reporting 256 or 1024 would be admitted. Contract text at `mimir_platform.h:58-59` says the same.
- **Assumption (in the consumer):** `mimir_core.c:250-255` carries `_Static_assert(sizeof(thrd_t) <= 4096 - 96, …)` justified by "system page (>= 4096 on every admitted host)", and `mimir_core.c:1242-1249` repeats "page >= 4096 on every admitted host" (it does defensively check `page_size <= MIMIR_SPAN_HEADER_SIZE` before use, so that path fails defined rather than corrupting).
- **Why it survives on x86-64 but is still a defect:** every x86-64 Linux kernel uses 4096-byte base pages, so the trusted floor happens to hold on the target. But the guarantee lives in a core comment, not in the platform contract that owns the fact — the layering is inverted (B-006 S9.1: L6 provides, upper layers consume). A future admitted host (or a test double) below 4096 breaks the core's static reasoning while the platform returns OK.
- **Proposed fix:** in `mimir_platform_page_size`, reject values < 4096 with `MIMIR_PLATFORM_ERR_PAGESIZE`, and state the floor in `mimir_platform.h`. The platform is the only layer allowed to know this fact; make it own it.

## F-4 — LOW — Global lock is a default-type pthread mutex: no error-checking, no robustness, no fork handling

- **Where:** `src/platform/mimir_platform.c:140` (`PTHREAD_MUTEX_INITIALIZER`), `:142-156` (lock/unlock wrappers).
- **Assumption:** default (`PTHREAD_MUTEX_NORMAL` on glibc) semantics suffice: recursive lock deadlocks silently, unlock-by-non-owner is undefined, a thread dying while holding it wedges the allocator forever, and a `fork()` in another thread while it is held leaves the child with a permanently locked mutex.
- **Why it survives on x86-64:** glibc mutex semantics, layout and defaults are identical on aarch64 and x86-64; nothing here is arch-specific, and the API layer already disclaims fork-safety (`src/api/mimir_alloc.c:78`). Recorded because an allocator's lock is exactly where a future x86-64 interposition/`LD_PRELOAD` deployment meets fork-heavy workloads first.
- **Proposed fix:** none for the port. If hardening is ever scheduled, `PTHREAD_MUTEX_ERRORCHECK` in a debug flavour only; do not change shipped semantics in the port wave.

## F-5 — LOW — No `mprotect`/`madvise` surface at all: THP and page-policy behaviour will differ on x86-64 (performance only)

- **Where:** absence — `mimir_platform.h:11-24` lists the entire provided surface (page size, map acquire/release, one lock). Grep confirms no `madvise`, `mprotect`, `mlock`, `MAP_HUGETLB`, `MAP_POPULATE` anywhere in the platform layer.
- **Assumption:** anonymous private mappings with default kernel page policy are good enough everywhere.
- **Why it differs on x86-64:** mainstream x86-64 distro kernels commonly ship transparent huge pages in `madvise` (or `always`) mode with 2 MiB promotion; the Pi kernel's THP configuration and base-page geometry (16K) differ. Behaviour, RSS accounting and latency profiles will not match the Pi's recorded numbers. Correctness is unaffected — there is no huge-page *assumption* to break, which is the right posture.
- **Proposed fix:** none for correctness. Re-baseline all performance evidence on x86-64; never carry Pi timings across. Consider a future optional `madvise` hint wrapper only behind measured need.

## F-6 — LOW — `sysconf(_SC_PAGESIZE)` spelling is Linux-fine, not universal POSIX

- **Where:** `src/platform/mimir_platform.c:34`.
- **Assumption:** the host spells the query `_SC_PAGESIZE`. POSIX also admits `_SC_PAGE_SIZE`; glibc (both arches) defines `_SC_PAGESIZE`, and musl does too.
- **Why it survives on x86-64:** target is Linux/glibc-class, where the spelling used is correct. This only bites a hypothetical non-Linux POSIX port, which is out of MA2 scope.
- **Proposed fix:** none now. Note for any future non-Linux platform file: try `_SC_PAGESIZE`, fall back to `_SC_PAGE_SIZE` where defined.

## F-7 — LOW — Signed-`long` page-size path silently depends on LP64

- **Where:** `src/platform/mimir_platform.c:26,34-45` — `long queried`, power-of-two test `(queried & (queried - 1))` on a signed type, and the `(uintmax_t)queried > (uintmax_t)SIZE_MAX` fit check.
- **Assumption:** `long` is 64-bit (LP64). True on aarch64 Linux and x86-64 Linux, so the port is safe; the check sequence is also correctly ordered (positivity at `:35` precedes the bit trick at `:42`, so no signed-UB path exists).
- **Why recorded:** on an LLP64 target (native Windows) `long` is 32-bit and this function would need rework. Out of scope for the x86-64 Linux port; flagged so the fact is written down in the layer that owns it.
- **Proposed fix:** none for this port.

---

## Verified clean — checked and survives on x86-64 (informational)

1. **Page-size acquisition is genuinely runtime** — `mimir_platform.c:34` queries `sysconf` on every call; nothing cached, nothing hardcoded (header `:13-18` states it, code does it). The 16K→4K change is absorbed by design. `getpagesize()` (deprecated, legacy) is not used.
2. **`mmap` form is the portable intersection** — `mimir_platform.c:109-110`: `NULL` hint, `PROT_READ|PROT_WRITE` (no `PROT_EXEC`), `MAP_PRIVATE|MAP_ANONYMOUS`, fd `-1`, offset `0`. No `MAP_FIXED`/`MAP_FIXED_NOREPLACE`, no `MAP_32BIT` (which would cap x86-64 mappings below 4 GiB), no `MAP_HUGETLB`, no alignment argument. Identical semantics on both arches.
3. **`munmap` release form** — `mimir_platform.c:126` releases exactly the acquired base/length pair; the kernel's length round-up behaviour is the same on both arches, and the contract (`mimir_platform.h:83-90`) forbids partial release.
4. **Checked round-up arithmetic is width-clean** — `mimir_platform.c:60-74`: both B-007 A5/A6 pre-checks run before evaluation; correct for any admitted page size on any 64-bit target.
5. **No barriers, fences, cache maintenance, or asm** — grep over `src/`+`include/` for asm/intrinsics in the platform layer: nothing. No `__builtin___clear_cache`, no `dcache`/`icache` work — correct, since the allocator never executes from its mappings (no `PROT_EXEC`, item 2).
6. **No TLS, signals, or syscall numbers in the platform layer** — no `__thread`/`_Thread_local`, no `signal`/`sigaction`/`SIGSEGV` handler, no `syscall()` and no `SYS_*` constants. The lock is a plain pthread mutex in static storage (`mimir_platform.c:140`), statically initialised with no constructor or allocation dependency — identical behaviour on x86-64 glibc.
7. **No `/proc` or `/sys` parsing** — no host fact is scraped from text anywhere in the layer, so no ARM-shaped kernel string can leak in.
8. **Endianness: no exposure** — the platform layer serialises nothing, byte-swaps nothing, and publishes no on-disk/in-band layout; both aarch64 (LE mode as run here) and x86-64 are little-endian regardless.
9. **No pointer tagging or masking** — mapping bases pass through as opaque `void *` (`mimir_platform.c:115`). Nothing assumes aarch64 TBI (top-byte ignore) or strips high bits, so x86-64 canonical-address rules (and 5-level paging / LA57 high addresses) are respected by construction.

## Bottom line for MA10 (integration)

Port the platform layer as-is; schedule F-3's one-line admission floor and F-2's one-sentence header clarification as cheap contract fixes in the integration wave, and treat F-1 (mapping-count budget at 4K) as the item to test, not just note, on the first x86-64 host.
