# PORT_PAGESIZE — Page-Size & Arena Geometry Deep Dive (MA2 W8)

Scope: all of `src/` + `include/` at remote main
`6e327086500ea8aa1cd0850d82373f3cd6ffab7b`. Proposal only — no code
was changed by this slice.

## Measured host facts

| Host | Page size | Source |
|---|---|---|
| Mimir (Raspberry Pi, aarch64, kernel `6.12.112-v8-16k-hailo+`) | **16384 bytes** | MEASURED on Mimir this session: `getconf PAGESIZE` -> `16384` |
| purpleraider (x86-64 Linux) | 4096 bytes | Platform fact for x86-64 Linux (standard 4K paging); NOT measured in this slice |

The allocator was designed and proven on the 16K host. Every
behaviour below is stated for both.

## Headline verdict

The production core is **not** silently hard-coded to either page
size: the platform layer discovers the page size at runtime
(`sysconf(_SC_PAGESIZE)`, admitted only if positive, size_t-fitting
and a power of two) and the core re-queries it on every relevant
path and does its rounding with the runtime value. There is **no**
`madvise`/`MADV_DONTNEED`/`mprotect` anywhere in `src/` or
`include/` (grep count 0): release granularity is the whole span /
whole mapping via `munmap` of the exact acquired pair, so there is
no sub-page release arithmetic to break.

The real port risk is **geometry, not correctness**: a span is
exactly one system page, so on a 4K host every span holds ~4x fewer
objects, retained-after-free bytes shrink 4x, and span churn
(mmap/munmap/registry work per live object) grows ~4x. The only
truly hard-coded page coupling in the tree is a `>> 12` hash shift
in two flag-gated trial builds — and it is degraded on the 16K
proven host, not on the 4K target (see H1/H2).

## Trace table

Verdicts: RUNTIME-SAFE = value comes from the platform layer at
runtime, correct on both hosts. GEOMETRY-SHIFT = runtime-correct,
but the quantitative behaviour changes with page size.
HARDCODED = literal encodes a page size. TEXT/ASSERT = prose or a
compile-time bound that names 4096; code itself is safe.
AGNOSTIC = looks page-like, is not page-coupled (cleared).

