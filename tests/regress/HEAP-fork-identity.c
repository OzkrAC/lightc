/*
 * HEAP-fork-identity — no two threads share a heap local after a fork or a
 * clone, not even a later thread that gets the id that the thread which
 * made the child had; and lc_kernel_clone refuses the clones whose child
 * would share one: CLONE_THREAD, and CLONE_VM into a new pid namespace
 * without CLONE_VFORK.
 *
 * The heap keys each thread's local, and the pages the local owns, by the
 * thread's id, and finds a thread's local through its TLS register. The
 * child of a fork or of lc_kernel_clone kept the parent's TLS register,
 * and so the copy of the parent thread's local, keyed by the parent
 * thread's id. A thread of the child that got that id, as one does once
 * the parent thread has exited and the ids have wrapped round, or at once
 * in a new pid namespace, found that local in the table and took it over:
 * two live threads on one local, whose owner-only paths take no lock. A
 * child of lc_kernel_clone with CLONE_VM shared the parent thread's local
 * from its first allocation. Now the child's fork hook re-keys the local
 * and its pages to the child's own id, and abandons every other thread's;
 * lc_kernel_clone gives a CLONE_VM child the heap's TLS sentinel, so that
 * it makes a local of its own, and refuses CLONE_THREAD. A CLONE_VM child
 * keys that local by the id gettid gives in its own pid namespace, which
 * in a new one is 1, or an id a live thread of the caller's namespace
 * holds, so lc_kernel_clone refuses CLONE_VM with CLONE_NEWPID and
 * without CLONE_VFORK too.
 *
 * Since then the heap keeps each thread's local in the thread's control
 * block (src/tcb.h), and a page names its owner by the local's address,
 * not by a thread id: the child of a fork runs on its copy of the forking
 * thread's block, at the same address, and a CLONE_VM child of
 * lc_kernel_clone on a block of its own. No id is looked up, so none can
 * collide; the tests below keep checking that none does. The refusal of
 * CLONE_VM with CLONE_NEWPID stays, though its reason is gone.
 *
 * The first four tests make the id collide at once: in a sandbox of
 * tests/sandbox.h, pid 1 of a new pid namespace with every capability in
 * its user namespace, ns_last_pid sets the id the next thread gets. Each
 * process under test allocates a block, then starts a probe thread with
 * the id that the local it inherited was keyed by. The probe must have a
 * local of its own, and its free of the block, which the process's main
 * thread owns, must be a remote free: the main thread then gets the same
 * block back. Where a user namespace cannot be made, as under qemu-user,
 * these tests skip, as ci/qemu-skips.txt counts; qemu-user refuses
 * CLONE_VM without CLONE_THREAD too, so the fifth skips there as well. The
 * last two make no clone, and run everywhere.
 */

#include "test.h"
#include "sandbox.h"
#include "../src/kernel.h"   /* CLONE_* */
#include <lightc/format.h>
#include <lightc/heap.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <lightc/time.h>
#include <stdatomic.h>

#define NS_LAST_PID    "/proc/sys/kernel/ns_last_pid"
#define PROBE_ATTEMPTS 2000     /* 1 ms apart: an exited thread's id comes free soon after its join */
#define THEIRS_SIZE    2000     /* the block the probe frees */
#define WAIT_LIMIT_MS  8000     /* under SANDBOX_SECONDS */

/* --- Probes --- */

typedef struct {
    int32_t want;
    int32_t tid;          /* what the probe got */
    void  **slots;        /* its lc_heap_tls_slots, with the wanted id */
    void   *theirs;       /* a block of the main thread's, which it frees */
    size_t  also;         /* a size it allocates too, or 0 */
    bool    allocated;
} probe;

/* With the wanted id, record its local and free the main thread's block;
 * with any other, touch no heap, so as to leave no local behind. */
