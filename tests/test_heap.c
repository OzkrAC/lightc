/*
 * test_heap.c — tests for lightc heap allocator.
 */

#include "test.h"
#include <lightc/heap.h>
#include <lightc/signal.h>
#include <lightc/string.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <lightc/time.h>
#include <stdatomic.h>
#include "../src/kernel.h"   /* CLONE_VM, CLONE_VFORK */

/* ===== lc_heap_allocate — basic ===== */

static void test_heap_allocate_basic(void) {
    lc_result_ptr r = lc_heap_allocate(64);
    TEST_ASSERT_PTR_OK(r);
    void *ptr = r.value;

    /* Write and read back */
    uint8_t *bytes = (uint8_t *)ptr;
    for (int i = 0; i < 64; i++) {
        bytes[i] = (uint8_t)(i * 3);
    }
    for (int i = 0; i < 64; i++) {
        TEST_ASSERT_EQ(bytes[i], (uint8_t)(i * 3));
    }

    lc_heap_free(ptr);
}

/* ===== lc_heap_allocate with size 0 ===== */

static void test_heap_allocate_zero(void) {
    lc_result_ptr r = lc_heap_allocate(0);
    TEST_ASSERT_PTR_OK(r);
    lc_heap_free(r.value);
}

/* ===== lc_heap_allocate_zeroed ===== */

static void test_heap_allocate_zeroed(void) {
    lc_result_ptr r = lc_heap_allocate_zeroed(128);
    TEST_ASSERT_PTR_OK(r);
    void *ptr = r.value;

    uint8_t *bytes = (uint8_t *)ptr;
    for (int i = 0; i < 128; i++) {
        TEST_ASSERT_EQ(bytes[i], (uint8_t)0);
    }

    lc_heap_free(ptr);
}

/* ===== lc_heap_free — free and re-allocate ===== */

static void test_heap_free_and_realloc(void) {
    lc_result_ptr r = lc_heap_allocate(64);
    TEST_ASSERT_PTR_OK(r);
    lc_heap_free(r.value);

    /* Re-allocate — should not crash */
    lc_result_ptr r2 = lc_heap_allocate(64);
    TEST_ASSERT_PTR_OK(r2);
    lc_heap_free(r2.value);
}

/* ===== lc_heap_free(NULL) ===== */

static void test_heap_free_null(void) {
    /* Should not crash */
    lc_heap_free(NULL);
}

/* ===== lc_heap_reallocate — grow ===== */

static void test_heap_reallocate_grow(void) {
    lc_result_ptr r = lc_heap_allocate(16);
    TEST_ASSERT_PTR_OK(r);
    void *ptr = r.value;

    /* Write data */
    uint8_t *bytes = (uint8_t *)ptr;
    for (int i = 0; i < 16; i++) {
        bytes[i] = (uint8_t)(i + 1);
    }

    /* Grow */
    lc_result_ptr r2 = lc_heap_reallocate(ptr, 256);
    TEST_ASSERT_PTR_OK(r2);
    void *ptr2 = r2.value;

    /* Original data preserved */
    uint8_t *bytes2 = (uint8_t *)ptr2;
    for (int i = 0; i < 16; i++) {
        TEST_ASSERT_EQ(bytes2[i], (uint8_t)(i + 1));
    }

    lc_heap_free(ptr2);
}

/* ===== lc_heap_reallocate — shrink ===== */

static void test_heap_reallocate_shrink(void) {
    lc_result_ptr r = lc_heap_allocate(256);
    TEST_ASSERT_PTR_OK(r);
    void *ptr = r.value;

    /* Write data */
    uint8_t *bytes = (uint8_t *)ptr;
    for (int i = 0; i < 256; i++) {
        bytes[i] = (uint8_t)(i & 0xFF);
    }

    /* Shrink */
    lc_result_ptr r2 = lc_heap_reallocate(ptr, 32);
    TEST_ASSERT_PTR_OK(r2);
    void *ptr2 = r2.value;

    /* First 32 bytes preserved */
    uint8_t *bytes2 = (uint8_t *)ptr2;
    for (int i = 0; i < 32; i++) {
        TEST_ASSERT_EQ(bytes2[i], (uint8_t)(i & 0xFF));
    }

    lc_heap_free(ptr2);
}

/* ===== lc_heap_reallocate(NULL, size) — acts as allocate ===== */

static void test_heap_reallocate_null(void) {
    lc_result_ptr r = lc_heap_reallocate(NULL, 64);
    TEST_ASSERT_PTR_OK(r);
    void *ptr = r.value;

    /* Write and read */
    uint8_t *bytes = (uint8_t *)ptr;
    bytes[0] = 0xAA;
    bytes[63] = 0xBB;
    TEST_ASSERT_EQ(bytes[0], (uint8_t)0xAA);
    TEST_ASSERT_EQ(bytes[63], (uint8_t)0xBB);

    lc_heap_free(ptr);
}

/* ===== lc_heap_reallocate(ptr, 0) — acts as free, returns NULL ===== */

static void test_heap_reallocate_to_zero(void) {
    lc_result_ptr r = lc_heap_allocate(64);
    TEST_ASSERT_PTR_OK(r);

    lc_result_ptr r2 = lc_heap_reallocate(r.value, 0);
    TEST_ASSERT_NULL(r2.value);
}

/* ===== Various bucket sizes ===== */

static void test_heap_bucket_sizes(void) {
    static const size_t sizes[] = {32, 64, 128, 256, 512, 1024, 2048, 4096};

    for (int i = 0; i < 8; i++) {
        size_t sz = sizes[i];
        lc_result_ptr r = lc_heap_allocate(sz);
        TEST_ASSERT_PTR_OK(r);
        void *ptr = r.value;

        /* Write first and last byte */
        uint8_t *bytes = (uint8_t *)ptr;
        bytes[0] = 0xDE;
        bytes[sz - 1] = 0xAD;
        TEST_ASSERT_EQ(bytes[0], (uint8_t)0xDE);
        TEST_ASSERT_EQ(bytes[sz - 1], (uint8_t)0xAD);

        lc_heap_free(ptr);
    }
}

/* ===== Large allocation (mmap path) ===== */

static void test_heap_large_allocation(void) {
    /* Allocate > 4096 to trigger the BUCKET_LARGE / mmap path */
    size_t sz = 8192;
    lc_result_ptr r = lc_heap_allocate(sz);
    TEST_ASSERT_PTR_OK(r);
    void *ptr = r.value;

    /* Write and read across the allocation */
    uint8_t *bytes = (uint8_t *)ptr;
    for (size_t i = 0; i < sz; i++) {
        bytes[i] = (uint8_t)(i & 0xFF);
    }
    for (size_t i = 0; i < sz; i++) {
        TEST_ASSERT_EQ(bytes[i], (uint8_t)(i & 0xFF));
    }

    lc_heap_free(ptr);
}

/* ===== H2 regression: large cache must not leak a reused mapping's tail ===== */

/*
 * Best-fit reuse can serve a large request from a bigger cached mapping. The
 * bug: the header recorded only the requested size, so free recomputed a
 * smaller page count and orphaned (leaked) the mapping's tail pages — the
 * mapping could then never again satisfy a request as large as its true size.
 *
 * Detected by pointer identity (build-independent): a cached mapping is reused
 * at the same base address. We cache one big mapping, reuse it for a smaller
 * request, free it, then re-request the original big size. If the true size
 * survived in the cache the same mapping comes back; if the tail leaked, the
 * cache entry shrank, the big request can't reuse it, and a different mapping
 * is returned. Sizes are chosen (33 vs 17 pages) so nothing else the suite
 * leaves cached (<= a few pages) interferes with best-fit selection.
 */
