/*
 * stress_clone_vm — children of lc_kernel_clone that share the memory and
 * allocate beside their parent's threads, from the review's e17_rawclone,
 * as a lifecycle program of ninja torture.
 *
 * The review's program cloned with CLONE_THREAD, and its child ran on its
 * parent thread's heap state. lc_kernel_clone now refuses CLONE_THREAD, and
 * gives a CLONE_VM child without CLONE_VFORK a control block of its own,
 * at the top of its stack (src/tcb.h), and a heap local of its own,
 * mapped, which the heap gives back once the kernel has cleared its word
 * at the child's exit; a CLONE_VM | CLONE_VFORK child runs on its caller's
 * block and local while the caller waits
 * (tests/regress/HEAP-fork-identity.c, of 2.7). Two tests stress
 * both, while two threads of the parent allocate and free tagged blocks of
 * mixed sizes all along, and a set of the parent's blocks, made before the
 * first child, waits to be checked at the end:
 *
 *   test_clone_vm_children makes CHILDREN children with CLONE_VM, two at a
 *   time, each of which allocates and frees tagged blocks of mixed sizes,
 *   from 24 bytes to 100,000, on the heap's shared pages and large cache,
 *   checks each block's tag before it frees it, and leaves a block that the
 *   parent frees after its exit, into the page of a local whose thread is
 *   gone. Each child's lc_heap_tls_slots must differ from those of the
 *   parent's threads and of the other children alive beside it.
 *
 *   test_clone_vm_vfork_children makes CHILDREN children with CLONE_VM |
 *   CLONE_VFORK, one at a time, as a vfork makes them: each runs on the
 *   main thread's local, as its slots must show, while the parent's two
 *   threads run on theirs.
 *
 * Each prints, in the 3.1 format of tests/heap_policy.h, the guards of
 * HEAP-fork-identity that apply: the children that ran on a local of
 * another thread's alive, and the blocks found overwritten, both of which
 * must be none. Each child also exits 0 within CHILD_LIMIT_MS.
 *
 * qemu-user refuses CLONE_VM without CLONE_THREAD, and makes CLONE_VFORK a
 * fork, whose child shares no memory: so both tests skip there, as the
 * comment of ci/qemu-skips.txt on the torture programs says.
 */

#include "test.h"
#include "torture.h"
#include "heap_policy.h"
#include "../src/kernel.h"   /* CLONE_*, PROT_*, MAP_* */
#include <lightc/heap.h>
#include <lightc/string.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <stdatomic.h>

#define CHILDREN        16
#define AT_ONCE         2       /* children alive at once, beside the parent's two threads */
#define CHILD_ROUNDS    8000    /* a child's allocations */
#define LIVE            64      /* blocks each allocator holds at once */
#define PARENT_KEPT     256     /* the parent's blocks checked at the end */
#define STACK_SIZE      (256 * 1024)
#define CHILD_LIMIT_MS  5000    /* a child takes some milliseconds, 300 in debug */
#define TEST_LIMIT_MS   120000  /* above 16 hung children's 5 s, so a hang still prints its guards;
                                   the test takes 5 s in debug on 2 CPUs */

static const size_t sizes[] = { 24, 48, 100, 300, 1000, 3000, 5000, 20000, 100000 };
#define SIZE_COUNT (sizeof sizes / sizeof sizes[0])

/* --- Tagged allocation --- */

typedef struct {
    uint8_t *block[LIVE];
    uint32_t size_index[LIVE];
} live_set;

static bool tagged(const uint8_t *p, size_t size, uint8_t tag) {
    if (size <= 4096) {
        for (size_t k = 0; k < size; k++)
            if (p[k] != tag) return false;
        return true;
    }
    for (size_t k = 0; k < 64; k++)
        if (p[k] != tag || p[size - 1 - k] != tag) return false;
    for (size_t k = 64; k < size; k += 251)
        if (p[k] != tag) return false;
    return true;
}

/* Allocates and frees blocks filled with `tag`, `rounds` times, or until
 * *stop is set, and returns the blocks found holding another value or
 * not allocated. Large blocks come one time in 32. */