static int32_t prober(void *arg) {
    probe *p = arg;
    p->tid = lc_kernel_get_thread_id();
    if (p->tid != p->want) return 0;
    p->slots = lc_heap_tls_slots();
    lc_heap_free(p->theirs);
    lc_result_ptr r = lc_heap_allocate(64);
    p->allocated = lc_ptr_is_ok(r);
    lc_heap_free(r.value);
    if (p->also != 0) {
        r = lc_heap_allocate(p->also);
        p->allocated = p->allocated && lc_ptr_is_ok(r);
        lc_heap_free(r.value);
    }
    return 0;
}

/* Makes `tid` the id of the next process or thread of this pid namespace,
 * if it is free. */
static bool set_next_id(int32_t tid) {
    char text[16];
    lc_format f = lc_format_start(text, sizeof text);
    lc_format_add_signed(&f, tid - 1);
    lc_format_finish(&f);
    lc_sysret fd = lc_kernel_open_file(NS_LAST_PID, O_WRONLY | O_CLOEXEC, 0);
    if (fd < 0) return false;
    lc_sysret n = lc_kernel_write_bytes((int32_t)fd, text, lc_format_length(&f));
    lc_kernel_close_file((int32_t)fd);
    return n == (lc_sysret)lc_format_length(&f);
}

/*
 * In the calling process: allocates a block, then starts probes until one
 * gets id `want`, and checks it shared nothing with this thread. Failures
 * go through TEST_ASSERT, so they count in this process: a test's own, or
 * a forked child's, which turns them into its exit status. True when all
 * held. When the probe did share this thread's local, its exit gave that
 * local back and unmapped it, so this thread then makes no other heap
 * call, and the caller stops.
 */
static bool check_probe_allocating(int32_t want, size_t also) {
    int before = _test_current_failed;
    void **mine = lc_heap_tls_slots();
    lc_result_ptr theirs = lc_heap_allocate(THEIRS_SIZE);
    TEST_ASSERT_PTR_OK(theirs);
    if (lc_ptr_is_err(theirs)) return false;
    probe p = { .want = want, .theirs = theirs.value, .also = also };
    bool got = false;
    for (int attempt = 0; attempt < PROBE_ATTEMPTS && !got; attempt++) {
        if (!set_next_id(want)) {
            _test_print_text("  cannot write " NS_LAST_PID "\n");
            break;
        }
        p.tid = 0;
        lc_thread t;
        lc_result made = lc_thread_create(&t, prober, &p);
        TEST_ASSERT_OK(made);
        if (lc_is_err(made)) return false;
        lc_thread_join(&t);
        got = p.tid == want;
        if (!got) lc_time_sleep_milliseconds(1);
    }
    if (!got) {
        _test_print_text("  no thread got id ");
        lc_print_signed(TEST_FD, want);
        lc_print_newline(TEST_FD);
    }
    TEST_ASSERT(got);
    if (!got) return false;
    if (p.slots == mine) {
        _test_print_text("  the thread of id ");
        lc_print_signed(TEST_FD, want);
        _test_print_text(" took over the heap local of the thread of id ");
        lc_print_signed(TEST_FD, lc_kernel_get_thread_id());
        lc_print_newline(TEST_FD);
    }
    TEST_ASSERT(p.slots != mine);
    if (p.slots == mine) return false;
    TEST_ASSERT_NOT_NULL(p.slots);
    TEST_ASSERT(p.allocated);
    /* Its free went onto this thread's page, which drains it. */
    lc_result_ptr again = lc_heap_allocate(THEIRS_SIZE);
    TEST_ASSERT_PTR_OK(again);
    TEST_ASSERT(again.value == theirs.value);
    lc_heap_free(again.value);
    if (_test_current_failed != before) return false;
    _test_print_text("  the thread of id ");
    lc_print_signed(TEST_FD, want);
    _test_print_text(" has a heap local of its own, and its free of a block of the thread of id ");
    lc_print_signed(TEST_FD, lc_kernel_get_thread_id());
    _test_print_text(" was a remote one\n");
    return true;
}

static bool check_probe_with_id(int32_t want) {
    return check_probe_allocating(want, 0);
}

/* Runs `check` in a child of lc_kernel_fork, whose failures it prints and
 * turns into exit status 1, and waits for it. False when it failed, hung or
 * did not start. */
