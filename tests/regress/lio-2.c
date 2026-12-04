/*
 * lio-2 — an accept that fails must not spin the loop.
 *
 * lio_loop_run, and each worker of lio_loop_run_threaded, armed the accept
 * again at once whatever its completion said. At the fd limit the accept
 * fails at once with EMFILE, as the kernel takes the fd before it looks for
 * a connection, so the loop went round at full CPU, about 99 ticks a second
 * a loop, for as long as the limit held, with or without a connection
 * waiting in the backlog. A listener that had failed for good, shut down,
 * closed, or replaced by a file that is not a socket, spun it the same, for
 * ever, and the loop never returned. Now an accept that fails with EMFILE,
 * ENFILE, ENOBUFS or ENOMEM is tried again after a backoff, an
 * IORING_OP_TIMEOUT of 10 ms that doubles up to 100 ms; one that fails with
 * EINVAL, EBADF or ENOTSOCK stops accepting, and the run returns once its
 * connections have finished, with that errno for lio_loop_error.
 * ECONNABORTED and EINTR are tried again at once, as before, but neither
 * can be made to happen here: Linux's accept gives ECONNABORTED when it
 * cannot read the peer's address, which lightio does not ask for, and
 * EINTR when a signal interrupts an accept that blocks, where lightio's
 * waits by poll inside the ring; and no fault rule reaches inside the ring.
 *
 * Each case runs the server in a child, under a watchdog, on port 0 of
 * 127.0.0.1, and checks from the parent, which reads what the child saw
 * from a page they share. The CPU the server uses is its utime and stime
 * in /proc/<pid>/stat, the sum over all its threads, in ticks of 10 ms,
 * read before and after a window of 1 s: a loop that spins uses about 99
 * ticks there, or as many as the machine gives it, and an idle one 0 or 1,
 * so the bound of 5 leaves room for a loaded machine without letting a
 * spin pass. CPU time is not wall time: a machine that is busy elsewhere
 * slows a spin down, but does not make an idle loop use more.
 *
 *   - At the fd limit, single and threaded: RLIMIT_NOFILE leaves room for
 *     one connection, once the threaded loop's workers have their loops,
 *     which the parent waits for. A first client takes it and gets its echo;
 *     a second connects, which completes in the backlog, and sends. Over the
 *     next second the server must use under 5 ticks, and must not answer the
 *     second client. Once the first closes, freeing its fd, the second must
 *     get its echo within the longest backoff, 100 ms, and 50 ms of slack.
 *     With the second client holding the last fd, the loop is backing off
 *     again 300 ms later, when a SIGUSR1 handler stops it: the run must
 *     return within 100 ms, as a stop of a loop that is not backing off does
 *     (lio-1), since the loop cancels its backoff rather than wait it out.
 *     For the single loop, 150 ms after the return the ring's completion
 *     queue, in /proc/self/fdinfo, must be empty: a backoff timeout left in
 *     flight would have completed into it by then. A case that got
 *     everything right but a time, which only a stall of the machine
 *     stretches, runs again, up to 3 times.
 *   - The listener shut down while it serves a connection: a SIGUSR2
 *     handler shuts the listener down, so the accept fails with EINVAL.
 *     The connection must still be served, the server must use under 5
 *     ticks over the next second, and the run must return within 1 s of
 *     the connection's close, with EINVAL. A new client is refused then,
 *     which the program prints but does not check: the listener's port is
 *     free once it is shut down, and a connect to a free port can, rarely,
 *     get that port as its own and connect to itself.
 *   - The listener closed, or made /dev/null by dup3, before the run: the
 *     accept fails with EBADF or ENOTSOCK, and the run must return within
 *     100 ms, with that errno, the child using under 5 ticks from fork to
 *     exit; with the defect it spun until the watchdog's SIGALRM, 1 s on.
 *   - The listener made /dev/null before lio_loop_run_threaded: each
 *     worker's accept fails with ENOTSOCK, and the workers end without
 *     spinning while the call waits for its stop: under 5 ticks in 1 s. The
 *     call then returns the two workers, and lio_loop_error ENOTSOCK.
 *
 * The program needs io_uring, which qemu-user lacks, and skips there.
 */

#include "test.h"
#include <lightio/lightio.h>
#include <lightc/async.h>
#include <lightc/format.h>
#include <lightc/io.h>
#include <lightc/signal.h>
#include <lightc/socket.h>
#include <lightc/syscall.h>
#include <lightc/time.h>
#include <stdatomic.h>

