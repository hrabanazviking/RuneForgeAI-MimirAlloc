# PORT_AUDIT_CORE.md — MimirAlloc x86-64 Portability Audit: CORE

- Crew/slice: MA2 / W1 — portability audit of the allocator core.
- Files in scope (ONLY): `src/core/mimir_core.c` (8,552 lines),
  `src/core/mimir_core.h` (857 lines).
- Base audited: remote `main` =
  `6e327086500ea8aa1cd0850d82373f3cd6ffab7b` (worktree created from
  this commit after `git fetch` + remote-diff; the Mimir main
  checkout is ahead locally and was NOT trusted).
- Method: full read of `mimir_core.h`; targeted greps + section
  reads of `mimir_core.c` (page/shift constants, atomics, hashes,
  alignment, struct layout, size-class table). No builds run
  (Mimir is a Pi; light greps only, per brief).
- Direction of port: developed/tested on ARM64 (weak memory
  model, Linux page size commonly 16K on Pi-class kernels) to
  x86-64 (TSO, 4K pages, LP64, little-endian). Findings are
  judged for x86-64 survival; where x86-64 *masks* an ARM64
  hazard instead of fixing it, that is stated.

Severity key: HIGH = correctness argument is arch-dependent and
can silently change meaning; MEDIUM = functional on x86-64 but
materially degraded or mis-calibrated; LOW = survives, fragile
or stale assumption; INFO = audited and survives cleanly
(positive evidence).

---

## HIGH

### F-01 — TLS owner-table publication protocol: correctness argument is memory-model dependent (POTENTIAL BUG)
- Where: `src/core/mimir_core.c:4496-4542` (`tls_owner_set`),
  readers at `:4556-4564`, `:4581-4588`, `:4614-4645`
  (`tls_owner_get` and friends).
- Assumption: a record is published by CAS-ing `key`
  (`__ATOMIC_ACQ_REL`, :4532-4536) and THEN storing `span` with
  `__ATOMIC_RELAXED` (:4538) and `owner` with
  `__ATOMIC_RELEASE` (:4540). Readers load `key` with
  `__ATOMIC_ACQUIRE` (:4498) and then load `span`/`owner` with
  `__ATOMIC_RELAXED` (:4562, :4564). The header comment
  (:4436-4450) argues safety from "the allocating thread writes
  it before the block can be handed on", i.e. from a
  happens-before chain through the block handoff, NOT from the
  atomics themselves: the key becomes visible before the
  span/owner pair is stored, and no acquire load of `owner`
  pairs with the release store on every reader path.
- Why it matters on x86-64: it SURVIVES — and that is the
  danger. x86 TSO retires stores in order and does not reorder
  loads with loads, so the window in which a reader sees the
  key but a stale/zero span or owner is practically invisible
  on x86-64. On the ARM64 origin host the same window is real.
  An x86-64 test campaign will certify this protocol green
  without proving it; the port must not be read as validation.
- Severity: HIGH (latent cross-arch race; flagged as a
  POTENTIAL BUG under the bug law — the ordering as written
  does not by itself guarantee pair visibility on a weak
  memory model).
- Proposed fix (for MA10 / core owner, not this audit slice):
  store `span` and `owner` BEFORE publishing `key` (claim the
  slot with a separate occupied/tombstone state, fill the
  pair, then release-store the key last), and make the
  reader's `owner` load `__ATOMIC_ACQUIRE` where it gates use
  of `span`. Add a weak-model stress note to the slice doc.

## MEDIUM

### F-02 — Hardcoded page shift `>> 12` in both span-hash functions
- Where: `src/core/mimir_core.c:2308` (`ool_hash`,
  MIMIR_OOL_META trial) and `src/core/mimir_core.c:2887`
  (`arena_hash`, MIMIR_ARENA_CCD prototype).
- Assumption: `((uintptr_t)span >> 12) & (SLOTS - 1)` encodes
  "one span = one 4096-byte page" as a literal shift. These
  are the ONLY two `>> 12` sites in the core (grep-verified);
  every allocation path proper discovers the page size at
  runtime (see F-10).
- Why it survives/degrades on x86-64: x86-64 Linux pages are
  4K, so the shift is exactly right there — the hazard runs
  the other way: on a 16K-page ARM64 host the low hash bits
  discard 2 bits of span-address entropy, clustering spans
  into 1/4 of the table and lengthening the linear probes
  (512 and 65,536 slots). Hash-only: no correctness break on
  either arch, but table performance is silently calibrated
  to 4K pages, and a future editor copying the idiom into a
  non-hash context would create a real bug.
- Severity: MEDIUM (performance mis-calibration + hazardous
  idiom), both sites behind non-default build flags today.