typedef struct {
    int32_t want;
    int32_t ready_fd;     /* the child reads a byte here before it checks, or -1 */
    int32_t pid;          /* the child's, for a waiter in another thread */
    size_t  also;         /* a size the probe allocates too, or 0 */
} forked_check;

[[noreturn]] static void forked_check_run(forked_check *c) {
    if (c->ready_fd >= 0) {
        char go;
        if (lc_kernel_read_retry(c->ready_fd, &go, 1) != 1) lc_kernel_exit(2);
    }
    lc_kernel_exit(check_probe_allocating(c->want, c->also) ? 0 : 1);
}

static bool wait_ok(int32_t pid) {
    int64_t start = lc_time_start_timer();
    int32_t status = -1;
    for (;;) {
        lc_sysret got = lc_kernel_wait_for_child(pid, &status, WNOHANG);
        if (got == pid) break;
        if (got < 0 && got != -LC_ERR_INTR) return false;
        if (lc_time_elapsed_milliseconds(start) > WAIT_LIMIT_MS) {
            _test_print_text("  the child hung\n");
            (void)lc_kernel_send_signal(pid, SIGKILL);
            while (lc_kernel_wait_for_child(pid, &status, 0) == -LC_ERR_INTR) {}
            return false;
        }
        lc_time_sleep_microseconds(500);
    }
    if (status != 0) {
        _test_print_text("  the child ended with wait status ");
        lc_print_signed(TEST_FD, status);
        lc_print_newline(TEST_FD);
    }
    return status == 0;
}

/* --- The parent thread lives on: a clone --- */

static int32_t test_main_tid;

/* The keeper's pid, which the outer /proc gives as this process's parent. */
static int32_t parent_pid_outside(void) {
    lc_sysret fd = lc_kernel_open_file("/proc/self/status", O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return -1;
    char text[4096];
    lc_sysret n = lc_kernel_read_all((int32_t)fd, text, sizeof text - 1);
    lc_kernel_close_file((int32_t)fd);
    if (n <= 0) return -1;
    for (lc_sysret i = 0; i + 6 < n; i++) {
        if ((i == 0 || text[i - 1] == '\n') && lc_bytes_compare(text + i, "PPid:\t", 6) == 0) {
            int32_t value = 0;
            for (i += 6; i < n && text[i] >= '0' && text[i] <= '9'; i++) value = value * 10 + (text[i] - '0');
            return value;
        }
    }
    return -1;
}

/* The body is the child of lc_kernel_clone that the sandbox's keeper, a
 * child of lc_kernel_fork of this test's main thread, made. Its local came
 * from the main thread's, keyed by the main thread's id, then the keeper's;
 * a thread with either id must start a local of its own. */
static void clone_body(void *arg) {
    (void)arg;
    int32_t keeper = parent_pid_outside();
    TEST_REQUIRE(keeper > 0);
    if (!check_probe_with_id(test_main_tid)) return;
    (void)check_probe_with_id(keeper);
}

static void test_clone_child_thread_with_the_cloners_id(void) {
    lc_heap_free(lc_heap_allocate(32).value);   /* the main thread's local */
    test_main_tid = lc_kernel_get_thread_id();
    (void)SANDBOX_RUN(clone_body, NULL, SANDBOX_DENY_SETGROUPS);
}

/* --- The forking thread lives on: a fork into a new pid namespace --- */

typedef struct {
    int32_t   tid;
    lc_sysret unshared;   /* unshare(CLONE_NEWPID) */
    bool      forked;
    bool      passed;
} forker_state;

/* A thread of the sandbox's body: it allocates, so that its local is keyed
 * by its id, moves its children into a new pid namespace, forks, and waits
 * for the child, pid 1 there, which checks a thread with this one's id. */
static int32_t live_forker(void *arg) {
    forker_state *s = arg;
    lc_heap_free(lc_heap_allocate(32).value);
    s->tid = lc_kernel_get_thread_id();
    s->unshared = lc_kernel_unshare(CLONE_NEWPID);
    if (s->unshared != 0) return 0;
    forked_check c = { .want = s->tid, .ready_fd = -1 };
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) forked_check_run(&c);
    s->forked = pid > 0;
    s->passed = pid > 0 && wait_ok((int32_t)pid);
    return 0;
}

