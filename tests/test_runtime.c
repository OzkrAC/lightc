/*
 * test_runtime — the startup data that lc_runtime_init keeps: argc, argv,
 * envp and the auxiliary vector, as lc_runtime_argc, lc_runtime_argv,
 * lc_runtime_envp, lc_auxv_get and lc_env_get give them.
 *
 * The library's copy, which _start initialized, is checked against what
 * main was given and against /proc/self/auxv, the kernel's copy of the
 * auxiliary vector. To check lc_env_get on an environment a runner sets,
 * the suite executes its own binary again with arguments and an
 * environment of its choosing, and that copy, which finds CHILD_MARK in its
 * environment, checks them instead of running the suite. That environment
 * has one entry of each name, each with a '=', which qemu-user, CI's
 * aarch64 lane, passes on as it is; the entries with no '=', with the empty
 * name or with a name given before are checked on a stack built by hand.
 * Under qemu-user without a binfmt handler for the guest arch, the host
 * kernel cannot exec the binary and execve fails with ENOEXEC: that test
 * skips then, as test_harness's re-executing test does.
 *
 * The suite also compiles a second copy of src/memory.c, with each of its
 * functions renamed fresh_*, whose state is its own: _start never
 * initialized it, as lightc's _start does not initialize the copy a plugin
 * that links liblightc.a would have, so it shows what the functions give
 * before lc_runtime_init. Stacks built by hand go to fresh_runtime_init, so
 * the library's copy keeps pointing at the real one.
 *
 * Last, it checks that a signal frame, of the AT_MINSIGSTKSZ bytes the
 * kernel says one needs, takes at most half of a coroutine's stack. The
 * smallest stack of a thread, lc_thread_min_stack_size(), is checked so by
 * tests/regress/THR-min-stack-sigframe.c: on an x86_64 host with AMX a
 * frame took more than half of LC_THREAD_MIN_STACK_SIZE, to which the
 * least stack was then held.
 */

#include "test.h"
#include <lightc/coroutine.h>
#include <lightc/heap.h>
#include <lightc/io.h>
#include <lightc/memory.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>

/* ===== A copy of src/memory.c that _start never initialized ===== */

/* Every function memory.c defines, renamed, so that this copy and its state
 * are apart from the library's. <lightc/memory.h> is included above, so
 * memory.c's #include of it declares nothing: each renamed function is
 * declared by its definition, which comes before its first call there. */
#define lc_runtime_page_size      fresh_runtime_page_size
#define lc_runtime_init           fresh_runtime_init
#define lc_runtime_argc           fresh_runtime_argc
#define lc_runtime_argv           fresh_runtime_argv
#define lc_runtime_envp           fresh_runtime_envp
#define lc_auxv_get               fresh_auxv_get
#define lc_env_get                fresh_env_get
#define lc_allocate_pages         fresh_allocate_pages
#define lc_free_pages             fresh_free_pages
#define lc_arena_create           fresh_arena_create
#define lc_arena_destroy          fresh_arena_destroy
#define lc_arena_allocate_aligned fresh_arena_allocate_aligned
#include "../src/memory.c"
#undef lc_runtime_page_size
#undef lc_runtime_init
#undef lc_runtime_argc
#undef lc_runtime_argv
#undef lc_runtime_envp
#undef lc_auxv_get
#undef lc_env_get
#undef lc_allocate_pages
#undef lc_free_pages
#undef lc_arena_create
#undef lc_arena_destroy
#undef lc_arena_allocate_aligned

#if defined(__x86_64__)
#define THIS_ARCH "x86_64"
/* MINSIGSTKSZ of <asm/signal.h>: what a signal frame needs where the kernel
 * gives no AT_MINSIGSTKSZ, as x86_64's before 5.14 do. It is too small for
 * a frame with AVX-512 state, so the check is weaker there. */
#define UAPI_MINSIGSTKSZ 2048
#elif defined(__aarch64__)
#define THIS_ARCH "aarch64"
#define UAPI_MINSIGSTKSZ 5120
#endif

