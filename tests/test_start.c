/*
 * test_start — the startup hooks of _start (arch/<arch>/start.S): the
 * setup of main's control block and thread pointer, lc_tcb_bootstrap_main,
 * and the keeping of the startup data, lc_runtime_init, which _start reaches
 * through weak references, so that a program links each only with what
 * needs it.
 *
 * This file builds two suites, which differ only in what they use:
 *
 *   test_start_data  reads the startup data, with lc_runtime_argc,
 *                    lc_runtime_argv, lc_runtime_envp, lc_env_get,
 *                    lc_auxv_get and lc_runtime_page_size, and never
 *                    allocates. It links memory.o, whose lc_runtime_init
 *                    _start must have called for those to give main's
 *                    arguments and the kernel's auxiliary vector, and no
 *                    heap.o or thread.o. It links tcb.o only for the
 *                    stack protector: its functions with an array, and
 *                    the library's in the objects it links, call
 *                    __stack_chk_fail, which tcb.o defines, so _start
 *                    must have run tcb.o's hook before main, which
 *                    installed main's control block and seeded the
 *                    canary. Built and linked with no code built with
 *                    the stack protector, it would link no tcb.o, and
 *                    then no setup of the thread pointer was made, so
 *                    on x86_64 no arch_prctl ran before main; the suite
 *                    checks whichever it links.
 *   test_start_heap  (TEST_START_HEAP) allocates and frees, and of the
 *                    startup data reads only the page size, as the heap
 *                    does. It links heap.o, and so tcb.o, whose setup
 *                    _start must have made before main, so that the
 *                    heap's first read of the thread pointer finds main's
 *                    control block, and memory.o, from which the heap
 *                    takes the page size. The hook seeded the canary
 *                    too.
 *
 * Each finds what it links through weak references of its own to the two
 * hooks and to main's control block: the address of one whose object the
 * program does not link is NULL. tests/test.h, which both link, reads
 * lc_env_get and forks with lc_kernel_fork, which reaches the heap's fork
 * hooks through weak references, so the harness allocates nothing and
 * links no heap.o. The auxiliary vector is compared with /proc/self/auxv,
 * read with the inline system calls of <lightc/syscall.h>, which link no
 * object of their own but syscall.o. ci/consumer.sh builds both suites with
 * lightc.pc's flags, runs them, and checks their link maps and, with nm,
 * that each hook is defined where an object that reads what it sets up is
 * linked.
 *
 * Neither suite starts a thread, and each test runs in a child of its own,
 * which TEST_RUN forks: a thread pointer read in a test is the one main
 * had, which a fork keeps, so main reads it before anything else and the
 * tests compare with that.
 */

#include "test.h"
#include <lightc/memory.h>
#include <lightc/syscall.h>
#if TEST_START_HEAP
#include <lightc/heap.h>
#include "../src/tcb.h"      /* lc_tcb, lc_tcb_main, lc_tcb_thread_pointer */
#endif

/* The hooks of _start and main's control block, as weak references of
 * this suite's own: NULL where the program links no tcb.o or memory.o. A
 * weak reference takes no object out of liblightc.a, so these change
 * nothing of what the suite links. lc_runtime_init is declared by
 * <lightc/memory.h>, and the heap suite's control block by src/tcb.h,
 * whose reference links tcb.o into it, as heap.o's does; the pragmas make
 * this suite's references weak. */
#if TEST_START_HEAP
#pragma weak lc_tcb_bootstrap_main
#pragma weak lc_tcb_main
#else
[[gnu::weak]] void lc_tcb_bootstrap_main(void *stack);
[[gnu::weak]] extern unsigned char lc_tcb_main[];
/* The hooks of a fork in heap.o and thread.o, which process.c names
 * through weak references, as weak references of this suite's own: NULL,
 * as the suite links neither. */
[[gnu::weak]] void lc_heap_fork_prepare(void);
[[gnu::weak]] void lc_thread_fork_child(void);
#endif
#pragma weak lc_runtime_init

/* The stack protector's canary on aarch64, in tcb.o: a weak reference of
 * this suite's own, NULL where the program links no tcb.o. */
#if defined(__aarch64__)
[[gnu::weak]] extern uintptr_t __stack_chk_guard;
#endif

/* Whether this file is built with the stack protector: its functions with
 * an array then call __stack_chk_fail, which links tcb.o. */