static void fork_live_body(void *arg) {
    (void)arg;
    forker_state s = { 0 };
    lc_thread t;
    TEST_REQUIRE_OK(lc_thread_create(&t, live_forker, &s));
    lc_thread_join(&t);
    TEST_ASSERT_EQ(s.unshared, 0);
    TEST_ASSERT(s.forked);
    TEST_ASSERT(s.passed);
}

static void test_fork_child_thread_with_the_forkers_id(void) {
    (void)SANDBOX_RUN(fork_live_body, NULL, SANDBOX_DENY_SETGROUPS);
}

/* --- The forking thread has exited: a fork, then its id comes free --- */

/* A thread of the sandbox's body: it allocates, forks a child that waits
 * for the body's word, and exits, with the child's pid in c. */
static int32_t dead_forker(void *arg) {
    forked_check *c = arg;
    lc_heap_free(lc_heap_allocate(32).value);
    c->want = lc_kernel_get_thread_id();
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) forked_check_run(c);
    c->pid = (int32_t)pid;
    return 0;
}

/* Once the forking thread is joined, its id comes free in this pid
 * namespace, and the child checks a thread with it. */
static void fork_dead_body(void *arg) {
    (void)arg;
    int32_t ready[2];
    TEST_REQUIRE(lc_kernel_create_pipe(ready, O_CLOEXEC) == 0);
    forked_check c = { .ready_fd = ready[0], .pid = -1 };
    lc_thread t;
    TEST_REQUIRE_OK(lc_thread_create(&t, dead_forker, &c));
    lc_thread_join(&t);
    TEST_REQUIRE(c.pid > 0);
    TEST_ASSERT(lc_kernel_write_bytes(ready[1], "g", 1) == 1);
    TEST_ASSERT(wait_ok(c.pid));
    lc_kernel_close_file(ready[0]);
    lc_kernel_close_file(ready[1]);
}

static void test_fork_child_thread_with_a_dead_forkers_id(void) {
    (void)SANDBOX_RUN(fork_dead_body, NULL, SANDBOX_DENY_SETGROUPS);
}

/* --- Another thread of the parent lives on: a fork into a new pid namespace --- */

#define OTHER_SIZE   900      /* the 1024-byte class, which only this test uses */
#define OTHER_BLOCKS 8

typedef struct {
    int32_t          tid;
    void            *blocks[OTHER_BLOCKS];
    _Atomic(int32_t) ready;
    _Atomic(int32_t) done;
} other_state;

/* A thread with pages of a class, half of their blocks freed, which lives
 * until the body is done. */
static int32_t other_thread(void *arg) {
    other_state *o = arg;
    o->tid = lc_kernel_get_thread_id();
    for (int i = 0; i < OTHER_BLOCKS; i++) o->blocks[i] = lc_heap_allocate(OTHER_SIZE).value;
    for (int i = 0; i < OTHER_BLOCKS; i += 2) lc_heap_free(o->blocks[i]);
    atomic_store_explicit(&o->ready, 1, memory_order_release);
    int64_t start = lc_time_start_timer();
    while (atomic_load_explicit(&o->done, memory_order_acquire) == 0 &&
           lc_time_elapsed_milliseconds(start) < WAIT_LIMIT_MS)
        lc_time_sleep_microseconds(200);
    for (int i = 1; i < OTHER_BLOCKS; i += 2) lc_heap_free(o->blocks[i]);
    return 0;
}

/* The child has the copy of another thread's local, keyed by that thread's
 * id, whose pages the fork hook orphaned: a thread of the child with that
 * id must start a local of its own, and allocate from that class, not take
 * over the copy, whose lists still name pages that are no longer its. */