/* The entry point, which the kernel gives as AT_ENTRY: _start, or in a
 * static PIE _start_pie (arch/<arch>/start_pie.S), which relocates the
 * program and goes on as _start. Only a PIE's link has _start_pie: the
 * weak reference takes no object out of liblightc.a, and is 0 in a static
 * executable. */
extern void _start(void);
[[gnu::weak]] void _start_pie(void);
#define ENTRY_POINT ((uintptr_t)_start_pie != 0 ? (uintptr_t)_start_pie : (uintptr_t)_start)

/* A string literal and its length, for the (name, length) of lc_env_get. */
#define NAME(s) s, sizeof(s) - 1

typedef lc_result_ptr (*env_get_fn)(const char *name, size_t length);

static int    main_argc;
static char **main_argv;
static char **main_envp;

static bool text_equal(const char *a, const char *b) {
    return lc_string_equal(a, lc_string_length(a), b, lc_string_length(b));
}

/* Whether `path` names this suite's binary: its last component is
 * test_runtime. */
static bool names_this_suite(const char *path) {
    size_t length = lc_string_length(path), start = length;
    while (start > 0 && path[start - 1] != '/') start--;
    return lc_string_equal(path + start, length - start, NAME("test_runtime"));
}

/* ===== The arguments and the environment the runner sets ===== */

/* In the environment of the re-executed suite, which then checks the
 * startup data below instead of running its tests. */
#define CHILD_MARK     "LIGHTC_TEST_RUNTIME_CHILD"
#define CHILD_SKIPPED  77      /* execve failed with ENOEXEC */
#define CHILD_NO_EXEC  127     /* execve failed otherwise */
#define ERRNO_NOEXEC   8       /* ENOEXEC: exec format error */

/* The suite's own path, from /proc/self/exe: the re-executed suite's path
 * and its argv[0]. Under qemu-user with a binfmt handler that does not keep
 * argv[0], the guest's argv[0] is the path executed, so the two are one. */
static char self_path[4096];

static bool find_self(void) {
    lc_sysret n = lc_kernel_readlinkat(AT_FDCWD, "/proc/self/exe", self_path, sizeof self_path - 1);
    if (n <= 0) return false;
    self_path[n] = '\0';
    return true;
}

static char *child_argv[] = { self_path, "one", "", "--three", NULL };
#define CHILD_ARGC 4

/* The environment of the re-executed suite: one entry of each name, each
 * with a '='. qemu-user, which CI's aarch64 lane runs the suites under,
 * rebuilds the environment it gives the guest: it drops an entry with no
 * '=' and keeps only the first entry of a name. So the other kinds of
 * entry are in edge_envp, on a stack built by hand. */
static char *child_envp[] = {
    CHILD_MARK "=1",
    "EMPTY=",
    "EQ=x=y",
    "LONGER=1",
    NULL,
};
#define CHILD_ENVC 4

/* An environment with an entry of each kind lc_env_get tells apart. */
static char *edge_envp[] = {
    CHILD_MARK "=1",
    "TWICE=first",
    "BARE",             /* no '=': no variable */
    "=nameless",        /* the empty name: no variable either */
    "EMPTY=",
    "EQ=x=y",
    "TWICE=second",
    "LONGER=1",
    NULL,
};

/* `get` finds `length` bytes at `name` with the value `value`, which starts
 * just past the '=' of `entry`. */
static void expect_found(env_get_fn get, const char *name, size_t length,
                         const char *value, const char *entry) {
    lc_result_ptr r = get(name, length);
    if (r.error != 0) {
        _test_print_text("  not found: ");
        lc_print_string(TEST_FD, name, length);
        lc_print_newline(TEST_FD);
    }
    TEST_REQUIRE_PTR_OK(r);
    const char *got = r.value;
    TEST_ASSERT(text_equal(got, value));
    size_t name_length = 0;
    while (entry[name_length] != '=') name_length++;
    TEST_ASSERT_EQ(got, entry + name_length + 1);
}

