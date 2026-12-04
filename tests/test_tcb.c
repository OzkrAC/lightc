/*
 * test_tcb — the per-thread control block of src/tcb.h: each thread's,
 * found through the thread pointer, holds its TLS slots, scheduler and
 * lightio loop, alternate signal stack, heap state and, on x86_64, the
 * stack protector's canary at %fs:0x28.
 *
 *   test_main_runs_on_its_static_block: main's block is lc_tcb_main, in
 *   tcb.o, where the ABI puts it: the thread pointer is its address on
 *   x86_64, whose first word is that address again and whose word at 0x28
 *   is the canary, and the address of its last 16 bytes, which are 0, on
 *   aarch64.
 *
 *   test_thread_block_is_at_the_top_of_its_mapping: a thread of
 *   lc_thread_create runs on a block in its stack's mapping, with every
 *   slot NULL, its alternate signal stack installed, no heap state until
 *   its first allocation, which takes the room beside the block, no id in
 *   the field reserved for one, and its creator's canary.
 *
 *   test_fork_child_runs_on_its_copy_of_the_forking_block: the child of
 *   lc_kernel_fork, from main and from a thread, runs on the block at the
 *   forking thread's address, from its first hook of lc_atfork on, with
 *   that thread's heap state and slots: the copy of the memory has them.
 *
 *   test_clone_settls_child_runs_on_a_block_of_its_own,
 *   test_clone_vm_child_runs_on_a_block_of_its_own and
 *   test_clone_vfork_child_runs_on_its_callers_block: the children of
 *   lc_kernel_clone. With CLONE_SETTLS, which lc_kernel_clone adds to
 *   CLONE_VM without CLONE_VFORK, the child runs on a new block at the top
 *   of its stack, whose slots are NULL, with a heap state of its own; the
 *   one with CLONE_VM has it from its first instruction, outside its
 *   stack, as its caller took it before the clone, gives its pages back
 *   when its function returns, and a block it leaves is freed by the
 *   parent after its exit. A vfork child runs on its caller's block.
 *   qemu-user refuses CLONE_VM without CLONE_THREAD, so the second skips
 *   there, as the next three do, as ci/qemu-skips.txt counts, and makes
 *   CLONE_VFORK a fork, whose child has a copy of the block at the same
 *   address, which the third checks by its exit status.
 *
 *   test_clone_vm_children_that_end_without_returning_keep_the_footprint,
 *   test_frees_into_a_dead_childs_pages_come_back and
 *   test_a_dead_childs_pages_come_before_a_new_segment: a CLONE_VM child
 *   that ends by an exec or its own SYS_exit leaves its heap state, which
 *   the heap gives back once the kernel has cleared the word of it that
 *   the clone's CLONE_CHILD_CLEARTID names. 400 children that allocate and
 *   end so, one after another, keep the mapping count within 4 of the
 *   count after the tenth, and VmRSS within 1 MiB; the parent's frees of
 *   what one left, the first of which queued its full page on the child's
 *   collect list, come back at lc_heap_collect, which unmaps the
 *   segment; and an allocation that would map a new segment takes the
 *   dead child's pages first. Without the reclaim each child kept its
 *   state and pages for good, and the frees into them were lost.
 *
 *   test_join_gives_back_what_a_sys_exit_thread_left: a thread that ends
 *   itself with SYS_exit leaves its heap state in its block, and the join
 *   gives it back before it unmaps the block: the thread's page, which
 *   still holds the blocks it left, is abandoned, so that main's frees of
 *   them return it, and its segment is unmapped. Kept, the page would name
 *   a local in an unmapped stack, whose address a later thread's could
 *   have.
 *
 *   test_fork_child_joins_a_thread_that_ended_before_the_fork and
 *   test_fork_child_joins_first_then_allocates: in the child of a fork,
 *   the join of a thread that ended with SYS_exit before the fork gives
 *   back nothing, as the fork's hook gave back the thread's pages already
 *   and the child's copy of its local still lists them: a second release
 *   gave back pages that held the child's blocks, which a debug build
 *   stopped on and a release build lost, or made the child's allocations
 *   fail, in either order of join and allocation.
 *
 *   test_create_join_cycles_keep_the_footprint: 10,000 creates and joins
 *   of threads that allocate, use a TLS key with a destructor and leave a
 *   page of blocks for the next, every other one ending with SYS_exit. The
 *   mapping count after the last is within 4 of the count after the tenth,
 *   and VmRSS within 1 MiB, where VmRSS is the program's: under qemu-user
 *   it is the emulator's, as tests/regress/HEAP-thread-exit-leak.c says,
 *   and only the mappings are checked. Every thread finds its block new,
 *   though most get the address of one before.
 *
 *   test_stack_protector_* run the functions of tests/test_tcb_ssp.c,
 *   built with the stack protector: one that makes the first allocation
 *   of its thread inside its frame and takes and gives back pages of the
 *   smallest class there, which used to move the thread pointer and change
 *   the word at %fs:0x28, the head of that class's list, so that it called
 *   __stack_chk_fail; and, with a canary written into main's block in
 *   place of the seed of _start's hook, a thread that reads it in its own
 *   block. tests/test_stack_protector.c checks the seed itself.
 */

#include "test.h"
#include "test_tcb_ssp.h"
#include "../src/kernel.h"   /* CLONE_*, PROT_*, MAP_* */
#include "../src/tcb.h"
#include <lightc/heap.h>
#include <lightc/lifecycle.h>
#include <lightc/string.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <lightc/time.h>
#include <stdatomic.h>

#define CLONE_STACK_SIZE (256 * 1024)
#define SEGMENT_BYTES    (4 * 1024 * 1024)   /* the heap's segment, as src/heap.c maps it */
#define PAGE_BLOCKS      64                  /* blocks of BLOCK_SIZE in a 64 KiB page of the heap */
#define BLOCK_SIZE       1000                /* in the class of 1024-byte blocks */
#define KEPT_BLOCKS      16                  /* left by each cycle's thread that makes SYS_exit */
#define CYCLES           10000
#define WARM_CYCLES      10
#define CYCLES_LIMIT_MS  60000   /* qemu-user takes about 2 ms a create and join, natively 0.1 ms */
#define RSS_SLACK_KB     1024
#define MAPS_SLACK       4
#define EMULATOR_KB      (64 * 1024)