static void fork_other_body(void *arg) {
    (void)arg;
    other_state o = { 0 };
    lc_thread t;
    TEST_REQUIRE_OK(lc_thread_create(&t, other_thread, &o));
    int64_t start = lc_time_start_timer();
    while (atomic_load_explicit(&o.ready, memory_order_acquire) == 0 &&
           lc_time_elapsed_milliseconds(start) < WAIT_LIMIT_MS)
        lc_time_sleep_microseconds(200);
    TEST_ASSERT_EQ(atomic_load(&o.ready), 1);
    TEST_ASSERT_EQ(lc_kernel_unshare(CLONE_NEWPID), 0);
    forked_check c = { .want = o.tid, .ready_fd = -1, .also = OTHER_SIZE };
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) forked_check_run(&c);
    TEST_ASSERT(pid > 0);
    if (pid > 0) TEST_ASSERT(wait_ok((int32_t)pid));
    atomic_store_explicit(&o.done, 1, memory_order_release);
    lc_thread_join(&t);
}

static void test_fork_child_thread_with_another_live_threads_id(void) {
    (void)SANDBOX_RUN(fork_other_body, NULL, SANDBOX_DENY_SETGROUPS);
}

/* --- CLONE_VM: the child shares the memory, not the local --- */

#define VM_STACK_SIZE (256 * 1024)
#define VM_LIVE       64
#define VM_ROUNDS     200000

typedef struct {
    void           **parent_slots;
    void           **slots;
    uint64_t         mismatches;
    void            *left;          /* a block the child leaves for the parent to free */
    _Atomic(int32_t) started;
} vm_state;

/* Allocates and frees 48-byte blocks, each filled with `tag`, and counts
 * the blocks found holding another value when they are freed. */
static uint64_t hammer(uint8_t tag, int rounds) {
    uint8_t *live[VM_LIVE] = { 0 };
    uint64_t bad = 0;
    for (int i = 0; i < rounds; i++) {
        int k = i % VM_LIVE;
        if (live[k] != NULL) {
            for (int b = 0; b < 48; b++)
                if (live[k][b] != tag) { bad++; break; }
            lc_heap_free(live[k]);
        }
        lc_result_ptr r = lc_heap_allocate(48);
        live[k] = r.value;
        if (live[k] != NULL) lc_bytes_fill(live[k], tag, 48);
        else bad++;
    }
    for (int k = 0; k < VM_LIVE; k++) lc_heap_free(live[k]);
    return bad;
}

/* The child ends with its own SYS_exit, as a thread that ends itself does:
 * its local stayed, for a later thread of its id. Now the heap gives it
 * back once the kernel has cleared its word. */
static int vm_child(void *arg) {
    vm_state *s = arg;
    s->slots = lc_heap_tls_slots();
    atomic_store_explicit(&s->started, 1, memory_order_release);
    if (s->slots != NULL && s->slots != s->parent_slots) {
        s->mismatches = hammer(0xBB, VM_ROUNDS);
        s->left = lc_heap_allocate(100).value;
    }
    (void)lc_syscall1(SYS_exit, 0);
    return 0;
}

