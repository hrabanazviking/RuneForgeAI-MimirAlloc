# MA7 - Aesir-Facing Allocator Interface Contract (MA7-S2)

Status: **DESIGN CONTRACT.** Slice: **MA7-S2**, crew MA7
(MimirAlloc Memory Swarm, Volmarr's order 2026-12-18).
This document freezes, as a written contract, the
Aesir-facing allocator interface whose boundary was mapped
by Phase 12 slice L-003 in
`docs/PHASE_12_AESIR_BOUNDARY_WIRING.md`. It is grounded in
that boundary wiring, in the memory-separation taxonomy of
`docs/PHASE_12_MEMORY_SEPARATION_TAXONOMY.md`, and in the
MA7 recon verdict of 2026-12-19. Base: `origin/main`
`6e327086500ea8aa1cd0850d82373f3cd6ffab7b`. Deliverable:
this file only. No Makefile, README, header, or C-source
change; no Aesir file is touched, patched, wrapped, or run
by this slice.

Scope, stated plainly: **Project Aesir is PAUSED by
Volmarr's word since 2026-12-06.** This contract is design
work toward Aesir. It wakes nothing, authorises no Aesir
change, and claims no integration. Aesir itself does not
allocate through MimirAlloc on present evidence, and
nothing in this document says otherwise. The contract
states what an Aesir-side adoption - if Aesir is ever
unpaused and a canonical checkout designated - must do,
what it may use, what it must never claim, and what proof
it must produce before anyone may call it
integration-proven.

> **WARNING (INC-L001-04, carried):** Aesir's internal
> arena `MimirWell` (`core/mimir_well.mojo`) is Aesir
> code serviced by the Mojo stdlib allocator. It is
> NOT MimirAlloc, and nothing in this slice claims it
> as integration.
> - `docs/PHASE_12_AESIR_BOUNDARY_WIRING.md` L70-L74

The name collision is a live classification hazard, not a
footnote: `MimirWell` is Aesir stdlib-arena code that
predates and is unrelated to MimirAlloc. Any text,
profile, or report that treats the Well's existence, or
bytes carved from it, as MimirAlloc integration is wrong
by construction (see Section 4, INC-L003-05).

## 1. The boundary as found (source-proven, L-003)

> "Aesir allocates through **three routes and no fourth**."
> "There is no allocator hook, no interposition point, and"
> "no MimirAlloc reference anywhere in the source. All"
> "citations: `/home/pi/c2/aesir_engine`, recorded in S2."
> - `docs/PHASE_12_AESIR_BOUNDARY_WIRING.md` L91-L94

The verdict table of the same document records the
consequence without softening:

> "| 6 | Aesir itself allocates through MimirAlloc |
> **NOT CLAIMED, NOT TRUE on present evidence** - zero
> `mimir_*` references in Aesir source; no boundary hook
> (B5-class) exists in the source inspected | S2 B-d |"
> - `docs/PHASE_12_AESIR_BOUNDARY_WIRING.md` L85

### B-a. The stdlib arena route (the engine's CPU workspace)

> "- Import: `core/mimir_well.mojo:8` -"
> "  `from std.memory.alloc import alloc, dealloc, Layout`."
> "  This is Mojo's standard-library allocator surface."
> - `docs/PHASE_12_AESIR_BOUNDARY_WIRING.md` L98-L100

> "- The arena: `struct MimirWell` (`core/mimir_well.mojo:"
> "  1353`). Its constructor (line 1364) makes ONE stdlib"
> "  allocation (line 1369):"
> "  `alloc(Layout[Scalar[f16]](count=self.capacity))`,"
> "  leaked into a raw pointer (`unsafe_leak`), zeroed,"
> "  and then carved by bump offset in `allocate`"
> "  (line 1375): bounds-checked `base_ptr.unsafe_offset"
> "  (self.offset)`, offset advanced, exhaustion raises"
> "  `MimirWell: memory pool exhausted`. Release is"
> "  whole-pool only: `__deinit__` calls"
> "  `base_ptr.unsafe_free()` (line 1442); `reset()`"
> "  recycles by zeroing the offset. There is no per-block"
> "  free inside the Well."
> - `docs/PHASE_12_AESIR_BOUNDARY_WIRING.md` L101-L113

The single backing allocation at Aesir
`core/mimir_well.mojo:1369` is therefore exactly one
allocation, in Aesir source, serviced today by the Mojo
stdlib allocator. What the pool covers:

> "- Sizing: `aesir.mojo:29-50`"
> "  (`calculate_runtime_pool_bytes`) derives the pool from"
> "  model dimensions (converted norms + KV cache + layer"
> "  workspace + knowledge store, in f16 bytes);"
> "  `aesir.mojo:266` constructs `MimirWell(mimir_depth_"
> "  bytes)`. The pool therefore covers, by construction:"
> "  converted weights workspace, KV cache, per-layer"
> "  prefill/decode scratch, and the knowledge store."
> - `docs/PHASE_12_AESIR_BOUNDARY_WIRING.md` L114-L121

The Well is not the whole of route B-a. Direct stdlib
allocations occur outside it, in the same idiom:

> "- Direct stdlib allocations also occur OUTSIDE the"
> "  Well, in the same idiom: the paged KV pool allocates"
> "  its K and V blocks directly"
> "  (`core/mimir_well.mojo:1054-1055, 1129-1130`), a"
> "  shard fallback allocates directly (line 1832), and"
> "  tree-wide there are 37 `alloc(Layout` call sites"
> "  (core, cli, server, loader, tests; S2). Any route"
> "  that replaced only the Well's one allocation would"
> "  still miss these."
> - `docs/PHASE_12_AESIR_BOUNDARY_WIRING.md` L130-L138

So route B-a has **38 named attach candidates in total**:
the one Well backing allocation (line 1369) plus the 37
direct `alloc(Layout` sites. A contract that named only
the Well would silently understate the route.

### B-b. The mmap weight route (model loading)

> "- `loader/gguf.mojo:398` `_open_and_map`: `open64` +"
> "  `fstat` via `external_call`, then line 424:"
> "  `external_call["mmap", Int](0, file_size, PROT_READ"
> "  (1), MAP_SHARED (1), fd, 0)` - the GGUF file is"
> "  mapped read-only and shared; weights are consumed as"
> "  views into the mapping (`loader/gguf.mojo:533`) or"
> "  converted into the Well (line 538). Teardown:"
> "  `_cleanup` (line 686) `munmap`s (line 689) and"
> "  closes the fd. This is L-002 class **W** (mmap"
> "  weight residency): kernel-owned, never allocator-"
> "  managed, and no allocator integration can or should"
> "  claim it."
> - `docs/PHASE_12_AESIR_BOUNDARY_WIRING.md` L142-L153

Route B-b is kernel-owned. It is not an allocation route
any CPU allocator manages, and Clause 5 of this contract
carries that exclusion as a permanent term.

### B-c. The implicit stdlib heap route (everything else)

> "- Tokenizer tables, GGUF metadata dictionaries,"
> "  strings, chat templates, server and CLI state are"
> "  ordinary Mojo `List` / `Dict` / `String` values"
> "  (e.g. `loader/gguf.mojo:180-182` tensor dictionaries;"
> "  tokenizers under `loader/`). These allocate through"
> "  the Mojo runtime/stdlib allocator implicitly, per"
> "  value, with no single boundary in Aesir source to"
> "  wire. `core/inference_memory.mojo` only ACCOUNTS"
> "  for buffers (checked byte arithmetic, fit"
> "  explanations); it allocates nothing (S2 B-e: no"
> "  allocation call in the file)."
> - `docs/PHASE_12_AESIR_BOUNDARY_WIRING.md` L157-L167

Route B-c has no single boundary to wire. Any adoption
claim that silently includes tokenizer, metadata, string,
or state bytes serviced implicitly by the stdlib exceeds
what the boundary supports (Clause 7).

### B-d. What is NOT there

> "- `grep -rn mimir_malloc|mimir_calloc|mimir_realloc|"
> "  mimir_free|libmimiralloc` over the whole Aesir tree:"
> "  **0 lines** (S2). No FFI call, no link reference, no"
> "  configuration switch names MimirAlloc."
> - `docs/PHASE_12_AESIR_BOUNDARY_WIRING.md` L171-L174

> "- No documented allocator hook exists in the source"
> "  (the Phase 6 B5 finding stands for this tree): the"
> "  only documented substitution surfaces are the ones"
> "  Phase 6 already catalogued - explicit calls (B1)"
> "  and link placement (B2) - which is why Section 4's"
> "  proof has exactly that shape."
> - `docs/PHASE_12_AESIR_BOUNDARY_WIRING.md` L175-L180

### B-e. GPU / NPU (L-002 class G)

> "- `MimirWell.allocate_gpu_buffer` /"
> "  `allocate_npu_buffer` (`core/mimir_well.mojo:"
> "  1387-1403` region) return, by their own docstrings,"
> "  CPU-resident host descriptors; no device allocation,"
> "  mapping, or dispatch occurs. Real device execution"
> "  in the tree goes through the MAX/CUDA modules"
> "  (`core/gemma4_cuda.mojo`, `core/llama3_cuda.mojo`,"
> "  `from max.gpu.host import ...`) - which are exactly"
> "  the modules that cannot build here (INC-L003-01)."
> "  On this Pi, class G is therefore **unreachable**, as"
> "  L-002's taxonomy already records."
> - `docs/PHASE_12_AESIR_BOUNDARY_WIRING.md` L184-L194

### Workload map and the single honest attach point

> "| Model loading (weights) | mmap of GGUF file (B-b) | W | No - kernel-owned by design |"
> "| GGUF metadata, tokenizer | implicit stdlib heap (B-c) | C2 | No single boundary |"
> "| KV cache | Well carve (B-a) + direct stdlib blocks (B-a) | C2 | Only by source patch to Aesir |"
> "| Prompt prefill / decode scratch | Well carve (B-a) | C2 | Only by source patch to Aesir |"
> "| Teardown | whole-pool `unsafe_free`, `munmap` | C2 / W | n/a |"
> "| GPU / NPU buffers | descriptors only on CPU path (B-e) | G unreachable | No |"
> - `docs/PHASE_12_AESIR_BOUNDARY_WIRING.md` L200-L205

> "\"Wirable only by source patch\" is precise: the one"
> "place a future integration could honestly attach is"
> "the Well's single backing allocation (line 1369) plus"
> "the direct `alloc(Layout` sites - INSIDE Aesir source,"
> "which is out-of-repo, divergent across checkouts"
> "(INC-L003-07), and not buildable at engine scale here"
> "(INC-L003-01/02). Proposing that patch is future work"
> "for a canonical checkout on a supported device; it is"
> "not claimed by this slice."
> - `docs/PHASE_12_AESIR_BOUNDARY_WIRING.md` L207-L215

## 2. The interface contract (numbered clauses)

An Aesir-side adoption, whenever one is ever authorised,
is bound by every clause below. "Adoption" means Aesir
source, in a designated canonical checkout, changed so
that identified allocations are serviced by MimirAlloc.
Nothing short of that is an adoption, and nothing in this
section is itself an adoption.

**Clause 1 - Explicit calls only (mechanism B1).** An
adoption may attach ONLY by explicit `mimir_*` calls,
written in Aesir source by way of the Phase 6 B1
mechanism (Mojo `std.ffi external_call` against the
MimirAlloc C ABI declared in `include/mimir_alloc.h`).
There is no other permitted attach mechanism, because
the boundary offers no other: "There is no allocator
hook, no interposition point" (Section 1). Interposition,
`LD_PRELOAD`-style substitution, runtime patching, and
any stdlib-hook design are outside this contract.

**Clause 2 - Attach sites.** The explicit calls of
Clause 1 may be placed ONLY at (a) the Well's single
backing allocation, Aesir `core/mimir_well.mojo:1369`,
and/or (b) the 37 direct `alloc(Layout` sites tree-wide
(core, cli, server, loader, tests; L-003 S2). An adoption
must enumerate, site by site, which of these 38 sites it
converts and which it leaves on the stdlib route; a claim
covering only the Well must say so and must not be
phrased as covering route B-a whole.

**Clause 3 - Link placement (mechanism B2).** The
adopting build must place `libmimiralloc.so` on its link
by the Phase 6 B2 mechanism (`mojo build -Xlinker`
flags), so that the generated executable carries
`DT_NEEDED [libmimiralloc.so]` (proven shape: L-003 S9).
Link placement without explicit calls adopts nothing;
explicit calls without load-bearing link placement are
unproven (see Clause 10 and Section 3).

**Clause 4 - The exported surface: four symbols.** The
only MimirAlloc symbols an adoption may call are the
four symbols the built shared library exports, named in
the Phase 12 exit packet's fresh verification:

> "- `make lib`, then `nm -D --defined-only` on
> `build/libmimiralloc.so`: exactly 4 dynamic symbols -
> mimir_malloc, mimir_calloc, mimir_realloc, mimir_free."
> - `docs/PHASE_12_EXIT_EVIDENCE.md` L147-L150

That is: `mimir_malloc`, `mimir_calloc`, `mimir_realloc`,
and `mimir_free`. These are also the four symbols of the
L-003 binding-grade proof (exactly 4 `LD_DEBUG`
binding lines, one per symbol; Section 3).

**Clause 5 - Route B-b is never allocator-managed.**
The mmap GGUF weight route (class W) is kernel-owned.
No adoption may route it through MimirAlloc, count its
bytes as allocator-serviced, or claim it in any form:
"kernel-owned, never allocator-managed, and no allocator
integration can or should claim it"
(`PHASE_12_AESIR_BOUNDARY_WIRING.md` L150-L152). GGUF
bytes converted out of the mapping into the Well
(`loader/gguf.mojo:538`) are a separate byte set, governed
by Clause 2, and are classified under Section 4 - the
mapping itself stays W.

**Clause 6 - Class G is outside CPU-allocator
authority.** GPU/NPU allocations are not adopted, not
managed, and not measured by this contract:

> "- **Boundary, stated plainly: a CPU allocator cannot
> allocate, free, resize, or observe these bytes.
> MimirAlloc has no authority over class G, and no
> Phase 10 counter can move because a device allocation
> happened.**"
> - `docs/PHASE_12_MEMORY_SEPARATION_TAXONOMY.md` L92-L97

The CPU-resident GPU/NPU buffer descriptors carved from
the Well (route B-e) remain CPU bytes under Clause 2;
the device allocations they describe do not.

**Clause 7 - Route B-c is not adopted by implication.**
The implicit stdlib heap route has no single boundary.
An adoption converts nothing on route B-c unless a
specific value's allocation is itself replaced by an
explicit Clause 1 call at a Clause 2 site - which, by
the boundary as found, it is not. Tokenizer, metadata,
string, template, server, and CLI bytes therefore remain
stdlib-serviced in any adoption under this contract, and
must be reported as such (class C2, Section 4).

**Clause 8 - The nine declared-but-unexported functions
are excluded.** `include/mimir_alloc.h` declares 13
`mimir_*` functions; the built library exports 4
(Clause 4). The remaining 9 - `mimir_reallocarray`,
`mimir_trim`, `mimir_aligned_alloc`,
`mimir_posix_memalign`, `mimir_memalign`, `mimir_valloc`,
`mimir_pvalloc`, `mimir_usable_size`, and
`mimir_stats_snapshot` - are declared but not exported
by the built `libmimiralloc.so` on the banked evidence,
and an adoption under this contract must not call any of
them. Widening the export surface is an ABI change
against a header that declares itself not a stable ABI
(`[UNRESOLVED: U-03]`); it needs its own slice and its
own decision, and is staged separately (MA7-S3), never
assumed here.

**Clause 9 - Well semantics are preserved.** Converting
the Clause 2(a) backing allocation changes who services
the pool's bytes, not the Well's contract with its
consumers: one backing allocation, bump carve with
bounds-checked offset advance, exhaustion raising
`MimirWell: memory pool exhausted`, `reset()` recycling
by zeroing the offset, and whole-pool-only release.
"There is no per-block free inside the Well"
(`PHASE_12_AESIR_BOUNDARY_WIRING.md` L112-L113); an
adoption must not invent one, and per-carve accounting
must not be reported as per-block allocator traffic.

**Clause 10 - No claim without the Section 3 proof.**
An adoption that has not produced the full proof
obligations of Section 3 is, at most, "adopted in
source". It is not integration-proven, and no document,
profile, or report may grade it higher.

## 3. Proof obligations - what "integration-proven" costs

The roadmap's evidence bar is a definition, not a slogan:

> "Integration-proven: the exact Mojo or Aesir workflow
> succeeded with MimirAlloc demonstrably handling the
> relevant allocations."
> - `docs/MimirAlloc_Research_and_Development_Roadmap.md` line 58

Phase 6's exit gate states the same discipline from the
other side:

> "original failing command succeeds on the affected ARM
> environment with explicit proof of allocator use and no
> new correctness failures, or record a blocker with exact
> results. A successful unrelated Mojo hello-world does
> not close this milestone."
> - roadmap line 264, as extracted in the MA7 recon verdict

Before anyone may say "integration-proven" of an Aesir
adoption under this contract, the adoption must produce
ALL of the following, recorded in a run file in the
repo's recorded-run style:

**P1 - The exact workflow.** The real Aesir workflow
(engine build and run, named command, named device),
not a miniature, a re-implementation, or an unrelated
Mojo program. A probe in Aesir's idiom is evidence about
the idiom; it is not the workflow.

**P2 - Binding evidence (LD_DEBUG).** `LD_DEBUG=bindings`
output showing exactly the binding lines for the
`mimir_*` symbols the adoption calls - one per called
symbol, each bound to this tree's `libmimiralloc.so` -
plus `readelf -d` showing `DT_NEEDED [libmimiralloc.so]`.
The template is the L-003 Part B record:

> "`LD_DEBUG=bindings` shows **exactly 4** binding"
> "lines to `libmimiralloc.so`, one per `mimir_*`"
> "symbol (S10)."
> - `docs/PHASE_12_AESIR_BOUNDARY_WIRING.md` L274-L276

**P3 - Load-bearing link (control build).** The identical
source and flags minus the MimirAlloc link must fail,
with undefined references to the called `mimir_*` symbols
and nothing else - the L-003 control shape (exit 1,
undefined references at the call sites, S7). If the
control build succeeds, the link is not load-bearing and
the adoption is unproven.

**P4 - Mapped-byte accounting.** Allocator mapped bytes
must move by exact, predicted amounts on the adopted
allocations and return to the quiescent baseline on free,
with serving descriptors validating for the adopted
blocks. The L-003 template figure:

> "mapped bytes move"
> "exactly `page_round_up(page + 8192)` = 32768 on the"
> "large allocation and return to the quiescent"
> "baseline on its free"
> - `docs/PHASE_12_AESIR_BOUNDARY_WIRING.md` L264-L267

The one retained empty span page on the final
total is reported, not hidden. Accounting that does
not reconcile exactly is a failed proof, not a rounding
note.

**P5 - The L-003 probe pattern as template.** The proof
program and run must follow the `tests/mojo/test_l003.mojo`
pattern: the Aesir-idiom part and the explicit-adoption
part strictly separated and honestly labelled (L-003
Parts A and B; 22/22 checks, exit 0, S6-S10), including
the guard that the idiom part is serviced by the Mojo
stdlib allocator and is NOT Aesir code (INC-L003-06:
"Do not cite Part A as an Aesir run").

**P6 - Correctness and regression.** Pattern, zeroing,
and realloc-preservation checks pass on the adopted
blocks (L-003 B9, B11, B14 shape), output correctness of
the workflow is validated against the unadopted baseline,
and the repo suite stays green (`make test` exit 0;
L-003 recorded 4590 run / 0 failed).

**P7 - The comparison controls (for any Phase 12 exit
claim).** Baseline and comparison under the exit's own
terms: "same model hash, prompt, context, thread count,
backend and thermal state used across baseline and
comparison; output correctness and tablet responsiveness
maintained" (roadmap Phase 12 exit, as quoted in
`PHASE_12_MEMORY_SEPARATION_TAXONOMY.md` L8-L14). The
definition of done (roadmap line 527, per the MA7 recon
verdict) requires the demonstration "on an actual
workload with identical model/configuration and validated
output". A harness-grade or TinyLlama-substituted run is
a different, non-exit comparison and must be labelled as
such, never folded into exit evidence.