/* `get` fails for `length` bytes at `name` with `error`. */
static void expect_error(env_get_fn get, const char *name, size_t length, int32_t error) {
    lc_result_ptr r = get(name, length);
    if (r.error != error) {
        _test_print_text("  for ");
        if (name != NULL) lc_print_string(TEST_FD, name, length);
        else _test_print_text("NULL");
        _test_print_text(": ");
        _test_print_text(lc_error_name(r.error));
        lc_print_newline(TEST_FD);
    }
    TEST_ASSERT_EQ(r.error, error);
    TEST_ASSERT_NULL(r.value);
}

/* What `get` gives for the entries of edge_envp, at `envp`. */
static void check_environment(env_get_fn get, char **envp) {
    /* A variable is found, and so is one set twice: its first entry. Only
     * the first `length` bytes of the name count. */
    expect_found(get, NAME(CHILD_MARK), "1", envp[0]);
    expect_found(get, NAME("TWICE"), "first", envp[1]);
    expect_found(get, "TWICEX", 5, "first", envp[1]);
    expect_found(get, NAME("EMPTY"), "", envp[4]);
    expect_found(get, NAME("EQ"), "x=y", envp[5]);
    expect_found(get, NAME("LONGER"), "1", envp[7]);
    /* An entry with no '=' defines no variable, a prefix is no name, and an
     * unset variable is not found. */
    expect_error(get, NAME("BARE"), LC_ERR_NOENT);
    expect_error(get, NAME("LONG"), LC_ERR_NOENT);
    expect_error(get, NAME("LIGHTC_TEST_RUNTIME_UNSET"), LC_ERR_NOENT);
    /* No variable has the empty name, or one with '=' or NUL in it: the
     * entry =nameless is never found, nor is EQ=x=y by "EQ=x". */
    expect_error(get, NAME(""), LC_ERR_INVAL);
    expect_error(get, NULL, 0, LC_ERR_INVAL);
    expect_error(get, NAME("=nameless"), LC_ERR_INVAL);
    expect_error(get, NAME("EQ=x"), LC_ERR_INVAL);
    expect_error(get, NAME("EMPTY\0"), LC_ERR_INVAL);
}

/* What the re-executed suite checks: the arguments and the environment
 * the parent gave execve, and AT_EXECFN, the path it executed. */
static void check_as_child(int argc, char **argv, char **envp) {
    TEST_REQUIRE(find_self());
    TEST_ASSERT_EQ(lc_runtime_argc(), argc);
    TEST_ASSERT_EQ(lc_runtime_argv(), argv);
    TEST_ASSERT_EQ(lc_runtime_envp(), envp);

    TEST_REQUIRE_EQ(lc_runtime_argc(), CHILD_ARGC);
    for (int i = 0; i < CHILD_ARGC; i++) {
        TEST_REQUIRE_NOT_NULL(lc_runtime_argv()[i]);
        TEST_ASSERT(text_equal(lc_runtime_argv()[i], child_argv[i]));
    }
    TEST_ASSERT_NULL(lc_runtime_argv()[CHILD_ARGC]);
    TEST_ASSERT(names_this_suite(lc_runtime_argv()[0]));

    for (int i = 0; i < CHILD_ENVC; i++) {
        TEST_REQUIRE_NOT_NULL(lc_runtime_envp()[i]);
        TEST_ASSERT(text_equal(lc_runtime_envp()[i], child_envp[i]));
    }
    TEST_REQUIRE_NULL(lc_runtime_envp()[CHILD_ENVC]);
    /* Each variable, its value just past the '=' of its entry, and not
     * one that is unset. */
    char **envp_got = lc_runtime_envp();
    expect_found(lc_env_get, NAME(CHILD_MARK), "1", envp_got[0]);
    expect_found(lc_env_get, NAME("EMPTY"), "", envp_got[1]);
    expect_found(lc_env_get, NAME("EQ"), "x=y", envp_got[2]);
    expect_found(lc_env_get, NAME("LONGER"), "1", envp_got[3]);
    expect_error(lc_env_get, NAME("LONG"), LC_ERR_NOENT);
    expect_error(lc_env_get, NAME("LIGHTC_TEST_RUNTIME_UNSET"), LC_ERR_NOENT);

    lc_result execfn = lc_auxv_get(LC_AT_EXECFN);
    TEST_REQUIRE_OK(execfn);
    TEST_ASSERT(text_equal((const char *)(uintptr_t)execfn.value, self_path));
}

