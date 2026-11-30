/*
 * Event counters: eventfd2, with the reads and writes of its counter. And
 * waits until descriptors are ready: ppoll, to a monotonic deadline.
 */
#include <lightc/event.h>
#include <lightc/syscall.h>
#include <lightc/time.h>

/* The kernel's flags for the flags of lc_event_fd_create: EFD_CLOEXEC
 * unless LC_EVENT_FD_INHERIT is there, which goes no further. */
static int32_t kernel_event_fd_flags(int32_t flags) {
    if (flags & LC_EVENT_FD_INHERIT) return flags & ~LC_EVENT_FD_INHERIT;
    return flags | EFD_CLOEXEC;
}

lc_result lc_event_fd_create(uint32_t initial, int32_t flags) {
    return lc_result_from_sysret(lc_kernel_create_event_fd(initial, kernel_event_fd_flags(flags)));
}

/* An eventfd reads and writes 8 bytes or none, so another count, from an
 * fd that is no eventfd, is LC_ERR_IO. */
lc_result lc_event_fd_write(int32_t fd, uint64_t amount) {
    lc_sysret n = lc_kernel_write_bytes(fd, &amount, sizeof amount);
    if (n < 0) return lc_result_from_sysret(n);
    if (n != (lc_sysret)sizeof amount) return lc_err(LC_ERR_IO);
    return lc_ok(0);
}

lc_result lc_event_fd_read(int32_t fd, uint64_t *count) {
    uint64_t value = 0;
    lc_sysret n = lc_kernel_read_bytes(fd, &value, sizeof value);
    if (n == -LC_ERR_AGAIN) value = 0;   /* non-blocking, and the counter is 0 */
    else if (n < 0) return lc_result_from_sysret(n);
    else if (n != (lc_sysret)sizeof value) return lc_err(LC_ERR_IO);
    if (count != NULL) *count = value;
    return lc_ok(0);
}

/* --- Waits until descriptors are ready --- */

/* The flags are the kernel's, and pass to ppoll as they are. */
_Static_assert(LC_POLLIN == POLLIN, "LC_POLLIN is POLLIN");
_Static_assert(LC_POLLPRI == POLLPRI, "LC_POLLPRI is POLLPRI");
_Static_assert(LC_POLLOUT == POLLOUT, "LC_POLLOUT is POLLOUT");
_Static_assert(LC_POLLERR == POLLERR, "LC_POLLERR is POLLERR");
_Static_assert(LC_POLLHUP == POLLHUP, "LC_POLLHUP is POLLHUP");
_Static_assert(LC_POLLNVAL == POLLNVAL, "LC_POLLNVAL is POLLNVAL");
_Static_assert(LC_POLLRDHUP == POLLRDHUP, "LC_POLLRDHUP is POLLRDHUP");

#define NS_PER_SECOND 1000000000LL

/*
 * ppoll's timeout for a wait until deadline_ns: *timeout is NULL for
 * LC_DEADLINE_NEVER, which waits with no limit, and else points to *left,
 * the time from now until the deadline, or 0 once it has passed. A
 * deadline of 0 or less has passed whatever the clock says, as the
 * monotonic clock is never below 0, in a time namespace too, so that one
 * reads no clock. Returns 0, or the clock's -errno.
 *
 * deadline_ns > now >= 0, so deadline_ns - now cannot overflow; the
 * kernel adds the timeout to its own reading of the clock, which is no
 * earlier than this one, so its wait ends no earlier than deadline_ns.
 */
static lc_sysret timeout_until(int64_t deadline_ns, lc_timespec *left, lc_timespec **timeout) {
    *timeout = NULL;
    if (deadline_ns == LC_DEADLINE_NEVER) return 0;
    int64_t rest = 0;
    if (deadline_ns > 0) {
        lc_timespec now;
        lc_sysret ret = lc_kernel_get_clock(LC_CLOCK_MONOTONIC, &now);
        if (ret < 0) return ret;
        int64_t now_ns = now.seconds * NS_PER_SECOND + now.nanoseconds;
        if (deadline_ns > now_ns) rest = deadline_ns - now_ns;
    }
    left->seconds = rest / NS_PER_SECOND;
    left->nanoseconds = rest % NS_PER_SECOND;
    *timeout = left;
    return 0;
}

/* One ppoll, with the caller's signal mask left as it is. An EINTR is
 * LC_ERR_INTR, never retried, so the caller sees its handler's flags. */
lc_result lc_poll(lc_pollfd *fds, uint32_t count, int64_t deadline_ns) {
    lc_timespec left, *timeout;
    lc_sysret ret = timeout_until(deadline_ns, &left, &timeout);
    if (ret < 0) return lc_result_from_sysret(ret);
    return lc_result_from_sysret(lc_kernel_ppoll(fds, count, timeout, NULL, 0));
}

lc_result lc_wait_fd(int32_t fd, int16_t events, int64_t deadline_ns) {
    if (fd < 0) return lc_err(LC_ERR_BADF);   /* ppoll would skip it, and wait for nothing */
    lc_pollfd one = { .fd = fd, .events = events, .revents = 0 };
    lc_result r = lc_poll(&one, 1, deadline_ns);
    if (lc_is_err(r)) return r;
    if (r.value == 0) return lc_err(LC_ERR_TIMEDOUT);
    if (one.revents & LC_POLLNVAL) return lc_err(LC_ERR_BADF);
    return lc_ok((uint16_t)one.revents);
}
