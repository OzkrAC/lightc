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

/* The purge delay of src/heap.c: how many allocations and frees of its
 * owner pass before a reserve page goes back to its segment. A build that
 * sets another passes it in CFLAGS, which the tests are built with too. */
#ifndef LC_HEAP_PURGE_OPS
#define LC_HEAP_PURGE_OPS 4096
#endif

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
 * exit and no later free. A holder thread takes the heap's locks as the
 * fork's prepare hook does, with that hook, and releases them with the
 * parent's hook, which releases the global lock as every holder of it
 * does. Between the two, main frees the last block of each of 8 abandoned
 * pages of the 4096-byte class: each free finds the lock taken and waits on
 * the heap's list of orphan frees, as nothing but the holder can apply it.
 * By the time the holder has released the lock, the 8 pages must be back,
 * and no more. Main makes no other heap call meanwhile: it has its local
 * before the locks are taken, and reads the statistics, which take the
 * large-block cache's lock, before and after. The test used to stop a
 * thread that allocated and freed in a loop, with a signal, until one
 * stopped it with the lock held; now that no system call is made under the
 * lock, a signal lands there too seldom. Only builds with LC_STATS count
 * the pages.
 */
#if LC_STATS
#define PROBE_SIZE     4000
#define PROBE_PAGES    8
#define WAIT_LIMIT_MS  10000

/* The fork hooks of heap.c, which no header declares. */
void lc_heap_fork_prepare(void);
void lc_heap_fork_parent(void);

static void *probe_blocks[PROBE_PAGES];
static _Atomic(int32_t) holder_holds;      /* the holder has the locks */
static _Atomic(int32_t) holder_release;    /* main lets it release them */
static _Atomic(int32_t) holder_released;   /* it has */

static bool wait_flag(_Atomic(int32_t) *flag, int32_t value) {
    int64_t start = lc_time_start_timer();
    while (atomic_load_explicit(flag, memory_order_acquire) != value) {
        if (lc_time_elapsed_milliseconds(start) > WAIT_LIMIT_MS) return false;
        (void)lc_syscall0(SYS_sched_yield);
    }
    return true;
}

/* Holds the heap's locks until main lets it go. It makes no heap call of
 * its own, so its exit has no page to give back. */
static int32_t lock_holder(void *arg) {
    (void)arg;
    lc_heap_fork_prepare();
    atomic_store_explicit(&holder_holds, 1, memory_order_release);
    bool told = wait_flag(&holder_release, 1);
    lc_heap_fork_parent();
    atomic_store_explicit(&holder_released, 1, memory_order_release);
    return told ? 0 : 1;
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
    lc_heap_free(lc_heap_allocate(16).value);   /* main's local, before the locks */
    int32_t ok = 0;
    lc_thread prober;
    TEST_REQUIRE_OK(lc_thread_create(&prober, probe_holder, &ok));
    lc_thread_join(&prober);
    TEST_REQUIRE(ok);

    lc_heap_stats before, after;
    lc_heap_get_stats(&before);
    atomic_store(&holder_holds, 0);
    atomic_store(&holder_release, 0);
    atomic_store(&holder_released, 0);
    lc_thread holder;
    TEST_REQUIRE_OK(lc_thread_create(&holder, lock_holder, NULL));
    bool held = wait_flag(&holder_holds, 1);
    if (held) {
        for (int p = 0; p < PROBE_PAGES; p++) lc_heap_free(probe_blocks[p]);
    }
    atomic_store_explicit(&holder_release, 1, memory_order_release);
    bool released = wait_flag(&holder_released, 1);
    if (released) lc_heap_get_stats(&after);
    int32_t status = lc_thread_join_result(&holder).value;
    TEST_REQUIRE(held && released);
    TEST_ASSERT_EQ(status, 0);

    _test_print_text("  ");
    lc_print_unsigned(TEST_FD, after.heap_pages_reclaimed - before.heap_pages_reclaimed);
    _test_print_text(" pages came back by the time the holder had released the lock\n");
    TEST_ASSERT_EQ(after.heap_pages_reclaimed - before.heap_pages_reclaimed, (uint64_t)PROBE_PAGES);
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
 * local must have its page before the clone: its first allocation takes
 * heap_global_lock for one, which the parent holds until the child exits,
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
 * to the head, and put the second, empty, in the class's reserve, as it is
 * no longer the head; once LC_HEAP_PURGE_OPS more allocations and frees of
 * the child's have not taken it back, it goes back to its segment. Had the
 * hook given the pages to no thread of the child's, each free would
 * have gone onto the page's remote list, where no thread's allocation of
 * the class drained it, and the page would have stayed. */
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
        lc_heap_stats before, emptied, after;
        lc_heap_get_stats(&before);
        for (int i = FORK_OWN_BLOCKS; i < 2 * FORK_OWN_BLOCKS; i++) lc_heap_free(blocks[i]);
        lc_heap_free(blocks[0]);
        lc_heap_get_stats(&emptied);
        for (int i = 0; i < LC_HEAP_PURGE_OPS / 2 + 1; i++) lc_heap_free(lc_heap_allocate(16).value);
        lc_heap_get_stats(&after);
        lc_kernel_exit(emptied.heap_pages_reclaimed == before.heap_pages_reclaimed &&
                       after.heap_pages_reclaimed == before.heap_pages_reclaimed + 1 ? 0 : 1);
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
#define RESERVE_PAGES 2   /* the reserve pages a thread keeps per class, at most */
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
 * reverse, gives back every page but the head and the two of the class's
 * reserve. Each free into a full page moves it to the head, and the page it
 * displaces goes to the reserve when it is empty, or back to its segment
 * when the reserve is full: kept in the list, it would stay there, empty,
 * as no free can come into it, and the heap would keep every page the class
 * had used. Only builds with LC_STATS count the pages.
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
    TEST_ASSERT(after.heap_pages_reclaimed - before.heap_pages_reclaimed >= ORDER_PAGES - 1 - RESERVE_PAGES);
#endif

    TEST_REQUIRE(order_fill());
    lc_heap_get_stats(&before);
    for (uint32_t i = ORDER_PAGES * HEAD_BLOCKS; i-- > 0; ) lc_heap_free(head_blocks[i]);
    lc_heap_get_stats(&after);
#if LC_STATS
    TEST_ASSERT(after.heap_pages_reclaimed - before.heap_pages_reclaimed >= ORDER_PAGES - 1 - RESERVE_PAGES);
#endif
}

/* ===== The reserve: emptied pages kept for reuse, and the purge delay =====
 *
 * A page of the owner's that empties where it is not the head of its
 * class's list joins the class's reserve, at most RESERVE_PAGES of them,
 * instead of going back to its segment: it stays resident, on no list, and
 * the next allocation of the class that finds every page of its list full
 * takes it back, the newest first, with no lock and no page fault. A page
 * that empties when the reserve is full goes back at once. A reserve page
 * that LC_HEAP_PURGE_OPS allocations and frees of its owner have passed
 * without taking it back goes back then. These tests tell the pages apart
 * by their addresses, and count the pages given back where LC_STATS keeps
 * the count. They use 3500-byte requests, in the 3584-byte class, 18 blocks
 * a page, so that filling and emptying pages costs a few dozen operations,
 * far from the purge delay, except where a test spends the delay itself.
 */
#define RESERVE_SIZE   3500
#define RESERVE_BLOCKS 18
#define RESERVE_MOST   4   /* the pages a test fills at once, at most */

static void *reserve_blocks[RESERVE_MOST * RESERVE_BLOCKS];

static uint64_t pages_reclaimed(void) {
    lc_heap_stats stats;
    lc_heap_get_stats(&stats);
    return stats.heap_pages_reclaimed;
}

#if LC_STATS
/* `count` allocations and frees of 16 bytes, a class none of these tests
 * keeps pages of in its reserve: operations of the thread's that count
 * towards the purge delay of its reserve pages. */
static void reserve_spend_ops(int count) {
    void *block = NULL;
    for (int i = 0; i < count; i++) {
        if (i % 2 == 0) {
            lc_result_ptr r = lc_heap_allocate(16);
            if (lc_ptr_is_err(r)) return;
            block = r.value;
        } else {
            lc_heap_free(block);
        }
    }
}
#endif

/* Fills `pages` pages of the class into reserve_blocks: block i is on
 * page i / RESERVE_BLOCKS, as each page is empty when its turn comes and is
 * filled in order. */
static bool reserve_fill(uint32_t pages) {
    for (uint32_t i = 0; i < pages * RESERVE_BLOCKS; i++) {
        lc_result_ptr r = lc_heap_allocate(RESERVE_SIZE);
        if (lc_ptr_is_err(r)) return false;
        reserve_blocks[i] = r.value;
        if (i % RESERVE_BLOCKS != 0 && !same_page(r.value, reserve_blocks[i - 1])) return false;
    }
    return true;
}

/* Frees the first `pages` pages' blocks of reserve_blocks, in order. */
static void reserve_free(uint32_t pages) {
    for (uint32_t i = 0; i < pages * RESERVE_BLOCKS; i++) lc_heap_free(reserve_blocks[i]);
}

#if LC_STATS
/* A full page and one block on a second page, the head; the frees in the
 * order of the allocations move the full page to the head, where it
 * empties, and empty the second page where it is not the head: it joins
 * the reserve. Returns the second page's block, which is free now. */
static void *reserve_one_page(void) {
    if (!reserve_fill(1)) return NULL;
    lc_result_ptr r = lc_heap_allocate(RESERVE_SIZE);
    if (lc_ptr_is_err(r)) return NULL;
    reserve_free(1);
    lc_heap_free(r.value);
    return r.value;
}
#endif

/*
 * examples/bench_heap.c's batch of 256 blocks of 256 bytes, in the 320-byte
 * class: 204 blocks fill a page, and the other 52 spill onto a second, the
 * head. Freed in the order they were allocated, the full page moves to the
 * head, where it empties, and the second page empties where it is not the
 * head. It joins the reserve, and every later batch spills onto it again:
 * no page goes back, and none is faulted in (HEAP-reclaim-thrash's batch
 * case, which gave the page back and faulted a fresh one in every batch).
 */
#define BATCH_SIZE   256
#define BATCH_BLOCKS 256
#define BATCH_FILL   204   /* 65536 / 320 */

static void test_heap_batch_spills_onto_its_reserve_page(void) {
    void **blocks = head_blocks;
    uint64_t before = pages_reclaimed();
    void *spill = NULL;
    for (int round = 0; round < 100; round++) {
        for (int i = 0; i < BATCH_BLOCKS; i++) {
            lc_result_ptr r = lc_heap_allocate(BATCH_SIZE);
            TEST_REQUIRE_PTR_OK(r);
            blocks[i] = r.value;
        }
        TEST_REQUIRE(same_page(blocks[0], blocks[BATCH_FILL - 1]));
        TEST_REQUIRE(!same_page(blocks[0], blocks[BATCH_FILL]));
        if (round == 0) spill = blocks[BATCH_FILL];
        TEST_ASSERT(same_page(blocks[BATCH_FILL], spill));
        for (int i = 0; i < BATCH_BLOCKS; i++) lc_heap_free(blocks[i]);
    }
#if LC_STATS
    TEST_ASSERT_EQ(pages_reclaimed(), before);
#else
    (void)before;
#endif
}

/*
 * Four full pages of a class, freed in the order of their blocks: each
 * free into a full page moves it to the head and displaces the head, which
 * is empty from the second page on. The first two displaced heads join the
 * reserve, and the third goes back to its segment, as the reserve is full.
 * The next allocations that find the list full take the reserve pages
 * back, the newest first, and then a fresh page.
 */
static void test_heap_reserve_keeps_two_displaced_heads(void) {
    TEST_REQUIRE(reserve_fill(4));
    void *page[4];
    for (int p = 0; p < 4; p++) page[p] = reserve_blocks[p * RESERVE_BLOCKS];
    uint64_t before = pages_reclaimed();
    reserve_free(4);
    uint64_t freed = pages_reclaimed();
#if LC_STATS
    TEST_ASSERT_EQ(freed - before, (uint64_t)1);   /* the third page */
#else
    (void)before;
    (void)freed;
#endif

    /* The head, the fourth page, then the reserve's second and first, and
     * then a free page, which may be the third again. */
    TEST_REQUIRE(reserve_fill(4));
    TEST_ASSERT(same_page(reserve_blocks[0], page[3]));
    TEST_ASSERT(same_page(reserve_blocks[RESERVE_BLOCKS], page[1]));
    TEST_ASSERT(same_page(reserve_blocks[2 * RESERVE_BLOCKS], page[0]));
    TEST_ASSERT(!same_page(reserve_blocks[3 * RESERVE_BLOCKS], page[0]));
    TEST_ASSERT(!same_page(reserve_blocks[3 * RESERVE_BLOCKS], page[1]));
    TEST_ASSERT(!same_page(reserve_blocks[3 * RESERVE_BLOCKS], page[3]));
#if LC_STATS
    TEST_ASSERT_EQ(pages_reclaimed(), freed);
#endif
    reserve_free(4);
}

/*
 * A reserve page goes back to its segment at the LC_HEAP_PURGE_OPS-th
 * allocation or free of its owner after the free that put it there, and
 * not one before; one that an allocation took back in the meantime starts
 * its delay again when it next joins the reserve.
 */
static void test_heap_reserve_page_goes_back_after_the_purge_delay(void) {
#if LC_STATS
    void *spare = reserve_one_page();
    TEST_REQUIRE_NOT_NULL(spare);
    uint64_t before = pages_reclaimed();
    reserve_spend_ops(LC_HEAP_PURGE_OPS - 1);
    TEST_ASSERT_EQ(pages_reclaimed(), before);
    reserve_spend_ops(1);
    TEST_ASSERT_EQ(pages_reclaimed(), before + 1);

    /* Again, and halfway through the delay a page's worth and one more
     * block take the reserve page back, and their frees put it there
     * again: its delay starts over. */
    spare = reserve_one_page();
    TEST_REQUIRE_NOT_NULL(spare);
    before = pages_reclaimed();
    reserve_spend_ops(LC_HEAP_PURGE_OPS / 2);
    void *again = reserve_one_page();
    TEST_REQUIRE_NOT_NULL(again);
    TEST_ASSERT(same_page(again, spare));
    TEST_ASSERT_EQ(pages_reclaimed(), before);
    reserve_spend_ops(LC_HEAP_PURGE_OPS - 1);
    TEST_ASSERT_EQ(pages_reclaimed(), before);
    reserve_spend_ops(1);
    TEST_ASSERT_EQ(pages_reclaimed(), before + 1);
#endif
}

/* A thread with a head page and two reserve pages of a class, and a page
 * that went back as the reserve was full, gives the three it keeps back at
 * its exit. */
#if LC_STATS
typedef struct {
    uint64_t during;   /* the pages it gave back before its exit */
    bool     ok;
} reserve_exit_work;

static int32_t reserve_exit_worker(void *arg) {
    reserve_exit_work *w = arg;
    uint64_t before = pages_reclaimed();
    w->ok = reserve_fill(4);
    if (!w->ok) return 0;
    reserve_free(4);
    w->during = pages_reclaimed() - before;
    return 0;
}
#endif

static void test_heap_exit_gives_back_the_reserve(void) {
#if LC_STATS
    reserve_exit_work w = { 0 };
    uint64_t before = pages_reclaimed();
    lc_thread t;
    TEST_REQUIRE_OK(lc_thread_create(&t, reserve_exit_worker, &w));
    lc_thread_join(&t);
    TEST_REQUIRE(w.ok);
    TEST_ASSERT_EQ(w.during, (uint64_t)1);
    TEST_ASSERT_EQ(pages_reclaimed() - before, (uint64_t)4);
#endif
}

