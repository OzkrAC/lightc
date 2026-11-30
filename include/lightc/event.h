#ifndef LIGHTC_EVENT_H
#define LIGHTC_EVENT_H

#include "types.h"

/*
 * Event counters, and waits until descriptors are ready.
 *
 * Event counters: an eventfd, a descriptor that holds a 64-bit counter. A
 * write adds to the counter and a read takes it, so a thread, a signal
 * handler or another process can wake one that waits to read the fd,
 * in a read, in poll or in an io_uring read.
 *
 * lc_event_fd_create makes the fd close-on-exec, as lightc makes every fd
 * it opens, unless flags has LC_EVENT_FD_INHERIT, and blocking unless
 * flags has LC_EVENT_FD_NONBLOCK. lc_event_fd_write and lc_event_fd_read
 * each make one system call and touch no state of lightc's, so a signal
 * handler can call them, and so can the child of a raw clone.
 *
 * <lightc/signal.h> has the signalfd, and <lightc/time.h> the timerfd.
 *
 * Waits: lc_poll waits until one of several descriptors is ready, and
 * lc_wait_fd until one is, each until a deadline at most: an eventfd, a
 * pipe, a socket, a signalfd, a timerfd, or a pidfd of <lightc/process.h>,
 * which is ready to read once its process has ended, so that a process
 * that is not the parent, and cannot wait for it with lc_process_wait,
 * can still wait for it to end. The deadline is a time of
 * CLOCK_MONOTONIC in nanoseconds, as <lightc/time.h> says:
 * lc_time_now_ns(LC_CLOCK_MONOTONIC) plus the time to wait.
 * LC_DEADLINE_NEVER waits with no time limit, and 0, or any deadline that
 * has passed, looks once without waiting.
 *
 * Neither retries a wait that a signal handler ends: each returns
 * LC_ERR_INTR at once, so the caller sees what the handler set, such as a
 * flag that asks it to stop, and decides whether to wait again, to the
 * same deadline. A handler that runs after the caller looked at its flag
 * and before the wait began is not seen until the wait ends some other
 * way: to see it too, have the handler write to an eventfd that the wait
 * includes, or block the signal, look at the flag, and wait with
 * <lightc/syscall.h>'s lc_kernel_ppoll and a mask that unblocks the
 * signal for the wait alone. lc_poll and lc_wait_fd read the clock and
 * make one ppoll, at most, and touch no state of lightc's, so a signal
 * handler can call them, and so can the child of a raw clone.
 */

/* Flags for lc_event_fd_create. LC_EVENT_FD_SEMAPHORE and
 * LC_EVENT_FD_NONBLOCK are the kernel's EFD_SEMAPHORE and EFD_NONBLOCK.
 * LC_EVENT_FD_INHERIT is lightc's own and never reaches the kernel: the
 * fd is then not close-on-exec, for a program that hands it to one it
 * execs. */
#define LC_EVENT_FD_SEMAPHORE  1
#define LC_EVENT_FD_NONBLOCK   04000
#define LC_EVENT_FD_INHERIT    0x40000000

/*
 * Create an event counter, with its counter at initial. value = fd. It is
 * close-on-exec unless flags has LC_EVENT_FD_INHERIT, and its reads and
 * writes wait unless flags has LC_EVENT_FD_NONBLOCK. With
 * LC_EVENT_FD_SEMAPHORE a read takes 1 from the counter, instead of all of
 * it. Another flag gives LC_ERR_INVAL.
 */
[[nodiscard]] lc_result lc_event_fd_create(uint32_t initial, int32_t flags);

/*
 * Add amount to the counter of the event fd fd. value = 0. The counter
 * holds at most UINT64_MAX - 1: a write that would take it past that
 * waits for a read to make room, or gives LC_ERR_AGAIN on a non-blocking
 * fd, and an amount of UINT64_MAX gives LC_ERR_INVAL. A handler that
 * interrupts the wait, unless lc_signal_action installed it with
 * LC_SIGNAL_RESTART, ends it with LC_ERR_INTR.
 */
[[nodiscard]] lc_result lc_event_fd_write(int32_t fd, uint64_t amount);

/*
 * Read the counter of the event fd fd into *count, and set the counter to
 * 0. value = 0. With LC_EVENT_FD_SEMAPHORE it takes 1 from the counter
 * instead, and sets *count to 1. While the counter is 0 the read waits,
 * or on a non-blocking fd it sets *count to 0, so *count is 0 only then.
 * count may be NULL, to empty the counter only. A handler that interrupts
 * the wait, unless lc_signal_action installed it with LC_SIGNAL_RESTART,
 * ends it with LC_ERR_INTR, and the caller decides whether to wait again.
 */