static void test_heap_large_cache_no_tail_leak(void) {
    const size_t big   = 32 * 4096;  /* needs 33 pages including the header */
    const size_t small = 16 * 4096;  /* needs 17 pages including the header */

    /* Cache a big mapping. */
    lc_result_ptr a = lc_heap_allocate(big);
    TEST_ASSERT_PTR_OK(a);
    void *base = a.value;
    lc_heap_free(a.value);

    /* Reuse it for a smaller request; same base confirms the size-mismatched
     * reuse actually happened (precondition for the leak to matter). */
    lc_result_ptr b = lc_heap_allocate(small);
    TEST_ASSERT_PTR_OK(b);
    TEST_ASSERT_EQ((uintptr_t)b.value, (uintptr_t)base);
    lc_heap_free(b.value);

    /* Re-request the original big size. With the tail intact the same mapping
     * is reused; if it leaked, a fresh (different) mapping comes back. */
    lc_result_ptr c = lc_heap_allocate(big);
    TEST_ASSERT_PTR_OK(c);
    TEST_ASSERT_EQ((uintptr_t)c.value, (uintptr_t)base);

    /* The full big extent must be writable — proves the mapping is really big. */
    uint8_t *bytes = (uint8_t *)c.value;
    bytes[0] = 0x11;
    bytes[big - 1] = 0x22;
    TEST_ASSERT_EQ(bytes[0], (uint8_t)0x11);
    TEST_ASSERT_EQ(bytes[big - 1], (uint8_t)0x22);

    lc_heap_free(c.value);
}

/* ===== Integer-overflow hardening (H3) ===== */

static void test_heap_allocate_size_overflow(void) {
    /* size + HEADER_SIZE wraps: an unchecked find_bucket maps SIZE_MAX to
     * bucket 0 and returns a 32-byte block claiming SIZE_MAX usable bytes —
     * a guaranteed heap overflow at first use. Must fail cleanly. */
    lc_result_ptr r = lc_heap_allocate(SIZE_MAX);
    TEST_ASSERT_PTR_ERR(r);
    TEST_ASSERT_EQ(r.error, LC_ERR_NOMEM);

    /* Wraps only after adding the header — same failure mode. */
    r = lc_heap_allocate(SIZE_MAX - 8);
    TEST_ASSERT_PTR_ERR(r);
    TEST_ASSERT_EQ(r.error, LC_ERR_NOMEM);

    /* Huge but non-wrapping: takes the large path, page round-up must not
     * wrap either; mmap rejects it and the error propagates cleanly. */
    r = lc_heap_allocate(SIZE_MAX / 2);
    TEST_ASSERT_PTR_ERR(r);
    TEST_ASSERT_EQ(r.error, LC_ERR_NOMEM);

    /* Reallocate to a wrapping size must fail and leave the block intact. */
    lc_result_ptr small = lc_heap_allocate(64);
    TEST_ASSERT_PTR_OK(small);
    uint8_t *bytes = (uint8_t *)small.value;
    bytes[0] = 0xAB;
    bytes[63] = 0xCD;

    lc_result_ptr grown = lc_heap_reallocate(small.value, SIZE_MAX);
    TEST_ASSERT_PTR_ERR(grown);
    TEST_ASSERT_EQ(bytes[0], (uint8_t)0xAB);
    TEST_ASSERT_EQ(bytes[63], (uint8_t)0xCD);

    lc_heap_free(small.value);
}

/* ===== M8: every allocation is 16-byte aligned ===== */

/*
 * The heap documents 16-byte alignment (SSE / _Atomic __int128). A block starts
 * 16-aligned and the user pointer is block + 16-byte header, so the stride (the
 * bucket size) must be a multiple of 16 or odd-indexed blocks come back
 * 8-mod-16. Allocate many blocks of each small size consecutively (filling
 * successive indices in a page, so odd indices are exercised) and require every
 * returned pointer to be 16-aligned. Sizes 24 and 40 map to the buckets whose
 * strides were formerly 40 and 56 — the ones that misaligned.
 */
#define ALIGN_BATCH 64
static void *align_ptrs[ALIGN_BATCH];

static void test_heap_block_alignment(void) {
    static const size_t sizes[] = { 1, 8, 16, 24, 32, 40, 48, 56, 64, 100, 200, 256 };
    const size_t nsizes = sizeof(sizes) / sizeof(sizes[0]);

    for (size_t s = 0; s < nsizes; s++) {
        for (int i = 0; i < ALIGN_BATCH; i++) {
            lc_result_ptr r = lc_heap_allocate(sizes[s]);
            TEST_ASSERT_PTR_OK(r);
            align_ptrs[i] = r.value;
            TEST_ASSERT_EQ(((uintptr_t)r.value) & 15u, (uintptr_t)0);
        }
        for (int i = 0; i < ALIGN_BATCH; i++) {
            lc_heap_free(align_ptrs[i]);
        }
    }
}

/* ===== M7: emptied slab pages are reclaimed ===== */

/*
 * Fill several 64 KiB slab pages of one bucket, then free everything. Each page
 * that empties (and is not the last one kept resident per bucket) is returned
 * to its segment — previously page_reclaim was dead code and the footprint grew
 * monotonically. We assert the reclaim counter advanced, and that the heap is
 * still fully usable afterwards (reclaimed pages/segments get reused cleanly).
 */
#define RECLAIM_BLOCKS 20000
static void *reclaim_ptrs[RECLAIM_BLOCKS];

static void test_heap_page_reclaim(void) {
    lc_heap_stats before, after;
    lc_heap_get_stats(&before);

    /* Hold the allocations so the pages genuinely fill (used_count stays high)
     * and span multiple slab pages. */
    for (int i = 0; i < RECLAIM_BLOCKS; i++) {
        lc_result_ptr r = lc_heap_allocate(48);
        TEST_ASSERT_PTR_OK(r);
        reclaim_ptrs[i] = r.value;
    }
    for (int i = 0; i < RECLAIM_BLOCKS; i++) {
        lc_heap_free(reclaim_ptrs[i]);
    }

    lc_heap_get_stats(&after);

#if LC_STATS
    /* The spanned pages emptied; all but one-per-bucket must have been reclaimed. */
    TEST_ASSERT(after.heap_pages_reclaimed > before.heap_pages_reclaimed);
#endif

    /* Heap still works: allocate and use a block (exercises reuse of reclaimed
     * pages / a freshly re-created segment). */
    lc_result_ptr r = lc_heap_allocate(48);
    TEST_ASSERT_PTR_OK(r);
    uint8_t *b = (uint8_t *)r.value;
    b[0] = 0x7E;
    b[47] = 0x7F;
    TEST_ASSERT_EQ(b[0], (uint8_t)0x7E);
    TEST_ASSERT_EQ(b[47], (uint8_t)0x7F);
    lc_heap_free(r.value);
}

/* ===== Alloc/free cycles ===== */

static void test_heap_alloc_free_cycles(void) {
    for (int i = 0; i < 100; i++) {
        lc_result_ptr r = lc_heap_allocate(64);
        TEST_ASSERT_PTR_OK(r);
        void *ptr = r.value;

        /* Touch the memory */
        uint8_t *bytes = (uint8_t *)ptr;
        bytes[0] = (uint8_t)i;

        lc_heap_free(ptr);
    }
}

/* ===== Heap stress — rapid alloc/free of many small blocks ===== */

static void test_heap_stress(void) {
    /* Allocate many blocks, then free them all */
    #define STRESS_COUNT 200
    void *ptrs[STRESS_COUNT];

    for (int i = 0; i < STRESS_COUNT; i++) {
        lc_result_ptr r = lc_heap_allocate(16);
        TEST_ASSERT_PTR_OK(r);
        ptrs[i] = r.value;

        /* Write a marker */
        uint8_t *bytes = (uint8_t *)ptrs[i];
        bytes[0] = (uint8_t)(i & 0xFF);
    }

    /* Verify markers */
    for (int i = 0; i < STRESS_COUNT; i++) {
        uint8_t *bytes = (uint8_t *)ptrs[i];
        TEST_ASSERT_EQ(bytes[0], (uint8_t)(i & 0xFF));
    }

    /* Free all */
    for (int i = 0; i < STRESS_COUNT; i++) {
        lc_heap_free(ptrs[i]);
    }

    /* Allocate again to verify allocator still works */
    for (int i = 0; i < STRESS_COUNT; i++) {
        lc_result_ptr r = lc_heap_allocate(16);
        TEST_ASSERT_PTR_OK(r);
        ptrs[i] = r.value;
    }
    for (int i = 0; i < STRESS_COUNT; i++) {
        lc_heap_free(ptrs[i]);
    }

    #undef STRESS_COUNT
}