#if defined(__SSP__) || defined(__SSP_STRONG__) || defined(__SSP_ALL__) || defined(__SSP_EXPLICIT__)
#define TEST_START_SSP 1
#else
#define TEST_START_SSP 0
#endif

/* The entry point, which the kernel gives as AT_ENTRY: _start, or in a
 * static PIE _start_pie (arch/<arch>/start_pie.S), which relocates the
 * program and goes on as _start. Only a PIE's link has _start_pie: the
 * weak reference takes no object out of liblightc.a, and is 0 in a static
 * executable. */
extern void _start(void);
[[gnu::weak]] void _start_pie(void);
#define ENTRY_POINT ((uintptr_t)_start_pie != 0 ? (uintptr_t)_start_pie : (uintptr_t)_start)

static int    main_argc;
static char **main_argv;
static char **main_envp;

/* The thread pointer as main found it, before the harness or a test ran:
 * FS's base on x86_64, TPIDR_EL0 on aarch64. */
static uintptr_t main_thread_pointer;
static bool      main_thread_pointer_read;

/* The stack protector's canary as main found it: the word at %fs:0x28 on
 * x86_64, __stack_chk_guard on aarch64; 0 where the program links no
 * tcb.o, whose hook seeds it. */
static uint64_t main_canary;

static void read_canary(void) {
#if defined(__x86_64__)
    if (main_thread_pointer_read && main_thread_pointer != 0)
        __asm__ volatile("movq %%fs:0x28, %0" : "=r"(main_canary));
#elif defined(__aarch64__)
    if (&__stack_chk_guard != NULL) main_canary = __stack_chk_guard;
#endif
}

/* The canary _start's hook seeds (src/tcb.c): the first 8 of the 16
 * bytes AT_RANDOM names, as a word whose lowest byte is then 0; 0 when
 * the auxiliary vector has no AT_RANDOM. */
static uint64_t seeded_canary(void) {
    lc_result random = lc_auxv_get(LC_AT_RANDOM);
    if (random.error != 0 || random.value == 0) return 0;
    const uint8_t *bytes = (const uint8_t *)(uintptr_t)random.value;
    uint64_t seed = 0;
    for (unsigned i = 0; i < 8; i++) seed |= (uint64_t)bytes[i] << (8 * i);
    return seed & ~(uint64_t)0xff;
}

#if defined(__x86_64__)
#define ARCH_GET_FS_CODE 0x1003     /* ARCH_GET_FS of <asm/prctl.h> */
#endif

/* Reads this thread's thread pointer, or returns false when it cannot. */
static bool read_thread_pointer(uintptr_t *out) {
#if defined(__x86_64__)
    uint64_t base = 0;
    if (lc_syscall2(SYS_arch_prctl, ARCH_GET_FS_CODE, (int64_t)(uintptr_t)&base) != 0) return false;
    *out = (uintptr_t)base;
    return true;
#elif defined(__aarch64__)
    uintptr_t base;
    __asm__ volatile("mrs %0, tpidr_el0" : "=r"(base));
    *out = base;
    return true;
#endif
}

/* ===== /proc/self/auxv, the kernel's copy of the auxiliary vector ===== */

/* Room for 128 pairs: Linux 6.x gives about 25, qemu-user fewer. */
#define AUXV_BYTES 2048

static uint64_t auxv_words[AUXV_BYTES / 8];
static size_t   auxv_pairs;             /* up to and without AT_NULL */

/* Reads /proc/self/auxv into auxv_words with raw system calls, which
 * allocate nothing. False when it cannot be read whole or has no AT_NULL. */