#define RLIMIT_NOFILE    7
#define ITIMER_REAL      0
#define SO_RCVTIMEO_OPT  20            /* asm-generic, as on both arches */
#define MSG_DONTWAIT_OPT 0x40
#define WORKERS          2
#define TICK_US          10000         /* USER_HZ is 100 on both arches */
#define MAX_TICKS        5             /* in a window of WINDOW_MS */
#define WINDOW_MS        1000
#define LONGEST_BACKOFF_MS 100         /* lightio's LIO_BACKOFF_LAST_MS */
#define SERVE_BOUND_NS   ((LONGEST_BACKOFF_MS + 50) * 1000000LL)
#define STOP_BOUND_NS    100000000LL   /* 100 ms */
#define AT_ONCE_US       100000        /* 100 ms */
#define END_WAIT_MS      1000
#define REPLY_WAIT_MS    1000
#define READY_WAIT_MS    3000
#define TRIES            3

/* What the child saw, in a page it shares with the parent. */
typedef struct {
    _Atomic(int32_t) ready;      /* the child listens, on port */
    _Atomic(int32_t) returned;   /* the run returned */
    uint16_t port;
    int32_t  step;               /* the step of the child's setup that failed, or 0 */
    int32_t  error;              /* that step's errno */
    int32_t  fd_limit;           /* the RLIMIT_NOFILE set, or 0 */
    int32_t  fds_running;        /* the fds the child holds once its workers' loops are made */
    int32_t  loop_error;         /* lio_loop_error after the run */
    int32_t  run_error;          /* lio_loop_run_threaded's .error */
    int64_t  run_value;          /* its .value */
    int64_t  run_us;             /* the run's wall time, for one that must return at once */
    int64_t  stop_ns;            /* when the SIGUSR1 handler stopped the loop */
    int64_t  return_ns;          /* when the run returned */
    int32_t  shutdown_error;     /* the SIGUSR2 handler's shutdown's errno */
    int32_t  shut_down;          /* it ran */
    int64_t  cq_pending;         /* CQEs in the ring 150 ms after the run, or -1 */
} outcome;

/* The setup steps whose failure the child reports */
enum {
    STEP_HANDLER = 10,
    STEP_PROBE,
    STEP_CREATE,
    STEP_RING_FD,
    STEP_SERVE,
    STEP_PORT,
    STEP_LIMIT,
    STEP_BREAK,
};

static outcome *shared;
static bool have_io_uring;
#define NO_IO_URING "io_uring not available"

static void say(const char *text) {
    lc_print_string(TEST_FD, text, lc_string_length(text));
}

static void say_number(const char *text, int64_t value) {
    say(text);
    lc_print_signed(TEST_FD, value);
}

/* ===== The child: a server ===== */

/* The case the child runs, set before the fork */
static bool child_threaded;
static int32_t (*child_break_listener)(int32_t listener);

static lio_loop *child_loop;
static int32_t child_listener = -1;
static int32_t child_ring_fd = -1;
static uint64_t child_old_limit[2];

static void echo(lio_stream *stream) {
    char buf[256];
    int32_t n;
    while ((n = lio_read(stream, buf, sizeof buf)) > 0) {
        if (lio_write(stream, buf, (uint32_t)n) <= 0) break;
    }
}

/* SIGUSR1: lc_time_now_monotonic and lio_loop_stop are async-signal-safe. */
static void stop_in_handler(int signo) {
    (void)signo;
    shared->stop_ns = lc_time_now_monotonic();
    lio_loop_stop(child_loop);
}

/* SIGUSR2: shutdown(2) is a system call, so async-signal-safe too. */
static void shut_down_in_handler(int signo) {
    (void)signo;
    lc_result r = lc_socket_shutdown(child_listener, LC_SHUT_READ);
    shared->shutdown_error = r.error;
    shared->shut_down = 1;
}

static int32_t child_fails(int32_t step, int32_t error) {
    shared->step = step;
    shared->error = error;
    return step;
}

/* The lowest free fd, which the next open takes, or -errno. */
static int32_t lowest_free_fd(void) {
    lc_sysret probe = lc_kernel_open_file("/dev/null", O_RDONLY, 0);
    if (probe < 0) return (int32_t)probe;
    lc_kernel_close_file((int32_t)probe);
    return (int32_t)probe;
}

/* The fds a process has open: the entries of `path`, its /proc/<pid>/fd,
 * but "." and "..". Listing /proc/self/fd counts the listing's own fd too.
 * -1 when it cannot be listed. */