/* The functions of tests/test_tcb_ssp.c, and every function of the suite
 * with an array or a local whose address it takes, call the library's
 * __stack_chk_fail (src/tcb.c) when the canary they read as they started
 * differs from the one at their return, which ends the process by SIGABRT,
 * and so fails the test that ran it, and on aarch64 read the library's
 * __stack_chk_guard. */

/* --- What /proc says of the process --- */

typedef struct {
    int64_t rss_kb;    /* VmRSS */
    int64_t size_kb;   /* VmSize */
    int64_t maps;      /* lines of /proc/self/maps */
    int64_t maps_kb;   /* the size of those mappings */
} footprint;

static char proc_text[64 * 1024];

static int64_t read_proc(const char *path) {
    lc_sysret fd = lc_kernel_open_file(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return -1;
    lc_sysret n = lc_kernel_read_all((int32_t)fd, proc_text, sizeof(proc_text) - 1);
    lc_kernel_close_file((int32_t)fd);
    if (n < 0 || (size_t)n >= sizeof(proc_text) - 1) return -1;
    proc_text[n] = '\0';
    return n;
}

static int64_t status_field(const char *name) {
    size_t name_length = lc_string_length(name);
    for (const char *line = proc_text; *line != '\0'; ) {
        if (lc_bytes_compare(line, name, name_length) == 0 && line[name_length] == ':') {
            const char *c = line + name_length + 1;
            while (*c == ' ' || *c == '\t') c++;
            int64_t value = 0;
            if (*c < '0' || *c > '9') return -1;
            for (; *c >= '0' && *c <= '9'; c++) value = value * 10 + (*c - '0');
            return value;
        }
        while (*line != '\0' && *line != '\n') line++;
        if (*line == '\n') line++;
    }
    return -1;
}

static uint64_t hex_number(const char **text) {
    uint64_t value = 0;
    for (const char *c = *text; ; c++) {
        int digit = *c >= '0' && *c <= '9' ? *c - '0'
                  : *c >= 'a' && *c <= 'f' ? *c - 'a' + 10 : -1;
        if (digit < 0) {
            *text = c;
            return value;
        }
        value = value * 16 + (uint64_t)digit;
    }
}

/* Calls each(start, end) for each line of /proc/self/maps, read into
 * proc_text; false when it cannot be read. */
static bool each_mapping(void (*each)(uint64_t start, uint64_t end, void *arg), void *arg) {
    if (read_proc("/proc/self/maps") < 0) return false;
    for (const char *line = proc_text; *line != '\0'; ) {
        const char *c = line;
        uint64_t start = hex_number(&c), end = start;
        if (*c == '-') {
            c++;
            end = hex_number(&c);
        }
        each(start, end, arg);
        while (*line != '\0' && *line != '\n') line++;
        if (*line == '\n') line++;
    }
    return true;
}

static void count_mapping(uint64_t start, uint64_t end, void *arg) {
    footprint *f = arg;
    f->maps++;
    if (end > start) f->maps_kb += (int64_t)((end - start) / 1024);
}

static bool measure(footprint *f) {
    if (read_proc("/proc/self/status") < 0) return false;
    f->rss_kb = status_field("VmRSS");
    f->size_kb = status_field("VmSize");
    if (f->rss_kb < 0 || f->size_kb < 0) return false;
    f->maps = 0;
    f->maps_kb = 0;
    return each_mapping(count_mapping, f);
}

static bool rss_is_the_programs(const footprint *f) {
    return f->size_kb <= f->maps_kb + EMULATOR_KB;
}

typedef struct {
    uint64_t address;
    bool     mapped;
} mapped_probe;

static void find_mapping(uint64_t start, uint64_t end, void *arg) {
    mapped_probe *p = arg;
    if (p->address >= start && p->address < end) p->mapped = true;
}

/* Whether /proc/self/maps lists a mapping that holds `address`; -1 when it
 * cannot be read. */
static int is_mapped(uintptr_t address) {
    mapped_probe p = { .address = address, .mapped = false };
    if (!each_mapping(find_mapping, &p)) return -1;
    return p.mapped ? 1 : 0;
}

/* --- The thread pointer, read as the hardware has it --- */

static uintptr_t thread_pointer(void) {
#if defined(__x86_64__)
    uint64_t base = 0;
    if (lc_syscall2(SYS_arch_prctl, 0x1003 /* ARCH_GET_FS */, (int64_t)(uintptr_t)&base) != 0) return 0;
    return (uintptr_t)base;
#else
    uintptr_t base;
    __asm__ volatile("mrs %0, tpidr_el0" : "=r"(base));
    return base;
#endif
}

static int32_t exit_status(lc_sysret pid) {
    int32_t status = -1;
    if (pid > 0)
        while (lc_kernel_wait_for_child((int32_t)pid, &status, 0) == -LC_ERR_INTR) {}
    return status;
}

static bool slots_all_null(const lc_tcb *tcb) {
    for (size_t i = 0; i < LC_TLS_MAX_KEYS; i++)
        if (tcb->tls_slots[i] != NULL) return false;
    return tcb->scheduler == NULL && tcb->lio_loop == NULL;
}

/* ===== Main's block ===== */

/* It writes its process's canary on x86_64, so it is built without the
 * stack protector, whose check of its own frame would fail as it returned;
 * the functions it calls after the write start and end with the new one. */
__attribute__((no_stack_protector)) static void test_main_runs_on_its_static_block(void) {
    lc_tcb *tcb = lc_tcb_self();
    TEST_ASSERT(tcb == &lc_tcb_main);
    TEST_ASSERT_EQ((uint64_t)thread_pointer(), (uint64_t)lc_tcb_thread_pointer(&lc_tcb_main));
#if defined(__x86_64__)
    void *self;
    __asm__ volatile("movq %%fs:0, %0" : "=r"(self));
    TEST_ASSERT(self == (void *)&lc_tcb_main);
    for (size_t i = 0; i < 4; i++) TEST_ASSERT_EQ((uint64_t)tcb->abi_reserved[i], (uint64_t)0);
    uintptr_t canary;
    __asm__ volatile("movq %%fs:0x28, %0" : "=r"(canary));
    TEST_ASSERT_EQ((uint64_t)canary, (uint64_t)tcb->canary);
    /* The seed of _start's hook: not 0, and its low byte is 0. */
    TEST_ASSERT(canary != 0);
    TEST_ASSERT_EQ((uint64_t)(canary & 0xff), (uint64_t)0);
    tcb->canary = 0x0123456789abcdefu;   /* this process only: the test's own child */
    __asm__ volatile("movq %%fs:0x28, %0" : "=r"(canary) :: "memory");
    TEST_ASSERT_EQ((uint64_t)canary, (uint64_t)0x0123456789abcdefu);
#else
    const uintptr_t *tp = (const uintptr_t *)thread_pointer();
    TEST_ASSERT(tp == tcb->tp_header);
    TEST_ASSERT_EQ((uint64_t)tp[0], (uint64_t)0);
    TEST_ASSERT_EQ((uint64_t)tp[1], (uint64_t)0);
#endif
    /* The slots of lc_tls_* and lc_heap_tls_slots are the block's. */
    TEST_ASSERT(lc_heap_tls_slots() == tcb->tls_slots);
    lc_tls_key key;
    TEST_REQUIRE(lc_tls_key_create(&key));
    lc_tls_set(key, &key);
    TEST_ASSERT(tcb->tls_slots[key] == (void *)&key);
    /* The id's field is reserved: nothing fills it in, not even the fork
     * of the test harness that made this process. */
    TEST_ASSERT_EQ(tcb->tid, 0);
}

/* ===== A thread's block ===== */

typedef struct {
    lc_thread *handle;
    uintptr_t  creator_canary;
    bool       in_mapping, slots_null, no_heap_at_start, heap_in_its_room, no_tid;
    bool       altstack_is_the_blocks, altstack_in_mapping, canary_is_creators;
    bool       slots_are_the_blocks;
} thread_probe;

static int32_t probe_thread(void *arg) {
    thread_probe *p = arg;
    lc_tcb *tcb = lc_tcb_self();
    uintptr_t base = (uintptr_t)p->handle->stack_base;
    uintptr_t end = base + p->handle->stack_size;
    p->in_mapping = (uintptr_t)tcb >= base && (uintptr_t)tcb + sizeof(*tcb) <= end;
    p->slots_null = slots_all_null(tcb);
    p->no_heap_at_start = tcb->heap == NULL;
    lc_signal_stack now = { 0 };
    p->altstack_is_the_blocks = lc_kernel_set_signal_stack(NULL, &now) == 0 &&
                                now.base == tcb->signal_stack && now.size == tcb->signal_stack_size;
    p->altstack_in_mapping = (uintptr_t)tcb->signal_stack >= base &&
                             (uintptr_t)tcb->signal_stack + tcb->signal_stack_size <= (uintptr_t)tcb;
    lc_result_ptr block = lc_heap_allocate(100);
    p->heap_in_its_room = block.error == 0 && tcb->heap != NULL && (void *)tcb->heap == tcb->heap_space &&
                          (uintptr_t)tcb->heap_space >= base && (uintptr_t)tcb->heap_space < (uintptr_t)tcb;
    if (block.error == 0) lc_heap_free(block.value);
    p->no_tid = tcb->tid == 0;
#if defined(__x86_64__)
    p->canary_is_creators = tcb->canary == p->creator_canary && tcb->self == tcb;
#else
    p->canary_is_creators = true;
#endif
    p->slots_are_the_blocks = lc_heap_tls_slots() == tcb->tls_slots;
    return 0;
}

/* It writes its process's canary on x86_64, as the test above does, so
 * it is built without the stack protector too. */
__attribute__((no_stack_protector)) static void test_thread_block_is_at_the_top_of_its_mapping(void) {
    lc_tls_key key;
    TEST_REQUIRE(lc_tls_key_create(&key));
    lc_tls_set(key, &key);   /* main's, which the thread must not see */
#if defined(__x86_64__)
    lc_tcb_self()->canary = 0x5eed5eed5eed5eedu;
#endif
    lc_thread thread;
    thread_probe p = { .handle = &thread };
#if defined(__x86_64__)
    p.creator_canary = lc_tcb_self()->canary;
#endif
    TEST_REQUIRE_OK(lc_thread_create(&thread, probe_thread, &p));
    TEST_ASSERT_OK(lc_thread_join_result(&thread));
    TEST_ASSERT(p.in_mapping);
    TEST_ASSERT(p.slots_null);
    TEST_ASSERT(p.no_heap_at_start);
    TEST_ASSERT(p.altstack_is_the_blocks);
    TEST_ASSERT(p.altstack_in_mapping);
    TEST_ASSERT(p.heap_in_its_room);
    TEST_ASSERT(p.no_tid);
    TEST_ASSERT(p.canary_is_creators);
    TEST_ASSERT(p.slots_are_the_blocks);
    TEST_ASSERT(lc_tls_get(key) == (void *)&key);
}

/* ===== The child of a fork ===== */

static lc_tcb *_Atomic hook_block;

static void record_child(void) {
    atomic_store(&hook_block, lc_tcb_self());
}

/* Forks, and returns 0 when the child, from its hooks on, runs on the
 * block at the forking thread's address, its copy, with the forking
 * thread's heap state and slots and no id filled in, or what went
 * wrong. */
static int32_t fork_and_check(lc_tls_key key) {
    lc_tcb *parent = lc_tcb_self();
    struct lc_heap_local *heap = parent->heap;
    atomic_store(&hook_block, NULL);
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        lc_tcb *tcb = lc_tcb_self();
        int code = atomic_load(&hook_block) == parent && tcb == parent && tcb->heap == heap &&
                   lc_tls_get(key) == (void *)parent && tcb->tid == 0 &&
                   thread_pointer() == lc_tcb_thread_pointer(parent) ? 0 : 1;
        lc_kernel_exit(code);
    }
    if (pid < 0) return -2;
    return exit_status(pid);
}