static bool read_proc_auxv(void) {
    lc_sysret fd = lc_kernel_open_file("/proc/self/auxv", O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return false;
    size_t got = 0;
    for (;;) {
        if (got == sizeof auxv_words) break;
        lc_sysret n = lc_kernel_read_retry((int32_t)fd, (uint8_t *)auxv_words + got,
                                           sizeof auxv_words - got);
        if (n <= 0) {
            if (n < 0) got = 0;
            break;
        }
        got += (size_t)n;
    }
    (void)lc_kernel_close_file((int32_t)fd);
    for (size_t i = 0; i + 1 < got / 8; i += 2) {
        if (auxv_words[i] == LC_AT_NULL) {
            auxv_pairs = i / 2;
            return true;
        }
    }
    return false;
}

/* The value of the first entry of `type` in /proc/self/auxv, which must
 * have been read. */
static bool proc_auxv_value(uint64_t type, uint64_t *value) {
    for (size_t i = 0; i < auxv_pairs; i++) {
        if (auxv_words[2 * i] == type) {
            *value = auxv_words[2 * i + 1];
            return true;
        }
    }
    return false;
}

/* The page size of /proc/self/auxv is the one the library gives: the heap
 * suite takes it from memory.o, which the heap needs, the data suite from
 * the startup data it reads. Either way _start called lc_runtime_init. */
static void test_page_size_is_the_kernels(void) {
    TEST_REQUIRE(read_proc_auxv());
    uint64_t page = 0;
    TEST_REQUIRE(proc_auxv_value(LC_AT_PAGESZ, &page));
    TEST_ASSERT_EQ((uint64_t)lc_runtime_page_size(), page);
}

#if !TEST_START_HEAP

/* ===== test_start_data: the startup data, and no heap ===== */

/* lc_runtime_init was linked and run: the startup data is main's. */
static void test_startup_data_is_mains(void) {
    TEST_REQUIRE(lc_runtime_init != NULL);
    TEST_ASSERT_EQ(lc_runtime_argc(), main_argc);
    TEST_ASSERT(lc_runtime_argv() == main_argv);
    TEST_ASSERT(lc_runtime_envp() == main_envp);
    TEST_REQUIRE(main_argc >= 1);
    TEST_ASSERT(lc_runtime_argv()[0] == main_argv[0]);
    TEST_ASSERT(lc_runtime_argv()[main_argc] == NULL);
}

/* lc_env_get finds the first variable of main's environment in place. The
 * runner, tests/run.sh, and qemu-user both pass an environment. */
static void test_env_get_finds_mains_variable(void) {
    if (main_envp[0] == NULL) {
        TEST_SKIP("main has no environment");
        return;
    }
    const char *entry = main_envp[0];
    size_t name_length = 0;
    while (entry[name_length] != '\0' && entry[name_length] != '=') name_length++;
    if (entry[name_length] != '=' || name_length == 0) {
        TEST_SKIP("the first entry of the environment is not NAME=value");
        return;
    }
    lc_result_ptr value = lc_env_get(entry, name_length);
    TEST_REQUIRE_PTR_OK(value);
    TEST_ASSERT(value.value == entry + name_length + 1);
}

/* Each entry of /proc/self/auxv is the one lc_auxv_get gives for its type,
 * the first of its type, and AT_ENTRY is the entry point. */
static void test_auxv_is_the_kernels(void) {
    TEST_REQUIRE(read_proc_auxv());
    TEST_REQUIRE(auxv_pairs > 0);
    size_t wrong = 0;
    for (size_t i = 0; i < auxv_pairs; i++) {
        uint64_t type = auxv_words[2 * i], value = 0;
        TEST_REQUIRE(proc_auxv_value(type, &value));
        lc_result r = lc_auxv_get(type);
        if (r.error != 0 || (uint64_t)r.value != value) wrong++;
    }
    TEST_ASSERT_EQ(wrong, (size_t)0);
    lc_result entry = lc_auxv_get(LC_AT_ENTRY);
    TEST_REQUIRE_OK(entry);
    TEST_ASSERT_EQ((uint64_t)entry.value, (uint64_t)ENTRY_POINT);
}

/* No heap.o or thread.o. tcb.o only where code built with the stack
 * protector needs it, as this file's is in the tree's builds: then _start
 * ran its hook before main, the thread pointer is main's control block,
 * lc_tcb_main, at its start on x86_64 and below its last 16 bytes on
 * aarch64, and the canary is the seed of AT_RANDOM. Without tcb.o neither
 * the hook nor main's block is linked, and nothing set the thread pointer
 * or a canary before main: the kernel starts the thread pointer at 0 on
 * both arches. */
static void test_no_heap_and_a_block_only_for_the_stack_protector(void) {
    TEST_ASSERT(lc_heap_fork_prepare == NULL);
    TEST_ASSERT(lc_thread_fork_child == NULL);
    TEST_REQUIRE(main_thread_pointer_read);
    if (TEST_START_SSP) TEST_ASSERT(lc_tcb_bootstrap_main != NULL);
    if (lc_tcb_bootstrap_main == NULL) {
        TEST_ASSERT(lc_tcb_main == NULL);
        TEST_ASSERT_EQ((uint64_t)main_thread_pointer, (uint64_t)0);
        TEST_ASSERT_EQ(main_canary, (uint64_t)0);
        return;
    }
    TEST_REQUIRE(lc_tcb_main != NULL);
#if defined(__x86_64__)
    TEST_ASSERT_EQ((uint64_t)main_thread_pointer, (uint64_t)(uintptr_t)lc_tcb_main);
#else
    TEST_ASSERT(main_thread_pointer > (uintptr_t)lc_tcb_main);
    TEST_ASSERT(main_thread_pointer - (uintptr_t)lc_tcb_main < 4096);
#endif
    TEST_ASSERT(main_canary != 0);
    TEST_ASSERT_EQ(main_canary, seeded_canary());
}

#else

/* ===== test_start_heap: the heap, and its setup before main ===== */

/* tcb.o and memory.o are linked, so both hooks are, and _start ran the
 * control block's before main: the thread pointer is main's block's, which
 * on x86_64 is the block's own address, whose first word, the read of
 * %fs:0, is that address again, and whose canary at %fs:0x28 is the seed
 * of AT_RANDOM; on aarch64 it is the address of the block's last 16
 * bytes, which are 0, and the seed is in __stack_chk_guard. */
static void test_heap_setup_ran_before_main(void) {
    TEST_REQUIRE(lc_tcb_bootstrap_main != NULL);
    TEST_REQUIRE((void *)&lc_tcb_main != NULL);
    TEST_ASSERT(lc_runtime_init != NULL);
    TEST_REQUIRE(main_thread_pointer_read);
    TEST_ASSERT_EQ((uint64_t)main_thread_pointer, (uint64_t)lc_tcb_thread_pointer(&lc_tcb_main));
#if defined(__x86_64__)
    TEST_ASSERT(*(void *const *)main_thread_pointer == (void *)&lc_tcb_main);
    TEST_ASSERT_EQ((uint64_t)((const uint64_t *)main_thread_pointer)[5], main_canary);
#else
    TEST_ASSERT_EQ(((const uint64_t *)main_thread_pointer)[0], (uint64_t)0);
    TEST_ASSERT_EQ(((const uint64_t *)main_thread_pointer)[1], (uint64_t)0);
#endif
    TEST_ASSERT(main_canary != 0);
    TEST_ASSERT_EQ(main_canary, seeded_canary());
}

/* The main thread allocates, small blocks and a large one, writes them and
 * frees them; its thread pointer then names its own heap state. */
static void test_heap_allocates_on_the_main_thread(void) {
    size_t sizes[] = { 1, 48, 4096, 4097, 1 << 20 };
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        lc_result_ptr block = lc_heap_allocate(sizes[i]);
        TEST_REQUIRE_PTR_OK(block);
        lc_bytes_fill(block.value, 0x5a, sizes[i]);
        TEST_ASSERT_EQ(((uint8_t *)block.value)[sizes[i] - 1], (uint8_t)0x5a);
        lc_heap_free(block.value);
    }
    /* The thread pointer stays main's block's; the block now holds main's
     * heap state. */
    uintptr_t now = 0;
    TEST_REQUIRE(read_thread_pointer(&now));
    TEST_ASSERT_EQ((uint64_t)now, (uint64_t)main_thread_pointer);
    TEST_ASSERT(lc_tcb_main.heap != NULL);
}

#endif

int main(int argc, char **argv, char **envp) {
    main_thread_pointer_read = read_thread_pointer(&main_thread_pointer);
    read_canary();
    main_argc = argc;
    main_argv = argv;
    main_envp = envp;
    test_init(argc, argv);
    TEST_RUN(test_page_size_is_the_kernels);
#if !TEST_START_HEAP
    TEST_RUN(test_startup_data_is_mains);
    TEST_RUN(test_env_get_finds_mains_variable);
    TEST_RUN(test_auxv_is_the_kernels);
    TEST_RUN(test_no_heap_and_a_block_only_for_the_stack_protector);
#else
    TEST_RUN(test_heap_setup_ran_before_main);
    TEST_RUN(test_heap_allocates_on_the_main_thread);
#endif
    return test_main();
}