/*
 * In the child of a fork, the forking thread's reserve page is its own
 * still, named by its local, which the child's thread finds through its
 * copy of the forking thread's control block: the child's hook keeps it, and it goes back
 * after the purge delay, as the child's. The pages of a thread the child
 * does not have, its empty head page and its reserve page, go back in the
 * hook. The other thread waits, holding no lock, from before the fork to
 * after it, so the fork comes while no thread starts one.
 */
#if LC_STATS
typedef struct {
    bool             ok;
    _Atomic(int32_t) ready;
    _Atomic(int32_t) done;
} reserve_fork_other;

static int32_t reserve_fork_holder(void *arg) {
    reserve_fork_other *o = arg;
    o->ok = reserve_one_page() != NULL;
    atomic_store_explicit(&o->ready, 1, memory_order_release);
    (void)fork_wait_flag(&o->done, 1);
    return 0;
}
#endif

static void test_heap_fork_child_keeps_its_reserve(void) {
#if LC_STATS
    reserve_fork_other other = { 0 };
    lc_thread t;
    TEST_REQUIRE_OK(lc_thread_create(&t, reserve_fork_holder, &other));
    bool ready = fork_wait_flag(&other.ready, 1) && other.ok;
    void *spare = ready ? reserve_one_page() : NULL;
    uint64_t before = pages_reclaimed();
    lc_sysret pid = ready && spare != NULL ? lc_kernel_fork() : -1;
    if (pid == 0) {
        uint64_t hooked = pages_reclaimed();
        reserve_spend_ops(LC_HEAP_PURGE_OPS);
        uint64_t purged = pages_reclaimed();
        lc_kernel_exit(hooked != before + 2 ? 3 : purged != hooked + 1 ? 4 : 0);
    }
    int32_t status = fork_exit_status(pid);
    atomic_store_explicit(&other.done, 1, memory_order_release);
    lc_thread_join(&t);
    TEST_REQUIRE(ready);
    TEST_REQUIRE_NOT_NULL(spare);
    if (status != 0) {
        _test_print_text("  the child ended with wait status ");
        lc_print_signed(TEST_FD, status);
        _test_print_text(" (exit 3: the hook did not give back the other thread's two pages alone;"
                         " exit 4: the purge did not give back the child's reserve page)\n");
    }
    TEST_ASSERT_EQ(status, 0);
#endif
}

/*
 * A page that a thread adopted from one that exited keeps the rules of the
 * adopter's pages: once the adopter has emptied it where it is not the
 * head, it joins the adopter's reserve, and the adopter's next allocation
 * that finds its list full takes it back. 1200-byte requests take the
 * 1280-byte class, 51 blocks a page, which no other test uses.
 */
#define ADOPT_SIZE   1200
#define ADOPT_BLOCKS 51

static void test_heap_adopted_page_joins_the_adopters_reserve(void) {
    exit_work dead = { .size = ADOPT_SIZE, .count = 1, .free_them = false };
    TEST_REQUIRE(run_exit_worker(&dead));
    void *x = dead.blocks[0];
    static void *b[3 * ADOPT_BLOCKS];
    /* The abandoned page, x's, is adopted, and fills; then a page y, full,
     * and a page z, the head, with one block. */
    for (uint32_t i = 0; i < 2 * ADOPT_BLOCKS; i++) {
        lc_result_ptr r = lc_heap_allocate(ADOPT_SIZE);
        TEST_REQUIRE_PTR_OK(r);
        b[i] = r.value;
    }
    for (uint32_t i = 0; i < ADOPT_BLOCKS - 1; i++) TEST_REQUIRE(same_page(b[i], x));
    void *y = b[ADOPT_BLOCKS - 1];
    for (uint32_t i = ADOPT_BLOCKS; i < 2 * ADOPT_BLOCKS - 1; i++) TEST_REQUIRE(same_page(b[i], y));
    void *z = b[2 * ADOPT_BLOCKS - 1];
    TEST_REQUIRE(!same_page(z, x) && !same_page(z, y));

    uint64_t before = pages_reclaimed();
    lc_heap_free(x);       /* x's page, full, to the head */
    lc_heap_free(y);       /* y's page, full, to the head */
    for (uint32_t i = 0; i < ADOPT_BLOCKS - 1; i++) lc_heap_free(b[i]);   /* x's page empties */
#if LC_STATS
    TEST_ASSERT_EQ(pages_reclaimed(), before);
#else
    (void)before;
#endif

    /* y's page has one block free, z's page fifty: then the list is full,
     * and the next block is on x's page again. */
    for (uint32_t i = 0; i < ADOPT_BLOCKS; i++) {
        lc_result_ptr r = lc_heap_allocate(ADOPT_SIZE);
        TEST_REQUIRE_PTR_OK(r);
        b[i] = r.value;
        TEST_ASSERT(!same_page(r.value, x));
    }
    lc_result_ptr r = lc_heap_allocate(ADOPT_SIZE);
    TEST_REQUIRE_PTR_OK(r);
    TEST_ASSERT(same_page(r.value, x));
#if LC_STATS
    TEST_ASSERT_EQ(pages_reclaimed(), before);
#endif
}

/* ===== Full pages, the collect list and orphan lists =====
 *
 * The allocation walk moves a page it finds full to its class's full list,
 * which no walk visits, and a free that makes room in it brings it back:
 * the owner's own free moves it to the head at once, and the first remote
 * free queues it, by its block, on the owner's collect list, which the
 * owner applies when its walk finds no room, before it takes a reserve page,
 * adopts one or takes a fresh one. A free into a page of a thread that has
 * exited joins the page's orphan list once one of them has queued the page
 * on the heap's list of orphan frees. These tests tell pages apart by their
 * addresses; where the library has the debug heap's counters, they count
 * the pages the walks visit and the pages in use too, and where it keeps
 * LC_STATS, the pages given back and the blocks in use. Each uses a class
 * that no other test allocates from: 1000-byte requests take the 1024-byte
 * class, 64 blocks a page; 2000, the 2048-byte class, 32 a page; 800, the
 * 896-byte class, 73 a page; 600, the 640-byte class, 102 a page; 400, the
 * 448-byte class, 146 a page; 100, the 128-byte class, 512 a page.
 */
#define FULL_LIMIT_MS 8000

/* The debug heap's counters (src/heap.c): pages visited by its walks and
 * collects, and pages held by a class. Without LC_HEAP_DEBUG the library
 * has neither, and their addresses are NULL. */
[[gnu::weak]] extern _Atomic(uint64_t) lc_heap_debug_pages_visited;
[[gnu::weak]] extern _Atomic(int64_t) lc_heap_debug_pages_in_use;

static bool full_counted(void) {
    return &lc_heap_debug_pages_visited != NULL && &lc_heap_debug_pages_in_use != NULL;
}

static uint64_t full_visits(void) {
    return full_counted() ? atomic_load_explicit(&lc_heap_debug_pages_visited, memory_order_relaxed) : 0;
}

static int64_t full_in_use(void) {
    return full_counted() ? atomic_load_explicit(&lc_heap_debug_pages_in_use, memory_order_relaxed) : 0;
}

static uint64_t full_active_allocations(void) {
    lc_heap_stats stats;
    lc_heap_get_stats(&stats);
    return stats.active_allocations;
}

/* Waits, sleeping, until `flag` is `value`, for FULL_LIMIT_MS at most. */
static bool full_wait_flag(_Atomic(int32_t) *flag, int32_t value) {
    int64_t start = lc_time_start_timer();
    while (atomic_load_explicit(flag, memory_order_acquire) != value) {
        if (lc_time_elapsed_milliseconds(start) > FULL_LIMIT_MS) return false;
        lc_time_sleep_microseconds(100);
    }
    return true;
}

/* Fills `pages` fresh pages of `size`, `per_page` blocks each, into
 * `blocks`: block i is on page i / per_page. The walk of the allocation
 * that starts each page after the first has moved the page before it,
 * full, to the full list; the last page, the head, is full. */
static bool full_fill(void **blocks, size_t size, uint32_t per_page, uint32_t pages) {
    for (uint32_t i = 0; i < pages * per_page; i++) {
        lc_result_ptr r = lc_heap_allocate(size);
        if (lc_ptr_is_err(r)) return false;
        blocks[i] = r.value;
        if (i > 0 && same_page(r.value, blocks[i - 1]) != (i % per_page != 0)) return false;
    }
    return true;
}

typedef struct {
    void   **blocks;
    uint32_t count;
} full_remote_frees;

static int32_t full_remote_freer(void *arg) {
    full_remote_frees *f = arg;
    for (uint32_t i = 0; i < f->count; i++) lc_heap_free(f->blocks[i]);
    return 0;
}

/* Frees `count` blocks from a thread of its own, which the pages' owner is
 * not, and returns when it has exited. */
static bool full_free_from_a_thread(void **blocks, uint32_t count) {
    full_remote_frees f = { blocks, count };
    lc_thread t;
    if (lc_is_err(lc_thread_create(&t, full_remote_freer, &f))) return false;
    lc_thread_join(&t);
    return true;
}

#define FL_SIZE   1000
#define FL_BLOCKS 64
#define FL_PAGES  16

static void *fl_blocks[(FL_PAGES + 1) * FL_BLOCKS];

/*
 * The owner's free into a page on the full list moves it to the head in
 * one step, and the next allocation takes the block just freed, visiting
 * that page alone; once it is full again, the walk visits it and the page
 * behind it once, moves both to the full list, and takes a fresh page.
 */
static void test_heap_full_page_comes_back_on_a_free_of_its_owner(void) {
    TEST_REQUIRE(full_fill(fl_blocks, FL_SIZE, FL_BLOCKS, FL_PAGES));
    void *freed = fl_blocks[3 * FL_BLOCKS + 5];
    uint64_t v0 = full_visits();
    lc_heap_free(freed);
    lc_result_ptr r = lc_heap_allocate(FL_SIZE);
    TEST_REQUIRE_PTR_OK(r);
    TEST_ASSERT(r.value == freed);
    fl_blocks[3 * FL_BLOCKS + 5] = r.value;
    uint64_t v1 = full_visits();

    r = lc_heap_allocate(FL_SIZE);
    TEST_REQUIRE_PTR_OK(r);
    fl_blocks[FL_PAGES * FL_BLOCKS] = r.value;
    for (uint32_t p = 0; p < FL_PAGES; p++) TEST_ASSERT(!same_page(r.value, fl_blocks[p * FL_BLOCKS]));
    uint64_t v2 = full_visits();

    /* The new head has room: one page visited, not the sixteen full ones. */
    r = lc_heap_allocate(FL_SIZE);
    TEST_REQUIRE_PTR_OK(r);
    fl_blocks[FL_PAGES * FL_BLOCKS + 1] = r.value;
    TEST_ASSERT(same_page(r.value, fl_blocks[FL_PAGES * FL_BLOCKS]));
    uint64_t v3 = full_visits();
    if (full_counted()) {
        TEST_ASSERT_EQ(v1 - v0, (uint64_t)1);
        TEST_ASSERT_EQ(v2 - v1, (uint64_t)2);
        TEST_ASSERT_EQ(v3 - v2, (uint64_t)1);
    }
    for (uint32_t i = 0; i < FL_PAGES * FL_BLOCKS + 2; i++) lc_heap_free(fl_blocks[i]);
}

#define CL_SIZE   2000
#define CL_BLOCKS 32
#define CL_PAGES  16

static void *cl_blocks[CL_PAGES * CL_BLOCKS];

/*
 * Another thread's free into a page on the full list queues it on the
 * owner's collect list: the owner's next allocation that finds no room in
 * its list applies the list, and takes the block from that page, not from
 * a fresh one, having visited one page in its walk and one in the collect
 * rather than every full page. A second free into a queued page goes onto
 * the page's remote list, which the collect drains too.
 */
static void test_heap_remote_free_into_a_full_page_queues_it(void) {
    TEST_REQUIRE(full_fill(cl_blocks, CL_SIZE, CL_BLOCKS, CL_PAGES));
    int64_t in_use = full_in_use();
    void *one[1] = { cl_blocks[5 * CL_BLOCKS + 7] };
    TEST_REQUIRE(full_free_from_a_thread(one, 1));
    uint64_t v0 = full_visits();
    lc_result_ptr r = lc_heap_allocate(CL_SIZE);
    TEST_REQUIRE_PTR_OK(r);
    TEST_ASSERT(r.value == one[0]);
    cl_blocks[5 * CL_BLOCKS + 7] = r.value;
    uint64_t v1 = full_visits();

    void *two[2] = { cl_blocks[9 * CL_BLOCKS + 1], cl_blocks[9 * CL_BLOCKS + 30] };
    TEST_REQUIRE(full_free_from_a_thread(two, 2));
    for (int k = 0; k < 2; k++) {
        r = lc_heap_allocate(CL_SIZE);
        TEST_REQUIRE_PTR_OK(r);
        TEST_ASSERT(r.value == two[k]);   /* the lowest free block first */
        cl_blocks[9 * CL_BLOCKS + (k == 0 ? 1 : 30)] = r.value;
    }
    uint64_t v2 = full_visits();
    if (full_counted()) {
        TEST_ASSERT_EQ(v1 - v0, (uint64_t)2);   /* the head, full, then the collect's page */
        TEST_ASSERT_EQ(v2 - v1, (uint64_t)3);   /* the same, then the head with room */
        TEST_ASSERT_EQ(full_in_use(), in_use);
    }
    for (uint32_t i = 0; i < CL_PAGES * CL_BLOCKS; i++) lc_heap_free(cl_blocks[i]);
}

/*
 * A page that leaves the full list and empties goes to the reserve by the
 * rules of any page. Another thread frees every block of two full pages,
 * 1 and 2: the first free into each queues it, the others go onto its
 * remote list. The owner's next allocation finds no room, and the collect
 * takes page 2's block first, the newest on the list: page 2 goes to the
 * head, empty, then page 1, which displaces it, and page 2 joins the
 * reserve. Once page 1 is full again, the next allocation takes page 2
 * back from the reserve, and no page went back to its segment.
 */
static void test_heap_collected_page_that_empties_joins_the_reserve(void) {
    TEST_REQUIRE(full_fill(cl_blocks, CL_SIZE, CL_BLOCKS, 4));
    void *page1 = cl_blocks[CL_BLOCKS];
    void *page2 = cl_blocks[2 * CL_BLOCKS];
    TEST_REQUIRE(full_free_from_a_thread(&cl_blocks[CL_BLOCKS], 2 * CL_BLOCKS));
    uint64_t before = pages_reclaimed();
    int64_t in_use = full_in_use();
    uint64_t v0 = full_visits();
    for (uint32_t i = 0; i < CL_BLOCKS; i++) {
        lc_result_ptr r = lc_heap_allocate(CL_SIZE);
        TEST_REQUIRE_PTR_OK(r);
        TEST_ASSERT(same_page(r.value, page1));
        cl_blocks[CL_BLOCKS + i] = r.value;
    }
    TEST_ASSERT(cl_blocks[CL_BLOCKS] == page1);
    uint64_t v1 = full_visits();
    lc_result_ptr r = lc_heap_allocate(CL_SIZE);
    TEST_REQUIRE_PTR_OK(r);
    TEST_ASSERT(r.value == page2);
    cl_blocks[2 * CL_BLOCKS] = r.value;
#if LC_STATS
    TEST_ASSERT_EQ(pages_reclaimed(), before);
#else
    (void)before;
#endif
    if (full_counted()) {
        /* The walk's head, then two collected pages; one page a block
         * after that; and the walk of the last allocation, page 1. */
        TEST_ASSERT_EQ(v1 - v0, (uint64_t)(3 + CL_BLOCKS - 1));
        TEST_ASSERT_EQ(full_visits() - v1, (uint64_t)1);
        TEST_ASSERT_EQ(full_in_use(), in_use);
    }
    for (uint32_t i = 0; i < 2 * CL_BLOCKS + 1; i++) lc_heap_free(cl_blocks[i]);
    for (uint32_t i = 3 * CL_BLOCKS; i < 4 * CL_BLOCKS; i++) lc_heap_free(cl_blocks[i]);
}