static int32_t fork_from_a_thread(void *arg) {
    lc_tls_key key = *(lc_tls_key *)arg;
    lc_tls_set(key, lc_tcb_self());
    lc_heap_free(lc_heap_allocate(64).value);   /* a heap state of its own */
    return fork_and_check(key);
}

static void test_fork_child_runs_on_its_copy_of_the_forking_block(void) {
    TEST_REQUIRE_OK(lc_atfork(NULL, NULL, record_child));
    lc_tls_key key;
    TEST_REQUIRE(lc_tls_key_create(&key));
    lc_tls_set(key, lc_tcb_self());
    lc_heap_free(lc_heap_allocate(64).value);
    TEST_ASSERT_EQ(fork_and_check(key), 0);
    lc_thread thread;
    TEST_REQUIRE_OK(lc_thread_create(&thread, fork_from_a_thread, &key));
    lc_result r = lc_thread_join_result(&thread);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 0);
}

/* ===== The children of lc_kernel_clone ===== */

typedef struct {
    uint8_t    *stack;          /* the child's stack, CLONE_STACK_SIZE bytes */
    lc_tls_key  key;            /* set by the parent */
    lc_tcb     *child_tcb;      /* what the child found, with CLONE_VM */
    void       *left;           /* a block the child leaves the parent */
    int32_t     bad;            /* what went wrong, as bits */
} clone_probe;

