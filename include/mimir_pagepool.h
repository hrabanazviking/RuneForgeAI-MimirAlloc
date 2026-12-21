/* mimir_pagepool.h -- MimirAlloc integration surface, Surface B (W5 contract,
 * impl slice MA4-W10). Separate integration header; NOT part of the
 * 4-function libmimiralloc ABI (W7 Q7). All sizes bytes unless *_pages.
 * RECONCILIATION (W5 SPP-PS-01 vs W15 R1/R2): W5 fixed the pool page at
 * 2 MiB as a non-configurable constant; W15 R1 requires pool page size to
 * be an explicit create parameter, never a compile-time constant reused
 * across layers. Reconciled: pool_page_bytes IS a create parameter
 * (ma_pp_pool_config_t.pool_page_bytes); in v1 the only validated value
 * is 2 MiB (2097152). 0 means "the v1 value" for callers using the
 * original 3-field W5 config shape; any other non-zero value fails
 * create with MA_PP_ERR_INVALID -- never silently rounded. Returned
 * region bases are pool-page-aligned (W15 R2); pool metadata is kept
 * out-of-line so no header ever shifts page 1. */
#ifndef MIMIR_PAGEPOOL_H
#define MIMIR_PAGEPOOL_H
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct ma_page_pool *ma_page_pool_t;
typedef struct ma_pp_region *ma_pp_region_t;
typedef enum { MA_PP_OK=0, MA_PP_ERR_INVALID, MA_PP_ERR_OVER_CAP,
               MA_PP_ERR_NO_CLEAN_PAGE, MA_PP_ERR_NO_PAGE,
               MA_PP_ERR_UNSUPPORTED_HOST, MA_PP_ERR_STATE } ma_pp_result_t;
typedef enum { MA_PP_ENSURE_FOREGROUND=0, MA_PP_ENSURE_BACKGROUND=1 } ma_pp_ensure_mode_t;
#define MA_PP_PAGE_BYTES 2097152u
#define MA_PP_CAP_UNLIMITED UINT64_MAX /* explicit, logged; never 0 (SPP-GEN-02) */
typedef struct { uint64_t cap_bytes; uint64_t host_free_floor_bytes;
                 uint64_t initial_page_budget; /* max physical pages pool may create; 0 = no separate page budget (cap still binds promise) */
                 uint64_t pool_page_bytes;     /* create parameter (W15 R1); 0 or 2097152 in v1 */
               } ma_pp_pool_config_t;
typedef struct { uint64_t reserved_bytes; uint64_t committed_pages;
                 uint64_t borrowed_pages; uint64_t sequence;
                 /* STRIX-C2 seven-state accounting (pages; see the state
                  * model contract below). Appended: existing field offsets
                  * are unchanged. */
                 uint64_t state_virtual_reserved_pages;
                 uint64_t state_permission_enabled_pages;
                 uint64_t state_first_touched_pages;
                 uint64_t state_resident_estimate_pages;
                 uint64_t state_logically_live_pages;
                 uint64_t state_pending_retire_pages;
                 uint64_t state_actually_released_pages; } ma_pp_region_stats_t;
typedef struct { uint64_t cap_bytes; uint64_t promised_bytes; uint64_t taken_pages;
                 uint64_t taken_bytes; uint64_t free_own_pages;
                 uint64_t borrowed_pages_outstanding;
                 uint64_t host_free_floor_bytes; uint64_t host_free_bytes;
                 uint64_t ensure_failures; uint64_t over_cap_failures;
                 uint64_t background_stops; uint64_t pages_borrowed_total;
                 uint64_t pages_returned_total; uint64_t peak_promised_bytes;
                 uint64_t peak_taken_bytes; uint32_t region_count;
                 uint32_t flags; uint64_t sequence;
                 /* STRIX-C2 seven-state accounting (pages), summed over
                  * all live regions of the pool; released is cumulative
                  * over the pool lifetime. Appended: existing offsets
                  * unchanged. */
                 uint64_t state_virtual_reserved_pages;
                 uint64_t state_permission_enabled_pages;
                 uint64_t state_first_touched_pages;
                 uint64_t state_resident_estimate_pages;
                 uint64_t state_logically_live_pages;
                 uint64_t state_pending_retire_pages;
                 uint64_t state_actually_released_pages; } ma_pp_pool_stats_t;
