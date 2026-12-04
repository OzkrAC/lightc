#include <lightc/heap.h>
#include <lightc/memory.h>
#include <lightc/syscall.h>
#include <lightc/string.h>
#include <lightc/thread.h>
#include <lightc/fault.h>    /* lc_chaos_point, in the faultinject build */
#include <stdatomic.h>
#include "tcb.h"             /* the thread's control block, which holds its heap local */
#include "thread_internal.h" /* lc_spinlock_release_quiet, lc_spinlock_wake */

/*
 * Block header — sits right before the pointer we return.
 */
typedef struct {
    size_t   size;
    uint32_t bucket;
    uint32_t magic;
} lc_heap_header;

#define HEAP_MAGIC      0x4C434845
#define HEAP_MAGIC_FREED 0xDEADBEEF
#define HEADER_SIZE     sizeof(lc_heap_header)

/*
 * Large (mmap-backed) blocks prefix the standard header with the mapping's true
 * page count. The large-block cache can hand out a mapping of up to
 * LARGE_CACHE_FIT times the pages the request needs, a reallocation that
 * grows in place keeps the mapping it has, and one that shrinks in place
 * may give back the mapping's tail (heap_shrink_large), so the page count
 * must travel with the block itself — recomputing it
 * from the requested size would under-count and leak the tail pages on free.
 * The count is in LC_PAGE_SIZE pages, whatever the kernel's page size: the
 * kernel rounds a mapping up to its own pages, and its munmap of a length
 * so counted rounds up to them too.
 * The prefix is padded to 16 bytes so the returned pointer keeps the heap's
 * 16-byte alignment (block is page-aligned; block + LARGE_HEADER_SIZE stays so).
 */
#define LARGE_PREHEADER_SIZE ((size_t)16)
#define LARGE_HEADER_SIZE    (LARGE_PREHEADER_SIZE + HEADER_SIZE)

/*
 * A large block shrunk in place to a size that is still large gives back
 * the tail of its mapping that it no longer needs, in whole pages of the
 * kernel's (lc_runtime_page_size(): 4, 16 or 64 KiB), when that tail is
 * at least LARGE_SHRINK_MIN bytes, 64 KiB, or at least a quarter of the
 * mapping, 1 / LARGE_SHRINK_SHARE: so a 512 MiB buffer shrunk to 8 KiB
 * keeps 12 KiB mapped, where it kept all 512 MiB resident
 * (HEAP-large-shrink). A shrink that would give back less stays as it is,
 * as a munmap costs more than the few pages it would return. A shrink to
 * a small size moves the block to the small allocator, as it always has
 * (see lc_heap_reallocate).
 */
#define LARGE_SHRINK_MIN   ((size_t)64 << 10)
#define LARGE_SHRINK_SHARE 4

/*
 * Debug safety checks — enabled when LC_HEAP_DEBUG is defined.
 * In release builds these are compiled out for maximum performance.
 *
 * When enabled:
 *   - Double-free detection via magic poisoning
 *   - Heap corruption detection via magic validation
 *   - Use-after-free detection via 0xCC fill
 *   - A stop at a mmap, munmap or madvise made with a heap lock held
 *     (heap_check_unlocked)
 */
#ifndef LC_HEAP_DEBUG
# ifdef NDEBUG
#  define LC_HEAP_DEBUG 0
# else
#  define LC_HEAP_DEBUG 1
# endif
#endif

/*
 * The purge delay of a reserve page (see Page states): the allocations and
 * frees of its owner that release it when none of them has reused it. An
 * operation count, not a time, as reading a clock on the free path would
 * cost a system call. A build may set another with -DLC_HEAP_PURGE_OPS=N.
 */
#ifndef LC_HEAP_PURGE_OPS
#define LC_HEAP_PURGE_OPS 4096
#endif

/* The reserve pages a thread keeps per size class, at most. */
#define HEAP_RESERVE_MAX 2

struct lc_heap_local;

/* One of the heap's two locks (see Lock order). In LC_HEAP_DEBUG builds it
 * also records the control block of the thread that holds it, so that the
 * heap's mmap, munmap and madvise can check that their thread holds none
 * (heap_check_unlocked). Taken and released only through heap_lock_acquire,
 * heap_lock_try and heap_lock_release. */
typedef struct {
    lc_spinlock lock;
#if LC_HEAP_DEBUG
    _Atomic(lc_tcb *) holder;
#endif
} lc_heap_lock;

#define HEAP_LOCK_INIT { .lock = LC_SPINLOCK_INIT }

/*
 * Size classes — 29 buckets with ~1.25x geometric spacing.
 *
 * Every block size MUST be a multiple of 16: a block starts at a 16-aligned
 * offset within a 64 KiB-aligned page, and the user pointer is block + the
 * 16-byte header, so a non-16-multiple stride would hand out 8-mod-16 addresses
 * for odd block indices — violating the documented 16-byte ABI alignment
 * (a movaps / _Atomic __int128 on such a block would fault or tear).
 *
 * The smallest group [32,64) only contains two distinct 16-multiples (32, 48),
 * so the 1.25x/1.75x steps that would otherwise give 40 and 56 are rounded up
 * to 48 and 64. That leaves one redundant 48 slot (index 2 is never selected,
 * since find_bucket returns the first class >= the request) — a negligible cost
 * for universal 16-alignment.
 */
#define BUCKET_COUNT    29
#define BUCKET_LARGE    0xFFFFFFFF
#define BUCKET_NONE     0xFFFFFFFE

/* The block size of each class, in order, for bucket_block_sizes and
 * bucket_reciprocals, which are made from this one list. */
#define BUCKET_SIZES(X)                                                       \
    X(32)   X(48)   X(48)   X(64)   /* was 32,40,48,56 — 40/56 not 16-aligned */ \
    X(64)   X(80)   X(96)   X(112)                                            \
    X(128)  X(160)  X(192)  X(224)                                            \
    X(256)  X(320)  X(384)  X(448)                                            \
    X(512)  X(640)  X(768)  X(896)                                            \
    X(1024) X(1280) X(1536) X(1792)                                           \
    X(2048) X(2560) X(3072) X(3584) X(4096)

#define BUCKET_SIZE_ENTRY(size) size,
static const size_t bucket_block_sizes[BUCKET_COUNT] = { BUCKET_SIZES(BUCKET_SIZE_ENTRY) };
#undef BUCKET_SIZE_ENTRY

/*
 * The large-block cache: freed large mappings, kept for a later large
 * request instead of unmapped, so that a program that allocates and frees
 * large blocks of like sizes makes no mmap or munmap for them, and faults
 * none of their pages in again. Its bounds, each named once here:
 *
 *   LARGE_CACHE_FIT          a request takes a cached mapping only when it
 *                            has at most this many times the pages that the
 *                            request needs, 2: of those, the one with the
 *                            fewest pages, and the newest of those of a
 *                            size. So a request of 5000 bytes, 2 pages,
 *                            never pins a mapping of more than 4, as one of
 *                            256 MiB did, and the next request of 256 MiB
 *                            then mapped a second (HEAP-large-bestfit).
 *   LARGE_CACHE_ENTRY_MAX    the free of a mapping larger than this, 32 MiB,
 *                            unmaps it at once instead of keeping it, so
 *                            that a spike's memory goes back at its free.
 *   LARGE_CACHE_SIZE         the entries, at most 16; and
 *   LARGE_CACHE_BYTES_MAX    the bytes of their mappings, at most 64 MiB in
 *                            all. A free that would take the cache past
 *                            either evicts its oldest entries, however
 *                            large, until the freed mapping fits, where the
 *                            cache used to keep any 16 mappings and evict
 *                            the smallest, so that it could pin gigabytes
 *                            that went back to the kernel only at exit
 *                            (HEAP-large-retention).
 *
 * The entries are kept in the order their blocks were freed, the oldest
 * first, at large_cache[0]: a free appends one, and a take or an eviction
 * moves the newer ones down. A mapping is counted in LC_PAGE_SIZE pages,
 * as its block's prefix records it, and in bytes, as those pages make, in
 * large_cache_bytes. All three, the array, its count and its bytes, are
 * under large_cache_lock, and so the child of a fork has them as they
 * were at the fork, as the fork hooks hold the lock around the clone. The
 * lock is held for a scan of at most 16 entries and the moves after it,
 * never for a system call: the mappings that a free evicts are unmapped
 * once the lock is released (see No system call under a heap lock), from
 * a list on the freeing thread's stack, and one that it will not keep is
 * unmapped with no lock taken.
 */
#define LARGE_CACHE_FIT       2
#define LARGE_CACHE_ENTRY_MAX ((size_t)32 << 20)
#define LARGE_CACHE_SIZE      16
#define LARGE_CACHE_BYTES_MAX ((size_t)64 << 20)

typedef struct {
    void  *ptr;    /* the mapping, which starts with its block's prefix */
    size_t pages;  /* its pages, the count that prefix records */
} lc_large_cache_entry;

static lc_large_cache_entry large_cache[LARGE_CACHE_SIZE];   /* oldest first */
static uint32_t large_cache_count = 0;
static size_t large_cache_bytes = 0;   /* the bytes of the entries' mappings, in all */
static lc_heap_lock large_cache_lock = HEAP_LOCK_INIT;

/*
 * Remote free node — stored inside a freed block when a foreign
 * thread frees it. Forms a lock-free singly-linked list per page.
 */
typedef struct lc_free_node {
    struct lc_free_node *next;
} lc_free_node;

/*
 * Segment/Page architecture with thread-local heaps.
 *
 * Each thread owns its pages exclusively:
 *   - Owner allocates from bitmap: NO LOCK
 *   - Owner frees to bitmap: NO LOCK
 *   - Foreign thread frees: atomic CAS push to remote_free_list (NO LOCK)
 *   - Owner drains remote_free_list before allocating (one atomic exchange)
 *
 * Global lock only for: linking and unlinking segments, assigning fresh
 * pages and marking pages free, and the pages of threads that have exited
 * (see Page states below); never across a system call.
 */

#define SEGMENT_SIZE        (4 * 1024 * 1024)
#define SEGMENT_ALIGN_MASK  (~(uintptr_t)(SEGMENT_SIZE - 1))
#define ALLOC_PAGE_SIZE     (64 * 1024)
#define PAGES_PER_SEGMENT   ((SEGMENT_SIZE / ALLOC_PAGE_SIZE) - 1)
#define BITMAP_MAX_WORDS    32