[[nodiscard]] lc_result lc_event_fd_read(int32_t fd, uint64_t *count);

/* --- Waits until descriptors are ready: ppoll --- */

/* What an lc_pollfd waits for, in events, and what is so on its fd, in
 * revents: the kernel's POLL* flags. LC_POLLERR, LC_POLLHUP and
 * LC_POLLNVAL come in revents whether events asks for them or not. */
#define LC_POLLIN     0x0001   /* data to read, or an end of file; for a pidfd, its process has ended */
#define LC_POLLPRI    0x0002   /* urgent data, or a change that the file reports so */
#define LC_POLLOUT    0x0004   /* a write would not wait */
#define LC_POLLERR    0x0008   /* an error; for a pipe's write end, no reader is left */
#define LC_POLLHUP    0x0010   /* hung up: for a pipe's read end, no writer is left */
#define LC_POLLNVAL   0x0020   /* fd is no open descriptor */
#define LC_POLLRDHUP  0x2000   /* the peer of a stream socket has shut its writing down */

/*
 * One descriptor for lc_poll to wait on: the kernel's struct pollfd, which
 * <lightc/syscall.h> defines, with its fields fd, events and revents, so a
 * program that fills an array of them includes that header too. fd is the
 * descriptor, or below 0 for an entry to skip, events the LC_POLL* flags
 * to wait for, and revents what lc_poll found.
 */
typedef struct lc_pollfd lc_pollfd;

/*
 * Wait until one of the count descriptors of fds is ready, or until
 * CLOCK_MONOTONIC reaches deadline_ns. Each entry's revents gets what is
 * so on its fd: of the flags its events asks for, those that are so, and
 * LC_POLLERR, LC_POLLHUP or LC_POLLNVAL if they are. value = how many
 * entries have a revents other than 0, or 0 when the deadline passed with
 * none ready, which is no error. An entry whose fd is below 0 is skipped
 * and gets a revents of 0; one whose fd is not open counts as ready, with
 * LC_POLLNVAL. Look at revents only after a success.
 *
 * deadline_ns is a time of lc_time_now_ns(LC_CLOCK_MONOTONIC), as
 * <lightc/time.h> says. LC_DEADLINE_NEVER waits with no time limit, and
 * one that has passed, such as 0, looks once without waiting. Otherwise
 * each call reads the clock and waits for what is left until the
 * deadline, so a caller that waits again to the same deadline, after
 * LC_ERR_INTR, never waits past it: the wait ends at the deadline or a
 * little after it, as the kernel's timers do, never before.
 *
 * A signal handler that interrupts the wait ends it with LC_ERR_INTR at
 * once, also one that lc_signal_action installed with LC_SIGNAL_RESTART,
 * as the kernel never restarts a poll; the caller decides whether to wait
 * again. LC_ERR_INVAL for a count above the process's RLIMIT_NOFILE, and
 * LC_ERR_FAULT for fds the kernel cannot read and write. An error of the
 * clock, as a seccomp filter may give, returns as it is, with no wait.
 */
[[nodiscard]] lc_result lc_poll(lc_pollfd *fds, uint32_t count, int64_t deadline_ns);

/*
 * Wait until the descriptor fd is ready for what events asks, such as
 * LC_POLLIN to read, or until CLOCK_MONOTONIC reaches deadline_ns, as
 * lc_poll does for one descriptor. value = what is so on fd, its revents:
 * of the flags events asks for, those that are so, and LC_POLLERR or
 * LC_POLLHUP if they are, which come whether asked for or not. So a pidfd
 * gives LC_POLLIN once its process has ended, reaped or not, the read end
 * of a pipe whose writers have all closed LC_POLLHUP, and its write end,
 * once no reader is left, LC_POLLERR.
 *
 * LC_ERR_TIMEDOUT when the deadline comes first, never before it, and for
 * a deadline that had already passed, which looks once without waiting.
 * LC_ERR_INTR when a signal handler interrupts the wait, at once, as for
 * lc_poll: the caller looks at what its handler set and decides whether to
 * wait again, to the same deadline. LC_ERR_BADF for an fd below 0, with no
 * system call made, and for one that is not open, which the kernel reports
 * with LC_POLLNVAL.
 */
[[nodiscard]] lc_result lc_wait_fd(int32_t fd, int16_t events, int64_t deadline_ns);

#endif /* LIGHTC_EVENT_H */