/* What a child with a block of its own checks, as bits of its exit status
 * or of p->bad. One that shares the memory starts with a heap state that
 * its caller made for it, outside its stack, and one with a memory of its
 * own makes one at its first allocation. */
static int32_t check_own_block(clone_probe *p, bool shares_memory) {
    lc_tcb *tcb = lc_tcb_self();
    int32_t bad = 0;
    if ((uint8_t *)tcb < p->stack || (uint8_t *)(tcb + 1) > p->stack + CLONE_STACK_SIZE) bad |= 1;
    if (!slots_all_null(tcb) || lc_tls_get(p->key) != NULL) bad |= 2;
    if (tcb->tid != 0) bad |= 4;
    struct lc_heap_local *heap = tcb->heap;
    if ((shares_memory ? heap == NULL : heap != NULL) || tcb->heap_space != NULL) bad |= 8;
    if (heap != NULL && (uint8_t *)heap >= p->stack && (uint8_t *)heap < p->stack + CLONE_STACK_SIZE) bad |= 8;
    lc_result_ptr block = lc_heap_allocate(200);
    if (block.error != 0 || tcb->heap == NULL || (shares_memory && tcb->heap != heap)) bad |= 16;
    if (block.error == 0) lc_heap_free(block.value);
    if (lc_heap_tls_slots() != tcb->tls_slots) bad |= 32;
    if (thread_pointer() != lc_tcb_thread_pointer(tcb)) bad |= 64;
    lc_tls_set(p->key, tcb);   /* the child's own, not the parent's */
    return bad;
}

static int settls_child(void *arg) {
    return check_own_block(arg, false);
}