static uint64_t hammer(uint8_t tag, uint64_t seed, int64_t rounds, _Atomic(int32_t) *stop) {
    live_set set = { 0 };
    uint64_t bad = 0;
    for (int64_t i = 0; rounds < 0 || i < rounds; i++) {
        if (stop != NULL && (i & 255) == 0 && atomic_load_explicit(stop, memory_order_relaxed) != 0) break;
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        uint32_t k = (uint32_t)(seed % LIVE);
        if (set.block[k] != NULL) {
            if (!tagged(set.block[k], sizes[set.size_index[k]], tag)) bad++;
            lc_heap_free(set.block[k]);
            set.block[k] = NULL;
        }
        uint32_t index = (seed >> 16) % 32 == 0 ? SIZE_COUNT - 1 : (uint32_t)((seed >> 8) % (SIZE_COUNT - 1));
        lc_result_ptr r = lc_heap_allocate(sizes[index]);
        if (lc_ptr_is_err(r)) {
            bad++;
            continue;
        }
        lc_bytes_fill(r.value, tag, sizes[index]);
        set.block[k] = r.value;
        set.size_index[k] = index;
    }
    for (uint32_t k = 0; k < LIVE; k++) {
        if (set.block[k] == NULL) continue;
        if (!tagged(set.block[k], sizes[set.size_index[k]], tag)) bad++;
        lc_heap_free(set.block[k]);
    }
    return bad;
}

/* --- The parent's two threads --- */

typedef struct {
    uint8_t tag;
    void **slots;
    _Atomic(int32_t) started;
    uint64_t bad;
} allocator;

static allocator allocators[2];
static _Atomic(int32_t) allocators_stop;

static int32_t allocate_all_along(void *arg) {
    allocator *a = arg;
    a->slots = lc_heap_tls_slots();
    atomic_store_explicit(&a->started, 1, memory_order_release);
    a->bad = hammer(a->tag, 0x9E3779B97F4A7C15ull * a->tag, -1, &allocators_stop);
    return 0;
}

/* --- The children --- */

typedef struct {
    uint8_t tag;
    void **slots;          /* its lc_heap_tls_slots */
    void *left;            /* a block it leaves for the parent */
    uint64_t bad;
    uint8_t *stack;
    int32_t pid;
} child;

static int child_work(void *arg) {
    child *c = arg;
    c->slots = lc_heap_tls_slots();
    c->bad = hammer(c->tag, 0xD1B54A32D192ED03ull * c->tag, CHILD_ROUNDS, NULL);
    lc_result_ptr r = lc_heap_allocate(200);
    if (lc_ptr_is_ok(r)) lc_bytes_fill(r.value, c->tag, 200);
    else c->bad++;
    c->left = r.value;
    return 0;
}

/* 0 when child `pid` exited 0, 1 when it ended otherwise, and 2 when it was
 * still running at CHILD_LIMIT_MS, when it is killed. */
static int reap(int32_t pid) {
    int64_t start = lc_time_start_timer();
    int32_t status = 0;
    for (;;) {
        lc_sysret got = lc_kernel_wait_for_child(pid, &status, WNOHANG);
        if (got == pid) return status == 0 ? 0 : 1;
        if (got < 0 && got != -LC_ERR_INTR) return 1;
        if (lc_time_elapsed_milliseconds(start) > CHILD_LIMIT_MS) break;
        lc_time_sleep_microseconds(200);
    }
    (void)lc_kernel_send_signal(pid, SIGKILL);
    while (lc_kernel_wait_for_child(pid, &status, 0) == -LC_ERR_INTR) {}
    return 2;
}

static int32_t vfork_probe(void *arg) {
    *(volatile int32_t *)arg = 1;
    return 0;
}

/* Whether a vfork child shares the memory while its parent waits: not
 * under qemu-user, which makes CLONE_VFORK a fork. */
static bool vfork_holds_parent(void) {
    static uint8_t stack[4096];
    volatile int32_t wrote = 0;
    lc_sysret pid = lc_kernel_clone(CLONE_VM | CLONE_VFORK | SIGCHLD, stack + sizeof stack,
                                    vfork_probe, (void *)&wrote);
    if (pid < 0) return false;
    int32_t status = 0;
    while (lc_kernel_wait_for_child((int32_t)pid, &status, 0) == -LC_ERR_INTR) {}
    return status == 0 && wrote == 1;
}

/* --- The tests --- */

static uint8_t *parent_kept[PARENT_KEPT];

