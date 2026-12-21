/* test_r3_dlopen.c - MimirAlloc ALLFIX E7: the R3 consumer
 * route proof (dlopen/dlsym), untested by decision since
 * Phase 5 (LIMITATIONS O-11; SWEEP-A row 14). The proven
 * routes were R2 (dynamic link, test_e002 and the Z-series
 * consumers) and R1 (static); R3 - a consumer that loads the
 * built library at RUN TIME with dlopen and resolves every
 * public entry point with dlsym - had no proof.
 *
 * This program links against NOTHING of MimirAlloc: no
 * DT_NEEDED names the library (proven in the run by the
 * loader succeeding with the path given on the command
 * line), it includes no MimirAlloc header for declarations
 * it calls (the prototypes below are written from the
 * public header's contract text, as an outside consumer's
 * would be), and it resolves all thirteen public symbols
 * through dlsym, failing loudly on any missing one.
 *
 * Leg 1: dlopen build/libmimiralloc.so, resolve the 13
 * namespaced symbols, run a full alloc/free cycle through
 * the resolved pointers (malloc/calloc/realloc/
 * reallocarray/aligned family/usable_size/stats/trim),
 * dlclose.
 * Leg 2: dlopen build/libmimiralloc_interpose.so, resolve
 * a standard name (malloc/free) plus a namespaced one and
 * run a cycle through them - the interpose variant through
 * the same R3 road.
 *
 * Standalone on purpose: `make test-r3-dlopen`; NOT part of
 * `make test` (standing gate counts untouched).
 */
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Consumer-side declarations, from include/mimir_alloc.h. */
struct r3_stats_v1 {
    uint32_t struct_version;
    uint32_t struct_size;
    uint64_t rest[(sizeof(uint64_t) * 8)];
};
typedef void *(*malloc_fn)(size_t);
typedef void (*free_fn)(void *);
typedef void *(*calloc_fn)(size_t, size_t);
typedef void *(*realloc_fn)(void *, size_t);
typedef void *(*reallocarray_fn)(void *, size_t, size_t);
typedef int (*trim_fn)(size_t);
typedef void *(*aligned_alloc_fn)(size_t, size_t);
typedef int (*posix_memalign_fn)(void **, size_t, size_t);
typedef void *(*memalign_fn)(size_t, size_t);
typedef void *(*valloc_fn)(size_t);
typedef size_t (*usable_fn)(const void *);
typedef int (*snapshot_fn)(void *);

static int checks_run = 0;
static int checks_failed = 0;
#define CHECK(cond) do { checks_run++; if (cond) { printf("  [ok] %s\n", #cond); } else { checks_failed++; printf("  [FAIL] %s (line %d)\n", #cond, __LINE__); } } while (0)

static void *sym(void *h, const char *name)
{
    dlerror();
    void *p = dlsym(h, name);
    CHECK(p != NULL);
    if (!p) printf("    dlsym(%s): %s\n", name, dlerror());
    return p;
}

