#ifndef LIGHTC_MEMORY_H
#define LIGHTC_MEMORY_H

#include "types.h"

/*
 * Arena allocator — bump allocation, free everything at once.
 *
 * Backed by mmap. No individual free. No fragmentation.
 * Default alignment is 16 bytes (matches x86_64 ABI / SSE).
 */

#define LC_PAGE_SIZE 4096
#define LC_DEFAULT_ALIGNMENT 16

/*
 * The kernel's actual page size (AT_PAGESZ), captured once at startup by
 * lc_runtime_init (called from _start). LC_PAGE_SIZE above is the compile-time
 * allocation-granularity assumption (4 KiB); this is the real page size, which
 * on aarch64 kernels may be 16 KiB or 64 KiB. Guard pages must use THIS value —
 * mprotect rounds a sub-page length up to a full page, so a hardcoded 4096 on a
 * 64 KiB-page kernel would silently steal ~60 KiB of the adjacent stack.
 */
size_t lc_runtime_page_size(void);

/* Keep the startup data that the kernel left on the stack at exec, argc,
 * argv, envp and the auxiliary vector, and the page size its AT_PAGESZ
 * gives. The functions below read them. `stack_top` points at argc, exactly
 * as the kernel leaves the stack at process entry. _start calls it once,
 * before main(). It keeps pointers into that stack, not copies, so a stack
 * built by hand, as a test builds one, must outlive every later use of
 * those functions, and no call may race with them. NULL changes nothing.
 * Left uncalled, the page size is LC_PAGE_SIZE and the startup data is
 * empty, as below. */
void lc_runtime_init(void *stack_top);

/*
 * Startup data: the arguments, the environment and the auxiliary vector,
 * as the kernel wrote them on the initial stack at exec.
 *
 * lc_runtime_init keeps a pointer to each, and the functions below read
 * them in place: nothing is copied or allocated, and there is no setenv. A
 * pointer they give stays valid, in every thread, until the process exits
 * or execs. The strings are the program's to write into, as main's argv
 * strings are, and the functions then give what is there.
 *
 * Before lc_runtime_init runs, and in a copy of lightc that lightc's _start
 * did not start, such as the one a plugin that links liblightc.a would have
 * (docs/contracts.html forbids that), lc_runtime_argc gives 0,
 * lc_runtime_argv and lc_runtime_envp give an empty list, a single NULL,
 * which is read-only, and lc_auxv_get and lc_env_get find nothing.
 *
 * They make no system call, take no lock and write nothing, so a signal
 * handler can call them, and so can the child of a raw clone, which shares
 * or copies the parent's memory and gets the parent's startup data.
 */

/*
 * The types of the auxiliary vector's entries that Linux gives a program on
 * x86_64 or aarch64 (<linux/auxvec.h> and <asm/auxvec.h>), for lc_auxv_get.
 * Which it gives depends on the kernel: AT_MINSIGSTKSZ comes from Linux
 * 5.14 on x86_64 (4.18 on aarch64), AT_RSEQ_FEATURE_SIZE and AT_RSEQ_ALIGN
 * from 6.3, AT_SYSINFO_EHDR only when the vDSO is mapped, and AT_EXECFD
 * only to a binfmt_misc interpreter, with its O flag. lc_auxv_get takes any
 * other type number too. AT_PLATFORM's string is "x86_64" or "aarch64".
 * AT_SECURE is 1 when exec gave the program privilege, by setuid, setgid or
 * file capabilities, and 0 otherwise: at 1, its environment is that of
 * whoever ran it, which it should not trust.
 */
