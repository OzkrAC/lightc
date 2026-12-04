/*
 * xm-destroy-inflight-unmap — lio_loop_destroy must not unmap a coroutine's
 * stack while the kernel can still write into it.
 *
 * lio_loop_destroy unmapped the stack of each coroutine and closed the ring
 * with the coroutine's request still in flight: a receive into a buffer on
 * that stack. Closing the ring's fd ends its requests only when it is the
 * last reference to the ring, and a child of fork holds one too, as a
 * server that forks a helper has. So the receive outlived the destroy, and
 * the data that came for the connection later was written by the kernel
 * into whatever had been mapped at the stack's address since. Closing the
 * connection's socket first did not help, as the request holds the socket.
 * Now the loop's teardown cancels each request in flight and reaps it, and
 * only then closes the sockets and unmaps the stacks.
 *
 * Each test serves two connections on port 0: A's handler waits in
 * lio_read, into a buffer on its stack, and B's stops the loop. Once the
 * run has returned, a child of fork holds the ring's fd while the loop is
 * destroyed. Then a page is mapped where A's buffer was, with
 * MAP_FIXED_NOREPLACE, which gets it only once the stack is unmapped, and
 * the client sends INFLIGHT-DATA on A: 200 ms later the page must not hold
 * it, and A's handler must not have been resumed. The first test runs the
 * loop on the thread that destroys it, as v_destroy.c, the review's repro,
 * did; the second on a thread that lives on, waiting, while another
 * destroys the loop, as the kernel runs a request's work on the thread that
 * submitted it; the third on a thread that has exited by the destroy,
 * whose cancelled requests the kernel completes in a worker of its own.
 * With the defect the first two got the data in every run, 20 of 20; the
 * third did not, as the kernel drops a request of an exited thread once
 * it is woken, so that it checks the teardown only.
 *
 * The faultinject build adds a test whose rule fails every io_uring_enter
 * of the destroy, so that the teardown can neither cancel nor reap: it
 * must give up at once, shut A's socket down, and leave A's stack mapped,
 * so that the page cannot be mapped there, and the data must not reach the
 * stack. The program needs io_uring, which qemu-user lacks, and skips
 * there.
 */

#include "test.h"
#include <lightio/lightio.h>
#include <lightc/async.h>
#include <lightc/fault.h>
#include <lightc/socket.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <lightc/time.h>
#include <stdatomic.h>

#define MAP_FIXED_NOREPLACE_FLAG 0x100000   /* <linux/mman.h>, Linux 4.17 */
#define DATA         "INFLIGHT-DATA"
#define DATA_LEN     13
#define LATE_MS      200          /* after the send, for the kernel to write */
#define READY_MS     3000         /* for each step of the setup */
#define HOLDER_MS    3000         /* the child that holds the ring, at most */

static bool have_io_uring;
#define NO_IO_URING "io_uring not available"

static lio_loop *loop;
static _Atomic(int32_t) connections;
static _Atomic(uintptr_t) a_buffer;     /* where A's handler reads into */
static _Atomic(int32_t) a_resumed;      /* its lio_read returned */

/* A waits in lio_read, into a buffer on its stack; B stops the loop. */
static void handler(lio_stream *stream) {
    if (atomic_fetch_add(&connections, 1) == 0) {
        char buf[64];
        lc_bytes_fill(buf, 0, sizeof buf);
        atomic_store(&a_buffer, (uintptr_t)buf);
        (void)lio_read(stream, buf, sizeof buf);
        atomic_store(&a_resumed, 1);
    } else {
        lio_loop_stop(loop);
    }
}

static void say(const char *text) {
    lc_print_string(TEST_FD, text, lc_string_length(text));
}

/* The loop, listening on port 0: its port, or 0 when it cannot be made.
 * The loop's ring takes the lowest free fd and its eventfd the next, and
 * the listener the one after. */
static uint16_t listening_loop(void) {
    lc_result_ptr made = lio_loop_create_ex();
    if (lc_ptr_is_err(made)) return 0;
    loop = made.value;
    lc_sysret probe = lc_kernel_open_file("/dev/null", O_RDONLY, 0);
    if (probe < 0) return 0;
    lc_kernel_close_file((int32_t)probe);
    if (lc_is_err(lio_tcp_serve(loop, 0, handler))) return 0;
    lc_socket_address bound;
    uint32_t length = sizeof bound;
    if (lc_kernel_getsockname((int32_t)probe, &bound, &length) != 0) return 0;
    return lc_network_to_host_16(bound.port);
}

/* Waits up to READY_MS for *flag to be nonzero. */
static bool wait_for(_Atomic(uintptr_t) *flag) {
    for (int32_t ms = 0; ms < READY_MS; ms++) {
        if (atomic_load(flag) != 0) return true;
        lc_time_sleep_milliseconds(1);
    }
    return false;
}

/* A connects, and once its handler waits in lio_read, B: the socket of A,
 * or -1. */