| # | Site (file:line) | Value | Source of value | 16K host (Mimir, measured) | 4K host (purpleraider) | Verdict |
|---|---|---|---|---|---|---|
| P1 | src/platform/mimir_platform.c:42; .h:62 | page size | `sysconf(_SC_PAGESIZE)` per call, power-of-two admission | 16384 | 4096 | RUNTIME-SAFE |
| P2 | src/platform/mimir_platform.c:68-82 | round-up to page multiple | runtime page_size, checked A5/A6 arithmetic | correct | correct | RUNTIME-SAFE |
| P3 | src/platform/mimir_platform.c:103-130 | mmap length | P2 round-up of request | whole 16K pages | whole 4K pages | RUNTIME-SAFE |
| P4 | src/platform/mimir_platform.c:140-150 | munmap exact acquired pair | caller-held length, no arithmetic | exact | exact | RUNTIME-SAFE |
| P5 | src/platform/mimir_platform.c:167-171 | mremap grow admission | `len % page_size == 0`, runtime value | correct | correct | RUNTIME-SAFE |
| P6 | src/platform/mimir_platform.h:14-17 | doc: Pi=16384, others=4096 | prose | accurate | accurate | TEXT/ASSERT (accurate) |
| C1 | src/core/mimir_core.c:1396 | large path: `usable_offset = page_size` (one reserve page per large mapping; descriptor + owner record live in it) | runtime | reserve overhead 16384 B/mapping | 4096 B/mapping — 4x less overhead, same layout | GEOMETRY-SHIFT |
| C2 | src/core/mimir_core.c:1423-1447 | pool-probe / budget round-up of total length | runtime page_size | correct | correct | RUNTIME-SAFE |
| C3 | src/core/mimir_core.c:1646-1677 | aligned large alloc: total = alignment + page_size + size; first usable at base+page_size | runtime | correct | correct | RUNTIME-SAFE |
| C4 | src/core/mimir_core.c:7609-7638 | realloc grow want_length round-up | runtime page_size | correct | correct | RUNTIME-SAFE |
| C5 | src/core/mimir_core.c:421-433 | descriptor reserve-page layout: owner thrd_t at offset 96; `_Static_assert(sizeof(thrd_t) <= 4096 - 96)` | compile-time bound naming 4096 | slack 16288 B | slack 4000 B; assert still passes (bound is the smaller host) | TEXT/ASSERT (safe) |
| S1 | src/core/mimir_core.c:2742,2747 | **span = exactly one system page**: `map_acquire(page_size)`, refuse if `mapping_length != page_size` | runtime value, fixed count of 1 page | span payload 16288 B | span payload 4000 B — capacity per span collapses ~4x (table below) | GEOMETRY-SHIFT — worst production site |
| S2 | src/core/mimir_core.c:2770 | `usable_size = mapping_length - 96` (MIMIR_SPAN_HEADER_SIZE) | derived from runtime length | 16288 | 4000 | RUNTIME-SAFE (formula) |
| S3 | src/core/mimir_core.c:2241-2252 | `span_capacity = (mapping_length - 96) / class_size` | derived | see capacity table | see capacity table | GEOMETRY-SHIFT (effect of S1) |
| S4 | src/core/mimir_core.c:2489-2495, 2764, 3701 | cached `_Atomic size_t mimir_span_page_size`, written at first span publication; validators require every span's mapping_length == it | runtime, cached once | consistent (host page size is process-lifetime constant) | consistent | RUNTIME-SAFE |
| S5 | src/core/mimir_core.c:1798-1817 | size-class table 16..1024 B, MIMIR_SMALL_CUTOFF 1024, header 96 B | compile-time constants, page-independent by design | classes unchanged | classes unchanged; top class interacts with S1 (only 3 objects/span) | GEOMETRY-SHIFT (via S1 only) |
| S6 | src/core/mimir_core.c:1816-1817 + retention paths | retention bound counted in SPANS (default 2, max 16 per class) | compile-time count x runtime page bytes | retained max default 20x2x16384 = 655,360 B; at bound 16: 5,242,880 B | 163,840 B default; 1,310,720 B max — 4x less retained memory, 4x more release/re-acquire churn | GEOMETRY-SHIFT |
| S7 | src/core/mimir_core.c:2726-2729, 2782 (MIMIR_OOL_META only) | trial classes acquire a second page as out-of-line metadata side page | runtime, +1 page per trial span | +16384 B/span | +4096 B/span | GEOMETRY-SHIFT (trial build only) |
| H1 | src/core/mimir_core.c:2308 (MIMIR_OOL_META only) | `ool_hash = ((uintptr_t)span >> 12) & 511` | **literal shift 12 = log2(4096)** | span bases are 16K-aligned, so (addr>>12) steps by 4: only 128 of 512 start slots reachable, 4x clustering (open addressing still correct) | step 1: perfect spread | HARDCODED — degraded on the 16K host, ideal on 4K |
| H2 | src/core/mimir_core.c:2887 (MIMIR_ARENA_CCD only) | `arena_hash = ((uintptr_t)span >> 12) & 65535` | **literal shift 12** | only 16384 of 65536 start slots reachable, 4x clustering (correctness kept by linear probe) | perfect spread | HARDCODED — same reversed direction as H1 |
| T1 | src/core/mimir_core.c:6321-6326 | trim: `keep = ceil(pad / page_size)` spans | runtime | pad priced in 16K spans | pad priced in 4K spans: same pad keeps 4x more spans, each 4x smaller — byte outcome approximately equal | RUNTIME-SAFE |
| T2 | src/core/mimir_core.c:491-492 | mapping pool bounds: 64 mappings / 32 MiB total | byte count, compile-time | 32 MiB = 2048 pages | 32 MiB = 8192 pages | AGNOSTIC (byte-denominated; page count differs, bound does not) |
| T3 | (absence) src/, include/ | no madvise / MADV_DONTNEED / MADV_FREE / mprotect / PROT_NONE guard pages anywhere | — | release is whole-span munmap only; no sub-page granularity to port | same | AGNOSTIC (nothing to port) |
| A1 | src/core/mimir_core.c:7374-7380 | aligned_alloc branch on `alignment <= page_size` | runtime | correct | correct | RUNTIME-SAFE |
| A2 | src/core/mimir_core.c:7495-7506 | valloc = aligned_alloc(page_size, size) | runtime | 16K-aligned result | 4K-aligned result — matches the x86-64 valloc contract | RUNTIME-SAFE |
| A3 | src/core/mimir_core.c:7527-7535 | pvalloc round-up: `(size + page_size-1) & ~(page_size-1)` | mask built from runtime value | correct | correct | RUNTIME-SAFE |
| A4 | src/core/mimir_core.c:6640-6689; include/mimir_alloc.h:442 | stats snapshot exports `page_size_bytes` | runtime query | reports 16384 | reports 4096 — consumers must not assume either | RUNTIME-SAFE |
| X1 | include/mimir_alloc.h:342 | valloc doc: "aligned to this host's page size (4096, recorded at Z-002)" | prose naming 4096 | **stale on the Pi itself** (actual 16384) | accurate | TEXT/ASSERT (stale prose) |
| X2 | src/core/mimir_core.c:7465 | memalign doc: "(4096, Z-002)" | prose | stale as X1 | accurate | TEXT/ASSERT (stale prose) |
| X3 | src/core/mimir_core.c:2871, 2956-2962 | arena comments: "65536 live spans needs ~196k live objects of the largest class" (=65536x3, the 4K capacity); "2 spans = 8192 B per class" (=2x4096) | prose computed at 4096 | both figures wrong on Mimir: 65536x15 = 983,040 objects; 2 spans = 32,768 B/class | both figures accurate | TEXT/ASSERT (4K-derived prose in a 16K-proven tree) |
| N1 | src/core/mimir_core.c:4741, 8462 | TLS_TALLY_SLOTS 4096; MIMIR_BATCH_MAX_COUNT 4096 | counts of spans / batch items, not bytes | unchanged | unchanged | AGNOSTIC |
| N2 | src/core/mimir_core.c:2286, 2874, 4446 | table slots 512 / 65536 / 65536 | entry counts | unchanged (but see H1/H2 for their hash) | unchanged | AGNOSTIC |
| N3 | src/core/mimir_core.c passim | `_Alignas(64)` cache-line padding; 16-byte object alignment (header 96 is a multiple of 16) | CPU cache/alignment facts, not page facts | unchanged | unchanged | AGNOSTIC |
| N4 | src/core/mimir_core.c passim | magics, poison bytes 0xDD/0xDF/0xA5, hex shifts `>> shift & 0xF` | non-geometric | unchanged | unchanged | AGNOSTIC |