int main(int argc, char **argv)
{
    if (argc != 3) { printf("usage: %s <libmimiralloc.so> <libmimiralloc_interpose.so>\n", argv[0]); return 2; }
    printf("R3 consumer test (dlopen/dlsym route, no link-time dependency)\n");
    /* ---- Leg 1: the default library through R3 ---- */
    printf("-- leg 1: %s --\n", argv[1]);
    void *h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    CHECK(h != NULL);
    if (!h) { printf("  dlopen: %s\n", dlerror()); printf("CHECKS: %d run, %d failed\nRESULT: FAIL\n", checks_run, checks_failed); return 1; }
    malloc_fn p_malloc = (malloc_fn)sym(h, "mimir_malloc");
    free_fn p_free = (free_fn)sym(h, "mimir_free");
    calloc_fn p_calloc = (calloc_fn)sym(h, "mimir_calloc");
    realloc_fn p_realloc = (realloc_fn)sym(h, "mimir_realloc");
    reallocarray_fn p_reallocarray = (reallocarray_fn)sym(h, "mimir_reallocarray");
    trim_fn p_trim = (trim_fn)sym(h, "mimir_trim");
    aligned_alloc_fn p_aligned = (aligned_alloc_fn)sym(h, "mimir_aligned_alloc");
    posix_memalign_fn p_posix = (posix_memalign_fn)sym(h, "mimir_posix_memalign");
    memalign_fn p_memalign = (memalign_fn)sym(h, "mimir_memalign");
    valloc_fn p_valloc = (valloc_fn)sym(h, "mimir_valloc");
    valloc_fn p_pvalloc = (valloc_fn)sym(h, "mimir_pvalloc");
    usable_fn p_usable = (usable_fn)sym(h, "mimir_usable_size");
    snapshot_fn p_snap = (snapshot_fn)sym(h, "mimir_stats_snapshot");
    if (checks_failed) { printf("CHECKS: %d run, %d failed\nRESULT: FAIL\n", checks_run, checks_failed); return 1; }
    unsigned char *a = p_malloc(64);
    CHECK(a != NULL);
    if (a) { memset(a, 0xA5, 64); CHECK(a[0] == 0xA5 && a[63] == 0xA5); CHECK(p_usable(a) >= 64); }
    unsigned char *z = p_calloc(16, 8);
    CHECK(z != NULL);
    if (z) { int zero = 1; for (int i = 0; i < 128; i++) if (z[i]) zero = 0; CHECK(zero); }
    a = p_realloc(a, 4096);
    CHECK(a != NULL);
    if (a) { CHECK(a[0] == 0xA5); memset(a, 0x3C, 4096); CHECK(a[4095] == 0x3C); }
    z = p_reallocarray(z, 32, 8);
    CHECK(z != NULL);
    void *al = p_aligned(64, 128);
    CHECK(al != NULL && ((uintptr_t)al % 64) == 0);
    void *pm = NULL;
    CHECK(p_posix(&pm, 64, 128) == 0 && pm != NULL && ((uintptr_t)pm % 64) == 0);
    void *ma = p_memalign(64, 128);
    CHECK(ma != NULL && ((uintptr_t)ma % 64) == 0);
    void *va = p_valloc(100);
    CHECK(va != NULL); if (va) { ((unsigned char *)va)[0] = 1; CHECK(((unsigned char *)va)[0] == 1); }
    void *pv = p_pvalloc(100);
    CHECK(pv != NULL);
    /* stats through the resolved pointer: the consumer
     * struct is versioned; struct_size must be filled by
     * the callee per the public contract. A local buffer
     * of the header's full size is used opaquely. */
    static uint64_t snapbuf[256];
    memset(snapbuf, 0, sizeof snapbuf);
    CHECK(p_snap(snapbuf) == 0);
    uint32_t snap_version = 0, snap_size = 0;
    memcpy(&snap_version, snapbuf, sizeof snap_version);
    memcpy(&snap_size, (const char *)snapbuf + sizeof(uint32_t), sizeof snap_size);
    CHECK(snap_version == 1u); /* struct_version */
    CHECK(snap_size > 0); /* struct_size filled by callee */
    int tr = p_trim(0); CHECK(tr == 0 || tr == 1); /* contract: exactly 0 or 1 */
    p_free(a); p_free(z); p_free(al); p_free(pm); p_free(ma); p_free(va); p_free(pv);
    p_free(NULL); /* defined no-op through the pointer */
    CHECK(dlclose(h) == 0);
    /* ---- Leg 2: the interpose variant through R3 ---- */
    printf("-- leg 2: %s --\n", argv[2]);
    void *h2 = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL);
    CHECK(h2 != NULL);
    if (!h2) { printf("  dlopen: %s\n", dlerror()); printf("CHECKS: %d run, %d failed\nRESULT: FAIL\n", checks_run, checks_failed); return 1; }
    malloc_fn s_malloc = (malloc_fn)sym(h2, "malloc");
    free_fn s_free = (free_fn)sym(h2, "free");
    malloc_fn n_malloc = (malloc_fn)sym(h2, "mimir_malloc");
    if (s_malloc && s_free && n_malloc) {
        unsigned char *q = s_malloc(256);
        CHECK(q != NULL);
        if (q) { memset(q, 0x77, 256); CHECK(q[255] == 0x77); }
        s_free(q);
        unsigned char *r = n_malloc(32);
        CHECK(r != NULL);
        s_free(r); /* same allocator instance: interpose free of a namespaced block */
    }
    CHECK(dlclose(h2) == 0);
    printf("CHECKS: %d run, %d failed\n", checks_run, checks_failed);
    if (checks_failed == 0) { printf("RESULT: PASS\n"); return 0; }
    printf("RESULT: FAIL\n");
    return 1;
}