/*
 * Page states.
 *
 * Every page of a segment is in one state at a time, which `state` records.
 * A page in use belongs to one size class, its bucket; a free one to none.
 *
 *   PAGE_FREE       In its segment, held by no class: bucket is BUCKET_NONE,
 *                   and its memory has been given back with MADV_DONTNEED,
 *                   unless it was never used.
 *   PAGE_OWNED      On its owner's list for its class, local->pages[bucket],
 *                   the list the allocation walk looks at, with owner
 *                   the owner's local. Only the owner allocates from it,
 *                   frees into its bitmap and drains its remote frees,
 *                   without a lock. Another thread that frees one of its
 *                   blocks pushes the block onto remote_free_list. The
 *                   owner's free into a page that was full moves it to the
 *                   head of its list.
 *   PAGE_FULL       On its owner's full list for its class,
 *                   local->full[bucket]: an owned page that the allocation
 *                   walk found full, which no walk visits again until a
 *                   free makes room in it (see Full pages and the collect
 *                   list). Only the owner touches it, as an owned page. The
 *                   owner's free into it moves it back to the head of its
 *                   class; a remote free into it queues it once on the
 *                   owner's atomic collect list, which the owner applies
 *                   before it takes a reserve page or a fresh one.
 *   PAGE_RESERVE    Empty, and kept by its owner instead of going back to its
 *                   segment: an emptied page that is not the head of its
 *                   class, in local->reserve[bucket], at most
 *                   HEAP_RESERVE_MAX (two) per class. It is on no list, so no
 *                   allocation walk visits it, and its memory stays
 *                   resident, so that the next allocation of its class that
 *                   finds no room in its list takes it back with no lock and
 *                   no page fault. The purge delay counts operations, not
 *                   time: each allocation and free of the owner counts one
 *                   (heap_count_op), and a reserve page that
 *                   LC_HEAP_PURGE_OPS of them (4096) have passed without
 *                   reusing it is released, madvised while it is still
 *                   private to the owner and only then marked free under
 *                   heap_global_lock. A clock would cost a system call on
 *                   the free path. A page on its way back to its segment is
 *                   in this state too, out of any reserve: one its owner
 *                   releases, and one that a holder of heap_global_lock found
 *                   empty, which has no owner (see No system call under a
 *                   heap lock).
 *   PAGE_ABANDONED  Its owner exited while it still held a block. It is on
 *                   abandoned_room[bucket] when at least a quarter of its
 *                   blocks are free, and on abandoned_full[bucket] otherwise.
 *                   owner is NULL, which no thread's local equals, and
 *                   remote_free_list holds PAGE_ABANDONED_MARK, so a free
 *                   into it is an orphan free (below). Only a holder of
 *                   heap_global_lock touches its bitmap, used_count, state
 *                   or links.
 *
 * The transitions, and what guards each:
 *
 *   FREE -> OWNED       get_free_page, for an allocation that finds no page
 *                       with a free block in its own list, no reserve page of
 *                       its class and no abandoned page of its class to
 *                       adopt. heap_global_lock. When no segment has a free
 *                       page, heap_new_page maps a new segment with the lock
 *                       released, and links it under the lock.
 *   OWNED -> FULL       the allocation walk, for a page it finds full once
 *                       it has drained its remote frees (page_to_full): the
 *                       owner moves it to the full list and arms it. No
 *                       lock.
 *   FULL -> OWNED       a free that makes room in it, applied by the owner:
 *                       its own free into the page, or the collect of a
 *                       block that a remote free queued (page_to_head). The
 *                       page goes to the head of its class's list. No lock.
 *   OWNED -> RESERVE    the owner's free that empties a page other than the
 *                       head of its class's list, or that moves a page that
 *                       was full to the head in place of an empty one
 *                       (maybe_reclaim_page), when the class's reserve has
 *                       room; so too the collect of a block. The owner
 *                       unlinks the page from its list. No lock: no other
 *                       thread can touch an empty page. A full page that
 *                       empties leaves the full list as above first, so it
 *                       comes here by the same rules.
 *   RESERVE -> OWNED    an allocation that finds no page with a free block in
 *                       its own list takes the newest reserve page of its
 *                       class, before it adopts a page or takes a fresh one,
 *                       and puts it at the head (reserve_take). No lock.
 *   OWNED or RESERVE    the owner's release: of a reserve page that the purge
 *   -> FREE             delay has passed (heap_purge), of a page that the
 *                       free above empties when the reserve is full, and, at
 *                       its exit, of each reserve page and each page that is
 *                       empty once its remote frees are drained. So too, on
 *                       the owner's demand, lc_heap_collect's release of each
 *                       page of its lists that is empty once its collect list
 *                       is applied and its remote frees drained, the head
 *                       too, and lc_heap_trim's of each reserve page (see
 *                       Giving memory back on demand). The owner
 *                       madvises the page while it is its own still, then
 *                       page_free_mark gives it back to its segment under
 *                       heap_global_lock.
 *   OWNED or FULL       the owner's exit, for each of its pages on either
 *   -> ABANDONED        list that still holds a block once its collect list
 *                       is applied and its remote frees are drained: under
 *                       heap_global_lock it swaps the page's remote list for
 *                       PAGE_ABANDONED_MARK, frees what the list held, and
 *                       links the page onto the room or the full list.
 *   ABANDONED -> OWNED  adoption: an allocation that finds no page with a
 *                       free block in its own list takes the first page of
 *                       abandoned_room[bucket], before it takes a fresh page,
 *                       clears the mark and frees what the page's orphan
 *                       list held (below). heap_global_lock. A page with
 *                       fewer than a quarter of its blocks free is not
 *                       adopted: it would give the adopter a few blocks and
 *                       then sit full in its list, where every allocation walk
 *                       that finds no room before it visits it again.
 *   ABANDONED -> FREE   when the free of its last block is applied, by the
 *                       thread that freed it, or by the thread that held the
 *                       lock then (below). The holder of heap_global_lock
 *                       that applies it makes it RESERVE with no owner, on
 *                       heap_releasing, and gives it back once it has
 *                       madvised it (see No system call under a heap lock).
 *                       So does the exit above with a page that the swap
 *                       empties.
 *   OWNED, FULL or      in the child of a fork (lc_heap_fork_child), for each
 *   RESERVE ->          page of a thread other than the one that forked,
 *   ABANDONED or FREE   which does not exist in the child: as at that
 *                       thread's exit, with every lock held, a reserve page
 *                       and an empty one through heap_releasing. The forking
 *                       thread's own pages, its full and reserve pages too,
 *                       stay its own, by its new id.
 *
 * Full pages and the collect list. The lists of a class, local->pages and
 * local->full, are doubly linked, through next and prev, so that a page
 * moves between them, or to the head, in constant time. The allocation
 * walk drains each page it visits and, finding one full, moves it to the
 * full list (page_to_full), so that a walk visits a page once each time it
 * fills, and not once for every allocation while it stays full: with
 * blocks freed in the order they were allocated, FIFO, the one page with
 * room is at the end of the list, behind every page that is full
 * (HEAP-fifo-walk). The owner's free into a full page moves it to the head
 * of its class (page_to_head), where the next allocation looks first. A
 * page on the full list is armed: its remote word has REMOTE_FULL, which
 * the owner put on with a release as it moved the page. The first remote
 * free into it swaps REMOTE_FULL for REMOTE_QUEUING, in the compare-and-
 * swap that would have pushed its block, and pushes the block onto the
 * owner's collect list instead (collect_push): the page is queued once, by
 * its block, which pins it, as the block's bit is set until it is applied.
 * Later remote frees push onto the page's list as onto any page's. The
 * owner applies the collect list (heap_collect) when its walk finds no
 * room, before it takes a reserve page, adopts one or takes a fresh one:
 * for each block it takes REMOTE_QUEUING off the page and drains the page's
 * list, in one atomic, frees the block, and puts the page at the head, or
 * gives it back if that emptied it, by the rules of any page. So no
 * collect walks the full list, and a page the walk finds full again is
 * armed again. The walk counts each page it visits, and the collect each
 * block, on the debug counter lc_heap_debug_pages_visited; the moves
 * between lists visit nothing. A page that still has REMOTE_QUEUING when
 * the walk finds it full again, because its owner's free moved it back
 * before the collect, goes to the full list unarmed: its block brings it
 * back. As the flag goes only as the block is applied, a page has at most
 * one block on the collect list. The exit waits for REMOTE_QUEUING to go
 * on each of its pages, applying the list as it waits, and takes
 * REMOTE_FULL off each (page_disarm): after that no free is pushing onto
 * the list, or can start to, so the local can go. The remote free reads
 * page->owner, the local to push onto, only between its swap of the flags
 * and its push, which the exit's wait covers, and touches neither the page
 * nor the local after its push.
 *
 * Orphan frees. A free into an abandoned page finds PAGE_ABANDONED_MARK in
 * the page's remote word. When the word is just the mark, orphan_frees is
 * empty and heap_global_lock looks free, the freeing thread takes the lock
 * and applies the free itself (orphan_apply): it clears the block's bit,
 * moves the page from the full list to the room list once a quarter of its
 * blocks are free, and gives the page back to its segment when the block
 * was its last. Otherwise the free goes onto the page's own orphan list,
 * whose bottom is the mark, by the push of a remote free (remote_free_push).
 * The push that finds the word just the mark pushes nothing there: it sets
 * REMOTE_ORPHANED, and puts its block onto orphan_frees, a lock-free list
 * of blocks (orphan_free); so a page is queued there once, by a block that
 * pins it, and the frees that come after it push onto the page's list,
 * with no lock and no global list touched. The apply of a block of the
 * page swaps the word back to just the mark, which takes the page's orphan
 * list and the flag, and frees what the list held too: the next free into
 * the page queues it again. The push onto orphan_frees that made the list
 * non-empty fences and tries the lock, and applies the list as it
 * releases it; a push onto a list that held a block returns at once, as
 * the thread that pushed the first of them, or the holder of the lock it
 * found taken, applies it. Every holder of the lock applies orphan_frees
 * (orphan_collect) before it releases the lock, and looks at it again
 * after (heap_global_unlock), so a free that found the lock taken is
 * applied by the time the thread that held it has released it, with no
 * thread exit or later free needed. So frees from many threads into the
 * pages of a thread that has exited contend per page, as remote frees into
 * a live thread's pages do, and not on the lock. No work depends on how
 * many pages are abandoned: an exit costs its own pages and the orphan
 * frees, and an adoption takes the head of a list and its orphan list.
 *
 * Why no free is lost to an abandoned page: the exiting owner's swap of the
 * remote list for the mark is one atomic exchange. A push either completed
 * before it, and the exchange returned the block, or comes after it, and
 * then its load or its failed compare-and-swap sees the mark. Pushes never
 * replace the mark, and only adoption clears it, under the lock, taking
 * the page's orphan list in the same exchange. A block on a page's orphan
 * list was pushed while the word had REMOTE_ORPHANED; the last free to set
 * that flag before the push has its block applied after it, and that apply
 * swaps the list out, unless another swap did so first.
 *
 * Why a free cannot race with a reclaim: a block counts in its page's
 * used_count until its bit is cleared, by the page's owner draining its
 * remote list or collecting it, or by orphan_apply. A thread that is
 * freeing a block holds one whose bit is still set, so its page is not
 * empty, nobody reclaims it and its segment stays mapped; once its push
 * onto the page's list, the owner's collect list or orphan_frees has
 * succeeded, or it has taken heap_global_lock, it does not touch the page
 * again. A block on orphan_frees, on a collect list or on a page's list
 * keeps its bit too, so its page is not reclaimed before it is applied; if
 * the page has been adopted meanwhile, orphan_apply pushes the block onto
 * its remote list for the new owner. A page whose used_count is 0 has no
 * block for any thread to free.
 *
 * Lock order: heap_global_lock, then large_cache_lock. A path that holds
 * both takes them in that order. Only the fork hooks hold both:
 * lc_heap_fork_prepare takes them, in that order, so that the child of a
 * fork finds none held by a thread it does not have, and no other path
 * holds two at once. The
 * abandoned lists are under heap_global_lock, which an allocation takes
 * anyway for a fresh page, so they add no lock, and orphan_frees takes none.
 *
 * No system call under a heap lock. A thread that holds one of the heap's
 * locks makes no mmap, munmap or madvise, so that no other thread waits on
 * the lock for a system call; in LC_HEAP_DEBUG builds each of the heap's
 * calls of them stops the program when its thread holds one
 * (heap_check_unlocked). An owner madvises the pages it gives back before
 * it takes heap_global_lock to mark them free, as they are its own until
 * then. A page that a holder of the lock finds empty, and has to give back,
 * cannot be madvised once it is free, as another thread may take it at
 * once: it goes onto heap_releasing instead, and a segment whose last page
 * goes back leaves all_segments for heap_unmapping. The holder takes both
 * lists as it releases the lock (heap_global_unlock), madvises the pages
 * and unmaps the segments, then takes the lock again to mark the pages
 * free and to put back a segment whose munmap failed. An allocation
 * that needs a new segment maps it with the lock released and links it
 * under the lock. heap_segments_in_flight counts the segments that are
 * mapped and not linked yet, or unlinked and not unmapped yet:
 * lc_heap_fork_prepare waits until it is 0 before it keeps the locks, so
 * that the child of a fork has no segment that only a thread it does not
 * have knew of. The fork hooks release heap_global_lock after the others,
 * so that what heap_global_unlock does after it holds no lock. A release
 * that finds a thread asleep on its lock wakes it with a futex call, so
 * the hooks release the others quietly (heap_lock_release_quiet) and wake
 * their sleepers once heap_global_unlock has returned. A large block is
 * mapped with no lock held, a mapping that a free will not put in
 * the large-block cache is unmapped with none taken (heap_free_large), as
 * is the tail that a shrink in place gives back (heap_shrink_large), and
 * one that a free evicts from the cache is unmapped once large_cache_lock
 * is released (large_cache_put_evicting). An evicted mapping is the
 * freeing thread's alone from the release on, as a block it holds is: the
 * child of a fork made meanwhile has it mapped, as it has the blocks of
 * the threads it does not have, and the cache's copy is whole without it.
 */
enum {
    PAGE_FREE = 0,
    PAGE_OWNED,
    PAGE_FULL,
    PAGE_RESERVE,
    PAGE_ABANDONED,
};

/*
 * A page's remote word, remote_free_list: the remote-free list of the page,
 * a block address, which is a multiple of 16, with flags in its low bits.
 *
 *   PAGE_ABANDONED_MARK  the page is abandoned: a free that finds it is
 *                        an orphan free (see Orphan frees). The list
 *                        above it is the page's orphan list.
 *   REMOTE_ORPHANED      with the mark: a free into the abandoned page has
 *                        queued its block on orphan_frees, whose apply
 *                        takes the page's orphan list too, and the flag.
 *   REMOTE_FULL          the page is on its owner's full list, armed: the
 *                        next remote free into it queues its block on the
 *                        owner's collect list instead of the page's list
 *                        (see Full pages and the collect list).
 *   REMOTE_QUEUING       a remote free took REMOTE_FULL off, and its block
 *                        is on its way to the owner's collect list, or on
 *                        it: the owner takes the flag off as it collects
 *                        the block.
 */
#define PAGE_ABANDONED_MARK ((uintptr_t)1)
#define REMOTE_FULL         ((uintptr_t)2)
#define REMOTE_QUEUING      ((uintptr_t)4)
#define REMOTE_ORPHANED     ((uintptr_t)8)
#define REMOTE_FLAGS        ((uintptr_t)15)

/*
 * owner is the local of the thread that owns the page, or NULL when no
 * thread does: free, abandoned, or on its way back to its segment. Every
 * thread that frees a block of the page reads it, to tell a free of its own
 * from a remote one, and it is written under heap_global_lock when the page
 * changes hands. Relaxed loads and stores are enough on both arches,
 * because a thread only compares it with its own local: it reads its own
 * local's address there only if it wrote it itself (page_init_for_bucket or
 * page_adopt, earlier in its own program order), or if an earlier local at
 * the same address did. A local's storage is used again only once every
 * page of the last one there has gone back or been abandoned, which stores
 * NULL: the storage of a thread of lc_thread_create is in its stack's
 * mapping, which the join unmaps once the thread's exit, or the join
 * itself, has given its pages back (lc_heap_local_release); a mapped local
 * is used again for another child of lc_kernel_clone only once its own is
 * dead and the heap has given its pages back (heap_dead_take), under
 * heap_global_lock, which orders the store of NULL before the new local's
 * first store of its address; main's is static, and never used again. The
 * store of NULL comes before the munmap, and the kernel's locks around a
 * munmap and the mmap that gets the same address again order it before the
 * new thread's first instruction. A local's address is its identity, then,
 * as a thread id was, with no table to look it up in.
 *
 * owner is also the local that a remote free queues its block on, when it
 * swaps REMOTE_FULL for REMOTE_QUEUING. Such a free reads it only once it
 * has made that swap, the owner having put REMOTE_FULL on with a release
 * after it wrote owner; and the page keeps REMOTE_QUEUING until its owner
 * has collected the block, which its exit waits for: so no exit, and no
 * change of owner, can come before the push (see Full pages and the
 * collect list).
 */
typedef struct lc_heap_page {
    struct lc_heap_page *next;
    struct lc_heap_page *prev;    /* on a list of its owner's or an abandoned list */
    uint8_t             *data_start;
    uint32_t             bucket;
    uint16_t             block_count;
    uint16_t             used_count;
    uint32_t             state;   /* PAGE_FREE, PAGE_OWNED, PAGE_FULL, PAGE_RESERVE or PAGE_ABANDONED */
    _Atomic(uintptr_t)   remote_free_list;   /* the remote word, above */
    _Atomic(struct lc_heap_local *) owner;   /* above */
    uint64_t             bitmap[BITMAP_MAX_WORDS];
} lc_heap_page;

typedef struct lc_heap_segment {
    struct lc_heap_segment *next;
    uint32_t page_count;
    uint32_t used_page_count;
    lc_heap_page pages[PAGES_PER_SEGMENT];
} lc_heap_segment;

/*
 * Thread-local heap — each thread that uses the heap has one, its local,
 * which its control block (src/tcb.h) points at: an allocation or free
 * finds it with one load through the thread pointer, %fs:heap on x86_64,
 * and TPIDR_EL0 then one load below it on aarch64 (heap_local_now). The
 * block's pointer is NULL until the thread's first allocation, which makes
 * the local (heap_local_start): in room the block was carved with, as for
 * a thread of lc_thread_create, in heap_main_local for main, or else in a
 * mapping of its own. A child of lc_kernel_clone that shares the memory
 * gets one of those from its caller, before the clone (lc_heap_clone_child).
 * No table: a page records its owner's local, which is all a free compares.
 */
/* A reserve page of a thread, and the thread's operation count when it
 * joined the reserve. */
typedef struct {
    lc_heap_page *page;
    uint64_t      since;
} lc_heap_reserve_slot;

typedef struct lc_heap_local {
    lc_tcb *tcb;                     /* the block of the thread it is for */
    /* On heap_mapped_locals, when in a mapping of its own, or on
     * heap_spare_locals through next_mapped; under heap_global_lock. */
    struct lc_heap_local *next_mapped;
    struct lc_heap_local *prev_mapped;
    /* A mapped local's: 1 while its thread may run, and the word that the
     * kernel clears as a child of lc_kernel_clone that shares the memory
     * exits or execs (CLONE_CHILD_CLEARTID), so that the heap gives the
     * local back then (heap_dead_take). */
    _Atomic(int32_t) alive;
    uint64_t ops;                    /* the thread's allocations and frees, for the purge delay */
    uint64_t purge_at;               /* ops at which a reserve page is due for release; UINT64_MAX for none */
    lc_heap_page *pages[BUCKET_COUNT]; /* per-bucket list of the pages the walk looks at, doubly linked */
    lc_heap_page *full[BUCKET_COUNT];  /* per-bucket list of full pages, doubly linked */
    /* The collect list (see Full pages and the collect list), on a cache
     * line of its own, as other threads write it: a block of each full
     * page that a remote free queued, linked through its first word. */
    _Alignas(64) _Atomic(lc_free_node *) collect;
    _Alignas(64) lc_heap_reserve_slot reserve[BUCKET_COUNT][HEAP_RESERVE_MAX];  /* empty slots have no page */
} lc_heap_local;

static_assert(sizeof(lc_heap_local) <= LC_TCB_HEAP_SPACE && _Alignof(lc_heap_local) <= 64,
              "a thread's local fits the room lc_thread_create carves beside its control block");

/* Main's local, which its first allocation starts: main's block is
 * static, so its local is too. */
static lc_heap_local heap_main_local;

/*
 * The locals in mappings of their own, doubly linked: those of the
 * children of lc_kernel_clone that share the memory, whose blocks have no
 * room carved for one, and that of a thread whose block was carved with no
 * room, as a CLONE_SETTLS child's of its own memory. Under
 * heap_global_lock. A child's goes on the list as its caller makes it,
 * before the clone (lc_heap_clone_child), and stays there, through the
 * release of its pages when the child's function returns, until the kernel
 * has cleared its `alive`, as the child exits or execs, however it ends:
 * then a holder of the lock that walks the list for dead children takes it
 * off (heap_dead_take), gives back its pages as the child's exit would
 * have, and keeps it on heap_spare_locals, for the next child's. Those
 * walks are the clone of a new child, an allocation that would map a new
 * segment, and lc_heap_collect. The child of a fork takes the locals of
 * the threads it does not have off, and unmaps them; one whose munmap
 * fails goes on heap_spare_locals too.
 */
static lc_heap_local *heap_mapped_locals;
static lc_heap_local *heap_spare_locals;

/* Global state */
static lc_heap_segment *all_segments = NULL;
static lc_heap_lock heap_global_lock = HEAP_LOCK_INIT;

/* What a holder of heap_global_lock leaves for heap_global_unlock to do
 * once it has released the lock (see No system call under a heap lock):
 * the empty pages to madvise before they are marked free, linked through
 * `next`, in state PAGE_RESERVE with no owner, and the segments to unmap,
 * every page of them free, off all_segments and linked through `next`.
 * Under heap_global_lock. */
static lc_heap_page *heap_releasing;
static lc_heap_segment *heap_unmapping;

/* The segments mapped and not linked into all_segments yet, or unlinked
 * and not unmapped yet, which lc_heap_fork_prepare waits for. Changed
 * under heap_global_lock, but for the drop after a munmap that succeeded. */
static _Atomic(uint32_t) heap_segments_in_flight;

/* Every holder of heap_global_lock releases it with this, which applies
 * the orphan frees first (see Orphan frees), and returns the pages it gave
 * back once it had released the lock. */
static size_t heap_global_unlock(void);

/* The abandoned pages of each size class (see Page states), doubly linked
 * through their `next` and `prev`: those with at least a quarter of their
 * blocks free, which adoption takes, and the others. Under heap_global_lock,
 * with the pages' bitmaps, used_counts, states and links. */
static lc_heap_page *abandoned_room[BUCKET_COUNT];
static lc_heap_page *abandoned_full[BUCKET_COUNT];

/* Blocks freed into abandoned pages while heap_global_lock was taken,
 * linked through their first word, for orphan_collect to apply. Pushed with
 * a release compare-and-swap; taken whole, under the lock, with an acquire
 * exchange. */
static _Atomic(lc_free_node *) orphan_frees;

/* Statistics counters — compiled out when LC_STATS=0 */
#if LC_STATS
static _Atomic(uint64_t) stat_total_allocs = 0;
static _Atomic(uint64_t) stat_total_frees = 0;
static _Atomic(uint64_t) stat_total_bytes_allocated = 0;
static _Atomic(uint64_t) stat_total_bytes_freed = 0;
static _Atomic(uint64_t) stat_active_allocs = 0;
static _Atomic(uint64_t) stat_active_bytes = 0;
static _Atomic(uint64_t) stat_peak_allocs = 0;
static _Atomic(uint64_t) stat_peak_bytes = 0;
static _Atomic(uint64_t) stat_large_allocs = 0;
static _Atomic(uint64_t) stat_large_cache_hits = 0;
static _Atomic(uint64_t) stat_pages_reclaimed = 0;

/* Raises *peak to `value`, which this thread's add has just made its
 * count, when the peak is below that: a relaxed compare-and-swap loop, as
 * other threads may raise it at once. */