Count: 30 trace rows — RUNTIME-SAFE 13, GEOMETRY-SHIFT 6,
HARDCODED 2, TEXT/ASSERT 5 (1 accurate, 4 stale-or-4K-derived),
AGNOSTIC 4 grouped rows covering ~10 cleared lookalike sites.
No production (non-flag) code path contains a page-size literal.

## Quantified geometry change, 16K -> 4K (S1/S3)

Objects per span = (page - 96) / class_size, computed from
span_capacity (src/core/mimir_core.c:2241):

| Class B | 16K host | 4K host | | Class B | 16K host | 4K host |
|---|---|---|---|---|---|---|
| 16 | 1018 | 250 | | 256 | 63 | 15 |
| 32 | 509 | 125 | | 320 | 50 | 12 |
| 48 | 339 | 83 | | 384 | 42 | 10 |
| 64 | 254 | 62 | | 448 | 36 | 8 |
| 80 | 203 | 50 | | 512 | 31 | 7 |
| 96 | 169 | 41 | | 640 | 25 | 6 |
| 112 | 145 | 35 | | 768 | 21 | 5 |
| 128 | 127 | 31 | | 896 | 18 | 4 |
| 160 | 101 | 25 | | 1024 | 15 | 3 |
| 192 | 84 | 20 | | 224 | 72 | 17 |