/* ===== Statistics ===== */

static void test_heap_stats(void) {
    lc_heap_stats after;

    /* API should work regardless of LC_STATS */
    lc_heap_reset_stats();

    void *a = lc_heap_allocate(100).value;
    void *b = lc_heap_allocate(200).value;
    void *c = lc_heap_allocate(300).value;

#if LC_STATS
    lc_heap_get_stats(&after);
    TEST_ASSERT(after.total_allocations >= 3);
    TEST_ASSERT(after.active_allocations >= 3);
    TEST_ASSERT(after.active_bytes >= 600);
    TEST_ASSERT(after.total_bytes_allocated >= 600);

    lc_heap_free(b);
    lc_heap_get_stats(&after);
    TEST_ASSERT(after.total_frees >= 1);
    TEST_ASSERT(after.active_bytes >= 400);

    /* Peak should reflect the 3-allocation high point */
    TEST_ASSERT(after.peak_active_allocations >= 3);
    TEST_ASSERT(after.peak_active_bytes >= 600);

    /* Large allocation tracking */
    void *big = lc_heap_allocate(16384).value;
    lc_heap_get_stats(&after);
    TEST_ASSERT(after.large_allocations >= 1);
    lc_heap_free(big);

    /* Cache hit on second large alloc of same size */
    void *big2 = lc_heap_allocate(16384).value;
    lc_heap_get_stats(&after);
    TEST_ASSERT(after.large_cache_hits >= 1);
    lc_heap_free(big2);
#else
    /* When disabled, get_stats should still work (zeroed counters) */
    lc_heap_get_stats(&after);
    TEST_ASSERT_EQ(after.total_allocations, (uint64_t)0);
    TEST_ASSERT_EQ(after.active_allocations, (uint64_t)0);
    lc_heap_free(b);
#endif

    lc_heap_free(a);
    lc_heap_free(c);
}

/* ===== main ===== */

/* A large block shrunk to a still-large size is resized in place — same pointer,
 * no mmap/copy/munmap — and its contents are preserved. */
static void test_heap_reallocate_large_inplace(void) {
    lc_result_ptr a = lc_heap_allocate(100000);   /* large: block > 4096 */
    TEST_ASSERT_PTR_OK(a);
    void *orig = a.value;
    uint8_t *p = (uint8_t *)orig;
    p[0] = 0xA5;
    p[60000] = 0x5A;

    lc_result_ptr s = lc_heap_reallocate(orig, 70000);   /* still large, fits */
    TEST_ASSERT_PTR_OK(s);
    TEST_ASSERT_EQ((uintptr_t)s.value, (uintptr_t)orig);  /* in place */
    uint8_t *q = (uint8_t *)s.value;
    TEST_ASSERT_EQ(q[0], (uint8_t)0xA5);
    TEST_ASSERT_EQ(q[60000], (uint8_t)0x5A);

    lc_heap_free(s.value);
}

/* ===== Thread exit: the pages of threads that have exited ===== */

/*
 * A thread that exits holding blocks abandons their pages, and another
 * thread's allocation of the same size class adopts such a page before it
 * takes a fresh one. A page is 64 KiB and aligned to its size, so two
 * blocks share a page when their addresses agree above the low 16 bits.
 * Each test uses a size class of its own, which no other test of this
 * suite allocates from a thread, so the abandoned pages it sees are its own.
 */
#define EXIT_PAGE_SHIFT 16

static bool same_page(const void *a, const void *b) {
    return ((uintptr_t)a >> EXIT_PAGE_SHIFT) == ((uintptr_t)b >> EXIT_PAGE_SHIFT);
}

typedef struct {
    size_t   size;
    uint32_t count;     /* how many blocks to allocate, up to EXIT_MAX_BLOCKS */
    bool     free_them; /* free them before returning, or leave them to main */
    void    *blocks[64];
    uint32_t got;
} exit_work;

#define EXIT_MAX_BLOCKS 64

static int32_t exit_worker(void *arg) {
    exit_work *w = arg;
    w->got = 0;
    for (uint32_t i = 0; i < w->count && i < EXIT_MAX_BLOCKS; i++) {
        lc_result_ptr r = lc_heap_allocate(w->size);
        if (lc_ptr_is_err(r)) break;
        w->blocks[i] = r.value;
        ((uint8_t *)r.value)[0] = (uint8_t)i;
        w->got++;
    }
    if (w->free_them) {
        for (uint32_t i = 0; i < w->got; i++) lc_heap_free(w->blocks[i]);
    }
    return 0;
}

/* Runs exit_worker on `w` in a thread, and returns when it has exited. */
static bool run_exit_worker(exit_work *w) {
    lc_thread thread;
    if (lc_is_err(lc_thread_create(&thread, exit_worker, w))) return false;
    lc_thread_join(&thread);
    return w->got == w->count;
}

static void test_heap_exit_adopts_abandoned_page(void) {
    exit_work first = { .size = 3000, .count = 1, .free_them = false };
    TEST_REQUIRE(run_exit_worker(&first));
    exit_work second = { .size = 3000, .count = 1, .free_them = false };
    TEST_REQUIRE(run_exit_worker(&second));

    /* The second thread allocated from the page the first abandoned. */
    TEST_ASSERT(first.blocks[0] != second.blocks[0]);
    TEST_ASSERT(same_page(first.blocks[0], second.blocks[0]));
    TEST_ASSERT_EQ(((uint8_t *)first.blocks[0])[0], (uint8_t)0);

    /* Freed from here, a thread that does not own the page. */
    lc_heap_free(first.blocks[0]);
    lc_heap_free(second.blocks[0]);
}

/*
 * 65536 / 1536 is 42: a thread that allocates 42 blocks of 1500 bytes, of
 * the 1536-byte class, from a fresh page fills it. Abandoned full, it is
 * adopted only once a quarter of its blocks, 10, are free: with one free
 * block, the next thread of the class takes a fresh page, as adopting it
 * would give that thread one block and a full page to walk past. With 10
 * free, the next thread adopts it, and gets the lowest of them.
 */
#define FULL_SIZE    1500
#define FULL_BLOCKS  42
#define FULL_QUARTER (FULL_BLOCKS / 4)
#define FULL_FIRST   21   /* the blocks main frees start here */

static void test_heap_exit_adopts_only_a_page_with_room(void) {
    exit_work filler = { .size = FULL_SIZE, .count = FULL_BLOCKS, .free_them = false };
    TEST_REQUIRE(run_exit_worker(&filler));
    for (uint32_t i = 1; i < FULL_BLOCKS; i++)
        TEST_REQUIRE(same_page(filler.blocks[0], filler.blocks[i]));

    lc_heap_free(filler.blocks[FULL_FIRST]);   /* one block free: no room */
    exit_work other = { .size = FULL_SIZE, .count = 1, .free_them = true };
    TEST_REQUIRE(run_exit_worker(&other));
    TEST_ASSERT(!same_page(filler.blocks[0], other.blocks[0]));

    for (uint32_t i = FULL_FIRST + 1; i < FULL_FIRST + FULL_QUARTER; i++)
        lc_heap_free(filler.blocks[i]);        /* a quarter free: room */
    exit_work adopter = { .size = FULL_SIZE, .count = 1, .free_them = false };
    TEST_REQUIRE(run_exit_worker(&adopter));
    TEST_ASSERT_EQ(adopter.blocks[0], filler.blocks[FULL_FIRST]);

    for (uint32_t i = 0; i < FULL_BLOCKS; i++)
        if (i < FULL_FIRST || i >= FULL_FIRST + FULL_QUARTER) lc_heap_free(filler.blocks[i]);
    lc_heap_free(adopter.blocks[0]);
}

/* A thread's exit returns its empty pages, the one it keeps resident per
 * class too. Frees from another thread that empty an abandoned page return
 * it at the last of them, here from main, which takes no exit. Only builds
 * with LC_STATS count the pages. */