/* main of the re-executed suite: 0 when every check held. A failed check
 * has printed its FAIL: line. */
static int run_as_child(int argc, char **argv, char **envp) {
    check_as_child(argc, argv, envp);
    return _test_current_failed == 0 ? 0 : 1;
}

/* The parent: executes the suite with child_argv and child_envp, and its
 * copy must exit 0. */
static void test_env_get_finds_what_the_runner_sets(void) {
    TEST_REQUIRE(find_self());
    lc_sysret pid = lc_kernel_fork();
    TEST_REQUIRE(pid >= 0);
    if (pid == 0) {
        lc_sysret ret = lc_kernel_execute(self_path, child_argv, child_envp);
        if (ret == -ERRNO_NOEXEC) lc_kernel_exit(CHILD_SKIPPED);
        _test_print_text("  execve(");
        _test_print_text(self_path);
        _test_print_text(") = ");
        lc_print_signed(TEST_FD, ret);
        lc_print_newline(TEST_FD);
        lc_kernel_exit(CHILD_NO_EXEC);
    }
    int32_t status = 0;
    TEST_REQUIRE_EQ(lc_kernel_wait_for_child((int32_t)pid, &status, 0), pid);
    if (status == CHILD_SKIPPED << 8)
        TEST_SKIP("cannot re-execute the suite binary, execve = -8 "
                  "(ENOEXEC: no binfmt handler for this arch?)");
    TEST_ASSERT_EQ(status, 0);
}

/* ===== Before lc_runtime_init, and stacks built by hand ===== */

/* The fresh copy, which nothing has initialized: no argument, no variable
 * and no entry, and the page size LC_PAGE_SIZE. lc_runtime_init(NULL)
 * changes none of that. Runs before the tests that initialize the copy. */
static void test_before_init_startup_data_is_empty(void) {
    for (int pass = 0; pass < 2; pass++) {
        TEST_ASSERT_EQ(fresh_runtime_argc(), 0);
        TEST_REQUIRE_NOT_NULL(fresh_runtime_argv());
        TEST_ASSERT_NULL(fresh_runtime_argv()[0]);
        TEST_REQUIRE_NOT_NULL(fresh_runtime_envp());
        TEST_ASSERT_NULL(fresh_runtime_envp()[0]);
        TEST_ASSERT_EQ(fresh_runtime_page_size(), (size_t)LC_PAGE_SIZE);
        uint64_t types[] = { LC_AT_NULL, LC_AT_PAGESZ, LC_AT_RANDOM, LC_AT_MINSIGSTKSZ, 1000 };
        for (size_t i = 0; i < sizeof types / sizeof types[0]; i++)
            TEST_ASSERT_EQ(fresh_auxv_get(types[i]).error, LC_ERR_NOENT);
        expect_error(fresh_env_get, NAME("PATH"), LC_ERR_NOENT);
        expect_error(fresh_env_get, NAME(CHILD_MARK), LC_ERR_NOENT);
        expect_error(fresh_env_get, NAME(""), LC_ERR_INVAL);
        fresh_runtime_init(NULL);
    }
}

/* Random bytes, for the AT_RANDOM of the stacks below. */
static uint8_t hand_random[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };

/* A stack as the kernel leaves it at exec, built by hand: argc, argv and
 * its NULL, envp and its NULL, and the auxiliary vector to AT_NULL. Static,
 * as the fresh copy keeps pointing into it. */
static uint64_t hand_stack[64];
static size_t   hand_size;

static void hand_push(uint64_t word) {
    if (hand_size < sizeof hand_stack / sizeof hand_stack[0]) hand_stack[hand_size++] = word;
}

static void hand_push_list(char **list) {
    for (size_t i = 0; list[i] != NULL; i++) hand_push((uint64_t)(uintptr_t)list[i]);
    hand_push(0);
}

static char *hand_argv[] = { "prog", "", NULL };

/* Each kind of entry fresh_runtime_init and fresh_env_get tell apart, and a
 * vector with a value of 64 bits, a type twice, and an entry after its
 * AT_NULL, which is not in the vector. */