static int32_t connect_a_then_b(uint16_t port, int32_t *b) {
    *b = -1;
    lc_result a = lc_socket_connect_to(127, 0, 0, 1, port);
    if (lc_is_err(a)) return -1;
    if (!wait_for(&a_buffer)) return (int32_t)a.value;
    lc_result second = lc_socket_connect_to(127, 0, 0, 1, port);
    if (lc_is_ok(second)) *b = (int32_t)second.value;
    return (int32_t)a.value;
}

/* A child that holds the ring's fd, and every other, until killed. */
static int32_t fork_holder(void) {
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        for (int32_t ms = 0; ms < HOLDER_MS; ms += 10) lc_time_sleep_milliseconds(10);
        lc_kernel_exit(0);
    }
    return (int32_t)pid;
}

static void end_holder(int32_t pid) {
    if (pid <= 0) return;
    (void)lc_kernel_send_signal(pid, SIGKILL);
    int32_t status;
    (void)lc_kernel_wait_for_child(pid, &status, 0);
}

/* The page where A's buffer was, mapped with MAP_FIXED_NOREPLACE: NULL,
 * with the errno in *error, when something is mapped there still. */
static uint8_t *map_where_a_was(int32_t *error) {
    size_t page = lc_runtime_page_size();
    uintptr_t at = atomic_load(&a_buffer) & ~(uintptr_t)(page - 1);
    void *got = lc_kernel_map_memory((void *)at, page, PROT_READ | PROT_WRITE,
                                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE_FLAG, -1, 0);
    *error = 0;
    if (got == MAP_FAILED) {
        *error = LC_ERR_EXIST;   /* what the kernel gives; lc_kernel_map_memory keeps no errno */
        return NULL;
    }
    if ((uintptr_t)got != at) {   /* a kernel that ignored the flag */
        lc_kernel_unmap_memory(got, page);
        *error = LC_ERR_EXIST;
        return NULL;
    }
    return got;
}

static bool holds_data(uintptr_t at) {
    return lc_string_equal((const char *)at, DATA_LEN, DATA, DATA_LEN);
}

/* ===== The loop's thread destroys it ===== */

static _Atomic(uintptr_t) client_ready;    /* A and B connected */
static _Atomic(uintptr_t) client_go;       /* the loop is destroyed: send */
static _Atomic(uintptr_t) client_sent;
static int32_t client_a = -1, client_b = -1;
static uint16_t client_port;

static int32_t client_thread(void *arg) {
    (void)arg;
    client_a = connect_a_then_b(client_port, &client_b);
    atomic_store(&client_ready, 1);
    if (!wait_for(&client_go)) return 0;
    if (client_a >= 0) (void)lc_socket_send(client_a, DATA, DATA_LEN);
    atomic_store(&client_sent, 1);
    return 0;
}

static void test_destroyed_on_the_loops_thread(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    client_port = listening_loop();
    TEST_REQUIRE_NEQ(client_port, 0);
    lc_thread client;
    TEST_REQUIRE_OK(lc_thread_create(&client, client_thread, NULL));
    lio_loop_run(loop);   /* until B's handler stops it */
    TEST_REQUIRE(wait_for(&client_ready));
    TEST_REQUIRE(client_a >= 0 && client_b >= 0);
    TEST_REQUIRE_NEQ(atomic_load(&a_buffer), 0);

    int32_t holder = fork_holder();
    TEST_REQUIRE(holder > 0);
    lio_loop_destroy(loop);
    int32_t error;
    uint8_t *page = map_where_a_was(&error);
    atomic_store(&client_go, 1);
    bool sent = wait_for(&client_sent);
    lc_time_sleep_milliseconds(LATE_MS);
    uintptr_t at = atomic_load(&a_buffer);
    bool late_write = page != NULL && holds_data(at);
    end_holder(holder);
    lc_thread_join(&client);

    say(page ? "  the page where A's buffer was is mapped again, and holds "
             : "  A's stack is still mapped: ");
    say(page ? (late_write ? "INFLIGHT-DATA: the kernel wrote it after the destroy\n" : "nothing late\n")
             : lc_error_name(error));
    if (!page) lc_print_newline(TEST_FD);
    TEST_ASSERT(sent);
    TEST_ASSERT_NOT_NULL(page);        /* the stack was unmapped */
    TEST_ASSERT(!late_write);          /* the defect */
    TEST_ASSERT_EQ(atomic_load(&a_resumed), 0);
}

/* ===== Another thread destroys it ===== */

static bool runner_waits;                 /* after the run, until released */
static _Atomic(uintptr_t) runner_ran;     /* the run returned */
static _Atomic(uintptr_t) runner_release;

static int32_t run_loop(void *arg) {
    (void)arg;
    lio_loop_run(loop);
    atomic_store(&runner_ran, 1);
    if (runner_waits) (void)wait_for(&runner_release);
    return 0;
}

/* The loop runs on a thread of its own, until B stops it, and the test's
 * thread destroys it: while the loop's thread lives on, as the kernel then
 * runs the loop's requests there, or once it has exited, as the kernel
 * then drops such a request when it is woken, and so the defect did not
 * show. */