static void test_heap_exit_reclaims_pages(void) {
    lc_heap_stats before, after;
    lc_heap_get_stats(&before);
    exit_work clean = { .size = 700, .count = 8, .free_them = true };
    TEST_REQUIRE(run_exit_worker(&clean));
    lc_heap_get_stats(&after);
#if LC_STATS
    TEST_ASSERT(after.heap_pages_reclaimed >= before.heap_pages_reclaimed + 1);
#endif

    exit_work held = { .size = 700, .count = 8, .free_them = false };
    TEST_REQUIRE(run_exit_worker(&held));
    lc_heap_get_stats(&before);
    for (uint32_t i = 0; i < held.got; i++) lc_heap_free(held.blocks[i]);
    lc_heap_get_stats(&after);
#if LC_STATS
    TEST_ASSERT(after.heap_pages_reclaimed >= before.heap_pages_reclaimed + 1);
#endif

    /* A page that was given back is used again. */
    exit_work again = { .size = 700, .count = 8, .free_them = true };
    TEST_ASSERT(run_exit_worker(&again));
}

/*
 * A free into an abandoned page that finds the heap's lock taken is applied
 * by the time the thread that held the lock has released it, with no thread
 * exit and no later free. The test holds the lock in a known state: a busy
 * thread takes it over and over, in the 3584-byte class (each round
 * allocates 19 blocks, so that the 19th takes a fresh page, and frees them,
 * so that the page it filled goes back: one reclaimed page a round), and a
 * SIGUSR1, which only that thread does not block, stops it in a handler
 * that waits until main lets it go. Each attempt prepares 8 abandoned pages
 * of the 4096-byte class with one block left in each, stops the busy
 * thread, and frees the 8 blocks from main. As no other thread runs then,
 * either all 8 frees found the lock free and their pages came back at once,
 * and the attempt is made again, or the busy thread stopped holding the
 * lock and none did: then main lets it go and stops it after its round,
 * and the 8 pages must be back, besides the at most one page of its own
 * that the round returned. Only builds with LC_STATS count the pages; under
 * the faultinject build's chaos points the busy thread holds the lock
 * longer.
 */
#if LC_STATS
#define WAIT_SIGNAL    10      /* SIGUSR1, on both arches */
#define PROBE_SIZE     4000
#define PROBE_PAGES    8
#define BUSY_SIZE      3500
#define BUSY_BLOCKS    19
#define WAIT_ATTEMPTS  5000    /* a few percent of attempts stop it in the lock */
#define WAIT_TOTAL_MS  30000   /* and a bound on them all, for a slow emulator */
#define WAIT_LIMIT_MS  10000

static void *probe_blocks[PROBE_PAGES];
static _Atomic(int32_t) busy_frozen;     /* the busy thread is in the handler */
static _Atomic(int32_t) busy_thaw;       /* main lets it go */
static _Atomic(int32_t) busy_stop;       /* main asks it to stop after its round */
static _Atomic(int32_t) busy_stopped;    /* it has, and waits for busy_exit */
static _Atomic(int32_t) busy_exit;

static bool wait_flag(_Atomic(int32_t) *flag, int32_t value) {
    int64_t start = lc_time_start_timer();
    while (atomic_load_explicit(flag, memory_order_acquire) != value) {
        if (lc_time_elapsed_milliseconds(start) > WAIT_LIMIT_MS) return false;
        (void)lc_syscall0(SYS_sched_yield);
    }
    return true;
}

static void busy_freeze(int signo) {
    (void)signo;
    atomic_store_explicit(&busy_frozen, 1, memory_order_release);
    (void)wait_flag(&busy_thaw, 1);
    atomic_store_explicit(&busy_frozen, 0, memory_order_release);
}

static int32_t busy_locker(void *arg) {
    (void)arg;
    void *blocks[BUSY_BLOCKS];
    if (lc_is_err(lc_signal_unblock(WAIT_SIGNAL))) return 1;
    while (atomic_load_explicit(&busy_stop, memory_order_acquire) == 0) {
        for (int i = 0; i < BUSY_BLOCKS; i++) {
            lc_result_ptr r = lc_heap_allocate(BUSY_SIZE);
            blocks[i] = lc_ptr_is_ok(r) ? r.value : NULL;
        }
        for (int i = 0; i < BUSY_BLOCKS; i++) lc_heap_free(blocks[i]);
    }
    atomic_store_explicit(&busy_stopped, 1, memory_order_release);
    (void)wait_flag(&busy_exit, 1);
    return 0;
}

/* Leaves PROBE_PAGES abandoned pages of the 4096-byte class with one block
 * each in probe_blocks: 16 blocks fill a page, and it frees 15 of each. */
static int32_t probe_holder(void *arg) {
    int32_t *ok = arg;
    static void *blocks[PROBE_PAGES][16];
    *ok = 1;
    for (int p = 0; p < PROBE_PAGES; p++) {
        for (int i = 0; i < 16; i++) {
            lc_result_ptr r = lc_heap_allocate(PROBE_SIZE);
            blocks[p][i] = lc_ptr_is_ok(r) ? r.value : NULL;
            if (blocks[p][i] == NULL || !same_page(blocks[p][i], blocks[p][0])) *ok = 0;
        }
    }
    for (int p = 0; p < PROBE_PAGES; p++) {
        probe_blocks[p] = blocks[p][0];
        for (int i = 1; i < 16; i++) lc_heap_free(blocks[p][i]);
    }
    return 0;
}

#endif /* LC_STATS */

static void test_heap_waiting_free_is_applied_without_an_exit(void) {
#if LC_STATS
    TEST_REQUIRE_OK(lc_signal_block(WAIT_SIGNAL));   /* every thread but the busy one */
    TEST_REQUIRE_OK(lc_signal_handle(WAIT_SIGNAL, busy_freeze));
    atomic_store(&busy_stop, 0);
    atomic_store(&busy_stopped, 0);
    atomic_store(&busy_exit, 0);
    lc_thread busy;
    TEST_REQUIRE_OK(lc_thread_create(&busy, busy_locker, NULL));

    int attempts = 0, waited = 0;
    uint64_t at_once = 0, afterwards = 0;
    bool consistent = true;
    int64_t started = lc_time_start_timer();
    while (attempts < WAIT_ATTEMPTS && !waited &&
           lc_time_elapsed_milliseconds(started) < WAIT_TOTAL_MS) {
        attempts++;
        int32_t ok = 0;
        lc_thread holder;
        TEST_REQUIRE_OK(lc_thread_create(&holder, probe_holder, &ok));
        lc_thread_join(&holder);
        TEST_REQUIRE(ok);

        atomic_store(&busy_thaw, 0);
        TEST_REQUIRE(lc_kernel_send_signal(lc_kernel_get_process_id(), WAIT_SIGNAL) == 0);
        TEST_REQUIRE(wait_flag(&busy_frozen, 1));
        lc_heap_stats s0, s1, s2;
        lc_heap_get_stats(&s0);
        for (int p = 0; p < PROBE_PAGES; p++) lc_heap_free(probe_blocks[p]);
        lc_heap_get_stats(&s1);
        at_once = s1.heap_pages_reclaimed - s0.heap_pages_reclaimed;
        if (at_once != 0) {
            /* The lock was free: the busy thread stopped outside it. */
            if (at_once != PROBE_PAGES) consistent = false;
            atomic_store_explicit(&busy_thaw, 1, memory_order_release);
            TEST_REQUIRE(wait_flag(&busy_frozen, 0));
            continue;
        }
        waited = 1;
        atomic_store_explicit(&busy_stop, 1, memory_order_release);
        atomic_store_explicit(&busy_thaw, 1, memory_order_release);
        TEST_REQUIRE(wait_flag(&busy_stopped, 1));
        lc_heap_get_stats(&s2);
        afterwards = s2.heap_pages_reclaimed - s1.heap_pages_reclaimed;
    }
    atomic_store_explicit(&busy_stop, 1, memory_order_release);
    atomic_store_explicit(&busy_thaw, 1, memory_order_release);
    TEST_ASSERT(wait_flag(&busy_stopped, 1));
    atomic_store_explicit(&busy_exit, 1, memory_order_release);
    lc_thread_join(&busy);
    TEST_ASSERT_OK(lc_signal_reset(WAIT_SIGNAL));
    TEST_ASSERT_OK(lc_signal_unblock(WAIT_SIGNAL));

    _test_print_text("  ");
    lc_print_signed(TEST_FD, attempts);
    _test_print_text(waited ? " attempts until the 8 frees waited; then "
                            : " attempts, and the 8 frees never waited; ");
    lc_print_unsigned(TEST_FD, afterwards);
    _test_print_text(" pages came back by the time the busy thread let the lock go\n");
    TEST_ASSERT(consistent);
    TEST_ASSERT(waited);
    TEST_ASSERT(afterwards >= PROBE_PAGES && afterwards <= PROBE_PAGES + 1);
#endif
}