static int32_t count_fds(const char *path) {
    lc_directory dir;
    if (lc_is_err(lc_directory_open(&dir, path))) return -1;
    int32_t count = 0;
    lc_directory_entry entry;
    while (lc_directory_next(&dir, &entry))
        if (entry.name[0] != '.') count++;
    int32_t error = dir.error;
    lc_directory_close(&dir);
    return error == 0 ? count : -1;
}

/* Whether fd is an io_uring, as readlink of /proc/self/fd says. */
static bool is_ring(int32_t fd) {
    char path[32], kind[64];
    lc_format f = lc_format_start(path, sizeof path);
    lc_format_add_text(&f, "/proc/self/fd/");
    lc_format_add_signed(&f, fd);
    lc_format_finish(&f);
    lc_sysret n = lc_kernel_readlinkat(AT_FDCWD, path, kind, sizeof kind - 1);
    if (n <= 0) return false;
    return lc_string_equal(kind, (size_t)n, "anon_inode:[io_uring]", 21);
}

/* The CQEs waiting in the completion queue of ring fd, CqTail - CqHead in
 * /proc/self/fdinfo, or -1 where the kernel does not show them (before
 * 5.14 or so). */
static int64_t ring_cq_pending(int32_t fd) {
    char path[40];
    lc_format f = lc_format_start(path, sizeof path);
    lc_format_add_text(&f, "/proc/self/fdinfo/");
    lc_format_add_signed(&f, fd);
    lc_format_finish(&f);
    lc_sysret info = lc_kernel_open_file(path, O_RDONLY, 0);
    if (info < 0) return -1;
    static char text[4096];
    lc_sysret n = lc_kernel_read_all((int32_t)info, text, sizeof text - 1);
    lc_kernel_close_file((int32_t)info);
    if (n <= 0) return -1;
    int64_t head = -1, tail = -1;
    for (int64_t i = 0; i < n; i++) {
        if (i > 0 && text[i - 1] != '\n') continue;
        int64_t *field = NULL;
        size_t skip = 0;
        if (n - i > 8 && lc_string_equal(text + i, 8, "CqHead:\t", 8)) { field = &head; skip = 8; }
        if (n - i > 8 && lc_string_equal(text + i, 8, "CqTail:\t", 8)) { field = &tail; skip = 8; }
        if (field == NULL) continue;
        int64_t value = 0;
        for (int64_t j = i + (int64_t)skip; j < n && text[j] >= '0' && text[j] <= '9'; j++)
            value = value * 10 + (text[j] - '0');
        *field = value;
    }
    if (head < 0 || tail < 0) return -1;
    return (int64_t)(uint32_t)((uint32_t)tail - (uint32_t)head);
}

/* The child's loop, listening on port 0, its ring's and listener's fds,
 * and its handlers. 0, or the step that failed. */
static int32_t child_listen(void) {
    if (lc_is_err(lc_signal_handle(LC_SIGUSR1, stop_in_handler)) ||
        lc_is_err(lc_signal_handle(SIGUSR2, shut_down_in_handler)))
        return child_fails(STEP_HANDLER, 0);
    /* The loop's ring takes the lowest free fd, its eventfd the next, and
     * the listener the one after. */
    int32_t first = lowest_free_fd();
    if (first < 0) return child_fails(STEP_PROBE, -first);
    lc_result_ptr made = lio_loop_create_ex();
    if (lc_ptr_is_err(made)) return child_fails(STEP_CREATE, made.error);
    child_loop = made.value;
    child_ring_fd = first;
    if (!is_ring(child_ring_fd)) return child_fails(STEP_RING_FD, 0);
    int32_t next = lowest_free_fd();
    if (next < 0) return child_fails(STEP_PROBE, -next);
    lc_result served = lio_tcp_serve(child_loop, 0, echo);
    if (lc_is_err(served)) return child_fails(STEP_SERVE, served.error);
    child_listener = next;
    lc_socket_address bound;
    uint32_t bound_length = sizeof bound;
    lc_sysret named = lc_kernel_getsockname(child_listener, &bound, &bound_length);
    if (named != 0) return child_fails(STEP_PORT, (int32_t)-named);
    shared->port = lc_network_to_host_16(bound.port);
    return 0;
}

/* Sets RLIMIT_NOFILE's soft limit to `limit`, keeping the old one. */
static bool set_fd_limit(int32_t limit) {
    if (lc_syscall4(SYS_prlimit64, 0, RLIMIT_NOFILE, 0, (int64_t)child_old_limit) < 0) return false;
    uint64_t lowered[2] = { (uint64_t)limit, child_old_limit[1] };
    return lc_syscall4(SYS_prlimit64, 0, RLIMIT_NOFILE, (int64_t)lowered, 0) == 0;
}