#define EX_SIZE   800
#define EX_BLOCKS 73

typedef struct {
    void            *blocks[4 * EX_BLOCKS];
    bool             ok;
    _Atomic(int32_t) filled;
    _Atomic(int32_t) go;
} full_exit_work;

static int32_t full_exit_worker(void *arg) {
    full_exit_work *w = arg;
    w->ok = full_fill(w->blocks, EX_SIZE, EX_BLOCKS, 4);
    atomic_store_explicit(&w->filled, 1, memory_order_release);
    (void)full_wait_flag(&w->go, 1);
    return 0;
}

/*
 * A thread's exit applies its collect list and walks its full list. It
 * fills four pages, and main frees every block of its page 1 and one of
 * its page 2, each page queued on the thread's collect list by its first
 * free; then it exits. The exit applies both blocks: page 1, empty, goes
 * back, and pages 0, 2 and 3, from the full list and the head, are
 * abandoned with their blocks, which main's frees then give back. Without
 * the collect at the exit, page 2 would keep a block for good, and page 1
 * too.
 */
static void test_heap_exit_applies_the_collect_list_and_the_full_list(void) {
    int64_t in_use = full_in_use();
    uint64_t active = full_active_allocations();
    uint64_t before = pages_reclaimed();
    static full_exit_work w;
    lc_thread t;
    TEST_REQUIRE_OK(lc_thread_create(&t, full_exit_worker, &w));
    bool filled = full_wait_flag(&w.filled, 1) && w.ok;
    if (filled) {
        for (uint32_t i = 0; i < EX_BLOCKS; i++) lc_heap_free(w.blocks[EX_BLOCKS + i]);
        lc_heap_free(w.blocks[2 * EX_BLOCKS]);
    }
    atomic_store_explicit(&w.go, 1, memory_order_release);
    lc_thread_join(&t);
    TEST_REQUIRE(filled);
    uint64_t at_exit = pages_reclaimed();
    for (uint32_t i = 0; i < EX_BLOCKS; i++) lc_heap_free(w.blocks[i]);
    for (uint32_t i = 2 * EX_BLOCKS + 1; i < 4 * EX_BLOCKS; i++) lc_heap_free(w.blocks[i]);
#if LC_STATS
    TEST_ASSERT_EQ(at_exit - before, (uint64_t)1);
    TEST_ASSERT_EQ(pages_reclaimed() - at_exit, (uint64_t)3);
    TEST_ASSERT_EQ(full_active_allocations(), active);
#else
    (void)at_exit;
    (void)before;
    (void)active;
#endif
    if (full_counted()) TEST_ASSERT_EQ(full_in_use(), in_use);
}

#define FK_SIZE   600
#define FK_BLOCKS 102

/* Only the test below that counts pages uses the holder, so only builds
 * with LC_STATS have it. */
#if LC_STATS
typedef struct {
    void            *blocks[2 * FK_BLOCKS];
    bool             ok;
    _Atomic(int32_t) filled;
    _Atomic(int32_t) done;
} full_fork_state;

/* Fills two pages, the first on its full list, and holds them until main
 * is done, then frees what main has not. */
static int32_t full_fork_holder(void *arg) {
    full_fork_state *s = arg;
    s->ok = full_fill(s->blocks, FK_SIZE, FK_BLOCKS, 2);
    atomic_store_explicit(&s->filled, 1, memory_order_release);
    (void)full_wait_flag(&s->done, 1);
    if (s->ok)
        for (uint32_t i = 0; i < 2 * FK_BLOCKS; i++)
            if (s->blocks[i] != NULL) lc_heap_free(s->blocks[i]);
    return 0;
}
#endif

/*
 * In the child of a fork, the collect list of a thread the child does not
 * have is applied before its pages are orphaned. The holder's page 0 is on
 * its full list, and main's free of one of its blocks queues it on the
 * holder's collect list; in the child, which has no holder, freeing the
 * page's other blocks gives the page back. Without the hook's apply of
 * the list, the queued block would keep its bit for good. The holder
 * waits, holding no lock and starting no thread, from before the fork to
 * after it. Only builds with LC_STATS count the pages.
 */
static void test_heap_fork_child_applies_another_threads_collect_list(void) {
#if LC_STATS
    static full_fork_state s;
    lc_thread t;
    TEST_REQUIRE_OK(lc_thread_create(&t, full_fork_holder, &s));
    bool filled = full_wait_flag(&s.filled, 1) && s.ok;
    lc_sysret pid = -1;
    if (filled) {
        lc_heap_free(s.blocks[17]);
        pid = lc_kernel_fork();
        if (pid == 0) {
            uint64_t before = pages_reclaimed();
            for (uint32_t i = 0; i < FK_BLOCKS; i++)
                if (i != 17) lc_heap_free(s.blocks[i]);
            lc_kernel_exit(pages_reclaimed() == before + 1 ? 0 : 1);
        }
        s.blocks[17] = NULL;
    }
    int32_t status = fork_exit_status(pid);
    atomic_store_explicit(&s.done, 1, memory_order_release);
    lc_thread_join(&t);
    TEST_REQUIRE(filled);
    TEST_ASSERT(pid > 0);
    TEST_ASSERT_EQ(status, 0);
#endif
}

typedef struct {
    void            *block;
    _Atomic(int32_t) freed;
    _Atomic(int32_t) done;
} full_fork_freer_state;

/* Frees main's block, a remote free, and waits until main is done. */
static int32_t full_fork_freer(void *arg) {
    full_fork_freer_state *s = arg;
    lc_heap_free(s->block);
    atomic_store_explicit(&s->freed, 1, memory_order_release);
    (void)full_wait_flag(&s->done, 1);
    return 0;
}

/*
 * In the child of a fork, the forking thread keeps its collect list. Main
 * fills two pages, the first on its full list, and another thread's free
 * of one of its blocks queues that page on main's collect list; in the
 * child, the allocation that finds no room collects it, and takes that
 * block. The freer waits from before the fork to after it.
 */
static void test_heap_fork_child_keeps_its_collect_list(void) {
    static void *blocks[2 * FK_BLOCKS];
    TEST_REQUIRE(full_fill(blocks, FK_SIZE, FK_BLOCKS, 2));
    static full_fork_freer_state s;
    s.block = blocks[40];
    lc_thread t;
    TEST_REQUIRE_OK(lc_thread_create(&t, full_fork_freer, &s));
    bool freed = full_wait_flag(&s.freed, 1);
    lc_sysret pid = -1;
    if (freed) {
        pid = lc_kernel_fork();
        if (pid == 0) {
            lc_result_ptr r = lc_heap_allocate(FK_SIZE);
            lc_kernel_exit(lc_ptr_is_ok(r) && r.value == blocks[40] ? 0 : 1);
        }
    }
    int32_t status = fork_exit_status(pid);
    atomic_store_explicit(&s.done, 1, memory_order_release);
    lc_thread_join(&t);
    TEST_REQUIRE(freed);
    TEST_ASSERT(pid > 0);
    TEST_ASSERT_EQ(status, 0);
    lc_result_ptr r = lc_heap_allocate(FK_SIZE);   /* and so does the parent */
    TEST_REQUIRE_PTR_OK(r);
    TEST_ASSERT(r.value == blocks[40]);
    blocks[40] = r.value;
    for (uint32_t i = 0; i < 2 * FK_BLOCKS; i++) lc_heap_free(blocks[i]);
}

#define AD3_SIZE    400
#define AD3_BLOCKS  146
#define AD3_QUARTER (AD3_BLOCKS / 4)
#define AD3_FIRST   50

typedef struct {
    void *blocks[2 * AD3_BLOCKS];
    bool  ok;
} full_adopt_work;

static int32_t full_adopt_worker(void *arg) {
    full_adopt_work *w = arg;
    w->ok = full_fill(w->blocks, AD3_SIZE, AD3_BLOCKS, 2);
    return 0;
}

/*
 * A page that was on its owner's full list when the owner exited is
 * abandoned full, and adopted once a quarter of its blocks are free; the
 * adopter's own rules hold for it then: its walk moves the page to the
 * full list once full, and the adopter's free into it brings it back.
 */
static void test_heap_adoption_of_a_page_from_the_full_list(void) {
    static full_adopt_work w;
    lc_thread t;
    TEST_REQUIRE_OK(lc_thread_create(&t, full_adopt_worker, &w));
    lc_thread_join(&t);
    TEST_REQUIRE(w.ok);
    void *page0 = w.blocks[0];
    void *page1 = w.blocks[AD3_BLOCKS];
    for (uint32_t i = AD3_FIRST; i < AD3_FIRST + AD3_QUARTER + 1; i++) lc_heap_free(w.blocks[i]);
    for (uint32_t i = AD3_FIRST; i < AD3_FIRST + AD3_QUARTER + 1; i++) {
        lc_result_ptr r = lc_heap_allocate(AD3_SIZE);
        TEST_REQUIRE_PTR_OK(r);
        TEST_ASSERT(r.value == w.blocks[i]);   /* adopted, lowest first */
        w.blocks[i] = r.value;
    }
    /* Page 0 is full again, and page 1 has no room: a fresh page. */
    lc_result_ptr r = lc_heap_allocate(AD3_SIZE);
    TEST_REQUIRE_PTR_OK(r);
    void *fresh = r.value;
    TEST_ASSERT(!same_page(fresh, page0) && !same_page(fresh, page1));
    void *freed = w.blocks[AD3_FIRST + 3];
    lc_heap_free(freed);   /* its own free now, into a page of its full list */
    r = lc_heap_allocate(AD3_SIZE);
    TEST_REQUIRE_PTR_OK(r);
    TEST_ASSERT(r.value == freed);
    w.blocks[AD3_FIRST + 3] = r.value;
    lc_heap_free(fresh);
    for (uint32_t i = 0; i < 2 * AD3_BLOCKS; i++) lc_heap_free(w.blocks[i]);
}

/*
 * e16_mt_stress, at four threads: two producers allocate tagged blocks of
 * mixed sizes, large ones too, and free half of them themselves after
 * checking their tags; the other half they hand, through slots, each to
 * its consumer, which checks the tag and frees the block, a remote free.
 * Every block must keep its tag, every handed block be freed, and the
 * heap hold no more blocks, nor pages, after the threads have exited than
 * before. The threads yield when they find no slot to use, so that the
 * test is short on two CPUs too.
 */
#define E16_PRODUCERS 2
#define E16_SLOTS     256
#define E16_ROUNDS    20000

static _Atomic(uint8_t *) e16_slot[E16_PRODUCERS][E16_SLOTS];
static _Atomic(int32_t)   e16_producers_done;
static _Atomic(uint64_t)  e16_bad, e16_handed, e16_consumed;
static const size_t e16_sizes[] = { 1, 8, 24, 40, 100, 300, 1000, 3000, 4080, 5000, 20000 };
#define E16_SIZE_COUNT (sizeof e16_sizes / sizeof e16_sizes[0])

static uint8_t e16_tag(int id, size_t size) {
    return (uint8_t)(id * 16 + (size & 15));
}

static int32_t e16_producer(void *arg) {
    int id = (int)(intptr_t)arg;
    uint64_t seed = 0x9E3779B97F4A7C15ull * (uint64_t)(id + 1);
    for (int round = 0; round < E16_ROUNDS; round++) {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        size_t size = e16_sizes[seed % E16_SIZE_COUNT];
        lc_result_ptr r = lc_heap_allocate(size);
        if (lc_ptr_is_err(r)) {
            atomic_fetch_add(&e16_bad, 1);
            continue;
        }
        uint8_t *p = r.value;
        uint8_t tag = e16_tag(id, size);
        lc_bytes_fill(p, tag, size);
        if (seed & 1) {
            for (size_t k = 0; k < size; k++) {
                if (p[k] != tag) {
                    atomic_fetch_add(&e16_bad, 1);
                    break;
                }
            }
            lc_heap_free(p);
            continue;
        }
        if (size >= 8) {
            uint64_t s64 = size;
            lc_bytes_copy(p, &s64, 8);
        }
        uint32_t k = (uint32_t)(seed >> 20) % E16_SLOTS;
        for (uint32_t tries = 0;; tries++) {
            uint8_t *expected = NULL;
            if (atomic_compare_exchange_weak(&e16_slot[id][k], &expected, p)) break;
            k = (k + 1) % E16_SLOTS;
            if (tries % E16_SLOTS == E16_SLOTS - 1) (void)lc_syscall0(SYS_sched_yield);
        }
        atomic_fetch_add(&e16_handed, 1);
    }
    atomic_fetch_add(&e16_producers_done, 1);
    return 0;
}

static int32_t e16_consumer(void *arg) {
    int id = (int)(intptr_t)arg;
    for (;;) {
        bool got = false;
        for (uint32_t k = 0; k < E16_SLOTS; k++) {
            uint8_t *p = atomic_exchange(&e16_slot[id][k], NULL);
            if (p == NULL) continue;
            got = true;
            size_t size = 1;
            if (p[0] != e16_tag(id, 1)) {
                uint64_t s64;
                lc_bytes_copy(&s64, p, 8);
                size = (size_t)s64;
            }
            if (size > 20000) {
                atomic_fetch_add(&e16_bad, 1);
                continue;
            }
            uint8_t tag = e16_tag(id, size);
            for (size_t b = 8; b < size; b++) {
                if (p[b] != tag) {
                    atomic_fetch_add(&e16_bad, 1);
                    break;
                }
            }
            lc_heap_free(p);
            atomic_fetch_add(&e16_consumed, 1);
        }
        if (got) continue;
        if (atomic_load(&e16_producers_done) == E16_PRODUCERS) {
            bool any = false;
            for (uint32_t k = 0; k < E16_SLOTS; k++)
                if (atomic_load(&e16_slot[id][k]) != NULL) any = true;
            if (!any) return 0;
        }
        (void)lc_syscall0(SYS_sched_yield);
    }
}

static void test_heap_e16_cross_thread_stress(void) {
    int64_t in_use = full_in_use();
    uint64_t active = full_active_allocations();
    lc_thread p[E16_PRODUCERS], c[E16_PRODUCERS];
    for (int i = 0; i < E16_PRODUCERS; i++)
        TEST_REQUIRE_OK(lc_thread_create(&c[i], e16_consumer, (void *)(intptr_t)i));
    for (int i = 0; i < E16_PRODUCERS; i++)
        TEST_REQUIRE_OK(lc_thread_create(&p[i], e16_producer, (void *)(intptr_t)i));
    for (int i = 0; i < E16_PRODUCERS; i++) lc_thread_join(&p[i]);
    for (int i = 0; i < E16_PRODUCERS; i++) lc_thread_join(&c[i]);
    TEST_ASSERT_EQ(atomic_load(&e16_bad), (uint64_t)0);
    TEST_ASSERT_EQ(atomic_load(&e16_consumed), atomic_load(&e16_handed));
    TEST_ASSERT(atomic_load(&e16_handed) > E16_ROUNDS / 2);
#if LC_STATS
    TEST_ASSERT_EQ(full_active_allocations(), active);
#else
    (void)active;
#endif
    if (full_counted()) TEST_ASSERT_EQ(full_in_use(), in_use);
}