/* ===== Fork: the heap of a child with a copy of the memory =====
 *
 * The child of lc_kernel_fork, or of lc_kernel_clone without CLONE_VM, has
 * one thread. Its fork hook orphans the pages of every other thread, as
 * each one's exit would, and lc_kernel_clone's parent hook applies the
 * frees that other threads parked while the clone held the heap's lock.
 * The tests use size classes that no other test of this suite allocates
 * from a thread, so the abandoned pages they see are their own: 2560 bytes
 * and 1792 bytes.
 */

#define FORK_HELD_SIZE   2500    /* the 2560-byte class */
#define FORK_WAIT_SIZE   1700    /* the 1792-byte class: 36 blocks a page */
#define FORK_WAIT_BLOCKS 36
#define FORK_WAIT_PAGES  8
#define FORK_STACK_SIZE  (64 * 1024)
#define FORK_LIMIT_MS    10000

#if LC_STATS
static bool fork_wait_flag(_Atomic(int32_t) *flag, int32_t value) {
    int64_t start = lc_time_start_timer();
    while (atomic_load_explicit(flag, memory_order_acquire) != value) {
        if (lc_time_elapsed_milliseconds(start) > FORK_LIMIT_MS) return false;
        lc_time_sleep_microseconds(100);
    }
    return true;
}
#endif

static int32_t fork_exit_status(lc_sysret pid) {
    int32_t status = -1;
    if (pid > 0)
        while (lc_kernel_wait_for_child((int32_t)pid, &status, 0) == -LC_ERR_INTR) {}
    return status;
}

static int fork_vfork_probe(void *arg) {
    *(volatile int32_t *)arg = 1;
    return 0;
}

/* Whether a vfork is one here: a child that shares the memory while its
 * parent waits. qemu-user makes CLONE_VFORK a fork, whose child writes its
 * own copy, so a test that needs one skips there, always. */
static bool vfork_shares_memory(void) {
    static uint8_t stack[4096];
    volatile int32_t wrote = 0;
    lc_sysret pid = lc_kernel_clone(CLONE_VM | CLONE_VFORK | SIGCHLD, stack + sizeof stack,
                                    fork_vfork_probe, (void *)&wrote);
    return fork_exit_status(pid) == 0 && wrote == 1;
}

#if LC_STATS
typedef struct {
    void            *block;
    _Atomic(int32_t) ready;
    _Atomic(int32_t) done;
} fork_holder_state;

/* Holds one block, alone on its page, until main is done. */
static int32_t fork_holder(void *arg) {
    fork_holder_state *h = arg;
    h->block = lc_heap_allocate(FORK_HELD_SIZE).value;
    atomic_store_explicit(&h->ready, 1, memory_order_release);
    (void)fork_wait_flag(&h->done, 1);
    lc_heap_free(h->block);
    return 0;
}
#endif

/* A live thread's page with one block in it is abandoned in the child, so
 * the child's free of that block, an orphan free there, gives the page
 * back to its segment. Without the hook, the page stayed the thread's, and
 * the free waited on its remote list for an owner the child does not have. */
static void test_heap_fork_child_orphans_another_threads_page(void) {
#if LC_STATS
    fork_holder_state h = { 0 };
    lc_thread t;
    TEST_REQUIRE_OK(lc_thread_create(&t, fork_holder, &h));
    TEST_REQUIRE(fork_wait_flag(&h.ready, 1));
    TEST_REQUIRE_NOT_NULL(h.block);
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        lc_heap_stats before, after;
        lc_heap_get_stats(&before);
        lc_heap_free(h.block);
        lc_heap_get_stats(&after);
        lc_kernel_exit(after.heap_pages_reclaimed == before.heap_pages_reclaimed + 1 ? 0 : 1);
    }
    TEST_ASSERT(pid > 0);
    TEST_ASSERT_EQ(fork_exit_status(pid), 0);
    atomic_store_explicit(&h.done, 1, memory_order_release);
    lc_thread_join(&t);
#endif
}

#if LC_STATS
static void *fork_wait_blocks[FORK_WAIT_PAGES];

/* Leaves FORK_WAIT_PAGES abandoned pages with one block each. */
static int32_t fork_wait_holder(void *arg) {
    int32_t *ok = arg;
    static void *blocks[FORK_WAIT_PAGES][FORK_WAIT_BLOCKS];
    *ok = 1;
    for (int p = 0; p < FORK_WAIT_PAGES; p++) {
        for (int i = 0; i < FORK_WAIT_BLOCKS; i++) {
            blocks[p][i] = lc_heap_allocate(FORK_WAIT_SIZE).value;
            if (blocks[p][i] == NULL || !same_page(blocks[p][i], blocks[p][0])) *ok = 0;
        }
    }
    for (int p = 0; p < FORK_WAIT_PAGES; p++) {
        fork_wait_blocks[p] = blocks[p][0];
        for (int i = 1; i < FORK_WAIT_BLOCKS; i++) lc_heap_free(blocks[p][i]);
    }
    return 0;
}

typedef struct {
    int32_t          started[2];   /* the child writes when it runs */
    int32_t          freed[2];     /* the freer writes when it has freed */
    _Atomic(int32_t) ready;        /* the freer has its local */
    _Atomic(int32_t) done;
} fork_wait_state;

/* A thread that has a local frees the abandoned pages' last blocks while
 * the vfork child runs, which is while its parent holds the heap's locks,
 * then waits until main is done, so that its exit applies nothing. Its
 * local must exist before the clone: its first allocation takes
 * heap_local_table_lock, which the parent holds until the child exits,
 * and the child waits for this thread. */
static int32_t fork_wait_freer(void *arg) {
    fork_wait_state *s = arg;
    lc_heap_free(lc_heap_allocate(64).value);
    atomic_store_explicit(&s->ready, 1, memory_order_release);
    char byte;
    if (lc_kernel_read_retry(s->started[0], &byte, 1) == 1) {
        for (int p = 0; p < FORK_WAIT_PAGES; p++) lc_heap_free(fork_wait_blocks[p]);
    }
    (void)lc_kernel_write_bytes(s->freed[1], "f", 1);
    (void)fork_wait_flag(&s->done, 1);
    return 0;
}

static int fork_wait_child(void *arg) {
    fork_wait_state *s = arg;
    char byte;
    if (lc_kernel_write_bytes(s->started[1], "s", 1) != 1) return 1;
    return lc_kernel_read_retry(s->freed[0], &byte, 1) == 1 ? 0 : 1;
}
#endif

/*
 * A free that finds heap_global_lock held by a fork is parked on the heap's
 * list of orphan frees, and the parent's hook applies it as it releases
 * the lock. CLONE_VFORK without CLONE_VM holds the parent, and the locks
 * its hooks took, until the child exits; the child waits until another
 * thread has freed the last block of each of 8 abandoned pages, so each of
 * those frees finds the lock held. When lc_kernel_clone returns, before
 * any other heap call, the 8 pages must be back.
 */
