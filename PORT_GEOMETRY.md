# PORT_GEOMETRY — Alignment & Size-Class Geometry Audit (MA2 W11)

- Repo: hrabanazviking/RuneForgeAI-MimirAlloc, remote main
  6e327086500ea8aa1cd0850d82373f3cd6ffab7b (fetched; governing).
- Scope: src/core/ + include/ only, geometry lens only.
  W1 owns the core generally; W8 owns pages — page facts below
  are noted only where a class/alignment number depends on
  them, and are not audited here.
- Host where code was read / probed: Mimir (aarch64, Debian 12,
  glibc, gcc 12.2, clang 14), page size 16384 (getconf PAGESIZE,
  probed this session). x86-64 values were probed with
  clang -target x86_64-linux-gnu on that host (freestanding
  _Alignof/sizeof arrays via LLVM IR), NOT asserted from memory
  and NOT a native x86-64 run — a native run is still owed.
- No heavy builds were run. Reading + two tiny probe compiles only.

## 1. Verdict summary (x86-64)

| # | Item | x86-64 verdict |
|---|------|----------------|
| G1 | Minimum (fundamental) alignment, ordinary allocs | PORTABLE — 16 on both ABIs (verified, §4). Code reads it dynamically as _Alignof(max_align_t) (src/core/mimir_core.c:7361), never hard-codes 16 as a value (16 appears only in comments). |
| G2 | Size-class table (20 classes, 16..1024) | PORTABLE unchanged — pure size_t constants, no ABI-dependent term. |
| G3 | Small-object 16-byte alignment | PORTABLE — follows from 96-byte span header + all classes multiples of 16 (§3); both terms arch-independent. |
| G4 | Per-class alignment ABOVE 16 (e.g. 32 for classes 32/64/96/128...) | INCIDENTAL, varies by carve index — MUST NOT be relied on (§3.1). Explicit-alignment routing already distrusts it (mimir_core.c:7304-7320). |
| G5 | Large (>1024) user pointer alignment | Page-aligned by construction on both (usable_offset = page_size, mimir_core.c:1396). Contractual claim is only the fundamental floor; page alignment is incidental (§2). Page SIZE differs (16384 here, typically 4096 on x86-64) — W8 owns that; classes do not depend on it except for span capacity (§3.2). |
| G6 | Explicit alignment (aligned_alloc/posix_memalign/memalign) | PORTABLE — validity = non-zero power of two (+ multiple of sizeof(void*) for posix shape); routing thresholds are _Alignof(max_align_t) and runtime page_size, both dynamic. |
| G7 | valloc/pvalloc "page size (4096)" wording | STALE COMMENT on this host already (16384), will coincidentally match typical x86-64. Code uses runtime page_size (mimir_core.c:7506,7535); header text include/mimir_alloc.h:341-344 says 4096. Doc bug, not a code bug. |
| G8 | Descriptor / span header: 96 bytes each | PORTABLE on any 64-bit ABI with 8-byte pointers/size_t and natural alignment — static-asserted (mimir_core.c:408,1845). Would break on 32-bit, out of scope for x86-64. |
| G9 | Header cost per allocation | Small: 0 bytes per object (amortised 96/span). Large: a whole reserve PAGE per allocation, not 96 bytes (§5). Arch-independent logic; byte cost scales with page size (W8 boundary). |
| G10 | max_align_t / long double ABI difference | NO EFFECT (§4): _Alignof=16, sizeof=32 on BOTH ABIs as probed; long double differs in representation (x86-64 80-bit extended padded to 16 B; AAPCS64 128-bit quad, 16 B) but not in size/alignment, and the allocator never uses long double. |
| G11 | Extended/vector alignment (e.g. _Alignof of a 32-byte vector type = 32 on x86-64 SysV, 16 on AAPCS64 as probed) | NOT COVERED by the fundamental guarantee on either arch, and not promised. Over-aligned types must use the explicit-alignment entries on both. No code change needed; do not "fix" the floor to 32. |
| G12 | Cache-line geometry | No size-class or spacing assumes a cache line. _Alignas(64) is used for internal counters/TLS/owner entries (mimir_core.c:548-553,602,2220-2221,4451,4710) — a false-sharing optimisation, 64 B on both target arches in practice; correctness never depends on it. See §6. |

