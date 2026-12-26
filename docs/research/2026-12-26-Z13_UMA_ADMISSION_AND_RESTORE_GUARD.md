# Z13 UMA admission and restore-worker guard

**Author:** Véyrúnn Mímisdóttir / RuneForgeAI technical counsel  
**Date:** 2026-12-26 | **Priority:** P0 | **Status:** proposed, not implemented  
**Owner:** MimirAlloc platform/arena and external inference admission consumers. Baseline main c1009914d955c201adb5e64953ecd2e34911fae1.

## 1. Findings and boundaries

The December Z13 briefing identifies upstream APU GTT-limit accounting work as a research lead, not proof of a fix for Purpleraider's SVM restore-worker lockups. See [briefing](https://github.com/hrabanazviking/RuneForgeAI-ASUS-z13-Linux-Fixes/blob/885c880730ab1c386490286994230dc128605098/research/2026-12-26-local-ai-inference.md). Before relying on a kernel patch, identify the actual stable/backported commit in the installed distribution and confirm its accounting semantics. Do not change firmware, kernel, UMA allocation reservation or deployed caps in this task.

Current repository surfaces inspected:

- [include/mimir_arena.h](../../include/mimir_arena.h): positive caps; projected mapped cost includes live/retained/pooled mappings and outstanding claims. Equality permitted, cap zero forbidden. The arena mutex precedes the core lock.
- [src/platform/mimir_platform.h](../../src/platform/mimir_platform.h): L6 is the only OS-specific layer. Do not read Linux files inside generic allocator code or allocate in allocator hooks.
- [tests/core/test_ma5_admission.c](../../tests/core/test_ma5_admission.c): already tests arena isolation, exact refusal counts, reuse at cap, and shed-then-rejudge. Preserve this behavior.
- [decision ledger](../DECISION_LEDGER.md) is append-only; do not invent adopted decisions. The new policy must be opt-in for GPU-aware consumers; ordinary heap allocator semantics/ABI must not change.

A GPU mapping, GTT accounting, VRAM reporting, process RSS and host RAM availability may overlap physically on this APU. Never sum them as independent physical consumption. Pool *limits* and free capacity are different facts. Even abundant MemAvailable does not establish healthy KFD progress.

## 2. Proposed architecture

- Platform sampler: asynchronously read /proc/meminfo, memory PSI, optional cgroup memory.current/max/events, and the matching GPU's DRM sysfs counters (e.g., mem_info_gtt_total/used and mem_info_vram_total/used only when exported). Resolve the physical device by PCI identity, not card0. Record source, units, monotonic time, boot/device generation, actual availability. Validate bounded read, decimal conversion, overflow and kB-to-byte conversion; absent data is unknown, not zero. Document which ranges overlap. KFD trace/log observer should run out of process with read-only permissions, bounded buffer, dedupe by boot ID + monotonically advancing log cursor, and explicit unavailable status. No elevated access by default; no shell injection, no hot-loop polling.
- Admission coordinator: one per physical shared-memory domain across agreed workers. Combine host available minus reserve, device free, cgroup remaining where applicable, configured physical cap headroom and any other independently required constraint using minimum, never sum. Each constraint is measured net available at a documented sample; outstanding unpublished claims MUST be charged once in each relevant constraint, not counted again once reconciled with measured consumption. Block new GPU growth on missing/stale required telemetry, sequence rollback, future timestamp or device generation change.
- Under one coordinator lock, validate the sample, calculate projected full mapping/workspace/KV-growth/rollback cost, reserve unique claim before allocation. Existing arena budget remains an independent constraint; compose without reversing arena/core locking. Allocation happens outside locks. On failure/cancellation release claim once; on successful allocation keep it until accounting reconciliation or confirmed free. Never free a foreign pointer or revoke a live GPU mapping from the allocator.
- Hysteresis: use configured trip thresholds, consecutive healthy dwell, monotonic timestamps and distinct warning categories. Watch escalating svm_range_restore_work stalls, evict faults, GPU reset/device-lost messages and missing telemetry. Stop admissions immediately for hard fault/storm, notify runner to stop new passes and cooperatively drain. Do not kill owned GPU work blindly, reset GPU automatically, or retry on every scheduling loop. Latch hard fault until explicit health/recovery evidence and authorized reset. Do not wait for kernel progress while holding allocator locks.
- Support CPU-only deployments, unsupported or absent GPU counters without fabricating support. If an optional source is absent, record why; if required by that owner's policy, refuse GPU growth. Existing zero-cost reuse may continue only if the consuming runner considers device safe.

## 3. Proposed code addition: checked budget rule (C11)

Add a private pure module under src/core (name proposal: mimir_uma_budget.h/.c). The function accepts **net headroom** in bytes from coherent samples with an exact accounting epoch. The caller must compute held as claims still unreflected in those net values; a single common conservative held bound is safe even if some domains do not need it. Do not feed arbitrary absolute counters into this interface. The gate is intentionally growth-only and never changes malloc behavior.

~~~c
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef struct {
    uint64_t free_bytes;
    bool valid;
} ma_headroom;