#define LC_AT_NULL              0   /* ends the vector: not an entry */
#define LC_AT_EXECFD            2   /* the program's file descriptor */
#define LC_AT_PHDR              3   /* the address of the program headers */
#define LC_AT_PHENT             4   /* the size of a program header */
#define LC_AT_PHNUM             5   /* the number of program headers */
#define LC_AT_PAGESZ            6   /* the page size, in bytes */
#define LC_AT_BASE              7   /* the interpreter's base address, or 0 */
#define LC_AT_FLAGS             8   /* flags: 0, but for an interpreter */
#define LC_AT_ENTRY             9   /* the program's entry point */
#define LC_AT_UID               11  /* the real user id */
#define LC_AT_EUID              12  /* the effective user id */
#define LC_AT_GID               13  /* the real group id */
#define LC_AT_EGID              14  /* the effective group id */
#define LC_AT_PLATFORM          15  /* the address of the CPU's name */
#define LC_AT_HWCAP             16  /* the CPU's capability bits */
#define LC_AT_CLKTCK            17  /* clock ticks per second, of times(2) */
#define LC_AT_SECURE            23  /* 1 when exec gave privilege, else 0 */
#define LC_AT_RANDOM            25  /* the address of 16 random bytes */
#define LC_AT_HWCAP2            26  /* more capability bits */
#define LC_AT_RSEQ_FEATURE_SIZE 27  /* the size of struct rseq it supports */
#define LC_AT_RSEQ_ALIGN        28  /* the alignment struct rseq needs */
#define LC_AT_EXECFN            31  /* the address of the path executed */
#define LC_AT_SYSINFO_EHDR      33  /* the address of the vDSO's ELF header */
#define LC_AT_MINSIGSTKSZ       51  /* the stack a signal frame needs */

/* The number of arguments the program was started with: main's argc. */
int lc_runtime_argc(void);

/* The arguments the program was started with: main's argv, lc_runtime_argc()
 * strings and a NULL. argv[0] is the name or path the program was run by,
 * as whoever ran it chose. */
char **lc_runtime_argv(void);

/* The environment the program was started with: main's envp, a list of
 * strings, each NAME=value by convention, that ends with a NULL. */
char **lc_runtime_envp(void);

/* Find the entry of type `type`, an LC_AT_* or any other number, in the
 * auxiliary vector the kernel gave the program at exec. `.value` holds the
 * entry's 64 bits, an unsigned number or an address: cast it to uint64_t,
 * or to a pointer through uintptr_t, to read it, as both conversions give
 * the bits back unchanged. For a type the vector has twice, the first
 * entry. LC_ERR_NOENT when it has none of that type, for LC_AT_NULL, which
 * only ends the vector, and before lc_runtime_init runs. */
[[nodiscard]]
lc_result lc_auxv_get(uint64_t type);

/* Find the environment variable named by the `length` bytes at `name`
 * among those the program was started with. `.value` points at its value,
 * just past the '=' of its entry NAME=value of envp, a string that ends
 * with a NUL. For a name the environment has twice, the first entry, as
 * getenv gives. An entry with no '=' defines no variable and is never
 * found. LC_ERR_INVAL when `name` is NULL, `length` is 0, or the name
 * holds an '=' or a NUL, as no variable has such a name, so "A=B" does not
 * find the entry A=B=C; LC_ERR_NOENT when no entry has the name, and before
 * lc_runtime_init runs. */
[[nodiscard]]
lc_result_ptr lc_env_get(const char *name, size_t length);

/*
 * LC_STATS controls arena statistics tracking: whether the counters of
 * lc_arena are kept up to date. The counters are there either way, so the
 * layout of lc_arena is the same whatever LC_STATS and NDEBUG are.
 * Default: on in debug (no NDEBUG), off in release. An installed lightc's
 * <lightc/config.h> fixes it to the library's. Otherwise, override it with
 * -DLC_STATS=1 or -DLC_STATS=0.
 */
#ifndef LC_STATS
# ifdef NDEBUG
#  define LC_STATS 0
# else
#  define LC_STATS 1
# endif
#endif

