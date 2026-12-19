/*
 * test_ma4_kvspill_contract.c -- MA4-W12 contract suite:
 * Surface C, KV host-spill arena. RECONCILED by
 * MA10-R6/W12-RECON against the landed W11 API in
 * include/mimir_spill.h.
 *
 * Scaffold -> landed mapping (full record in NOTES_MA4.md
 * addendum + W12_RECON_RECORD.md). The scaffold's whole
 * key/value model is gone in the landed API:
 *  - scaffold mimir_spill_create(cap, &out) -> landed
 *    mimir_spill_arena_create(parent, &config, &out): a
 *    real W9 parent arena is REQUIRED (NULL parent is
 *    INVALID, U-KVS-02(a)), config is
 *    mimir_spill_config_t {block_bytes (multiple of
 *    2 MiB), block_count, cap_bytes <= block_count *
 *    block_bytes, owner_tag_namespace}, and the spill cap
 *    is charged against the parent at create.
 *  - scaffold write(key,data,len,pinned) / read(key,...)
 *    -> landed block handles mimir_spill_block_t
 *    {index, generation}: mimir_spill_demote(owner, src,
 *    len, &block) stores bytes; mimir_spill_promote(block,
 *    dst, cap, &out_len) reads them back (block stays
 *    live); mimir_spill_block_alloc / _write / _read /
 *    _pin / _unpin / _free operate on handles. The key
 *    becomes the owner_tag recorded per block
 *    (mimir_spill_block_info.owner_tag).
 *  - scaffold evict_all(&evicted) -> landed
 *    mimir_spill_evict_oldest(bytes_target,
 *    &freed_bytes, &freed_blocks): evicts oldest UNPINNED
 *    first; counts are blocks AND bytes.
 *  - scaffold evict_key(key) (named eviction, pinned or
 *    not) -> landed mimir_spill_block_free(handle): free
 *    of a PINNED block is refused with MIMIR_SPILL_PINNED
 *    (the scaffold's "name overrides pin" rule did NOT
 *    land; unpin first, then free).
 *  - scaffold stats {cap, charged, blocks, pinned,
 *    cap_failures} -> landed mimir_spill_stats_t with
 *    live_blocks (not blocks), peak_charged_bytes,
 *    pinned_bytes, full_all_pinned_failures,
 *    evicted_blocks/bytes, demote/promote counters.
 *  - SP-05: full-and-all-pinned fails with the DISTINCT
 *    MIMIR_SPILL_FULL_ALL_PINNED and increments
 *    full_all_pinned_failures, NOT cap_failures as the
 *    scaffold's AT_CAP leg expected.
 *  - SP-12: destroy with live blocks is
 *    MIMIR_SPILL_BUSY in the landed contract (DESTROY-02),
 *    not OK as the scaffold said; double destroy is a
 *    defined NOT_FOUND.
 *  - SP-08 (promote) is no longer UNTESTED: landed
 *    mimir_spill_promote exists and is exercised in P1;
 *    a too-small promote destination is INVALID (P6).
 *
 * Standalone: NOT part of `make test` (see
 * tests/contract/run_ma4.sh). Deterministic.
 */
#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "mimir_alloc.h"
#include "mimir_arena.h"
#include "mimir_spill.h"

static long g_checks = 0;
static long g_failures = 0;

static void check(int ok, const char *label)
{
    g_checks++;
    if (!ok) {
        g_failures++;
        printf("FAIL: %s\n", label);
    }
}

#define BB ((uint64_t)2 * 1024 * 1024) /* one 2 MiB block */
/* Pin-owner amendment (landed concurrently, FREEZE-E1-2.2):
 * pin/unpin take a caller-chosen owner token; 0 is INVALID.
 * This suite pins under one token throughout. */
#define W12_PIN_OWNER ((mimir_spill_pin_owner_t)0x5712ull)
#define SENTINEL_S ((mimir_spill_arena_t *)(uintptr_t)0x5EEDB10Cu)

static void fill_pattern(unsigned char *buf, size_t n, unsigned char seed)
{
    size_t i;
    for (i = 0; i < n; i++) buf[i] = (unsigned char)(seed + (unsigned char)i);
}