static inline void stat_raise_peak(_Atomic(uint64_t) *peak, uint64_t value) {
    uint64_t seen = atomic_load_explicit(peak, memory_order_relaxed);
    while (value > seen) {
        if (atomic_compare_exchange_weak_explicit(peak, &seen, value,
                memory_order_relaxed, memory_order_relaxed)) break;
    }
}

static void stat_track_alloc(size_t size) {
    atomic_fetch_add_explicit(&stat_total_allocs, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&stat_total_bytes_allocated, size, memory_order_relaxed);
    uint64_t active = atomic_fetch_add_explicit(&stat_active_allocs, 1, memory_order_relaxed) + 1;
    uint64_t bytes = atomic_fetch_add_explicit(&stat_active_bytes, size, memory_order_relaxed) + size;
    stat_raise_peak(&stat_peak_allocs, active);
    stat_raise_peak(&stat_peak_bytes, bytes);
}

static void stat_track_free(size_t size) {
    atomic_fetch_add_explicit(&stat_total_frees, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&stat_total_bytes_freed, size, memory_order_relaxed);
    atomic_fetch_sub_explicit(&stat_active_allocs, 1, memory_order_relaxed);
    atomic_fetch_sub_explicit(&stat_active_bytes, size, memory_order_relaxed);
}

/* A block grown in place by `delta` bytes: its bytes count as allocated,
 * and the peak of the active bytes rises with them, as at an allocation
 * (HEAP-stats-peak: the peak read below active_bytes after such growth). */
static void stat_track_grow(size_t delta) {
    atomic_fetch_add_explicit(&stat_total_bytes_allocated, delta, memory_order_relaxed);
    uint64_t bytes = atomic_fetch_add_explicit(&stat_active_bytes, delta, memory_order_relaxed) + delta;
    stat_raise_peak(&stat_peak_bytes, bytes);
}

/* A block shrunk in place by `delta` bytes: they count as freed. */
static void stat_track_shrink(size_t delta) {
    atomic_fetch_add_explicit(&stat_total_bytes_freed, delta, memory_order_relaxed);
    atomic_fetch_sub_explicit(&stat_active_bytes, delta, memory_order_relaxed);
}
static inline void stat_track_page_reclaim(void) {
    atomic_fetch_add_explicit(&stat_pages_reclaimed, 1, memory_order_relaxed);
}
#else
static inline void stat_track_alloc(size_t size) { (void)size; }
static inline void stat_track_free(size_t size)  { (void)size; }
static inline void stat_track_grow(size_t delta)  { (void)delta; }
static inline void stat_track_shrink(size_t delta) { (void)delta; }
static inline void stat_track_page_reclaim(void) {}
#endif

/* A block resized in place from `old_size` bytes to `new_size`. */
static inline void stat_track_resize(size_t old_size, size_t new_size) {
    if (new_size > old_size) stat_track_grow(new_size - old_size);
    else stat_track_shrink(old_size - new_size);
}

/* --- Helpers --- */

/* Stop the program when the heap finds its own state broken: a page in a
 * state that the transition it is in cannot start from. Debug builds only;
 * the messages are as those of lc_heap_free's checks. */
#if LC_HEAP_DEBUG
[[gnu::cold, noreturn]]
static void heap_state_broken(const char *message, size_t length) {
    lc_kernel_write_bytes(2, message, length);
    lc_kernel_exit(134);
}
#define HEAP_CHECK_STATE(cond, message) \
    do { if (!(cond)) heap_state_broken(message, sizeof(message) - 1); } while (0)
#else
#define HEAP_CHECK_STATE(cond, message) ((void)0)
#endif

/* A test hook, in debug builds only, which no header declares: the pages
 * that walks of a thread's page lists have visited, in every thread, so
 * that tests/heap_policy.h bounds a walk by the pages it visits, not by
 * its time, which depends on the cache. The allocation walk counts each
 * page it looks at, and the owner's collect (heap_collect) each page it
 * takes off its collect list; a walk that a later change adds counts too.
 * A move of a page between lists is a step of constant cost, which walks
 * no list, and does not count. */
#if LC_HEAP_DEBUG
_Atomic(uint64_t) lc_heap_debug_pages_visited;
#define HEAP_COUNT_VISIT() atomic_fetch_add_explicit(&lc_heap_debug_pages_visited, 1, memory_order_relaxed)
#else
#define HEAP_COUNT_VISIT() ((void)0)
#endif

/* A test hook, in debug builds only, which no header declares: the slab
 * pages that are not free in their segments, those of every thread, its
 * reserve too, and the abandoned ones. Changed under heap_global_lock, as
 * a page is taken and given back; a test reads it once the threads it
 * started have exited, to tell that every page they used went back, as a
 * free that was lost would keep its page. */
#if LC_HEAP_DEBUG
_Atomic(int64_t) lc_heap_debug_pages_in_use;
#define HEAP_COUNT_PAGES(n) atomic_fetch_add_explicit(&lc_heap_debug_pages_in_use, (n), memory_order_relaxed)
#else
#define HEAP_COUNT_PAGES(n) ((void)0)
#endif

[[gnu::const]]
static uint8_t *segment_data_start(lc_heap_segment *seg) {
    return (uint8_t *)seg + ALLOC_PAGE_SIZE;
}

static lc_heap_page *page_from_pointer(void *ptr) {
    lc_heap_segment *seg = (lc_heap_segment *)((uintptr_t)ptr & SEGMENT_ALIGN_MASK);
    size_t offset = (uint8_t *)ptr - segment_data_start(seg);
    uint32_t page_idx = offset / ALLOC_PAGE_SIZE;
    return &seg->pages[page_idx];
}

[[gnu::const, gnu::hot]]
static uint32_t find_bucket(size_t size) {
    /* size + HEADER_SIZE must not wrap: a size near SIZE_MAX would otherwise
     * land in bucket 0 and hand out a 32-byte block claiming SIZE_MAX bytes.
     * Route it to BUCKET_LARGE, whose path rejects oversized requests. */
    if (size > SIZE_MAX - HEADER_SIZE) return BUCKET_LARGE;
    size_t needed = size + HEADER_SIZE;
    if (needed <= 32) return 0;
    if (needed > 4096) return BUCKET_LARGE;

    uint32_t bit = 63 - (uint32_t)__builtin_clzll(needed);
    uint32_t group = bit - 5;
    uint32_t base = group * 4;

    for (uint32_t i = base; i < BUCKET_COUNT; i++) {
        if (needed <= bucket_block_sizes[i]) return i;
    }
    return BUCKET_LARGE;
}

/*
 * The index of the block at `p` in `page`, by a multiply and a shift
 * instead of a division: r = ceil(2^32 / s) for the block size s, and the
 * index of the block at offset o is (o * r) >> 32. That is floor(o / s)
 * for every offset in a page, not only a block's: with r = (2^32 + e) / s,
 * 0 <= e < s, and o = q * s + t, 0 <= t < s, o * r / 2^32 is
 * q + (t + o * e / 2^32) / s, and o * e is below 2^16 * 2^12, so the
 * fraction stays below 1. r is at most 2^27, so o * r fits 64 bits, and
 * no 128-bit product is needed (which would call libgcc on aarch64).
 */
#define BUCKET_RECIPROCAL_ENTRY(size) (uint32_t)(((UINT64_C(1) << 32) + (size) - 1) / (size)),
static const uint32_t bucket_reciprocals[BUCKET_COUNT] = { BUCKET_SIZES(BUCKET_RECIPROCAL_ENTRY) };
#undef BUCKET_RECIPROCAL_ENTRY

[[gnu::hot]]
static inline uint32_t block_index(const lc_heap_page *page, const void *p) {
    uint64_t offset = (uint64_t)((const uint8_t *)p - page->data_start);
    return (uint32_t)((offset * bucket_reciprocals[page->bucket]) >> 32);
}

[[gnu::const]]
static size_t bucket_usable_size(uint32_t bucket) {
    return bucket_block_sizes[bucket] - HEADER_SIZE;
}

/* --- Bitmap operations --- */

[[gnu::hot]]
static void *bitmap_allocate_block(lc_heap_page *page) {
    size_t block_size = bucket_block_sizes[page->bucket];
    uint32_t words = (page->block_count + 63) / 64;

    for (uint32_t w = 0; w < words; w++) {
        if (page->bitmap[w] != UINT64_MAX) {
            uint32_t bit = (uint32_t)__builtin_ctzll(~page->bitmap[w]);
            page->bitmap[w] |= (1ULL << bit);
            page->used_count++;
            uint32_t block_idx = w * 64 + bit;
            return page->data_start + block_idx * block_size;
        }
    }
    return NULL;
}

[[gnu::hot]]
static void bitmap_free_block(lc_heap_page *page, void *block_ptr) {
    uint32_t block_idx = block_index(page, block_ptr);
    uint32_t word_idx = block_idx / 64;
    uint32_t bit_idx = block_idx % 64;
    page->bitmap[word_idx] &= ~(1ULL << bit_idx);
    page->used_count--;
}

/* --- Remote free list (lock-free CAS push) --- */

/* The list of a remote word, without its flags. */
static inline lc_free_node *remote_list(uintptr_t word) {
    return (lc_free_node *)(word & ~REMOTE_FLAGS);
}

/*
 * Queue `node`, a block of `page`, on the collect list of the page's owner,
 * for the remote free that swapped REMOTE_FULL for REMOTE_QUEUING on the
 * page (see Full pages and the collect list). The block's bit is still
 * set, so the page is in use, and the page keeps REMOTE_QUEUING until the
 * owner has collected the block, which the owner's exit waits for: so the
 * owner, and its local, are there to read and push onto. Once pushed, the
 * block can be applied, and the page and the local given back, at any
 * moment, so the push is the free's last touch of either.
 */
[[gnu::noinline]]
static void collect_push(lc_heap_page *page, lc_free_node *node) {
    atomic_thread_fence(memory_order_acquire);   /* with the release that set REMOTE_FULL */
    lc_heap_local *owner = atomic_load_explicit(&page->owner, memory_order_relaxed);
#ifdef LC_FAULTINJECT
    /* So that the owner's drains, moves and exit come in between. */
    lc_chaos_point();
#endif
    lc_free_node *head = atomic_load_explicit(&owner->collect, memory_order_relaxed);
    do {
        node->next = head;
    } while (!atomic_compare_exchange_weak_explicit(&owner->collect, &head, node,
                                                    memory_order_release, memory_order_relaxed));
}

/* Push a block onto its page's remote-free list, its word `old` as loaded,
 * or, when the page is on its owner's full list and armed (REMOTE_FULL),
 * swap the flag for REMOTE_QUEUING and queue the block on the owner's
 * collect list instead (collect_push), so that the owner finds the page
 * without walking its full list. An abandoned page's list is its orphan
 * list, which a push joins once the page is queued on orphan_frees
 * (REMOTE_ORPHANED); when the word is just the mark, the push sets that
 * flag instead and returns false, having pushed nothing: the block is for
 * orphan_free, to queue the page. A failed CAS reloads the word, so a push
 * that loaded it before the owner's exit swapped in the mark sees the mark
 * on its retry (see Orphan frees). */
static bool remote_free_push(lc_heap_page *page, void *block_ptr, uintptr_t old) {
    lc_free_node *node = (lc_free_node *)block_ptr;
    uintptr_t new;
    do {
#ifdef LC_FAULTINJECT
        /* A chaos point between the load of the head and the CAS, so that
         * the owner's drain, its exit and other remote frees come in
         * between. */
        lc_chaos_point();
#endif
        if (old & PAGE_ABANDONED_MARK) {
            if (!(old & REMOTE_ORPHANED)) {
                new = old | REMOTE_ORPHANED;
            } else {
                node->next = remote_list(old);
                new = (uintptr_t)node | (old & REMOTE_FLAGS);
            }
        } else if (old & REMOTE_FULL) {
            new = (old & ~REMOTE_FULL) | REMOTE_QUEUING;
        } else {
            node->next = remote_list(old);
            new = (uintptr_t)node | (old & REMOTE_FLAGS);
        }
    } while (!atomic_compare_exchange_weak_explicit(
        &page->remote_free_list, &old, new,
        memory_order_release, memory_order_relaxed));
    if ((old & (PAGE_ABANDONED_MARK | REMOTE_ORPHANED)) == PAGE_ABANDONED_MARK) return false;
    if (old & REMOTE_FULL) collect_push(page, node);
    return true;
}

/* Clear the bits of the blocks of `list`, a remote-free list of `page`. */
static void drain_list(lc_heap_page *page, lc_free_node *list) {
    while (list != NULL) {
        lc_free_node *next = list->next;
        uint32_t block_idx = block_index(page, list);
        uint32_t word_idx = block_idx / 64;
        uint32_t bit_idx = block_idx % 64;
        page->bitmap[word_idx] &= ~(1ULL << bit_idx);
        page->used_count--;
        list = next;
    }
}

/* Drain all remote frees back into the bitmap, keeping the word's flags.
 * Called by owner only; an owned page's word never holds the mark. A
 * relaxed load first skips the atomic and, which takes the line for
 * writing, when the list is empty, as it is for most pages an allocation
 * walks. A push that the load misses stays on the list for a later drain:
 * its block still counts in used_count, so nothing reclaims the page
 * meanwhile, and an exit's exchange for the mark (page_orphan), which does
 * not skip, frees it. */
static void drain_remote_frees(lc_heap_page *page) {
    if (remote_list(atomic_load_explicit(&page->remote_free_list, memory_order_relaxed)) == NULL) return;
    drain_list(page, remote_list(atomic_fetch_and_explicit(&page->remote_free_list, REMOTE_FLAGS,
                                                           memory_order_acquire)));
}

/* --- The thread's local, through its control block --- */

/*
 * The calling thread's local, or NULL when it has none yet: one load
 * through the thread pointer, which _start's hook, lc_thread_create's
 * clone or lc_kernel_clone's has set for every thread that may call the
 * heap (src/tcb.h). Volatile, as heap_local_start and the local's release
 * change the field the load reads.
 */
static inline lc_heap_local *heap_local_now(void) {
#if defined(__x86_64__)
    lc_heap_local *local;
    __asm__ volatile("movq %%fs:%c1, %0" : "=r"(local) : "i"(offsetof(lc_tcb, heap)));
    return local;
#else
    return ((volatile lc_tcb *)lc_tcb_self())->heap;
#endif
}

/* --- The heap's locks, and its system calls that may not be made under one --- */

static inline void heap_lock_acquire(lc_heap_lock *lock) {
    lc_spinlock_acquire(&lock->lock);
#if LC_HEAP_DEBUG
    atomic_store_explicit(&lock->holder, lc_tcb_self(), memory_order_relaxed);
#endif
}

static inline bool heap_lock_try(lc_heap_lock *lock) {
    if (!lc_spinlock_try_acquire(&lock->lock)) return false;
#if LC_HEAP_DEBUG
    atomic_store_explicit(&lock->holder, lc_tcb_self(), memory_order_relaxed);
#endif
    return true;
}

/* Whether `lock` looked free, by a plain load: a test before a try that
 * leaves the lock's line shared while another thread holds it. */
static inline bool heap_lock_looks_free(lc_heap_lock *lock) {
    return atomic_load_explicit(&lock->lock.state, memory_order_relaxed) == 0;
}

static inline void heap_lock_release(lc_heap_lock *lock) {
#if LC_HEAP_DEBUG
    atomic_store_explicit(&lock->holder, NULL, memory_order_relaxed);
#endif
    lc_spinlock_release(&lock->lock);
}

/* Release `lock` as heap_lock_release does, but make no system call: true
 * when a thread may sleep on it, which the caller then wakes with
 * heap_lock_wake once it holds no heap lock. For the fork hooks, which
 * release one lock while they hold another. */
[[nodiscard]] static inline bool heap_lock_release_quiet(lc_heap_lock *lock) {
#if LC_HEAP_DEBUG
    atomic_store_explicit(&lock->holder, NULL, memory_order_relaxed);
#endif
    return lc_spinlock_release_quiet(&lock->lock);
}

static inline void heap_lock_wake(lc_heap_lock *lock) {
    lc_spinlock_wake(&lock->lock);
}

/* One turn of a wait on another thread's few steps: a hint to the CPU, and
 * no system call. */
static inline void heap_spin_pause(void) {
#if defined(__x86_64__)
    __asm__ volatile("pause" ::: "memory");
#elif defined(__aarch64__)
    __asm__ volatile("yield" ::: "memory");
#endif
}

/*
 * Stop the program, in LC_HEAP_DEBUG builds, when the calling thread holds
 * one of the heap's locks: each mmap, munmap and madvise of the heap calls
 * this first (see No system call under a heap lock). A lock's holder is the
 * control block of the thread that took it, which only that thread stores
 * and clears, so a thread reads its own block there only while it holds
 * the lock. A thread whose block another runs on, as a vfork child runs on
 * its caller's, does so while that one waits, holding no lock. The child
 * of a fork, which releases locks that its forking thread took, clears
 * their holders as it releases them.
 */
#if LC_HEAP_DEBUG
static void heap_check_unlocked(void) {
    lc_tcb *me = lc_tcb_self();
    if (atomic_load_explicit(&heap_global_lock.holder, memory_order_relaxed) == me ||
        atomic_load_explicit(&large_cache_lock.holder, memory_order_relaxed) == me) {
        static const char message[] = "lightc: heap mmap, munmap or madvise with a heap lock held\n";
        heap_state_broken(message, sizeof(message) - 1);
    }
}
#else
static inline void heap_check_unlocked(void) {}
#endif

