#ifndef LIGHTC_HEAP_H
#define LIGHTC_HEAP_H

#include "types.h"

/*
 * Heap allocator — individual alloc/free.
 *
 * Small allocations (block ≤ 4096 bytes): a per-thread bucket allocator over
 * 64 KiB slab pages carved from 4 MiB segments, with lock-free cross-thread
 * frees. Large allocations: a dedicated mmap. One of at most 32 MiB is kept
 * on free in a small reuse cache, of at most 16 mappings and 64 MiB, and
 * taken by a request it fits within twice; a larger one is unmapped at once.
 * One shrunk in place gives back the tail of its mapping that it no longer
 * needs, at the shrink.
 * Every allocation is 16-byte aligned.
 *
 * Each allocation has a hidden 16-byte header storing its size class, so
 * lc_heap_free knows how to return it. See docs/heap.html for the full design.
 *
 * A thread of lc_thread_create gives its heap state back when its function
 * returns. The blocks it allocated stay valid, and any thread may free them.
 * A page of such a thread is adopted by another thread's allocation of its
 * size class once a quarter of its blocks are free, and goes back to its
 * segment when its last block is freed: at that free, or, when another
 * thread holds the heap's lock just then, by the time that thread has
 * released it, as each holder of the lock applies such frees before it
 * releases it and looks for more after.
 *
 * The heap works in the child of lc_kernel_fork, and of lc_kernel_clone
 * without CLONE_VM, also when other threads were using it at the fork: the
 * child's thread keeps its heap state, on its copy of the forking thread's
 * control block, and the blocks of the threads the child does not have
 * stay valid, on pages that the child's allocations adopt as they adopt
 * those of threads that exited.
 * <lightc/syscall.h> gives what each clone flag does to the heap.
 */

/* Allocate `size` bytes. */
[[nodiscard, gnu::hot]]
lc_result_ptr lc_heap_allocate(size_t size);

/* Allocate `size` bytes, zero-filled. */
[[nodiscard, gnu::hot]]
lc_result_ptr lc_heap_allocate_zeroed(size_t size);

/* Resize an allocation. On failure, original is untouched. A large block
 * shrunk in place to a size still large gives back the tail of its
 * mapping, in whole pages of the kernel's, when that is at least 64 KiB or
 * a quarter of the mapping. */
[[nodiscard, gnu::hot]]
lc_result_ptr lc_heap_reallocate(void *ptr, size_t new_size);

/* Free a heap allocation. NULL is safe to pass. */
[[gnu::hot]]
void lc_heap_free(void *ptr);

/* --- Giving memory back on demand ---
 *
 * The heap keeps some free memory resident, for speed: the pages of a
 * thread that other threads' frees emptied, which the thread learns of only
 * as it goes on allocating, if it does; the empty head page of each
 * class; up to two empty reserve pages per class; and up to 64 MiB of freed
 * large blocks in the large-block cache. Most of it goes back by itself, as
 * the thread goes on allocating and freeing or exits. A program that goes
 * idle, as a daemon after a burst or once its workers have exited, gives it
 * back at once with these two calls, on each thread that has allocated:
 * lc_heap_collect, then lc_heap_trim(0). Both are safe while other threads
 * allocate and free. Neither may be called from a signal handler or the
 * child of a raw clone, as no heap call may. docs/heap.html says more.
 */

/* Give back the calling thread's slab pages that hold no block once the
 * frees of other threads into them are applied, and the pages of exited
 * threads that such frees emptied. Returns the bytes given back, 64 KiB a
 * page. Pages of other live threads are theirs to give back. The heap
 * state of each child of lc_kernel_clone that shared the memory and has
 * exited or execed goes back too, with the frees into its pages. */
size_t lc_heap_collect(void);

/* Give back the calling thread's reserve pages, and unmap the oldest
 * mappings of the large-block cache until it keeps at most `keep_bytes` of
 * them. Returns the bytes given back: the reserve pages', 64 KiB each, and
 * the unmapped mappings'. lc_heap_trim(0) empties the cache. */
size_t lc_heap_trim(size_t keep_bytes);

/* --- Statistics ---
 *
 * Controlled by LC_STATS. Default: on in debug (no NDEBUG), off in release.
 * Override: compile with -DLC_STATS=1 to force on, -DLC_STATS=0 to force off.
 *
 * When disabled, lc_heap_get_stats() zeroes the struct and
 * lc_heap_reset_stats() is a no-op. Zero overhead on the hot path.
 */

#ifndef LC_STATS
# ifdef NDEBUG
#  define LC_STATS 0
# else
#  define LC_STATS 1
# endif
#endif

typedef struct {
    /* Counters — cumulative since process start */
    uint64_t total_allocations;       /* total calls to allocate */
    uint64_t total_frees;             /* total calls to free */
    uint64_t total_bytes_allocated;   /* sum of all requested sizes */
    uint64_t total_bytes_freed;       /* sum of all freed sizes */

    /* Current state */
    uint64_t active_allocations;      /* allocations not yet freed */
    uint64_t active_bytes;            /* bytes currently in use (requested sizes) */

    /* Peak */
    uint64_t peak_active_allocations; /* max active_allocations ever seen */
    uint64_t peak_active_bytes;       /* max active_bytes ever seen, growth in place too */

    /* Large allocation tracking */
    uint64_t large_allocations;       /* total large (mmap) allocations */
    uint64_t large_cache_hits;        /* large allocs served from cache */
    uint64_t large_cache_count;       /* current entries in the large cache */

    /* Small-slab reclamation */
    uint64_t heap_pages_reclaimed;    /* cumulative emptied slab pages returned */
} lc_heap_stats;

/* Collect current heap statistics (zeroes struct when LC_STATS=0). */
void lc_heap_get_stats(lc_heap_stats *stats);

/* Reset cumulative counters (no-op when LC_STATS=0). */
void lc_heap_reset_stats(void);

/* Return per-thread TLS slot array (used by lc_tls_get/set). A thread's
 * slots start NULL, also when it reuses the id of a thread that has exited.
 * The array is in the thread's control block, and valid as long as that
 * is: main's for the life of the process; a thread of lc_thread_create's,
 * at the top of its stack's mapping, until its join unmaps it; a child of
 * lc_kernel_clone's, at the top of the stack its caller gave, until the
 * caller unmaps that. */
void **lc_heap_tls_slots(void);

#endif /* LIGHTC_HEAP_H */