/*
 * Frees from three threads at once into the pages of a thread that has
 * exited, as 2.6's second review's bench_consumers does in its mode 1:
 * they go onto the pages' orphan lists, each page queued on the heap's
 * list of orphan frees by one of them, and every page must come back once
 * the threads have exited, in each of a few rounds.
 */
#define OR_SIZE    100
#define OR_PER     512
#define OR_PAGES   32
#define OR_FREERS  3
#define OR_ROUNDS  4

static void *or_blocks[OR_PAGES * OR_PER];
static lc_barrier or_start;

static int32_t or_producer(void *arg) {
    bool *ok = arg;
    *ok = full_fill(or_blocks, OR_SIZE, OR_PER, OR_PAGES);
    return 0;
}

static int32_t or_freer(void *arg) {
    intptr_t k = (intptr_t)arg;
    lc_barrier_wait(&or_start);
    for (intptr_t i = k; i < OR_PAGES * OR_PER; i += OR_FREERS) lc_heap_free(or_blocks[i]);
    return 0;
}

static void test_heap_orphan_frees_from_threads_at_once(void) {
    int64_t in_use = full_in_use();
    for (int round = 0; round < OR_ROUNDS; round++) {
        uint64_t before = pages_reclaimed();
        bool ok = false;
        lc_thread producer;
        TEST_REQUIRE_OK(lc_thread_create(&producer, or_producer, &ok));
        lc_thread_join(&producer);
        TEST_REQUIRE(ok);
        lc_barrier_init(&or_start, OR_FREERS);
        lc_thread freers[OR_FREERS];
        for (intptr_t k = 0; k < OR_FREERS; k++)
            TEST_REQUIRE_OK(lc_thread_create(&freers[k], or_freer, (void *)k));
        for (int k = 0; k < OR_FREERS; k++) lc_thread_join(&freers[k]);
#if LC_STATS
        TEST_ASSERT(pages_reclaimed() - before >= OR_PAGES);
#else
        (void)before;
#endif
        if (full_counted()) TEST_ASSERT_EQ(full_in_use(), in_use);
    }
}

/*
 * Remote frees into the full pages of a thread that exits as they come:
 * the owner fills its pages and exits at once, while two threads free its
 * blocks, so frees queue its pages on its collect list as its exit
 * disarms them, waits for the frees that are queuing one and applies the
 * list, and the frees after the exit are orphan frees. Every block must be
 * freed once and every page come back, in each of the rounds.
 */
#define RX_SIZE   100
#define RX_PER    512
#define RX_PAGES  8
#define RX_ROUNDS 20

typedef struct {
    void            *blocks[RX_PAGES * RX_PER];
    bool             ok;
    _Atomic(int32_t) filled;
} rx_work;

static rx_work rx;

static int32_t rx_owner(void *arg) {
    (void)arg;
    rx.ok = full_fill(rx.blocks, RX_SIZE, RX_PER, RX_PAGES);
    atomic_store_explicit(&rx.filled, 1, memory_order_release);
    return 0;
}

/* Waits for the owner's pages with a yield, not a sleep, so that its frees
 * start as the owner exits. */
static int32_t rx_freer(void *arg) {
    intptr_t k = (intptr_t)arg;
    int64_t start = lc_time_start_timer();
    while (atomic_load_explicit(&rx.filled, memory_order_acquire) == 0) {
        if (lc_time_elapsed_milliseconds(start) > FULL_LIMIT_MS) return 1;
        (void)lc_syscall0(SYS_sched_yield);
    }
    if (!rx.ok) return 0;
    for (intptr_t i = k; i < RX_PAGES * RX_PER; i += 2) lc_heap_free(rx.blocks[i]);
    return 0;
}

static void test_heap_remote_frees_race_their_owners_exit(void) {
    int64_t in_use = full_in_use();
    uint64_t active = full_active_allocations();
    for (int round = 0; round < RX_ROUNDS; round++) {
        atomic_store(&rx.filled, 0);
        rx.ok = false;
        lc_thread owner, freers[2];
        for (intptr_t k = 0; k < 2; k++) TEST_REQUIRE_OK(lc_thread_create(&freers[k], rx_freer, (void *)k));
        TEST_REQUIRE_OK(lc_thread_create(&owner, rx_owner, NULL));
        lc_thread_join(&owner);
        int32_t s0 = lc_thread_join_result(&freers[0]).value;
        int32_t s1 = lc_thread_join_result(&freers[1]).value;
        TEST_REQUIRE(rx.ok);
        TEST_ASSERT_EQ(s0, 0);
        TEST_ASSERT_EQ(s1, 0);
    }
#if LC_STATS
    TEST_ASSERT_EQ(full_active_allocations(), active);
#else
    (void)active;
#endif
    if (full_counted()) TEST_ASSERT_EQ(full_in_use(), in_use);
}

/* ===== The large-block cache and its bounds =====
 *
 * lc_heap_free keeps a freed large mapping in a cache for a later large
 * request, within the bounds of src/heap.c, which these mirror: a request
 * takes a cached mapping only when it has at most CACHE_FIT times the
 * pages the request needs, the one with the fewest pages of those, and the
 * newest of those of a size; the free of a mapping over CACHE_ENTRY_MAX
 * unmaps it; and a free that would take the cache past CACHE_ENTRIES
 * entries or CACHE_BYTES_MAX bytes evicts its oldest entries until the
 * freed mapping fits. A block of n pages is a request of up to n pages
 * less the 32 bytes of its prefix and header. A request tells which
 * mapping it got by its address: a mapping in the cache stays mapped, so
 * no fresh mmap returns its address. One that the cache let go may be
 * mapped again at its address, so the tests tell an eviction by the
 * cache's count, which lc_heap_get_stats gives in every build. Each test
 * starts with the cache empty, as it runs in a process of its own, and
 * with a local for its thread, so that the debug heap's check that no
 * munmap is made with the cache's lock held looks at its frees.
 */
#define CACHE_FIT       2
#define CACHE_ENTRY_MAX ((size_t)32 << 20)
#define CACHE_ENTRIES   16
#define CACHE_BYTES_MAX ((size_t)64 << 20)
#define CACHE_PREFIX    32                                 /* a large block's prefix and header */
#define CACHE_MIB_PAGES (((size_t)1 << 20) / LC_PAGE_SIZE)
#define CACHE_TOP_PAGES (CACHE_ENTRY_MAX / LC_PAGE_SIZE)   /* the most pages an entry has */

/* The largest request whose block takes `pages` pages. */
static size_t cache_request(size_t pages) {
    return pages * LC_PAGE_SIZE - CACHE_PREFIX;
}

static uint8_t *cache_block(size_t pages) {
    lc_result_ptr r = lc_heap_allocate(cache_request(pages));
    return lc_ptr_is_ok(r) ? r.value : NULL;
}

static uint64_t cache_count(void) {
    lc_heap_stats stats;
    lc_heap_get_stats(&stats);
    return stats.large_cache_count;
}

#if LC_STATS
static uint64_t cache_hits(void) {
    lc_heap_stats stats;
    lc_heap_get_stats(&stats);
    return stats.large_cache_hits;
}
#endif

/* Gives the thread a local, and tells whether the cache is empty. */
static bool cache_start(void) {
    lc_heap_free(lc_heap_allocate(16).value);
    return cache_count() == 0;
}

/* A request takes a cached mapping of at most twice its pages, the one
 * with the fewest pages of those, and the newest of a size. */
static void test_heap_large_cache_takes_a_mapping_within_twice_the_request(void) {
    TEST_REQUIRE(cache_start());
#if LC_STATS
    uint64_t hits = cache_hits();
#endif
    uint8_t *nine = cache_block(9);
    uint8_t *six_old = cache_block(6);
    uint8_t *six_new = cache_block(6);
    TEST_REQUIRE(nine != NULL && six_old != NULL && six_new != NULL);
    lc_heap_free(nine);

    /* 4 pages: 9 are more than twice as many, so it maps its own. */
    uint8_t *four = cache_block(4);
    TEST_REQUIRE_NOT_NULL(four);
    TEST_ASSERT(four != nine);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)1);

    /* 5 pages: 9 are at most twice as many. */
    uint8_t *five = cache_block(5);
    TEST_ASSERT(five == nine);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)0);
    lc_heap_free(five);

    /* Of 9, 6 and 6, a request of 5 takes a 6, the newer first. */
    lc_heap_free(six_old);
    lc_heap_free(six_new);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)3);
    uint8_t *first = cache_block(5);
    uint8_t *second = cache_block(5);
    uint8_t *third = cache_block(5);
    TEST_ASSERT(first == six_new);
    TEST_ASSERT(second == six_old);
    TEST_ASSERT(third == nine);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)0);
#if LC_STATS
    TEST_ASSERT_EQ(cache_hits() - hits, (uint64_t)4);
#endif
    lc_heap_free(first);
    lc_heap_free(second);
    lc_heap_free(third);
    lc_heap_free(four);
}

/* A block that a request takes from a larger mapping has that mapping's
 * pages: it grows in place to all of them, its free gives them all back,
 * and a reallocation that moves takes a cached mapping by the same rule
 * and gives the cache the one it leaves. */
static void test_heap_large_block_from_a_larger_mapping_keeps_its_pages(void) {
    TEST_REQUIRE(cache_start());
    uint8_t *nine = cache_block(9);
    TEST_REQUIRE_NOT_NULL(nine);
    lc_heap_free(nine);

    uint8_t *p = cache_block(5);
    TEST_REQUIRE(p == nine);
    p[0] = 0x5A;
    lc_result_ptr grown = lc_heap_reallocate(p, cache_request(9));
    TEST_REQUIRE_PTR_OK(grown);
    TEST_ASSERT(grown.value == p);
    p[cache_request(9) - 1] = 0xA5;
    TEST_ASSERT_EQ(p[0], (uint8_t)0x5A);
    lc_heap_free(p);
    uint8_t *again = cache_block(9);
    TEST_ASSERT(again == nine);

    uint8_t *small = cache_block(3);
    TEST_REQUIRE_NOT_NULL(small);
    for (size_t i = 0; i < cache_request(3); i++) small[i] = (uint8_t)(i * 7);
    lc_heap_free(again);
    lc_result_ptr moved = lc_heap_reallocate(small, cache_request(5));
    TEST_REQUIRE_PTR_OK(moved);
    TEST_ASSERT(moved.value == nine);
    uint8_t *m = moved.value;
    bool same = true;
    for (size_t i = 0; i < cache_request(3); i++) same = same && m[i] == (uint8_t)(i * 7);
    TEST_ASSERT(same);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)1);
    uint8_t *back = cache_block(3);
    TEST_ASSERT(back == small);
    lc_heap_free(back);
    lc_heap_free(m);
}

/* The free of a mapping over 32 MiB unmaps it; one of 32 MiB is kept, and
 * serves a request of half its pages. */
static void test_heap_large_cache_unmaps_a_mapping_over_32_mib(void) {
    TEST_REQUIRE(cache_start());
    uint8_t *top = cache_block(CACHE_TOP_PAGES);
    uint8_t *over = cache_block(CACHE_TOP_PAGES + 1);
    TEST_REQUIRE(top != NULL && over != NULL);
    lc_heap_free(over);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)0);
    lc_heap_free(top);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)1);

    uint8_t *half = cache_block(CACHE_TOP_PAGES / CACHE_FIT);
    TEST_ASSERT(half == top);
    lc_heap_free(half);
    uint8_t *more = cache_block(CACHE_TOP_PAGES + 1);
    TEST_REQUIRE_NOT_NULL(more);
    TEST_ASSERT(more != top);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)1);
    lc_heap_free(more);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)1);
}

/* A free into a full cache evicts its oldest entry, here its largest, and
 * keeps the mapping it frees. */
static void test_heap_large_cache_evicts_its_oldest_entry_when_full(void) {
    TEST_REQUIRE(cache_start());
    static uint8_t *two[CACHE_ENTRIES];
    uint8_t *oldest = cache_block(8);
    TEST_REQUIRE_NOT_NULL(oldest);
    for (int i = 0; i < CACHE_ENTRIES; i++) {
        two[i] = cache_block(2);
        TEST_REQUIRE_NOT_NULL(two[i]);
    }
    lc_heap_free(oldest);
    for (int i = 0; i < CACHE_ENTRIES - 1; i++) lc_heap_free(two[i]);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)CACHE_ENTRIES);
    lc_heap_free(two[CACHE_ENTRIES - 1]);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)CACHE_ENTRIES);

    /* Requests of 2 pages take the 2-page mappings, the newest first, and
     * leave the cache empty: the 8-page one was evicted. */
    for (int i = CACHE_ENTRIES - 1; i >= 0; i--) {
        uint8_t *got = cache_block(2);
        TEST_ASSERT(got == two[i]);
        two[i] = got;
    }
    TEST_ASSERT_EQ(cache_count(), (uint64_t)0);
    for (int i = 0; i < CACHE_ENTRIES; i++) lc_heap_free(two[i]);
}

/* The cache keeps 64 MiB at most: a free that would take it past that
 * evicts its oldest entries, as many as it must. Three mappings of 20 MiB
 * and one of 2 pages fit in it, and four of 20 MiB do not, which this test
 * and the next count on. */
_Static_assert(3 * 20 * ((size_t)1 << 20) + 2 * LC_PAGE_SIZE <= CACHE_BYTES_MAX &&
               4 * 20 * ((size_t)1 << 20) > CACHE_BYTES_MAX, "the cache's 64 MiB");

static void test_heap_large_cache_keeps_64_mib_at_most(void) {
    TEST_REQUIRE(cache_start());
    size_t twenty = 20 * CACHE_MIB_PAGES;
    uint8_t *b[4];
    for (int i = 0; i < 4; i++) {
        b[i] = cache_block(twenty);
        TEST_REQUIRE_NOT_NULL(b[i]);
    }
    uint8_t *top = cache_block(CACHE_TOP_PAGES);
    TEST_REQUIRE_NOT_NULL(top);
    for (int i = 0; i < 3; i++) lc_heap_free(b[i]);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)3);   /* 60 MiB */
    lc_heap_free(b[3]);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)3);   /* 80 MiB, less the oldest's 20 */
    lc_heap_free(top);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)2);   /* b[3]'s 20 and top's 32 */
    uint8_t *got_top = cache_block(CACHE_TOP_PAGES);
    uint8_t *got_b = cache_block(twenty);
    TEST_ASSERT(got_top == top);
    TEST_ASSERT(got_b == b[3]);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)0);
    lc_heap_free(got_top);
    lc_heap_free(got_b);
}

/*
 * The child of a fork has the parent's cache as it was at the fork, with
 * its count of bytes: it takes the cached mappings, the newest first, and
 * evicts the oldest of them, the parent's, when its own frees take the
 * cache past 64 MiB. The parent's cache is as it was. The child's exit
 * status says which step went wrong.
 */
