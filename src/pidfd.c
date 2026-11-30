/*
 * pidfd.c — <lightc/process.h>: pidfds, and waits for a child that decode
 * the siginfo waitid gives into an lc_wait_status.
 *
 * Each function makes at most one system call and keeps no state, so the
 * child of a raw clone can call it. The waits never retry: an EINTR is
 * LC_ERR_INTR, for the caller to look at its handler's flags.
 */
#include <lightc/process.h>
#include <lightc/syscall.h>

/* The flags are the kernel's, and pass to waitid as they are. */
_Static_assert(LC_PIDFD_NONBLOCK == PIDFD_NONBLOCK, "LC_PIDFD_NONBLOCK is PIDFD_NONBLOCK");
_Static_assert(LC_WAIT_NOHANG == WNOHANG, "LC_WAIT_NOHANG is WNOHANG");
_Static_assert(LC_WAIT_STOPPED == WSTOPPED, "LC_WAIT_STOPPED is WSTOPPED");
_Static_assert(LC_WAIT_CONTINUED == WCONTINUED, "LC_WAIT_CONTINUED is WCONTINUED");
_Static_assert(LC_WAIT_NOWAIT == WNOWAIT, "LC_WAIT_NOWAIT is WNOWAIT");

#define WAIT_FLAGS (LC_WAIT_NOHANG | LC_WAIT_STOPPED | LC_WAIT_CONTINUED | LC_WAIT_NOWAIT)

lc_result lc_pidfd_open(int32_t pid, uint32_t flags) {
    return lc_result_from_sysret(lc_kernel_pidfd_open(pid, flags));
}

lc_result lc_pidfd_send_signal(int32_t pidfd, int32_t signal) {
    return lc_result_from_sysret(lc_kernel_pidfd_send_signal(pidfd, signal, NULL, 0));
}

/*
 * What the siginfo of a wait says, decoded. A signal of 0 is WNOHANG's
 * answer when no child has changed state, whose other fields this does
 * not read. A stop reports the stop signal, or for a tracer what ptrace
 * stopped the child with, which can have bits above the signal's; a death
 * reports the signal alone.
 */
static lc_wait_status decode(const lc_child_info *info) {
    lc_wait_status s = { .state = LC_CHILD_RUNNING, .code = 0, .signal = 0, .core_dumped = false };
    if (info->signal == 0) return s;
    switch (info->code) {
    case CLD_EXITED:
        s.state = LC_CHILD_EXITED;
        s.code = info->status & 0xff;
        break;
    case CLD_KILLED:
    case CLD_DUMPED:
        s.state = LC_CHILD_KILLED;
        s.signal = info->status & 0x7f;
        s.core_dumped = info->code == CLD_DUMPED;
        break;
    case CLD_CONTINUED:
        s.state = LC_CHILD_CONTINUED;
        s.signal = info->status & 0x7f;
        break;
    default:        /* CLD_STOPPED, and CLD_TRAPPED, which a tracer sees */
        s.state = LC_CHILD_STOPPED;
        s.signal = info->status & 0x7f;
        break;
    }
    return s;
}

/* A wait with waitid, which always reports a child that ended. info
 * starts with signal 0, as Linux writes it for WNOHANG's answer when no
 * child has changed state: qemu-user 8.2 writes no siginfo then, and
 * qemu-user 11 only some of its fields. */
static lc_result wait_child(int32_t idtype, int32_t id, uint32_t flags, lc_wait_status *status) {
    lc_child_info info = { .signal = 0, .pid = 0 };
    lc_sysret ret = lc_kernel_waitid(idtype, id, &info, (int32_t)(flags | WEXITED), NULL);
    if (ret < 0) return lc_result_from_sysret(ret);
    if (status != NULL) *status = decode(&info);
    return lc_ok(info.signal == 0 ? 0 : info.pid);
}

lc_result lc_process_wait(int32_t pidfd, uint32_t flags, lc_wait_status *status) {
    if (flags & ~(uint32_t)WAIT_FLAGS) return lc_err(LC_ERR_INVAL);
    return wait_child(P_PIDFD, pidfd, flags, status);
}

lc_result lc_process_wait_pid(int32_t pid, uint32_t flags, lc_wait_status *status) {
    if (flags & ~(uint32_t)WAIT_FLAGS) return lc_err(LC_ERR_INVAL);
    if (pid > 0) return wait_child(P_PID, pid, flags, status);
    if (pid == -1) return wait_child(P_ALL, 0, flags, status);
    if (pid == INT32_MIN) return lc_err(LC_ERR_SRCH);   /* as wait4: no group -INT32_MIN */
    return wait_child(P_PGID, -pid, flags, status);     /* 0: the caller's own group */
}

int32_t lc_wait_status_exit_code(const lc_wait_status *status) {
    switch (status->state) {
    case LC_CHILD_EXITED:
        return status->code;
    case LC_CHILD_KILLED:
    case LC_CHILD_STOPPED:
        return 128 + status->signal;
    case LC_CHILD_RUNNING:
    case LC_CHILD_CONTINUED:
        break;
    }
    return -1;
}