static void destroyed_from_another_thread(bool waits) {
    uint16_t port = listening_loop();
    TEST_REQUIRE_NEQ(port, 0);
    runner_waits = waits;
    lc_thread runner;
    TEST_REQUIRE_OK(lc_thread_create(&runner, run_loop, NULL));
    int32_t b;
    int32_t a = connect_a_then_b(port, &b);
    bool ran = wait_for(&runner_ran);   /* B's handler stops the loop */
    if (!waits) lc_thread_join(&runner);
    TEST_REQUIRE(ran && a >= 0 && b >= 0);
    TEST_REQUIRE_NEQ(atomic_load(&a_buffer), 0);

    int32_t holder = fork_holder();
    TEST_REQUIRE(holder > 0);
    lio_loop_destroy(loop);
    int32_t error;
    uint8_t *page = map_where_a_was(&error);
    lc_result sent = lc_socket_send(a, DATA, DATA_LEN);
    lc_time_sleep_milliseconds(LATE_MS);
    bool late_write = page != NULL && holds_data(atomic_load(&a_buffer));
    end_holder(holder);
    if (waits) {
        atomic_store(&runner_release, 1);
        lc_thread_join(&runner);
    }

    say(page ? (late_write ? "  the page holds INFLIGHT-DATA: the kernel wrote it after the destroy\n"
                           : "  the page where A's buffer was holds nothing late\n")
             : "  A's stack is still mapped\n");
    TEST_ASSERT_OK(sent);
    TEST_ASSERT_NOT_NULL(page);
    TEST_ASSERT(!late_write);
    TEST_ASSERT_EQ(atomic_load(&a_resumed), 0);
    lc_socket_close(a);
    lc_socket_close(b);
}

static void test_destroyed_while_the_loops_thread_lives(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    destroyed_from_another_thread(true);
}

static void test_destroyed_after_the_loops_thread_exited(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    destroyed_from_another_thread(false);
}

#ifdef LC_FAULTINJECT

/* ===== The ring fails during the teardown ===== */

static void test_failed_ring_keeps_the_stack(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    uint16_t port = listening_loop();
    TEST_REQUIRE_NEQ(port, 0);
    runner_waits = true;   /* so the kernel would run A's receive, were it woken */
    lc_thread runner;
    TEST_REQUIRE_OK(lc_thread_create(&runner, run_loop, NULL));
    int32_t b;
    int32_t a = connect_a_then_b(port, &b);
    bool ran = wait_for(&runner_ran);
    TEST_REQUIRE(ran && a >= 0 && b >= 0);
    uintptr_t at = atomic_load(&a_buffer);
    TEST_REQUIRE_NEQ(at, 0);

    int32_t holder = fork_holder();
    TEST_REQUIRE(holder > 0);
    lc_fault_rule every_enter = { .nr = SYS_io_uring_enter, .nth = 1, .count = 0,
                                  .error = LC_ERR_BADF };
    lc_result rule = lc_fault_arm(&every_enter);
    TEST_REQUIRE_OK(rule);
    int64_t start = lc_time_now_monotonic();
    lio_loop_destroy(loop);
    int64_t took_ns = lc_time_now_monotonic() - start;
    uint64_t failed = lc_fault_hits(rule.value);
    lc_fault_disarm(rule.value);
    int32_t error;
    uint8_t *page = map_where_a_was(&error);
    (void)lc_socket_send(a, DATA, DATA_LEN);   /* refused, or kept in the socket */
    lc_time_sleep_milliseconds(LATE_MS);
    end_holder(holder);
    atomic_store(&runner_release, 1);
    lc_thread_join(&runner);

    say("  the destroy took ");
    lc_print_signed(TEST_FD, took_ns / 1000);
    say(" us, with ");
    lc_print_unsigned(TEST_FD, failed);
    say(" io_uring_enter failed; A's stack is ");
    say(page ? "unmapped\n" : "still mapped\n");
    TEST_ASSERT(failed >= 1);
    TEST_ASSERT(took_ns < 100000000);   /* it gave up at once, not at its bound */
    TEST_ASSERT_NULL(page);              /* kept, for the receive it could not see end */
    if (page) lc_kernel_unmap_memory(page, lc_runtime_page_size());
    else TEST_ASSERT(!holds_data(at));  /* the shutdown ended the receive */
    TEST_ASSERT_EQ(atomic_load(&a_resumed), 0);
    lc_socket_close(a);
    lc_socket_close(b);
}

#endif /* LC_FAULTINJECT */

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);

    lc_result_ptr ring = lc_async_ring_create(4);
    have_io_uring = lc_ptr_is_ok(ring);
    if (have_io_uring) lc_async_ring_destroy(ring.value);

    TEST_RUN(test_destroyed_on_the_loops_thread);
    TEST_RUN(test_destroyed_while_the_loops_thread_lives);
    TEST_RUN(test_destroyed_after_the_loops_thread_exited);
#ifdef LC_FAULTINJECT
    TEST_RUN(test_failed_ring_keeps_the_stack);
#endif
    return test_main();
}