static void restore_fd_limit(void) {
    (void)lc_syscall4(SYS_prlimit64, 0, RLIMIT_NOFILE, (int64_t)child_old_limit, 0);
}

/* Runs the loop, single or threaded, and says how it returned. */
static void child_run(void) {
    if (child_threaded) {
        lc_result r = lio_loop_run_threaded(child_loop, WORKERS);
        shared->run_error = r.error;
        shared->run_value = r.value;
    } else {
        lio_loop_run(child_loop);
    }
    shared->return_ns = lc_time_now_monotonic();
    shared->loop_error = lio_loop_error(child_loop);
}

/* The fd a connection would take once `extra` more fds are open, at most
 * 2 * WORKERS: the lowest free one after as many opens, so that a hole in
 * the fd table, as an fd the program inherited can leave, counts right.
 * Or -errno. */
static int32_t fd_after(int32_t extra) {
    int32_t held[2 * WORKERS];
    int32_t opened = 0;
    lc_sysret fd = 0;
    while (opened < extra) {
        fd = lc_kernel_open_file("/dev/null", O_RDONLY, 0);
        if (fd < 0) break;
        held[opened++] = (int32_t)fd;
    }
    int32_t next = fd < 0 ? (int32_t)fd : lowest_free_fd();
    for (int32_t i = 0; i < opened; i++) lc_kernel_close_file(held[i]);
    return next;
}

/* At the fd limit: room for one connection, past the workers' rings and
 * eventfds, two fds each, which lio_loop_run_threaded makes. */
static int32_t fd_limit_child(void) {
    int32_t step = child_listen();
    if (step != 0) return step;
    int32_t free_fd = fd_after(child_threaded ? 2 * WORKERS : 0);
    if (free_fd < 0) return child_fails(STEP_PROBE, -free_fd);
    if (child_threaded) {
        int32_t open_now = count_fds("/proc/self/fd");
        if (open_now < 0) return child_fails(STEP_PROBE, 0);
        shared->fds_running = open_now - 1 + 2 * WORKERS;   /* less the listing's own */
    }
    int32_t limit = free_fd + 1;
    if (!set_fd_limit(limit)) return child_fails(STEP_LIMIT, 0);
    shared->fd_limit = limit;
    atomic_store(&shared->ready, 1);
    child_run();
    restore_fd_limit();
    if (!child_threaded) {
        lc_time_sleep_milliseconds(150);   /* past any backoff left in flight */
        shared->cq_pending = ring_cq_pending(child_ring_fd);
    }
    atomic_store(&shared->returned, 1);
    return 0;
}

/* A listener that the parent's SIGUSR2 shuts down while the loop serves. */
static int32_t shut_down_child(void) {
    int32_t step = child_listen();
    if (step != 0) return step;
    atomic_store(&shared->ready, 1);
    child_run();
    atomic_store(&shared->returned, 1);
    return 0;
}

/* A listener broken before the run, which must return at once. */
static int32_t broken_before_run_child(void) {
    int32_t step = child_listen();
    if (step != 0) return step;
    int32_t broken = child_break_listener(child_listener);
    if (broken != 0) return child_fails(STEP_BREAK, broken);
    atomic_store(&shared->ready, 1);
    int64_t start = lc_time_start_timer();
    child_run();
    shared->run_us = lc_time_elapsed_microseconds(start);
    atomic_store(&shared->returned, 1);
    return 0;
}

static int32_t close_listener(int32_t listener) {
    return (int32_t)-lc_kernel_close_file(listener);
}

/* dup3 of /dev/null onto it: the fd stays open, but is no socket. */
static int32_t listener_to_dev_null(int32_t listener) {
    lc_sysret null = lc_kernel_open_file("/dev/null", O_RDONLY, 0);
    if (null < 0) return (int32_t)-null;
    lc_sysret duped = lc_kernel_duplicate_fd((int32_t)null, listener, 0);
    lc_kernel_close_file((int32_t)null);
    return duped < 0 ? (int32_t)-duped : 0;
}

/* ===== The parent ===== */

/* Forks body under a watchdog of `seconds`. The child's pid, or -1. */
static int32_t start_child(int32_t (*body)(void), int64_t seconds) {
    lc_bytes_fill(shared, 0, sizeof *shared);
    shared->cq_pending = -1;
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        int64_t watchdog[4] = { 0, 0, seconds, 0 };   /* struct itimerval: once */
        (void)lc_syscall3(SYS_setitimer, ITIMER_REAL, (int64_t)watchdog, 0);
        lc_kernel_exit(body());
    }
    return pid > 0 ? (int32_t)pid : -1;
}