static void test_init_parses_a_stack_built_by_hand(void) {
    hand_size = 0;
    hand_push(2);
    hand_push_list(hand_argv);
    hand_push_list(edge_envp);
    size_t envp_at = 1 + 2 + 1;
    hand_push(LC_AT_HWCAP);  hand_push(UINT64_MAX);
    hand_push(LC_AT_PAGESZ); hand_push(16384);
    hand_push(LC_AT_RANDOM); hand_push((uint64_t)(uintptr_t)hand_random);
    hand_push(LC_AT_PAGESZ); hand_push(65536);
    hand_push(LC_AT_NULL);   hand_push(0);
    hand_push(LC_AT_UID);    hand_push(5);
    fresh_runtime_init(hand_stack);

    TEST_ASSERT_EQ(fresh_runtime_argc(), 2);
    TEST_ASSERT_EQ(fresh_runtime_argv(), (char **)(hand_stack + 1));
    TEST_ASSERT(text_equal(fresh_runtime_argv()[0], "prog"));
    TEST_ASSERT(text_equal(fresh_runtime_argv()[1], ""));
    TEST_ASSERT_NULL(fresh_runtime_argv()[2]);
    TEST_ASSERT_EQ(fresh_runtime_envp(), (char **)(hand_stack + envp_at));
    check_environment(fresh_env_get, fresh_runtime_envp());

    /* The 64 bits of an entry come back exactly through .value. */
    lc_result hwcap = fresh_auxv_get(LC_AT_HWCAP);
    TEST_REQUIRE_OK(hwcap);
    TEST_ASSERT_EQ((uint64_t)hwcap.value, UINT64_MAX);
    lc_result random = fresh_auxv_get(LC_AT_RANDOM);
    TEST_REQUIRE_OK(random);
    TEST_ASSERT_EQ((const uint8_t *)(uintptr_t)random.value, (const uint8_t *)hand_random);
    /* The first of two, as the page size is too; nothing after AT_NULL. */
    lc_result page = fresh_auxv_get(LC_AT_PAGESZ);
    TEST_REQUIRE_OK(page);
    TEST_ASSERT_EQ(page.value, (int64_t)16384);
    TEST_ASSERT_EQ(fresh_runtime_page_size(), (size_t)16384);
    TEST_ASSERT_EQ(fresh_auxv_get(LC_AT_UID).error, LC_ERR_NOENT);
    TEST_ASSERT_EQ(fresh_auxv_get(LC_AT_NULL).error, LC_ERR_NOENT);

    /* NULL keeps it all. */
    fresh_runtime_init(NULL);
    TEST_ASSERT_EQ(fresh_runtime_argc(), 2);
    TEST_ASSERT_EQ(fresh_runtime_argv(), (char **)(hand_stack + 1));
    TEST_ASSERT_EQ(fresh_runtime_envp(), (char **)(hand_stack + envp_at));
    TEST_ASSERT_EQ(fresh_auxv_get(LC_AT_PAGESZ).value, (int64_t)16384);
}

/* argc 0, no environment, and a vector whose AT_PAGESZ is 0: the lists are
 * empty, the entry is found, and the page size stays as it was. */
static void test_init_with_no_arguments_and_no_environment(void) {
    static uint64_t first[] = { 0, 0, 0, LC_AT_PAGESZ, 65536, LC_AT_NULL, 0 };
    static uint64_t empty[] = { 0, 0, 0, LC_AT_PAGESZ, 0, LC_AT_NULL, 0 };
    fresh_runtime_init(first);
    TEST_ASSERT_EQ(fresh_runtime_page_size(), (size_t)65536);
    fresh_runtime_init(empty);
    TEST_ASSERT_EQ(fresh_runtime_argc(), 0);
    TEST_ASSERT_NULL(fresh_runtime_argv()[0]);
    TEST_ASSERT_NULL(fresh_runtime_envp()[0]);
    TEST_ASSERT_EQ(fresh_runtime_envp(), (char **)(empty + 2));
    expect_error(fresh_env_get, NAME("PATH"), LC_ERR_NOENT);
    lc_result page = fresh_auxv_get(LC_AT_PAGESZ);
    TEST_ASSERT_OK(page);
    TEST_ASSERT_EQ(page.value, (int64_t)0);
    TEST_ASSERT_EQ(fresh_runtime_page_size(), (size_t)65536);
    TEST_ASSERT_EQ(fresh_auxv_get(LC_AT_RANDOM).error, LC_ERR_NOENT);
}