typedef ma_pp_result_t (*ma_pp_lend_fn)(void *lender_ctx, uint64_t pages_wanted, uint64_t *pages_lent_out);
typedef ma_pp_result_t (*ma_pp_unlend_fn)(void *lender_ctx, uint64_t pages);
/* STRIX-C1: generation-safe (keyed) refund contract.
 * A keyed ensure returns an allocation token {allocation_id, generation}
 * identifying exactly the pages that call newly committed. allocation_id
 * names a pool allocation slot (slot ids are recycled); generation is
 * the slot's incarnation counter, bumped every time the slot is
 * retired, so a token from a previous incarnation can never match a
 * live allocation.
 * ma_pp_region_decommit_keyed(region, token, out):
 *   - token matches the live allocation: its remaining pages are
 *     decommitted exactly once (borrowed pages unlend exactly once),
 *     the slot is retired, MA_PP_OK, *out = pages returned;
 *   - generation mismatch / already released: MA_PP_ERR_STATE,
 *     *out = 0, NO state changes -- a stale release cannot reclaim
 *     storage that has been reused by another client;
 *   - zero token, unknown id, or another region's token:
 *     MA_PP_ERR_INVALID, no state changes.
 * A keyed ensure that newly commits no page returns token {0,0} (with
 * the ensure result); on a partial commit (error result with
 * pages_taken_out > 0) the token covers exactly the committed prefix.
 * The range-keyed decommit stays for existing callers; decommitting a
 * keyed page by range shrinks its allocation, and the keyed release
 * afterwards returns only the pages that remain. */
