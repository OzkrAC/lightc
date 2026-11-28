#ifndef LIGHTC_EVENT_H
#define LIGHTC_EVENT_H

#include "types.h"

/*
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

#endif /* LIGHTC_EVENT_H */
