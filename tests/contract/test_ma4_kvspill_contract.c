/*
 * test_ma4_kvspill_contract.c -- MA4-W12 contract
 * suite: Surface C, KV host-spill arena.
 *
 * Written against the MA4 spill clause scaffold
 * (tests/contract/NOTES_MA4.md, clauses SP-01..SP-13),
 * derived from the shared interface note W7 section
 * 1.3 (C1-C6) + Q5 default and the W3 section 4.2 case
 * checklist. The W6 contract document had not landed
 * when this suite was written; the scaffold is marked
 * as such in NOTES_MA4.md.
 *
 * Standalone: NOT part of `make test` (see
 * tests/contract/run_ma4.sh).
 *
 * Weak-symbol discipline as in the arena suite: absent
 * surface = planned checks recorded failed, never
 * green; regression legs run for real on every core.
 *
 * Centres: the pin guarantee (pinned blocks survive a
 * full-arena eviction pass) and honest failure when
 * the arena is full and everything left is pinned.
 */
#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "mimir_alloc.h"
#include "mimir_ma4_surface.h"

extern int mimir_spill_create(size_t cap, mimir_spill_t **out) __attribute__((weak));
extern int mimir_spill_destroy(mimir_spill_t *s) __attribute__((weak));
extern int mimir_spill_write(mimir_spill_t *s, uint64_t key, const void *data, size_t len, int pinned) __attribute__((weak));
extern int mimir_spill_read(mimir_spill_t *s, uint64_t key, void *buf, size_t cap, size_t *out_len) __attribute__((weak));
extern int mimir_spill_evict_key(mimir_spill_t *s, uint64_t key) __attribute__((weak));
extern int mimir_spill_evict_all(mimir_spill_t *s, size_t *evicted_out) __attribute__((weak));
extern int mimir_spill_query(mimir_spill_t *s, struct mimir_spill_stats *out) __attribute__((weak));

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

static void fail_planned(long n, const char *phase)
{
    long i;
    for (i = 0; i < n; i++) {
        g_checks++;
        g_failures++;
    }
    printf("FAIL: %s: %ld planned checks failed (kvspill surface absent)\n", phase, n);
}

static int surface_present(void)
{
    return mimir_spill_create != NULL && mimir_spill_destroy != NULL &&
           mimir_spill_write != NULL && mimir_spill_read != NULL &&
           mimir_spill_evict_key != NULL && mimir_spill_evict_all != NULL &&
           mimir_spill_query != NULL;
}

#define MIB ((size_t)1048576)
#define PAGE MIMIR_PAGEPOOL_PAGE_BYTES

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

/* R0: regression + failure vocabulary. 4 checks, always real. */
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
    check(MIMIR_MA4_AT_CAP != MIMIR_MA4_INVALID &&
          MIMIR_MA4_AT_CAP != MIMIR_MA4_NOT_FOUND &&
          MIMIR_MA4_INVALID != MIMIR_MA4_NOT_FOUND,
          "R0 AT_CAP / INVALID / NOT_FOUND are distinct");
    check(MIMIR_MA4_OS_FAILURE != MIMIR_MA4_AT_CAP &&
          MIMIR_MA4_OS_FAILURE != MIMIR_MA4_INVALID,
          "R0 OS_FAILURE distinct from AT_CAP and INVALID");
}

/* P1: create, write, read back, accounting (SP-01, SP-02, SP-10). 9 checks. */
static void p1_roundtrip(void)
{
    mimir_spill_t *s = NULL;
    struct mimir_spill_stats st;
    unsigned char wbuf[100], rbuf[100];
    size_t out_len = 0;
    if (!surface_present()) { fail_planned(9, "P1"); return; }
    fill_pattern(wbuf, sizeof(wbuf), 0x11);
    check(mimir_spill_create(0, &s) == MIMIR_MA4_INVALID,
          "P1 create cap 0 is INVALID (C1 via A1)");
    check(mimir_spill_create(8 * MIB, &s) == MIMIR_MA4_OK && s != NULL,
          "P1 create ok");
    check(mimir_spill_write(s, 1, wbuf, sizeof(wbuf), 0) == MIMIR_MA4_OK,
          "P1 write ok");
    check(mimir_spill_read(s, 1, rbuf, sizeof(rbuf), &out_len) == MIMIR_MA4_OK,
          "P1 read ok (SP-02)");
    check(out_len == sizeof(wbuf), "P1 read length exact");
    check(pattern_ok(rbuf, sizeof(rbuf), 0x11), "P1 read bytes exact");
    check(mimir_spill_query(s, &st) == MIMIR_MA4_OK, "P1 query ok (A7 via C1)");
    check(st.blocks == 1 && st.pinned_blocks == 0, "P1 one unpinned block");
    check(st.charged_bytes == PAGE,
          "P1 charge is the page-rounded extent (C3/Q5, SP-10)");
    if (s != NULL) (void)mimir_spill_destroy(s);
}

/* P2: spill is inside the budget, not an escape hatch
 * (SP-03 / C1). 6 checks. */