static int32_t cache_fork_child(uint8_t *a, uint8_t *b, uint8_t *s) {
    size_t twenty = 20 * CACHE_MIB_PAGES;
#if LC_STATS
    uint64_t hits = cache_hits();
#endif
    if (cache_count() != 3) return 1;
    uint8_t *s_again = cache_block(2);
    if (s_again != s) return 2;
    lc_heap_free(s_again);                         /* a, b and s, as at the fork */
    uint8_t *x = cache_block(twenty);
    uint8_t *y = cache_block(twenty);
    if (x != b || y != a) return 3;
    uint8_t *c = cache_block(twenty);
    uint8_t *d = cache_block(twenty);
    if (c == NULL || d == NULL || cache_count() != 1) return 4;
    lc_heap_free(y);
    lc_heap_free(x);
    lc_heap_free(c);                               /* s, a, b and c: 60 MiB and 2 pages */
    if (cache_count() != 4) return 5;
    lc_heap_free(d);                               /* evicts s and a */
    if (cache_count() != 3) return 6;
    if (cache_block(twenty) != d || cache_block(twenty) != c || cache_block(twenty) != b) return 7;
    if (cache_count() != 0) return 8;
#if LC_STATS
    if (cache_hits() - hits != 6) return 9;
#endif
    return 0;
}

static void test_heap_fork_child_has_the_large_cache(void) {
    TEST_REQUIRE(cache_start());
    size_t twenty = 20 * CACHE_MIB_PAGES;
    uint8_t *a = cache_block(twenty);
    uint8_t *b = cache_block(twenty);
    uint8_t *s = cache_block(2);
    TEST_REQUIRE(a != NULL && b != NULL && s != NULL);
    lc_heap_free(a);
    lc_heap_free(b);
    lc_heap_free(s);
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) lc_kernel_exit(cache_fork_child(a, b, s));
    int32_t status = fork_exit_status(pid);
    if (status != 0) {
        _test_print_text("  the child ended with wait status ");
        lc_print_signed(TEST_FD, status);
        _test_print_text(" (exit N: step N of cache_fork_child went wrong)\n");
    }
    TEST_ASSERT_EQ(status, 0);

    TEST_ASSERT_EQ(cache_count(), (uint64_t)3);
    uint8_t *s_again = cache_block(2);
    uint8_t *b_again = cache_block(twenty);
    uint8_t *a_again = cache_block(twenty);
    TEST_ASSERT(s_again == s);
    TEST_ASSERT(b_again == b);
    TEST_ASSERT(a_again == a);
    lc_heap_free(s_again);
    lc_heap_free(b_again);
    lc_heap_free(a_again);
}

/*
 * Threads that allocate and free large blocks at once, of sizes that make
 * the cache take, keep, refuse and evict mappings, never get a mapping
 * that another holds: each keeps a few blocks live, with a tag of its own
 * at both ends of each, and checks the tags before it frees one. A
 * mapping handed to two threads, or unmapped while a thread held it,
 * would fail the check or kill the test.
 */
#define CT_THREADS 4
#define CT_LIVE    4
#define CT_ROUNDS  20000

static const size_t ct_pages[] = { 2, 3, 4, 5, 9, 17, 257, 2049, CACHE_TOP_PAGES, CACHE_TOP_PAGES + 1 };
#define CT_SIZES (sizeof(ct_pages) / sizeof(ct_pages[0]))

typedef struct {
    uint64_t id;
    bool     ok;
} ct_work;

static void ct_tag(uint8_t *p, size_t size, uint64_t tag) {
    lc_bytes_copy(p, &tag, sizeof(tag));
    lc_bytes_copy(p + size - sizeof(tag), &tag, sizeof(tag));
}

static bool ct_tagged(const uint8_t *p, size_t size, uint64_t tag) {
    uint64_t head, tail;
    lc_bytes_copy(&head, p, sizeof(head));
    lc_bytes_copy(&tail, p + size - sizeof(tail), sizeof(tail));
    return head == tag && tail == tag;
}

static int32_t ct_worker(void *arg) {
    ct_work *w = arg;
    lc_heap_free(lc_heap_allocate(16).value);   /* a local, for the debug heap's check */
    uint8_t *live[CT_LIVE] = { 0 };
    size_t sizes[CT_LIVE] = { 0 };
    uint64_t tags[CT_LIVE] = { 0 };
    uint64_t random = UINT64_C(0x9E3779B97F4A7C15) * (w->id + 1);
    w->ok = true;
    for (uint32_t round = 0; round < CT_ROUNDS; round++) {
        random ^= random << 13;
        random ^= random >> 7;
        random ^= random << 17;
        uint32_t slot = round % CT_LIVE;
        if (live[slot] != NULL) {
            if (!ct_tagged(live[slot], sizes[slot], tags[slot])) w->ok = false;
            lc_heap_free(live[slot]);
        }
        sizes[slot] = cache_request(ct_pages[random % CT_SIZES]);
        tags[slot] = w->id << 32 | round;
        lc_result_ptr r = lc_heap_allocate(sizes[slot]);
        if (lc_ptr_is_err(r)) {
            live[slot] = NULL;
            w->ok = false;
            continue;
        }
        live[slot] = r.value;
        ct_tag(live[slot], sizes[slot], tags[slot]);
    }
    for (uint32_t slot = 0; slot < CT_LIVE; slot++) {
        if (live[slot] == NULL) continue;
        if (!ct_tagged(live[slot], sizes[slot], tags[slot])) w->ok = false;
        lc_heap_free(live[slot]);
    }
    return 0;
}

static void test_heap_large_cache_threads_at_once(void) {
    TEST_REQUIRE(cache_start());
    ct_work work[CT_THREADS];
    lc_thread threads[CT_THREADS];
    for (uint32_t i = 0; i < CT_THREADS; i++) {
        work[i] = (ct_work){ .id = i + 1, .ok = false };
        TEST_REQUIRE_OK(lc_thread_create(&threads[i], ct_worker, &work[i]));
    }
    for (uint32_t i = 0; i < CT_THREADS; i++) lc_thread_join(&threads[i]);
    for (uint32_t i = 0; i < CT_THREADS; i++) TEST_ASSERT(work[i].ok);
    TEST_ASSERT(cache_count() <= (uint64_t)CACHE_ENTRIES);
}

/* ===== lc_heap_collect and lc_heap_trim: giving memory back on demand =====
 *
 * lc_heap_collect gives back the calling thread's pages that hold no block
 * once the frees other threads made into them are applied, its empty head
 * pages too, and the pages of exited threads that waiting frees empty;
 * lc_heap_trim gives back the calling thread's reserve pages and the
 * large-block cache's mappings beyond the bytes it is told to keep. Each
 * returns the bytes it gave back. Each test starts by calling both, so
 * that what it counts after is what it made itself; and its process is its
 * own, so the cache holds only what it put there.
 */

/* Gives the thread a local, and gives back whatever the heap holds empty. */
static void give_back_start(void) {
    lc_heap_free(lc_heap_allocate(16).value);
    (void)lc_heap_collect();
    (void)lc_heap_trim(0);
}

/* 2000-byte requests take the 2048-byte class, 32 blocks a page. */
#define CO_SIZE   2000
#define CO_BLOCKS 32
#define CO_PAGES  8
#define CO_PAGE   ((size_t)65536)

static void *co_blocks[CO_PAGES * CO_BLOCKS];

/*
 * A thread that allocated pages of a class, and stopped allocating in it,
 * keeps them while other threads free their blocks: the frees wait on the
 * pages' lists, and on the thread's collect list for the pages that were
 * full, for an allocation of the class that does not come. lc_heap_collect
 * applies them, and gives back each page that is then empty, the head of
 * the class too; with half the blocks of each page freed, it gives back
 * none, and the next allocations of the class find the room in those pages.
 */
static void test_heap_collect_gives_back_pages_that_remote_frees_emptied(void) {
    give_back_start();
    TEST_REQUIRE(full_fill(co_blocks, CO_SIZE, CO_BLOCKS, CO_PAGES));
    int64_t in_use = full_in_use();
    uint64_t reclaimed = pages_reclaimed();

    /* Half of each page's blocks, from another thread: no page empties. */
    static void *half[CO_PAGES * CO_BLOCKS / 2];
    for (uint32_t i = 0; i < CO_PAGES * CO_BLOCKS / 2; i++) half[i] = co_blocks[2 * i];
    TEST_REQUIRE(full_free_from_a_thread(half, CO_PAGES * CO_BLOCKS / 2));
    TEST_ASSERT_EQ(lc_heap_collect(), (size_t)0);
    TEST_ASSERT_EQ(full_in_use(), in_use);
    for (uint32_t i = 0; i < CO_PAGES * CO_BLOCKS / 2; i++) {
        lc_result_ptr r = lc_heap_allocate(CO_SIZE);
        TEST_REQUIRE_PTR_OK(r);
        co_blocks[2 * i] = r.value;
        bool on_a_page_of_them = false;
        for (uint32_t p = 0; p < CO_PAGES; p++)
            if (same_page(r.value, co_blocks[p * CO_BLOCKS + 1])) on_a_page_of_them = true;
        TEST_ASSERT(on_a_page_of_them);
    }
    TEST_ASSERT_EQ(full_in_use(), in_use);

    /* Every block, from another thread: every page empties. */
    TEST_REQUIRE(full_free_from_a_thread(co_blocks, CO_PAGES * CO_BLOCKS));
#if LC_STATS
    TEST_ASSERT_EQ(pages_reclaimed(), reclaimed);
#else
    (void)reclaimed;
#endif
    size_t given = lc_heap_collect();
    _test_print_text("  lc_heap_collect gave back ");
    lc_print_unsigned(TEST_FD, given);
    _test_print_text(" bytes\n");
    TEST_ASSERT_EQ(given, CO_PAGES * CO_PAGE);
#if LC_STATS
    TEST_ASSERT_EQ(pages_reclaimed(), reclaimed + CO_PAGES);
#endif
    if (full_counted()) TEST_ASSERT_EQ(full_in_use(), in_use - CO_PAGES);
    TEST_ASSERT_EQ(lc_heap_collect(), (size_t)0);

    /* The class works as before. */
    TEST_REQUIRE(full_fill(co_blocks, CO_SIZE, CO_BLOCKS, CO_PAGES));
    for (uint32_t i = 0; i < CO_PAGES * CO_BLOCKS; i++) lc_heap_free(co_blocks[i]);
}

/* The empty head page of a class, which the heap keeps so that pairs of an
 * allocation and a free do not fault it in again, goes back at
 * lc_heap_collect, and the next allocation of the class takes a page
 * again. */
static void test_heap_collect_gives_back_an_empty_head_page(void) {
    give_back_start();
    lc_result_ptr r = lc_heap_allocate(CO_SIZE);
    TEST_REQUIRE_PTR_OK(r);
    uint64_t reclaimed = pages_reclaimed();
    lc_heap_free(r.value);
#if LC_STATS
    TEST_ASSERT_EQ(pages_reclaimed(), reclaimed);
#else
    (void)reclaimed;
#endif
    TEST_ASSERT_EQ(lc_heap_collect(), CO_PAGE);
#if LC_STATS
    TEST_ASSERT_EQ(pages_reclaimed(), reclaimed + 1);
#endif
    r = lc_heap_allocate(CO_SIZE);
    TEST_REQUIRE_PTR_OK(r);
    ((uint8_t *)r.value)[CO_SIZE - 1] = 1;
    lc_heap_free(r.value);
}

/*
 * lc_heap_trim gives back every reserve page of the calling thread, and
 * unmaps the oldest mappings of the large-block cache until it keeps at
 * most the bytes it is told to: with SIZE_MAX, the reserve alone; with the
 * newest mapping's bytes, all but that one; with 0, the rest. Four full
 * pages of a class freed in order leave two of them in the reserve (see
 * test_heap_reserve_keeps_two_displaced_heads).
 */
static void test_heap_trim_gives_back_the_reserve_and_the_cache(void) {
    give_back_start();
    TEST_REQUIRE(cache_start());
    TEST_REQUIRE(reserve_fill(4));
    reserve_free(4);
    uint8_t *nine = cache_block(9);
    uint8_t *seventeen = cache_block(17);
    uint8_t *thirty_three = cache_block(33);
    TEST_REQUIRE(nine != NULL && seventeen != NULL && thirty_three != NULL);
    lc_heap_free(nine);
    lc_heap_free(seventeen);
    lc_heap_free(thirty_three);
    TEST_REQUIRE_EQ(cache_count(), (uint64_t)3);

    uint64_t reclaimed = pages_reclaimed();
    TEST_ASSERT_EQ(lc_heap_trim(SIZE_MAX), RESERVE_PAGES * CO_PAGE);
#if LC_STATS
    TEST_ASSERT_EQ(pages_reclaimed(), reclaimed + RESERVE_PAGES);
#else
    (void)reclaimed;
#endif
    TEST_ASSERT_EQ(cache_count(), (uint64_t)3);
    TEST_ASSERT_EQ(lc_heap_trim(SIZE_MAX), (size_t)0);

    TEST_ASSERT_EQ(lc_heap_trim(33 * LC_PAGE_SIZE), (size_t)(9 + 17) * LC_PAGE_SIZE);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)1);
    uint8_t *again = cache_block(33);   /* the newest stayed */
    TEST_ASSERT(again == thirty_three);
    lc_heap_free(again);
    TEST_ASSERT_EQ(lc_heap_trim(0), (size_t)33 * LC_PAGE_SIZE);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)0);
    TEST_ASSERT_EQ(lc_heap_trim(0), (size_t)0);

    /* The class takes pages again, the reserve fills again. */
    TEST_REQUIRE(reserve_fill(4));
    reserve_free(4);
    TEST_ASSERT_EQ(lc_heap_trim(0), RESERVE_PAGES * CO_PAGE);
}

/* Calls both on a thread that has made no heap call, which has no heap
 * state of its own, and gives back the cache that main filled. */
static int32_t give_back_fresh_thread(void *arg) {
    size_t *given = arg;
    given[0] = lc_heap_collect();
    given[1] = lc_heap_trim(0);
    return 0;
}

static void test_heap_collect_and_trim_on_a_thread_with_no_heap_state(void) {
    give_back_start();
    TEST_REQUIRE(cache_start());
    uint8_t *block = cache_block(5);
    TEST_REQUIRE_NOT_NULL(block);
    lc_heap_free(block);
    size_t given[2] = { 1, 0 };
    lc_thread t;
    TEST_REQUIRE_OK(lc_thread_create(&t, give_back_fresh_thread, given));
    lc_thread_join(&t);
    TEST_ASSERT_EQ(given[0], (size_t)0);
    TEST_ASSERT_EQ(given[1], (size_t)5 * LC_PAGE_SIZE);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)0);
}

/*
 * In the child of a fork, both give back what the forking thread held, as
 * in the parent: the pages that another thread's frees emptied before the
 * fork, and the empty head of the reserve's class, to lc_heap_collect; the
 * reserve and the cache to lc_heap_trim. The child's exit status says
 * which step went wrong.
 */
static int32_t give_back_fork_child(void) {
    if (lc_heap_collect() != (CO_PAGES + 1) * CO_PAGE) return 1;
    if (lc_heap_trim(0) != RESERVE_PAGES * CO_PAGE + 9 * LC_PAGE_SIZE) return 2;
    if (cache_count() != 0) return 3;
    if (lc_heap_collect() != 0 || lc_heap_trim(0) != 0) return 4;
    if (!full_fill(co_blocks, CO_SIZE, CO_BLOCKS, CO_PAGES)) return 5;
    for (uint32_t i = 0; i < CO_PAGES * CO_BLOCKS; i++) lc_heap_free(co_blocks[i]);
    return 0;
}