/* ===== The library's copy, which _start initialized ===== */

/* What main was given, as _start computed it from the same stack. The
 * fresh copy's stacks above changed none of it. */
static void test_accessors_give_mains_arguments(void) {
    TEST_ASSERT_EQ(lc_runtime_argc(), main_argc);
    TEST_ASSERT_EQ(lc_runtime_argv(), main_argv);
    TEST_ASSERT_EQ(lc_runtime_envp(), main_envp);
    TEST_ASSERT_NULL(lc_runtime_argv()[lc_runtime_argc()]);
}

static void test_argv0_names_the_test_binary(void) {
    TEST_REQUIRE(lc_runtime_argc() >= 1);
    const char *argv0 = lc_runtime_argv()[0];
    TEST_REQUIRE_NOT_NULL(argv0);
    _test_print_text("  argv[0]: ");
    _test_print_text(argv0);
    lc_print_newline(TEST_FD);
    TEST_ASSERT(names_this_suite(argv0));
}

static void test_auxv_page_size_is_the_runtime_page_size(void) {
    lc_result page = lc_auxv_get(LC_AT_PAGESZ);
    TEST_REQUIRE_OK(page);
    TEST_ASSERT_EQ((uint64_t)page.value, (uint64_t)lc_runtime_page_size());
}

/* AT_NULL, which only ends the vector, AT_NOTELF (10), which Linux's ELF
 * loader never gives, 18, which <linux/auxvec.h> reserves, and numbers no
 * type has. */
static void test_auxv_unknown_type_is_noent(void) {
    uint64_t types[] = { LC_AT_NULL, 10, 18, 1000, 4096, UINT64_MAX };
    for (size_t i = 0; i < sizeof types / sizeof types[0]; i++) {
        lc_result r = lc_auxv_get(types[i]);
        TEST_ASSERT_EQ(r.error, LC_ERR_NOENT);
        TEST_ASSERT_EQ(r.value, (int64_t)0);
    }
}

/* Each entry of /proc/self/auxv, the copy of the vector the kernel keeps,
 * is the one lc_auxv_get gives for its type, and lc_auxv_get finds no type
 * up to 1023 that is not there. */
static void test_auxv_matches_proc_self_auxv(void) {
    uint8_t *data = NULL;
    size_t size = 0;
    TEST_REQUIRE_OK(lc_file_read_all("/proc/self/auxv", &data, &size));
    size_t pairs = size / 16, end = pairs;
    for (size_t i = 0; i < pairs; i++) {
        uint64_t type;
        lc_bytes_copy(&type, data + 16 * i, 8);
        if (type == LC_AT_NULL) { end = i; break; }
    }
    TEST_ASSERT(end < pairs);   /* it ends with AT_NULL */

    size_t matched = 0, wrong = 0;
    for (size_t i = 0; i < end; i++) {
        uint64_t type, value, other;
        lc_bytes_copy(&type, data + 16 * i, 8);
        lc_bytes_copy(&value, data + 16 * i + 8, 8);
        bool repeated = false;
        for (size_t j = 0; j < i; j++) {
            lc_bytes_copy(&other, data + 16 * j, 8);
            if (other == type) repeated = true;
        }
        if (repeated) continue;   /* lc_auxv_get gives the first */
        lc_result r = lc_auxv_get(type);
        if (r.error != 0 || (uint64_t)r.value != value) {
            _test_print_text("  type ");
            lc_print_unsigned(TEST_FD, type);
            _test_print_text(": /proc/self/auxv has ");
            lc_print_hex(TEST_FD, value);
            _test_print_text(", lc_auxv_get gives ");
            if (r.error != 0) _test_print_text(lc_error_name(r.error));
            else lc_print_hex(TEST_FD, (uint64_t)r.value);
            lc_print_newline(TEST_FD);
            wrong++;
        }
        matched++;
    }

    size_t extra = 0;
    for (uint64_t type = 0; type < 1024; type++) {
        bool listed = false;
        for (size_t i = 0; i < end && !listed; i++) {
            uint64_t t;
            lc_bytes_copy(&t, data + 16 * i, 8);
            listed = t == type;
        }
        if (listed || lc_auxv_get(type).error == LC_ERR_NOENT) continue;
        _test_print_text("  type ");
        lc_print_unsigned(TEST_FD, type);
        _test_print_text(": found by lc_auxv_get, not in /proc/self/auxv\n");
        extra++;
    }
    lc_heap_free(data);

    _test_print_text("  ");
    lc_print_unsigned(TEST_FD, matched);
    _test_print_text(" entries in /proc/self/auxv\n");
    TEST_ASSERT(matched > 0);
    TEST_ASSERT_EQ(wrong, (size_t)0);
    TEST_ASSERT_EQ(extra, (size_t)0);
}

