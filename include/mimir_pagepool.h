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
                 uint64_t borrowed_pages; uint64_t sequence; } ma_pp_region_stats_t;
typedef struct { uint64_t cap_bytes; uint64_t promised_bytes; uint64_t taken_pages;
                 uint64_t taken_bytes; uint64_t free_own_pages;
                 uint64_t borrowed_pages_outstanding;
                 uint64_t host_free_floor_bytes; uint64_t host_free_bytes;
                 uint64_t ensure_failures; uint64_t over_cap_failures;
                 uint64_t background_stops; uint64_t pages_borrowed_total;
                 uint64_t pages_returned_total; uint64_t peak_promised_bytes;
                 uint64_t peak_taken_bytes; uint32_t region_count;
                 uint32_t flags; uint64_t sequence; } ma_pp_pool_stats_t;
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
ma_pp_result_t ma_pp_region_stats(ma_pp_region_t region, ma_pp_region_stats_t *out);
ma_pp_result_t ma_pp_pool_stats(ma_page_pool_t pool, ma_pp_pool_stats_t *out);
#ifdef __cplusplus
}
#endif
#endif