static void test_heap_collect_and_trim_in_the_child_of_a_fork(void) {
    give_back_start();
    TEST_REQUIRE_EQ(cache_count(), (uint64_t)0);
    TEST_REQUIRE(reserve_fill(4));
    reserve_free(4);   /* two pages in the reserve, and the head empty */
    TEST_REQUIRE(full_fill(co_blocks, CO_SIZE, CO_BLOCKS, CO_PAGES));
    /* From here on no allocation takes a small page, which would apply the
     * frees that wait on the collect list first. */
    TEST_REQUIRE(full_free_from_a_thread(co_blocks, CO_PAGES * CO_BLOCKS));
    uint8_t *nine = cache_block(9);
    TEST_REQUIRE_NOT_NULL(nine);
    lc_heap_free(nine);
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) lc_kernel_exit(give_back_fork_child());
    int32_t status = fork_exit_status(pid);
    if (status != 0) {
        _test_print_text("  the child ended with wait status ");
        lc_print_signed(TEST_FD, status);
        _test_print_text(" (exit N: step N of give_back_fork_child went wrong)\n");
    }
    TEST_ASSERT_EQ(status, 0);
    /* The parent's heap is its own: it still holds all of it. */
    TEST_ASSERT_EQ(cache_count(), (uint64_t)1);
    TEST_ASSERT_EQ(lc_heap_collect(), (CO_PAGES + 1) * CO_PAGE);
    TEST_ASSERT_EQ(lc_heap_trim(0), RESERVE_PAGES * CO_PAGE + 9 * LC_PAGE_SIZE);
}

/*
 * The roadmap's case for both (item 3.8): 100 threads allocate 1 MiB each
 * in 64-byte blocks, and exit; main frees every block; then lc_heap_collect
 * and lc_heap_trim(0) bring VmRSS within 2 MiB of what it was before the
 * threads ran. As a program would, each thread keeps the addresses of its
 * blocks in an array of its own from the heap, 128 KiB, which is a large
 * block, and main frees the arrays too; and main hands each thread work to
 * do first, 512 blocks of 64 bytes that main allocated, which the thread
 * frees. What is left after main's frees is then what the two calls are
 * for: main's pages of those work blocks, which the threads' frees emptied
 * and which main, making no more allocations of 64 bytes, would keep
 * resident, about 4 MiB, for lc_heap_collect; and the arrays in the
 * large-block cache, 16 of them, about 2 MiB, for lc_heap_trim. The pages
 * of the exited threads go back as main frees their last blocks, with no
 * call. Each line says the VmRSS after a step. The 100 threads run at once.
 */
#define DW_THREADS  100
#define DW_SIZE     64
#define DW_BLOCKS   ((1u << 20) / DW_SIZE)   /* 1 MiB a thread */
#define DW_WORK     512                      /* work blocks a thread frees */
#define DW_SLACK_KB 2048

typedef struct {
    uint64_t  id;
    void     *work;     /* main's blocks for it to free, linked through their first word */
    void    **blocks;   /* its blocks, in an array of its own from the heap */
    bool      ok;
} dw_thread;

static dw_thread dw_threads[DW_THREADS];
static lc_thread dw_handles[DW_THREADS];

static int32_t dw_producer(void *arg) {
    dw_thread *w = arg;
    for (void *block = w->work; block != NULL; ) {
        void *next = *(void **)block;
        lc_heap_free(block);
        block = next;
    }
    lc_result_ptr array = lc_heap_allocate(DW_BLOCKS * sizeof(void *));
    if (lc_ptr_is_err(array)) return 0;
    w->blocks = array.value;
    for (uint32_t i = 0; i < DW_BLOCKS; i++) {
        lc_result_ptr r = lc_heap_allocate(DW_SIZE);
        if (lc_ptr_is_err(r)) return 0;
        *(uint64_t *)r.value = w->id << 32 | i;
        w->blocks[i] = r.value;
    }
    w->ok = true;
    return 0;
}

/* VmRSS, and whether it is the program's alone: not under qemu-user, whose
 * own memory VmRSS counts, and which VmSize tells, as it is then more than
 * 64 MiB above the mappings of /proc/self/maps (as tests/heap_policy.h
 * tells). */
static char dw_proc[64 * 1024];

static int64_t dw_read(const char *path) {
    lc_sysret fd = lc_kernel_open_file(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return -1;
    lc_sysret n = lc_kernel_read_all((int32_t)fd, dw_proc, sizeof(dw_proc) - 1);
    lc_kernel_close_file((int32_t)fd);
    if (n < 0 || (size_t)n >= sizeof(dw_proc) - 1) return -1;
    dw_proc[n] = '\0';
    return n;
}

static int64_t dw_field(const char *name) {
    size_t length = lc_string_length(name);
    for (const char *line = dw_proc; *line != '\0'; ) {
        if (lc_bytes_compare(line, name, length) == 0 && line[length] == ':') {
            const char *c = line + length + 1;
            while (*c == ' ' || *c == '\t') c++;
            if (*c < '0' || *c > '9') return -1;
            int64_t value = 0;
            for (; *c >= '0' && *c <= '9'; c++) value = value * 10 + (*c - '0');
            return value;
        }
        while (*line != '\0' && *line != '\n') line++;
        if (*line == '\n') line++;
    }
    return -1;
}

static uint64_t dw_hex(const char **text) {
    uint64_t value = 0;
    for (const char *c = *text; ; c++) {
        int digit = *c >= '0' && *c <= '9' ? *c - '0' : *c >= 'a' && *c <= 'f' ? *c - 'a' + 10 : -1;
        if (digit < 0) {
            *text = c;
            return value;
        }
        value = value * 16 + (uint64_t)digit;
    }
}

/* VmRSS in kB, or -1 when it cannot be read or is not the program's. */
static int64_t dw_rss_kb(void) {
    if (dw_read("/proc/self/status") < 0) return -1;
    int64_t rss = dw_field("VmRSS"), size = dw_field("VmSize");
    if (rss < 0 || size < 0 || dw_read("/proc/self/maps") < 0) return -1;
    uint64_t mapped = 0;
    for (const char *line = dw_proc; *line != '\0'; ) {
        const char *c = line;
        uint64_t start = dw_hex(&c);
        if (*c == '-') {
            c++;
            uint64_t end = dw_hex(&c);
            if (end > start) mapped += end - start;
        }
        while (*line != '\0' && *line != '\n') line++;
        if (*line == '\n') line++;
    }
    return size <= (int64_t)(mapped / 1024) + 64 * 1024 ? rss : -1;
}

static void dw_line(const char *when, int64_t kb, int64_t baseline) {
    _test_print_text("  VmRSS ");
    _test_print_text(when);
    _test_print_text(": ");
    lc_print_signed(TEST_FD, kb);
    _test_print_text(" kB, ");
    lc_print_signed(TEST_FD, kb - baseline);
    _test_print_text(" kB above the start\n");
}

static void dw_given(const char *call, size_t bytes) {
    _test_print_text("  ");
    _test_print_text(call);
    _test_print_text(" gave back ");
    lc_print_unsigned(TEST_FD, bytes);
    _test_print_text(" bytes\n");
}

static void test_heap_collect_and_trim_after_exited_threads(void) {
#ifdef LC_FAULTINJECT
    /* This test measures, and its races are other tests': collect and trim
     * beside threads that allocate and free are the last test's, exits
     * beside frees into the exiting threads' pages test_thread's. With
     * LC_CHAOS set, the chaos points of its 51200 remote frees and its
     * threads' locks made its threads take 9 s on 4 CPUs, and those of
     * main's 1.6 million frees into the exited threads' pages, each under
     * the heap's lock, 36 s more, so it turns them off. */
    lc_chaos_seed(0);
#endif
    give_back_start();
    {
        exit_work warm = { .size = DW_SIZE, .count = 1, .free_them = true };
        TEST_REQUIRE(run_exit_worker(&warm));   /* what a first thread sets up */
    }
    lc_bytes_fill(dw_threads, 0, sizeof(dw_threads));   /* resident at the start too */
    lc_bytes_fill(dw_handles, 0, sizeof(dw_handles));
    int64_t start = dw_rss_kb();
    if (start < 0) TEST_SKIP("VmRSS is not this program's alone: VmSize is more than 64 MiB above"
                             " the mappings of /proc/self/maps, as under qemu-user");
    dw_line("at the start", start, start);

    for (uint32_t t = 0; t < DW_THREADS; t++) {
        dw_threads[t].id = t + 1;
        for (uint32_t i = 0; i < DW_WORK; i++) {
            lc_result_ptr r = lc_heap_allocate(DW_SIZE);
            TEST_REQUIRE_PTR_OK(r);
            *(void **)r.value = dw_threads[t].work;
            dw_threads[t].work = r.value;
        }
    }
    uint32_t started = 0;
    for (uint32_t t = 0; t < DW_THREADS; t++) {
        lc_result r = lc_thread_create(&dw_handles[t], dw_producer, &dw_threads[t]);
        TEST_ASSERT_OK(r);
        if (lc_is_err(r)) break;
        started++;
    }
    for (uint32_t t = 0; t < started; t++) lc_thread_join(&dw_handles[t]);
    TEST_REQUIRE_EQ(started, (uint32_t)DW_THREADS);
    dw_line("once the threads had exited", dw_rss_kb(), start);

    uint32_t wrong = 0;
    for (uint32_t t = 0; t < DW_THREADS; t++) {
        dw_thread *w = &dw_threads[t];
        TEST_REQUIRE(w->ok);
        for (uint32_t i = 0; i < DW_BLOCKS; i++) {
            if (*(uint64_t *)w->blocks[i] != (w->id << 32 | i)) wrong++;
            lc_heap_free(w->blocks[i]);
        }
        lc_heap_free(w->blocks);
    }
    TEST_ASSERT_EQ(wrong, (uint32_t)0);
    int64_t freed = dw_rss_kb();
    dw_line("once main had freed every block", freed, start);

    size_t collected = lc_heap_collect();
    int64_t after_collect = dw_rss_kb();
    dw_given("lc_heap_collect", collected);
    dw_line("after lc_heap_collect", after_collect, start);
    size_t trimmed = lc_heap_trim(0);
    int64_t after_trim = dw_rss_kb();
    dw_given("lc_heap_trim(0)", trimmed);
    dw_line("after lc_heap_trim(0)", after_trim, start);

    /* main's pages of the work blocks, 819 blocks of 80 bytes a page; the
     * arrays the cache keeps, the newest 16, of 33 pages of 4 KiB each. */
    size_t work_pages = (DW_THREADS * DW_WORK + 818) / 819;
    TEST_ASSERT(collected >= work_pages * CO_PAGE);
    TEST_ASSERT(trimmed >= 16 * 33 * (size_t)LC_PAGE_SIZE);
    TEST_ASSERT(after_trim >= 0 && after_trim - start <= DW_SLACK_KB);
}

/*
 * Both are safe while other threads allocate and free: 4 threads allocate
 * blocks of small and large classes, tag both ends of each, and swap them
 * into slots that every thread shares, freeing what they swap out, which
 * another thread may have allocated, once they have checked its tags; each
 * calls lc_heap_collect and lc_heap_trim now and then too. A fifth thread
 * calls both in a loop, from before its first allocation, and puts blocks
 * of its own in the slots, for the others to free into its pages. A block
 * given to two threads, or a page or mapping given back while a block of
 * it was in use, would fail a tag or kill the test; in a build with
 * LC_HEAP_DEBUG, a madvise or munmap made with a heap lock held stops it.
 * Then main frees what the slots hold, and both calls on main give back
 * every page the threads used and the whole cache: the debug heap's count
 * of pages in use is what it was at the start.
 *
 * A worker does 20000 rounds, which take a tenth of a second natively, or
 * as many as it does in 2.5 s: in the faultinject build with LC_CHAOS set,
 * whose chaos points spin with the heap's locks held, 20000 took 5.5 s on
 * 4 CPUs and more than 10 s on 2.
 */
#define GB_WORKERS 4
#define GB_SLOTS   256
#define GB_ROUNDS  20000
#define GB_BUDGET_MS 2500
#define GB_LIMIT_MS 8000

static const size_t gb_sizes[] = { 16, 48, 100, 250, 700, 1500, 3000, 4000,
                                   5000, 20000, 70000, (size_t)1 << 20 };
#define GB_SIZE_COUNT (sizeof(gb_sizes) / sizeof(gb_sizes[0]))

static _Atomic(uint8_t *) gb_slots[GB_SLOTS];
static _Atomic(int32_t) gb_workers_done;
static _Atomic(uint64_t) gb_bad, gb_calls, gb_rounds;

/* A block's size is in its first word and its tag in its second and last. */
static uint8_t *gb_make(size_t size, uint64_t tag) {
    lc_result_ptr r = lc_heap_allocate(size);
    if (lc_ptr_is_err(r)) return NULL;
    uint8_t *p = r.value;
    lc_bytes_copy(p, &size, sizeof(size));
    lc_bytes_copy(p + 8, &tag, sizeof(tag));
    lc_bytes_copy(p + size - sizeof(tag), &tag, sizeof(tag));
    return p;
}

static void gb_check_and_free(uint8_t *p) {
    if (p == NULL) return;
    size_t size;
    uint64_t head, tail;
    lc_bytes_copy(&size, p, sizeof(size));
    bool sized = false;
    for (size_t i = 0; i < GB_SIZE_COUNT; i++) if (gb_sizes[i] == size) sized = true;
    if (!sized) {
        atomic_fetch_add(&gb_bad, 1);
        return;
    }
    lc_bytes_copy(&head, p + 8, sizeof(head));
    lc_bytes_copy(&tail, p + size - sizeof(tail), sizeof(tail));
    if (head != tail) atomic_fetch_add(&gb_bad, 1);
    lc_heap_free(p);
}

static uint64_t gb_next(uint64_t *state) {
    *state ^= *state << 13;
    *state ^= *state >> 7;
    *state ^= *state << 17;
    return *state;
}

static int32_t gb_worker(void *arg) {
    uint64_t id = (uint64_t)(uintptr_t)arg;
    uint64_t state = UINT64_C(0x9E3779B97F4A7C15) * id;
    int64_t start = lc_time_start_timer();
    uint32_t round = 0;
    for (; round < GB_ROUNDS; round++) {
        if (round % 64 == 0 && lc_time_elapsed_milliseconds(start) > GB_BUDGET_MS) break;
        uint64_t random = gb_next(&state);
        size_t size = gb_sizes[random % GB_SIZE_COUNT];
        uint8_t *p = gb_make(size, id << 32 | round);
        if (p == NULL) atomic_fetch_add(&gb_bad, 1);
        gb_check_and_free(atomic_exchange(&gb_slots[(random >> 8) % GB_SLOTS], p));
        if (round % 512 == 0) (void)lc_heap_collect();
        if (round % 1024 == 0) (void)lc_heap_trim((random >> 20) % 2 ? 0 : (size_t)8 << 20);
    }
    atomic_fetch_add(&gb_rounds, round);
    atomic_fetch_add(&gb_workers_done, 1);
    return 0;
}

static int32_t gb_giver(void *arg) {
    (void)arg;
    uint64_t state = 77;
    int64_t start = lc_time_start_timer();
    while (atomic_load(&gb_workers_done) < GB_WORKERS) {
        (void)lc_heap_collect();
        (void)lc_heap_trim(gb_next(&state) % 2 ? 0 : (size_t)1 << 20);
        atomic_fetch_add(&gb_calls, 1);
        for (int i = 0; i < 4; i++) {
            uint64_t random = gb_next(&state);
            uint8_t *p = gb_make(gb_sizes[random % 8], UINT64_C(0xFF) << 32 | (random & 0xFFFF));
            if (p == NULL) atomic_fetch_add(&gb_bad, 1);
            gb_check_and_free(atomic_exchange(&gb_slots[(random >> 8) % GB_SLOTS], p));
        }
        if (lc_time_elapsed_milliseconds(start) > GB_LIMIT_MS) {
            atomic_fetch_add(&gb_bad, 1000000);
            break;
        }
    }
    return 0;
}

static void test_heap_collect_and_trim_while_threads_allocate_and_free(void) {
    give_back_start();
    int64_t in_use = full_in_use();
    lc_thread workers[GB_WORKERS], giver;
    TEST_REQUIRE_OK(lc_thread_create(&giver, gb_giver, NULL));
    for (uint32_t i = 0; i < GB_WORKERS; i++)
        TEST_REQUIRE_OK(lc_thread_create(&workers[i], gb_worker, (void *)(uintptr_t)(i + 1)));
    for (uint32_t i = 0; i < GB_WORKERS; i++) lc_thread_join(&workers[i]);
    lc_thread_join(&giver);
    for (uint32_t i = 0; i < GB_SLOTS; i++) gb_check_and_free(atomic_exchange(&gb_slots[i], NULL));
    (void)lc_heap_collect();
    (void)lc_heap_trim(0);
    _test_print_text("  the workers did ");
    lc_print_unsigned(TEST_FD, atomic_load(&gb_rounds));
    _test_print_text(" rounds, and the fifth thread called both ");
    lc_print_unsigned(TEST_FD, atomic_load(&gb_calls));
    _test_print_text(" times\n");
    TEST_ASSERT_EQ(atomic_load(&gb_bad), (uint64_t)0);
    TEST_ASSERT(atomic_load(&gb_calls) > 0);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)0);
    TEST_ASSERT_EQ(full_in_use(), in_use);
}

