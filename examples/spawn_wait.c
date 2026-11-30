/*
 * spawn_wait: start a program with lc_process_spawn, read what it writes,
 * and wait for its end through a pidfd, to a deadline.
 *
 * The program's stdout is the write end of a pipe: an LC_SPAWN_DUP2 action
 * makes its fd 1 a copy of that end, in the child alone. The parent then
 * closes its own copy, so that the read end gives the end of the output
 * once the program has exited, and reads to that end before it waits for
 * the program, as a program that writes more than a pipe holds waits for
 * a reader. lc_wait_fd waits on the pipe, then on the pidfd, each to the
 * one deadline, and lc_process_wait reaps the program and tells how it
 * ended. A program still running at the deadline is killed through its
 * pidfd, which reaches it whatever has become of its pid, and reaped.
 *
 * The program is the host's /bin/sh, which qemu-user runs natively, as it
 * runs any program of the host.
 */
#include <lightc/event.h>
#include <lightc/process.h>
#include <lightc/string.h>
#include <lightc/syscall.h>
#include <lightc/time.h>

#include "checks.h"

#define DEADLINE_NS (10 * 1000000000LL)     /* how long the program may take */

static char *const shell_argv[] = { "sh", "-c", "echo spawned; exit 3", NULL };
static char *const missing_argv[] = { "no-such-program", NULL };

/* Print a check's name and its result, with the name of the errno that
 * failed it, if one did. Returns whether it passed. */
static bool check(const char *name, bool passed, int32_t error) {
    checks_say(name);
    if (!passed && error != 0) {
        checks_say(" (");
        checks_say(lc_error_name(error));
        checks_say(")");
    }
    say_pass_fail(passed);
    return passed;
}

/* Read what fd gives until its end into buffer, of size bytes, waiting for
 * each part with lc_wait_fd until deadline_ns. value = the bytes read.
 * LC_ERR_TIMEDOUT at the deadline; LC_ERR_NOBUFS when more comes than
 * fits. */
static lc_result read_to_end(int32_t fd, char *buffer, size_t size, int64_t deadline_ns) {
    size_t length = 0;
    for (;;) {
        lc_result r = lc_wait_fd(fd, LC_POLLIN, deadline_ns);
        if (r.error == LC_ERR_INTR) continue;    /* a signal handler ran: wait again, to the same deadline */
        if (lc_is_err(r)) return r;
        /* There is data, or the end, so the read does not wait. A full
         * buffer reads one byte more, to tell the end from more data. */
        char spare;
        bool full = length == size;
        r = lc_result_from_sysret(lc_kernel_read_bytes(fd, full ? &spare : buffer + length,
                                                       full ? 1 : size - length));
        if (lc_is_err(r)) return r;
        if (r.value == 0) return lc_ok((int64_t)length);
        if (full) return lc_err(LC_ERR_NOBUFS);
        length += (size_t)r.value;
    }
}

int main(int argc, char **argv, char **envp) {
    (void)argc; (void)argv;

    /* The pipe for the program's output. Both ends are close-on-exec, so
     * the program gets only the fd 1 that LC_SPAWN_DUP2 makes. */
    int32_t pipe_fds[2];
    lc_result r = lc_result_from_sysret(lc_kernel_create_pipe(pipe_fds, O_CLOEXEC));
    if (!check("pipe", lc_is_ok(r), r.error)) return checks_summary();

    lc_spawn_action actions[] = { { .kind = LC_SPAWN_DUP2, .fd = 1, .from = pipe_fds[1] } };
    lc_spawn_options options = { .path = "/bin/sh", .argv = shell_argv, .envp = envp,
                                 .flags = LC_SPAWN_PIDFD };
    lc_spawn_result child;
    r = lc_process_spawn(&options, actions, 1, &child);
    (void)lc_kernel_close_file(pipe_fds[1]);     /* the program has its own copy */
    if (!check("spawn_with_a_pidfd", lc_is_ok(r) && child.pid == r.value && child.pidfd >= 0, r.error)) {
        (void)lc_kernel_close_file(pipe_fds[0]);
        return checks_summary();
    }

    /* Its output to the end, then its end, both by the one deadline. */
    int64_t deadline = lc_time_now_ns(LC_CLOCK_MONOTONIC) + DEADLINE_NS;
    char output[64];
    r = read_to_end(pipe_fds[0], output, sizeof output, deadline);
    (void)lc_kernel_close_file(pipe_fds[0]);
    check("output_read_to_its_end",
          lc_is_ok(r) && lc_string_equal(output, (size_t)r.value, "spawned\n", 8), r.error);

    do {
        r = lc_wait_fd(child.pidfd, LC_POLLIN, deadline);
    } while (r.error == LC_ERR_INTR);
    check("pidfd_ready_by_the_deadline", lc_is_ok(r) && (r.value & LC_POLLIN), r.error);
    /* Still running at the deadline: kill it, so that the wait reaps it. */
    if (lc_is_err(r)) (void)lc_pidfd_send_signal(child.pidfd, SIGKILL);

    lc_wait_status status;
    do {
        r = lc_process_wait(child.pidfd, 0, &status);
    } while (r.error == LC_ERR_INTR);
    (void)lc_kernel_close_file(child.pidfd);
    check("exit_code",
          lc_is_ok(r) && r.value == child.pid && status.state == LC_CHILD_EXITED
              && lc_wait_status_exit_code(&status) == 3,
          r.error);

    /* A program that is not there. The child's exec fails, the child sends
     * the errno back and exits, and the spawn reaps it and returns the
     * errno: failed_step is the step that failed, the exec, which comes
     * after the count actions, here none. No child is left to wait for. */
    lc_spawn_options missing = { .path = "/nonexistent/no-such-program", .argv = missing_argv,
                                 .envp = envp, .flags = LC_SPAWN_PIDFD };
    r = lc_process_spawn(&missing, NULL, 0, &child);
    check("exec_failure_gives_its_errno",
          r.error == LC_ERR_NOENT && child.failed_step == 0 && child.pid == -1 && child.pidfd == -1,
          r.error);
    r = lc_process_wait_pid(-1, LC_WAIT_NOHANG, NULL);
    check("no_child_left", r.error == LC_ERR_CHILD, r.error);

    return checks_summary();
}