- Proposed fix: hash on the runtime span page size —
  `>> mimir_span_page_shift()` derived from the cached
  `mimir_span_page_size` (:2489), or a pointer-hash
  (Fibonacci) like `tls_owner_index` (:4469-4475) already
  uses, which is page-size independent.

### F-03 — Small-object economics are silently calibrated to the origin host's page size
- Where: `src/core/mimir_core.c:1799-1827` (20 classes,
  16..1024 B), `:2241-2251` (`span_capacity`), `:2473-2477`,
  `:2694-2773` (span = exactly one system page).
- Assumption: a span is exactly one runtime page and capacity
  is derived from `usable_size` at runtime — mechanically
  portable. But every capacity/economics number in the design
  comments (e.g. retention worst case "20 classes x 2 spans x
  one system page", :1784; arena ceiling arithmetic at
  :2874-2880, which works out to the 4K-page figure) changes
  4x between a 16K-page ARM64 host and 4K x86-64: the 1024 B
  class holds 15 objects per span at 16K but only 3 at 4K;
  the 16 B class holds 1018 vs 250.
- Why it matters on x86-64: CORRECT but re-tuned by the
  platform without any code noticing — 4x more spans, 4x more
  map/release syscalls, different retention/fragmentation
  behaviour. Any test or doc asserting per-span capacities or
  retained-byte totals from the ARM64 host will mismatch on
  x86-64 for page-size reasons alone.
- Severity: MEDIUM (behavioural/economic shift, not a break).
- Proposed fix: no code change required for correctness;
  record expected capacities parametrically (in pages) in
  the tuning doc, and make capacity-sensitive tests compute
  expectations from `mimir_platform_page_size`.

## LOW

### F-04 — Literal 4096 as the minimum-page bound for the reserve-page owner record
- Where: `src/core/mimir_core.c:432-433`:
  `_Static_assert(sizeof(thrd_t) <= 4096 - 96, ...)` with the
  comment ">= 4096 on every admitted host" (:427).
- Assumption: 4096 is a floor for the system page size,
  written as a literal rather than derived.
- On x86-64: page size is exactly 4096 and `thrd_t` is 8
  bytes under glibc LP64, so the assert passes with the
  tightest possible margin class. Survives; the literal is a
  landmine only for a hypothetical sub-4K-page host (none
  admitted).
- Severity: LOW. Proposed fix: comment-only — state that
  4096 is the admitted-host floor by policy, or compute the
  bound from the platform layer's minimum.

### F-05 — `tls_self_bits` copies a fixed 8 bytes out of `thrd_t`
- Where: `src/core/mimir_core.c:4461-4467`:
  `memcpy(&bits, &self, sizeof bits)` with `bits` a
  `uint64_t`.
- Assumption: `sizeof(thrd_t) == 8`. True for glibc and musl
  on BOTH aarch64 and x86-64 (pthread_t is a pointer-width
  integer), so owner identity survives the port intact. If a
  libc ever made `thrd_t` smaller, this would read past the
  object into stack bytes (nondeterministic owner bits); if
  larger, owner identity would silently truncate and two
  threads could alias.
- Severity: LOW (latent, not triggered on x86-64 glibc/musl).
- Proposed fix: `_Static_assert(sizeof(thrd_t) <=
  sizeof(uint64_t))` plus zero-initialise `bits` before the
  copy.

### F-06 — 64-byte cache-line discipline assumed, asserted exactly
- Where: `src/core/mimir_core.c:548-553, 602` (stats counters,
  `_Alignas(64)`), `:2220-2221` (audit counters),
  `:4451-4458` (`tls_owner_entry` is static-asserted to be
  EXACTLY 64 bytes: 24 B fields + 40 B pad).
- Assumption: cache line = 64 B (the "Z-016 rule").
- On x86-64: correct — 64 B lines are universal on x86-64,
  so the false-sharing protection works as designed. (The
  inverse port would bite: several ARM cores use 128 B
  lines, where 64 B packing under-protects.) No x86-64
  hazard; recorded so the constant is a named assumption,
  not folklore.
- Severity: LOW / survives. Proposed fix: none for x86-64;
  optionally name it `MIMIR_CACHELINE 64` in one place.