typedef struct { uint64_t allocation_id; uint64_t generation; } ma_pp_alloc_token_t;
/* STRIX-C2: pagepool accounting state model (Saga Strix study,
 * MimirAlloc dossier: "In ma_pp_region_ensure distinguish virtual
 * reservation, permission-enabled, first touched, resident estimate,
 * logically live, pending retire, and actually released; a successful
 * mprotect is not physical residency").
 * Every page of a region is in exactly one lifecycle stage; the seven
 * fixed-width counters below (pages, per region in
 * ma_pp_region_stats_t and summed per pool in ma_pp_pool_stats_t) are
 * the accounting view of those stages. Transitions:
 *   reserve            -> virtual reserved (address space only; no
 *                         permission, no backing charge beyond the
 *                         promise against cap)
 *   ensure (commit ok) -> permission-enabled AND logically live
 *                         (mprotect succeeded; the page is charged in
 *                         taken_pages). A failed commit promotes and
 *                         charges NOTHING (Slice B invariant (i)).
 *   note_touched       -> first touched (caller reports the first
 *                         write to a logically live page; idempotent
 *                         per page until it is released)
 *   retire_begin       -> pending retire (no longer logically live,
 *                         but STILL CHARGED: taken_pages unchanged,
 *                         borrowed pages not yet unlent -- the study's
 *                         "Pending free: still charged" rule)
 *   retire_complete / decommit / region_destroy -> actually released
 *                         (backing decommitted, charge dropped,
 *                         borrowed pages unlent exactly once; the
 *                         released counter is cumulative and a page
 *                         leaves every other counter exactly once)
 * Invariants: permission_enabled == logically_live + pending_retire;
 * first_touched <= permission_enabled; the pool charge taken_pages
 * equals the sum over regions of (logically_live + pending_retire).
 * resident_estimate == first_touched, and it is an ESTIMATE, honestly
 * labelled: a permission-enabled page that was never touched counts
 * as ZERO resident (an mprotect success is not physical residency),
 * and a touched page is presumed resident even though the OS may
 * have reclaimed it -- residency is never measured by this surface.
 * An ensure never resurrects a pending-retire page; complete the
 * retire first, then re-ensure.
 *
 * STRIX-C2: partial-batch contract (explicit; Slice B proved these
 * semantics, this is where callers read them).
 * ma_pp_region_ensure / ma_pp_region_ensure_keyed:
 *   - Foreground, mapper (mprotect) failure mid-batch: the call
 *     returns MA_PP_ERR_NO_PAGE and *pages_taken_out is the EXACT
 *     COMMITTED PREFIX (pages before the failed chunk, in range
 *     order); the failed chunk is neither promoted nor charged, and
 *     its source counter (borrowed-held / free-own / created) is
 *     restored exactly.
 *   - Foreground, batch cannot be satisfied at all (page budget and
 *     lender together too small): ALL-OR-NOTHING pre-commit failure --
 *     MA_PP_ERR_NO_PAGE, *pages_taken_out == 0, nothing committed;
 *     pages already borrowed stay accounted as held and can be
 *     returned with ma_pp_pool_return_borrowed.
 *   - Background: commits in range order while the clean check
 *     passes; on clean-stop it returns MA_PP_ERR_NO_CLEAN_PAGE with
 *     *pages_taken_out == the exact committed prefix; on a mapper
 *     failure it returns MA_PP_ERR_NO_PAGE with the exact committed
 *     prefix and the failed chunk's source restored.
 *   - Lender-assisted batches are exact: a foreground batch takes
 *     precisely budget pages + lent pages when the lender covers the
 *     shortfall; a too-small lender fails all-or-nothing BEFORE any
 *     commit (see above). ma_pp_pool_borrow itself returns exactly
 *     the pages the lender lent (*pages_borrowed_out <= requested).
 *   - Keyed ensure on a partial commit: the returned token covers
 *     exactly the committed prefix (STRIX-C1 contract above).
 * ma_pp_region_retire_begin(region, offset, length, out): moves the
 *   fully-inside (decommit rounding) logically live pages of the
 *   range to pending retire; *out = pages newly moved. Still charged.
 * ma_pp_region_retire_complete(region, out): actually releases ALL
 *   pending-retire pages of the region; *out = pages released.
 *   Idempotent: a second call releases 0 and changes nothing.
 * ma_pp_region_decommit is retire_begin + retire_complete for its
 *   range in one call (its long-standing behaviour is unchanged).
 * ma_pp_region_note_touched(region, offset, length, out): records
 *   first touch for logically live pages of the range; *out = pages
 *   newly first-touched (already-touched, pending, and uncommitted
 *   pages count 0). */
