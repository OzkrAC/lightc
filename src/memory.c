#include <lightc/memory.h>
#include <lightc/syscall.h>

static size_t align_up(size_t value, size_t alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

/* --- Runtime page size (AT_PAGESZ) --- */

/* Defaults to the compile-time assumption; lc_runtime_init overwrites it with
 * the kernel's real page size at startup. Reads after startup are single-writer
 * / never-mutated-again, so a plain size_t is fine. */
static size_t runtime_page_size = LC_PAGE_SIZE;

size_t lc_runtime_page_size(void) {
    return runtime_page_size;
}

/* --- Startup data: argc, argv, envp and the auxiliary vector --- */

/* What lc_runtime_init found on the stack the kernel set up at exec, which
 * stays mapped and unmoved until the process exits or execs. Written once,
 * before main and before any thread, and only read after, as runtime_page_size
 * is. Until then argv and envp are an empty list, which the initializers set,
 * so that the accessors test nothing and take no variable's address, and
 * runtime_auxv is NULL. The library only reads the lists and the strings, so
 * they are const here, which tools/api-snapshot.sh needs to see to call the
 * accessors clone-safe; the accessors give them with main's types. */
static const char *const  runtime_no_strings[1] = { NULL };
static int                runtime_argc;
static const char *const *runtime_argv = runtime_no_strings;
static const char *const *runtime_envp = runtime_no_strings;
static const uint64_t    *runtime_auxv;             /* type and value pairs, to LC_AT_NULL */

int lc_runtime_argc(void) {
    return runtime_argc;
}

char **lc_runtime_argv(void) {
    return (char **)runtime_argv;
}

char **lc_runtime_envp(void) {
    return (char **)runtime_envp;
}

/* Defined before lc_runtime_init, which calls it: tests/test_runtime.c
 * compiles a copy of this file in which <lightc/memory.h> declares none of
 * the renamed functions. */
lc_result lc_auxv_get(uint64_t type) {
    if (type == LC_AT_NULL || runtime_auxv == NULL) return lc_err(LC_ERR_NOENT);
    for (const uint64_t *aux = runtime_auxv; aux[0] != LC_AT_NULL; aux += 2)
        if (aux[0] == type) return lc_ok((int64_t)aux[1]);
    return lc_err(LC_ERR_NOENT);
}

lc_result_ptr lc_env_get(const char *name, size_t length) {
    /* No variable has such a name. Ruling out '=' and NUL also keeps the
     * comparison below inside each entry: a byte of the entry that equals
     * the name's is neither its NUL nor its '='. */
    if (name == NULL || length == 0) return lc_err_ptr(LC_ERR_INVAL);
    for (size_t i = 0; i < length; i++)
        if (name[i] == '=' || name[i] == '\0') return lc_err_ptr(LC_ERR_INVAL);

    for (const char *const *e = runtime_envp; *e != NULL; e++) {
        const char *entry = *e;
        size_t i = 0;
        while (i < length && entry[i] == name[i]) i++;
        if (i == length && entry[length] == '=') return lc_ok_ptr((char *)entry + length + 1);
    }
    return lc_err_ptr(LC_ERR_NOENT);
}

/* _start calls this through a weak reference, so a program that uses
 * nothing of this file, neither the startup data, the page size, an arena
 * nor lc_allocate_pages, links no memory.o and skips the call.
 * What it sets is static to this file and read only by the functions above,
 * so a program that links any of them links this one too, and _start calls
 * it: each reader of these variables stays in this file (see
 * arch/x86_64/start.S). */
void lc_runtime_init(void *stack_top) {
    if (stack_top == NULL) return;

    /* Stack at entry: [argc][argv[0..argc-1]][NULL][envp...][NULL][auxv...] */
    uint64_t *sp   = (uint64_t *)stack_top;
    uint64_t  argc = sp[0];
    char    **argv = (char **)(sp + 1);
    char    **envp = argv + argc + 1;      /* skip argv and its NULL terminator */

    char **e = envp;
    while (*e != NULL) e++;                 /* walk to the end of envp */
    e++;                                     /* step past NULL — auxv begins here */

    runtime_argc = (int)argc;
    runtime_argv = (const char *const *)argv;
    runtime_envp = (const char *const *)envp;
    runtime_auxv = (const uint64_t *)e;

    /* The first AT_PAGESZ, as lc_auxv_get gives it. A stack without one, or
     * with 0, keeps the page size as it was. */
    lc_result page = lc_auxv_get(LC_AT_PAGESZ);
    if (page.error == 0 && page.value != 0) runtime_page_size = (size_t)page.value;
}

/* --- Raw page allocation --- */

lc_result_ptr lc_allocate_pages(size_t count) {
    /* count * LC_PAGE_SIZE must not wrap — a wrapped value would map a tiny
     * region while the caller believes it owns `count` pages. */
    size_t bytes;
    if (__builtin_mul_overflow(count, (size_t)LC_PAGE_SIZE, &bytes))
        return lc_err_ptr(LC_ERR_NOMEM);
    void *ptr = lc_kernel_map_memory(NULL, bytes,
                                     PROT_READ | PROT_WRITE,
                                     MAP_PRIVATE | MAP_ANONYMOUS,
                                     -1, 0);
    if (ptr == MAP_FAILED) return lc_err_ptr(LC_ERR_NOMEM);
    return lc_ok_ptr(ptr);
}

void lc_free_pages(void *ptr, size_t count) {
    lc_kernel_unmap_memory(ptr, count * LC_PAGE_SIZE);
}

/* --- Arena --- */

lc_arena lc_arena_create(size_t size) {
    lc_arena arena = {0};

    /* Round up to page boundary. A size within a page of SIZE_MAX would wrap
     * to a small one, and an arena of a page would come back as if it were
     * that big: fail instead. */
    if (size > SIZE_MAX - (LC_PAGE_SIZE - 1)) return arena;
    size_t pages = align_up(size, LC_PAGE_SIZE) / LC_PAGE_SIZE;
    if (pages == 0) pages = 1;

    lc_result_ptr alloc = lc_allocate_pages(pages);
    if (lc_ptr_is_err(alloc)) return arena;
    void *mem = alloc.value;

    arena.base = mem;
    arena.capacity = pages * LC_PAGE_SIZE;
    arena.used = 0;

    return arena;
}

void lc_arena_destroy(lc_arena *arena) {
    if (arena->base != NULL) {
        lc_kernel_unmap_memory(arena->base, arena->capacity);
        arena->base = NULL;
        arena->capacity = 0;
        arena->used = 0;
    }
}

void *lc_arena_allocate_aligned(lc_arena *arena, size_t size, size_t alignment) {
    /* align_up masks with alignment - 1, which takes a power of two: 0 gave
     * back memory already handed out, and 24 a misaligned pointer. */
    if (alignment == 0 || (alignment & (alignment - 1)) != 0) return NULL;
    if (arena->base == NULL) return NULL;

    /* Align the address, not the offset: the base is aligned only to the
     * page, so aligning the offset would not honour an alignment above it. */
    uintptr_t next = (uintptr_t)arena->base + arena->used;
    if (alignment - 1 > UINTPTR_MAX - next) return NULL;
    size_t aligned_offset = (size_t)(align_up(next, alignment) - (uintptr_t)arena->base);

    /* Overflow-safe capacity check: aligned_offset + size must not wrap, or a
     * huge `size` would pass the check and hand out overlapping memory. */
    if (aligned_offset > arena->capacity || size > arena->capacity - aligned_offset)
        return NULL;

    void *ptr = arena->base + aligned_offset;
    arena->used = aligned_offset + size;
#if LC_STATS
    arena->alloc_count++;
    if (arena->used > arena->peak_used) arena->peak_used = arena->used;
#endif

    return ptr;
}