static void p2_cap(void)
{
    mimir_spill_t *s = NULL;
    struct mimir_spill_stats st;
    unsigned char buf[16], rbuf[16];
    size_t out_len = 0;
    if (!surface_present()) { fail_planned(6, "P2"); return; }
    fill_pattern(buf, sizeof(buf), 0x22);
    if (mimir_spill_create(4 * MIB, &s) != MIMIR_MA4_OK) {
        fail_planned(6, "P2 (setup create failed)");
        return;
    }
    check(mimir_spill_write(s, 1, buf, sizeof(buf), 0) == MIMIR_MA4_OK,
          "P2 first block ok");
    check(mimir_spill_write(s, 2, buf, sizeof(buf), 0) == MIMIR_MA4_OK,
          "P2 charge landing exactly at cap succeeds");
    check(mimir_spill_write(s, 3, buf, sizeof(buf), 0) == MIMIR_MA4_AT_CAP,
          "P2 cap+1 block fails AT_CAP (SP-03)");
    check(mimir_spill_read(s, 3, rbuf, sizeof(rbuf), &out_len) == MIMIR_MA4_NOT_FOUND,
          "P2 refused write stored no partial block");
    check(mimir_spill_query(s, &st) == MIMIR_MA4_OK &&
          st.charged_bytes == 4 * MIB, "P2 AT_CAP made no partial charge");
    check(st.cap_failures == 1, "P2 cap_failures incremented exactly once (A5)");
    (void)mimir_spill_destroy(s);
}

/* P3: the pin guarantee (SP-04). 9 checks. */
static void p3_pin_guarantee(void)
{
    mimir_spill_t *s = NULL;
    struct mimir_spill_stats st;
    unsigned char wbuf[64], rbuf[64];
    size_t evicted = 999, out_len = 0;
    if (!surface_present()) { fail_planned(9, "P3"); return; }
    if (mimir_spill_create(8 * MIB, &s) != MIMIR_MA4_OK) {
        fail_planned(9, "P3 (setup create failed)");
        return;
    }
    fill_pattern(wbuf, sizeof(wbuf), 0x33);
    check(mimir_spill_write(s, 1, wbuf, sizeof(wbuf), 1) == MIMIR_MA4_OK,
          "P3 pinned write ok");
    check(mimir_spill_write(s, 2, wbuf, sizeof(wbuf), 0) == MIMIR_MA4_OK,
          "P3 unpinned write 2 ok");
    check(mimir_spill_write(s, 3, wbuf, sizeof(wbuf), 0) == MIMIR_MA4_OK,
          "P3 unpinned write 3 ok");
    check(mimir_spill_evict_all(s, &evicted) == MIMIR_MA4_OK,
          "P3 full-arena eviction pass ok");
    check(evicted == 2, "P3 pass evicted exactly the unpinned blocks (C4)");
    check(mimir_spill_read(s, 1, rbuf, sizeof(rbuf), &out_len) == MIMIR_MA4_OK,
          "P3 pinned block survives the full eviction pass (SP-04)");
    check(out_len == sizeof(wbuf) && pattern_ok(rbuf, sizeof(rbuf), 0x33),
          "P3 pinned contents intact after the pass");
    check(mimir_spill_read(s, 2, rbuf, sizeof(rbuf), &out_len) == MIMIR_MA4_NOT_FOUND,
          "P3 evicted block reads NOT_FOUND");
    check(mimir_spill_query(s, &st) == MIMIR_MA4_OK &&
          st.blocks == 1 && st.pinned_blocks == 1,
          "P3 accounting after pass: one pinned block remains");
    (void)mimir_spill_destroy(s);
}

/* P4: full and all-pinned fails honestly (SP-05). 6 checks. */
static void p4_full_all_pinned(void)
{
    mimir_spill_t *s = NULL;
    struct mimir_spill_stats st;
    unsigned char wbuf[32], rbuf[32];
    size_t evicted = 999, out_len = 0;
    if (!surface_present()) { fail_planned(6, "P4"); return; }
    if (mimir_spill_create(4 * MIB, &s) != MIMIR_MA4_OK) {
        fail_planned(6, "P4 (setup create failed)");
        return;
    }
    fill_pattern(wbuf, sizeof(wbuf), 0x44);
    check(mimir_spill_write(s, 1, wbuf, sizeof(wbuf), 1) == MIMIR_MA4_OK,
          "P4 pinned block 1 ok");
    check(mimir_spill_write(s, 2, wbuf, sizeof(wbuf), 1) == MIMIR_MA4_OK,
          "P4 pinned block 2 fills the arena");
    check(mimir_spill_write(s, 3, wbuf, sizeof(wbuf), 0) == MIMIR_MA4_AT_CAP,
          "P4 full-and-all-pinned fails honestly with AT_CAP (SP-05)");
    check(mimir_spill_evict_all(s, &evicted) == MIMIR_MA4_OK && evicted == 0,
          "P4 eviction pass frees nothing when all is pinned");
    check(mimir_spill_read(s, 1, rbuf, sizeof(rbuf), &out_len) == MIMIR_MA4_OK &&
          mimir_spill_read(s, 2, rbuf, sizeof(rbuf), &out_len) == MIMIR_MA4_OK,
          "P4 both pinned blocks still readable");
    check(mimir_spill_query(s, &st) == MIMIR_MA4_OK &&
          st.charged_bytes == 4 * MIB && st.cap_failures == 1,
          "P4 accounting exact after honest failure");
    (void)mimir_spill_destroy(s);
}