static void keep_parent_blocks(void) {
    for (int i = 0; i < PARENT_KEPT; i++) {
        size_t size = sizes[i % SIZE_COUNT];
        parent_kept[i] = lc_heap_allocate(size).value;
        if (parent_kept[i] != NULL) lc_bytes_fill(parent_kept[i], 0xC5, size);
    }
}

static uint64_t check_parent_blocks(void) {
    uint64_t bad = 0;
    for (int i = 0; i < PARENT_KEPT; i++) {
        if (parent_kept[i] == NULL || !tagged(parent_kept[i], sizes[i % SIZE_COUNT], 0xC5)) bad++;
        lc_heap_free(parent_kept[i]);
    }
    return bad;
}

static lc_thread allocator_threads[2];

static void start_allocators(void) {
    atomic_store(&allocators_stop, 0);
    for (int i = 0; i < 2; i++) {
        allocators[i] = (allocator){ .tag = (uint8_t)(0xA1 + i) };
        TEST_REQUIRE_OK(lc_thread_create(&allocator_threads[i], allocate_all_along, &allocators[i]));
    }
    for (int i = 0; i < 2; i++)
        while (atomic_load_explicit(&allocators[i].started, memory_order_acquire) == 0)
            (void)lc_syscall0(SYS_sched_yield);
}

static uint64_t stop_allocators(void) {
    atomic_store(&allocators_stop, 1);
    uint64_t bad = 0;
    for (int i = 0; i < 2; i++) {
        lc_thread_join(&allocator_threads[i]);
        bad += allocators[i].bad;
    }
    return bad;
}

/* Whether `slots` is the local of a thread of the parent's alive. */
static bool a_parents_local(void **slots, void **main_slots) {
    return slots == main_slots || slots == allocators[0].slots || slots == allocators[1].slots;
}

static void print_guards(const char *name_shared, uint64_t shared, const char *what_shared,
                         const char *name_bad, uint64_t bad) {
    policy_begin("HEAP-fork-identity", name_shared);
    lc_print_unsigned(TEST_FD, shared);
    _test_print_text(what_shared);
    POLICY_VERDICT(1, shared == 0, "= 0", "2.7");
    policy_begin("HEAP-fork-identity", name_bad);
    lc_print_unsigned(TEST_FD, bad);
    _test_print_text(" blocks overwritten, or not allocated");
    POLICY_VERDICT(1, bad == 0, "= 0", "2.7");
}