Until P1-P7 are all produced, the honest grades are the
ones already banked: Phase 12 exit = **NOT MET** -

> "**HEADLINE (plain first). PHASE 12 EXIT = NOT MET -
> the controlled-comparison core is OWED.**"
> - `docs/PHASE_12_EXIT_EVIDENCE.md` L18-L19

## 4. Taxonomy obligations (W / C1 / C2 / G / R)

Every profile, report, or claim made under this contract
classifies bytes by the Phase 12 taxonomy
(`docs/PHASE_12_MEMORY_SEPARATION_TAXONOMY.md`):

> "Every byte attributed in a Phase 12 profile belongs
> to exactly one of three classes, or is reported as
> residual R (Section 5.6). A byte is classified by WHO
> OWNS ITS ALLOCATION and BY WHAT ROUTE it was obtained -
> never by what data it currently holds."
> - `docs/PHASE_12_MEMORY_SEPARATION_TAXONOMY.md` L23-L26

| Class | Name | Allocator-managed? |
|---|---|---|
| W | mmap weight residency (route B-b) | NO |
| C1 | CPU buffers via the CPU allocator under test | YES |
| C2 | CPU buffers via an explicit non-allocator route | NO |
| G | GPU / device allocations | NO - unreachable here |
| R | Residual / unclassified | reported, never forced |