static int pattern_ok(const unsigned char *buf, size_t n, unsigned char seed)
{
    size_t i;
    for (i = 0; i < n; i++)
        if (buf[i] != (unsigned char)(seed + (unsigned char)i)) return 0;
    return 1;
}

static mimir_arena_t *mk_parent(void)
{
    mimir_arena_t *p = NULL;
    if (mimir_arena_create(64 * BB, &p) != MIMIR_ARENA_OK) return NULL;
    return p;
}

static mimir_spill_arena_t *mk_spill(mimir_arena_t *p, uint64_t blocks)
{
    mimir_spill_config_t cfg;
    mimir_spill_arena_t *a = NULL;
    memset(&cfg, 0, sizeof cfg);
    cfg.block_bytes = BB;
    cfg.block_count = blocks;
    cfg.cap_bytes = blocks * BB;
    if (mimir_spill_arena_create(p, &cfg, &a) != MIMIR_SPILL_OK) return NULL;
    return a;
}

/* R0: regression + failure vocabulary. 4 checks. */
static void r0_regression(void)
{
    void *p = mimir_malloc(64);
    check(p != NULL, "R0 mimir_malloc non-null");
    if (p != NULL) {
        memset(p, 0xA5, 64);
        check(((unsigned char *)p)[63] == 0xA5, "R0 mimir_malloc writable");
        mimir_free(p);
    } else {
        check(0, "R0 mimir_malloc writable");
    }
    check(MIMIR_SPILL_OVER_CAP != MIMIR_SPILL_INVALID &&
          MIMIR_SPILL_OVER_CAP != MIMIR_SPILL_NOT_FOUND &&
          MIMIR_SPILL_INVALID != MIMIR_SPILL_NOT_FOUND,
          "R0 OVER_CAP / INVALID / NOT_FOUND are distinct");
    check(MIMIR_SPILL_FULL_ALL_PINNED != MIMIR_SPILL_OVER_CAP &&
          MIMIR_SPILL_FULL_ALL_PINNED != MIMIR_SPILL_INVALID &&
          MIMIR_SPILL_PINNED != MIMIR_SPILL_NOT_FOUND,
          "R0 FULL_ALL_PINNED and PINNED are distinct classes");
}

/* P1: create, demote/promote roundtrip, accounting
 * (SP-01, SP-02, SP-08, SP-10). 13 checks. */
static void p1_roundtrip(void)
{
    mimir_arena_t *parent = mk_parent();
    mimir_spill_arena_t *s = SENTINEL_S;
    mimir_spill_config_t cfg;
    mimir_spill_stats_t st;
    mimir_arena_stats_t pst;
    mimir_spill_block_info_t info;
    mimir_spill_block_t b;
    unsigned char wbuf[100], rbuf[100];
    uint64_t out_len = 0;
    check(parent != NULL, "P1 parent arena created (landed composition)");
    memset(&cfg, 0, sizeof cfg);
    cfg.block_bytes = BB; cfg.block_count = 4; cfg.cap_bytes = 0;
    check(mimir_spill_arena_create(parent, &cfg, &s) == MIMIR_SPILL_INVALID && s == SENTINEL_S,
          "P1 create cap 0 is INVALID and out untouched (C1 via A1)");
    cfg.cap_bytes = 4 * BB;
    check(mimir_spill_arena_create(NULL, &cfg, &s) == MIMIR_SPILL_INVALID && s == SENTINEL_S,
          "P1 create with NULL parent is INVALID (U-KVS-02(a))");
    s = mk_spill(parent, 4);
    check(s != NULL && s != SENTINEL_S, "P1 create ok");
    if (s == NULL || s == SENTINEL_S) {
        if (parent != NULL) (void)mimir_arena_destroy(parent);
        return;
    }
    fill_pattern(wbuf, sizeof(wbuf), 0x11);
    check(mimir_spill_demote(s, 1, wbuf, sizeof(wbuf), &b) == MIMIR_SPILL_OK,
          "P1 demote (write) ok");
    memset(rbuf, 0, sizeof(rbuf));
    check(mimir_spill_promote(s, b, rbuf, sizeof(rbuf), &out_len) == MIMIR_SPILL_OK,
          "P1 promote (read) ok (SP-02)");
    check(out_len == sizeof(wbuf), "P1 read length exact");
    check(pattern_ok(rbuf, sizeof(rbuf), 0x11), "P1 read bytes exact");
    check(mimir_spill_stats(s, &st) == MIMIR_SPILL_OK, "P1 stats ok (A7 via C1)");
    check(st.live_blocks == 1 && st.pinned_blocks == 0,
          "P1 one unpinned block; promote left the spilled copy live (SP-08)");
    check(st.charged_bytes == BB,
          "P1 charge is the whole 2 MiB block extent (C3/Q5, SP-10)");
    check(mimir_arena_stats(parent, &pst) == MIMIR_ARENA_OK && pst.charged_bytes == 4 * BB,
          "P1 spill cap is charged against the parent at create (C1)");
    check(mimir_spill_block_info(s, b, &info) == MIMIR_SPILL_OK &&
          info.live == 1 && info.owner_tag == 1 && info.written_bytes == sizeof(wbuf),
          "P1 block info records the owner tag and written length");
    (void)mimir_spill_block_free(s, b);
    (void)mimir_spill_arena_destroy(s);
    if (parent != NULL) (void)mimir_arena_destroy(parent);
}