static void test_clone_vm_child_has_a_local_of_its_own(void) {
    vm_state *s = lc_heap_allocate_zeroed(sizeof *s).value;
    TEST_REQUIRE_NOT_NULL(s);
    s->parent_slots = lc_heap_tls_slots();
    uint8_t *stack = lc_kernel_map_memory(NULL, VM_STACK_SIZE, PROT_READ | PROT_WRITE,
                                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    TEST_REQUIRE(stack != MAP_FAILED);
    lc_sysret pid = lc_kernel_clone(CLONE_VM | CLONE_FS | CLONE_FILES | SIGCHLD,
                                    stack + VM_STACK_SIZE, vm_child, s);
    if (pid == -LC_ERR_INVAL) {
        lc_kernel_unmap_memory(stack, VM_STACK_SIZE);
        lc_heap_free(s);
        TEST_SKIP("clone refuses CLONE_VM without CLONE_THREAD: qemu-user does");
    }
    TEST_REQUIRE(pid > 0);
    int64_t start = lc_time_start_timer();
    while (atomic_load_explicit(&s->started, memory_order_acquire) == 0 &&
           lc_time_elapsed_milliseconds(start) < WAIT_LIMIT_MS) {}
    TEST_ASSERT_EQ(atomic_load(&s->started), 1);
    uint64_t mine = s->slots != s->parent_slots ? hammer(0xAA, VM_ROUNDS) : 0;
    TEST_ASSERT(wait_ok((int32_t)pid));
    lc_kernel_unmap_memory(stack, VM_STACK_SIZE);

    if (s->slots == s->parent_slots)
        _test_print_text("  the CLONE_VM child ran on its parent thread's heap local\n");
    TEST_ASSERT(s->slots != s->parent_slots);
    TEST_ASSERT_NOT_NULL(s->slots);
    TEST_ASSERT_EQ(s->mismatches, 0u);
    TEST_ASSERT_EQ(mine, 0u);
    TEST_ASSERT_NOT_NULL(s->left);
    lc_heap_free(s->left);   /* a remote free, into the exited child's page */
    lc_heap_free(s);
    if (_test_current_failed == 0)
        _test_print_text("  the CLONE_VM child had a heap local of its own, and both ran beside each other\n");
}

/* --- CLONE_THREAD: refused --- */

static _Atomic(int32_t) raw_thread_ran;

/* In the base, where the clone was made: a thread that ends itself, as
 * clone.S's exit_group would end the whole process. */
static int raw_thread(void *arg) {
    (void)arg;
    atomic_store(&raw_thread_ran, 1);
    (void)lc_syscall1(SYS_exit, 0);
    return 0;
}

static void test_clone_thread_is_refused(void) {
    static uint8_t stack[64 * 1024];
    lc_sysret ret = lc_kernel_clone(CLONE_VM | CLONE_FS | CLONE_FILES | CLONE_SIGHAND |
                                    CLONE_THREAD | CLONE_SYSVSEM,
                                    stack + sizeof stack, raw_thread, NULL);
    TEST_ASSERT_EQ(ret, -LC_ERR_INVAL);
    lc_time_sleep_milliseconds(50);
    TEST_ASSERT_EQ(atomic_load(&raw_thread_ran), 0);
}

/* --- CLONE_VM into a new pid namespace, without CLONE_VFORK: refused --- */

static _Atomic(int32_t) vm_newpid_ran;

/* In the base, where the clone was made: a child that shares the memory
 * and touches no heap, and ends itself. */
static int vm_newpid_child(void *arg) {
    (void)arg;
    atomic_store(&vm_newpid_ran, 1);
    (void)lc_syscall1(SYS_exit, 0);
    return 0;
}

/* Such a child has id 1 in its pid namespace, or an id that a live thread
 * of the caller's has, and its first allocation would take that thread's
 * local over. CLONE_NEWUSER lets an unprivileged caller make the new pid
 * namespace, so where user namespaces work the clone would be made. */
static void test_clone_vm_into_a_new_pid_namespace_is_refused(void) {
    static uint8_t stack[64 * 1024];
    lc_sysret ret = lc_kernel_clone(CLONE_VM | CLONE_NEWUSER | CLONE_NEWPID | SIGCHLD,
                                    stack + sizeof stack, vm_newpid_child, NULL);
    TEST_ASSERT_EQ(ret, -LC_ERR_INVAL);
    if (ret > 0) TEST_ASSERT(wait_ok((int32_t)ret));
    lc_time_sleep_milliseconds(50);
    TEST_ASSERT_EQ(atomic_load(&vm_newpid_ran), 0);
}

int main(int argc, char **argv, char **envp) {
    test_init(argc, argv);
    test_chaos_init(envp);   /* LC_CHAOS, in the faultinject build */
    TEST_RUN(test_clone_child_thread_with_the_cloners_id);
    TEST_RUN(test_fork_child_thread_with_the_forkers_id);
    TEST_RUN(test_fork_child_thread_with_a_dead_forkers_id);
    TEST_RUN(test_fork_child_thread_with_another_live_threads_id);
    TEST_RUN(test_clone_vm_child_has_a_local_of_its_own);
    TEST_RUN(test_clone_thread_is_refused);
    TEST_RUN(test_clone_vm_into_a_new_pid_namespace_is_refused);
    return test_main();
}
