/*
 * Event counters: eventfd2, with the reads and writes of its counter.
 */
#include <lightc/event.h>
#include <lightc/syscall.h>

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