Consequences on a 4K host, same live-object workload:
- ~4x as many spans: ~4x mmap/munmap traffic, registry entries,
  span headers (96 B each) and validator work.
- Header tax per span rises 0.59% -> 2.34% of the span; top-class
  (1024 B) tail waste is 928 B on both hosts, but that is 5.7% of a
  16K span vs 23.2% of a 4K span.
- Retained-after-free ceiling (S6) falls 4x in bytes; a workload
  tuned against the Pi's retention behaviour will cycle spans
  through the OS 4x as often.
- Large-path reserve page (C1) overhead falls 4x — the one place
  the 4K host is strictly cheaper.
- ARENA_CCD ceiling (X3): 65536 table spans cap live objects of
  the largest class at 196,608 on 4K vs 983,040 on 16K (trial
  build only).

## Worst site

**S1 — span = exactly one system page**
(src/core/mimir_core.c:2742,2747). It is runtime-correct on both
hosts, so nothing fails loudly; it silently quarters per-span
capacity on x86-64 (1018->250 objects at 16 B, 15->3 at 1024 B)
and quadruples span churn. Any performance figure, retention
tuning, or capacity ceiling recorded on the Pi embeds this and
does not transfer. Runner-up: **H1/H2**, the only literal page
coupling (`>> 12`) — flag-gated trials only, correctness-safe,
and perversely degraded on the 16K host it was proven on rather
than on the 4K target.

## Proposed minimal page-size abstraction (proposal only)

The platform layer already exports the right primitive; the
proposal is to finish the job in four small moves:

1. **Platform exports (src/platform/mimir_platform.h):** keep
   `mimir_platform_page_size()` as the single source; add a
   cached-once companion returning a struct of derived facts
   computed once from the admitted value: `page_size`,
   `page_shift` (log2), `page_mask` (page_size-1). Add
   `mimir_platform_page_round_up(size_t, size_t*)` /
   `_round_down` so the checked A5/A6 arithmetic lives in exactly
   one place (today it is re-implemented at core lines 1423-1447,
   1656-1659, 7634-7638 and in pvalloc's mask form at 7534).
2. **Core consumes, never derives:** core code takes page_size /
   page_shift / page_mask from the platform struct; no core file
   contains a page literal, a page shift, or a hand-built page
   mask. H1/H2 become `>> page_shift` (fixing the 16K clustering
   as a side effect).
3. **Geometry is named, not implicit:** the one-page span (S1)
   becomes a named platform-consumed quantity (e.g.
   `MIMIR_SPAN_PAGES 1` beside span_acquire) with the capacity
   table for both admitted page sizes recorded next to it, so a
   future multi-page-span decision is a geometry change in one
   place, not a treasure hunt. Retention/trim stay span-counted
   but their byte ceilings should be documented per page size
   wherever a byte figure is quoted (kills the X3 class of stale
   prose).
4. **Text hygiene:** public and internal prose never names a
   numeric page size for "this host" — it says "the host page
   size (see page_size_bytes in the stats snapshot)"; the two
   Z-002-era "(4096)" annotations (X1/X2) are the examples to
   fix when docs are next touched (README untouched by this
   slice, per orders).

Explicitly NOT proposed: changing span size, class table, or
retention counts in this slice — those are tuning decisions that
need measurements on the 4K host first.