/* Entries whose value this process can tell: the entry point, the CPU's
 * name, the path it was executed by, 16 random bytes that are not all 0
 * (1 chance in 2^128), the user id, no privilege from exec, and Linux's
 * 100 clock ticks a second on both arches. */
static void test_auxv_entries_hold_what_they_name(void) {
    lc_result entry = lc_auxv_get(LC_AT_ENTRY);
    TEST_ASSERT_OK(entry);
    TEST_ASSERT_EQ((uint64_t)entry.value, (uint64_t)ENTRY_POINT);

    lc_result platform = lc_auxv_get(LC_AT_PLATFORM);
    TEST_REQUIRE_OK(platform);
    TEST_ASSERT(text_equal((const char *)(uintptr_t)platform.value, THIS_ARCH));

    lc_result execfn = lc_auxv_get(LC_AT_EXECFN);
    TEST_REQUIRE_OK(execfn);
    TEST_ASSERT(names_this_suite((const char *)(uintptr_t)execfn.value));

    lc_result random = lc_auxv_get(LC_AT_RANDOM);
    TEST_REQUIRE_OK(random);
    const uint8_t *bytes = (const uint8_t *)(uintptr_t)random.value;
    uint8_t any = 0;
    for (int i = 0; i < 16; i++) any |= bytes[i];
    TEST_ASSERT_NEQ(any, (uint8_t)0);

    lc_result uid = lc_auxv_get(LC_AT_UID);
    TEST_ASSERT_OK(uid);
    TEST_ASSERT_EQ((uint64_t)uid.value, (uint64_t)lc_kernel_getuid());

    lc_result secure = lc_auxv_get(LC_AT_SECURE);
    TEST_ASSERT_OK(secure);
    TEST_ASSERT_EQ(secure.value, (int64_t)0);

    lc_result ticks = lc_auxv_get(LC_AT_CLKTCK);
    TEST_ASSERT_OK(ticks);
    TEST_ASSERT_EQ(ticks.value, (int64_t)100);
}

/* Each variable of main's envp, by its name: the value of its first entry
 * of that name. */
static void test_env_get_finds_each_variable_of_envp(void) {
    char **envp = lc_runtime_envp();
    size_t found = 0;
    for (size_t i = 0; envp[i] != NULL; i++) {
        const char *entry = envp[i];
        size_t length = 0;
        while (entry[length] != '\0' && entry[length] != '=') length++;
        if (length == 0 || entry[length] != '=') continue;   /* no variable */
        const char *first = entry;
        for (size_t j = 0; j < i && first == entry; j++) {
            size_t k = 0;
            while (k < length && envp[j][k] == entry[k]) k++;
            if (k == length && envp[j][length] == '=') first = envp[j];
        }
        lc_result_ptr r = lc_env_get(entry, length);
        TEST_ASSERT_PTR_OK(r);
        TEST_ASSERT_EQ((const char *)r.value, first + length + 1);
        found++;
    }
    _test_print_text("  ");
    lc_print_unsigned(TEST_FD, found);
    _test_print_text(" variables in main's envp\n");
}

