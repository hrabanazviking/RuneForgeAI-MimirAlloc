# MEMORY STATUS + REFUSAL SCHEMA v1.0

**Cross-repo memory contract — Strix Study campaign, slice F1 (2026-12-21).**

This schema is the versioned memory status and refusal contract called for by
Sága's Strix memory stability study ("Keeping Strix alive under shared-memory
load", RuneForgeAI special research, 2026-12-21), §4 implement-first item 4:
*"ship a small versioned memory status and refusal schema; engine and daemon
owners implement it at unbounded buffers or concurrency points."*

It is **not a greenfield design**. Every field, state, and reason string below
is mapped onto what the campaign actually built and banked:

- **MimirAlloc** (`hrabanazviking/RuneForgeAI-MimirAlloc`, main
  `c1009914d955c201adb5e64953ecd2e34911fae1`): slices B, C1, C2, C3, C4 —
  the pagepool accounting primitive (`ma_pp_snapshot_t`, 42 fixed fields).
- **Ugla memory layer** (fork main `a6d1d65b`, branch stack tip
  `yrsa/strix-d5-pressure-order-circuit` @
  `437b4663653b7b7e2858d77ef0b14bd93bc4ccb8`): slices D1–D5 — admission
  lease, phase forecast, retirement acknowledgements, byte classes,
  pressure behaviour order, operation-rate budget, GPU admission circuit.

Where an engine does not have a schema concept, this document says **ABSENT**
rather than inventing one. Slice records cited as (B), (C1)…(D5) are the
campaign's `SLICE_*_RECORD.md` files.

**Versioning precedent (separate artefact, not merged):** the E2 evidence
adapter in the Z13 Linux Fixes repo already ships a versioned manifest with
`schema_version 1.0` (discover/analyze modules, slice E2, banked
`867dfc059d11d0dcca2196179845aff553daf6c8`). That is an *evidence* schema
(machine manifest + incident classification). This document is a *runtime
status/refusal* schema. The two share the versioning discipline below and
nothing else; neither is a profile of the other.

---

## 1. Version and versioning rules

- This schema's version is **1.0**, carried in every status and refusal
  object as the field `schema_version` with the exact string value `"1.0"`.
- **Additive-only within a major version.** A 1.x revision may add new
  optional fields, new byte classes, new refusal categories, and new enum
  values at the end of an enumeration. It may never rename, remove, re-type,
  or change the meaning of an existing field, state, category, or reason
  string. A change of that kind is a new major version.
- **Unknown fields are ignored.** A consumer that meets a field, class,
  category, or reason it does not recognise must ignore it (for status) or
  treat the refusal as `state_error` with the original reason string
  preserved (for refusals) — never fail, never guess.