/* P2: spill is inside the budget, not an escape hatch
 * (SP-03 / C1). 7 checks. */
static void p2_cap(void)
{
    mimir_arena_t *parent = mk_parent();
    mimir_spill_arena_t *s = (parent != NULL) ? mk_spill(parent, 2) : NULL;
    mimir_spill_stats_t st;
    unsigned char buf[16];
    mimir_spill_block_t b1, b2, b3;
    if (s == NULL) {
        check(0, "P2 setup create");
        if (parent != NULL) (void)mimir_arena_destroy(parent);
        return;
    }
    fill_pattern(buf, sizeof(buf), 0x22);
    check(mimir_spill_demote(s, 1, buf, sizeof(buf), &b1) == MIMIR_SPILL_OK,
          "P2 first block ok");
    check(mimir_spill_block_alloc(s, 2, &b2) == MIMIR_SPILL_OK,
          "P2 charge landing exactly at cap succeeds");
    b3.index = 4242; b3.generation = 4242;
    check(mimir_spill_demote(s, 3, buf, sizeof(buf), &b3) == MIMIR_SPILL_OVER_CAP,
          "P2 cap+1 block fails OVER_CAP (SP-03)");
    check(b3.index == 4242 && b3.generation == 4242,
          "P2 refused demote leaves the out handle untouched");
    check(mimir_spill_stats(s, &st) == MIMIR_SPILL_OK &&
          st.charged_bytes == 2 * BB, "P2 OVER_CAP made no partial charge");
    check(st.live_blocks == 2, "P2 refused demote stored no partial block");
    check(st.cap_failures == 1, "P2 cap_failures incremented exactly once (A5)");
    (void)mimir_spill_block_free(s, b1);
    (void)mimir_spill_block_free(s, b2);
    (void)mimir_spill_arena_destroy(s);
    if (parent != NULL) (void)mimir_arena_destroy(parent);
}