### F-07 — "16 on this host" fundamental-alignment comment vs dynamic code
- Where: `src/core/mimir_core.c:7295` comment ("alignment <=
  _Alignof(max_align_t) (16 on this host)") vs the actual
  test at `:7361`, which uses `_Alignof(max_align_t)`
  dynamically.
- On x86-64: glibc `_Alignof(max_align_t)` is 16, same as
  aarch64 glibc — the code is right and the comment happens
  to stay true. The underlying guarantee (small objects at
  multiples of 16 from a 96-byte header, all class sizes
  multiples of 16, :1824-1827) is page- and arch-independent.
- Severity: LOW (comment staleness risk only).
- Proposed fix: drop the parenthetical or make it
  "the fundamental alignment".

### F-08 — `unsigned long` / `1UL` arithmetic beside `uint64_t` counters
- Where: e.g. `src/core/mimir_core.c:1341, 1355, 1563`
  (`__atomic_fetch_add(..., 1UL, ...)`) and the
  `unsigned long` audit counters at `:2220-2221`.
- Assumption: LP64 — `unsigned long` is 64-bit. True on
  Linux x86-64 and aarch64 alike; would differ only under
  LLP64 (Windows), which is not an admitted host.
- Severity: LOW / survives on every admitted host.
- Proposed fix: none required; a sweep to `UINT64_C(1)`
  would make the width explicit.

## INFO — audited, survives cleanly on x86-64

### F-09 — 96-byte descriptor / span-header layout is LP64-dependent but assert-guarded
- Where: `src/core/mimir_core.c:392-419` (descriptor),
  `:1840-1867` (span header); `mimir_core.h` carries no
  layout of its own beyond fixed-width `uint64_t` stats
  fields (:371-518).
- Both structs mix pointers and `size_t` and are pinned by
  `_Static_assert`s on total size (96) and every load-bearing
  offset. x86-64 Linux is LP64 exactly like the ARM64 origin,
  so every assert holds; on any future non-LP64 host the
  build fails loudly at these asserts instead of corrupting.
  This is the correct pattern. Survives.

### F-10 — Page size is runtime-discovered on every real allocation path (positive)
- Where: `src/core/mimir_core.c:1392-1396, 1423-1425`
  (large path), `:1637-1659` (aligned path), `:2700-2702,
  2745-2752` (span path, incl. `mapping_length != page_size`
  refusal), `:2489-2495` (cached span page size).
- `mimir_platform_page_size` is consulted per path and all
  round-ups are division/multiplication on the runtime
  value — no shift/mask page arithmetic anywhere in the
  allocation paths (grep-verified: the only `>> 12` sites
  are the F-02 hashes). 4K, 16K and 64K page hosts all work.
  Survives — the core's strongest portability property.

### F-11 — Remaining atomics are arch-neutral
- Where: stats/audit counters throughout (e.g. `:280, 567,
  633, 2653-2660` peak CAS loop), diag guard `:948-1000`.
- All are `__ATOMIC_RELAXED` counters (order-free by design),
  one `__ATOMIC_ACQ_REL` exchange guard with a paired
  `__ATOMIC_RELEASE` store (:1000), and a textbook CAS
  max-update loop for the peak sampler (:2653-2660). No
  `seq_cst` dependency, no place whose correctness needs
  ARM's weaker model OR x86's stronger one — except F-01,
  which is called out separately precisely because it is the
  exception. Survives.

### F-12 — Endianness: no assumption that differs
- Magics (`MIMIR_SPAN_MAGIC`, :1822) are `uint64_t` VALUES
  compared as integers, never as byte strings; poison/canary
  patterns (0xA5, 0xDD) are byte fills. Both admitted hosts
  are little-endian in their normal Linux ABIs regardless.
  Survives.

### F-13 — In-band free-list pointer threading is alignment-safe on both arches
- Where: `src/core/mimir_core.c:3577, 4038, 4162-4167`
  (`*(void **)ptr` threading through freed blocks).
- Smallest class is 16 B and every object offset is a
  multiple of 16 (F-07), so the 8-byte pointer store/load in
  a freed block is naturally aligned on aarch64 and x86-64
  alike. (The strict-aliasing question is arch-independent
  and out of this audit's scope.) Survives.

### F-14 — Z-019 rdtsc timing is already arch-guarded (positive)
- Where: `src/core/mimir_core.c:236-253`: `__rdtsc` +
  `_mm_lfence` compile only under
  `__x86_64__ || __i386__`, with a `CLOCK_MONOTONIC_RAW`
  fallback for other hosts; the whole facility is opt-in
  (`MIMIR_LOCK_HIST`) and absent from production builds.
  The 2^48/2^42-cycle artefact thresholds (:278, :292) are
  diagnostic-only. Survives — and note the guard direction:
  this block was written x86-first, a useful precedent for
  F-02's fix.

---

## Header file (`mimir_core.h`) — summary
No page-size, alignment, cache-line, endianness or
word-size constant appears in the header at all: the stats
struct is fixed-width `uint64_t` throughout, class count
(20, :369) matches the `.c` table, and every page reference
in its comments defers to the runtime page size. The header
is port-clean; all findings live in `mimir_core.c`.

## Tally
- HIGH: 1 (F-01, potential bug — see report)
- MEDIUM: 2 (F-02, F-03)
- LOW: 5 (F-04..F-08)
- INFO / survives: 6 (F-09..F-14)
- Total findings: 14