typedef enum {
    MA_UMA_ALLOW, MA_UMA_INVALID, MA_UMA_STALE,
    MA_UMA_TRIPPED, MA_UMA_OVER_CAP
} ma_uma_result;

static uint64_t ma_u64_min(uint64_t a, uint64_t b) {
    return a < b ? a : b;
}

ma_uma_result ma_uma_admit(
    const ma_headroom *limits, size_t count,
    uint64_t sample_ns, uint64_t now_ns, uint64_t max_age_ns,
    bool generation_matches, bool restore_latched,
    uint64_t outstanding, uint64_t projected,
    uint64_t *remaining_after)
{
    if (!limits || !count || !remaining_after || !projected || !max_age_ns)
        return MA_UMA_INVALID;
    *remaining_after = 0;
    if (restore_latched) return MA_UMA_TRIPPED;
    if (!generation_matches || sample_ns > now_ns ||
        now_ns - sample_ns > max_age_ns)
        return MA_UMA_STALE;
    uint64_t room = UINT64_MAX;
    for (size_t i = 0; i < count; ++i) {
        if (!limits[i].valid) return MA_UMA_STALE;
        room = ma_u64_min(room, limits[i].free_bytes);
    }
    if (outstanding > room || projected > room - outstanding)
        return MA_UMA_OVER_CAP;
    *remaining_after = room - outstanding - projected;
    return MA_UMA_ALLOW;
}
~~~

Use a required-source array chosen from configuration, including physical reserve-adjusted host and effective device cap. For the host derive max(0, MemAvailable - reserve) using checked arithmetic. A disabled or infinity cgroup cap is omitted only after explicit successful detection. Avoid accidentally treating an unavailable required limit as unlimited. Close sample-to-reservation TOCTOU by holding the coordinator lock across the evaluation and adding projected to outstanding (subtraction checks above prove addition cannot wrap). Sample replacement and reconcile are serialized with the same lock; reject old epoch, and do not erase claims based on timeout or an unproven free. Use UUID/token plus owner and device generation; unknown or already-released claim is an error rather than subtracting bytes again. External GPU claims are not malloc blocks; use existing arena try_charge/release_charge only where the exact arena contract applies, with correct lifetime and no double count. Add IPC authorization and process-liveness checks at the consumer boundary, not inside allocator fast path.

## 4. Regression and evidence gate

| Test | Expected |
|---|---|
| limits 100, 80, 50; outstanding 20; request 30 | Allow equality, 0 remaining |
| same request 31 | Over cap; no mutation |
| missing required device limit, future sample, stale or wrong generation | Refusal even with large host memory |
| active warning latch | Refusal at any headroom |
| UINT64_MAX bounded arithmetic | No wrap; exact equality |
| two simultaneous contenders for remaining 30, each requests 25 | At most one claim succeeds |
| reserve, fail, cancellation/duplicate release, worker crash, reconcile | No underflow; keep uncertain live claim charged |
| fresh samples shrink while active | Stop growth; no forced free |
| reset or telemetry restart | Old generations rejected; no silent recovery |
| overhead | No synchronous sysfs/log reads or allocations in allocator hooks; unchanged CPU-only suite |

First run standalone pure tests and thread sanitizer where supported, then existing make test, make test-ma5-admission and applicable ABI/arena suites (do not relax historical tests). Inject replay fixtures with deterministic virtual monotonic time, no stress hog. Test physical only on Volmarr-approved maintenance window: a small model, bounded allocations, 4K → 16K → 32K → 64K as budget allows; stop on first persistent device warning, loss of heartbeat, available-memory floor or unexplained fault. Record host/GPU/kernel/firmware/model versions, active caps, claim ledger, fault samples, verification of forward progress and cleanup, and previous boot journal if a reboot is necessary. No deliberate saturation.

## 5. Delivery slices

1. **MA-UMA-1:** contract and typed sampler fixtures, Linux read-only implementation isolated in L6, portability stubs only as explicit unsupported return (no pretend telemetry). Verify exact units and identity.
2. **MA-UMA-2:** checked pure admission and coordinator lock/token ownership, fault injection, ABI preserved.
3. **MA-UMA-3:** restore-warning latch and runner cooperative drain/ack, cancellation and expiry invariants. Document configured thresholds and recovery path.
4. **MA-UMA-4:** integrate with Ugla/Aesir admission and Vættir node-level reservation protocol through authorized interfaces; make one broker authoritative and retain local guards.
5. **MA-UMA-5:** controlled hardware qualification, compare baseline against one changed component at a time, evidence ledger and doctor output. Roll back on regression; never advertise a fixed driver without exact evidence.

**Completion criteria:** proof of bounded admission, monotonic/epoch-correct telemetry, no double accounting, fair refusal and no leaked reservations; no new public ABI claim without contract review. The proposed C function is a pure unit, not a complete wired allocator. No integration, driver change or physical benchmark was performed by this documentation task.

**Documentation-stage smoke test:** compiled the exact C11 unit with GCC (-Wall -Wextra -Werror) and ran positive/equality, cap, stale/future, generation, latch, missing-limit and UINT64_MAX checks successfully. No linked allocator or device tests.