static void test_heap_fork_parent_applies_frees_that_waited(void) {
#if LC_STATS
    if (!vfork_shares_memory()) TEST_SKIP("CLONE_VFORK does not hold the parent: qemu-user makes it a fork");
    int32_t ok = 0;
    lc_thread holder;
    TEST_REQUIRE_OK(lc_thread_create(&holder, fork_wait_holder, &ok));
    lc_thread_join(&holder);
    TEST_REQUIRE(ok);

    fork_wait_state s = { 0 };
    TEST_REQUIRE(lc_kernel_create_pipe(s.started, O_CLOEXEC) == 0);
    TEST_REQUIRE(lc_kernel_create_pipe(s.freed, O_CLOEXEC) == 0);
    lc_thread freer;
    TEST_REQUIRE_OK(lc_thread_create(&freer, fork_wait_freer, &s));
    TEST_REQUIRE(fork_wait_flag(&s.ready, 1));
    static uint8_t stack[FORK_STACK_SIZE];   /* the child's copy of it */

    lc_heap_stats before, after;
    lc_heap_get_stats(&before);
    lc_sysret pid = lc_kernel_clone(CLONE_VFORK | SIGCHLD, stack + sizeof stack, fork_wait_child, &s);
    lc_heap_get_stats(&after);
    TEST_ASSERT(pid > 0);
    TEST_ASSERT_EQ(fork_exit_status(pid), 0);
    atomic_store_explicit(&s.done, 1, memory_order_release);
    lc_thread_join(&freer);
    for (int i = 0; i < 2; i++) {
        lc_kernel_close_file(s.started[i]);
        lc_kernel_close_file(s.freed[i]);
    }
    _test_print_text("  ");
    lc_print_unsigned(TEST_FD, after.heap_pages_reclaimed - before.heap_pages_reclaimed);
    _test_print_text(" pages came back by the time lc_kernel_clone returned\n");
    TEST_ASSERT_EQ(after.heap_pages_reclaimed - before.heap_pages_reclaimed, (uint64_t)FORK_WAIT_PAGES);
#endif
}

#if LC_STATS
/* The hook that lc_kernel_fork runs in its child, from heap.c: the test
 * below calls it in the child of a raw fork. */
void lc_heap_fork_child(void);

typedef struct {
    fork_wait_state wait;           /* as for the test above */
    uint64_t        reclaimed;      /* heap_pages_reclaimed before the clone */
    int32_t         child_status;   /* the raw fork's child's wait status */
} fork_parked_state;

/* The child of a raw fork, made while the parent held the heap's locks with
 * 8 frees parked: its copy has the locks held and the frees on the list of
 * orphan frees, as the child of lc_kernel_fork has one when another thread
 * parks a free between the prepare hook and the clone. It runs the child's
 * hook, which must apply them as it releases heap_global_lock; then its
 * next take of that lock, for a class it has no page of, finds none left
 * to apply, and gives no page back. Returns its exit status. */
static int fork_parked_child(uint64_t before) {
    lc_heap_fork_child();
    lc_heap_stats hooked, later;
    lc_heap_get_stats(&hooked);
    lc_result_ptr r = lc_heap_allocate(900);
    lc_heap_get_stats(&later);
    lc_heap_free(r.value);
    if (lc_ptr_is_err(r)) return 3;
    if (hooked.heap_pages_reclaimed < before + FORK_WAIT_PAGES) return 4;
    return later.heap_pages_reclaimed == hooked.heap_pages_reclaimed ? 0 : 5;
}

/* As fork_wait_freer, and once it has freed, a raw fork, which runs no
 * hook, while the parent still holds the locks. */
static int32_t fork_parked_freer(void *arg) {
    fork_parked_state *s = arg;
    lc_heap_free(lc_heap_allocate(64).value);
    atomic_store_explicit(&s->wait.ready, 1, memory_order_release);
    char byte;
    lc_sysret pid = -1;
    if (lc_kernel_read_retry(s->wait.started[0], &byte, 1) == 1) {
        for (int p = 0; p < FORK_WAIT_PAGES; p++) lc_heap_free(fork_wait_blocks[p]);
        pid = lc_syscall5(SYS_clone, SIGCHLD, 0, 0, 0, 0);
        if (pid == 0) lc_kernel_exit(fork_parked_child(s->reclaimed));
    }
    (void)lc_kernel_write_bytes(s->wait.freed[1], "f", 1);
    s->child_status = fork_exit_status(pid);
    (void)fork_wait_flag(&s->wait.done, 1);
    return 0;
}
#endif

/*
 * The child's hook, too, releases heap_global_lock by applying the frees
 * parked on the list of orphan frees: those that other threads made while
 * the fork held the lock, before the clone copied the memory, are applied
 * in the child as they are in the parent. lc_kernel_fork leaves no time
 * to park one between its prepare hook and its clone, so the test makes
 * that copy itself: during a CLONE_VFORK hold as in the test above, which
 * uses that test's class and the pages it gave back, the freer parks its 8
 * frees and then makes a raw fork, whose child calls the hook. Under
 * qemu-user, which makes CLONE_VFORK a fork, it skips.
 */
static void test_heap_fork_child_applies_frees_parked_in_its_copy(void) {
#if LC_STATS
    if (!vfork_shares_memory()) TEST_SKIP("CLONE_VFORK does not hold the parent: qemu-user makes it a fork");
    int32_t ok = 0;
    lc_thread holder;
    TEST_REQUIRE_OK(lc_thread_create(&holder, fork_wait_holder, &ok));
    lc_thread_join(&holder);
    TEST_REQUIRE(ok);

    fork_parked_state s = { 0 };
    TEST_REQUIRE(lc_kernel_create_pipe(s.wait.started, O_CLOEXEC) == 0);
    TEST_REQUIRE(lc_kernel_create_pipe(s.wait.freed, O_CLOEXEC) == 0);
    lc_thread freer;
    TEST_REQUIRE_OK(lc_thread_create(&freer, fork_parked_freer, &s));
    TEST_REQUIRE(fork_wait_flag(&s.wait.ready, 1));
    static uint8_t stack[FORK_STACK_SIZE];   /* the child's copy of it */

    lc_heap_stats before;
    lc_heap_get_stats(&before);
    s.reclaimed = before.heap_pages_reclaimed;
    lc_sysret pid = lc_kernel_clone(CLONE_VFORK | SIGCHLD, stack + sizeof stack, fork_wait_child, &s.wait);
    TEST_ASSERT(pid > 0);
    TEST_ASSERT_EQ(fork_exit_status(pid), 0);
    atomic_store_explicit(&s.wait.done, 1, memory_order_release);
    lc_thread_join(&freer);
    for (int i = 0; i < 2; i++) {
        lc_kernel_close_file(s.wait.started[i]);
        lc_kernel_close_file(s.wait.freed[i]);
    }
    if (s.child_status != 0) {
        _test_print_text("  the raw fork's child ended with wait status ");
        lc_print_signed(TEST_FD, s.child_status);
        _test_print_text(" (exit 4: the hook applied fewer than 8; exit 5: it left some parked)\n");
    }
    TEST_ASSERT_EQ(s.child_status, 0);
#endif
}

#if LC_STATS
#define FORK_OWN_SIZE   400      /* the 448-byte class: 146 blocks a page */
#define FORK_OWN_BLOCKS 146

/* Fills two fresh pages of its own, then forks: the child frees every
 * block of the second page, the head of the class's list, then a block of
 * the first, which was full. Its frees, its own ones, move the first page
 * to the head, and give the second, empty, back to its segment, as it is
 * no longer the head. Had the hook left
 * the pages keyed by the parent thread's id, each free would have gone
 * onto the page's remote list, where no thread's allocation of the class
 * drained it, and the page would have stayed. */
static int32_t fork_own_frees(void *arg) {
    int32_t *status = arg;
    static void *blocks[2 * FORK_OWN_BLOCKS];
    *status = 2;
    for (int i = 0; i < 2 * FORK_OWN_BLOCKS; i++) {
        blocks[i] = lc_heap_allocate(FORK_OWN_SIZE).value;
        if (blocks[i] == NULL) return 0;
    }
    void *last = blocks[2 * FORK_OWN_BLOCKS - 1];
    for (int i = 0; i < FORK_OWN_BLOCKS; i++)
        if (!same_page(blocks[FORK_OWN_BLOCKS + i], last) || same_page(blocks[i], last)) return 0;
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        lc_heap_stats before, after;
        lc_heap_get_stats(&before);
        for (int i = FORK_OWN_BLOCKS; i < 2 * FORK_OWN_BLOCKS; i++) lc_heap_free(blocks[i]);
        lc_heap_free(blocks[0]);
        lc_heap_get_stats(&after);
        lc_kernel_exit(after.heap_pages_reclaimed == before.heap_pages_reclaimed + 1 ? 0 : 1);
    }
    *status = fork_exit_status(pid);
    for (int i = 0; i < 2 * FORK_OWN_BLOCKS; i++) lc_heap_free(blocks[i]);
    return 0;
}
#endif