- **Unrecognised schema revisions are rejected at admission time** (study
  §1, leases: "Reject stale/mismatched capability snapshots and unrecognized
  schema revisions"). A producer emitting a major version the consumer does
  not implement is a `state_error` refusal, not a silent downgrade.
- **Bounded field counts.** A status object has a fixed maximum number of
  scalar fields (§2.8). A refusal object has a fixed field set (§3.1).
  Per-tenant, per-device, and per-class collections are bounded by the
  fixed tables of §2.6 — there are no unbounded lists anywhere in this
  schema. (Precedent: MimirAlloc's snapshot is a fixed 42-field struct whose
  size is identical for 1 region or 10,000 (C3).)
- **All sizes are bytes** in schema objects (study §1: "Express all
  internal sizes in bytes, display GiB"). Producers whose native counters
  are pages must also emit `page_size_bytes` so the conversion is exact
  (§2.3).
- **Estimates are labelled as estimates**, in the field name or an adjacent
  `*_is_estimate` marker (§2.4, §5). Nothing in this schema upgrades an
  estimate into a measurement.

## 2. The status object

A producer emits one status object per accounting domain (a pool, a
governor, a broker). All fields are optional except `schema_version`,
`producer`, `source_sequence`, and `snapshot_flags`; a field a producer
cannot supply is omitted, never zero-filled into a lie — except where a
slice record defines an honest empty observation (MimirAlloc's pre-refresh
snapshot: zeroed counters **with** the approximate flag set (C3)).

### 2.1 Header

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | string | Exactly `"1.0"` for this version. |
| `producer` | string | Emitting component, e.g. `"mimiralloc-pagepool"`, `"ugla-pressure-governor"`. |
| `snapshot_flags` | string set | Contains `"approximate"` whenever the object is a cached observation that may lag the authoritative counters. MimirAlloc sets `MA_PP_SNAPSHOT_FLAG_APPROXIMATE` on **every** snapshot (C3); its admission paths never read the snapshot. |
| `field_count` | uint | Number of scalar fields the producer's native snapshot carries. MimirAlloc: `MA_PP_SNAPSHOT_FIELD_COUNT` = **42** after C4 (38 after C3, +4 fence fields). |

### 2.2 Lease identity

From the study §1 (leases and fast paths): *"Identity is boot generation +
controller generation + owner scope + request nonce; bind local IPC to OS
identity."*

| Field | Type | Meaning |
|---|---|---|
| `boot_generation` | uint64 | Incarnation of the machine/boot epoch. Lease IDs are never reclaimed across epochs (study, Yggdrasil dossier rule adopted by reference). |
| `controller_generation` | uint64 | Incarnation of the issuing controller/governor. A restarted controller starts a new generation; grants from an older one are stale. |
| `owner_scope` | string | The tenant/owner scope the lease or snapshot belongs to. |
| `request_nonce` | uint64 | Per-request nonce making grant/release idempotent. |

Engine grounding:

- **MimirAlloc** implements the same discipline one level down, per
  allocation and per fence: the C1 token `ma_pp_alloc_token_t { allocation_id,
  generation }` (slot id recycled, generation bumped on every retire, so a
  stale token can never match a live allocation) and the C4 fence handle
  `ma_pp_fence_t { fence_id, generation }` (same rule) (C1, C4). It has no
  boot/controller generation of its own — **ABSENT** at pool scope; the
  schema fields are supplied by the embedding controller.
- **Ugla** keys its D3 retirement tokens by `{ retirement_id, generation,
  bytes }` (ledger-issued, monotonic from 1) (D3). Boot/controller
  generations as schema fields: **ABSENT** in the D1–D5 surfaces; supplied
  by the embedding process.

### 2.3 Snapshot sequence and freshness

| Field | Type | Meaning |
|---|---|---|
| `source_sequence` | uint64 | Monotonically versioned counter of the source the snapshot was taken at (study §1: "Grant atomically with monotonically versioned counters"). A consumer detects staleness by comparing sequences, never by trusting wall-clock age alone. |
| `sampled_at_monotonic_ms` | uint64 | Producer's monotonic-clock sample time, where the producer has one. Clock domain is the producer's; consumers must not mix domains. |
| `freshness_window_ms` | uint64 | The producer's admission freshness bound, where one exists. Ugla: `admission_lease_freshness_ms` = **5000** (D1). |

Engine grounding:

- **MimirAlloc:** every snapshot carries the pool `source_sequence` it was
  taken at and the approximate flag. Freshness is sequence-labelled, not
  time-labelled, deliberately (C3 §7). Sequence 0 / pre-refresh is the
  honest "no observation yet" state.
- **Ugla:** the governor snapshot carries a publication sequence and
  `sampled_at`; the D1 admission lease refuses high-cost work when the
  snapshot age exceeds `admission_lease_freshness_ms` (age == window is
  still fresh; age > window refuses), and a never-refreshed snapshot
  (sequence 0) refuses outright (D1).

### 2.4 The seven accounting states

From slice C2, verbatim. The study's shared counter model (§1 table)
requires the contract to distinguish *logical promise*, *virtual reserved*,
*unique physical backing*, *residency and placement*, *pending free*,
*disposable cache*, and *unknown*. C2 implements that distinction for the
pagepool as seven fixed-width counters, per region and summed per pool.
These seven states are the schema's accounting core; the counter names
below are MimirAlloc's verbatim field names, and the semantics are the
schema's for any adopter.

| # | Schema state | MimirAlloc counter (C2) | Semantics |
|---|---|---|---|
| 1 | `virtual_reserved` | `state_virtual_reserved_pages` | Address space only. No implication of physical backing; never counted as live DRAM (study §1). |
| 2 | `permission_enabled` | `state_permission_enabled_pages` | Commit (mprotect) succeeded and not yet released. == logically live + pending retire. |
| 3 | `first_touched` | `state_first_touched_pages` | Pages reported first-touched (MimirAlloc: via `ma_pp_region_note_touched`, idempotent per page until release; only logically live pages can be first-touched). |
| 4 | `resident_estimate` | `state_resident_estimate_pages` | **ESTIMATE, labelled as such.** == first-touched. Permission-enabled-but-untouched counts ZERO resident — a successful mprotect is not physical residency. A touched page is presumed resident though the OS may have reclaimed it; residency is never measured by this surface (C2). |
| 5 | `logically_live` | `state_logically_live_pages` | Permission-enabled and not pending retire. |
| 6 | `pending_retire` | `state_pending_retire_pages` | Retirement begun, not complete. **Still charged** — the study's "Pending free: still charged. Never treat cancellation as free memory" rule. Borrowed pages are not unlent until completion (C2). |
| 7 | `actually_released` | `state_actually_released_pages` | Cumulative pages whose release completed. A page leaves every other counter exactly once, inside the single release transition. |

Units: MimirAlloc counts **pages**; the pool's page size is a pool property.
A MimirAlloc-backed producer emits these fields with the `_pages` names
above plus `page_size_bytes`; any other producer emits the same state names
with a `_bytes` suffix. The state *meanings* are identical either way.

Transitions (C2, normative for adopters): reserve → virtual reserved ·
ensure commit-ok → permission-enabled + logically live (a failed commit
promotes and charges **nothing**) · note-touched → first-touched ·
retire-begin → pending retire (only live counters move) ·
retire-complete / decommit / destroy → actually released (the single shared
release transition; borrowed pages unlend exactly once there).

**Ugla mapping:** Ugla does not keep these seven counters — **ABSENT** as
counters. Its governor works from a snapshot's governing usage against a
target T (D2) and from the D3 ledger's `pending_retirement_bytes` /
`acknowledged_credit_bytes` pair, which correspond to states 6 and 7 for
retirement accounting only. Adopters must not read Ugla's pair as the full
seven-state model.

### 2.5 Pressure rung

The study's five-rung ladder (§1, pressure ladder) is the schema's
canonical pressure scale:

| Schema rung | Study behaviour |
|---|---|
| `normal` | Bound speculative prefetch, transient staging, idle KV even when slack exists. Stable per-service maxima, explicit foreground reserves. |
| `protect` | Lower new prefill batch and concurrency; reject work with unproved peaks; pause background warmups and caches. Trend plus hysteresis. |
| `drain` | Evict cheap idle caches; complete or cancel yielding work within its deadline; hold retired bytes until fence. |
| `contain` | Stop new GPU work on queue-progress fault; quarantine the backend generation; retain desktop and local admin channels. No automatic GPU reset, reboot, or host-wide OOM escalation. |
| `recover` | Sustained headroom + queue progress + zero critical-event growth + verified retirement, held for a dwell time, before capacity is slowly reintroduced. |

Engine grounding — read this before mapping:

- **Ugla** publishes its **own** rung names from its pre-existing ladder
  evaluator, and D5 projects them onto behaviour stages: `kNormal` →
  stage 0, `kWatch` → stage 1, `kShed1` → stage 2, `kShed2` → stage 3
  (D5). The honest mapping is: schema `normal` ↔ `kNormal`; schema
  `protect` ≈ stage 1 behaviour (pause speculative draft work + prefix
  publications); schema `drain` ≈ stages 2–3 behaviour (lower prefill
  chunk/concurrency, then shed/evict persistent allocations, reached only
  by passing through the earlier stages, unwound in exact reverse). Schema
  `contain`, for GPU queue-progress faults, is expressed in Ugla by the
  **separate** D5 circuit state (§2.7), not by a rung. Schema `recover`
  has no Ugla rung — recovery there is the circuit's close rule (observed
  fence progress + 5 s dwell) and the lease/headroom tests passing again
  (D1, D5). A Ugla-backed producer must emit the schema rung as this
  projection and must not rename its native rungs.
- **MimirAlloc:** **ABSENT** — the pagepool is an accounting primitive and
  has no pressure policy. A MimirAlloc-backed status omits `pressure_rung`.

### 2.6 Byte-class table

From slice D4, verbatim. Charges are keyed by
**(byte class, backend, device GUID, view)**. The eight classes are grounded
in Ugla's tree (D4):

| Byte class | Grounding |
|---|---|
| `device_weights` | GTT budget / D2 forecast component |
| `kv` | GTT budget / D2 forecast component |
| `scratch` | GTT budget / D2 forecast component |
| `staging` | GTT budget / D2 forecast component |
| `host_pinned` | HIP pinned-host class (Ugla `src/mem/account.hpp`) |
| `managed` | HIP managed placement/fallback accounting (`managed_budget.hpp`) |
| `gtt_mapped` | The amdgpu GTT view itself |
| `vulkan_heap` | Named by the study; carried for completeness. **No Vulkan backend exists in Ugla's tree** — the class normally reads zero and is never fabricated (D4). |

Backends: `hip`, `vulkan`, `host`. Views (exactly three):

| View | Meaning |
|---|---|
| `driver_budget` | Bytes as the driver budget sees them. |
| `host_resident` | Bytes as host residency accounting sees them. |
| `logical_reservation` | Bytes as logical reservations see them. |

**There is no grand total, and a conforming producer must not offer one.**
The same UMA physical bytes are legitimately charged once in *each* view;
the views are disjoint evidence sets, not partitions (study §1: "Baseline
Linux use from MemoryAvailable, RSS/PSS, cgroup charges, BOs and per-heap
budgets cannot be summed as independent totals… Keep separate independent
constraint inequalities and require every applicable one to pass"). D4
implements this by construction: the ledger offers per-view totals only
(`TotalForView`, `TotalForViewClass`, `TotalForViewDevice`) and deliberately
**no cross-view accessor exists**, so views can never be silently summed.
Conservation within a view is exact: checked charge (overflow refused),
underflow-refused refund (D4).

**MimirAlloc mapping:** **ABSENT** — the pagepool has no byte classes, no
backends, and no device GUIDs. A MimirAlloc-backed status omits the table.

### 2.7 Companion counters (bounded, fixed-shape)

These ride alongside the seven states where the producer has them. All are
fixed-cardinality; none is a per-anything list.

**Reclaimability and trim latency (MimirAlloc C3)** — tracked *separately
from bytes*, per the study:

| Field | Meaning |
|---|---|
| `reclaimable_pages` / `reclaimable_bytes` | Credit recognised **only** at the release acknowledgement point. Logically live, pinned, and pending-retire pages earn nothing. Invariant: `reclaimable == acked_total − consumed` (a later created-page commit consumes one unit per page). |
| `reclaim_acked_total_pages` | Cumulative acknowledged releases. |
| `trim_ops`, `trim_pages_total`, `trim_latency_max_ns` | One trim op = one release operation that released ≥ 1 page, timed on the in-pool release path. |
| `trim_latency_buckets[5]` | Fixed buckets: **<10 µs, <100 µs, <1 ms, <10 ms, ≥10 ms**. Bucket sum == `trim_ops`. |

**Fence counters (MimirAlloc C4)** — the snapshot's four fence fields:

| Field | Meaning |
|---|---|
| `fence_pending_pages` | Pages bound to fences: pending retire, still charged, no reclaim credit, and no other release path may release them. |
| `fence_pending_retirements` | Open fences holding ≥ 1 bound page. |
| `fence_completed_total` | Cumulative completed fences. Completion runs the shared C2 release transition exactly once per page; credit appears exactly at completion. A fence that never completes means its bytes are never credited — no timeout or implicit completion exists on this surface (C4). |
| `fence_refusals_total` | Cumulative refused fence operations (stale generation, double completion, …). Cancellation is **not** a release (C4). |

**Background first-touch totals (MimirAlloc C3):** grants issued, ticks,
pages touched, stops-expired, stops-stale — fixed counters for the bounded
chunk-per-tick, generation-tagged, deadline-bound grant mechanism. The
stored grant governs; a forged copy cannot widen budget or deadline (C3).

**Retirement accounting (Ugla D3):** `pending_retirement_bytes` /
`pending_count` (still charged) vs `acknowledged_credit_bytes` /
`acknowledged_count` (credited), plus `refused_ack_count` — distinct,
never blurred. Credit moves pending → acknowledged exactly once, and only
on `free_success` / `fence_success` (§3.3).

**Operation-rate counters (Ugla D5):** one token bucket per op class —
`migration`, `registration`, `map_unmap` — each exposing consumed ops,
deferred ops, and deferred calls. Bursts are admitted whole or deferred
whole, never partially (D5).

**GPU circuit state (Ugla D5):** `circuit_state` ∈ {`closed`,
`suspected_stall`, `open`, `close_dwell`}, plus refused-admission count.
The circuit sees **only** fence signals (fence sequence completed, work
outstanding, time) — no byte or headroom input exists in it, so fence
progress and memory fullness stay distinct signals by construction. A stall
inside `gpu_wedge_stall_bound_ms` (default 10000) is merely suspected; at
the full bound the wedge is verified and the circuit opens. It closes only
on observed fence progress held for `gpu_circuit_close_dwell_ms` (default
5000) — never on a timer alone, never on memory freeing (D5).

### 2.8 Bounds

- Status object: at most **64 scalar fields** outside the byte-class table
  (MimirAlloc's native precedent is 42).
- Byte-class table: at most 8 classes × 3 views per (backend, device GUID)
  pair; backends and device GUIDs are producer-bounded and must be
  declared in the producer's conformance note (§4).
- Trim latency: exactly 5 buckets, boundaries fixed above.
- Op-rate classes: exactly the 3 named classes in v1.0.

## 3. The refusal object

### 3.1 Shape

From the study §1 (leases): *"Return machine-readable retry category,
policy generation, requested/granted budget and appropriate deadline; a
rejection is not evidence that a display request or user action failed."*

| Field | Type | Meaning |
|---|---|---|
| `schema_version` | string | `"1.0"`. |
| `category` | enum | One of the eleven categories in §3.2. |
| `reason` | string | The emitting engine's **verbatim** reason/status string (§3.2 table). Never paraphrased, never invented. |
| `retry_category` | enum | `retry_after_deadline` (a bounded retry may succeed), `retry_smaller_shape` (an alternate smaller shape may succeed), or `terminal` (do not retry this request as-is). Study §1: "A denied request has an explicit bounded retry, alternate smaller shape, or clear terminal reason. Never spin." |
| `policy_generation` | uint64 | The controller/policy generation that produced the refusal (the `controller_generation` of §2.2). |
| `requested_bytes` | uint64 | What was asked for, where the engine knows it. |
| `granted_bytes` | uint64 | What was granted (0 for a full refusal; the exact committed prefix for a partial batch, §3.4). |
| `retry_after_ms` | uint64 | Exact deferral, where the engine computes one. Ugla's op-rate refusal carries an exact `retry_after_ms` (D5). |
| `deadline_monotonic_ms` | uint64 | The deadline governing any retry, in the producer's monotonic domain, where one exists. |
| `snapshot_sequence` | uint64 | The `source_sequence` of the snapshot the decision was taken against, where one exists (D1/D2 decisions are snapshot decisions). |

### 3.2 Category ↔ engine mapping (the normative table)

| Schema category | MimirAlloc status (verbatim) | Ugla reason string (verbatim) |
|---|---|---|
| `stale_lease` | **ABSENT** — no admission lease exists at pool scope | `admission_lease_stale` (D1: snapshot age > `admission_lease_freshness_ms` for high-cost work) |
| `no_snapshot` | **ABSENT** as a refusal — a pre-refresh snapshot read succeeds as an honest zeroed observation with the approximate flag (C3) | `admission_lease_no_snapshot` (D1: never-refreshed snapshot, sequence 0) |
| `forecast_overflow` | **ABSENT** — no forecast exists at pool scope | `phase_forecast_overflow` (D2: checked-addition overflow; peak reported 0, never wrapped into an admittable number) |
| `exceeds_headroom` | `MA_PP_ERR_OVER_CAP` — **analogue, not identical**: refusal from the authoritative promised counter against the pool cap (C3's admission-never-reads-snapshot proof). No forecast or headroom figure exists behind it | `phase_forecast_exceeds_headroom` (D2: carries `forecast_bytes` and `headroom_bytes`; boundary equality admits) |
| `byte_class_driver` | **ABSENT** | `byte_class_driver_budget_exceeded` (D4: driver leg `driver_used + driver_demand <= driver_budget` fails) |
| `byte_class_system` | **ABSENT** | `byte_class_system_available_exceeded` (D4: system leg `host_pressure + host_demand <= system_available` fails; spare GTT never admits under host pressure) |
| `op_rate` | **ABSENT** | `op_rate_budget_exceeded` (D5: whole burst deferred, exact `retry_after_ms` carried) |
| `circuit_open` | **ABSENT** | `gpu_admission_circuit_open` (D5: verified wedge; distinct from every memory reason) |
| `retirement_refused` | `MA_PP_ERR_STATE` — stale/double fence completion and cancelled-fence completion refused with no state change (C4); the same status covers the keyed-release leg below | `retirement_ack_refused_duplicate`, `retirement_ack_refused_stale_generation`, `retirement_ack_refused_non_crediting_source` (D3; bytes-mismatch and unknown-id acks are likewise refused — their strings live in `src/mem/retirement_ack.hpp`) |
| `generation_stale` | `MA_PP_ERR_STATE` — stale C1 token (generation mismatch / already released), stale bg-touch grant, stale fence generation: `MA_PP_ERR_STATE`, out = 0, **no state change** (C1, C3, C4) | `retirement_ack_refused_stale_generation` (D3) |
| `state_error` | `MA_PP_ERR_STATE` (state-inconsistent request) and `MA_PP_ERR_INVALID` (zero token/handle, unknown id, another region's token — no state change) (C1, C4) | **ABSENT** as a generic reason — Ugla's D1–D5 refusals are all specific. (The D4 ledger's internal charge/refund statuses `kRefusedOverflow` / `kRefusedUnderflow` are value-level results, not admission reason strings.) |

Composition rule (both engines, normative): **the first refusal in the
composition order is returned unchanged and later legs are not evaluated.**
Ugla: forecast validity → D1 lease → D2 headroom (D2); D2's decision →
D4 dual constraint (D4); D2 → D5 circuit (D5). A memory refusal therefore
never masquerades as a circuit refusal and vice versa — the two families
are distinguishable by reason alone (D5).

### 3.3 Retirement acknowledgement sources

Retirement is credited **only** on an acknowledgement from a crediting
source. The schema names the sources exactly as D3 does:

- Crediting: `free_success`, `fence_success`.
- Non-crediting, refused by value if presented as an ack:
  `eviction_intent`, `session_ttl_expiry`, `endpoint_timeout`,
  `cancellation` → `retirement_ack_refused_non_crediting_source`, no
  credit, pending unchanged (D3).

MimirAlloc expresses the same rule structurally: reclaim credit is
recognised only inside the shared release transition — the acknowledgement
point for retire-complete, decommit, and keyed release — and fence-bound
pages earn credit exactly at fence completion (C3, C4).

### 3.4 Partial batches

A partial success is a refusal object with `granted_bytes` set, not a
silent short count. MimirAlloc's contract (C2): foreground mapper failure
→ `MA_PP_ERR_NO_PAGE` with the exact committed prefix reported; background
clean-stop → `MA_PP_ERR_NO_CLEAN_PAGE` with the exact prefix; an
unsatisfiable foreground batch fails all-or-nothing before any commit
(prefix 0, held borrow still accounted and returnable); a keyed ensure on
partial commit issues a token covering exactly the committed prefix.
`MA_PP_ERR_NO_PAGE` and `MA_PP_ERR_NO_CLEAN_PAGE` are engine-native
statuses with **no schema category of their own in v1.0**; a producer
surfacing them maps them to `exceeds_headroom` with the native status
preserved verbatim in `reason` and the prefix in `granted_bytes`.

### 3.5 What a refusal is not

A refusal is a value, not an exception, a log line, or a process exit.
Refusal-only layers (all of D1–D5) can refuse what a lower guard would
allow and can never admit what it refuses; the allocation guard remains
the last word (D1). One retry owner across layers, bounded jitter and
deadlines; no restart loops against an open circuit until health is
reverified (study §1).

## 4. Conformance checklist (for slice F2 adopters)

An adopter repo (HugrGate, SnowFall, Verdandi, Rúnmál, Samtal, …)
self-tests against every line. "N/A — ABSENT" is a passing answer only
where the schema itself marks a concept ABSENT for that producer class,
and the absence must be declared, not silent.

- [ ] Emits `schema_version: "1.0"` on every status and refusal object.
- [ ] Ignores unknown fields/categories without failing; maps an unknown
      refusal category to `state_error` with the original `reason`
      preserved.
- [ ] Rejects unrecognised major schema versions at admission with
      `state_error`; never silently downgrades.
- [ ] Status field count is bounded and fixed (§2.8); no per-tenant,
      per-region, or per-allocation lists in the status object.
- [ ] Lease-carrying surfaces key identity by boot generation + controller
      generation + owner scope + request nonce (§2.2); recycled IDs carry
      a bumped generation, so a stale handle can never match a live object.
- [ ] Every snapshot carries `source_sequence` and the `approximate` flag
      where it is a cached observation; admission never grants from an
      approximate snapshot over the authoritative counters.
- [ ] Accounting distinguishes all seven states of §2.4 (or declares the
      subset it implements, with `resident_estimate` labelled an estimate
      wherever it appears).
- [ ] Pending-retire bytes remain charged until the release transition;
      cancellation is never treated as free memory.
- [ ] Reclaim credit is recognised only at an acknowledgement from
      `free_success` / `fence_success`; the four non-crediting sources of
      §3.3 are refused by value.
- [ ] `pressure_rung`, where emitted, is one of the five schema rungs,
      projected from native rungs exactly as §2.5 documents — native rung
      names are not renamed.
- [ ] Byte classes, where emitted, use the eight class names and three
      view names of §2.6, keyed by (class, backend, device GUID, view);
      **no grand total across views is computed or exposed anywhere.**
- [ ] Driver-budget and system-available constraints are checked as two
      separate inequalities, both required to pass; a zero/absent
      constraint leaves that leg inert rather than guessed.
- [ ] Every refusal carries `category`, the verbatim native `reason`,
      `retry_category`, and `policy_generation`; byte refusals carry
      `requested_bytes` / `granted_bytes` where the engine knows them.
- [ ] Refusal composition returns the first refusal unchanged and does
      not evaluate later legs; memory refusals and circuit refusals are
      distinguishable by reason alone.
- [ ] Partial batches report the exact committed prefix in
      `granted_bytes`; nothing is silently short-counted.
- [ ] Op-rate limiting, where present, defers whole bursts with an exact
      `retry_after_ms`; nothing is partially consumed on a deferral.
- [ ] A GPU circuit, where present, opens only on a verified wedge (full
      stall bound), never on a suspected stall, and closes only on
      observed progress plus dwell — never on a timer or on memory freeing.
- [ ] The schema is used for reporting and admission decisions only; no
      field is treated as an actuation command (§5).

## 5. Non-goals (explicit)

- **No grand totals across views.** Views are disjoint evidence sets over
  shared physical memory; summing them double-counts by construction
  (§2.6). This schema will not grow a total field in any 1.x revision.
- **No actuation is implied by the schema.** Emitting or consuming a
  status or refusal object never, by itself, resets a GPU, reboots a
  machine, reconfigures BIOS/kernel settings, kills a process, or changes
  a limit. The study's `contain` rung explicitly forbids automatic reset /
  reboot / host-wide OOM escalation, and this schema carries data, not
  commands.
- **Estimates are estimates.** `resident_estimate` (== first-touched) and
  every forecast figure are labelled estimates. A forecast is a worst-case
  peak computed from declared components (D2), not a measurement; a
  resident estimate is not a residency measurement (C2). Consumers must
  not present either as measured.
- **No cross-machine semantics.** Lease identity is local (boot +
  controller generation, OS-identity-bound IPC). Federation, remote
  rankings, and cross-node grants are out of scope for v1.0.
- **Not the E2 evidence schema.** Machine manifests and incident
  classification live in the evidence adapter's `schema_version 1.0`
  artefact; this schema does not subsume it and it does not subsume this.
- **No policy values.** Thresholds (freshness windows, stall bounds,
  bucket capacities, guard bands) are producer configuration, named in
  the slice records; the schema fixes names and semantics, not numbers —
  the two defaults cited (5000 ms freshness, D1; 10000/5000 ms circuit
  bounds, D5) are Ugla's current configuration, not schema constants.

---

*Banked with the MimirAlloc repo as `docs/MEMORY_STATUS_SCHEMA_v1.md`
(slice F1). Campaign records: `SLICE_B_RECORD.md`, `SLICE_C1_RECORD.md` …
`SLICE_C4_RECORD.md`, `SLICE_D1_RECORD.md` … `SLICE_D5_RECORD.md`,
`SLICE_E2_RECORD.md` (Strix Study campaign, 2026-12-21).*