/* ===== A large block shrunk in place gives back the tail of its mapping =====
 *
 * A large block shrunk in place to a size that is still large keeps the
 * pages of the kernel's that the size needs, and gives back the rest of
 * its mapping, its tail, when that is at least 64 KiB or a quarter of the
 * mapping; its prefix then counts the pages it kept. A shrink that would
 * give back less keeps the whole mapping (HEAP-large-shrink). The tests
 * tell what a block's prefix counts by the block's free into the
 * large-block cache, which they start empty, and lc_heap_trim(0), which
 * unmaps the cache's mappings and gives their bytes as their entries,
 * made from the prefix, count them: in LC_PAGE_SIZE pages. shrink_kept
 * says what the rule keeps, with whatever page size the kernel has.
 */
#define SHRINK_MIN   ((size_t)64 << 10)   /* src/heap.c's LARGE_SHRINK_MIN */
#define SHRINK_SHARE 4                    /* and its LARGE_SHRINK_SHARE */
#define SHRINK_KIB   ((size_t)1 << 10)
#define SHRINK_MIB   ((size_t)1 << 20)

static size_t shrink_round(size_t bytes, size_t to) {
    return (bytes + to - 1) / to * to;
}

/* The bytes that the prefix of a block of `size` bytes in a fresh
 * mapping counts. */
static size_t shrink_mapped(size_t size) {
    return shrink_round(size + CACHE_PREFIX, LC_PAGE_SIZE);
}

/* The bytes that the prefix of a block counts once the block, whose prefix
 * counted `mapped`, is shrunk in place to `size`: the kernel's pages that
 * the size needs, when the rest of the mapping, as the kernel mapped it, is
 * at least SHRINK_MIN or a quarter of it; else `mapped`. */
static size_t shrink_kept(size_t mapped, size_t size) {
    size_t page = lc_runtime_page_size();
    size_t whole = shrink_round(mapped, page);
    size_t keep = shrink_round(size + CACHE_PREFIX, page);
    if (keep >= whole) return mapped;
    size_t tail = whole - keep;
    return tail >= SHRINK_MIN || tail >= whole / SHRINK_SHARE ? keep : mapped;
}

/* Writes a byte of `seed`'s pattern every 997 bytes of the `size` at p,
 * and its last, or tells whether the first `size` bytes hold them. */
static void shrink_fill(uint8_t *p, size_t size, uint8_t seed) {
    for (size_t i = 0; i < size; i += 997) p[i] = (uint8_t)(seed + i / 997);
    p[size - 1] = (uint8_t)~seed;
}

static bool shrink_filled(const uint8_t *p, size_t size, uint8_t seed) {
    for (size_t i = 0; i < size; i += 997)
        if (p[i] != (uint8_t)(seed + i / 997)) return false;
    return true;
}

/* A block of `size` bytes, filled with seed's pattern. */
static uint8_t *shrink_block(size_t size, uint8_t seed) {
    lc_result_ptr r = lc_heap_allocate(size);
    if (lc_ptr_is_err(r)) return NULL;
    shrink_fill(r.value, size, seed);
    return r.value;
}

/* 1 MiB shrunk to 100 KiB stays where it was, with its first 100 KiB, and
 * keeps 104 KiB of its 1028 KiB mapping, with 4 KiB pages: its free gives
 * the cache that much. */
static void test_heap_large_shrink_gives_back_the_tail(void) {
    give_back_start();
    TEST_REQUIRE_EQ(cache_count(), (uint64_t)0);
    size_t from = SHRINK_MIB, to = 100 * SHRINK_KIB;
    size_t kept = shrink_kept(shrink_mapped(from), to);
    TEST_ASSERT(kept < shrink_mapped(from));
    uint8_t *p = shrink_block(from, 1);
    TEST_REQUIRE_NOT_NULL(p);
    lc_result_ptr r = lc_heap_reallocate(p, to);
    TEST_REQUIRE_PTR_OK(r);
    TEST_ASSERT(r.value == p);
    TEST_ASSERT(shrink_filled(p, to, 1));
    p[to - 1] = 0x5A;
    TEST_ASSERT_EQ(cache_count(), (uint64_t)0);
    lc_heap_free(p);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)1);
    size_t given = lc_heap_trim(0);
    _test_print_text("  1 MiB shrunk to 100 KiB: its free gave the cache ");
    lc_print_unsigned(TEST_FD, given);
    _test_print_text(" bytes of its mapping\n");
    TEST_ASSERT_EQ(given, kept);
}

/* A shrunk block grows in place within the pages it kept, and past them
 * moves, as its mapping no longer has the tail: a reallocation does not
 * map the tail again where it was. The move keeps the block's bytes, and
 * frees the shrunk mapping into the cache, which a request of its pages
 * then takes. */
static void test_heap_large_shrunk_block_grows_in_place_only_within_its_pages(void) {
    give_back_start();
    TEST_REQUIRE_EQ(cache_count(), (uint64_t)0);
    size_t from = SHRINK_MIB, to = 100 * SHRINK_KIB;
    size_t kept = shrink_kept(shrink_mapped(from), to);
    TEST_REQUIRE(kept < shrink_mapped(from));
    uint8_t *p = shrink_block(from, 2);
    TEST_REQUIRE_NOT_NULL(p);
    lc_result_ptr r = lc_heap_reallocate(p, to);
    TEST_REQUIRE_PTR_OK(r);
    TEST_REQUIRE(r.value == p);

    r = lc_heap_reallocate(p, kept - CACHE_PREFIX);   /* all the pages it kept */
    TEST_REQUIRE_PTR_OK(r);
    TEST_ASSERT(r.value == p);
    p[kept - CACHE_PREFIX - 1] = 0xA5;

    r = lc_heap_reallocate(p, from);
    TEST_REQUIRE_PTR_OK(r);
    uint8_t *q = r.value;
    TEST_ASSERT(q != p);
    TEST_ASSERT(shrink_filled(q, to, 2));
    TEST_ASSERT_EQ(q[kept - CACHE_PREFIX - 1], (uint8_t)0xA5);
    shrink_fill(q, from, 3);   /* all of it is there */
    TEST_ASSERT_EQ(cache_count(), (uint64_t)1);
    uint8_t *again = cache_block(kept / LC_PAGE_SIZE);
    TEST_ASSERT(again == p);
    if (again != NULL) shrink_fill(again, cache_request(kept / LC_PAGE_SIZE), 4);
    lc_heap_free(again);
    lc_heap_free(q);
}

/* The free of a shrunk block puts its mapping in the cache with the pages
 * it kept: a request that the whole mapping would have held, and the
 * shrunk one cannot, maps its own, and one that the shrunk mapping holds
 * takes it, and can use all of it. */
static void test_heap_large_shrunk_block_goes_to_the_cache_by_its_pages(void) {
    give_back_start();
    TEST_REQUIRE_EQ(cache_count(), (uint64_t)0);
    size_t from = SHRINK_MIB, to = 600 * SHRINK_KIB;
    size_t kept = shrink_kept(shrink_mapped(from), to);
    TEST_REQUIRE(kept < shrink_mapped(from));
    uint8_t *p = shrink_block(from, 5);
    TEST_REQUIRE_NOT_NULL(p);
    lc_result_ptr r = lc_heap_reallocate(p, to);
    TEST_REQUIRE_PTR_OK(r);
    TEST_REQUIRE(r.value == p);
    lc_heap_free(p);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)1);

    uint8_t *whole = shrink_block(from, 6);
    TEST_REQUIRE_NOT_NULL(whole);
    TEST_ASSERT(whole != p);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)1);

    uint8_t *taken = shrink_block(cache_request(kept / LC_PAGE_SIZE), 7);
    TEST_ASSERT(taken == p);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)0);
    lc_heap_free(taken);
    lc_heap_free(whole);
}

/* The cache counts a shrunk mapping's bytes as its pages now make them:
 * lc_heap_trim keeps it and a mapping of 9 pages within their bytes, and
 * evicts it, the older, to keep the 9 pages alone. */
static void test_heap_trim_counts_a_shrunk_mapping_by_its_pages(void) {
    give_back_start();
    TEST_REQUIRE_EQ(cache_count(), (uint64_t)0);
    size_t from = SHRINK_MIB, to = 100 * SHRINK_KIB;
    size_t kept = shrink_kept(shrink_mapped(from), to);
    TEST_REQUIRE(kept < shrink_mapped(from));
    uint8_t *p = shrink_block(from, 8);
    uint8_t *nine = cache_block(9);
    TEST_REQUIRE(p != NULL && nine != NULL);
    lc_result_ptr r = lc_heap_reallocate(p, to);
    TEST_REQUIRE_PTR_OK(r);
    TEST_REQUIRE(r.value == p);
    lc_heap_free(p);
    lc_heap_free(nine);
    TEST_REQUIRE_EQ(cache_count(), (uint64_t)2);

    TEST_ASSERT_EQ(lc_heap_trim(kept + 9 * LC_PAGE_SIZE), (size_t)0);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)2);
    TEST_ASSERT_EQ(lc_heap_trim(9 * LC_PAGE_SIZE), kept);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)1);
    TEST_ASSERT_EQ(lc_heap_trim(0), (size_t)9 * LC_PAGE_SIZE);
}

/*
 * The bound: a shrink gives back the tail when it is at least 64 KiB, or
 * at least a quarter of the mapping, and otherwise keeps the whole
 * mapping, as the prefix's count, which the cache and lc_heap_trim give,
 * tells. Each case says whether its shrink gives back the tail with 4 KiB
 * pages, which x86_64 has; a kernel of 16 or 64 KiB pages rounds the
 * mapping and the pages kept to its own, and shrink_kept says what then.
 */
static const struct {
    size_t from, to;
    bool   gives_back;   /* with 4 KiB pages */
} shrink_cases[] = {
    { SHRINK_MIB, SHRINK_MIB - 60 * SHRINK_KIB, false },   /* a tail of 60 KiB of 1028 */
    { SHRINK_MIB, SHRINK_MIB - 64 * SHRINK_KIB, true },    /* 64 KiB */
    { SHRINK_MIB, SHRINK_MIB - 100, false },               /* none: the same pages */
    { 100000, 80000, false },                              /* 20 KiB of 100: under a quarter */
    { 100000, 70000, true },                               /* 28 KiB of 100 */
    { 20000, 16000, false },                               /* 4 KiB of 20 */
    { 20000, 12000, true },                                /* 8 KiB of 20 */
    { 20000, 4081, true },                                 /* the least large size: 12 KiB of 20 */
};

static void test_heap_large_shrink_gives_back_a_tail_of_64_kib_or_a_quarter(void) {
    give_back_start();
    TEST_REQUIRE_EQ(cache_count(), (uint64_t)0);
    bool four_kib = lc_runtime_page_size() == 4096;
    for (size_t i = 0; i < sizeof shrink_cases / sizeof shrink_cases[0]; i++) {
        size_t from = shrink_cases[i].from, to = shrink_cases[i].to;
        size_t mapped = shrink_mapped(from);
        uint8_t *p = shrink_block(from, (uint8_t)i);
        TEST_REQUIRE_NOT_NULL(p);
        lc_result_ptr r = lc_heap_reallocate(p, to);
        TEST_REQUIRE_PTR_OK(r);
        TEST_ASSERT(r.value == p);
        TEST_ASSERT(shrink_filled(p, to, (uint8_t)i));
        lc_heap_free(p);
        size_t given = lc_heap_trim(0);
        if (given != shrink_kept(mapped, to) ||
            (four_kib && (given < mapped) != shrink_cases[i].gives_back)) {
            _test_print_text("  ");
            lc_print_unsigned(TEST_FD, from);
            _test_print_text(" B shrunk to ");
            lc_print_unsigned(TEST_FD, to);
            _test_print_text(": the mapping counts ");
            lc_print_unsigned(TEST_FD, given);
            _test_print_text(" bytes of ");
            lc_print_unsigned(TEST_FD, mapped);
            lc_print_newline(TEST_FD);
        }
        TEST_ASSERT_EQ(given, shrink_kept(mapped, to));
        if (four_kib) TEST_ASSERT_EQ(given < mapped, shrink_cases[i].gives_back);
    }
}

/* In the child of a fork, a shrink gives back the tail of the child's copy
 * of the mapping, and the parent's block is whole: it has all its bytes,
 * and shrinks as it would have. The child's exit status says which step
 * went wrong. */
static int32_t shrink_fork_child(uint8_t *p, size_t from, size_t to) {
    if (!shrink_filled(p, from, 9)) return 1;
    lc_result_ptr r = lc_heap_reallocate(p, to);
    if (lc_ptr_is_err(r) || r.value != p) return 2;
    if (!shrink_filled(p, to, 9)) return 3;
    lc_heap_free(p);
    if (lc_heap_trim(0) != shrink_kept(shrink_mapped(from), to)) return 4;
    return 0;
}

static void test_heap_large_shrink_in_the_child_of_a_fork(void) {
    give_back_start();
    TEST_REQUIRE_EQ(cache_count(), (uint64_t)0);
    size_t from = SHRINK_MIB, to = 100 * SHRINK_KIB;
    uint8_t *p = shrink_block(from, 9);
    TEST_REQUIRE_NOT_NULL(p);
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) lc_kernel_exit(shrink_fork_child(p, from, to));
    int32_t status = fork_exit_status(pid);
    if (status != 0) {
        _test_print_text("  the child ended with wait status ");
        lc_print_signed(TEST_FD, status);
        _test_print_text(" (exit N: step N of shrink_fork_child went wrong)\n");
    }
    TEST_ASSERT_EQ(status, 0);

    TEST_ASSERT(shrink_filled(p, from, 9));
    TEST_ASSERT_EQ(p[from - 1], (uint8_t)~9);
    TEST_ASSERT_EQ(cache_count(), (uint64_t)0);
    lc_result_ptr r = lc_heap_reallocate(p, to);
    TEST_REQUIRE_PTR_OK(r);
    TEST_ASSERT(r.value == p);
    lc_heap_free(p);
    TEST_ASSERT_EQ(lc_heap_trim(0), shrink_kept(shrink_mapped(from), to));
}