static uint8_t *map_stack(void) {
    uint8_t *stack = lc_kernel_map_memory(NULL, CLONE_STACK_SIZE, PROT_READ | PROT_WRITE,
                                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return stack == MAP_FAILED ? NULL : stack;
}

static void test_clone_settls_child_runs_on_a_block_of_its_own(void) {
    clone_probe p = { 0 };
    TEST_REQUIRE(lc_tls_key_create(&p.key));
    lc_tls_set(p.key, &p);
    p.stack = map_stack();
    TEST_REQUIRE_NOT_NULL(p.stack);
    lc_sysret pid = lc_kernel_clone(CLONE_SETTLS | SIGCHLD, p.stack + CLONE_STACK_SIZE, settls_child, &p);
    TEST_REQUIRE(pid > 0);
    TEST_ASSERT_EQ(exit_status(pid), 0);
    TEST_ASSERT(lc_tls_get(p.key) == (void *)&p);
    lc_kernel_unmap_memory(p.stack, CLONE_STACK_SIZE);
}

static int clone_vm_child(void *arg) {
    clone_probe *p = arg;
    p->child_tcb = lc_tcb_self();
    p->bad = check_own_block(p, true);
    p->left = lc_heap_allocate(300).value;
    return 0;
}

static void test_clone_vm_child_runs_on_a_block_of_its_own(void) {
    clone_probe p = { 0 };
    TEST_REQUIRE(lc_tls_key_create(&p.key));
    lc_tls_set(p.key, &p);
    p.stack = map_stack();
    TEST_REQUIRE_NOT_NULL(p.stack);
    lc_sysret pid = lc_kernel_clone(CLONE_VM | SIGCHLD, p.stack + CLONE_STACK_SIZE, clone_vm_child, &p);
    if (pid == -LC_ERR_INVAL) {
        lc_kernel_unmap_memory(p.stack, CLONE_STACK_SIZE);
        TEST_SKIP("clone refuses CLONE_VM without CLONE_THREAD: qemu-user does");
    }
    TEST_REQUIRE(pid > 0);
    TEST_ASSERT_EQ(exit_status(pid), 0);
    TEST_ASSERT_EQ(p.bad, 0);
    TEST_REQUIRE_NOT_NULL(p.child_tcb);
    TEST_ASSERT(p.child_tcb != lc_tcb_self());
    /* Its function returned, so it gave its heap state's pages back, and
     * its block, still in the stack the parent mapped, holds no state. */
    TEST_ASSERT(p.child_tcb->heap == NULL);
    TEST_ASSERT(lc_tls_get(p.key) == (void *)&p);
    TEST_REQUIRE_NOT_NULL(p.left);
    lc_heap_free(p.left);
    lc_kernel_unmap_memory(p.stack, CLONE_STACK_SIZE);
    lc_result_ptr block = lc_heap_allocate(300);
    TEST_REQUIRE_PTR_OK(block);
    lc_heap_free(block.value);
}

static int vfork_child(void *arg) {
    return lc_tcb_self() == (lc_tcb *)arg && thread_pointer() == lc_tcb_thread_pointer(arg) ? 0 : 1;
}

static void test_clone_vfork_child_runs_on_its_callers_block(void) {
    uint8_t *stack = map_stack();
    TEST_REQUIRE_NOT_NULL(stack);
    lc_sysret pid = lc_kernel_clone(CLONE_VM | CLONE_VFORK | SIGCHLD, stack + CLONE_STACK_SIZE,
                                    vfork_child, lc_tcb_self());
    TEST_REQUIRE(pid > 0);
    TEST_ASSERT_EQ(exit_status(pid), 0);
    lc_kernel_unmap_memory(stack, CLONE_STACK_SIZE);
}

/* ===== Children that share the memory and end without returning ===== */

#define EXIT_AT_ONCE_MODE "--tcb-exit-at-once"   /* argv[1] of the image a child execs */
#define VM_CHILDREN       400
#define VM_WARM           10
#define SEGMENT_BLOCK     4000              /* 16 to a 64 KiB page of the heap */
#define SEGMENT_BLOCKS    (16 * 63)         /* a segment of 63 such pages, full */

static char **test_envp;   /* main's */

typedef struct {
    void   *blocks[PAGE_BLOCKS + 1];
    void   *small, *other;
    bool    exec;
    int32_t failed;
} vm_end;

/* Allocates a page of blocks of BLOCK_SIZE and one block more, which
 * files the first page as full and arms it, and a block of two other
 * classes, and leaves them all to the parent: it ends without returning,
 * by an exec of this program, which exits at once, or by SYS_exit. */
static int vm_child_that_ends(void *arg) {
    vm_end *v = arg;
    for (size_t i = 0; i <= PAGE_BLOCKS; i++) {
        v->blocks[i] = lc_heap_allocate(BLOCK_SIZE).value;
        if (v->blocks[i] == NULL) v->failed++;
    }
    v->small = lc_heap_allocate(24).value;
    v->other = lc_heap_allocate(3000).value;
    if (v->small == NULL || v->other == NULL) v->failed++;
    if (v->exec) {
        char *argv[] = { "/proc/self/exe", EXIT_AT_ONCE_MODE, NULL };
        (void)lc_kernel_execute("/proc/self/exe", argv, test_envp);
        v->failed += 1000;
    }
    lc_syscall1(SYS_exit, 0);
    __builtin_unreachable();
}

/* The parent's frees of what a dead child left: remote frees, the first
 * into the full page queued on the dead child's collect list. */
static void free_what_it_left(vm_end *v) {
    for (size_t i = 0; i <= PAGE_BLOCKS; i++) lc_heap_free(v->blocks[i]);
    lc_heap_free(v->small);
    lc_heap_free(v->other);
}

/* Clones children from..to-1 on `stack`, one at a time, every other one
 * ending by exec, and every fourth with a CLONE_CHILD_CLEARTID of the
 * caller's own, which names the same word as lc_kernel_clone's, and frees
 * what each left once it is dead: 0, or the clone's error, or 1 when a
 * child failed. */
static lc_sysret run_vm_children(uint8_t *stack, uint32_t from, uint32_t to) {
    for (uint32_t i = from; i < to; i++) {
        vm_end v = { .exec = (i & 1) != 0 };
        int64_t flags = CLONE_VM | SIGCHLD | ((i & 3) == 2 ? CLONE_CHILD_CLEARTID : 0);
        lc_sysret pid = lc_kernel_clone(flags, stack + CLONE_STACK_SIZE, vm_child_that_ends, &v);
        if (pid < 0) return pid;
        if (exit_status(pid) != 0 || v.failed != 0) return 1;
        free_what_it_left(&v);
    }
    return 0;
}

/* Children of lc_kernel_clone that share the memory, allocate and end by
 * an exec or their own SYS_exit, 400 of them one after another: the heap
 * gives back each one's state and pages once the kernel has cleared its
 * word, at the next clone, so the mapping count after the last is within
 * 4 of the count after the tenth, and VmRSS within 1 MiB. Each such child
 * kept its state and pages, and the frees of what it left went nowhere. */
static void test_clone_vm_children_that_end_without_returning_keep_the_footprint(void) {
    uint8_t *stack = map_stack();
    TEST_REQUIRE_NOT_NULL(stack);
    lc_result_ptr anchor = lc_heap_allocate(24);
    TEST_REQUIRE_PTR_OK(anchor);
    lc_sysret first = run_vm_children(stack, 0, VM_WARM);
    if (first == -LC_ERR_INVAL) {
        lc_kernel_unmap_memory(stack, CLONE_STACK_SIZE);
        TEST_SKIP("clone refuses CLONE_VM without CLONE_THREAD: qemu-user does");
    }
    TEST_REQUIRE_EQ(first, 0);
    footprint warm, end;
    TEST_REQUIRE(measure(&warm));
    TEST_REQUIRE_EQ(run_vm_children(stack, VM_WARM, VM_CHILDREN), 0);
    TEST_REQUIRE(measure(&end));
    lc_kernel_unmap_memory(stack, CLONE_STACK_SIZE);
    lc_heap_free(anchor.value);
    TEST_ASSERT(end.maps <= warm.maps + MAPS_SLACK);
    if (rss_is_the_programs(&warm) && rss_is_the_programs(&end))
        TEST_ASSERT(end.rss_kb <= warm.rss_kb + RSS_SLACK_KB);
}

/* What a dead child left, freed by the parent, comes back once
 * lc_heap_collect has given back the dead child's state: the free that
 * queued its full page on the child's collect list too. The child's
 * blocks are alone in their segment, as main has allocated nothing, so
 * the segment goes once every page of it is free. */
static void test_frees_into_a_dead_childs_pages_come_back(void) {
    TEST_REQUIRE(lc_tcb_self()->heap == NULL);   /* this process has not allocated */
    uint8_t *stack = map_stack();
    TEST_REQUIRE_NOT_NULL(stack);
    vm_end v = { .exec = false };
    lc_sysret pid = lc_kernel_clone(CLONE_VM | SIGCHLD, stack + CLONE_STACK_SIZE, vm_child_that_ends, &v);
    if (pid == -LC_ERR_INVAL) {
        lc_kernel_unmap_memory(stack, CLONE_STACK_SIZE);
        TEST_SKIP("clone refuses CLONE_VM without CLONE_THREAD: qemu-user does");
    }
    TEST_REQUIRE(pid > 0);
    TEST_ASSERT_EQ(exit_status(pid), 0);
    lc_kernel_unmap_memory(stack, CLONE_STACK_SIZE);
    TEST_REQUIRE_EQ(v.failed, 0);
    uintptr_t segment = (uintptr_t)v.blocks[0] & ~(uintptr_t)(SEGMENT_BYTES - 1);
    free_what_it_left(&v);
    TEST_ASSERT_EQ(is_mapped(segment), 1);   /* its pages are the dead child's still */
    TEST_ASSERT(lc_heap_collect() >= 3 * 64 * 1024);
    TEST_ASSERT_EQ(is_mapped(segment), 0);
}

static void *segment_blocks[SEGMENT_BLOCKS];

/* Fills a segment of the heap's with blocks, and ends with SYS_exit,
 * leaving them to the parent. */
static int vm_child_fills_a_segment(void *arg) {
    int32_t *failed = arg;
    for (size_t i = 0; i < SEGMENT_BLOCKS; i++) {
        segment_blocks[i] = lc_heap_allocate(SEGMENT_BLOCK).value;
        if (segment_blocks[i] == NULL) (*failed)++;
    }
    lc_syscall1(SYS_exit, 0);
    __builtin_unreachable();
}

static bool same_segment(const void *a, const void *b) {
    return ((uintptr_t)a & ~(uintptr_t)(SEGMENT_BYTES - 1)) == ((uintptr_t)b & ~(uintptr_t)(SEGMENT_BYTES - 1));
}

/* An allocation that finds no free page gives back the state of a dead
 * child before it maps a new segment: the child's pages, all but one of
 * whose blocks the parent has freed, take main's block. */
static void test_a_dead_childs_pages_come_before_a_new_segment(void) {
    TEST_REQUIRE(lc_tcb_self()->heap == NULL);
    uint8_t *stack = map_stack();
    TEST_REQUIRE_NOT_NULL(stack);
    int32_t failed = 0;
    lc_sysret pid = lc_kernel_clone(CLONE_VM | SIGCHLD, stack + CLONE_STACK_SIZE, vm_child_fills_a_segment, &failed);
    if (pid == -LC_ERR_INVAL) {
        lc_kernel_unmap_memory(stack, CLONE_STACK_SIZE);
        TEST_SKIP("clone refuses CLONE_VM without CLONE_THREAD: qemu-user does");
    }
    TEST_REQUIRE(pid > 0);
    TEST_ASSERT_EQ(exit_status(pid), 0);
    lc_kernel_unmap_memory(stack, CLONE_STACK_SIZE);
    TEST_REQUIRE_EQ(failed, 0);
    TEST_REQUIRE(same_segment(segment_blocks[0], segment_blocks[SEGMENT_BLOCKS - 1]));
    for (size_t i = 1; i < SEGMENT_BLOCKS; i++) lc_heap_free(segment_blocks[i]);
    lc_result_ptr mine = lc_heap_allocate(SEGMENT_BLOCK);
    TEST_REQUIRE_PTR_OK(mine);
    TEST_ASSERT(same_segment(mine.value, segment_blocks[0]));
    lc_heap_free(mine.value);
    lc_heap_free(segment_blocks[0]);
}

/* ===== A thread that ends itself with SYS_exit ===== */

typedef struct {
    void *blocks[PAGE_BLOCKS];
    void *heap_at_exit;
} sys_exit_probe;

static int32_t sys_exit_thread(void *arg) {
    sys_exit_probe *p = arg;
    for (size_t i = 0; i < PAGE_BLOCKS; i++) p->blocks[i] = lc_heap_allocate(BLOCK_SIZE).value;
    p->heap_at_exit = lc_tcb_self()->heap;
    lc_syscall1(SYS_exit, 0);
    __builtin_unreachable();
}

static void test_join_gives_back_what_a_sys_exit_thread_left(void) {
    sys_exit_probe p = { 0 };
    lc_thread thread;
    TEST_REQUIRE_OK(lc_thread_create(&thread, sys_exit_thread, &p));
    lc_result joined = lc_thread_join_result(&thread);
    TEST_ASSERT_EQ(joined.error, LC_ERR_NODATA);
    TEST_ASSERT_NOT_NULL(p.heap_at_exit);
    for (size_t i = 0; i < PAGE_BLOCKS; i++) TEST_REQUIRE_NOT_NULL(p.blocks[i]);
    /* Main allocated nothing, so the thread's blocks are alone in their
     * segment, which goes once the last of them is freed: only if the join
     * abandoned their page, so that main's frees are applied. */
    uintptr_t segment = (uintptr_t)p.blocks[0] & ~(uintptr_t)(SEGMENT_BYTES - 1);
    TEST_REQUIRE(lc_tcb_self()->heap == NULL);
    TEST_REQUIRE_EQ(is_mapped(segment), 1);
    for (size_t i = 0; i < PAGE_BLOCKS; i++) lc_heap_free(p.blocks[i]);
    TEST_ASSERT_EQ(is_mapped(segment), 0);
}

/* ===== Such a thread, ended before a fork, joined in the fork's child ===== */

#define FORK_JOIN_BLOCKS (8 * PAGE_BLOCKS)   /* the child's own, in eight pages */
#define END_WAIT_MS      5000

/* Fills two pages of the class of BLOCK_SIZE and frees every block, the
 * first page's first, so that the first page goes to the class's reserve
 * and the second stays at the head of its list, then ends with SYS_exit:
 * its local, left in its block, lists both. */
static int32_t two_pages_then_sys_exit(void *arg) {
    void **blocks = arg;
    for (size_t i = 0; i < 2 * PAGE_BLOCKS; i++) blocks[i] = lc_heap_allocate(BLOCK_SIZE).value;
    for (size_t i = 0; i < 2 * PAGE_BLOCKS; i++) lc_heap_free(blocks[i]);
    lc_syscall1(SYS_exit, 0);
    __builtin_unreachable();
}

/* Fills a page of the class of BLOCK_SIZE, frees every other block, and
 * ends with SYS_exit, holding the rest. */
static int32_t half_a_page_then_sys_exit(void *arg) {
    void **blocks = arg;
    for (size_t i = 0; i < PAGE_BLOCKS; i++) blocks[i] = lc_heap_allocate(BLOCK_SIZE).value;
    for (size_t i = 0; i < PAGE_BLOCKS; i += 2) {
        lc_heap_free(blocks[i]);
        blocks[i] = NULL;
    }
    lc_syscall1(SYS_exit, 0);
    __builtin_unreachable();
}

/* Whether the kernel cleared `thread`'s alive within END_WAIT_MS. */
static bool wait_until_ended(lc_thread *thread) {
    int64_t start = lc_time_start_timer();
    while (atomic_load_explicit(&thread->alive, memory_order_acquire) != 0) {
        if (lc_time_elapsed_milliseconds(start) > END_WAIT_MS) return false;
        lc_time_sleep_microseconds(100);
    }
    return true;
}

static uint8_t *fork_join_blocks[FORK_JOIN_BLOCKS];

/* Allocates `count` blocks of BLOCK_SIZE into fork_join_blocks, each
 * filled with a tag of its own: 0, or 1 when one failed or was handed out
 * twice. */
static int allocate_tagged(size_t count) {
    for (size_t i = 0; i < count; i++) {
        fork_join_blocks[i] = lc_heap_allocate(BLOCK_SIZE).value;
        if (fork_join_blocks[i] == NULL) return 1;
        for (size_t j = 0; j < i; j++)
            if (fork_join_blocks[j] == fork_join_blocks[i]) return 1;
        lc_bytes_fill(fork_join_blocks[i], (uint8_t)(i | 1), BLOCK_SIZE);
    }
    return 0;
}

/* The blocks of fork_join_blocks whose tag changed. */
static size_t tags_changed(size_t count) {
    size_t changed = 0;
    for (size_t i = 0; i < count; i++)
        for (size_t j = 0; j < BLOCK_SIZE; j++)
            if (fork_join_blocks[i][j] != (uint8_t)(i | 1)) {
                changed++;
                break;
            }
    return changed;
}

/* The child of a fork joins a thread that ended with SYS_exit before the
 * fork, once it holds blocks of its own in the class the thread's pages
 * were of. The fork hook gave those pages back, and the child's blocks
 * took them; a release at the join, of the thread's local as the copy has
 * it, gave them back again: a debug build stopped on a page reclaimed with
 * a block in use, and a release build lost the child's blocks to the
 * page's madvise. */
static void test_fork_child_joins_a_thread_that_ended_before_the_fork(void) {
    lc_result_ptr anchor = lc_heap_allocate(24);   /* main's local */
    TEST_REQUIRE_PTR_OK(anchor);
    static void *theirs[2 * PAGE_BLOCKS];
    lc_thread thread;
    TEST_REQUIRE_OK(lc_thread_create(&thread, two_pages_then_sys_exit, theirs));
    TEST_REQUIRE(wait_until_ended(&thread));
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        if (allocate_tagged(FORK_JOIN_BLOCKS) != 0) lc_kernel_exit(2);
        lc_thread_join(&thread);
        lc_kernel_exit(tags_changed(FORK_JOIN_BLOCKS) == 0 ? 0 : 3);
    }
    TEST_REQUIRE(pid > 0);
    TEST_ASSERT_EQ(exit_status(pid), 0);
    TEST_ASSERT_EQ(lc_thread_join_result(&thread).error, LC_ERR_NODATA);
    lc_heap_free(anchor.value);
}