/* Waits for the child to end: its wait status, and its CPU time from fork
 * to exit, over all its threads, in *cpu_us. The child's watchdog bounds
 * the wait. */
static int32_t end_child(int32_t pid, int64_t *cpu_us) {
    int32_t status = -1;
    int64_t usage[18] = { 0 };   /* struct rusage: ru_utime and ru_stime first */
    *cpu_us = -1;
    if (lc_syscall4(SYS_wait4, pid, (int64_t)&status, 0, (int64_t)usage) == pid)
        *cpu_us = (usage[0] + usage[2]) * 1000000 + usage[1] + usage[3];
    return status;
}

/* Waits up to READY_WAIT_MS for the child to listen, or to fail a step. */
static bool child_ready(void) {
    for (int32_t ms = 0; ms < READY_WAIT_MS; ms += 5) {
        if (atomic_load(&shared->ready)) return true;
        if (shared->step != 0) return false;
        lc_time_sleep_milliseconds(5);
    }
    return false;
}

/* Waits up to `ms` for the child's run to return. */
static bool run_returned_within(int64_t ms) {
    for (int64_t waited = 0; waited < ms; waited++) {
        if (atomic_load(&shared->returned)) return true;
        lc_time_sleep_milliseconds(1);
    }
    return atomic_load(&shared->returned) != 0;
}

/* The CPU time the child has used, over all its threads, in ticks:
 * utime and stime, fields 14 and 15 of /proc/<pid>/stat. Field 2, the
 * command, is in parentheses and may hold spaces, so the count starts
 * after its last ')'. -1 when it cannot be read. */
static int64_t cpu_ticks(int32_t pid) {
    char path[40];
    lc_format f = lc_format_start(path, sizeof path);
    lc_format_add_text(&f, "/proc/");
    lc_format_add_signed(&f, pid);
    lc_format_add_text(&f, "/stat");
    lc_format_finish(&f);
    lc_sysret fd = lc_kernel_open_file(path, O_RDONLY, 0);
    if (fd < 0) return -1;
    char text[1024];
    lc_sysret n = lc_kernel_read_all((int32_t)fd, text, sizeof text - 1);
    lc_kernel_close_file((int32_t)fd);
    if (n <= 0) return -1;
    int64_t i = n - 1;
    while (i >= 0 && text[i] != ')') i--;
    if (i < 0) return -1;
    int32_t field = 2;
    int64_t utime = -1;
    for (i++; i < n; ) {
        while (i < n && text[i] == ' ') i++;
        if (i >= n) break;
        field++;
        int64_t value = 0;
        for (; i < n && text[i] >= '0' && text[i] <= '9'; i++) value = value * 10 + (text[i] - '0');
        while (i < n && text[i] != ' ') i++;
        if (field == 14) utime = value;
        if (field == 15) return utime + value;
    }
    return -1;
}

/* The child's CPU over a window of WINDOW_MS, in ticks, or -1. */
static int64_t ticks_over_a_window(int32_t pid) {
    int64_t before = cpu_ticks(pid);
    lc_time_sleep_milliseconds(WINDOW_MS);
    int64_t after = cpu_ticks(pid);
    return before < 0 || after < 0 ? -1 : after - before;
}

/* A client of the child's server, whose receives wait REPLY_WAIT_MS at
 * most, or -1. */
static int32_t client(void) {
    lc_result c = lc_socket_connect_to(127, 0, 0, 1, shared->port);
    if (lc_is_err(c)) return -1;
    int32_t fd = (int32_t)c.value;
    struct { int64_t seconds, microseconds; } wait = { REPLY_WAIT_MS / 1000, (REPLY_WAIT_MS % 1000) * 1000 };
    (void)lc_socket_set_option(fd, LC_SOL_SOCKET, SO_RCVTIMEO_OPT, &wait, sizeof wait);
    return fd;
}

static bool send_text(int32_t fd, const char *text) {
    if (fd < 0) return false;
    lc_result sent = lc_socket_send(fd, text, lc_string_length(text));
    return lc_is_ok(sent) && sent.value == (int64_t)lc_string_length(text);
}

/* Waits for the echo of text, REPLY_WAIT_MS at most. */
static bool got_echo(int32_t fd, const char *text) {
    if (fd < 0) return false;
    char reply[64];
    lc_result got = lc_socket_receive(fd, reply, sizeof reply);
    return lc_is_ok(got) && lc_string_equal(reply, (size_t)got.value, text, lc_string_length(text));
}

static bool echoes(int32_t fd, const char *text) {
    return send_text(fd, text) && got_echo(fd, text);
}