## 2. Alignment guarantees: contractual vs incidental

### 2.1 Contractual (promised in include/mimir_alloc.h)

| Guarantee | Value / form | Source |
|---|---|---|
| mimir_malloc / calloc success | "suitably aligned for any object type with a fundamental alignment requirement" — deliberately NON-NUMERIC. Header: "no numeric default alignment value is claimed. Suitably aligned above is the non-numeric claim only" (U-15/V-07) | include/mimir_alloc.h:49-50,152-154; per-entry note :193 |
| mimir_aligned_alloc / mimir_memalign success | (uintptr_t)ptr % alignment == 0 for a valid alignment = non-zero power of two; size need NOT be a multiple of alignment | include/mimir_alloc.h:278-290 (aligned_alloc), :320-338 (memalign) |
| mimir_posix_memalign success | Same alignment satisfaction; validity additionally requires alignment multiple of sizeof(void*) | include/mimir_alloc.h:300-317 |
| mimir_valloc | Pointer aligned to "this host's page size" (runtime quantity; the parenthetical "(4096, recorded at Z-002)" is a recorded host fact, see G7) | include/mimir_alloc.h:340-347 |
| mimir_pvalloc | Page-aligned; size first rounded UP to a whole multiple of the host page size (checked round-up) | include/mimir_alloc.h:350-362 |
| mimir_realloc result | "no alignment promise beyond the family floor" (i.e. the non-numeric fundamental claim above) | include/mimir_alloc.h:295-296 |

Note the contractual structure the port must preserve: there
is NO contractual numeric minimum alignment anywhere in the
public header. The number 16 enters only through the C
standard's fundamental-alignment wording. Any x86-64 test
that asserts "16" is asserting the ABI's max_align_t, not a
MimirAlloc promise — keep that distinction in port tests.

### 2.2 Implementation facts that happen to hold (incidental)

| Fact | Why it holds | Source |
|---|---|---|
| Every ordinary allocation today is 16-byte aligned | Small: §3 arithmetic. Large: user ptr = base + page_size, page-aligned | mimir_core.c:1396,1577-1586; routing comment :7295-7303 |
| Large / mapping-path pointers are PAGE-aligned (16384 here; 4096 on typical x86-64) | usable_offset is exactly one page | mimir_core.c:45-49,1396. Docs already warn this is a construction accident, not a claim: docs/LIBC_ALIGNMENT_COMPATIBILITY.md INC-D008-08 |
| Small class 32/64/96/128/... objects are 32-aligned; class 64 objects are NEVER 64-aligned (all ≡ 32 mod 64) | 96-byte header offset + class stride; see §3.1 | mimir_core.c:1824-1827,4031-4070; the 64-class fact is recorded at :7310-7312 |
| Same-size/shrink realloc keeps the pointer (hence its alignment) | Implementation fact, header itself says "facts, not promises" | include/mimir_alloc.h:295-299 |
| Debug (MIMIR_DEBUG) small pointers are also 16-aligned | 96 + 16 guard, stride class+32, all multiples of 16 | mimir_core.c:1868-1869,1900-1902 |

MUST NOT be relied on by the x86-64 port (or any caller):
page alignment of large blocks, any per-class alignment
above 16, realloc pointer identity. The code itself already
enforces this discipline for explicit alignments >16 by
routing them to the mapping path, precisely because "the
64 B class returns every pointer at ptr mod 64 == 32; the
48 B class splits 49.41%" (mimir_core.c:7304-7320).

## 3. Size-class table — as found in code