/* A private anonymous mapping of `length` bytes for the heap, or MAP_FAILED. */
static void *heap_map(size_t length) {
    heap_check_unlocked();
    return lc_kernel_map_memory(NULL, length, PROT_READ | PROT_WRITE,
                                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
}

static lc_sysret heap_unmap(void *address, size_t length) {
    heap_check_unlocked();
    return lc_kernel_unmap_memory(address, length);
}

/* Give the memory of `page`, an empty slab page, back to the kernel. A
 * failure leaves it resident, and the page is no less empty. */
static void heap_advise(lc_heap_page *page) {
    heap_check_unlocked();
    (void)lc_kernel_advise_memory(page->data_start, ALLOC_PAGE_SIZE, MADV_DONTNEED);
}

/* --- The large-block cache (see large_cache for its bounds) --- */

/* Takes entry `at` out of the cache, keeping the others in their order.
 * Under large_cache_lock. */
static void large_cache_remove(uint32_t at) {
    large_cache_bytes -= large_cache[at].pages * LC_PAGE_SIZE;
    large_cache_count--;
    for (uint32_t i = at; i < large_cache_count; i++) large_cache[i] = large_cache[i + 1];
}

/* Takes out of the cache a mapping for a request of `pages` pages: of the
 * entries of `pages` to LARGE_CACHE_FIT times as many, the one with the
 * fewest, and the newest of those of a size; an entry with no mapping when
 * none is in that range. Under large_cache_lock. */
static lc_large_cache_entry large_cache_take(size_t pages) {
    uint32_t best = UINT32_MAX;
    size_t best_pages = LARGE_CACHE_FIT * pages + 1;
    for (uint32_t i = large_cache_count; i-- > 0;) {
        size_t have = large_cache[i].pages;
        if (have >= pages && have < best_pages) {
            best = i;
            best_pages = have;
            if (have == pages) break;
        }
    }
    if (best == UINT32_MAX) return (lc_large_cache_entry){ .ptr = NULL, .pages = 0 };
    lc_large_cache_entry hit = large_cache[best];
    large_cache_remove(best);
    return hit;
}

/* Evicts the oldest entries of the cache into `out` until it holds at most
 * `entries` entries of at most `bytes` in all, and returns how many it
 * evicted, at most LARGE_CACHE_SIZE. The caller unmaps them once it has
 * released the lock (large_cache_unmap). Under large_cache_lock. */
static uint32_t large_cache_evict(uint32_t entries, size_t bytes, lc_large_cache_entry *out) {
    uint32_t evicted = 0;
    while (large_cache_count - evicted > entries || large_cache_bytes > bytes) {
        out[evicted] = large_cache[evicted];
        large_cache_bytes -= large_cache[evicted].pages * LC_PAGE_SIZE;
        evicted++;
    }
    if (evicted == 0) return 0;
    large_cache_count -= evicted;
    for (uint32_t i = 0; i < large_cache_count; i++) large_cache[i] = large_cache[i + evicted];
    return evicted;
}

/* Unmaps the `count` mappings of `list`, which large_cache_evict took out
 * of the cache, and returns the bytes of those it unmapped. With no heap
 * lock held. A munmap that fails leaves its mapping, which nothing points
 * to any more, as lc_heap_free always has for a large block. */
static size_t large_cache_unmap(const lc_large_cache_entry *list, uint32_t count) {
    size_t unmapped = 0;
    for (uint32_t i = 0; i < count; i++) {
        size_t bytes = list[i].pages * LC_PAGE_SIZE;
        if (heap_unmap(list[i].ptr, bytes) == 0) unmapped += bytes;
    }
    return unmapped;
}

/* Puts the mapping `block`, of `pages` pages and at most
 * LARGE_CACHE_ENTRY_MAX, into a cache that has no room for it, as the
 * newest entry: evicts the oldest entries until it has, releases
 * large_cache_lock, which the caller holds, and then unmaps what it
 * evicted. Out of line, for the list of what it evicts on its stack, which
 * the free of a mapping that fits does without. */
[[gnu::noinline]]
static void large_cache_put_evicting(uint8_t *block, size_t pages) {
    size_t bytes = pages * LC_PAGE_SIZE;
    lc_large_cache_entry evicted[LARGE_CACHE_SIZE];
    uint32_t count = large_cache_evict(LARGE_CACHE_SIZE - 1, LARGE_CACHE_BYTES_MAX - bytes, evicted);
    large_cache[large_cache_count++] = (lc_large_cache_entry){ .ptr = block, .pages = pages };
    large_cache_bytes += bytes;
    heap_lock_release(&large_cache_lock);
    (void)large_cache_unmap(evicted, count);
}

/* --- Thread-local heap lookup --- */

/* The calling thread's lc_tls_* slots, in its control block, which every
 * thread that may call this has from its first instruction: no system
 * call, and never NULL. */
void **lc_heap_tls_slots(void) {
    return lc_tcb_self()->tls_slots;
}

/* Put `local` on heap_mapped_locals. Caller holds heap_global_lock. */
static void heap_mapped_link(lc_heap_local *local) {
    local->prev_mapped = NULL;
    local->next_mapped = heap_mapped_locals;
    if (heap_mapped_locals != NULL) heap_mapped_locals->prev_mapped = local;
    heap_mapped_locals = local;
}

/* Take `local` off heap_mapped_locals, in a step of constant cost. Caller
 * holds heap_global_lock. */
static void heap_mapped_unlink(lc_heap_local *local) {
    if (local->prev_mapped != NULL) local->prev_mapped->next_mapped = local->next_mapped;
    else heap_mapped_locals = local->next_mapped;
    if (local->next_mapped != NULL) local->next_mapped->prev_mapped = local->prev_mapped;
    local->next_mapped = NULL;
    local->prev_mapped = NULL;
}

/* Make `local` a new local for the thread of `tcb`, with no page. */
static void heap_local_init(lc_heap_local *local, lc_tcb *tcb) {
    lc_bytes_fill(local, 0, sizeof(*local));
    local->tcb = tcb;
    local->purge_at = UINT64_MAX;   /* no reserve page */
}

/* A local in a mapping of its own: a spare one, or a new mapping; NULL
 * when that mmap fails. Takes heap_global_lock for the spare. */
static lc_heap_local *heap_mapped_take(void) {
    heap_lock_acquire(&heap_global_lock);
    lc_heap_local *local = heap_spare_locals;
    if (local != NULL) heap_spare_locals = local->next_mapped;
    (void)heap_global_unlock();
    if (local != NULL) return local;
    local = heap_map(sizeof(lc_heap_local));
    return local == MAP_FAILED ? NULL : local;
}

/*
 * The slow path of get_local: the calling thread's first allocation, or
 * its first since its local was released. The local goes in
 * heap_main_local for main, in the room carved beside the block for a
 * thread of lc_thread_create (heap_space), and otherwise in a mapping of
 * its own, which joins heap_mapped_locals and stays there, as for the
 * child of lc_kernel_clone with CLONE_SETTLS and a memory of its own,
 * whose `alive` nothing clears. NULL when that mapping fails. Only a
 * mapped local's start makes a system call, the mmap; no thread id is
 * asked for, as nothing is looked up by one. A child of lc_kernel_clone
 * that shares the memory has its local from the start.
 */
[[gnu::noinline, gnu::cold]]
static lc_heap_local *heap_local_start(void) {
    lc_tcb *tcb = lc_tcb_self();
    lc_heap_local *local;
    if (tcb == &lc_tcb_main) {
        local = &heap_main_local;
        heap_local_init(local, tcb);
    } else if (tcb->heap_space != NULL) {
        local = tcb->heap_space;
        heap_local_init(local, tcb);
    } else {
        local = heap_mapped_take();
        if (local == NULL) return NULL;
        heap_local_init(local, tcb);
        atomic_store_explicit(&local->alive, 1, memory_order_relaxed);
        heap_lock_acquire(&heap_global_lock);
        heap_mapped_link(local);
        (void)heap_global_unlock();
    }
    tcb->heap = local;
    return local;
}

/* The calling thread's local, started at its first call: NULL only when a
 * mapped local's mmap fails. */
static inline lc_heap_local *get_local(void) {
    lc_heap_local *local = heap_local_now();
    if (__builtin_expect(local != NULL, 1)) return local;
    return heap_local_start();
}

/* --- Segment lifecycle --- */

/* A segment whose last page has just gone back to it: off all_segments, so
 * that no allocation takes a page of it, and onto heap_unmapping, for
 * heap_global_unlock to unmap once it has released the lock. Caller holds
 * heap_global_lock. */
static void segment_retire(lc_heap_segment *seg) {
    lc_heap_segment **pp = &all_segments;
    while (*pp != NULL && *pp != seg) pp = &(*pp)->next;
    if (*pp == seg) *pp = seg->next;
    seg->next = heap_unmapping;
    heap_unmapping = seg;
    atomic_fetch_add_explicit(&heap_segments_in_flight, 1, memory_order_relaxed);
}

/* Unmap the segments of `list`, which heap_global_unlock took off
 * heap_unmapping, with no lock held. Returns those whose munmap failed, as
 * it can with ENOMEM at the limit on mappings, for the caller to put back
 * on all_segments under the lock, every page free, for an allocation to use
 * again, instead of leaving them mapped where nothing can reach them. */
static lc_heap_segment *segments_unmap(lc_heap_segment *list) {
    lc_heap_segment *failed = NULL;
    while (list != NULL) {
        lc_heap_segment *next = list->next;   /* read while it is mapped */
        if (heap_unmap(list, SEGMENT_SIZE) < 0) {
            list->next = failed;
            failed = list;
        } else {
            atomic_fetch_sub_explicit(&heap_segments_in_flight, 1, memory_order_release);
        }
        list = next;
    }
    return failed;
}

/* Return an emptied slab page to its segment, and retire the segment when
 * that was its last page in use. The page's memory has gone back to the
 * kernel (heap_advise) already, or was never used: once the page is free,
 * another thread may take it at once. Caller holds heap_global_lock, and
 * has taken the page off its owner's list and reserve, or off its
 * abandoned list. */
static void page_free_mark(lc_heap_page *page) {
    HEAP_CHECK_STATE(page->state == PAGE_OWNED || page->state == PAGE_RESERVE,
                     "lightc: heap page reclaimed twice\n");
    HEAP_CHECK_STATE(page->used_count == 0, "lightc: heap page reclaimed with a block in use\n");
    page->bucket = BUCKET_NONE;
    page->block_count = 0;
    page->used_count = 0;
    page->state = PAGE_FREE;
    atomic_store_explicit(&page->owner, NULL, memory_order_relaxed);
    page->next = NULL;
    page->prev = NULL;
    atomic_store_explicit(&page->remote_free_list, 0, memory_order_relaxed);
    stat_track_page_reclaim();
    HEAP_COUNT_PAGES(-1);

    lc_heap_segment *seg = (lc_heap_segment *)((uintptr_t)page->data_start & SEGMENT_ALIGN_MASK);
    seg->used_page_count--;
    if (seg->used_page_count == 0) segment_retire(seg);
}

/* An empty page that the holder of heap_global_lock has found and is to
 * give back: an abandoned page whose last block's free it applied, or a
 * page that an exit or the child of a fork orphans. It may be madvised
 * neither under the lock nor once it is free, so it waits on
 * heap_releasing, in state PAGE_RESERVE with no owner, for
 * heap_global_unlock. Its remote list may still hold the mark: no free can
 * come into it, as it has no block. Caller holds heap_global_lock and has
 * taken the page off every list. */
static void page_release_later(lc_heap_page *page) {
    HEAP_CHECK_STATE(page->used_count == 0, "lightc: heap page reclaimed with a block in use\n");
    page->state = PAGE_RESERVE;
    atomic_store_explicit(&page->owner, NULL, memory_order_relaxed);
    page->prev = NULL;
    page->next = heap_releasing;
    heap_releasing = page;
}

/* Give back the pages of `list`, linked through `next`: empty pages that
 * are the caller's own, or that no thread owns, on no list. Madvises each
 * with no lock held, then marks them free under heap_global_lock. */
static void pages_release(lc_heap_page *list) {
    for (lc_heap_page *page = list; page != NULL; page = page->next) heap_advise(page);
    heap_lock_acquire(&heap_global_lock);
    while (list != NULL) {
        lc_heap_page *next = list->next;
        page_free_mark(list);
        list = next;
    }
    heap_global_unlock();
}

/* A new segment, aligned to its size, with every page free, which the
 * caller links into all_segments under heap_global_lock. Mapped with no
 * lock held; NULL when mmap fails. */
[[gnu::cold]]
static lc_heap_segment *segment_map(void) {
    void *raw = heap_map(SEGMENT_SIZE * 2);
    if (raw == MAP_FAILED) return NULL;

    uintptr_t addr = (uintptr_t)raw;
    uintptr_t aligned = (addr + SEGMENT_SIZE - 1) & SEGMENT_ALIGN_MASK;

    if (aligned > addr)
        (void)heap_unmap((void *)addr, aligned - addr);

    uintptr_t seg_end = aligned + SEGMENT_SIZE;
    uintptr_t raw_end = addr + SEGMENT_SIZE * 2;
    if (seg_end < raw_end)
        (void)heap_unmap((void *)seg_end, raw_end - seg_end);

    lc_heap_segment *seg = (lc_heap_segment *)aligned;
    seg->next = NULL;
    seg->page_count = PAGES_PER_SEGMENT;
    seg->used_page_count = 0;

    uint8_t *data_base = segment_data_start(seg);
    for (uint32_t i = 0; i < PAGES_PER_SEGMENT; i++) {
        seg->pages[i].next = NULL;
        seg->pages[i].prev = NULL;
        seg->pages[i].data_start = data_base + i * ALLOC_PAGE_SIZE;
        seg->pages[i].bucket = BUCKET_NONE;
        seg->pages[i].block_count = 0;
        seg->pages[i].used_count = 0;
        seg->pages[i].state = PAGE_FREE;
        atomic_init(&seg->pages[i].remote_free_list, 0);
        atomic_init(&seg->pages[i].owner, NULL);
    }

    return seg;
}

/* Initialize a page for a bucket, owned by the thread of `owner`. Does NOT
 * add to any list. Caller holds heap_global_lock. */
static lc_heap_page *page_init_for_bucket(lc_heap_segment *seg, uint32_t page_idx,
                                          uint32_t bucket, lc_heap_local *owner) {
    lc_heap_page *page = &seg->pages[page_idx];
    size_t block_size = bucket_block_sizes[bucket];

    page->bucket = bucket;
    page->block_count = (uint16_t)(ALLOC_PAGE_SIZE / block_size);
    page->used_count = 0;
    page->state = PAGE_OWNED;
    atomic_store_explicit(&page->owner, owner, memory_order_relaxed);
    atomic_store_explicit(&page->remote_free_list, 0, memory_order_relaxed);
    HEAP_COUNT_PAGES(1);

    uint32_t words_needed = (page->block_count + 63) / 64;
    for (uint32_t i = 0; i < words_needed; i++)
        page->bitmap[i] = 0;

    uint32_t remainder = page->block_count % 64;
    if (remainder != 0)
        page->bitmap[words_needed - 1] = ~((1ULL << remainder) - 1);

    for (uint32_t i = words_needed; i < BITMAP_MAX_WORDS; i++)
        page->bitmap[i] = UINT64_MAX;

    return page;
}

/* A free page of a segment on all_segments, now owned by the thread of
 * `owner` for `bucket`, or NULL when every page of them is in use. Caller
 * holds heap_global_lock. */
static lc_heap_page *get_free_page(uint32_t bucket, lc_heap_local *owner) {
    for (lc_heap_segment *seg = all_segments; seg != NULL; seg = seg->next) {
        if (seg->used_page_count < seg->page_count) {
            for (uint32_t i = 0; i < seg->page_count; i++) {
                if (seg->pages[i].bucket == BUCKET_NONE) {
                    seg->used_page_count++;
                    return page_init_for_bucket(seg, i, bucket, owner);
                }
            }
        }
    }
    return NULL;
}

/* The page lists: a thread's lists of each class, local->pages and
 * local->full, and the abandoned lists, each doubly linked through `next`
 * and `prev`, so that a page leaves one in a step of constant cost. */
static void page_list_push(lc_heap_page **head, lc_heap_page *page) {
    page->prev = NULL;
    page->next = *head;
    if (*head != NULL) (*head)->prev = page;
    *head = page;
}

static void page_list_unlink(lc_heap_page **head, lc_heap_page *page) {
    if (page->prev != NULL) page->prev->next = page->next;
    else *head = page->next;
    if (page->next != NULL) page->next->prev = page->prev;
    page->next = NULL;
    page->prev = NULL;
}

/* --- The reserve and its purge (see Page states) --- */

/* Put `page`, empty and off its owner's list, in its class's reserve
 * (OWNED -> RESERVE), unless the reserve holds HEAP_RESERVE_MAX pages
 * already: false then. Its purge delay starts at the owner's operation
 * count now. Owner only; no lock. */
static bool reserve_add(lc_heap_local *local, lc_heap_page *page) {
    lc_heap_reserve_slot *slots = local->reserve[page->bucket];
    for (uint32_t i = 0; i < HEAP_RESERVE_MAX; i++) {
        if (slots[i].page != NULL) continue;
        page->state = PAGE_RESERVE;
        page->next = NULL;
        slots[i].page = page;
        slots[i].since = local->ops;
        uint64_t due = local->ops + LC_HEAP_PURGE_OPS;
        if (due < local->purge_at) local->purge_at = due;
        return true;
    }
    return false;
}

/* The newest reserve page of `bucket`, owned again (RESERVE -> OWNED), for
 * the caller to put at the head of its list, or NULL when the class's
 * reserve is empty. Every block of it is free, and its memory resident.
 * Owner only; no lock. */
static lc_heap_page *reserve_take(lc_heap_local *local, uint32_t bucket) {
    lc_heap_reserve_slot *slots = local->reserve[bucket];
    lc_heap_reserve_slot *newest = NULL;
    for (uint32_t i = 0; i < HEAP_RESERVE_MAX; i++)
        if (slots[i].page != NULL && (newest == NULL || slots[i].since > newest->since))
            newest = &slots[i];
    if (newest == NULL) return NULL;
    lc_heap_page *page = newest->page;
    newest->page = NULL;
    HEAP_CHECK_STATE(page->state == PAGE_RESERVE && page->used_count == 0,
                     "lightc: heap reserve page in use\n");
    page->state = PAGE_OWNED;
    return page;
}

/*
 * Release each reserve page of `local` whose purge delay has passed:
 * LC_HEAP_PURGE_OPS operations of its owner since it joined the reserve,
 * none of which took it back (RESERVE -> FREE, through pages_release). Then
 * purge_at is when the next one is due. heap_count_op calls it when the
 * count reaches purge_at; a page that reserve_take has taken since is not
 * there to release, and the call only sets purge_at again.
 */
[[gnu::cold, gnu::noinline]]
static void heap_purge(lc_heap_local *local) {
    lc_heap_page *due = NULL;
    uint64_t next = UINT64_MAX;
    for (uint32_t bucket = 0; bucket < BUCKET_COUNT; bucket++) {
        for (uint32_t i = 0; i < HEAP_RESERVE_MAX; i++) {
            lc_heap_reserve_slot *slot = &local->reserve[bucket][i];
            if (slot->page == NULL) continue;
            uint64_t at = slot->since + LC_HEAP_PURGE_OPS;
            if (local->ops >= at) {
                slot->page->next = due;
                due = slot->page;
                slot->page = NULL;
            } else if (at < next) {
                next = at;
            }
        }
    }
    local->purge_at = next;
    if (due != NULL) pages_release(due);
}

/* Count one allocation or free of the thread of `local`, and release the
 * reserve pages whose purge delay that ends: an add and a compare, and no
 * clock, which would cost a system call. */
static inline void heap_count_op(lc_heap_local *local) {
    if (__builtin_expect(++local->ops >= local->purge_at, 0)) heap_purge(local);
}

/*
 * After a same-thread free, put an emptied page in its class's reserve, or
 * give it back to its segment when the reserve is full, so the heap
 * footprint can shrink instead of growing monotonically.
 *
 * Safe because used_count == 0 means every block handed out from this page has
 * been freed-and-accounted: a pending remote free would still be counted (it is
 * only decremented on drain), so used_count == 0 implies the remote list is
 * empty too, and with no live blocks no other thread can push a new one. The
 * owner alone reaches this path, so unlinking from its own list, the reserve
 * and the madvise need no lock; only marking the page free takes
 * heap_global_lock, in pages_release.
 *
 * The head page of each bucket is kept, empty or not: it is where the next
 * allocation of the bucket looks first, so a loop that allocates and frees
 * a block while other pages of the bucket are full or in use does not
 * madvise-and-refault (or unmap/remap a whole segment) every iteration.
 * Keeping only a sole page did that whenever another page of the bucket
 * was full: the allocation took a fresh page, at the head, and the free
 * that emptied it gave it back (HEAP-reclaim-thrash's e2 case).
 *
 * Another page that empties goes to the reserve, which keeps it resident
 * for the next allocation of its class that finds every page of its list
 * full. So a batch that spills onto a second page, at the head, and frees
 * the full page first, which then empties where it is not the head, takes
 * that page back at its next spill, instead of faulting in a fresh one at
 * every round (HEAP-reclaim-thrash's batch case).
 */
static void maybe_reclaim_page(lc_heap_local *local, lc_heap_page *page) {
    if (page->used_count != 0) return;

    uint32_t bucket = page->bucket;
    if (local->pages[bucket] == page) return;  /* keep the head page */

    /* An empty page is on the list the walk looks at: one on the full list
     * is full, and the free that makes room in one moves it off. */
    HEAP_CHECK_STATE(page->state == PAGE_OWNED, "lightc: heap page emptied on its full list\n");
    page_list_unlink(&local->pages[bucket], page);
    if (reserve_add(local, page)) return;
    page->state = PAGE_RESERVE;   /* on its way back, out of the reserve */
    page->next = NULL;
    pages_release(page);
}

/* --- Full pages and the collect list (see Full pages and the collect list) --- */

/*
 * OWNED -> FULL: `page`, which the allocation walk found full once its
 * remote frees were drained, leaves the list the walk looks at for its
 * class's full list, armed (REMOTE_FULL) so that the next remote free into
 * it queues it on the collect list. A page whose word has REMOTE_QUEUING
 * still has a block on the collect list, or on its way there, from before
 * its owner's free moved it back: it goes unarmed, as that block will
 * bring it back. Returns the page the walk is
 * to look at next: the one after it, or the page itself when a remote free
 * came in since the drain, which the walk then drains and uses. Owner
 * only; the release orders the owner's write of page->owner before the
 * flag, for the remote free that takes it off.
 */
[[gnu::noinline]]
static lc_heap_page *page_to_full(lc_heap_local *local, lc_heap_page *page) {
    uintptr_t old = atomic_load_explicit(&page->remote_free_list, memory_order_relaxed);
    for (;;) {
        if (remote_list(old) != NULL) return page;
        if (old & REMOTE_QUEUING) break;
        if (atomic_compare_exchange_weak_explicit(&page->remote_free_list, &old, old | REMOTE_FULL,
                                                  memory_order_release, memory_order_relaxed))
            break;
    }
    lc_heap_page *next = page->next;
    page_list_unlink(&local->pages[page->bucket], page);
    page_list_push(&local->full[page->bucket], page);
    page->state = PAGE_FULL;
    return next;
}

/*
 * Put `page`, which has a free block now, at the head of its class's list,
 * where the next allocation of its class looks first: from the full list,
 * FULL -> OWNED, disarmed, or from further down the list. The head it
 * displaces goes through maybe_reclaim_page: an empty one goes to the
 * reserve, or back to its segment when the reserve is full, as any other
 * emptied page does. Kept in the list, it would stay empty there for good,
 * as no free can come into it, and freeing every block of a class in the
 * order it was allocated, or the reverse, would keep every page it had
 * used. Each step is of constant cost: the lists are doubly linked. Owner
 * only.
 */
static void page_to_head(lc_heap_local *local, lc_heap_page *page) {
    uint32_t bucket = page->bucket;
    lc_heap_page **head = &local->pages[bucket];
    if (page->state == PAGE_FULL) {
        page_list_unlink(&local->full[bucket], page);
        /* A remote free may have taken the flag off already, to queue the
         * page: its block then finds the page here. */
        atomic_fetch_and_explicit(&page->remote_free_list, ~REMOTE_FULL, memory_order_relaxed);
        page->state = PAGE_OWNED;
    } else {
        if (*head == page) return;
        page_list_unlink(head, page);
    }
    lc_heap_page *displaced = *head;
    page_list_push(head, page);
    if (displaced != NULL) maybe_reclaim_page(local, displaced);
}

/* Take a collected block's page's REMOTE_QUEUING off, and drain its
 * remote list, in one atomic: a free into the page from now on pushes onto
 * the list, or, once the page is full and armed again, queues it again.
 * Owner only. */
static void collect_page(lc_heap_page *page) {
    drain_list(page, remote_list(atomic_fetch_and_explicit(&page->remote_free_list,
                                                           REMOTE_FLAGS & ~REMOTE_QUEUING,
                                                           memory_order_acquire)));
}

/*
 * Apply the frees that remote frees into full pages queued on `local`'s
 * collect list: for each block, drain its page's remote list and take its
 * REMOTE_QUEUING off (collect_page), free the block into the bitmap, and
 * put the page at the head of its class's list (page_to_head), or, if a
 * free of the owner's has moved it back already, reclaim it if that
 * emptied it. A page that empties so leaves the full list as any other: at
 * the head it is kept, and the next page this puts there displaces it to
 * the reserve. Each block is of a page of the owner's, OWNED or FULL: its
 * bit is set until this applies it, so the page is in use. Owner only; the
 * acquire takes the blocks' links and the pushes onto their pages' lists
 * before them.
 */
[[gnu::noinline]]
static void heap_collect(lc_heap_local *local) {
    lc_free_node *list = atomic_exchange_explicit(&local->collect, NULL, memory_order_acquire);
    while (list != NULL) {
        lc_free_node *next = list->next;   /* the bitmap free may reuse the block */
        lc_heap_page *page = page_from_pointer(list);
        HEAP_COUNT_VISIT();
        HEAP_CHECK_STATE((page->state == PAGE_FULL || page->state == PAGE_OWNED) &&
                         atomic_load_explicit(&page->owner, memory_order_relaxed) == local,
                         "lightc: heap block queued on a collect list not its page's owner's\n");
        collect_page(page);
        bitmap_free_block(page, list);
        if (page->state == PAGE_FULL) page_to_head(local, page);
        else maybe_reclaim_page(local, page);
        list = next;
    }
}

/* For a thread's exit: apply the blocks on `local`'s collect list, taking
 * each page's REMOTE_QUEUING off, and leave the pages where they are, for
 * the exit to sort. */
static void collect_at_exit(lc_heap_local *local) {
    lc_free_node *list = atomic_exchange_explicit(&local->collect, NULL, memory_order_acquire);
    while (list != NULL) {
        lc_free_node *next = list->next;
        lc_heap_page *page = page_from_pointer(list);
        collect_page(page);
        bitmap_free_block(page, list);
        list = next;
    }
}

/* For a thread's exit: wait until no remote free is queuing `page`
 * (REMOTE_QUEUING), collecting meanwhile, as the flag goes only once the
 * block is collected, then take REMOTE_FULL off it, so that no free into
 * it queues it again. Once its pages are all disarmed so, no free is
 * pushing onto the collect list, or can start to. The wait is for a remote
 * free's few steps between its swap of the flags and its push. Owner
 * only, with no lock held. */
static void page_disarm(lc_heap_local *local, lc_heap_page *page) {
    uintptr_t old = atomic_load_explicit(&page->remote_free_list, memory_order_acquire);
    for (;;) {
        if (old & REMOTE_QUEUING) {
            collect_at_exit(local);
            heap_spin_pause();
            old = atomic_load_explicit(&page->remote_free_list, memory_order_acquire);
            continue;
        }
        if (!(old & REMOTE_FULL)) return;
        if (atomic_compare_exchange_weak_explicit(&page->remote_free_list, &old, old & ~REMOTE_FULL,
                                                  memory_order_acquire, memory_order_acquire))
            return;
    }
}

/* --- The pages of threads that have exited --- */

/* Whether `page` has a real share of its blocks free, at least a quarter,
 * which makes it worth adopting. Every class has at least 16 blocks a page,
 * so a page with one block in use always has room. */
static bool page_has_room(const lc_heap_page *page) {
    return (uint32_t)(page->block_count - page->used_count) >= (uint32_t)page->block_count / 4;
}

/* The abandoned list `page` belongs on, by its free blocks now. Caller holds
 * heap_global_lock. */
static lc_heap_page **abandoned_list(const lc_heap_page *page) {
    return page_has_room(page) ? &abandoned_room[page->bucket] : &abandoned_full[page->bucket];
}

/* OWNED or FULL -> ABANDONED: the owner is exiting and `page` still holds
 * a block, and its remote word is the mark. Caller holds heap_global_lock,
 * and has unlinked the page from its owner's list. */
static void page_abandon(lc_heap_page *page) {
    HEAP_CHECK_STATE(page->state == PAGE_OWNED || page->state == PAGE_FULL,
                     "lightc: heap page abandoned twice\n");
    page->state = PAGE_ABANDONED;
    atomic_store_explicit(&page->owner, NULL, memory_order_relaxed);
    page_list_push(abandoned_list(page), page);
}

/*
 * ABANDONED -> OWNED: an abandoned page of `bucket` with room, now owned by
 * the thread of `owner`, or NULL when there is none. Caller holds
 * heap_global_lock and links the page into its own list. Clearing the mark
 * makes later frees of other threads push onto the page's remote list
 * again, for its new owner to drain, and the same exchange takes the
 * page's orphan list, whose blocks are freed here; a free that saw the
 * mark before and went to orphan_frees is pushed there by orphan_apply.
 */
static lc_heap_page *page_adopt(uint32_t bucket, lc_heap_local *owner) {
    lc_heap_page *page = abandoned_room[bucket];
    if (page == NULL) return NULL;
    page_list_unlink(&abandoned_room[bucket], page);
    page->state = PAGE_OWNED;
    atomic_store_explicit(&page->owner, owner, memory_order_relaxed);
    drain_list(page, remote_list(atomic_exchange_explicit(&page->remote_free_list, 0,
                                                          memory_order_acquire)));
    return page;
}

/*
 * Apply the free of `node`, a block of a page that was abandoned when its
 * free saw the mark. Caller holds heap_global_lock. The block still counts
 * in its page, so the page is in use. Abandoned still, the page gets the
 * block's bit cleared here, and the page's orphan list taken, with
 * REMOTE_ORPHANED, and freed too; it moves to the room list once it has
 * room, and goes back to its segment when that left it empty, through
 * heap_releasing, as it may not be madvised under the lock. Adopted since,
 * it gets the block freed as another thread's free would be
 * (remote_free_push), for its owner to drain or collect; an owned page's
 * word never holds the mark.
 */
static void orphan_apply(lc_free_node *node) {
    lc_heap_page *page = page_from_pointer(node);
    if (page->state == PAGE_ABANDONED) {
        lc_heap_page **list = abandoned_list(page);
        bitmap_free_block(page, node);
        if (atomic_load_explicit(&page->remote_free_list, memory_order_relaxed) != PAGE_ABANDONED_MARK)
            drain_list(page, remote_list(atomic_exchange_explicit(&page->remote_free_list,
                                                                  PAGE_ABANDONED_MARK,
                                                                  memory_order_acquire)));
        if (page->used_count == 0) {
            page_list_unlink(list, page);
            page_release_later(page);
        } else if (abandoned_list(page) != list) {
            page_list_unlink(list, page);
            page_list_push(abandoned_list(page), page);
        }
        return;
    }
    HEAP_CHECK_STATE(page->state == PAGE_OWNED || page->state == PAGE_FULL,
                     "lightc: heap block freed into a free page\n");
    if (!remote_free_push(page, node, atomic_load_explicit(&page->remote_free_list, memory_order_relaxed)))
        HEAP_CHECK_STATE(false, "lightc: heap page owned and abandoned at once\n");
}

/* Apply every free on orphan_frees. Caller holds heap_global_lock, which
 * makes it the one thread that takes the list. */
static void orphan_collect(void) {
    if (atomic_load_explicit(&orphan_frees, memory_order_relaxed) == NULL) return;
    lc_free_node *list = atomic_exchange_explicit(&orphan_frees, NULL, memory_order_acquire);
    while (list != NULL) {
        lc_free_node *next = list->next;   /* orphan_apply may reuse the block's first word */
        orphan_apply(list);
        list = next;
    }
}

/*
 * Release heap_global_lock, having applied the orphan frees, and apply any
 * that a thread pushed meanwhile because it found the lock taken. Before
 * the release it takes heap_releasing and heap_unmapping, what the holder
 * left to do with no lock held: after it, it madvises those pages and
 * unmaps those segments, then takes the lock again to mark the pages free
 * and to put back a segment whose munmap failed, and goes round again,
 * until a release leaves nothing to do. So a page that a holder of the lock
 * gives back is back, and its segment unmapped, by the time the holder
 * returns from this, and no system call is made under the lock. Returns
 * how many pages it gave back so, for lc_heap_collect to count.
 *
 * The check after the release and the retry after a push in orphan_free
 * are the two halves of a store-buffer pattern: a pusher stores to
 * orphan_frees and then reads the lock (its try-acquire), and a holder
 * stores to the lock (its release) and then reads orphan_frees. Without a
 * fence between each store and the read after it, both reads may miss the
 * other's store, on x86_64 too, where a store can wait in the store buffer
 * past a later load, and on aarch64, where nothing orders a plain load
 * after a release store. The pusher would then see the lock still taken
 * and leave, and the holder would see the list empty and leave, and the
 * free would wait for some later holder. The two seq_cst fences forbid
 * that: of the two fences, the one later in their total order makes its
 * thread's read see the other thread's store. So either the holder finds
 * the block, or the pusher finds the lock released, or held by a later
 * holder, which then does the same check when it releases. The work
 * between the fence and the read does not change that: when it takes the
 * lock again, the next round applies what was pushed.
 */
static size_t heap_global_unlock(void) {
    size_t released = 0;
    for (;;) {
        orphan_collect();
        lc_heap_page *pages = heap_releasing;
        lc_heap_segment *segments = heap_unmapping;
        heap_releasing = NULL;
        heap_unmapping = NULL;
        heap_lock_release(&heap_global_lock);
        atomic_thread_fence(memory_order_seq_cst);
        lc_heap_segment *failed = segments_unmap(segments);
        for (lc_heap_page *page = pages; page != NULL; page = page->next) heap_advise(page);
        if (pages != NULL || failed != NULL) {
            heap_lock_acquire(&heap_global_lock);
            while (failed != NULL) {
                lc_heap_segment *next = failed->next;
                failed->next = all_segments;
                all_segments = failed;
                atomic_fetch_sub_explicit(&heap_segments_in_flight, 1, memory_order_relaxed);
                failed = next;
            }
            while (pages != NULL) {
                lc_heap_page *next = pages->next;
                page_free_mark(pages);   /* may retire its segment, for the next round */
                released++;
                pages = next;
            }
            continue;
        }
        if (atomic_load_explicit(&orphan_frees, memory_order_relaxed) == NULL) return released;
        if (!heap_lock_try(&heap_global_lock)) return released;
    }
}

/*
 * Queue `node`, a block of an abandoned page whose free set
 * REMOTE_ORPHANED on it, on orphan_frees, with no lock, and, when the list
 * was empty before the push, try heap_global_lock, which applies the whole
 * list as it is released (heap_global_unlock), and with each block its
 * page's orphan list. A push onto a list that held a block returns at
 * once: the free that pushed the first of them tries the lock after its
 * push, and either takes it and applies the list, this block too, or found
 * it taken, and then the holder applies the list by the time it has
 * released the lock (see heap_global_unlock). The block is still in use
 * until applied, so the push touches only the block and the list head.
 */
static void orphan_free(lc_free_node *node) {
    lc_free_node *old_head = atomic_load_explicit(&orphan_frees, memory_order_relaxed);
    do {
        node->next = old_head;
#ifdef LC_FAULTINJECT
        lc_chaos_point();   /* as in remote_free_push */
#endif
    } while (!atomic_compare_exchange_weak_explicit(&orphan_frees, &old_head, node,
                                                    memory_order_release, memory_order_relaxed));
    if (old_head != NULL) return;
    atomic_thread_fence(memory_order_seq_cst);   /* see heap_global_unlock */
    if (heap_lock_try(&heap_global_lock)) heap_global_unlock();
}

/* remote_free when the page's word, `word` as loaded, is the mark or
 * REMOTE_FULL. Into an abandoned page whose word is just the mark, with no
 * orphan free queued, when heap_global_lock looks free, the free takes the
 * lock and applies itself: a thread that frees alone into an exited
 * thread's pages so takes no list. Else it pushes (see Orphan frees). */
[[gnu::noinline]]
static void remote_free_flagged(lc_heap_page *page, lc_heap_header *header, uintptr_t word) {
    if (word == PAGE_ABANDONED_MARK
        && atomic_load_explicit(&orphan_frees, memory_order_relaxed) == NULL
        && heap_lock_looks_free(&heap_global_lock) && heap_lock_try(&heap_global_lock)) {
        orphan_apply((lc_free_node *)header);
        heap_global_unlock();
        return;
    }
    if (!remote_free_push(page, header, word)) orphan_free((lc_free_node *)header);
}

/* A block freed by a thread that is not its page's owner: pushed onto its
 * page's remote-free list. The loop here is the push of a page that is
 * neither abandoned nor armed, as tight as the push was before the flags,
 * as threads that free into the same page at once retry their CAS on its
 * word; a word with either flag goes to remote_free_flagged, as does a
 * failed CAS that loads one. */
static void remote_free(lc_heap_page *page, lc_heap_header *header) {
    lc_free_node *node = (lc_free_node *)header;
    uintptr_t old = atomic_load_explicit(&page->remote_free_list, memory_order_relaxed);
    for (;;) {
        if (__builtin_expect(old & (PAGE_ABANDONED_MARK | REMOTE_FULL), 0)) {
            remote_free_flagged(page, header, old);
            return;
        }
#ifdef LC_FAULTINJECT
        lc_chaos_point();   /* as in remote_free_push */
#endif
        node->next = remote_list(old);
        if (atomic_compare_exchange_weak_explicit(&page->remote_free_list, &old,
                                                  (uintptr_t)node | (old & REMOTE_FLAGS),
                                                  memory_order_release, memory_order_relaxed))
            return;
    }
}

/*
 * OWNED or FULL -> ABANDONED, or FREE when it is empty: `page`, whose
 * owner is gone, swaps its remote word for the mark and frees what its
 * list held, so that every later free of one of its blocks is an orphan
 * free, then goes back to its segment if that left it empty, through
 * heap_releasing, or onto an abandoned list. The flags the word held go
 * with it: the exit has disarmed the page, and in the child of a fork no
 * free of the parent's is left to queue it. Caller holds heap_global_lock
 * and has taken the page out of its owner's lists, or has no list to take
 * it out of.
 */
static void page_orphan(lc_heap_page *page) {
    drain_list(page, remote_list(atomic_exchange_explicit(&page->remote_free_list, PAGE_ABANDONED_MARK,
                                                          memory_order_acquire)));
    if (page->used_count == 0) {
        page_release_later(page);
        return;
    }
    page_abandon(page);
}

/* Unmap `local`, a mapped local off heap_mapped_locals that no page names,
 * with no lock held; when munmap fails, as it can with ENOMEM at the limit
 * on mappings, keep it on heap_spare_locals for the next mapped local. */
static void heap_mapped_unmap(lc_heap_local *local) {
    if (heap_unmap(local, sizeof(lc_heap_local)) == 0) return;
    heap_lock_acquire(&heap_global_lock);
    local->next_mapped = heap_spare_locals;
    heap_spare_locals = local;
    (void)heap_global_unlock();
}

/*
 * Give back the pages of `local`, whose thread runs on it no more: it has
 * reached its exit, or ended without one, as a thread that made its own
 * SYS_exit or a child of lc_kernel_clone that execed, and no other thread
 * runs on it meanwhile. It drains the remote frees of every page of the
 * local and madvises the pages that are then empty, and its reserve
 * pages, without a lock, as the owner would. Under heap_global_lock, it
 * returns those to their segments, swaps the remote list of each other
 * page for the mark, frees what it held, and abandons the page for an
 * allocation of another thread to adopt, then applies the orphan frees;
 * heap_global_unlock then madvises a page that the swap emptied, and
 * unmaps a segment that is all free, with the lock released. No page
 * names the local after that, so its storage may be used again; with
 * `spare`, it goes on heap_spare_locals under the lock, and the caller
 * must not touch it after. Returns the pages it gave back to their
 * segments. A free of another thread's may still be on its way to the
 * local's collect list, and the local is not given up until it is there
 * (page_disarm): no orphan free waits for an exit, as heap_global_unlock
 * says.
 */
static size_t heap_local_give_back(lc_heap_local *local, bool spare) {
    /* No free of another thread may push onto the collect list once this
     * has returned, as the local goes: disarm every page, which waits out
     * and applies a block that a free is queuing, then apply what the list
     * still holds. Its blocks' pages are on the lists below. */
    for (uint32_t bucket = 0; bucket < BUCKET_COUNT; bucket++) {
        for (lc_heap_page *page = local->pages[bucket]; page != NULL; page = page->next)
            page_disarm(local, page);
        for (lc_heap_page *page = local->full[bucket]; page != NULL; page = page->next)
            page_disarm(local, page);
    }
    collect_at_exit(local);

    /* As the owner still, without a lock: drain each page of both lists,
     * and sort it. No thread can free into a page that is empty, so its
     * memory can go back before the lock. */
    lc_heap_page *empty = NULL, *held = NULL;
    size_t given = 0;
    for (uint32_t bucket = 0; bucket < BUCKET_COUNT; bucket++) {
        for (int full = 0; full < 2; full++) {
            lc_heap_page *page = full ? local->full[bucket] : local->pages[bucket];
            if (full) local->full[bucket] = NULL;
            else local->pages[bucket] = NULL;
            while (page != NULL) {
                lc_heap_page *next = page->next;
                drain_remote_frees(page);
                page->prev = NULL;
                page->state = PAGE_OWNED;   /* off the full list too */
                if (page->used_count == 0) {
                    heap_advise(page);
                    page->next = empty;
                    empty = page;
                } else {
                    page->next = held;
                    held = page;
                }
                page = next;
            }
        }
        lc_heap_page *page;
        for (uint32_t i = 0; i < HEAP_RESERVE_MAX; i++) {
            page = local->reserve[bucket][i].page;
            if (page == NULL) continue;
            local->reserve[bucket][i].page = NULL;
            heap_advise(page);
            page->next = empty;
            empty = page;
        }
    }
    local->purge_at = UINT64_MAX;

    /* A free of another thread can still push into a held page after its
     * drain above, until the exchange below swaps in the mark: the exchange
     * returns those blocks, and every later free of the page is an orphan
     * free. A page they empty goes back to its segment instead. */
    heap_lock_acquire(&heap_global_lock);
    while (empty != NULL) {
        lc_heap_page *next = empty->next;
        page_free_mark(empty);
        given++;
        empty = next;
    }
    while (held != NULL) {
        lc_heap_page *next = held->next;
        page_orphan(held);
        held = next;
    }
    if (spare) {
        local->next_mapped = heap_spare_locals;
        heap_spare_locals = local;
    }
    return given + heap_global_unlock();
}

/*
 * Give back the heap state of the thread whose control block is `tcb`:
 * the thread's own, as it exits, through lc_heap_thread_exit, or the one
 * that the join of a thread of lc_thread_create finds left in the dead
 * thread's block, as one that made its own SYS_exit leaves it, once the
 * kernel has cleared its `alive` (src/thread.c). Its pages go back
 * (heap_local_give_back), and the block's pointer goes back to NULL. A
 * local in the room beside the block goes with the block; a mapped one
 * stays on heap_mapped_locals, with no page, until the kernel clears its
 * `alive`, as for a child of lc_kernel_clone that shares the memory, whose
 * exit comes after this, or never, in a process of its own. A block with
 * no local has nothing to give back.
 */
void lc_heap_local_release(lc_tcb *tcb) {
    lc_heap_local *local = tcb->heap;
    if (local == NULL) return;
    (void)heap_local_give_back(local, false);
    tcb->heap = NULL;
}

/*
 * The dead children's locals: each local on heap_mapped_locals whose
 * `alive` the kernel has cleared, as its child of lc_kernel_clone exited
 * or execed, taken off the list and returned, linked through next_mapped,
 * for heap_dead_give_back. The child runs no more, and touches none of
 * its pages: the kernel clears the word in the shared memory after the
 * child's last instruction there, and the acquire orders the child's
 * stores to its local and pages before what the caller does with them.
 * The walk is of the list, whose length is the number of such children
 * alive or dead and not taken yet. Caller holds heap_global_lock.
 */
static lc_heap_local *heap_dead_take(void) {
    lc_heap_local *dead = NULL;
    lc_heap_local *local = heap_mapped_locals;
    while (local != NULL) {
        lc_heap_local *next = local->next_mapped;
        if (atomic_load_explicit(&local->alive, memory_order_acquire) == 0) {
            heap_mapped_unlink(local);
            local->next_mapped = dead;
            dead = local;
        }
        local = next;
    }
    return dead;
}

/* Give back each local of `dead`, as heap_dead_take returned them: its
 * pages, its collect list and its reserve, as the child's exit would have
 * (heap_local_give_back), and the local to heap_spare_locals. The pages
 * of one that the child gave back when its function returned are already
 * back. Returns the pages given back. No lock held. */
static size_t heap_dead_give_back(lc_heap_local *dead) {
    size_t given = 0;
    while (dead != NULL) {
        lc_heap_local *next = dead->next_mapped;
        given += heap_local_give_back(dead, true);
        dead = next;
    }
    return given;
}

/*
 * For lc_kernel_clone with CLONE_VM, for a child with a control block of its
 * own (without CLONE_VFORK, or with a CLONE_SETTLS the caller asks for), in
 * the caller, before the clone (src/process.c): the local of the child whose
 * control block `tls` installs, in a mapping of its own, on
 * heap_mapped_locals and in the block, so that the child runs on it from its
 * first instruction. Returns its `alive`, 1, for the clone's
 * CLONE_CHILD_CLEARTID, or NULL when its mmap fails. The caller stores 0
 * there when the clone fails, and the local is then a dead child's. First it
 * gives back the locals of children that have died since the last walk
 * (heap_dead_take), which makes one of them this one's, so that children
 * cloned one after another each find the last one's: the mapping count stays
 * at the number of children alive at once.
 */
int32_t *lc_heap_clone_child(void *tls) {
    lc_tcb *tcb = lc_tcb_of_thread_pointer(tls);
    heap_lock_acquire(&heap_global_lock);
    lc_heap_local *dead = heap_dead_take();
    (void)heap_global_unlock();
    (void)heap_dead_give_back(dead);
    lc_heap_local *local = heap_mapped_take();
    if (local == NULL) return NULL;
    heap_local_init(local, tcb);
    atomic_store_explicit(&local->alive, 1, memory_order_relaxed);
    heap_lock_acquire(&heap_global_lock);
    heap_mapped_link(local);
    (void)heap_global_unlock();
    tcb->heap = local;
    return (int32_t *)&local->alive;
}

/*
 * The calling thread's release (lc_heap_local_release), for its exit: the
 * thread entry of thread.c calls this after the thread's function and TLS
 * destructors have returned, as the thread's last heap call before
 * SYS_exit, and src/process.c in the child of lc_kernel_clone that shares
 * the memory, after its function. A heap call after it starts a local
 * again, which the join of a thread of lc_thread_create gives back.
 */
void lc_heap_thread_exit(void) {
    lc_heap_local_release(lc_tcb_self());
}

/* --- Fork --- */

/*
 * The fork hooks. src/process.c calls them around the clone of
 * lc_kernel_fork, and of lc_kernel_clone without CLONE_VM, whose child has
 * a copy of the parent's memory and one thread, the one that made the
 * clone: lc_heap_fork_prepare just before the clone; lc_heap_fork_parent
 * just after it in the parent, whether it made a child or failed; and
 * lc_heap_fork_child in the child before anything else, which for
 * lc_kernel_clone is on the child's stack, before its fn. process.c names
 * them as weak references, so a program that never allocates links no
 * heap.o for them, and then none runs.
 *
 * lc_heap_fork_prepare takes the two locks in their order, waiting for
 * any thread that holds one to release it, so that the child's copy has
 * none held by a thread it does not have, and the state under each is
 * whole; and it keeps them only once no segment is in flight
 * (heap_segments_in_flight), mapped by a thread that has not linked it yet
 * or unlinked by one that has not unmapped it yet, which the child would
 * keep mapped with nothing to reach it. lc_heap_fork_parent releases them,
 * heap_global_lock last and through heap_global_unlock, so that a free
 * that another thread parked on orphan_frees while the fork held that lock
 * is applied by the time the hook returns. lc_heap_fork_child, in a
 * process of one thread, keeps the forking thread's local, and its pages,
 * its reserve pages too, which the child's thread finds through its copy
 * of the forking thread's control block, at the same address: a page
 * names its owner by the local's address, which is the same in the child,
 * so nothing is renamed and no thread id is asked for. It orphans the
 * pages of every other thread, as each one's exit would, so that their
 * blocks stay valid and an allocation of the child can adopt them, and
 * gives back their reserve pages; takes the other mapped locals off
 * heap_mapped_locals; and then releases the locks it inherited held, as
 * the parent does, and unmaps those locals. The others' locals in their
 * threads' stack mappings, and the mappings, stay in the child, which has
 * no thread to join for them, as before. The pages it gives back are
 * madvised and the segments it empties unmapped once heap_global_lock is
 * released, as anywhere else: it makes no system call with the locks
 * held.
 *
 * None of this is async-signal-safe: a signal handler that forks while its
 * thread is in a heap call waits for ever on the lock that call holds, or
 * on the segment that call has in flight.
 */

void lc_heap_fork_prepare(void) {
    for (;;) {
        while (atomic_load_explicit(&heap_segments_in_flight, memory_order_acquire) != 0) {
            /* a mmap or munmap of another thread, with no lock held */
        }
        heap_lock_acquire(&heap_global_lock);
        /* Only a holder of heap_global_lock puts a segment in flight. */
        if (atomic_load_explicit(&heap_segments_in_flight, memory_order_relaxed) == 0) break;
        heap_global_unlock();
    }
    heap_lock_acquire(&large_cache_lock);
}

/* The wake of a thread that slept on large_cache_lock while the fork held
 * it comes once no lock is held, after heap_global_unlock. */
void lc_heap_fork_parent(void) {
    bool cache_owed = heap_lock_release_quiet(&large_cache_lock);
    heap_global_unlock();
    if (cache_owed) heap_lock_wake(&large_cache_lock);
}

/*
 * The collect lists of the threads the child does not have: each block on
 * one is of a page of that thread's, freed in the parent, and is applied
 * here, before fork_child_pages orphans its page, which then goes back if
 * it is empty. A block on a collect list keeps REMOTE_QUEUING on its page,
 * which keeps its owner from giving the page up, so each such list is found
 * through the owner of a page that is owned or full. The forking thread's
 * list stays, for its next collect (fork_child_requeue). Holds every lock,
 * in a process of one thread.
 */
static void fork_child_collect(lc_heap_local *own) {
    for (lc_heap_segment *seg = all_segments; seg != NULL; seg = seg->next) {
        for (uint32_t i = 0; i < seg->page_count; i++) {
            lc_heap_page *page = &seg->pages[i];
            if (page->state != PAGE_OWNED && page->state != PAGE_FULL) continue;
            lc_heap_local *owner = atomic_load_explicit(&page->owner, memory_order_relaxed);
            if (owner == NULL || owner == own) continue;
            lc_free_node *list = atomic_exchange_explicit(&owner->collect, NULL, memory_order_relaxed);
            while (list != NULL) {
                lc_free_node *next = list->next;
                bitmap_free_block(page_from_pointer(list), list);
                list = next;
            }
        }
    }
}

/*
 * A page that the forking thread keeps in the child. A remote free of
 * another thread of the parent's that was queuing it at the clone is not
 * in the child, and its block may never come: so the page loses
 * REMOTE_QUEUING, which fork_child_requeue puts back on a page whose block
 * did come, and a full page that is not armed goes back on the list the
 * walk looks at, which files it again. A block that did come finds it
 * there (heap_collect). Holds every lock, in a process of one thread.
 */
static void fork_child_own_page(lc_heap_local *own, lc_heap_page *page) {
    uintptr_t word = atomic_fetch_and_explicit(&page->remote_free_list, ~REMOTE_QUEUING,
                                               memory_order_relaxed);
    if (page->state == PAGE_FULL && !(word & REMOTE_FULL)) {
        page_list_unlink(&own->full[page->bucket], page);
        page_list_push(&own->pages[page->bucket], page);
        page->state = PAGE_OWNED;
    }
}

/*
 * The child's pages. With `own`, the forking thread's local, each owned,
 * full or reserve page whose owner is `own` stays the forking thread's
 * (fork_child_own_page); each other owned or
 * full page belongs to a thread that the child does not have, and is
 * orphaned (page_orphan), and each other reserve page, which is empty,
 * goes onto heap_releasing, to go back to its segment once the child
 * releases heap_global_lock. It walks the segments rather than the
 * other locals' lists and reserves, so it also finds a page that a thread
 * had taken off its list when the fork came: one that it was giving back,
 * or that a holder of the lock had taken off heap_releasing to madvise, a
 * fresh one it had not linked yet, or one that its exit had sorted before
 * taking the lock. The forking thread was in no heap call, so each of its
 * pages is on its lists or in its reserve. Abandoned and free pages stay as
 * they are. No segment is unmapped meanwhile, as that waits for the
 * release. Holds every lock, in a process of one thread, so the orders of
 * the atomics do not matter.
 */
static void fork_child_pages(lc_heap_local *own) {
    for (lc_heap_segment *seg = all_segments; seg != NULL; seg = seg->next) {
        for (uint32_t i = 0; i < seg->page_count; i++) {
            lc_heap_page *page = &seg->pages[i];
            if (page->state != PAGE_OWNED && page->state != PAGE_FULL && page->state != PAGE_RESERVE)
                continue;
            if (own != NULL && atomic_load_explicit(&page->owner, memory_order_relaxed) == own) {
                fork_child_own_page(own, page);
                continue;
            }
            if (page->state == PAGE_RESERVE) page_release_later(page);
            else page_orphan(page);
        }
    }
}

/*
 * The forking thread's collect list, in the child: each page with a block
 * on it gets REMOTE_QUEUING back, which fork_child_own_page took off every
 * page of the thread's, as the flag is to go only as the block is
 * collected. The list is the parent's at the clone, whole: a push is one
 * atomic. Holds every lock, in a process of one thread.
 */
static void fork_child_requeue(lc_heap_local *own) {
    for (lc_free_node *node = atomic_load_explicit(&own->collect, memory_order_relaxed); node != NULL;
         node = node->next)
        atomic_fetch_or_explicit(&page_from_pointer(node)->remote_free_list, REMOTE_QUEUING,
                                 memory_order_relaxed);
}

/*
 * The orphan lists of the child's abandoned pages: a free of the parent's
 * that set REMOTE_ORPHANED on one may not be in the child, and with it the
 * block whose apply would take the list, so each list is applied here, and
 * the flag taken off. A page that empties goes back. Holds every lock, in
 * a process of one thread.
 */
static void fork_child_orphans(void) {
    for (uint32_t bucket = 0; bucket < BUCKET_COUNT; bucket++) {
        for (int full = 0; full < 2; full++) {
            lc_heap_page **list = full ? &abandoned_full[bucket] : &abandoned_room[bucket];
            lc_heap_page *page = *list;
            while (page != NULL) {
                lc_heap_page *next = page->next;
                uintptr_t word = atomic_exchange_explicit(&page->remote_free_list, PAGE_ABANDONED_MARK,
                                                          memory_order_relaxed);
                drain_list(page, remote_list(word));
                if (page->used_count == 0) {
                    page_list_unlink(list, page);
                    page_release_later(page);
                } else if (abandoned_list(page) != list) {
                    page_list_unlink(list, page);
                    page_list_push(abandoned_list(page), page);
                }
                page = next;
            }
        }
    }
}

/*
 * The child's mapped locals: only `own`, the forking thread's local, stays
 * on heap_mapped_locals, if it is one, with its `alive` as the parent had
 * it, which nothing clears in the child's copy. Each other belongs to a
 * thread the child does not have, whose pages fork_child_pages has
 * orphaned, alive or dead in the parent: they are returned, linked
 * through `next_mapped`, for the caller to unmap once it has released the
 * locks (heap_mapped_unmap). Holds every lock.
 */
static lc_heap_local *fork_child_mapped(lc_heap_local *own) {
    lc_heap_local *others = NULL;
    lc_heap_local *local = heap_mapped_locals;
    heap_mapped_locals = NULL;
    while (local != NULL) {
        lc_heap_local *next = local->next_mapped;
        if (local == own) {
            local->next_mapped = NULL;
            local->prev_mapped = NULL;
            heap_mapped_locals = local;
        } else {
            local->next_mapped = others;
            others = local;
        }
        local = next;
    }
    return others;
}

void lc_heap_fork_child(void) {
    /* The child's thread runs on its copy of the forking thread's block,
     * and so on its local, or on none when the forking thread had none, as
     * when it never allocated or the clone gave it a block of its own. In
     * a program whose threads never allocated, which has no page and no
     * local, the hook makes no system call. */
    lc_heap_local *own = heap_local_now();
    fork_child_collect(own);
    fork_child_orphans();
    fork_child_pages(own);
    if (own != NULL) fork_child_requeue(own);
    lc_heap_local *others = fork_child_mapped(own);

    /* Held in the copy, as the parent held them at the clone. A thread of
     * the parent's that slept on one then is not in the child, so the
     * child owes no wake, and drops it. */
    (void)heap_lock_release_quiet(&large_cache_lock);
    heap_global_unlock();   /* and applies the frees parked on orphan_frees */

    while (others != NULL) {
        lc_heap_local *next = others->next_mapped;
        heap_mapped_unmap(others);
        others = next;
    }
}

/* --- Public API --- */

/* The large path of lc_heap_allocate: a block of `size` bytes, whose block
 * is over 4096 bytes, in a mapping of its own, from the large-block cache
 * or a fresh one. Out of line and cold, so that its code, and the registers
 * it needs, stay out of lc_heap_allocate's small path. */
[[gnu::noinline, gnu::cold]]
static lc_result_ptr heap_allocate_large(size_t size) {
    /* Both size + LARGE_HEADER_SIZE and the page round-up below must not wrap. */
    if (size > SIZE_MAX - LARGE_HEADER_SIZE - (LC_PAGE_SIZE - 1))
        return lc_err_ptr(LC_ERR_NOMEM);
    size_t total = size + LARGE_HEADER_SIZE;
    size_t pages = (total + LC_PAGE_SIZE - 1) / LC_PAGE_SIZE;

    /* An operation of the thread, for its reserve's purge delay, when it
     * has a local: the large path makes none. */
    lc_heap_local *local = heap_local_now();
    if (local != NULL) heap_count_op(local);

    /* The large-block cache first, which holds no mapping of more than
     * LARGE_CACHE_ENTRY_MAX: a larger request skips its lock. */
    uint8_t *block = NULL;
    size_t block_pages = pages;  /* actual page count of the mapping we use */
    if (pages * LC_PAGE_SIZE <= LARGE_CACHE_ENTRY_MAX) {
        heap_lock_acquire(&large_cache_lock);
        lc_large_cache_entry hit = large_cache_take(pages);
        heap_lock_release(&large_cache_lock);
        if (hit.ptr != NULL) {
            block = hit.ptr;
            block_pages = hit.pages;   /* the mapping's TRUE size */
#if LC_STATS
            atomic_fetch_add_explicit(&stat_large_cache_hits, 1, memory_order_relaxed);
#endif
        }
    }

    if (block == NULL) {
        block = heap_map(pages * LC_PAGE_SIZE);
        if (__builtin_expect(block == MAP_FAILED, 0)) return lc_err_ptr(LC_ERR_NOMEM);
    }

#if LC_STATS
    atomic_fetch_add_explicit(&stat_large_allocs, 1, memory_order_relaxed);
#endif
    stat_track_alloc(size);

    /* Record the mapping's TRUE page count in the prefix so free releases
     * the whole mapping — otherwise a reused oversized block leaks its
     * tail pages, since free would recompute a smaller count from `size`. */
    *(size_t *)block = block_pages;
    lc_heap_header *header = (lc_heap_header *)(block + LARGE_PREHEADER_SIZE);
    header->size = size;
    header->bucket = BUCKET_LARGE;
    header->magic = HEAP_MAGIC;
    return lc_ok_ptr((uint8_t *)header + HEADER_SIZE);
}

/* The large path of lc_heap_free, for the block whose header is `header`:
 * its mapping goes into the large-block cache, as the newest entry, and
 * when the cache has no room for it, its oldest entries are evicted until
 * it holds LARGE_CACHE_SIZE entries and LARGE_CACHE_BYTES_MAX bytes at
 * most (large_cache_put_evicting), and unmapped once the cache's lock is
 * released; a mapping larger than LARGE_CACHE_ENTRY_MAX is unmapped
 * instead, with no lock taken. Out of line, so that its code stays out of
 * lc_heap_free's small path, but not cold, as a free that the cache keeps
 * is the half of a hit. */
[[gnu::noinline]]
static void heap_free_large(lc_heap_header *header) {
    /* The mapping base and its TRUE page count live in the large prefix,
     * ahead of the header — use them verbatim so the whole mapping is
     * released, including any tail beyond the requested size. */
    uint8_t *block = (uint8_t *)header - LARGE_PREHEADER_SIZE;
    size_t pages = *(size_t *)block;
    size_t bytes = pages * LC_PAGE_SIZE;
#if LC_HEAP_DEBUG
    header->magic = HEAP_MAGIC_FREED;
#endif
    /* An operation of the thread, as in heap_allocate_large. */
    lc_heap_local *local = heap_local_now();
    if (local != NULL) heap_count_op(local);

    if (bytes > LARGE_CACHE_ENTRY_MAX) {
        (void)heap_unmap(block, bytes);
        return;
    }
    heap_lock_acquire(&large_cache_lock);
    if (large_cache_count == LARGE_CACHE_SIZE || large_cache_bytes > LARGE_CACHE_BYTES_MAX - bytes) {
        large_cache_put_evicting(block, pages);   /* releases the lock */
        return;
    }
    large_cache[large_cache_count++] = (lc_large_cache_entry){ .ptr = block, .pages = pages };
    large_cache_bytes += bytes;
    heap_lock_release(&large_cache_lock);
}

/*
 * The large path of a shrink in place: the block whose mapping starts at
 * `block` now holds `new_size` bytes, a size still large. The pages it
 * needs for them, rounded up to the kernel's page size, stay mapped; the
 * rest of the mapping, its tail, is unmapped when it is at least
 * LARGE_SHRINK_MIN bytes or a quarter of the mapping, and the prefix then
 * records the pages that stay. So the block's free, which puts its
 * mapping in the large-block cache by that count, the cache's entries and
 * byte total, a later reallocation, which grows in place only within those
 * pages, and lc_heap_trim all see the mapping as it is now.
 *
 * The mapping is counted from the prefix's pages rounded up to the
 * kernel's page, as the kernel mapped it: on a kernel of 16 or 64 KiB
 * pages a count of 4 KiB pages can fall short of the mapping's end, and the
 * munmap of a length so counted rounds up to the same end. The pages kept
 * end on a page of the kernel's, as munmap needs its address to, and are
 * a whole number of LC_PAGE_SIZE pages, as it is a multiple of them.
 *
 * No heap lock is taken: the block is the caller's own, as at its free,
 * and no other thread may touch it, nor the cache, which does not hold it,
 * so the munmap needs none (see No system call under a heap lock). A
 * munmap that fails, as one can that would split a mapping that the
 * kernel merged with a neighbour, beyond vm.max_map_count, leaves the
 * block whole, its prefix with the count it had, so that its free gives
 * back the whole mapping as before. Out of line, so that its code stays
 * out of lc_heap_reallocate's in-place paths, but not cold: a large shrink
 * is an ordinary path, not an error.
 */
[[gnu::noinline]]
static void heap_shrink_large(uint8_t *block, size_t new_size) {
    size_t page = lc_runtime_page_size();
    /* A page size that is not a power of two and a multiple of
     * LC_PAGE_SIZE, which no kernel gives, keeps the whole mapping rather
     * than guess. */
    if (page % LC_PAGE_SIZE != 0 || (page & (page - 1)) != 0) return;
    size_t mapped = (*(size_t *)block * LC_PAGE_SIZE + page - 1) & ~(page - 1);
    size_t keep = (new_size + LARGE_HEADER_SIZE + page - 1) & ~(page - 1);
    if (keep >= mapped) return;
    size_t tail = mapped - keep;
    if (tail < LARGE_SHRINK_MIN && tail < mapped / LARGE_SHRINK_SHARE) return;
    if (heap_unmap(block + keep, tail) != 0) return;
    *(size_t *)block = keep / LC_PAGE_SIZE;
}

/*
 * A page for an allocation of `bucket` whose walk found no free block in
 * the thread's list, and so moved every page of it to the full list: once
 * the collect list is applied (heap_collect), the head of the class's list,
 * a page that a remote free made room in; else the class's newest reserve
 * page, with no lock; else, under heap_global_lock, an abandoned page of
 * the class to adopt, or a free page of a segment; else a new segment's
 * first page. Each but the first is put at the head of the class's list,
 * where it is alone. The segment is mapped with the lock released, and in
 * flight for lc_heap_fork_prepare until it is linked, under the lock
 * again. NULL when mmap fails. Two threads that both find no free page map
 * a segment each, and each links its own.
 */
[[gnu::noinline]]
static lc_heap_page *heap_new_page(lc_heap_local *local, uint32_t bucket) {
    lc_heap_page *page;
    if (atomic_load_explicit(&local->collect, memory_order_relaxed) != NULL) {
        heap_collect(local);
        /* The class's list was empty, so each page on it now came off the
         * full list with room, or is the head, empty. */
        page = local->pages[bucket];
        if (page != NULL) {
            HEAP_CHECK_STATE(page->used_count < page->block_count,
                             "lightc: heap page collected without room\n");
            return page;
        }
    }

    page = reserve_take(local, bucket);
    if (page == NULL) {
        bool grow;
        for (;;) {
            heap_lock_acquire(&heap_global_lock);
            orphan_collect();   /* so that adoption sees the room they make */
            page = page_adopt(bucket, local);
            if (page == NULL) page = get_free_page(bucket, local);
            /* Before a new segment, the pages of dead children, and again. */
            lc_heap_local *dead = page == NULL ? heap_dead_take() : NULL;
            grow = page == NULL && dead == NULL;
            if (grow) atomic_fetch_add_explicit(&heap_segments_in_flight, 1, memory_order_relaxed);
            heap_global_unlock();
            if (dead == NULL) break;
            (void)heap_dead_give_back(dead);
        }

        if (grow) {
            lc_heap_segment *seg = segment_map();
            heap_lock_acquire(&heap_global_lock);
            if (seg != NULL) {
                seg->next = all_segments;
                all_segments = seg;
                seg->used_page_count++;
                page = page_init_for_bucket(seg, 0, bucket, local);
            }
            atomic_fetch_sub_explicit(&heap_segments_in_flight, 1, memory_order_relaxed);
            heap_global_unlock();
            if (page == NULL) return NULL;
        }
    }
    page_list_push(&local->pages[bucket], page);
    return page;
}

lc_result_ptr lc_heap_allocate(size_t size) {
    if (size == 0) size = 1;

    uint32_t bucket = find_bucket(size);

    if (__builtin_expect(bucket == BUCKET_LARGE, 0)) return heap_allocate_large(size);

    lc_heap_local *local = get_local();
    if (__builtin_expect(local == NULL, 0)) return lc_err_ptr(LC_ERR_NOMEM);
    heap_count_op(local);

    /* Walk our page list, drain remote frees, find a page with free
     * blocks; a page found full goes to the full list, which no walk
     * visits, so each page the walk passes it passes once a fill. */
    lc_heap_page *page = local->pages[bucket];
    while (page != NULL) {
        HEAP_COUNT_VISIT();
        drain_remote_frees(page);
        if (page->used_count < page->block_count)
            break;
        page = page_to_full(local, page);
    }

    /* No page with free blocks — collect the full pages that remote frees
     * made room in, take a reserve page of this class, adopt an abandoned
     * one that has room, or else get a fresh one */
    if (__builtin_expect(page == NULL, 0)) {
        page = heap_new_page(local, bucket);
        if (page == NULL) return lc_err_ptr(LC_ERR_NOMEM);
    }

    /* Allocate from bitmap — no lock, we own this page */
    void *block = bitmap_allocate_block(page);
    if (block == NULL) return lc_err_ptr(LC_ERR_NOMEM);

    lc_heap_header *header = (lc_heap_header *)block;
    header->size = size;
    header->bucket = bucket;
    header->magic = HEAP_MAGIC;

    stat_track_alloc(size);
    return lc_ok_ptr((uint8_t *)block + HEADER_SIZE);
}

lc_result_ptr lc_heap_allocate_zeroed(size_t size) {
    lc_result_ptr alloc = lc_heap_allocate(size);
    if (lc_ptr_is_ok(alloc))
        lc_bytes_fill(alloc.value, 0, size);
    return alloc;
}

void lc_heap_free(void *ptr) {
    if (ptr == NULL) return;

    lc_heap_header *header = (lc_heap_header *)((uint8_t *)ptr - HEADER_SIZE);

    /* Validate magic FIRST (debug) — before dereferencing header->size for
     * stats — so a double-free or corrupt header is reported rather than read. */
#if LC_HEAP_DEBUG
    if (header->magic == HEAP_MAGIC_FREED) {
        lc_kernel_write_bytes(2, "lightc: double-free detected\n", 29);
        lc_kernel_exit(134);
    }
    if (header->magic != HEAP_MAGIC) {
        lc_kernel_write_bytes(2, "lightc: heap corruption detected\n", 33);
        lc_kernel_exit(134);
    }
#endif

    stat_track_free(header->size);

    if (header->bucket == BUCKET_LARGE) {
        heap_free_large(header);
        return;
    }

    lc_heap_page *page = page_from_pointer(ptr);
    /* One load through the thread pointer. A thread with no local owns no
     * page, and its free is a remote one: a free starts no local. */
    lc_heap_local *local = heap_local_now();

    if (local == NULL) {
#if LC_HEAP_DEBUG
        header->magic = HEAP_MAGIC_FREED;
        lc_bytes_fill((uint8_t *)header + HEADER_SIZE, 0xCC, header->size);
#endif
        remote_free(page, header);
        return;
    }
    heap_count_op(local);

    if (atomic_load_explicit(&page->owner, memory_order_relaxed) == local) {
        /* Same thread — free directly to bitmap, no lock */
        HEAP_CHECK_STATE(page->state == PAGE_OWNED || page->state == PAGE_FULL,
                         "lightc: heap block freed as its own into a page the thread does not own\n");
        bool was_full = page->used_count == page->block_count;
        bitmap_free_block(page, header);
        if (__builtin_expect(was_full, 0) && page->used_count != 0) {
            /* The page was full and now has a block free: move it to the
             * head of its list, where the next allocation of its bucket
             * looks first, off the full list or from further down, in a
             * step of constant cost, instead of leaving that block behind
             * every page before it (HEAP-fifo-walk). */
            page_to_head(local, page);
        }
#if LC_HEAP_DEBUG
        header->magic = HEAP_MAGIC_FREED;
        lc_bytes_fill((uint8_t *)header + HEADER_SIZE, 0xCC, header->size);
#endif
        /* Put the page in the reserve, or return it to its segment, if it
         * just emptied (keeps footprint bounded; previously these pages
         * were never reclaimed). */
        maybe_reclaim_page(local, page);
    } else {
        /* Different thread — CAS push to remote free list, no lock, or an
         * orphan free when the page is abandoned */
#if LC_HEAP_DEBUG
        header->magic = HEAP_MAGIC_FREED;
        lc_bytes_fill((uint8_t *)header + HEADER_SIZE, 0xCC, header->size);
#endif
        remote_free(page, header);
    }
}

lc_result_ptr lc_heap_reallocate(void *ptr, size_t new_size) {
    if (ptr == NULL) return lc_heap_allocate(new_size);
    if (new_size == 0) {
        lc_heap_free(ptr);
        return lc_ok_ptr(NULL);
    }

    lc_heap_header *header = (lc_heap_header *)((uint8_t *)ptr - HEADER_SIZE);

    /* Validate magic (debug) before trusting the header — matches lc_heap_free. */
#if LC_HEAP_DEBUG
    if (header->magic == HEAP_MAGIC_FREED) {
        lc_kernel_write_bytes(2, "lightc: realloc of freed block\n", 31);
        lc_kernel_exit(134);
    }
    if (header->magic != HEAP_MAGIC) {
        lc_kernel_write_bytes(2, "lightc: heap corruption detected\n", 33);
        lc_kernel_exit(134);
    }
#endif

    size_t old_size = header->size;

    if (header->bucket != BUCKET_LARGE) {
        size_t usable = bucket_usable_size(header->bucket);
        if (new_size <= usable) {
            /* Growth in place raises the peak too (stat_track_grow). */
            stat_track_resize(old_size, new_size);
            header->size = new_size;
            return lc_ok_ptr(ptr);
        }
    }

    /* Large block: resize in place when the new size still belongs to the large
     * class and fits the mapping's capacity — avoids an mmap + copy + munmap for
     * a large-to-large shrink (or a grow that still fits). A shrink gives back
     * the tail of the mapping that the block no longer needs, when it is large
     * enough to be worth a munmap (heap_shrink_large).
     *
     * A shrink into the small-class range falls through to allocate-and-copy:
     * the block moves to a slab, where it takes 32 to 4096 bytes beside other
     * blocks, for a copy of at most 4080 bytes, and its mapping goes to the
     * large-block cache, or back to the kernel when it is over 32 MiB, as a
     * free's does. Kept in place it would cost a munmap of all but its first
     * pages, and still hold a mapping of its own: 8 KiB, or a whole 16 or
     * 64 KiB page of the kernel's, for each such block, an entry of the cache
     * at its free, and a large path for each of its frees and reallocations. */
    if (header->bucket == BUCKET_LARGE) {
        uint8_t *block = (uint8_t *)header - LARGE_PREHEADER_SIZE;
        size_t block_pages = *(size_t *)block;
        size_t capacity = block_pages * LC_PAGE_SIZE - LARGE_HEADER_SIZE;
        if (new_size <= capacity && find_bucket(new_size) == BUCKET_LARGE) {
            stat_track_resize(old_size, new_size);
            if (new_size < old_size) heap_shrink_large(block, new_size);
            header->size = new_size;
            return lc_ok_ptr(ptr);
        }
    }

    lc_result_ptr alloc = lc_heap_allocate(new_size);
    if (lc_ptr_is_err(alloc)) return alloc;

    size_t copy_size = old_size < new_size ? old_size : new_size;
    lc_bytes_copy(alloc.value, ptr, copy_size);
    lc_heap_free(ptr);

    return alloc;
}

/* --- Statistics --- */

void lc_heap_get_stats(lc_heap_stats *stats) {
#if LC_STATS
    stats->total_allocations     = atomic_load_explicit(&stat_total_allocs, memory_order_relaxed);
    stats->total_frees           = atomic_load_explicit(&stat_total_frees, memory_order_relaxed);
    stats->total_bytes_allocated = atomic_load_explicit(&stat_total_bytes_allocated, memory_order_relaxed);
    stats->total_bytes_freed     = atomic_load_explicit(&stat_total_bytes_freed, memory_order_relaxed);
    stats->active_allocations    = atomic_load_explicit(&stat_active_allocs, memory_order_relaxed);
    stats->active_bytes          = atomic_load_explicit(&stat_active_bytes, memory_order_relaxed);
    stats->peak_active_allocations = atomic_load_explicit(&stat_peak_allocs, memory_order_relaxed);
    stats->peak_active_bytes     = atomic_load_explicit(&stat_peak_bytes, memory_order_relaxed);
    stats->large_allocations     = atomic_load_explicit(&stat_large_allocs, memory_order_relaxed);
    stats->large_cache_hits      = atomic_load_explicit(&stat_large_cache_hits, memory_order_relaxed);
    stats->heap_pages_reclaimed  = atomic_load_explicit(&stat_pages_reclaimed, memory_order_relaxed);

    /* Read current large cache count under lock */
    heap_lock_acquire(&large_cache_lock);
    stats->large_cache_count = large_cache_count;
    heap_lock_release(&large_cache_lock);
#else
    lc_bytes_fill(stats, 0, sizeof(*stats));
    /* Still report large cache count — it's always available */
    heap_lock_acquire(&large_cache_lock);
    stats->large_cache_count = large_cache_count;
    heap_lock_release(&large_cache_lock);
#endif
}

void lc_heap_reset_stats(void) {
#if LC_STATS
    atomic_store_explicit(&stat_total_allocs, 0, memory_order_relaxed);
    atomic_store_explicit(&stat_total_frees, 0, memory_order_relaxed);
    atomic_store_explicit(&stat_total_bytes_allocated, 0, memory_order_relaxed);
    atomic_store_explicit(&stat_total_bytes_freed, 0, memory_order_relaxed);
    atomic_store_explicit(&stat_peak_allocs,
        atomic_load_explicit(&stat_active_allocs, memory_order_relaxed),
        memory_order_relaxed);
    atomic_store_explicit(&stat_peak_bytes,
        atomic_load_explicit(&stat_active_bytes, memory_order_relaxed),
        memory_order_relaxed);
    atomic_store_explicit(&stat_large_allocs, 0, memory_order_relaxed);
    atomic_store_explicit(&stat_large_cache_hits, 0, memory_order_relaxed);
    atomic_store_explicit(&stat_pages_reclaimed, 0, memory_order_relaxed);
#endif
}

/* --- Giving memory back on demand: lc_heap_collect and lc_heap_trim ---
 *
 * The heap holds memory it could give back, each kind for a reason:
 *
 *   - pages of a thread's whose blocks other threads have freed, which the
 *     owner learns of only when an allocation of its walks the page's list,
 *     or applies its collect list as it needs a new page: a thread that
 *     stops allocating, or allocates only from pages that have room, keeps
 *     those pages resident;
 *   - the empty head page of each class, kept so that a loop of pairs does
 *     not fault its page in again at every pair;
 *   - the reserve, at most two empty pages per class, which only the
 *     owner's own operations count down;
 *   - the large-block cache, at most 16 mappings and 64 MiB of freed large
 *     blocks, shared by every thread.
 *
 * lc_heap_collect gives back the first two: on the calling thread, it
 * applies its collect list, drains the remote frees of every page on the
 * lists the allocation walk looks at, and gives back each page that is
 * then empty, the head too; under heap_global_lock, it applies the orphan
 * frees that wait (orphan_collect, which heap_global_unlock runs first),
 * and gives back the abandoned pages that they empty, and puts a segment
 * that has no page in use, as one whose munmap failed is put back, to be
 * unmapped once more; and it takes the locals of the children of
 * lc_kernel_clone that have died (heap_dead_take), gives back what each
 * left, its collect list, its pages and its reserve, as its exit would
 * have, once the lock is released, and puts the segments that emptied
 * back to be unmapped. lc_heap_trim gives back the other two: every reserve
 * page of the calling thread, and the oldest mappings of the cache until
 * it holds at most the bytes the caller keeps. Each page is madvised with
 * no lock held, while it is still the caller's, or after the lock is
 * released when the holder found it (heap_global_unlock), and each mapping
 * is unmapped after large_cache_lock is released, as everywhere else in
 * the heap (see No system call under a heap lock). Neither waits for a
 * free that another thread is making at the same time.
 *
 * Neither makes a local for a thread that has none: such a thread holds no
 * page, so only the parts under the heap's locks have work. Each thread's
 * pages and reserve are its own, so a program gives back what each of its
 * threads holds by calling them on that thread, or lets the thread's exit
 * do it.
 */

/*
 * For lc_heap_collect: apply `local`'s collect list as heap_collect does,
 * but put each page that was full at the head of its class's list without
 * taking the head it displaces off the list, as the walk of
 * collect_own_pages then gives back every page of the list that is empty.
 * Owner only; no lock.
 */
static void collect_list_apply(lc_heap_local *local) {
    lc_free_node *list = atomic_exchange_explicit(&local->collect, NULL, memory_order_acquire);
    while (list != NULL) {
        lc_free_node *next = list->next;   /* the bitmap free may reuse the block */
        lc_heap_page *page = page_from_pointer(list);
        HEAP_COUNT_VISIT();
        HEAP_CHECK_STATE((page->state == PAGE_FULL || page->state == PAGE_OWNED) &&
                         atomic_load_explicit(&page->owner, memory_order_relaxed) == local,
                         "lightc: heap block queued on a collect list not its page's owner's\n");
        collect_page(page);
        bitmap_free_block(page, list);
        if (page->state == PAGE_FULL) {
            uint32_t bucket = page->bucket;
            page_list_unlink(&local->full[bucket], page);
            atomic_fetch_and_explicit(&page->remote_free_list, ~REMOTE_FULL, memory_order_relaxed);
            page->state = PAGE_OWNED;
            page_list_push(&local->pages[bucket], page);
        }
        list = next;
    }
}

/*
 * For lc_heap_collect: the pages of `local` that are empty once its
 * collect list is applied and the remote frees of each page on the lists
 * the allocation walk looks at are drained, the head of a class too, each
 * taken off its list, linked through `next`, in state PAGE_RESERVE out of
 * the reserve, on their way back; their count in *count. A page on the full
 * list is full but for frees that are on their way to the collect list, and
 * stays there. Owner only; no lock.
 */
static lc_heap_page *collect_own_pages(lc_heap_local *local, size_t *count) {
    collect_list_apply(local);
    lc_heap_page *empty = NULL;
    for (uint32_t bucket = 0; bucket < BUCKET_COUNT; bucket++) {
        lc_heap_page *page = local->pages[bucket];
        while (page != NULL) {
            lc_heap_page *next = page->next;
            HEAP_COUNT_VISIT();
            drain_remote_frees(page);
            if (page->used_count == 0) {
                HEAP_CHECK_STATE(page->state == PAGE_OWNED, "lightc: heap page emptied on its full list\n");
                page_list_unlink(&local->pages[bucket], page);
                page->state = PAGE_RESERVE;   /* on its way back, out of the reserve */
                page->next = empty;
                empty = page;
                (*count)++;
            }
            page = next;
        }
    }
    return empty;
}

/* For lc_heap_collect: each segment of all_segments with no page in use,
 * as one whose munmap failed is put back, goes to heap_unmapping again,
 * for heap_global_unlock to unmap once it has released the lock. Caller
 * holds heap_global_lock. */
static void segments_retire_empty(void) {
    lc_heap_segment **link = &all_segments;
    while (*link != NULL) {
        lc_heap_segment *seg = *link;
        if (seg->used_page_count != 0) {
            link = &seg->next;
            continue;
        }
        *link = seg->next;
        seg->next = heap_unmapping;
        heap_unmapping = seg;
        atomic_fetch_add_explicit(&heap_segments_in_flight, 1, memory_order_relaxed);
    }
}

size_t lc_heap_collect(void) {
    lc_heap_local *local = heap_local_now();
    size_t pages = 0;
    lc_heap_page *empty = local != NULL ? collect_own_pages(local, &pages) : NULL;
    for (lc_heap_page *page = empty; page != NULL; page = page->next) heap_advise(page);

    heap_lock_acquire(&heap_global_lock);
    lc_heap_local *dead = heap_dead_take();
    while (empty != NULL) {
        lc_heap_page *next = empty->next;
        page_free_mark(empty);   /* may retire its segment */
        empty = next;
    }
    if (dead == NULL) segments_retire_empty();
    pages += heap_global_unlock();   /* applies the orphan frees first */
    if (dead != NULL) {
        pages += heap_dead_give_back(dead);
        heap_lock_acquire(&heap_global_lock);
        segments_retire_empty();
        pages += heap_global_unlock();
    }
    return pages * ALLOC_PAGE_SIZE;
}

size_t lc_heap_trim(size_t keep_bytes) {
    size_t given = 0;
    lc_heap_local *local = heap_local_now();
    if (local != NULL) {
        lc_heap_page *reserve = NULL;
        for (uint32_t bucket = 0; bucket < BUCKET_COUNT; bucket++) {
            for (uint32_t i = 0; i < HEAP_RESERVE_MAX; i++) {
                lc_heap_page *page = local->reserve[bucket][i].page;
                if (page == NULL) continue;
                local->reserve[bucket][i].page = NULL;
                page->next = reserve;
                reserve = page;
                given += ALLOC_PAGE_SIZE;
            }
        }
        local->purge_at = UINT64_MAX;   /* no reserve page */
        if (reserve != NULL) pages_release(reserve);
    }

    lc_large_cache_entry evicted[LARGE_CACHE_SIZE];
    heap_lock_acquire(&large_cache_lock);
    uint32_t count = large_cache_evict(LARGE_CACHE_SIZE, keep_bytes, evicted);
    heap_lock_release(&large_cache_lock);
    return given + large_cache_unmap(evicted, count);
}