/* Whether a reply is waiting on fd now. */
static bool answered_yet(int32_t fd) {
    char reply[64];
    return lc_syscall6(SYS_recvfrom, fd, (int64_t)reply, sizeof reply, MSG_DONTWAIT_OPT, 0, 0) > 0;
}

static void say_status(int32_t status) {
    if ((status & 0x7f) != 0) {
        say_number("the child died of signal ", status & 0x7f);
        if ((status & 0x7f) == LC_SIGALRM) say(", its watchdog's");
    } else if (shared->step != 0) {
        say_number("setup step ", shared->step);
        say(" failed: ");
        say(lc_error_name(shared->error));
    } else {
        say_number("exit ", (status >> 8) & 0xff);
    }
}

/* Checks the child's status: it exited 0, every step of its setup done. */
static bool child_ended_well(int32_t status) {
    TEST_ASSERT_EQ(status & 0x7f, 0);          /* 14, SIGALRM: a run never returned */
    TEST_ASSERT_EQ((status >> 8) & 0xff, 0);   /* a step of the setup failed: */
    TEST_ASSERT_EQ(shared->step, 0);           /* this one */
    return status == 0 && shared->step == 0;
}

/* ===== At the fd limit ===== */

typedef struct {
    int32_t status;
    bool    first_echoed;    /* the first client, before the limit is met */
    bool    answered_early;  /* the second, while the first held the last fd */
    int64_t ticks;           /* the server's CPU over the window at the limit */
    int64_t served_ns;       /* from the first's close to the second's echo, or -1 */
} limit_seen;

/* Waits until the child holds the fds of all its workers' loops.
 * lio_loop_run_threaded makes each worker's loop just before it starts
 * that worker, so a client that connects sooner can be accepted by the
 * first worker into the fd the next worker's loop was to take: that worker
 * is then left out, and the loop has room to spare at the limit. */
static void wait_for_workers(int32_t pid) {
    char path[40];
    lc_format f = lc_format_start(path, sizeof path);
    lc_format_add_text(&f, "/proc/");
    lc_format_add_signed(&f, pid);
    lc_format_add_text(&f, "/fd");
    lc_format_finish(&f);
    for (int32_t ms = 0; ms < READY_WAIT_MS; ms++) {
        if (count_fds(path) >= shared->fds_running) return;
        lc_time_sleep_milliseconds(1);
    }
    say("  the child did not make its workers' loops in time\n");
}

static limit_seen fd_limit_try(bool threaded) {
    limit_seen seen = { -1, false, false, -1, -1 };
    child_threaded = threaded;
    int32_t pid = start_child(fd_limit_child, 10);
    if (pid < 0) return seen;
    if (child_ready()) {
        if (threaded) wait_for_workers(pid);
        int32_t first = client();
        seen.first_echoed = echoes(first, "one");
        int32_t second = client();              /* completes in the backlog */
        (void)send_text(second, "two");
        lc_time_sleep_milliseconds(300);        /* the backoff grows to 80 ms and more */
        seen.ticks = ticks_over_a_window(pid);
        seen.answered_early = second >= 0 && answered_yet(second);
        if (first >= 0) lc_socket_close(first); /* frees the server's fd */
        int64_t closed = lc_time_now_monotonic();
        if (!seen.answered_early && got_echo(second, "two"))
            seen.served_ns = lc_time_now_monotonic() - closed;
        lc_time_sleep_milliseconds(300);        /* at the limit again, backing off */
        (void)lc_kernel_send_signal(pid, LC_SIGUSR1);
        int64_t cpu_us;
        seen.status = end_child(pid, &cpu_us);  /* before the close: see fd_limit_child */
        if (second >= 0) lc_socket_close(second);
    } else {
        (void)lc_kernel_send_signal(pid, SIGKILL);
        int64_t cpu_us;
        seen.status = end_child(pid, &cpu_us);
    }
    return seen;
}

static void say_limit_seen(const limit_seen *seen) {
    say("  ");
    say_status(seen->status);
    say_number(", RLIMIT_NOFILE ", shared->fd_limit);
    say_number(": first client echoed ", seen->first_echoed);
    say_number(", second answered early ", seen->answered_early);
    say_number("; at the limit the server used ", seen->ticks);
    say_number(" ticks in ", WINDOW_MS);
    say_number(" ms; the second was served ", seen->served_ns / 1000);
    say(" us after the first closed; ");
    if (shared->stop_ns != 0 && shared->return_ns != 0)
        say_number("the run returned ", (shared->return_ns - shared->stop_ns) / 1000);
    else
        say("the run did not return");
    say(" us after the stop");
    if (!child_threaded) say_number(", CQEs in the ring after it ", shared->cq_pending);
    lc_print_newline(TEST_FD);
}