One table only. Definition: src/core/mimir_core.c:1824-1827
(static const size_t mimir_class_sizes[20]); count constant
MIMIR_SMALL_CLASS_COUNT 20 at :1799; small cutoff
MIMIR_SMALL_CUTOFF 1024 at :1798; selection = smallest class
>= size, linear scan, class_index_for at :2226-2236; dispatch
size <= 1024 -> small, else mapping path, at :7103-7108 and
:7147. Requests 1..1024 are small; 0 is the contract null,
never a class. The public statistics surface mirrors the
same 20 (MIMIR_STATS_CLASS_COUNT, src/core/mimir_core.h:369,
static-asserted equal at mimir_core.c:6634).

Quantum/spacing pattern: 16 B steps from 16 to 128, 32 B
steps to 256, 64 B steps to 512, 128 B steps to 1024 —
i.e. spacing doubles at each power-of-two boundary
(128/256/512), a classic power-of-two sub-division with
4 sub-classes per octave from 128 up, 8 per octave below 128
at the 16 B quantum. Every class is a multiple of 16.
Internal fragmentation worst case per band is just under
one spacing step (e.g. 897->1024 wastes 127 B max).

| idx | request range | class | spacing to next | table line | pow2 align guaranteed* | capacity @4K page | capacity @16K page |
|-----|---------------|-------|-----------------|------------|------------------------|-------------------|--------------------|
| 0 | 1-16 | 16 | 16 | mimir_core.c:1825 | 16 | 250 | 1018 |
| 1 | 17-32 | 32 | 16 | mimir_core.c:1825 | 32 | 125 | 509 |
| 2 | 33-48 | 48 | 16 | mimir_core.c:1825 | 16 | 83 | 339 |
| 3 | 49-64 | 64 | 16 | mimir_core.c:1825 | 32 | 62 | 254 |
| 4 | 65-80 | 80 | 16 | mimir_core.c:1825 | 16 | 50 | 203 |
| 5 | 81-96 | 96 | 16 | mimir_core.c:1825 | 32 | 41 | 169 |
| 6 | 97-112 | 112 | 16 | mimir_core.c:1825 | 16 | 35 | 145 |
| 7 | 113-128 | 128 | 32 | mimir_core.c:1825 | 32 | 31 | 127 |
| 8 | 129-160 | 160 | 32 | mimir_core.c:1826 | 32 | 25 | 101 |
| 9 | 161-192 | 192 | 32 | mimir_core.c:1826 | 32 | 20 | 84 |
| 10 | 193-224 | 224 | 32 | mimir_core.c:1826 | 32 | 17 | 72 |
| 11 | 225-256 | 256 | 32 | mimir_core.c:1826 | 32 | 15 | 63 |
| 12 | 257-320 | 320 | 64 | mimir_core.c:1826 | 32 | 12 | 50 |
| 13 | 321-384 | 384 | 64 | mimir_core.c:1826 | 32 | 10 | 42 |
| 14 | 385-448 | 448 | 64 | mimir_core.c:1826 | 32 | 8 | 36 |
| 15 | 449-512 | 512 | 64 | mimir_core.c:1826 | 32 | 7 | 31 |
| 16 | 513-640 | 640 | 128 | mimir_core.c:1827 | 32 | 6 | 25 |
| 17 | 641-768 | 768 | 128 | mimir_core.c:1827 | 32 | 5 | 21 |
| 18 | 769-896 | 896 | 128 | mimir_core.c:1827 | 32 | 4 | 18 |
| 19 | 897-1024 | 1024 | — (cutoff) | mimir_core.c:1827 | 32 | 3 | 15 |

* "pow2 align guaranteed" = largest power of two dividing
every carve address page_base+96+k*class (production build),
computed from the two constants; it is an arithmetic fact
about this table + the 96-byte header, NOT a promise (§3.1).
Capacities = (page_size - 96) / class_size, span_capacity at
mimir_core.c:2240-2252 (production branch). They are the
ONLY class-table numbers that change with page size, hence
with arch default page geometry: on x86-64 (4096) a span
holds e.g. 3 objects of class 1024 vs 15 here. That is a
capacity/performance difference, not a correctness one —
flagged at the W8 boundary, not audited further here.