/* P3: the pin guarantee (SP-04, SP-06). 9 checks. */
static void p3_pin_guarantee(void)
{
    mimir_arena_t *parent = mk_parent();
    mimir_spill_arena_t *s = (parent != NULL) ? mk_spill(parent, 4) : NULL;
    mimir_spill_stats_t st;
    unsigned char wbuf[64], rbuf[64];
    uint64_t freed_bytes = 999, freed_blocks = 999, out_len = 0;
    mimir_spill_block_t b1, b2, b3;
    if (s == NULL) {
        check(0, "P3 setup create");
        if (parent != NULL) (void)mimir_arena_destroy(parent);
        return;
    }
    fill_pattern(wbuf, sizeof(wbuf), 0x33);
    check(mimir_spill_block_alloc(s, 1, &b1) == MIMIR_SPILL_OK &&
          mimir_spill_block_write(s, b1, 0, wbuf, sizeof(wbuf)) == MIMIR_SPILL_OK &&
          mimir_spill_block_pin(s, b1, W12_PIN_OWNER) == MIMIR_SPILL_OK,
          "P3 pinned block written and pinned ok");
    check(mimir_spill_block_alloc(s, 2, &b2) == MIMIR_SPILL_OK &&
          mimir_spill_block_write(s, b2, 0, wbuf, sizeof(wbuf)) == MIMIR_SPILL_OK,
          "P3 unpinned write 2 ok");
    check(mimir_spill_block_alloc(s, 3, &b3) == MIMIR_SPILL_OK &&
          mimir_spill_block_write(s, b3, 0, wbuf, sizeof(wbuf)) == MIMIR_SPILL_OK,
          "P3 unpinned write 3 ok");
    check(mimir_spill_evict_oldest(s, 10 * BB, &freed_bytes, &freed_blocks) == MIMIR_SPILL_OK,
          "P3 full-arena eviction pass ok");
    check(freed_blocks == 2 && freed_bytes == 2 * BB,
          "P3 pass evicted exactly the unpinned blocks, counts exact (C4/SP-06)");
    memset(rbuf, 0, sizeof(rbuf));
    check(mimir_spill_block_read(s, b1, 0, rbuf, sizeof(rbuf)) == MIMIR_SPILL_OK &&
          pattern_ok(rbuf, sizeof(rbuf), 0x33),
          "P3 pinned block survives the pass with contents intact (SP-04)");
    check(mimir_spill_promote(s, b2, rbuf, sizeof(rbuf), &out_len) == MIMIR_SPILL_NOT_FOUND,
          "P3 evicted block reads NOT_FOUND");
    check(mimir_spill_stats(s, &st) == MIMIR_SPILL_OK &&
          st.live_blocks == 1 && st.pinned_blocks == 1 && st.evicted_blocks == 2,
          "P3 accounting after pass: one pinned block remains, evictions counted");
    check(mimir_spill_block_unpin(s, b1, W12_PIN_OWNER) == MIMIR_SPILL_OK &&
          mimir_spill_block_free(s, b1) == MIMIR_SPILL_OK,
          "P3 cleanup: unpin then free ok");
    (void)mimir_spill_arena_destroy(s);
    if (parent != NULL) (void)mimir_arena_destroy(parent);
}

/* P4: full and all-pinned fails honestly (SP-05). 7 checks. */
static void p4_full_all_pinned(void)
{
    mimir_arena_t *parent = mk_parent();
    mimir_spill_arena_t *s = (parent != NULL) ? mk_spill(parent, 2) : NULL;
    mimir_spill_stats_t st;
    unsigned char wbuf[32], rbuf[32];
    uint64_t freed_bytes = 999, freed_blocks = 999;
    mimir_spill_block_t b1, b2, b3;
    if (s == NULL) {
        check(0, "P4 setup create");
        if (parent != NULL) (void)mimir_arena_destroy(parent);
        return;
    }
    fill_pattern(wbuf, sizeof(wbuf), 0x44);
    check(mimir_spill_block_alloc(s, 1, &b1) == MIMIR_SPILL_OK &&
          mimir_spill_block_write(s, b1, 0, wbuf, sizeof(wbuf)) == MIMIR_SPILL_OK &&
          mimir_spill_block_pin(s, b1, W12_PIN_OWNER) == MIMIR_SPILL_OK,
          "P4 pinned block 1 ok");
    check(mimir_spill_block_alloc(s, 2, &b2) == MIMIR_SPILL_OK &&
          mimir_spill_block_write(s, b2, 0, wbuf, sizeof(wbuf)) == MIMIR_SPILL_OK &&
          mimir_spill_block_pin(s, b2, W12_PIN_OWNER) == MIMIR_SPILL_OK,
          "P4 pinned block 2 fills the arena");
    check(mimir_spill_block_alloc(s, 3, &b3) == MIMIR_SPILL_FULL_ALL_PINNED,
          "P4 full-and-all-pinned fails honestly with FULL_ALL_PINNED (SP-05, landed class)");
    check(mimir_spill_evict_oldest(s, 10 * BB, &freed_bytes, &freed_blocks) == MIMIR_SPILL_OK &&
          freed_blocks == 0 && freed_bytes == 0,
          "P4 eviction pass frees nothing when all is pinned");
    check(mimir_spill_block_read(s, b1, 0, rbuf, sizeof(rbuf)) == MIMIR_SPILL_OK &&
          mimir_spill_block_read(s, b2, 0, rbuf, sizeof(rbuf)) == MIMIR_SPILL_OK,
          "P4 both pinned blocks still readable");
    check(mimir_spill_stats(s, &st) == MIMIR_SPILL_OK &&
          st.charged_bytes == 2 * BB && st.full_all_pinned_failures == 1,
          "P4 accounting exact: full_all_pinned_failures == 1");
    check(st.cap_failures == 0,
          "P4 landed split: the all-pinned failure is NOT a cap_failure");
    (void)mimir_spill_block_unpin(s, b1, W12_PIN_OWNER);
    (void)mimir_spill_block_unpin(s, b2, W12_PIN_OWNER);
    (void)mimir_spill_block_free(s, b1);
    (void)mimir_spill_block_free(s, b2);
    (void)mimir_spill_arena_destroy(s);
    if (parent != NULL) (void)mimir_arena_destroy(parent);
}