/* The other order: the child joins first, then allocates and frees in the
 * class of the thread's page, which the fork hook abandoned with the
 * blocks the thread held, and frees those. A release at the join made
 * the child's allocations fail. */
static void test_fork_child_joins_first_then_allocates(void) {
    lc_result_ptr anchor = lc_heap_allocate(24);
    TEST_REQUIRE_PTR_OK(anchor);
    static void *theirs[PAGE_BLOCKS];
    lc_thread thread;
    TEST_REQUIRE_OK(lc_thread_create(&thread, half_a_page_then_sys_exit, theirs));
    TEST_REQUIRE(wait_until_ended(&thread));
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        lc_thread_join(&thread);
        if (allocate_tagged(4 * PAGE_BLOCKS) != 0) lc_kernel_exit(2);
        if (tags_changed(4 * PAGE_BLOCKS) != 0) lc_kernel_exit(3);
        for (size_t i = 1; i < PAGE_BLOCKS; i += 2) lc_heap_free(theirs[i]);
        for (size_t i = 0; i < 4 * PAGE_BLOCKS; i++) lc_heap_free(fork_join_blocks[i]);
        for (int round = 0; round < 1000; round++) {
            lc_result_ptr block = lc_heap_allocate(BLOCK_SIZE);
            if (block.error != 0) lc_kernel_exit(4);
            lc_heap_free(block.value);
        }
        lc_kernel_exit(0);
    }
    TEST_REQUIRE(pid > 0);
    TEST_ASSERT_EQ(exit_status(pid), 0);
    TEST_ASSERT_EQ(lc_thread_join_result(&thread).error, LC_ERR_NODATA);
    for (size_t i = 1; i < PAGE_BLOCKS; i += 2) lc_heap_free(theirs[i]);
    lc_heap_free(anchor.value);
}