/*
 * Threads that shrink and grow large blocks at once, as they allocate and
 * free them, never lose a byte of a block, and never get a mapping, or a
 * part of one, that another holds or that a shrink gave back: each keeps
 * a few blocks live, with a tag of its own at both ends, and checks the
 * tags before each step; a shrink keeps the head's, a growth both. A
 * mapping whose tail went back but which the cache or a free counted
 * whole would be handed out with pages missing, and kill the test. At the
 * end the cache keeps its bounds, and, with LC_STATS, the active bytes are
 * what they were, as each step counts what it adds and takes away.
 *
 * A worker does SH_ROUNDS rounds, or as many as it does in SH_BUDGET_MS:
 * in the faultinject build with LC_CHAOS set, the chaos points of the
 * cache's lock spin with it held, as for the workers of the test above.
 */
#define SH_THREADS   4
#define SH_LIVE      4
#define SH_ROUNDS    4000
#define SH_BUDGET_MS 2500
#define SH_TOP       ((size_t)2 << 20)

static const size_t sh_sizes[] = { 4081, 5000, 9000, 20000, 70000, 100000, 300000, SHRINK_MIB, SH_TOP };
#define SH_SIZES (sizeof(sh_sizes) / sizeof(sh_sizes[0]))

typedef struct {
    uint64_t id;
    bool     ok;
    uint32_t shrinks, growths, rounds;
} sh_work;

static int32_t sh_worker(void *arg) {
    sh_work *w = arg;
    lc_heap_free(lc_heap_allocate(16).value);   /* a local, for the debug heap's check */
    uint8_t *live[SH_LIVE] = { 0 };
    size_t sizes[SH_LIVE] = { 0 };
    uint64_t tags[SH_LIVE] = { 0 };
    uint64_t random = UINT64_C(0x9E3779B97F4A7C15) * (w->id + 7);
    int64_t start = lc_time_start_timer();
    w->ok = true;
    uint32_t round = 0;
    for (; round < SH_ROUNDS; round++) {
        if (round % 64 == 0 && lc_time_elapsed_milliseconds(start) > SH_BUDGET_MS) break;
        random ^= random << 13;
        random ^= random >> 7;
        random ^= random << 17;
        uint32_t slot = round % SH_LIVE;
        uint64_t tag = w->id << 32 | round;
        uint8_t *p = live[slot];
        size_t size = sizes[slot];
        if (p != NULL && !ct_tagged(p, size, tags[slot])) w->ok = false;
        uint32_t step = (uint32_t)(random >> 32) % 3;
        if (p != NULL && step == 0 && size > 4081) {
            /* A shrink to a size still large, at least a byte smaller. */
            size_t to = 4081 + (size_t)(random % (size - 4081));
            lc_result_ptr r = lc_heap_reallocate(p, to);
            if (lc_ptr_is_err(r)) {
                w->ok = false;
                continue;
            }
            uint64_t head;
            lc_bytes_copy(&head, r.value, sizeof(head));
            if (head != tags[slot]) w->ok = false;
            live[slot] = r.value;
            sizes[slot] = to;
            w->shrinks++;
        } else if (p != NULL && step == 1 && size < SH_TOP) {
            /* A growth, at most to twice the size, in place or moved. */
            size_t to = size + 1 + (size_t)(random % size);
            if (to > SH_TOP) to = SH_TOP;
            lc_result_ptr r = lc_heap_reallocate(p, to);
            if (lc_ptr_is_err(r)) {
                w->ok = false;
                continue;
            }
            if (!ct_tagged(r.value, size, tags[slot])) w->ok = false;
            live[slot] = r.value;
            sizes[slot] = to;
            w->growths++;
        } else {
            lc_heap_free(p);
            sizes[slot] = sh_sizes[random % SH_SIZES];
            lc_result_ptr r = lc_heap_allocate(sizes[slot]);
            live[slot] = lc_ptr_is_ok(r) ? r.value : NULL;
            if (live[slot] == NULL) {
                w->ok = false;
                continue;
            }
        }
        tags[slot] = tag;
        ct_tag(live[slot], sizes[slot], tag);
    }
    w->rounds = round;
    for (uint32_t slot = 0; slot < SH_LIVE; slot++) {
        if (live[slot] == NULL) continue;
        if (!ct_tagged(live[slot], sizes[slot], tags[slot])) w->ok = false;
        lc_heap_free(live[slot]);
    }
    return 0;
}

static void test_heap_large_shrink_threads_at_once(void) {
    give_back_start();
    TEST_REQUIRE_EQ(cache_count(), (uint64_t)0);
#if LC_STATS
    lc_heap_stats before;
    lc_heap_get_stats(&before);
#endif
    sh_work work[SH_THREADS];
    lc_thread threads[SH_THREADS];
    for (uint32_t i = 0; i < SH_THREADS; i++) {
        work[i] = (sh_work){ .id = i + 1, .ok = false };
        TEST_REQUIRE_OK(lc_thread_create(&threads[i], sh_worker, &work[i]));
    }
    uint32_t rounds = 0, shrinks = 0, growths = 0;
    for (uint32_t i = 0; i < SH_THREADS; i++) {
        lc_thread_join(&threads[i]);
        rounds += work[i].rounds;
        shrinks += work[i].shrinks;
        growths += work[i].growths;
    }
    _test_print_text("  ");
    lc_print_unsigned(TEST_FD, rounds);
    _test_print_text(" rounds: ");
    lc_print_unsigned(TEST_FD, shrinks);
    _test_print_text(" shrinks, ");
    lc_print_unsigned(TEST_FD, growths);
    _test_print_text(" growths\n");
    for (uint32_t i = 0; i < SH_THREADS; i++) TEST_ASSERT(work[i].ok);
    TEST_ASSERT(shrinks > 0 && growths > 0);
    TEST_ASSERT(cache_count() <= (uint64_t)CACHE_ENTRIES);
    TEST_ASSERT(lc_heap_trim(0) <= CACHE_BYTES_MAX);
#if LC_STATS
    lc_heap_stats after;
    lc_heap_get_stats(&after);
    TEST_ASSERT_EQ(after.active_bytes, before.active_bytes);
    TEST_ASSERT_EQ(after.active_allocations, before.active_allocations);
    TEST_ASSERT(after.peak_active_bytes >= after.active_bytes);
#endif
}

/* The statistics of a resize in place: a growth counts its bytes as
 * allocated and raises the peak with them, as an allocation does
 * (HEAP-stats-peak); a shrink counts its bytes as freed, a large one's
 * too, whose tail goes back, and leaves the peak where it was. */
static void test_heap_stats_of_a_resize_in_place(void) {
    give_back_start();
    lc_heap_reset_stats();
#if LC_STATS
    lc_heap_stats s0, s;
    lc_heap_get_stats(&s0);
    TEST_ASSERT_EQ(s0.peak_active_bytes, s0.active_bytes);
#endif
    uint8_t *a = lc_heap_allocate(17).value;
    TEST_REQUIRE_NOT_NULL(a);
    lc_result_ptr r = lc_heap_reallocate(a, 32);   /* in its 48-byte block */
    TEST_REQUIRE_PTR_OK(r);
    TEST_REQUIRE(r.value == a);
#if LC_STATS
    lc_heap_get_stats(&s);
    TEST_ASSERT_EQ(s.active_bytes, s0.active_bytes + 32);
    TEST_ASSERT_EQ(s.peak_active_bytes, s.active_bytes);
    TEST_ASSERT_EQ(s.total_bytes_allocated, (uint64_t)32);
#endif
    r = lc_heap_reallocate(a, 20);
    TEST_REQUIRE_PTR_OK(r);
    TEST_REQUIRE(r.value == a);
#if LC_STATS
    lc_heap_get_stats(&s);
    TEST_ASSERT_EQ(s.active_bytes, s0.active_bytes + 20);
    TEST_ASSERT_EQ(s.peak_active_bytes, s0.active_bytes + 32);
    TEST_ASSERT_EQ(s.total_bytes_freed, (uint64_t)12);
#endif
    uint8_t *b = lc_heap_allocate(SHRINK_MIB).value;
    TEST_REQUIRE_NOT_NULL(b);
    r = lc_heap_reallocate(b, SHRINK_MIB + 2000);   /* in its last page */
    TEST_REQUIRE_PTR_OK(r);
    TEST_REQUIRE(r.value == b);
#if LC_STATS
    lc_heap_get_stats(&s);
    TEST_ASSERT_EQ(s.active_bytes, s0.active_bytes + 20 + SHRINK_MIB + 2000);
    TEST_ASSERT_EQ(s.peak_active_bytes, s.active_bytes);
#endif
    r = lc_heap_reallocate(b, 100 * SHRINK_KIB);
    TEST_REQUIRE_PTR_OK(r);
    TEST_REQUIRE(r.value == b);
#if LC_STATS
    lc_heap_get_stats(&s);
    TEST_ASSERT_EQ(s.active_bytes, s0.active_bytes + 20 + 100 * SHRINK_KIB);
    TEST_ASSERT_EQ(s.peak_active_bytes, s0.active_bytes + 20 + SHRINK_MIB + 2000);
    TEST_ASSERT_EQ(s.total_bytes_freed, (uint64_t)12 + SHRINK_MIB + 2000 - 100 * SHRINK_KIB);
#endif
    lc_heap_free(b);
    lc_heap_free(a);
#if LC_STATS
    lc_heap_get_stats(&s);
    TEST_ASSERT_EQ(s.active_bytes, s0.active_bytes);
#endif
}

#ifdef LC_FAULTINJECT
/* A shrink whose munmap of the tail fails, as one can that would split a
 * mapping the kernel merged with its neighbour past vm.max_map_count,
 * keeps the block whole: it still has every byte, grows in place to all
 * of its mapping again, and its free gives the cache the whole mapping. */
static void test_heap_large_shrink_whose_munmap_fails_keeps_the_block(void) {
    give_back_start();
    TEST_REQUIRE_EQ(cache_count(), (uint64_t)0);
    size_t from = SHRINK_MIB, to = 100 * SHRINK_KIB;
    uint8_t *p = shrink_block(from, 10);
    TEST_REQUIRE_NOT_NULL(p);
    lc_fault_rule rule = { .nr = SYS_munmap, .nth = 1, .count = 1, .error = LC_ERR_NOMEM };
    lc_result armed = lc_fault_arm(&rule);
    TEST_REQUIRE_OK(armed);
    lc_result_ptr r = lc_heap_reallocate(p, to);
    uint64_t hits = lc_fault_hits(armed.value);
    lc_fault_reset();
    TEST_ASSERT_EQ(hits, (uint64_t)1);
    TEST_REQUIRE_PTR_OK(r);
    TEST_ASSERT(r.value == p);
    TEST_ASSERT(shrink_filled(p, from, 10));   /* past the 100 KiB too */
    TEST_ASSERT_EQ(p[from - 1], (uint8_t)~10);
    r = lc_heap_reallocate(p, shrink_mapped(from) - CACHE_PREFIX);
    TEST_REQUIRE_PTR_OK(r);
    TEST_ASSERT(r.value == p);
    lc_heap_free(p);
    TEST_ASSERT_EQ(lc_heap_trim(0), shrink_mapped(from));
}
#endif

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

    /* The reserve: emptied pages kept for reuse, and the purge delay */
    TEST_RUN(test_heap_batch_spills_onto_its_reserve_page);
    TEST_RUN(test_heap_reserve_keeps_two_displaced_heads);
    TEST_RUN(test_heap_reserve_page_goes_back_after_the_purge_delay);
    TEST_RUN(test_heap_exit_gives_back_the_reserve);
    TEST_RUN(test_heap_fork_child_keeps_its_reserve);
    TEST_RUN(test_heap_adopted_page_joins_the_adopters_reserve);

    /* Full pages, the collect list and orphan lists */
    TEST_RUN(test_heap_full_page_comes_back_on_a_free_of_its_owner);
    TEST_RUN(test_heap_remote_free_into_a_full_page_queues_it);
    TEST_RUN(test_heap_collected_page_that_empties_joins_the_reserve);
    TEST_RUN(test_heap_exit_applies_the_collect_list_and_the_full_list);
    TEST_RUN(test_heap_fork_child_applies_another_threads_collect_list);
    TEST_RUN(test_heap_fork_child_keeps_its_collect_list);
    TEST_RUN(test_heap_adoption_of_a_page_from_the_full_list);
    TEST_RUN(test_heap_e16_cross_thread_stress);
    TEST_RUN(test_heap_orphan_frees_from_threads_at_once);
    TEST_RUN(test_heap_remote_frees_race_their_owners_exit);

    /* The large-block cache: its fit, its entry and byte caps, its
     * eviction order, the fork child's copy and threads at once */
    TEST_RUN(test_heap_large_cache_takes_a_mapping_within_twice_the_request);
    TEST_RUN(test_heap_large_block_from_a_larger_mapping_keeps_its_pages);
    TEST_RUN(test_heap_large_cache_unmaps_a_mapping_over_32_mib);
    TEST_RUN(test_heap_large_cache_evicts_its_oldest_entry_when_full);
    TEST_RUN(test_heap_large_cache_keeps_64_mib_at_most);
    TEST_RUN(test_heap_fork_child_has_the_large_cache);
    TEST_RUN(test_heap_large_cache_threads_at_once);

    /* lc_heap_collect and lc_heap_trim: giving memory back on demand */
    TEST_RUN(test_heap_collect_gives_back_pages_that_remote_frees_emptied);
    TEST_RUN(test_heap_collect_gives_back_an_empty_head_page);
    TEST_RUN(test_heap_trim_gives_back_the_reserve_and_the_cache);
    TEST_RUN(test_heap_collect_and_trim_on_a_thread_with_no_heap_state);
    TEST_RUN(test_heap_collect_and_trim_in_the_child_of_a_fork);
    TEST_RUN(test_heap_collect_and_trim_after_exited_threads);
    TEST_RUN(test_heap_collect_and_trim_while_threads_allocate_and_free);

    /* A large block shrunk in place gives back the tail of its mapping,
     * and the statistics of a resize in place */
    TEST_RUN(test_heap_large_shrink_gives_back_the_tail);
    TEST_RUN(test_heap_large_shrunk_block_grows_in_place_only_within_its_pages);
    TEST_RUN(test_heap_large_shrunk_block_goes_to_the_cache_by_its_pages);
    TEST_RUN(test_heap_trim_counts_a_shrunk_mapping_by_its_pages);
    TEST_RUN(test_heap_large_shrink_gives_back_a_tail_of_64_kib_or_a_quarter);
    TEST_RUN(test_heap_large_shrink_in_the_child_of_a_fork);
    TEST_RUN(test_heap_large_shrink_threads_at_once);
    TEST_RUN(test_heap_stats_of_a_resize_in_place);
#ifdef LC_FAULTINJECT
    TEST_RUN(test_heap_large_shrink_whose_munmap_fails_keeps_the_block);
#endif

    return test_main();
}