static void fd_limit_case(bool threaded) {
    limit_seen seen;
    for (int32_t attempt = 0; attempt < TRIES; attempt++) {
        seen = fd_limit_try(threaded);
        say_limit_seen(&seen);
        int64_t stop_took = shared->return_ns - shared->stop_ns;
        bool right_but_late = seen.status == 0 && shared->step == 0 && seen.first_echoed &&
                              !seen.answered_early && seen.ticks >= 0 && seen.ticks < MAX_TICKS &&
                              (seen.served_ns < 0 || seen.served_ns >= SERVE_BOUND_NS ||
                               shared->stop_ns == 0 || stop_took >= STOP_BOUND_NS);
        if (!right_but_late) break;
    }
    if (!child_ended_well(seen.status)) return;
    TEST_ASSERT(seen.first_echoed);
    TEST_ASSERT(!seen.answered_early);         /* the limit was not met */
    TEST_ASSERT(seen.ticks >= 0);
    TEST_ASSERT(seen.ticks < MAX_TICKS);       /* 99 with the defect: a spin */
    TEST_ASSERT(seen.served_ns >= 0);          /* not served once an fd freed */
    TEST_ASSERT(seen.served_ns < SERVE_BOUND_NS);
    TEST_ASSERT_NEQ(shared->stop_ns, 0);
    TEST_ASSERT(shared->return_ns - shared->stop_ns < STOP_BOUND_NS);
    TEST_ASSERT_EQ(shared->loop_error, 0);
    if (threaded) {
        TEST_ASSERT_EQ(shared->run_error, 0);
        TEST_ASSERT_EQ(shared->run_value, (int64_t)WORKERS);
    } else if (shared->cq_pending < 0) {
        say("  this kernel's fdinfo shows no CqHead and CqTail: the ring's queue is not checked\n");
    } else {
        TEST_ASSERT_EQ(shared->cq_pending, 0);   /* a backoff outlived the run */
    }
}

static void test_single_loop_at_the_fd_limit(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    fd_limit_case(false);
}

static void test_threaded_loop_at_the_fd_limit(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    fd_limit_case(true);
}

/* ===== The listener shut down while the loop serves ===== */

static void test_listener_shut_down_while_serving(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    child_threaded = false;
    int32_t pid = start_child(shut_down_child, 5);
    TEST_REQUIRE(pid > 0);
    bool ready = child_ready();
    bool first_echoed = false, second_echoed = false, refused = false;
    bool returned_early = false, ended = false;
    int64_t ticks = -1, ended_us = -1;
    if (ready) {
        int32_t connection = client();
        first_echoed = echoes(connection, "one");
        (void)lc_kernel_send_signal(pid, SIGUSR2);   /* the accept fails with EINVAL */
        lc_time_sleep_milliseconds(50);
        ticks = ticks_over_a_window(pid);
        returned_early = atomic_load(&shared->returned) != 0;
        second_echoed = echoes(connection, "1b");
        int32_t late = client();
        refused = late < 0;
        if (late >= 0) lc_socket_close(late);
        if (connection >= 0) lc_socket_close(connection);
        int64_t closed = lc_time_now_monotonic();
        ended = run_returned_within(END_WAIT_MS);
        if (ended) ended_us = (shared->return_ns - closed) / 1000;
        else (void)lc_kernel_send_signal(pid, LC_SIGUSR1);   /* with the defect, a spin */
    } else {
        (void)lc_kernel_send_signal(pid, SIGKILL);
    }
    int64_t cpu_us;
    int32_t status = end_child(pid, &cpu_us);

    say("  ");
    say_status(status);
    say_number(": shut down ", shared->shut_down);
    say(" (");
    say(lc_error_name(shared->shutdown_error));
    say_number("), echoed before ", first_echoed);
    say_number(" and after ", second_echoed);
    say_number(", a new client refused ", refused);
    say_number("; the server used ", ticks);
    say_number(" ticks in ", WINDOW_MS);
    say(" ms after the shutdown; ");
    if (ended) {
        say_number("the run returned ", ended_us);
        say(" us after the connection closed, with ");
    } else {
        say("the run did not return once the connection closed; with ");
    }
    say(lc_error_name(shared->loop_error));
    lc_print_newline(TEST_FD);

    if (!child_ended_well(status)) return;
    TEST_ASSERT_EQ(shared->shut_down, 1);
    TEST_ASSERT_EQ(shared->shutdown_error, 0);
    TEST_ASSERT(first_echoed);
    TEST_ASSERT(second_echoed);                /* the connection is still served */
    TEST_ASSERT(!returned_early);             /* before its connection finished */
    TEST_ASSERT(ticks >= 0);
    TEST_ASSERT(ticks < MAX_TICKS);            /* 99 with the defect */
    TEST_ASSERT(ended);                        /* once its connection finished */
    TEST_ASSERT_EQ(shared->loop_error, LC_ERR_INVAL);
}