/* STRIX-C3: low-cardinality snapshots, reclaimability + trim
 * latency, and bounded background first-touch (Saga Strix study,
 * MimirAlloc dossier: "Track reclaimability and trim latency
 * separately from bytes. Background first-touch operations should
 * take bounded chunks per tick with a generation-tagged grant and a
 * deadline" + "Use cached observations and fixed-width counters;
 * avoid full live-set walks" + "Off-thread snapshots can allow
 * approximate totals; admission must never use an approximation as
 * authority for granting over cap").
 * SNAPSHOT: ma_pp_snapshot_t is a FIXED set of fixed-width counters
 * (MA_PP_SNAPSHOT_FIELD_COUNT scalar fields, forever): the seven C2
 * states, the legacy pool counters, reclaimability, trim latency
 * buckets and background-touch totals. It contains NO per-region
 * data -- its size and field count are identical for 1 region or
 * 10,000. ma_pp_pool_snapshot_refresh() is the only writer: it takes
 * the admission lock once and publishes the copy under a separate
 * snapshot lock. ma_pp_pool_snapshot() reads take only that lock (a
 * memcpy): they never take the admission lock and never walk the
 * live set. Every snapshot carries FLAG_APPROXIMATE, honestly: it is
 * a cached observation of the pool at source_sequence, exact at
 * quiescence, possibly stale mid-flight. ADMISSION NEVER READS THE
 * SNAPSHOT: every grant decision uses the authoritative counters
 * under the admission lock (proven in the strix battery S7 by a
 * stale snapshot claiming a free budget while admission refuses).
 * RECLAIMABILITY: reclaimable_pages counts pages whose release has
 * COMPLETED (the acknowledgement point inside the release
 * transition shared by retire_complete / decommit / keyed release).
 * A page earns NO reclaim credit while logically live, pinned, or
 * pending retire (pending retire is still charged, C2 rule); region
 * destroy is teardown, not a reclaim acknowledgement. A later
 * created-page commit consumes one unit of reclaimable credit
 * (reused backing), so reclaimable == acked_total - consumed.
 * TRIM LATENCY is tracked separately from bytes: every release
 * operation that actually releases >= 1 page is one trim op,
 * bucketed by in-pool release-path latency (CLOCK_MONOTONIC) into
 * MA_PP_TRIM_BUCKETS fixed buckets [<10us, <100us, <1ms, <10ms,
 * >=10ms], plus total pages and max latency. Fixed cardinality.
 * BACKGROUND FIRST-TOUCH: a grant is issued against a live C1
 * token (allocation id + generation) with a chunk budget (pages per
 * tick) and a deadline (caller-supplied monotonic ns domain). The
 * grant is stored in the allocation slot; a tick honours only the
 * STORED budget and deadline, touches at most that many pages of
 * the allocation (real first touch, contents preserved) and reports
 * them through the C2 touched counters, so the resident estimate
 * moves honestly. Expiry (now > deadline) or a stale generation
 * (allocation released / slot recycled) stops FUTURE ticks with
 * MA_PP_ERR_STATE and touches nothing; a tick already running
 * completes its chunk. When no untouched live page of the
 * allocation remains, the grant completes and later ticks refuse. */
#define MA_PP_SNAPSHOT_FLAG_APPROXIMATE 1ull
#define MA_PP_TRIM_BUCKETS 5
#define MA_PP_SNAPSHOT_FIELD_COUNT 42ull
typedef struct { uint64_t source_sequence; uint64_t flags; uint64_t field_count;
                 uint64_t cap_bytes; uint64_t promised_bytes; uint64_t taken_pages; uint64_t taken_bytes;
                 uint64_t free_own_pages; uint64_t borrowed_pages_outstanding; uint64_t pages_borrowed_total; uint64_t pages_returned_total;
                 uint64_t ensure_failures; uint64_t over_cap_failures; uint64_t background_stops; uint64_t region_count;
                 uint64_t state_virtual_reserved_pages; uint64_t state_permission_enabled_pages; uint64_t state_first_touched_pages;
                 uint64_t state_resident_estimate_pages; uint64_t state_logically_live_pages; uint64_t state_pending_retire_pages; uint64_t state_actually_released_pages;
                 uint64_t reclaimable_pages; uint64_t reclaimable_bytes; uint64_t reclaim_acked_total_pages;
                 uint64_t trim_ops; uint64_t trim_pages_total; uint64_t trim_latency_max_ns; uint64_t trim_latency_bucket[MA_PP_TRIM_BUCKETS];
                 uint64_t bg_grants_issued; uint64_t bg_ticks; uint64_t bg_pages_touched_total; uint64_t bg_stops_expired; uint64_t bg_stops_stale;
                 uint64_t fence_pending_pages; uint64_t fence_pending_retirements; uint64_t fence_completed_total; uint64_t fence_refusals_total; } ma_pp_snapshot_t;