The binding rule, quoted in full:

> "**Single-class rule (the whole taxonomy in one line):**
> for any chosen size metric (Section 2.1), at any
> snapshot instant, `attributed_total = W + C +
> G_attributed_in_process_evidence`, the three terms are
> pairwise disjoint, and any byte that would be counted
> twice is counted ONCE, in the class of its owning
> route. Cross-check totals (process PSS/RSS) are checks,
> not a fourth term: they are never added to the class
> sum."
> - `docs/PHASE_12_MEMORY_SEPARATION_TAXONOMY.md` L35-L41

Consequences an adoption must honour:

- Well bytes, while the Well is serviced by the stdlib
  route, are class C2, never C1:

  > "- **INC-L003-05** (carries INC-L001-04): the"
  > "  MimirWell name collision is a live classification"
  > "  hazard - Well bytes are L-002 class C2 (explicit"
  > "  non-allocator route via the stdlib), never C1, and"
  > "  never MimirAlloc-serviced. Any future Aesir profile"
  > "  must classify them so."
  > - `docs/PHASE_12_AESIR_BOUNDARY_WIRING.md` L336-L341

  Only bytes behind a Clause 2 site actually converted to
  Clause 1 calls, and proven under Section 3, may move
  from C2 to C1 - and only those bytes.