/* P5: named eviction and overwrite (SP-06, SP-11, C4). 11 checks. */
static void p5_named_evict_overwrite(void)
{
    mimir_spill_t *s = NULL;
    struct mimir_spill_stats st;
    unsigned char wbuf[100], rbuf[100];
    size_t out_len = 0;
    if (!surface_present()) { fail_planned(11, "P5"); return; }
    if (mimir_spill_create(8 * MIB, &s) != MIMIR_MA4_OK) {
        fail_planned(11, "P5 (setup create failed)");
        return;
    }
    fill_pattern(wbuf, sizeof(wbuf), 0x55);
    check(mimir_spill_write(s, 1, wbuf, sizeof(wbuf), 0) == MIMIR_MA4_OK,
          "P5 write key 1 ok");
    check(mimir_spill_write(s, 2, wbuf, sizeof(wbuf), 0) == MIMIR_MA4_OK,
          "P5 write key 2 ok");
    check(mimir_spill_evict_key(s, 1) == MIMIR_MA4_OK,
          "P5 evict of the named key ok (C4: Ugla names the victim)");
    check(mimir_spill_read(s, 1, rbuf, sizeof(rbuf), &out_len) == MIMIR_MA4_NOT_FOUND,
          "P5 named key is gone");
    check(mimir_spill_read(s, 2, rbuf, sizeof(rbuf), &out_len) == MIMIR_MA4_OK,
          "P5 unnamed key survives a named eviction");
    check(mimir_spill_evict_key(s, 1) == MIMIR_MA4_NOT_FOUND,
          "P5 evicting an absent key is NOT_FOUND");
    check(mimir_spill_write(s, 3, wbuf, sizeof(wbuf), 1) == MIMIR_MA4_OK,
          "P5 pinned write ok");
    check(mimir_spill_evict_key(s, 3) == MIMIR_MA4_OK,
          "P5 named eviction of a pinned block is the owner's order (C4)");
    fill_pattern(wbuf, 50, 0x66);
    check(mimir_spill_write(s, 2, wbuf, 50, 0) == MIMIR_MA4_OK,
          "P5 overwrite of key 2 ok (SP-11)");
    check(mimir_spill_query(s, &st) == MIMIR_MA4_OK && st.blocks == 1,
          "P5 overwrite keeps exactly one block for the key");
    check(st.charged_bytes == PAGE,
          "P5 overwrite replaces the charge exactly, no double charge");
    (void)mimir_spill_destroy(s);
}

/* P6: invalid arguments and read errors (SP-07, SP-12). 9 checks. */
static void p6_invalid(void)
{
    mimir_spill_t *s = NULL;
    unsigned char wbuf[100], rbuf[100];
    size_t out_len = 0;
    if (!surface_present()) { fail_planned(9, "P6"); return; }
    if (mimir_spill_create(8 * MIB, &s) != MIMIR_MA4_OK) {
        fail_planned(9, "P6 (setup create failed)");
        return;
    }
    fill_pattern(wbuf, sizeof(wbuf), 0x77);
    check(mimir_spill_read(s, 42, rbuf, sizeof(rbuf), &out_len) == MIMIR_MA4_NOT_FOUND,
          "P6 absent key is NOT_FOUND, distinct from INVALID (SP-07)");
    check(mimir_spill_read(s, 42, NULL, sizeof(rbuf), &out_len) == MIMIR_MA4_INVALID,
          "P6 read with NULL buffer is INVALID");
    check(mimir_spill_write(s, 1, NULL, 16, 0) == MIMIR_MA4_INVALID,
          "P6 write NULL data with len > 0 is INVALID");
    check(mimir_spill_write(s, 1, wbuf, 0, 0) == MIMIR_MA4_INVALID,
          "P6 zero-length write is INVALID");
    check(mimir_spill_write(s, 1, wbuf, sizeof(wbuf), 0) == MIMIR_MA4_OK,
          "P6 setup write ok");
    out_len = 0;
    check(mimir_spill_read(s, 1, rbuf, 10, &out_len) == MIMIR_MA4_INVALID &&
          out_len == sizeof(wbuf),
          "P6 too-small buffer is INVALID and reports the needed length");
    check(mimir_spill_query(s, NULL) == MIMIR_MA4_INVALID,
          "P6 query NULL out is INVALID");
    check(mimir_spill_destroy(NULL) == MIMIR_MA4_INVALID,
          "P6 destroy NULL is INVALID");
    check(mimir_spill_destroy(s) == MIMIR_MA4_OK,
          "P6 destroy with live blocks ok (SP-12)");
}

int main(void)
{
    printf("MA4-W12 KV host-spill arena contract suite\n");
    printf("surface: %s\n", surface_present() ? "present" : "absent");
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