/* The forking thread's pages are its own in the child too: its free of a
 * block there is a free of its own. */
static void test_heap_fork_child_frees_its_own_blocks_as_its_own(void) {
#if LC_STATS
    int32_t status = -1;
    lc_thread t;
    TEST_REQUIRE_OK(lc_thread_create(&t, fork_own_frees, &status));
    lc_thread_join(&t);
    TEST_ASSERT_EQ(status, 0);
#endif
}

typedef struct {
    void **slots;
    void  *block;
} fork_vfork_state;

static int fork_vfork_child(void *arg) {
    fork_vfork_state *s = arg;
    s->slots = lc_heap_tls_slots();
    s->block = lc_heap_allocate(300).value;
    return 0;
}

/* A vfork child, which shares the memory while its parent waits, runs on
 * the caller's heap state: no TLS of its own, no fork hook. What it
 * allocates is the caller's, which frees it as its own. */
static void test_heap_vfork_child_runs_on_the_callers_local(void) {
    if (!vfork_shares_memory()) TEST_SKIP("the vfork child shares no memory: qemu-user makes CLONE_VFORK a fork");
    fork_vfork_state s = { 0 };
    void **mine = lc_heap_tls_slots();
    TEST_REQUIRE_NOT_NULL(mine);
    uint8_t *stack = lc_kernel_map_memory(NULL, FORK_STACK_SIZE, PROT_READ | PROT_WRITE,
                                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    TEST_REQUIRE(stack != MAP_FAILED);
    lc_sysret pid = lc_kernel_clone(CLONE_VM | CLONE_VFORK | SIGCHLD, stack + FORK_STACK_SIZE,
                                    fork_vfork_child, &s);
    TEST_ASSERT(pid > 0);
    TEST_ASSERT_EQ(fork_exit_status(pid), 0);
    lc_kernel_unmap_memory(stack, FORK_STACK_SIZE);
    TEST_ASSERT(s.slots == mine);
    TEST_REQUIRE_NOT_NULL(s.block);
    lc_heap_free(s.block);
    lc_result_ptr again = lc_heap_allocate(300);   /* the bit its own free cleared */
    TEST_ASSERT(again.value == s.block);
    lc_heap_free(again.value);
}

/* ===== The block index, the head page and the move to the head ===== */

/*
 * A request of each size below takes the size class whose blocks are the
 * size beside it: each class a request can reach, one per entry of
 * bucket_block_sizes in src/heap.c but its second 48, which none selects.
 * A free finds its block's bit by the block's offset in its 64 KiB page,
 * with a multiply by the class's reciprocal instead of a division, so the
 * tests below free every block of a page of each class, and check that
 * the next allocations get those blocks back: a free that cleared the bit
 * of another block would hand out that one, which is still in use.
 */
static const size_t index_classes[][2] = {
    {   16,   32 }, {   32,   48 }, {   40,   64 }, {   48,   64 }, {   64,   80 },
    {   80,   96 }, {   96,  112 }, {  112,  128 }, {  144,  160 }, {  176,  192 },
    {  208,  224 }, {  240,  256 }, {  304,  320 }, {  368,  384 }, {  432,  448 },
    {  496,  512 }, {  624,  640 }, {  752,  768 }, {  880,  896 }, { 1008, 1024 },
    { 1264, 1280 }, { 1520, 1536 }, { 1776, 1792 }, { 2032, 2048 }, { 2544, 2560 },
    { 3056, 3072 }, { 3568, 3584 }, { 4080, 4096 },
};
#define INDEX_CLASSES (sizeof(index_classes) / sizeof(index_classes[0]))
#define INDEX_PAGE    65536
#define INDEX_MAX     (INDEX_PAGE / 32)

static uint8_t *index_blocks[INDEX_MAX];

/* Fills a fresh page of the class of `size` with `count` blocks, in order:
 * block j is `block` bytes after block j - 1, all in one page. */
static bool index_fill(size_t size, size_t block, uint32_t count) {
    for (uint32_t j = 0; j < count; j++) {
        lc_result_ptr r = lc_heap_allocate(size);
        if (lc_ptr_is_err(r)) return false;
        index_blocks[j] = r.value;
        if (j > 0 && index_blocks[j] != index_blocks[j - 1] + block) return false;
    }
    return same_page(index_blocks[0], index_blocks[count - 1]);
}

static void index_report(uint32_t wrong, size_t block, const char *what) {
    if (wrong == 0) return;
    _test_print_text("  ");
    lc_print_unsigned(TEST_FD, wrong);
    _test_print_text(" blocks of ");
    lc_print_unsigned(TEST_FD, block);
    _test_print_text(what);
}

static void test_heap_free_finds_its_block_in_every_class(void) {
    for (size_t c = 0; c < INDEX_CLASSES; c++) {
        size_t size = index_classes[c][0], block = index_classes[c][1];
        uint32_t count = (uint32_t)(INDEX_PAGE / block);
        TEST_REQUIRE(index_fill(size, block, count));
        uint32_t wrong = 0;
        for (uint32_t j = 0; j < count; j++) {
            lc_heap_free(index_blocks[j]);
            lc_result_ptr r = lc_heap_allocate(size);
            TEST_REQUIRE_PTR_OK(r);
            if (r.value != index_blocks[j]) wrong++;
            index_blocks[j] = r.value;
        }
        index_report(wrong, block, " B were not the next allocation after their free\n");
        TEST_ASSERT_EQ(wrong, (uint32_t)0);
        for (uint32_t j = 0; j < count; j++) lc_heap_free(index_blocks[j]);
    }
}

/* The same for the frees of another thread, which the owner's next
 * allocation drains: the other thread frees every other block of the page,
 * from block `first`, and the owner's allocations must get those back,
 * lowest first, as the bitmap hands out its lowest free block. */
typedef struct {
    uint32_t count;
    uint32_t first;
} index_remote_work;

static int32_t index_remote_free(void *arg) {
    index_remote_work *w = arg;
    for (uint32_t j = w->first; j < w->count; j += 2) lc_heap_free(index_blocks[j]);
    return 0;
}

static void test_heap_remote_free_finds_its_block_in_every_class(void) {
    static const uint32_t firsts[2] = { 1, 0 };   /* the odd blocks, then the even */
    for (size_t c = 0; c < INDEX_CLASSES; c++) {
        size_t size = index_classes[c][0], block = index_classes[c][1];
        uint32_t count = (uint32_t)(INDEX_PAGE / block);
        TEST_REQUIRE(index_fill(size, block, count));
        uint32_t wrong = 0;
        for (int half = 0; half < 2; half++) {
            index_remote_work w = { .count = count, .first = firsts[half] };
            lc_thread t;
            TEST_REQUIRE_OK(lc_thread_create(&t, index_remote_free, &w));
            lc_thread_join(&t);
            for (uint32_t j = w.first; j < count; j += 2) {
                lc_result_ptr r = lc_heap_allocate(size);
                TEST_REQUIRE_PTR_OK(r);
                if (r.value != index_blocks[j]) wrong++;
                index_blocks[j] = r.value;
            }
        }
        index_report(wrong, block, " B were not given back to their owner as another thread freed them\n");
        TEST_ASSERT_EQ(wrong, (uint32_t)0);
        for (uint32_t j = 0; j < count; j++) lc_heap_free(index_blocks[j]);
    }
}

/* 48-byte requests take 64-byte blocks, 1024 a page. */
#define HEAD_SIZE   48
#define HEAD_BLOCKS 1024
#define ORDER_PAGES 20
static void *head_blocks[ORDER_PAGES * HEAD_BLOCKS + 1];

/*
 * With a full page of a class held, an alloc/free pair of the class takes a
 * fresh page and empties it again. That page is the head of the class's
 * list, which the heap keeps: so the pairs reuse it, and no page goes back
 * to its segment, to be madvised and faulted in again at the next pair, as
 * when the heap kept only the sole page of a class (HEAP-reclaim-thrash's
 * e2 case). Only builds with LC_STATS count the pages.
 */
static void test_heap_pairs_beside_a_full_page_keep_their_page(void) {
    for (uint32_t i = 0; i < HEAD_BLOCKS; i++) {
        lc_result_ptr r = lc_heap_allocate(HEAD_SIZE);
        TEST_REQUIRE_PTR_OK(r);
        head_blocks[i] = r.value;
    }
    TEST_REQUIRE(same_page(head_blocks[0], head_blocks[HEAD_BLOCKS - 1]));
    lc_heap_stats before, after;
    lc_heap_get_stats(&before);
    void *first = NULL;
    for (int k = 0; k < 1000; k++) {
        lc_result_ptr r = lc_heap_allocate(HEAD_SIZE);
        TEST_REQUIRE_PTR_OK(r);
        if (k == 0) first = r.value;
        TEST_ASSERT(!same_page(r.value, head_blocks[0]));
        TEST_ASSERT(r.value == first);
        ((uint8_t *)r.value)[0] = (uint8_t)k;
        lc_heap_free(r.value);
    }
    lc_heap_get_stats(&after);
    TEST_ASSERT_EQ(after.heap_pages_reclaimed, before.heap_pages_reclaimed);
    for (uint32_t i = 0; i < HEAD_BLOCKS; i++) lc_heap_free(head_blocks[i]);
}

/*
 * A free of the owner into a page that was full moves the page to the head
 * of its class's list, so the next allocation of the class takes the block
 * just freed, before the room of the page that was the head.
 */
static void test_heap_free_into_a_full_page_moves_it_to_the_head(void) {
    for (uint32_t i = 0; i < HEAD_BLOCKS + 1; i++) {
        lc_result_ptr r = lc_heap_allocate(HEAD_SIZE);
        TEST_REQUIRE_PTR_OK(r);
        head_blocks[i] = r.value;
    }
    /* The first page is full; the last block is on a second, the head. */
    TEST_REQUIRE(same_page(head_blocks[0], head_blocks[HEAD_BLOCKS - 1]));
    TEST_REQUIRE(!same_page(head_blocks[0], head_blocks[HEAD_BLOCKS]));
    void *freed = head_blocks[HEAD_BLOCKS / 2];
    lc_heap_free(freed);
    lc_result_ptr r = lc_heap_allocate(HEAD_SIZE);
    TEST_REQUIRE_PTR_OK(r);
    TEST_ASSERT(r.value == freed);
    head_blocks[HEAD_BLOCKS / 2] = r.value;
    for (uint32_t i = 0; i < HEAD_BLOCKS + 1; i++) lc_heap_free(head_blocks[i]);
}

/*
 * Freeing every block of a class, in the order they were allocated or the
 * reverse, gives back every page but the head. Each free into a full page
 * moves it to the head, and the page it displaces goes back when it is
 * empty: kept, it would stay in the list, empty, as no free can come into
 * it, and the heap would keep every page the class had used. Only builds
 * with LC_STATS count the pages.
 */
static bool order_fill(void) {
    for (uint32_t i = 0; i < ORDER_PAGES * HEAD_BLOCKS; i++) {
        lc_result_ptr r = lc_heap_allocate(HEAD_SIZE);
        if (lc_ptr_is_err(r)) {
            for (uint32_t j = 0; j < i; j++) lc_heap_free(head_blocks[j]);
            return false;
        }
        head_blocks[i] = r.value;
        ((uint8_t *)r.value)[0] = 1;
    }
    return true;
}

static void test_heap_pages_freed_in_either_order_go_back(void) {
    lc_heap_stats before, after;

    TEST_REQUIRE(order_fill());
    lc_heap_get_stats(&before);
    for (uint32_t i = 0; i < ORDER_PAGES * HEAD_BLOCKS; i++) lc_heap_free(head_blocks[i]);
    lc_heap_get_stats(&after);
#if LC_STATS
    TEST_ASSERT(after.heap_pages_reclaimed - before.heap_pages_reclaimed >= ORDER_PAGES - 1);
#endif

    TEST_REQUIRE(order_fill());
    lc_heap_get_stats(&before);
    for (uint32_t i = ORDER_PAGES * HEAD_BLOCKS; i-- > 0; ) lc_heap_free(head_blocks[i]);
    lc_heap_get_stats(&after);
#if LC_STATS
    TEST_ASSERT(after.heap_pages_reclaimed - before.heap_pages_reclaimed >= ORDER_PAGES - 1);
#endif
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    test_chaos_init(envp);   /* LC_CHAOS, in the faultinject build */

    /* lc_heap_allocate — basic */
    TEST_RUN(test_heap_allocate_basic);

    /* lc_heap_allocate with size 0 */
    TEST_RUN(test_heap_allocate_zero);

    /* lc_heap_allocate_zeroed */
    TEST_RUN(test_heap_allocate_zeroed);

    /* lc_heap_free — free and re-allocate */
    TEST_RUN(test_heap_free_and_realloc);

    /* lc_heap_free(NULL) */
    TEST_RUN(test_heap_free_null);

    /* lc_heap_reallocate — grow */
    TEST_RUN(test_heap_reallocate_grow);

    /* lc_heap_reallocate — shrink */
    TEST_RUN(test_heap_reallocate_shrink);

    /* lc_heap_reallocate(NULL, size) — acts as allocate */
    TEST_RUN(test_heap_reallocate_null);

    /* lc_heap_reallocate(ptr, 0) — acts as free */
    TEST_RUN(test_heap_reallocate_to_zero);

    /* Various bucket sizes */
    TEST_RUN(test_heap_bucket_sizes);

    /* Large allocation (mmap path) */
    TEST_RUN(test_heap_large_allocation);

    /* large-cache tail-leak regression (H2) */
    TEST_RUN(test_heap_large_cache_no_tail_leak);

    /* integer-overflow hardening (H3) */
    TEST_RUN(test_heap_allocate_size_overflow);

    /* Alloc/free cycles */
    TEST_RUN(test_heap_alloc_free_cycles);

    /* Heap stress */
    TEST_RUN(test_heap_stress);

    /* M8: every allocation is 16-byte aligned */
    TEST_RUN(test_heap_block_alignment);

    /* M7: emptied slab pages are reclaimed */
    TEST_RUN(test_heap_page_reclaim);
    TEST_RUN(test_heap_reallocate_large_inplace);

    /* Statistics */
    TEST_RUN(test_heap_stats);

    /* Thread exit: abandoned pages, adoption and reclaim */
    TEST_RUN(test_heap_exit_adopts_abandoned_page);
    TEST_RUN(test_heap_exit_adopts_only_a_page_with_room);
    TEST_RUN(test_heap_exit_reclaims_pages);
    TEST_RUN(test_heap_waiting_free_is_applied_without_an_exit);

    /* Fork: the heap of a child with a copy of the memory, and a vfork */
    TEST_RUN(test_heap_fork_child_orphans_another_threads_page);
    TEST_RUN(test_heap_fork_child_frees_its_own_blocks_as_its_own);
    TEST_RUN(test_heap_fork_parent_applies_frees_that_waited);
    TEST_RUN(test_heap_fork_child_applies_frees_parked_in_its_copy);
    TEST_RUN(test_heap_vfork_child_runs_on_the_callers_local);

    /* The block index of every class, the head page and the move to it */
    TEST_RUN(test_heap_free_finds_its_block_in_every_class);
    TEST_RUN(test_heap_remote_free_finds_its_block_in_every_class);
    TEST_RUN(test_heap_pairs_beside_a_full_page_keep_their_page);
    TEST_RUN(test_heap_free_into_a_full_page_moves_it_to_the_head);
    TEST_RUN(test_heap_pages_freed_in_either_order_go_back);

    return test_main();
}