/* P5: named eviction and overwrite (SP-11, SP-13 landed form). 12 checks. */
static void p5_named_evict_overwrite(void)
{
    mimir_arena_t *parent = mk_parent();
    mimir_spill_arena_t *s = (parent != NULL) ? mk_spill(parent, 4) : NULL;
    mimir_spill_stats_t st;
    unsigned char wbuf[100], rbuf[100];
    uint64_t out_len = 0;
    mimir_spill_block_t b1, b2, b3;
    if (s == NULL) {
        check(0, "P5 setup create");
        if (parent != NULL) (void)mimir_arena_destroy(parent);
        return;
    }
    fill_pattern(wbuf, sizeof(wbuf), 0x55);
    check(mimir_spill_demote(s, 1, wbuf, sizeof(wbuf), &b1) == MIMIR_SPILL_OK,
          "P5 write block 1 ok");
    check(mimir_spill_demote(s, 2, wbuf, sizeof(wbuf), &b2) == MIMIR_SPILL_OK,
          "P5 write block 2 ok");
    check(mimir_spill_block_free(s, b1) == MIMIR_SPILL_OK,
          "P5 named eviction (block_free of the named handle) ok (C4)");
    check(mimir_spill_promote(s, b1, rbuf, sizeof(rbuf), &out_len) == MIMIR_SPILL_NOT_FOUND,
          "P5 named block is gone");
    check(mimir_spill_promote(s, b2, rbuf, sizeof(rbuf), &out_len) == MIMIR_SPILL_OK,
          "P5 unnamed block survives a named eviction");
    check(mimir_spill_block_free(s, b1) == MIMIR_SPILL_NOT_FOUND,
          "P5 freeing an absent block is NOT_FOUND");
    check(mimir_spill_block_alloc(s, 3, &b3) == MIMIR_SPILL_OK &&
          mimir_spill_block_pin(s, b3, W12_PIN_OWNER) == MIMIR_SPILL_OK,
          "P5 pinned block ok");
    check(mimir_spill_block_free(s, b3) == MIMIR_SPILL_PINNED,
          "P5 landed divergence: named free of a pinned block is PINNED, not an override (SP-13)");
    check(mimir_spill_block_unpin(s, b3, W12_PIN_OWNER) == MIMIR_SPILL_OK &&
          mimir_spill_block_free(s, b3) == MIMIR_SPILL_OK,
          "P5 after unpin the named free succeeds");
    fill_pattern(wbuf, 50, 0x66);
    check(mimir_spill_block_write(s, b2, 0, wbuf, 50) == MIMIR_SPILL_OK,
          "P5 overwrite of block 2's contents ok (SP-11 landed form)");
    check(mimir_spill_stats(s, &st) == MIMIR_SPILL_OK && st.live_blocks == 1,
          "P5 overwrite keeps exactly one block");
    memset(rbuf, 0, sizeof(rbuf));
    check(st.charged_bytes == BB &&
          mimir_spill_block_read(s, b2, 0, rbuf, 50) == MIMIR_SPILL_OK &&
          pattern_ok(rbuf, 50, 0x66),
          "P5 overwrite replaces contents and charge exactly, no double charge");
    (void)mimir_spill_block_free(s, b2);
    (void)mimir_spill_arena_destroy(s);
    if (parent != NULL) (void)mimir_arena_destroy(parent);
}