- Route decides, content does not: weights read into a
  heap buffer are C1/C2 by their route, not W; metadata
  parsed out of the mapping into heap structures is a
  distinct byte set from the mapped region that stays W.
- Tuning under this contract may target C1 only, and a
  claimed improvement must appear as a C1 movement with
  W, G, and output correctness unchanged (taxonomy
  Section 6, L347-L352).
- Class G is reported only from a backend's own
  reporting, in its own line and units, never added to
  CPU totals and never inferred from `/proc`.

## 5. Non-goals

This contract does not do, claim, or authorise any of
the following:

- **No interposition.** No `LD_PRELOAD` substitution, no
  symbol interposition, no transparent replacement of
  Mojo stdlib or runtime allocations. The boundary has
  no interposition point (Section 1, B-d).
- **No stdlib hook.** No allocator hook (Phase 6 B5-class
  surface) is designed, assumed, or promised; that
  surface is rated absent in the banked sources, and
  creating one is a design decision for Volmarr, not a
  term of this contract.
- **No GPU/NPU authority.** No allocation, freeing,
  resizing, observation, or measurement claim over class
  G bytes (Clause 6).
- **No claim on the Qwen3 comparison.** This contract
  neither performs, substitutes for, nor prejudges the
  Phase 12 controlled comparison of Qwen3-1.7B Q4_K_M.
  That comparison stays OWED behind the gates of
  Section 6, under the L-007 protocol, unchanged.