### 3.1 Why per-class alignment above 16 is incidental

Carve address = span_base + 96 + k*class_size
(mimir_core.c:4069-4070 production; free-list reuse returns
previously carved addresses). span_base is page-aligned.
96 mod 16 = 0 and every class mod 16 = 0, so 16 always
holds. Above 16 the residue cycles with k whenever class
is not a multiple of the modulus in question: class 48
cycles 0/48/32/16... mod 64, class 64 is fixed at 32 mod 64,
class 128 fixed at 96 mod 128. No class above 128 can be
more than 32-aligned, because gcd(96, class) <= 32 for all
classes >= 128 in the table. Port rule: tests may assert
16 for every class; they must NOT assert the §3 column
above 16 — a future header-size change (e.g. 96 -> 80)
would silently change that column while keeping every
contract intact.

### 3.2 Classes and page/cache geometry — boundary note

No class size, spacing, or cutoff is a page or cache-line
multiple by construction except the coincidences 512/1024
(and 1024 = cutoff). The span is exactly one runtime page
(mimir_core.c:2742,2747), so span capacity (above) and the
retained-empty-span bound (20 classes x retention 2 x one
page, :1780-1790) scale with page size — W8's territory.
The 1024 cutoff itself is a bare constant (:1798) with no
page-derived arithmetic; it ports unchanged.

## 4. ABI alignment verification (max_align_t / long double / vectors)

Probed this session on Mimir. Native aarch64 gcc build:
_Alignof(max_align_t)=16, sizeof(max_align_t)=32,
_Alignof(long double)=16, sizeof(long double)=16,
sizeof(void*)=8. Cross-check with clang -target
x86_64-linux-gnu (freestanding, clang resource stddef.h;
array-size encoding read from LLVM IR): _Alignof(max_align_t)
=16, sizeof(max_align_t)=32, _Alignof(long double)=16,
sizeof(long double)=16 — identical numbers. The ABIs differ
only in what long double IS (x86-64 SysV: 80-bit x87
extended padded to 16 B; AAPCS64: IEEE quad 128-bit) and in
glibc's internal max_align_t member layout — neither is
visible to this allocator, which:

- never declares a long double, float128, or vector object
  (grep of src/core + include for long double/__float128/
  vector/__m128/__m256: no hits);
- uses exactly one ABI-alignment query, dynamically:
  alignment <= _Alignof(max_align_t) routes to the ordinary
  dispatch in mimir_core_aligned_alloc
  (mimir_core.c:7361, comment :7295 says "16 on this host");
- static-asserts thrd_t fits etc. in arch-neutral terms.

Vector caveat (probed, same method): a 32-byte GNU vector
type has _Alignof 32 under x86-64 SysV but 16 under
AAPCS64. That is an EXTENDED alignment on both — outside
max_align_t and outside the contractual floor — so code
storing such a type in mimir_malloc storage was never
guaranteed on ARM64 either; on x86-64 it may fault where
ARM64 silently tolerated it. Port guidance: document, do
not change the allocator; over-aligned consumers use
mimir_aligned_alloc on both arches.

## 5. Header size per allocation, and rounding