/* ===== 10,000 creates and joins ===== */

typedef struct {
    lc_tls_key       key;
    void            *kept[KEPT_BLOCKS];   /* left by the last thread that made SYS_exit */
    bool             raw_exit;            /* this cycle's thread ends with SYS_exit */
    int32_t          not_new;             /* threads that found their block not new */
    int32_t          failed;              /* allocations that failed */
} cycle_state;

static _Atomic(int32_t) destructor_calls;

static void count_destructor(void *value) {
    (void)value;
    atomic_fetch_add_explicit(&destructor_calls, 1, memory_order_relaxed);
}

static int32_t cycle_thread(void *arg) {
    cycle_state *s = arg;
    lc_tcb *tcb = lc_tcb_self();
    if (!slots_all_null(tcb) || tcb->heap != NULL || tcb->tid != 0) s->not_new++;
    /* The blocks the last SYS_exit thread left, in a page the join
     * abandoned: often in a block at this thread's address. */
    for (size_t i = 0; i < KEPT_BLOCKS; i++) {
        lc_heap_free(s->kept[i]);
        s->kept[i] = NULL;
    }
    static const size_t sizes[] = { 24, 3000 };
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        lc_result_ptr block = lc_heap_allocate(sizes[i]);
        if (block.error != 0) {
            s->failed++;
            continue;
        }
        lc_bytes_fill(block.value, 0x77, sizes[i]);
        lc_heap_free(block.value);
    }
    lc_tls_set(s->key, s);
    if (s->raw_exit) {
        for (size_t i = 0; i < KEPT_BLOCKS; i++) {
            s->kept[i] = lc_heap_allocate(BLOCK_SIZE).value;
            if (s->kept[i] == NULL) s->failed++;
        }
        lc_syscall1(SYS_exit, 0);
        __builtin_unreachable();
    }
    return 0;
}

