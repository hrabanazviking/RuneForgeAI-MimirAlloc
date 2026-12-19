# MA8-W10 — Workload C: Arena-Pattern Fill-to-Cap (slice MA8-S3)

Source: `tests/perf/bench_ma8_wl_arena.c`. Governing documents:
`MA8_W3_METHODOLOGY.md` (methodology v1), `MA8_W7_HARNESS_DESIGN.md`
S6/S8 (file layout + workload interface), `MA8_W1_REPO_API_MAP.md`
(re-grounded on origin/main, see below). This file is the workload's
slice document (W7 S8.3: constants and columns are declared here).

## Arena situation — verified from disk (origin/main 6e327086500ea8aa1cd0850d82373f3cd6ffab7b)

- Public header `include/mimir_alloc.h` on origin/main declares the
  malloc family only (malloc/free/calloc/realloc/reallocarray/trim/
  aligned_alloc/posix_memalign/memalign/valloc/pvalloc/usable_size/
  stats_snapshot v1). **No arena create/alloc/free, no per-arena
  budget.**
- The only "arena" surface in `src/`: Z-037 CCD-locality arenas
  (`mimir_arena_snapshot`, `mimir_arena_current`, MIMIR_ARENA_CCD
  builds only) — locality shards with a stats snapshot; they allocate
  nothing and enforce nothing.
- The ONE real cap: **Z-079 Phase-9 soft budget over Q-MAPPED**
  (internal, `tests/core/mimir_budget_z079.h`, `docs/Z13_BUDGET_Z079.md`,
  decision D-014): `mimir_budget_set_mapped_bytes` /
  `mimir_budget_get_mapped_bytes` / `mimir_core_budget_failures`
  (Q-REFUSED-BUDGET). Projected = Q-MAPPED + new_length; equality
  admitted; over budget -> reclaim releasable retained spans / the
  mapping pool, then refuse with exactly NULL, counted once in
  Q-REFUSED-BUDGET, disjoint from alloc_failures. Reuse grows nothing
  and is served regardless; frees are never gated.

So this workload is an **arena-pattern over the public ops** (W7
S8.4 rule 1: bulk-allocate a generation, use it, bulk-free it at
generation end = the arena reset pattern) with the Z-079 budget as
its cap. No shim arena exists in the code: a workload-side cap
counter would measure the shim, not MimirAlloc.

## API-GAP FINDING (for the campaign / MA5 enforcement-hooks line)

The original arena spec's per-arena cap probes are **blocked** on an
interface that does not exist in this tree. What the probes need,
exactly:

```c
typedef struct mimir_arena mimir_arena_t;
mimir_arena_t *mimir_arena_create(size_t cap_bytes);   /* per-arena Q-MAPPED-equivalent cap */
void  *mimir_arena_alloc(mimir_arena_t *, size_t);     /* NULL iff arena cap would be exceeded */
void   mimir_arena_reset(mimir_arena_t *);             /* bulk-free the generation */
void   mimir_arena_destroy(mimir_arena_t *);
int    mimir_arena_stats(mimir_arena_t *, struct mimir_arena_stats *); /* live/mapped/cap/refusals per arena */
```

Until such a surface (or an MA5 equivalent) lands, the cap probes in
the .c file run against the process-global Z-079 budget — the
strongest cap this allocator actually has — and per-arena accounting
is reported as an open gap, not simulated.

## Workload parameters (all CLI, all printed into `workload_params`)

`--cap-mb` (REQUIRED, the Z-079 budget for the fill phase),
`--gen-blocks` (48), `--generations` (40), `--max-live` (8192 slots),
`--ops-budget` (2000000), `--sample-every` (10000 claim runs;
methodology S3.3), `--seed` (splitmix64), `--backend
mimiralloc|system`, `--repetition-index`, `--repetitions-planned`,
`--allocator-commit`, `--benchmark-commit`, `--smoke` (tiny preset).
Size mix (declared constant of the workload): 40% small classes
(16..1024 B, span path), 40% 2049..65536 B, 20% 256 KiB..2 MiB
(large/mapping path). Touch policy: first+last byte, outside the
timed region. Op types: alloc, free only. Threads: 1.

## Extra CSV columns (methodology S6.2 append rule)

After the common columns: `budget_bytes,budget_failures,
retained_ratio_proxy,empty_span_ratio_proxy,mapped_over_live_proxy,
phase_name`. `frag_ext` / `largest_free_block_bytes` are EMPTY:
Metric A is FRAG_UNSUPPORTED for this allocator (no
largest_free_block exists; methodology S0/S3.4) and is never
estimated. The three `*_proxy` columns are the W12-named proxies
(retained = bytes_cached/bytes_mapped; empty-span = sum
span_empty_spans / sum span_total_spans; mapped_over_live =
bytes_mapped / (live_span_bytes+live_mapping_bytes)) — labelled
proxies in the header line itself, never relabelled frag_ext.

## Cap probes (correctness; mimir leg; run before the fill phase)

`at_cap` (projected == budget admitted, mapped <= budget),
`one_byte_over` (projected == budget+1 -> NULL, Q-REFUSED-BUDGET +1
exactly, alloc_failures unchanged), `large_over` (256 MiB at a small
budget -> same honest refusal), `small_span_over` (fresh-span small
alloc at zero headroom -> same), `reuse_at_cap` (reuse-served alloc
at zero headroom -> succeeds, no refusal counted), `usable_after`
(contents intact, calloc zeroed, realloc grow ok,
`mimir_core_metadata_check()==0`). Plus a continuous invariant,
checked at every sample: `bytes_mapped <= budget` whenever a budget
is set. Any failure prints `probe_<name>: FAIL` with the evidence
values, lands in the CSV trailer and the summary flags, and the
process exits 2. That is a BUG report, not a workload failure.

## Smoke vs campaign

`--smoke` = smallest caps, proves header + CSV + summary emission and
the probe lines. Campaign repetitions (>=3, fresh processes, A/B
interleaving) belong to run-ops (W14); this slice runs smoke only.