| Path | Header | Where | Rounding |
|---|---|---|---|
| Small (1..1024) | NO per-object header in production. One 96-byte span header per span (per page), at span offset 0; first object at offset 96. Free objects thread the free list through their own first 8 bytes (in-band, inside the class extent, no extra bytes) | Span header struct + asserts mimir_core.c:1830-1857; MIMIR_SPAN_HEADER_SIZE 96 at :1800; free-list threading :1868 comment / small_alloc_locked reuse :4032-4048 | Object address = base+96+k*class; usable per object = exactly class_size; mimir_usable_size for a small block returns class_size (mimir_core.c:8412) |
| Small, MIMIR_DEBUG only | +32 bytes per slot: 16 B pre-guard + 16 B post-guard, stride = class+32; user ptr = base+96+16+k*stride (still 16-aligned) | mimir_core.c:1897,1900-1902,4053-4056 | Capacity drops to (page-96)/(class+32) (:2247-2248) |
| Large (>1024), plain | 96-byte descriptor at mapping offset 0, BUT it occupies a whole reserve page alone: usable_offset = page_size, descriptor struct is 96 B of that page (owner-thread scratch at offset 96 of the same page) | Descriptor struct + asserts mimir_core.c:384-416; MIMIR_OWNER_THREAD_OFFSET 96 at :431-432; usable_offset = page_size at :1396 | Mapping length = page_round_up(page_size + size); usable_size = mapping_length - page_size (:1475). Effective header cost = 1 page/allocation, NOT 96 B |
| Large, explicit alignment > page | Same 96-byte descriptor in the first page; usable_offset in [page_size, page_size+alignment), computed as round_up(base+page_size, alignment) | mimir_core.c:1599-1615,1670-1684 | Mapping acquired for alignment+page_size+size, page-rounded (:1646-1659) |
| pvalloc | No extra header; size pre-rounded up to page multiple, then the aligned large path | mimir_core.c:7534-7535 | (size + page-1) & ~(page-1), checked |

So "header size" has two different honest answers the port
must keep separate: the STRUCT is 96 bytes on both paths
(and the span header deliberately shares the descriptor's
field offsets 0..56, mimir_core.c:1748-1760), while the
RESERVED cost is 96 bytes per span (amortised over capacity
objects) for small and one full page per allocation for
large. Neither number is in the public header; both are
implementation facts. The 96-byte structs port unchanged
to x86-64 (all members naturally aligned there; asserts
will catch any drift at compile time). No header field is
rounded up separately — rounding happens once, at mapping
granularity (page round-up), and once at class granularity
(request -> class_size).

## 6. Cache-line assumptions in class geometry

None in the classes themselves: no class is padded to 64,
no stride includes a cache-line term (production stride =
class_size exactly). The 64-byte figures in core are all
internal false-sharing hygiene, each _Alignas(64): the
pre-lock stat counters (:548-553,602), the audit counters
(:2220-2221), tls_owner_entry padded to exactly 64 B with a
static assert (:4450-4458), and the TLS state (:4710). Both
AAPCS64 and x86-64 SysV targets in scope use 64-byte cache
lines in practice (some ARM cores are 128 B — there this
only weakens the optimisation, never correctness). Verdict:
ports unchanged; not a geometry risk; do not let a future
128 B-line x86/ARM part turn _Alignas(64) into a correctness
assumption.

## 7. Flags for the port (geometry only)

1. STALE PAGE NUMBER IN CONTRACT TEXT: include/mimir_alloc.h
   :342-344 (valloc) records page size as 4096 — false on
   the current ARM64 host (16384) and only typically true
   on x86-64. Code is runtime-correct; the comment is the
   kind of number that gets copied into an x86-64 test as
   an expectation. Recommend the coordinator schedule a
   wording fix (separate slice; this audit changes no code).
2. NO native x86-64 run exists for any number above: the
   §4 cross-probe verifies ABI constants at compile time
   only. First x86-64 build should assert at runtime:
   _Alignof(max_align_t)==16, every class pointer %16==0,
   large pointer % page_size ==0, span capacities @4096
   from the §3 table.
3. Tests inherited from ARM64 evidence that recorded PAGE
   alignment for ordinary mallocs (docs/LIBC_ALIGNMENT_
   COMPATIBILITY.md §2: 33/33 at 0 mod 16384) must be
   re-based to %4096 on x86-64 or, better, to the
   contractual %16 — the modulus was never contractual.
4. Nothing in geometry blocks the port: no class, header,
   or alignment number needs to change for x86-64.