static bool run_cycles(cycle_state *s, uint32_t from, uint32_t to) {
    for (uint32_t i = from; i < to; i++) {
        s->raw_exit = (i & 1) != 0;
        lc_thread thread;
        if (lc_thread_create(&thread, cycle_thread, s).error != 0) return false;
        lc_result joined = lc_thread_join_result(&thread);
        if (joined.error != (s->raw_exit ? LC_ERR_NODATA : 0)) return false;
    }
    return true;
}

static void test_create_join_cycles_keep_the_footprint(void) {
    cycle_state s = { 0 };
    TEST_REQUIRE(lc_tls_key_create_with_destructor(&s.key, count_destructor));
    lc_result_ptr anchor = lc_heap_allocate(24);
    TEST_REQUIRE_PTR_OK(anchor);
    TEST_REQUIRE(run_cycles(&s, 0, WARM_CYCLES));
    footprint warm, end;
    TEST_REQUIRE(measure(&warm));
    TEST_REQUIRE(run_cycles(&s, WARM_CYCLES, CYCLES));
    TEST_REQUIRE(measure(&end));
    for (size_t i = 0; i < KEPT_BLOCKS; i++) lc_heap_free(s.kept[i]);
    lc_heap_free(anchor.value);
    TEST_ASSERT_EQ(s.not_new, 0);
    TEST_ASSERT_EQ(s.failed, 0);
    TEST_ASSERT_EQ(atomic_load(&destructor_calls), CYCLES / 2);
    TEST_ASSERT(end.maps <= warm.maps + MAPS_SLACK);
    if (rss_is_the_programs(&warm) && rss_is_the_programs(&end))
        TEST_ASSERT(end.rss_kb <= warm.rss_kb + RSS_SLACK_KB);
    else
        _test_print_text("  VmRSS is the emulator's, as under qemu-user: the mappings alone are checked\n");
}

/* ===== The stack protector's canary ===== */

static void test_stack_protector_canary_stays_across_the_first_allocation(void) {
    TEST_REQUIRE(lc_tcb_self()->heap == NULL);   /* this process has not allocated */
    TEST_ASSERT_EQ(ssp_allocate_inside_a_frame(SSP_HELD_MAX, 8), 0);   /* the smallest class */
    TEST_ASSERT_EQ(ssp_allocate_inside_a_frame(100, 48), 0);
    TEST_ASSERT(lc_tcb_self()->heap != NULL);
    ssp_thread_report report = { 0 };
    TEST_ASSERT_EQ(ssp_run_a_thread(&report), 0);
    TEST_ASSERT_EQ(report.failed, 0);
}

/* It writes its process's canary on x86_64, so it is built without the
 * stack protector, as test_main_runs_on_its_static_block is. */
__attribute__((no_stack_protector)) static void test_stack_protector_canary_is_inherited(void) {
#if defined(__x86_64__)
    const uintptr_t seed = 0xa5a5c3c35a5a3c00u;   /* a low byte of 0, as a seed's */
    lc_tcb_self()->canary = seed;
    TEST_ASSERT_EQ((uint64_t)ssp_canary_now(), (uint64_t)seed);
#endif
    ssp_thread_report report = { 0 };
    TEST_ASSERT_EQ(ssp_run_a_thread(&report), 0);
    TEST_ASSERT_EQ(report.failed, 0);
#if defined(__x86_64__)
    TEST_ASSERT_EQ((uint64_t)report.canary, (uint64_t)seed);
#endif
}

int main(int argc, char **argv, char **envp) {
    /* The image a child of test_clone_vm_children_that_end_* execs. */
    if (argc > 1 && lc_string_equal(argv[1], lc_string_length(argv[1]),
                                    EXIT_AT_ONCE_MODE, sizeof(EXIT_AT_ONCE_MODE) - 1))
        return 0;
    test_envp = envp;
    test_init(argc, argv);
    TEST_RUN(test_main_runs_on_its_static_block);
    TEST_RUN(test_thread_block_is_at_the_top_of_its_mapping);
    TEST_RUN(test_fork_child_runs_on_its_copy_of_the_forking_block);
    TEST_RUN(test_clone_settls_child_runs_on_a_block_of_its_own);
    TEST_RUN(test_clone_vm_child_runs_on_a_block_of_its_own);
    TEST_RUN(test_clone_vfork_child_runs_on_its_callers_block);
    TEST_RUN(test_clone_vm_children_that_end_without_returning_keep_the_footprint);
    TEST_RUN(test_frees_into_a_dead_childs_pages_come_back);
    TEST_RUN(test_a_dead_childs_pages_come_before_a_new_segment);
    TEST_RUN(test_join_gives_back_what_a_sys_exit_thread_left);
    TEST_RUN(test_fork_child_joins_a_thread_that_ended_before_the_fork);
    TEST_RUN(test_fork_child_joins_first_then_allocates);
    TEST_RUN_TIMEOUT(test_create_join_cycles_keep_the_footprint, CYCLES_LIMIT_MS);
    TEST_RUN(test_stack_protector_canary_stays_across_the_first_allocation);
    TEST_RUN(test_stack_protector_canary_is_inherited);
    return test_main();
}