typedef struct { uint64_t allocation_id; uint64_t generation; uint64_t chunk_budget_pages; uint64_t deadline_ns; } ma_pp_bg_touch_grant_t;
ma_pp_result_t ma_pp_pool_create(const ma_pp_pool_config_t *cfg, ma_page_pool_t *out);
ma_pp_result_t ma_pp_pool_destroy(ma_page_pool_t pool);
ma_pp_result_t ma_pp_region_reserve(ma_page_pool_t pool, uint64_t length_bytes, ma_pp_region_t *out, void **base_out);
ma_pp_result_t ma_pp_region_destroy(ma_pp_region_t region);
ma_pp_result_t ma_pp_region_ensure(ma_pp_region_t region, uint64_t offset, uint64_t length, ma_pp_ensure_mode_t mode, uint64_t *pages_taken_out);
ma_pp_result_t ma_pp_region_decommit(ma_pp_region_t region, uint64_t offset, uint64_t length, uint64_t *pages_returned_out);
ma_pp_result_t ma_pp_region_ensure_keyed(ma_pp_region_t region, uint64_t offset, uint64_t length, ma_pp_ensure_mode_t mode, ma_pp_alloc_token_t *token_out, uint64_t *pages_taken_out);
ma_pp_result_t ma_pp_region_decommit_keyed(ma_pp_region_t region, ma_pp_alloc_token_t token, uint64_t *pages_returned_out);
ma_pp_result_t ma_pp_pool_set_lender(ma_page_pool_t pool, void *ctx, ma_pp_lend_fn lend, ma_pp_unlend_fn unlend);
ma_pp_result_t ma_pp_pool_borrow(ma_page_pool_t pool, uint64_t pages, uint64_t *pages_borrowed_out);
ma_pp_result_t ma_pp_pool_return_borrowed(ma_page_pool_t pool, uint64_t pages);
ma_pp_result_t ma_pp_pool_set_floor(ma_page_pool_t pool, uint64_t host_free_floor_bytes);
ma_pp_result_t ma_pp_pool_get_floor(ma_page_pool_t pool, uint64_t *out);
ma_pp_result_t ma_pp_pool_set_cap(ma_page_pool_t pool, uint64_t cap_bytes);
ma_pp_result_t ma_pp_pool_get_cap(ma_page_pool_t pool, uint64_t *out);
ma_pp_result_t ma_pp_can_create_without_reclaim(ma_page_pool_t pool, uint64_t pages, bool *out);
ma_pp_result_t ma_pp_region_note_touched(ma_pp_region_t region, uint64_t offset, uint64_t length, uint64_t *pages_newly_touched_out);
ma_pp_result_t ma_pp_region_retire_begin(ma_pp_region_t region, uint64_t offset, uint64_t length, uint64_t *pages_moved_out);
ma_pp_result_t ma_pp_region_retire_complete(ma_pp_region_t region, uint64_t *pages_released_out);
ma_pp_result_t ma_pp_region_stats(ma_pp_region_t region, ma_pp_region_stats_t *out);
ma_pp_result_t ma_pp_pool_stats(ma_page_pool_t pool, ma_pp_pool_stats_t *out);
ma_pp_result_t ma_pp_pool_snapshot_refresh(ma_page_pool_t pool);
ma_pp_result_t ma_pp_pool_snapshot(ma_page_pool_t pool, ma_pp_snapshot_t *out);
ma_pp_result_t ma_pp_bg_touch_grant_issue(ma_page_pool_t pool, ma_pp_region_t region, ma_pp_alloc_token_t token, uint64_t chunk_budget_pages, uint64_t deadline_ns, ma_pp_bg_touch_grant_t *grant_out);
ma_pp_result_t ma_pp_bg_touch_tick(ma_page_pool_t pool, const ma_pp_bg_touch_grant_t *grant, uint64_t now_ns, uint64_t *pages_touched_out);
/* STRIX-C4: explicit async fence interface (Saga Strix study,
 * MimirAlloc dossier item 2: "an explicit async fence interface
 * for backends that support it"; section 1 contract table:
 * "Pending free: Submitted or queued for retirement; fence not
 * complete -- Still charged. Never treat cancellation as free
 * memory").
 * A FENCE is a small explicit object {fence_id, generation},
 * created by ma_pp_fence_create on a pool. fence_id names a pool
 * fence slot (ids are recycled); generation is the slot incarnation
 * counter, bumped when a completed/cancelled slot is recycled, so
 * a handle from a previous incarnation can never match a live
 * fence (the C1 keying discipline).
 * SUBMIT (ma_pp_fence_submit / ma_pp_fence_submit_keyed) binds a
 * pending retirement to a fence: the pages move to pending retire
 * (C2 semantics -- STILL CHARGED: taken_pages unchanged, borrowed
 * pages not yet unlent, NO reclaim credit) and are tagged with the
 * fence. Only pages newly bound are counted in *moved_out; a page
 * already bound to another fence is never stolen. While a page is
 * fence-bound, NO other release path releases it: retire_complete,
 * range decommit and keyed decommit all skip it (region destroy,
 * teardown, still releases it physically and untags the fence).
 * POLL (ma_pp_fence_poll) reports whether the fence has completed.
 * COMPLETE (ma_pp_fence_complete) is the backend completion
 * signal: it runs every page bound to the fence through the
 * single shared C2 release transition, exactly once -- charge
 * dropped, borrowed pages unlent exactly once, reclaim credit
 * recognised exactly now (C3 acknowledgement rule). Completion
 * is exactly-once: a second complete is refused MA_PP_ERR_STATE
 * and changes nothing; a completion for a STALE generation
 * (recycled slot) is refused MA_PP_ERR_STATE, releases nothing,
 * and leaves every live allocation untouched.
 * CANCEL (ma_pp_fence_cancel) detaches the fence from its pages:
 * the pages REMAIN pending retire and STILL CHARGED, no reclaim
 * credit appears, and the cancelled fence can never complete --
 * cancellation is NOT a release. The pages can afterwards be
 * released by the ordinary unfenced paths or bound to a new fence.
 * A fence that never completes means its bytes are NEVER credited:
 * there is no timeout, expiry or implicit completion here.
 * BACKENDS WITHOUT ASYNC FENCES keep the C2 behaviour exactly:
 * ma_pp_region_retire_complete with no fence (a retirement never
 * submitted against a fence) releases at once.
 * Refusals: a zero handle or an unknown fence id is
 * MA_PP_ERR_INVALID; a stale generation, or a submit/complete/
 * cancel against an already completed or cancelled fence, is
 * MA_PP_ERR_STATE with NO state change (submit/complete/cancel
 * refusals of that kind are counted in fence_refusals_total).
 * The snapshot gains the fence view as fixed fields (C3
 * discipline): fence_pending_pages (pages bound to fences, still
 * charged), fence_pending_retirements (open fences holding at
 * least one bound page), fence_completed_total and
 * fence_refusals_total (both cumulative). */
typedef struct { uint64_t fence_id; uint64_t generation; } ma_pp_fence_t;
ma_pp_result_t ma_pp_fence_create(ma_page_pool_t pool, ma_pp_fence_t *fence_out);
ma_pp_result_t ma_pp_fence_submit(ma_page_pool_t pool, ma_pp_region_t region, ma_pp_fence_t fence, uint64_t offset, uint64_t length, uint64_t *pages_moved_out);
ma_pp_result_t ma_pp_fence_submit_keyed(ma_page_pool_t pool, ma_pp_region_t region, ma_pp_alloc_token_t token, ma_pp_fence_t fence, uint64_t *pages_moved_out);
ma_pp_result_t ma_pp_fence_poll(ma_page_pool_t pool, ma_pp_fence_t fence, bool *completed_out);
ma_pp_result_t ma_pp_fence_complete(ma_page_pool_t pool, ma_pp_fence_t fence, uint64_t *pages_released_out);
ma_pp_result_t ma_pp_fence_cancel(ma_page_pool_t pool, ma_pp_fence_t fence, uint64_t *pages_untagged_out);
#ifdef __cplusplus
}
#endif
#endif
