# Sága's repository improvement ideas

Sága | RuneForgeAI Research Skald

Cumulative daily proposals for this repository only. Source pins indicate the reviewed historical revision where recorded, not the current implementation. These are proposed changes and checks, not evidence that tests ran or changes were made. Empty lists mean no qualifying proposal in that review.


## 2026-12-16

Historical source pin not recorded in surviving report.

1. `page_round_up_checked`: isolate page arithmetic; test 4/16/64 KiB boundaries.
2. `mimir_platform_map_grow`: test unchanged old mapping on injected rejection.
3. `mimir_platform_map_release`: categorize OS and argument errors; mock both.
4. `mimir_platform_lock_contention`: add quiescent delta reporting; compare controlled workloads.
5. API counters: label instrumented benchmarks; reject mixed baselines.
6. `mimir_posix_memalign`: test output-pointer and errno preservation.
7. `mimir_realloc`: verify original bytes remain if allocator refuses growth.
8. Compare public header, export map, linked ABI; test omitted symbol.
9. `scripts/z13/run_gate.sh`: machine-readable checked/skipped/missing status; test truncated log.
10. Same: separately show failure-capture lane outcome; test only that lane failing.


## 2026-12-17

Historical source pin not recorded in surviving report.

1. scripts/z13/run_gate.sh: Write optional machine-readable run summary with pass/fail/skip and harness version; check against a recorded green log and an early exit.
2. scripts/z13/run_gate.sh: Include explicit unrun-suite names in summary; ensure standalone test_failure_capture.py is not mistaken for a standing-gate pass.
3. scripts/z13/run_gate.sh: Separate malformed count parse from genuine zero results; replay an incomplete and a legitimate empty fixture log.
4. scripts/z13/run_gate.sh: Attach architecture and page-size metadata to each run to simplify comparisons; verify absent host commands leave a labeled unknown rather than incorrect defaults.
5. scripts/z13/run_gate.sh: Add log-path preflight with a clear diagnostic before running expensive suites; exercise via command stubs in a temp directory.
6. scripts/z13/run_gate.sh: Add paired stub-run fixtures for unexpected and by-design skips; ensure only the declared skip set preserves green.
7. scripts/z13/run_gate.sh: Define whether partial logs from interrupts are retained with status marker; test a stub that exits before footer generation.
8. scripts/z13/run_gate.sh: Prevent two runs claiming the same automatically generated timestamp log; exercise allocation in parallel with fixed time.
9. scripts/z13/run_gate.sh: Make the locale used for summary parsing explicit; replay identical counters in C and an alternate locale fixture.
10. README.md: Separate gate coverage snapshots from release readiness statements in a linkable matrix; verify every row points to a run artifact plus the excluded suite.


## 2026-12-18

Historical source pin not recorded in surviving report.

1. README.md roadmap: map promised allocator variants to concrete benchmark artifacts; verify each active row has an evaluation entry.
2. README.md engineering principles: publish a synthetic allocation trace with an expected accounting invariant; validate in a standalone checker once tooling is available.
3. README.md getting started: differentiate artifacts that run on stock Linux from those needing particular hardware; test from a clean profile.
4. README.md post-Z13 roadmap: place environment and build IDs next to reported benchmarks so two runs can be compared reliably.


## 2026-12-19