/* ===== A listener broken before the run ===== */

/* Runs the case, again while it got its error but late, and checks it. */
static void expect_error_at_once(int32_t (*break_listener)(int32_t), int32_t error) {
    int32_t status = -1;
    int64_t cpu_us = -1;
    child_threaded = false;
    child_break_listener = break_listener;
    for (int32_t attempt = 0; attempt < TRIES; attempt++) {
        int32_t pid = start_child(broken_before_run_child, 1);
        TEST_REQUIRE(pid > 0);
        status = end_child(pid, &cpu_us);
        say("  ");
        say_status(status);
        if (status == 0) {
            say(": ");
            say(lc_error_name(shared->loop_error));
            say_number(" after ", shared->run_us);
            say(" us");
        }
        say_number(", the child's CPU ", cpu_us);
        say_number(" us (", cpu_us / TICK_US);
        say(" ticks)\n");
        bool right_but_late = status == 0 && shared->loop_error == error &&
                              cpu_us >= 0 && cpu_us < MAX_TICKS * TICK_US &&
                              shared->run_us >= AT_ONCE_US;
        if (!right_but_late) break;
    }
    if (!child_ended_well(status)) return;
    TEST_ASSERT_EQ(shared->loop_error, error);
    TEST_ASSERT(shared->run_us < AT_ONCE_US);
    TEST_ASSERT(cpu_us >= 0 && cpu_us < MAX_TICKS * TICK_US);
}

static void test_listener_closed_before_the_run(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    expect_error_at_once(close_listener, LC_ERR_BADF);
}

static void test_listener_not_a_socket(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    expect_error_at_once(listener_to_dev_null, LC_ERR_NOTSOCK);
}

/* ===== The workers' listener not a socket ===== */

static void test_threaded_listener_not_a_socket(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    child_threaded = true;
    child_break_listener = listener_to_dev_null;
    int32_t pid = start_child(broken_before_run_child, 5);
    TEST_REQUIRE(pid > 0);
    int64_t ticks = -1;
    bool returned_early = false;
    if (child_ready()) {
        lc_time_sleep_milliseconds(50);   /* the workers start, and fail */
        ticks = ticks_over_a_window(pid);
        returned_early = atomic_load(&shared->returned) != 0;
        (void)lc_kernel_send_signal(pid, LC_SIGUSR1);
    } else {
        (void)lc_kernel_send_signal(pid, SIGKILL);
    }
    int64_t cpu_us;
    int32_t status = end_child(pid, &cpu_us);

    say("  ");
    say_status(status);
    say_number(": the workers used ", ticks);
    say_number(" ticks in ", WINDOW_MS);
    say_number(" ms; the call returned ", shared->run_value);
    say(" workers, ");
    say(lc_error_name(shared->run_error));
    say(", with ");
    say(lc_error_name(shared->loop_error));
    say(" for lio_loop_error\n");

    if (!child_ended_well(status)) return;
    TEST_ASSERT(!returned_early);              /* it waits for its stop */
    TEST_ASSERT(ticks >= 0);
    TEST_ASSERT(ticks < MAX_TICKS);            /* about 99 a worker with the defect */
    TEST_ASSERT_EQ(shared->run_error, 0);
    TEST_ASSERT_EQ(shared->run_value, (int64_t)WORKERS);
    TEST_ASSERT_EQ(shared->loop_error, LC_ERR_NOTSOCK);
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);

    lc_result_ptr ring = lc_async_ring_create(4);
    have_io_uring = lc_ptr_is_ok(ring);
    if (have_io_uring) lc_async_ring_destroy(ring.value);
    shared = lc_kernel_map_memory(NULL, 4096, PROT_READ | PROT_WRITE,
                                  MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (shared == MAP_FAILED) return 2;

    TEST_RUN(test_single_loop_at_the_fd_limit);
    TEST_RUN(test_threaded_loop_at_the_fd_limit);
    TEST_RUN(test_listener_shut_down_while_serving);
    TEST_RUN(test_listener_closed_before_the_run);
    TEST_RUN(test_listener_not_a_socket);
    TEST_RUN(test_threaded_listener_not_a_socket);
    return test_main();
}