/* P6: invalid arguments, read errors, destroy discipline
 * (SP-07, SP-12 landed form). 12 checks. */
static void p6_invalid(void)
{
    mimir_arena_t *parent = mk_parent();
    mimir_spill_arena_t *s = (parent != NULL) ? mk_spill(parent, 4) : NULL;
    unsigned char wbuf[100], rbuf[100];
    uint64_t out_len = 0;
    mimir_spill_block_t b, bx;
    if (s == NULL) {
        check(0, "P6 setup create");
        if (parent != NULL) (void)mimir_arena_destroy(parent);
        return;
    }
    fill_pattern(wbuf, sizeof(wbuf), 0x77);
    check(mimir_spill_demote(s, 1, wbuf, sizeof(wbuf), &b) == MIMIR_SPILL_OK,
          "P6 setup demote ok");
    check(mimir_spill_block_free(s, b) == MIMIR_SPILL_OK &&
          mimir_spill_promote(s, b, rbuf, sizeof(rbuf), &out_len) == MIMIR_SPILL_NOT_FOUND,
          "P6 freed block is NOT_FOUND, distinct from INVALID (SP-07)");
    check(mimir_spill_block_alloc(s, 1, &b) == MIMIR_SPILL_OK &&
          mimir_spill_block_write(s, b, 0, wbuf, sizeof(wbuf)) == MIMIR_SPILL_OK,
          "P6 re-alloc and write ok");
    check(mimir_spill_block_write(s, b, 0, NULL, 16) == MIMIR_SPILL_INVALID,
          "P6 write NULL data with len > 0 is INVALID");
    check(mimir_spill_block_write(s, b, BB - 2, wbuf, 4) == MIMIR_SPILL_INVALID,
          "P6 write past the block end is INVALID");
    check(mimir_spill_demote(s, 1, wbuf, BB + 1, &bx) == MIMIR_SPILL_INVALID,
          "P6 demote longer than one block is INVALID");
    check(mimir_spill_promote(s, b, rbuf, 10, &out_len) == MIMIR_SPILL_INVALID,
          "P6 too-small promote destination is INVALID");
    check(mimir_spill_stats(s, NULL) == MIMIR_SPILL_INVALID,
          "P6 stats NULL out is INVALID");
    check(mimir_spill_arena_destroy(NULL) == MIMIR_SPILL_INVALID,
          "P6 destroy NULL is INVALID");
    check(mimir_spill_arena_destroy(s) == MIMIR_SPILL_BUSY,
          "P6 destroy with live blocks is BUSY (landed DESTROY-02; scaffold SP-12 said OK)");
    check(mimir_spill_block_free(s, b) == MIMIR_SPILL_OK &&
          mimir_spill_arena_destroy(s) == MIMIR_SPILL_OK,
          "P6 destroy of empty arena ok");
    check(mimir_spill_arena_destroy(s) == MIMIR_SPILL_NOT_FOUND,
          "P6 double destroy is a defined NOT_FOUND");
    if (parent != NULL) (void)mimir_arena_destroy(parent);
}

int main(void)
{
    printf("MA4-W12 KV host-spill arena contract suite (reconciled to landed W11 API)\n");
    printf("surface: present (landed include/mimir_spill.h)\n");
    r0_regression();
    p1_roundtrip();
    p2_cap();
    p3_pin_guarantee();
    p4_full_all_pinned();
    p5_named_evict_overwrite();
    p6_invalid();
    printf("CHECKS: %ld run, %ld failed\n", g_checks, g_failures);
    printf("RESULT: %s\n", g_failures == 0 ? "PASS" : "FAIL");
    return g_failures == 0 ? 0 : 1;
}