typedef struct {
    uint8_t *base;       /* start of the mmap'd region */
    size_t   capacity;   /* total size in bytes */
    size_t   used;       /* bytes allocated so far */
    /* Kept up to date only with LC_STATS, and 0 without it. */
    size_t   peak_used;  /* high-water mark of used bytes */
    size_t   alloc_count; /* total allocations since create/reset */
    size_t   reset_count; /* number of times reset was called */
} lc_arena;

/* Create an arena of at least `size` bytes (rounded up to page boundary). */
lc_arena lc_arena_create(size_t size);

/* Destroy the arena — unmaps all memory. Do not use the arena after this. */
void lc_arena_destroy(lc_arena *arena);

/* Allocate `size` bytes at an address aligned to `alignment`, a power of two,
 * which may be larger than the page size. Returns NULL when the arena has no
 * room, and for an alignment of 0 or one that is not a power of two. */
void *lc_arena_allocate_aligned(lc_arena *arena, size_t size, size_t alignment);

/* Allocate `size` bytes from the arena, 16-byte aligned. Returns NULL if full.
 * Inlined for performance — this is just a pointer bump. */
[[gnu::hot]]
static inline void *lc_arena_allocate(lc_arena *arena, size_t size) {
    size_t aligned_offset = (arena->used + (LC_DEFAULT_ALIGNMENT - 1))
                            & ~(size_t)(LC_DEFAULT_ALIGNMENT - 1);
    /* Overflow-safe: aligned_offset + size wrapping would pass a naive check
     * and hand out overlapping memory. */
    if (__builtin_expect(aligned_offset > arena->capacity ||
                         size > arena->capacity - aligned_offset, 0)) return NULL;
    void *ptr = arena->base + aligned_offset;
    arena->used = aligned_offset + size;
#if LC_STATS
    arena->alloc_count++;
    if (arena->used > arena->peak_used) arena->peak_used = arena->used;
#endif
    return ptr;
}

/* Reset the arena — all memory is "freed" but stays mapped. */
static inline void lc_arena_reset(lc_arena *arena) {
    arena->used = 0;
#if LC_STATS
    arena->reset_count++;
#endif
}

/* How many bytes are currently in use. */
[[gnu::pure]]
static inline size_t lc_arena_get_used(const lc_arena *arena) {
    return arena->used;
}

/* How many bytes remain available. */
[[gnu::pure]]
static inline size_t lc_arena_get_remaining(const lc_arena *arena) {
    return arena->capacity - arena->used;
}

/* --- Statistics --- */

typedef struct {
    size_t capacity;       /* total arena size in bytes */
    size_t used;           /* current bytes in use */
    size_t peak_used;      /* highest used ever seen (across resets) — 0 when LC_STATS=0 */
    size_t alloc_count;    /* total allocations since create — 0 when LC_STATS=0 */
    size_t reset_count;    /* number of resets — 0 when LC_STATS=0 */
    size_t remaining;      /* bytes available */
    double utilization;    /* used / capacity (0.0 - 1.0) */
} lc_arena_stats;

/* Collect arena statistics into a stats struct.
 * When LC_STATS=0, peak_used/alloc_count/reset_count are always 0. */
static inline void lc_arena_get_stats(const lc_arena *arena, lc_arena_stats *stats) {
    stats->capacity = arena->capacity;
    stats->used = arena->used;
#if LC_STATS
    stats->peak_used = arena->peak_used;
    stats->alloc_count = arena->alloc_count;
    stats->reset_count = arena->reset_count;
#else
    stats->peak_used = 0;
    stats->alloc_count = 0;
    stats->reset_count = 0;
#endif
    stats->remaining = arena->capacity - arena->used;
    stats->utilization = arena->capacity > 0
        ? (double)arena->used / (double)arena->capacity : 0.0;
}

/*
 * Raw page allocation — when you just want memory from the kernel.
 */

/* Allocate `count` pages. */
[[nodiscard]]
lc_result_ptr lc_allocate_pages(size_t count);

/* Free `count` pages starting at `ptr`. */
void lc_free_pages(void *ptr, size_t count);

#endif /* LIGHTC_MEMORY_H */