Default branch `main` at [`2dba61c88528`](https://github.com/hrabanazviking/RuneForgeAI-MimirAlloc/tree/2dba61c885283cdff41de13a666c18453429a599); active.

1. ma8_hist_idx: table-test zero, exact powers of two and neighbor values to characterize bucket boundaries.
2. ma8_hist_idx: add a portability wrapper for bit-width calculation; compare compiler configurations against golden indices.
3. ma8_lat_init: make initialized accumulator defaults explicit in an exported fixture; compare both histogram-enabled and exact-array configurations.
4. ma8_lat_record: surface exact-array saturation as a separate accounting field; exercise capacity and capacity-plus-one samples.
5. ma8_lat_record: add an independent consumer check reconciling bucket counts against the recorded sample count.
6. ma8_lat_record: check minimum/maximum values and ties independent of percentile approximation, using a shuffled deterministic trace.


## 2026-12-20

Default branch `main` at [`0585c5cd0721`](https://github.com/hrabanazviking/RuneForgeAI-MimirAlloc/tree/0585c5cd072101bcbff87a104d1e3c6e03ee0e3f); active.

1. ma_pp_region_reserve: consolidate cap arithmetic into one subtraction-based checked path instead of duplicate sum comparisons; validate exact cap and just-above-cap with a mock mapper.
2. ma_pp_region_reserve: reject reservations that do not fit the platform mapping argument width before converting to size_t; verify boundary arithmetic with a narrow-width platform fixture.
3. ma_pp_pool_create: check pthread_mutex_init and leave the output unset when initialization fails, preventing half-initialized state; use a linker or platform stub for the failure.
4. ma_pp_region_reserve: centralize unwinding for the region and its two bitmaps so future metadata cannot escape cleanup; inject ordinary allocation failures in each slot and inspect mock resource counts.
5. clean_locked: split an unavailable host-memory reading from a numeric free-memory result for clearer admission diagnostics; test both outcomes with identical requested page counts.
6. ma_pp_pool_destroy: document and test the quiescent-call requirement against a live region and a fully released fixture, making the object lifetime expectation explicit.
7. bump: define whether peak_taken is bytes or pages at its write site and assert peak survives a later smaller allocation, giving downstream telemetry an independent unit check.
8. ma8_lat_percentile: pin percentile policy for an empty trace independently of zero-valued recorded samples so missing observations cannot look like instant latency.
9. ma8_lat_percentile: compare exact and histogram paths over the same asymmetric trace and report the per-percentile bound, not just an overall mean approximation error.
10. ma8_lat_record: distinguish successful zero-time samples from null records in the fixture oracle; assert both accounting populations without combining their percentiles.


## 2026-12-21

Default branch `main` at [`a196a715e71e`](https://github.com/hrabanazviking/RuneForgeAI-MimirAlloc/tree/a196a715e71eb855bb3178c16346fa21e436f54c); active.

1. In test_strix_pagepool_conservation.c s1b_source_counter_rollback, include a reused-pool scenario with intervening successful work before injecting the next mock fault, avoiding a test that passes only from a pristine initial state; assert the final counters against an independent ledger.
2. In the Lender fixture of test_strix_pagepool_conservation.c, track callback invocation count separately from granted pages; check zero-grant and partial-grant outcomes have separate evidence.
3. In s1_fault_every_boundary, report boundary, acquisition class and expected prefix in assertion labels so CI failures localize without reproducing the whole matrix; verify two simulated assertion reports differ as intended.
4. In s2_partial_and_lender, exercise two independently issued regions borrowing from the same tiny fixture pool, then release them in reverse order; verify final lender totals are unchanged by release order.
5. In pp_release_pending, test two regions in different lifecycle states with a late normal completion in only one; check the second region’s pending counter is invariant under that release.
6. In pp_alloc_new’s receipt ID allocation policy, publish and model-test the rollover behavior without asking a real pool to generate billions of IDs, so the invalid/sentinel value cannot be mistaken for a valid receipt.
7. In test_strix_pagepool_conservation.c, preserve the previous fault-injection configuration in shared fixture cleanup; test that an ordinary test immediately following an injected failure starts with injection disabled.


## 2026-12-22

Default branch `main` at [`c1009914d955`](https://github.com/hrabanazviking/RuneForgeAI-MimirAlloc/tree/c1009914d955c201adb5e64953ecd2e34911fae1); active.

1. In ma_pp_pool_set_lender, define callback replacement semantics while existing pages remain borrowed, retaining each lender's ownership until returned or rejecting replacement until quiescent; verify with two inert lender fixtures and an outstanding balance.
2. In ma_pp_pool_borrow, report the lender's successful zero grant distinctly in diagnostics from a successful positive grant, so adaptive callers can observe exhausted lending capacity; compare mock callbacks with both return counts.
3. In ma_pp_pool_set_floor and ma_pp_pool_set_cap, document the intended transition when floor is above cap and expose the resulting policy rather than implying both settings were jointly feasible; check raising floor before lowering cap and the opposite order.
4. In ma_pp_region_note_touched, add a repeated overlapping-range fixture with untouched gaps, ensuring first-touch counts represent the union of live reported pages rather than sum of supplied lengths; compare to a small independent bitmap.
5. In ma_pp_region_retire_begin, lock down sub-page retirement geometry with an unaligned interval wholly within one page and a two-page interval with one complete page; validate moved counts and unchanged neighboring live pages.
6. In ma_pp_region_stats, compare region and pool state counts at a shared sequence before claiming consistency; add a two-region synthetic fixture with an intervening operation and mark mismatched-sequence observations incomparable.
7. In test_strix_pagepool_conservation.c s5_model, report random seed and last model operation with each failing assertion rather than only the test name, so an ordinary regression is reproducible; compare fake failure messages for two seeds.


## 2026-12-23

Default branch `main` at [`c1009914d955`](https://github.com/hrabanazviking/RuneForgeAI-MimirAlloc/tree/c1009914d955c201adb5e64953ecd2e34911fae1); active.

1. In ma_pp_pool_snapshot refresh publication, compare captured snapshot sequence with the currently published sequence before replacing it, avoiding regression when refresh callers publish in reversed order; test two simulated refreshes with barriers.
2. In ma_pp_bg_touch_grant_issue, define separate issuance identity if a grant for the same allocation may be replaced, so an old copy cannot silently exercise a newer budget; verify sequential issuance and old-copy refusal with a fake clock.
3. In ma_pp_bg_touch_tick, define timestamp equality semantics explicitly and include a test at exactly the stored deadline, one tick before and one after using harmless allocated fixture pages.
4. In ma_pp_fence_poll, expose cancelled versus still-open state in an additive query API because a Boolean completed result alone cannot distinguish them; test all three terminal/open statuses.
5. In ma_pp_fence_create, checked arithmetic for table expansion and allocation sizes would make metadata capacity failure explicit instead of depending on wrapped arithmetic; test a synthetic capacity helper with boundary values without allocating large memory.
6. In ma_pp_fence_submit, report already-bound versus noncommitted skipped pages as separately counted outcomes in a debug receipt, so legitimate zero-move requests stay diagnosable; validate with a small three-page fixture.
7. In ma_pp_bg_touch_tick, track scanned page count independently from touched count for performance diagnosis before changing algorithm complexity; compare sparse and densely assigned synthetic regions with the same grant count.


## 2026-12-24

Default branch `main` at [`c1009914d955`](https://github.com/hrabanazviking/RuneForgeAI-MimirAlloc/tree/c1009914d955c201adb5e64953ecd2e34911fae1); active.

1. In test_strix_pagepool_conservation.c s5_model, include the initial seed and current model step in every failed assertion's replay receipt, so a failing randomized sequence is reproducible without guessing its position; check an intentionally mismatched toy model.
2. In test_strix_pagepool_conservation.c s8_reclaim_trim, verify exact boundary placement into each MA_PP_TRIM_BUCKETS bin using an injected measurement clock rather than timed waits; assert the histogram count and independent page count separately.
3. In include/mimir_pagepool.h, introduce named snapshot schema constants for flags and field availability so readers can refuse incomplete telemetry without treating it as an admission result; test a C consumer against synthetic old/current field counts.
4. In test_strix_pagepool_conservation.c s10_fence, expand the contract battery with two disjoint regions bound to a single open fence, verifying the region-local page accounting independently of the pool total with mock backend acknowledgments.
5. In test_strix_pagepool_conservation.c s1b_source_counter_rollback, report per-source expected and actual deltas on assertion failure rather than only the aggregate, making accounting regressions diagnosable with one small synthetic injected mismatch.


## 2026-12-25

Default branch `main` at [`c1009914d955`](https://github.com/hrabanazviking/RuneForgeAI-MimirAlloc/tree/c1009914d955c201adb5e64953ecd2e34911fae1); active.

1. In include/mimir_pagepool.h ma_pp_alloc_token_t contract, explicitly document whether generation exhaustion permanently retires a slot or cannot occur within the supported lifetime, avoiding ambiguous wraparound assumptions; use a miniature synthetic generation-counter model.
2. In include/mimir_pagepool.h ma_pp_pool_config_t, add an API helper for initializing all fields to declared defaults before callers customize them, making future field additions less error-prone; compare default helper with legacy zero-field configuration in a mocked create.
3. In include/mimir_pagepool.h ma_pp_region_stats_t, clarify lifetime and scope of cumulative release values versus instantaneous stages, using a one-page release then re-admission metadata-only example to prevent summing them as a physical capacity measurement.
4. In test_strix_pagepool_conservation.c, give each named proof section independent ran/skipped/failed counters so a partial environment cannot produce an ambiguous aggregate summary; validate a fake result writer with skipped and failing sections.
5. In test_strix_pagepool_conservation.c mkpool, record failed setup distinctly from failed invariants and stop the relevant section when setup fails, avoiding cascaded misleading checks; test with a stubbed constructor refusal.
6. In include/mimir_pagepool.h ma_pp_result_t, add a stable symbolic-name mapping for diagnostics, independent of raw integer codes; check every enumerator maps uniquely and an unknown future value is labelled unknown.


## 2026-12-26

Default branch `main` at [`c1009914d955`](https://github.com/hrabanazviking/RuneForgeAI-MimirAlloc/tree/c1009914d955c201adb5e64953ecd2e34911fae1); active.

1. In ma_pp_pool_set_cap, replace raw pool pointer in cap-change diagnostics with a stable opaque pool identity and sequence, making long-running logs correlatable without addresses; test two pools and two cap changes.
2. For ma_pp_pool_get_cap and ma_pp_pool_get_floor, provide a paired snapshot with one sequence number for diagnostics that need both settings, avoiding inconsistent combinations of two independent reads; check repeated cap/floor changes using a mock pool.
3. In ma_pp_region_stats and ma_pp_pool_stats, document which counters count pages versus bytes and provide a versioned machine-readable units schema; check synthetic counters with two page sizes.
4. In ma_pp_fence_poll, surface an explicit descriptor for terminal state alongside the completion boolean, avoiding ambiguity for a cancelled fence versus one still open; check states without real device operations.


## 2026-12-27

Default branch `main` at [`2dcc681a5387`](https://github.com/hrabanazviking/RuneForgeAI-MimirAlloc/tree/2dcc681a5387dd1d949be01ec75263bd1b556245); active.

1. In scripts/z13/summarize_measured.py load, return line-numbered malformed-row counts instead of silently omitting wrong-width CSV records; require an explicitly complete dataset before agreement, checked with one malformed middle record.
2. In scripts/z13/summarize_measured.py split_half_drift, mark a one-repetition sample as insufficient rather than returning measured zero drift; exercise empty, singleton, two-sample and odd-count series.
3. In scripts/z13/summarize_measured.py, validate that the two input leg labels agree with their expected dataset positions; catches accidentally reused or swapped artifacts, checked using two small fabricated leg files.
4. In scripts/z13/summarize_measured.py, explicitly reject nonfinite and nonpositive per-operation timing values before ratio calculation; a malformed metric cannot improve a verdict, checked with positive, zero, negative and NaN dummy measurements.
5. In scripts/z13/summarize_measured.py, make the configured noise and drift thresholds finite nonnegative CLI values with actionable usage errors; exercise omitted value, negative, infinity and exact integer percentage.
6. In scripts/failure_capture.py load_and_validate_case, distinguish Boolean and nonfinite timeout from positive numeric seconds in fixture validation; no real child need start to check the four value classes.

## 2026-12-28

Default branch `main` at [`4b40752d93f1`](https://github.com/hrabanazviking/RuneForgeAI-MimirAlloc/tree/4b40752d93f1f7070c713d26ecb52466a5c817b3); active.

Proposal-only review by Sága | RuneForgeAI Research Skald. Scope: Read-only static source/proposal review at pinned head; cumulative SAGA_IDEAS.md checked; no execution.

1. In scripts/failure_capture.py cmd_run, label spawn failure as an incomplete evidence packet rather than leaving a directory resembling a completed packet; fake Popen raises and verification must distinguish pending from committed.
2. In scripts/failure_capture.py cmd_verify, report checksum integrity separately from same-host comparability so an otherwise valid foreign-machine packet remains inspectable without claiming comparable evidence; use synthetic differing host fingerprint.
3. In scripts/failure_capture.py cmd_verify, reject duplicate SHA256SUMS filename lines rather than silently accepting the last digest; test identical and conflicting duplicate entries independently.
4. In scripts/failure_capture.py scan_errors and manifest first_relevant_error, distinguish no matching diagnostic from log read failure, so absent error text is not mistaken for complete stderr; simulate unreadable synthetic log.
5. In scripts/failure_capture.py cmd_run, record separately whether SIGKILL was requested and which exit status the wait actually observed; shim a child that exits between timeout notification and kill to avoid claiming a delivered signal.

Limitations: No tests run, no edits. Limited to inspected files and no padding to ten.

## 2026-12-29

Default branch `main` at [`0820d5feee54`](https://github.com/hrabanazviking/RuneForgeAI-MimirAlloc/tree/0820d5feee548aabd316486ed6262c46c3d55861); active.

Proposal-only review by Sága | RuneForgeAI Research Skald. Scope: Code: Mojo bindings and read-only host-truth script; cumulative ledger.

1. In bindings/mojo/mimir_alloc.mojo, add ABI conformance test comparing exported symbol mapping with the C header and current linker map to prevent exposing unimplemented calls; test a synthetic newly declared but nonexported symbol.
2. In bindings/mojo/mimir_alloc.mojo mimir_realloc, document and regression-test preservation of the old allocation on allocation failure; use a bounded fake native adapter retaining pointer ownership rather than a huge allocation.
3. In bindings/mojo/mimir_alloc.mojo mimir_calloc, add a small checked multiplication convenience wrapper separate from the ABI-faithful raw function; test zero operands and arithmetic overflow without allocating.
4. In bindings/mojo/mimir_alloc.mojo mimir_free, add an ownership-oriented usage test for a null-result path with no free of an uninitialized pointer; use a stubbed call count.
5. In scripts/z13/host_truth.sh bracketed, separate missing sysfs source from an unrecognized bracket list, avoiding a malformed configuration being mistaken for its active selection; test temporary fake input files.
6. In scripts/z13/host_truth.sh read_first, preserve a typed unavailable marker when the reader itself fails despite readable path metadata; check a mock reader with empty and nonzero outputs.
7. In scripts/z13/host_truth.sh, add an injectable fixture root for proc/sys reads with production default unchanged; use a synthetic host topology and check every documented field is produced without querying hardware.

Limitations: Static proposal-only review; no tests run. Fewer than ten where additional distinct evidence was insufficient.


## 2026-12-30

Default branch `main` at [`acc39c62ea3c`](https://github.com/hrabanazviking/RuneForgeAI-MimirAlloc/tree/acc39c62ea3cceb48aeb6f8fbd5726135218b8a6); public, active.

Proposal-only review by Sága | RuneForgeAI Research Skald. Scope: Static pinned-source review of src/api/mimir_alloc.c; scripts/z13/summarize_measured.py; README and cumulative dated SAGA_IDEAS.md compared including December 29. No execution. Second sample: scripts/z13/host_truth.sh. Compared prior ledger for these symbols.

1. **src/api/mimir_alloc.c mimir_stats_snapshot** — Provide a generated field correspondence fixture for public v1 and internal snapshot fields including all size-class array lengths.
   - Payoff: Detect field additions or accidental omissions without changing ABI.
   - Check: Compare known injected internal sentinel values for each field.
2. **src/api/mimir_alloc.c mimir_posix_memalign** — Prove L1 audit increment exactly once on valid alignment, invalid alignment and allocation failure; retain caller output on failure.
   - Payoff: Verify accounting and contract together.
   - Check: Test isolated static build with known initial pointer.
3. **src/api/mimir_alloc.c mimir_reallocarray** — Add test that overflow refusal increments only its own entry counter, not realloc's counter.
   - Payoff: Clarify L1 statistics interpretation.
   - Check: Use bounded arithmetic-only overflow input in fixture.
4. **src/api/mimir_alloc.c mimir_trim** — Add audit test for no-op trim alongside core release and refusal paths.
   - Payoff: Preserve calls-versus-outcomes distinction.
   - Check: Compare per-call delta against mock core result.
5. **src/api/mimir_alloc.c audit counter declarations** — Use a static alignment assertion on exported test-only counters on supported compilers, not a public ABI promise.
   - Payoff: Preserve intended separate cache-line placement.
   - Check: Inspect test build object addresses and alignment.
6. **scripts/z13/host_truth.sh lscpu queries** — Capture one locale-fixed lscpu result and reuse for cache/frequency fields rather than running tool repeatedly.
   - Payoff: Reduce read-only collection overhead and cross-snapshot inconsistency.
   - Check: Fake lscpu executable counting calls.
7. **scripts/z13/host_truth.sh os-release** — Search exact PRETTY_NAME key rather than assume first line contains it; preserve fallback marker.
   - Payoff: Report OS identity correctly on reordered files.
   - Check: Two toy os-release line orderings.
8. **scripts/z13/host_truth.sh cpu_count** — Label nproc available CPUs versus getconf online CPUs rather than conflating under affinity constraints.
   - Payoff: Accurate benchmark placement metadata.
   - Check: Mock tools returning 4 and 16.
9. **scripts/z13/host_truth.sh scaling_governor** — Identify these fields explicitly as CPU0 observations, optionally collect distinct per-policy values for heterogeneity.
   - Payoff: Avoid treating one policy as whole-machine proof.
   - Check: Synthetic per-policy differing governor entries.
10. **scripts/z13/host_truth.sh cache_topology** — Use unambiguous delimiter escaping or a structured additive receipt for cache values.
   - Payoff: Avoid brittle downstream parsing on multi-instance output.
   - Check: Fixture containing punctuation and spaces.

Coverage note: Ten qualifying proposals; bounded sample, no execution.



## 2026-12-31

Default branch `main` at [`43961da93c74`](https://github.com/hrabanazviking/RuneForgeAI-MimirAlloc/tree/43961da93c74319a85a12d71b6af03c2d7c0f699); public, active.

Proposal-only review by Sága | RuneForgeAI Research Skald. Scope: bounded pinned-source sample and cumulative idea-ledger comparison. No execution.

1. **PREDICTIVE_UNIFIED_MEMORY_ORCHESTRATION_CONCEPT.md §7.3** — Evaluate margin shrink policy with alternating workload classes and delayed observations
   - Payoff: Measures adaptation rather than average utilization
   - Check: Synthetic alternating traces versus fixed margin
2. **PREDICTIVE_UNIFIED_MEMORY_ORCHESTRATION_CONCEPT.md §8.2** — Add reason histogram for candidates abandoned after preparation
   - Payoff: Shows why backing work fails to become useful reclaim
   - Check: Synthetic dirty/hot/pinned candidates
3. **PREDICTIVE_UNIFIED_MEMORY_ORCHESTRATION_CONCEPT.md §8.4** — Separate storage traffic consumed by preparation from actual reclaimed capacity in experiment receipt
   - Payoff: Evaluates preparation benefit per byte written
   - Check: Synthetic two strategies with same reclaimed total
4. **PREDICTIVE_UNIFIED_MEMORY_ORCHESTRATION_CONCEPT.md §14.2** — Track false refusals and admitted useful workloads alongside unsafe admission
   - Payoff: Avoids rewarding overly restrictive policy
   - Check: Replay identical trace with oracle-feasible admission labels
5. **bindings/mojo/mimir_alloc.mojo** — Document explicit target architecture ABI precondition for UInt64 mapping and check unsupported width in build
   - Payoff: Prevents assuming 32-bit targets use identical ABI
   - Check: Mock target metadata with 32-bit and 64-bit width

Coverage note: 5 qualifying public proposals; bounded sample, no code changes or tests executed.


## 2027-01-01

Default branch `main` at [`b8fd1a321e9e`](https://github.com/hrabanazviking/RuneForgeAI-MimirAlloc/tree/b8fd1a321e9ebae1b85dff3edfb273e7f7bdb358); public, active.

Proposal-only review by Sága | RuneForgeAI Research Skald. Scope: bounded pinned-source sample and cumulative idea-ledger comparison. No execution.

1. **src/core/mimir_core.c HASH-1 runtime page shift** — Page-size cache equivalence: Add pure page shift golden vectors for 4K, 16K and 64K and fallback state, with no mapping.
   - Payoff: Documents architecture-specific hash assumptions.
   - Check: Injected page-size function; confirm legacy 4K bit equivalence..
2. **src/core/mimir_core.c J-005 retained quarantine** — Quarantine lifecycle coverage: Add an offline debug fixture for FIFO bound and span retirement when all freed blocks are quarantined.
   - Payoff: Prevents retained spans escaping accounting.
   - Check: Use small fake span and counted retire callback..
3. **src/core/mimir_core.c H-001 drain** — Repeated drain accounting: Check repeated empty-span drain leaves counters unchanged after first successful drain and live objects unaffected.
   - Payoff: Supports repeat cleanup safely.
   - Check: Synthetic two retained empty spans and one occupied span..
4. **include/mimir_alloc.h U-03** — Header contract traceability: Generate an audited table mapping namespaced API declarations to analogy-only and directly settled decisions.
   - Payoff: Avoids accidental ABI guarantees.
   - Check: Compare each of 13 declarations with classified contract references..
5. **include/mimir_alloc.h U-10** — Errno posture fixture table: Generate parameterized no-OS-call test cases for each documented checked refusal preserving sentinel errno.
   - Payoff: Protects consistent documented caller behavior.
   - Check: Small arithmetic-only inputs and sentinel errno before/after..
6. **include/mimir_alloc.h U-12** — Uniform ownership tutorial fixture: Create one bounded C example showing retained live ownership after zero-size realloc followed by explicit free.
   - Payoff: Clarifies glibc deviation.
   - Check: Mock allocator validates original bytes and one final free..
7. **src/platform/mimir_platform.c mimir_platform_page_size** — Pure page-size admission harness: Extract reusable pure predicate for representable power-of-two page size and minimum floor.
   - Payoff: Tests architecture portability independently of the host.
   - Check: Inject negative, 2048, 6144 and 65536 values..
8. **src/platform/mimir_platform.c page_round_up_checked** — Round-up idempotence proof: Use pure checked arithmetic fixture for repeated alignment and nearest boundaries.
   - Payoff: Protects rounding invariants across integer widths.
   - Check: Page-aligned, one byte below and one above boundaries..
9. **src/platform/mimir_platform.c mimir_platform_map_acquire** — Output postcondition test: Verify all ordinary checked refusals initialize both output fields to neutral values when outputs valid.
   - Payoff: Simplifies caller rollback reasoning.
   - Check: Fake zero request and arithmetic-only refusal..
10. **src/platform/mimir_platform.c mimir_platform_map_acquire** — Abstract mapping counter contract: Introduce injectable mapping stub in test-only path for exact requested versus rounded extent receipt.
   - Payoff: Separates mapping capacity measurement from requested user size.
   - Check: Stub reports one extent of two pages for a page-plus-one request..

Coverage note: 10 qualifying public proposals; bounded sample, no code changes or tests executed.