static void test_clone_vm_children(void) {
    /* The probe a qemu-user clone refuses, before anything is set up. */
    uint8_t *probe_stack = lc_kernel_map_memory(NULL, 4096 * 4, PROT_READ | PROT_WRITE,
                                                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    TEST_REQUIRE(probe_stack != MAP_FAILED);
    volatile int32_t wrote = 0;
    lc_sysret probe = lc_kernel_clone(CLONE_VM | SIGCHLD, probe_stack + 4096 * 4, vfork_probe, (void *)&wrote);
    if (probe == -LC_ERR_INVAL) {
        lc_kernel_unmap_memory(probe_stack, 4096 * 4);
        TEST_SKIP("clone refuses CLONE_VM without CLONE_THREAD: qemu-user does");
    }
    TEST_REQUIRE(probe > 0);
    TEST_ASSERT_EQ(reap((int32_t)probe), 0);
    lc_kernel_unmap_memory(probe_stack, 4096 * 4);

    void **main_slots = lc_heap_tls_slots();
    keep_parent_blocks();
    start_allocators();
    child children[CHILDREN];
    uint64_t shared = 0, bad = 0;
    int hung = 0, failed = 0;
    int64_t start = lc_time_start_timer();
    for (int first = 0; first < CHILDREN; first += AT_ONCE) {
        int n = CHILDREN - first < AT_ONCE ? CHILDREN - first : AT_ONCE;
        for (int i = first; i < first + n; i++) {
            child *c = &children[i];
            *c = (child){ .tag = (uint8_t)(0x10 + i) };
            c->stack = lc_kernel_map_memory(NULL, STACK_SIZE, PROT_READ | PROT_WRITE,
                                            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            TEST_REQUIRE(c->stack != MAP_FAILED);
            lc_sysret pid = lc_kernel_clone(CLONE_VM | CLONE_FS | CLONE_FILES | SIGCHLD,
                                            c->stack + STACK_SIZE, child_work, c);
            TEST_REQUIRE(pid > 0);
            c->pid = (int32_t)pid;
        }
        for (int i = first; i < first + n; i++) {
            child *c = &children[i];
            int result = reap(c->pid);
            if (result == 2) hung++;
            else if (result == 1) failed++;
            lc_kernel_unmap_memory(c->stack, STACK_SIZE);
            if (result != 0) continue;
            if (c->slots == NULL || a_parents_local(c->slots, main_slots)) shared++;
            for (int j = first; j < first + n; j++)
                if (j != i && c->slots == children[j].slots) shared++;
            bad += c->bad;
            if (c->left == NULL || !tagged(c->left, 200, c->tag)) bad++;
            lc_heap_free(c->left);   /* into the page of a local whose thread is gone */
        }
    }
    int64_t ms = lc_time_elapsed_milliseconds(start);
    bad += stop_allocators();
    bad += check_parent_blocks();

    _test_print_text("  ");
    lc_print_signed(TEST_FD, CHILDREN);
    _test_print_text(" CLONE_VM children, two at a time beside two allocating threads, in ");
    lc_print_signed(TEST_FD, ms);
    _test_print_text(" ms; ");
    lc_print_signed(TEST_FD, hung);
    _test_print_text(" hung, ");
    lc_print_signed(TEST_FD, failed);
    _test_print_text(" failed\n");
    print_guards("clone-vm-shared", shared, " children on a local of another thread's alive",
                 "clone-vm-overwritten", bad);
    TEST_ASSERT_EQ(hung, 0);
    TEST_ASSERT_EQ(failed, 0);
}

static void test_clone_vm_vfork_children(void) {
    if (!vfork_holds_parent())
        TEST_SKIP("a vfork does not hold its parent: qemu-user makes CLONE_VFORK a fork");
    void **main_slots = lc_heap_tls_slots();
    keep_parent_blocks();
    start_allocators();
    uint8_t *stack = lc_kernel_map_memory(NULL, STACK_SIZE, PROT_READ | PROT_WRITE,
                                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    TEST_REQUIRE(stack != MAP_FAILED);
    uint64_t not_mine = 0, bad = 0;
    int hung = 0, failed = 0;
    int64_t start = lc_time_start_timer();
    for (int i = 0; i < CHILDREN; i++) {
        child c = { .tag = (uint8_t)(0x30 + i) };
        lc_sysret pid = lc_kernel_clone(CLONE_VM | CLONE_VFORK | SIGCHLD, stack + STACK_SIZE, child_work, &c);
        TEST_REQUIRE(pid > 0);
        int result = reap((int32_t)pid);
        if (result == 2) hung++;
        else if (result == 1) failed++;
        if (result != 0) continue;
        /* On the main thread's local, which no other thread may be on. */
        if (c.slots != main_slots || c.slots == allocators[0].slots || c.slots == allocators[1].slots)
            not_mine++;
        bad += c.bad;
        if (c.left == NULL || !tagged(c.left, 200, c.tag)) bad++;
        lc_heap_free(c.left);   /* a free of the main thread's own */
    }
    int64_t ms = lc_time_elapsed_milliseconds(start);
    lc_kernel_unmap_memory(stack, STACK_SIZE);
    bad += stop_allocators();
    bad += check_parent_blocks();

    _test_print_text("  ");
    lc_print_signed(TEST_FD, CHILDREN);
    _test_print_text(" CLONE_VM | CLONE_VFORK children, beside two allocating threads, in ");
    lc_print_signed(TEST_FD, ms);
    _test_print_text(" ms; ");
    lc_print_signed(TEST_FD, hung);
    _test_print_text(" hung, ");
    lc_print_signed(TEST_FD, failed);
    _test_print_text(" failed\n");
    print_guards("vfork-local", not_mine, " children on a local other than the waiting caller's",
                 "vfork-overwritten", bad);
    TEST_ASSERT_EQ(hung, 0);
    TEST_ASSERT_EQ(failed, 0);
}

int main(int argc, char **argv, char **envp) {
    test_init(argc, argv);
    test_chaos_init(envp);
    TORTURE_PASSES(torture_seconds(0)) {
        TEST_RUN_TIMEOUT(test_clone_vm_children, TEST_LIMIT_MS);
        TEST_RUN_TIMEOUT(test_clone_vm_vfork_children, TEST_LIMIT_MS);
    }
    return test_main();
}