- **No Aesir change.** No patch to the Well's backing
  allocation, to any of the 37 direct sites, or to any
  other Aesir source is proposed as present work; the
  attach point is named so a future, authorised slice
  can find it, not so this slice can claim it.
- **No export-surface change.** The 9 declared-but-
  unexported functions stay excluded (Clause 8); this
  contract does not widen the version script or the ABI.
- **No performance claim.** Nothing here asserts that an
  adoption would be faster, smaller, or more stable. The
  roadmap bounds the claim itself: an allocator "can help
  Aesir and its build tools with startup, temporary
  allocations, fragmentation, and stability, but it
  cannot by itself make an unsupported compiler, driver,
  operating system, or model architecture work"
  (roadmap line 16, per the MA7 recon verdict).

## 6. Owed gates register

Nothing below is closed by this contract. Each gate has
its named blocker evidence and its named unblock owner.

| Gate | State | Unblock |
|---|---|---|
| Runnable aarch64 Aesir engine | BLOCKED - full-engine source build fails exit 1, 30 errors: MAX absent on aarch64 (Aesir `pixi.toml` is `linux-64` only, `max >=26.5`) and stdlib `InlineArray` skew (source imports it from `std.collections`; installed Mojo 1.1.0 does not provide it there); prebuilts x86-64 only, box64 exit 255 (INC-L003-01/02/03) | An aarch64 MAX build, or an upstream Aesir build configuration excluding the MAX/CUDA modules for CPU-only targets, plus stdlib alignment - on Aesir's own road, not this repo's |
| Qwen3-1.7B Q4_K_M model placement | OWED - model absent from the Pi; checkout `model.gguf` files are 24-byte stubs (INC-L003-04) | Model placed on a device by a legitimate route **at Volmarr's word**, with its hash recorded; the L-007 protocol then executes unchanged |
| Canonical Aesir checkout | OWED - eight checkouts diverge (`core/mimir_well.mojo` md5 differs across c2 / c10work / aesir-finish-line) (INC-L003-07) | One checkout designated canonical before any source-level integration patch is proposed |
| Aesir unpause | CLOSED by Volmarr's word, 2026-12-06 | **Volmarr's word alone.** No clause of this contract, and no proof produced under it, unpauses Aesir or substitutes for that word |
| Class G measurement | UNMEASURED - no device backend on this Pi has reported a G figure (INC-L002-03) | A supported device whose backend reports G in its own accounting, during a Section 5-protocol run |

Until the first four gates open, the executable half of
this contract remains what it is today: the L-003 probe
pattern (`tests/mojo/test_l003.mojo`), which proves the
B1+B2 adoption shape in Aesir's idiom at binding grade -
and proves nothing about Aesir itself.

## 7. Sources

- `docs/PHASE_12_AESIR_BOUNDARY_WIRING.md` (L-003) - the
  boundary as found; all Section 1 quotations.
- `docs/PHASE_12_MEMORY_SEPARATION_TAXONOMY.md` (L-002) -
  the W/C1/C2/G/R taxonomy and single-class rule.
- `docs/PHASE_12_EXIT_EVIDENCE.md` (L-009) - Phase 12
  exit NOT MET; the 4-symbol fresh verification.
- `docs/MimirAlloc_Research_and_Development_Roadmap.md`
  lines 16, 58, 264, 527 - the claim bounds, the
  integration-proven definition, the exit-gate shape,
  and the definition of done.
- MA7 recon verdict, 2026-12-19 (workers W09, W10) -
  the cross-checked extraction record behind this
  contract's citations.

*End of MA7-S2. Deliverable: this document only. Aesir
stays paused; no integration is claimed; the contract
stands ready for the day the gates in Section 6 open.*