/* Names no variable has, and one that is not set. */
static void test_env_get_rejects_names_no_variable_has(void) {
    expect_error(lc_env_get, NAME(""), LC_ERR_INVAL);
    expect_error(lc_env_get, NULL, 0, LC_ERR_INVAL);
    expect_error(lc_env_get, NULL, 4, LC_ERR_INVAL);
    expect_error(lc_env_get, NAME("PATH=/bin"), LC_ERR_INVAL);
    expect_error(lc_env_get, NAME("PA\0TH"), LC_ERR_INVAL);
    expect_error(lc_env_get, NAME("LIGHTC_TEST_RUNTIME_UNSET"), LC_ERR_NOENT);
}

/* ===== Signal frames on the smallest stacks ===== */

/* The room a frame of `frame` bytes leaves on a stack of `size`, against
 * half of it: a frame should take at most that, so that the other half is
 * left for the code the signal interrupts and the handler. */
static void print_frame_room(const char *what, uint64_t size, uint64_t frame) {
    _test_print_text("  ");
    _test_print_text(what);
    _test_print_text(": ");
    lc_print_unsigned(TEST_FD, size);
    _test_print_text(" bytes, ");
    lc_print_unsigned(TEST_FD, frame <= size ? size - frame : 0);
    _test_print_text(" left after a frame, which may take ");
    lc_print_unsigned(TEST_FD, size / 2);
    lc_print_newline(TEST_FD);
}

/* AT_MINSIGSTKSZ grows with the register state a signal frame saves: AVX-512
 * and AMX on x86_64, SVE and SME on aarch64. The thread stack of
 * LC_THREAD_MIN_STACK_SIZE is printed, and THR-min-stack-sigframe checks
 * it. */
static void test_signal_frame_fits_a_coroutine_stack(void) {
    lc_result r = lc_auxv_get(LC_AT_MINSIGSTKSZ);
    uint64_t frame;
    if (r.error == 0) {
        frame = (uint64_t)r.value;
        _test_print_text("  AT_MINSIGSTKSZ: ");
        TEST_ASSERT(frame > 0);
    } else {
        TEST_ASSERT_EQ(r.error, LC_ERR_NOENT);
        frame = UAPI_MINSIGSTKSZ;
        _test_print_text("  no AT_MINSIGSTKSZ, as before Linux 5.14 on x86_64: MINSIGSTKSZ, ");
    }
    lc_print_unsigned(TEST_FD, frame);
    _test_print_text(" bytes\n");
    print_frame_room("LC_THREAD_MIN_STACK_SIZE", LC_THREAD_MIN_STACK_SIZE, frame);
    print_frame_room("LC_COROUTINE_STACK_SIZE", LC_COROUTINE_STACK_SIZE, frame);
    TEST_ASSERT(frame <= LC_COROUTINE_STACK_SIZE / 2);
}

/* ===== main ===== */

int main(int argc, char **argv, char **envp) {
    if (lc_env_get(NAME(CHILD_MARK)).error == 0) return run_as_child(argc, argv, envp);
    main_argc = argc;
    main_argv = argv;
    main_envp = envp;
    test_init(argc, argv);

    /* The fresh copy: first before anything initializes it */
    TEST_RUN(test_before_init_startup_data_is_empty);
    TEST_RUN(test_init_parses_a_stack_built_by_hand);
    TEST_RUN(test_init_with_no_arguments_and_no_environment);

    /* The library's copy */
    TEST_RUN(test_accessors_give_mains_arguments);
    TEST_RUN(test_argv0_names_the_test_binary);
    TEST_RUN(test_auxv_page_size_is_the_runtime_page_size);
    TEST_RUN(test_auxv_unknown_type_is_noent);
    TEST_RUN(test_auxv_matches_proc_self_auxv);
    TEST_RUN(test_auxv_entries_hold_what_they_name);
    TEST_RUN(test_env_get_finds_each_variable_of_envp);
    TEST_RUN(test_env_get_rejects_names_no_variable_has);
    TEST_RUN(test_env_get_finds_what_the_runner_sets);

    TEST_RUN(test_signal_frame_fits_a_coroutine_stack);
    return test_main();
}
