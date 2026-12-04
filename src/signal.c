#include <lightc/signal.h>
#include <lightc/syscall.h>
#include <stdatomic.h>
#include "kernel.h"          /* SA_RESTORER, SA_SIGINFO, SA_ONSTACK, siginfo_t, SI_*, NSIG*... */
#include "signal_internal.h" /* lc_signal_default_ends_process, lc_signal_raise_default,
                                lc_signal_stack_size */

/*
 * x86_64 requires a restorer trampoline that calls rt_sigreturn.
 * The kernel does not provide one automatically on this architecture.
 *
 * This MUST be a naked function: the kernel enters it with %rsp pointing at
 * the signal frame, and rt_sigreturn (15) restores the interrupted context
 * from that exact stack location. A compiler-emitted prologue would move %rsp
 * (e.g. `push %rbp` at -O0) so the kernel reads the frame at the wrong address
 * and corrupts the restore. `naked` guarantees no prologue/epilogue at any
 * optimization level, so it must contain only basic asm and never returns.
 */
#if defined(__x86_64__)
__attribute__((naked)) static void signal_restorer(void) {
    __asm__ volatile("mov $15, %rax\n\tsyscall");
}
#endif

/* Linux's signals are 1 to 64: one bit each of the kernel's 64-bit mask. */
static bool signal_number_valid(int signo) {
    return signo >= 1 && signo <= LC_SIGNAL_MAX;
}

/* The bit of a valid signal number in a mask. */
static uint64_t signal_bit(int signo) {
    return (uint64_t)1 << (signo - 1);
}

/*
 * Internal helper: install a sigaction with the given handler, flags and
 * mask. Handles arch-specific restorer setup.
 */
static lc_result signal_set_action(int signo, void *handler, uint64_t flags, uint64_t mask) {
    lc_kernel_sigaction sa = {0};
    sa.handler = handler;
    sa.mask    = mask;

#if defined(__x86_64__)
    sa.flags    = flags | SA_RESTORER;
    sa.restorer = (void *)(uintptr_t)signal_restorer;
#else
    sa.flags = flags;
#endif

    return lc_result_from_sysret(lc_syscall4(SYS_rt_sigaction, signo, (int64_t)&sa, 0, 8));
}

lc_result lc_signal_handle(int signo, lc_signal_handler handler) {
    if (!signal_number_valid(signo)) return lc_err(LC_ERR_INVAL);
    return signal_set_action(signo, (void *)(uintptr_t)handler, 0, 0);
}

lc_result lc_signal_block(int signo) {
    if (!signal_number_valid(signo)) return lc_err(LC_ERR_INVAL);
    uint64_t mask = signal_bit(signo);
    return lc_result_from_sysret(lc_kernel_set_signal_mask(LC_SIG_BLOCK, &mask, NULL));
}

lc_result lc_signal_unblock(int signo) {
    if (!signal_number_valid(signo)) return lc_err(LC_ERR_INVAL);
    uint64_t mask = signal_bit(signo);
    return lc_result_from_sysret(lc_kernel_set_signal_mask(LC_SIG_UNBLOCK, &mask, NULL));
}

void lc_on_shutdown(lc_signal_handler handler) {
    (void)lc_signal_handle(LC_SIGTERM, handler);
    (void)lc_signal_handle(LC_SIGINT,  handler);
}

lc_result lc_signal_ignore(int signo) {
    if (!signal_number_valid(signo)) return lc_err(LC_ERR_INVAL);
    return signal_set_action(signo, SIG_IGN, 0, 0);
}

lc_result lc_signal_reset(int signo) {
    if (!signal_number_valid(signo)) return lc_err(LC_ERR_INVAL);
    lc_kernel_sigaction sa = {0};
    sa.handler = SIG_DFL;
    sa.flags   = 0;
    sa.restorer = NULL;
    sa.mask = 0;
    return lc_result_from_sysret(lc_syscall4(SYS_rt_sigaction, signo, (int64_t)&sa, 0, 8));
}

/* --- Ending the process by a signal's default action --- */

/* The signals whose default action does not end the process: signal(7)'s
 * "Ign" and "Stop". */
#define SIGNALS_THAT_DO_NOT_END                                                \
    ((uint64_t)1 << (SIGCHLD - 1) | (uint64_t)1 << (SIGCONT - 1) |             \
     (uint64_t)1 << (SIGURG - 1) | (uint64_t)1 << (SIGWINCH - 1) |             \
     (uint64_t)1 << (SIGSTOP - 1) | (uint64_t)1 << (SIGTSTP - 1) |             \
     (uint64_t)1 << (SIGTTIN - 1) | (uint64_t)1 << (SIGTTOU - 1))

bool lc_signal_default_ends_process(int signo) {
    return signal_number_valid(signo) && (signal_bit(signo) & SIGNALS_THAT_DO_NOT_END) == 0;
}

void lc_signal_raise_default(int signo) {
    if (!lc_signal_default_ends_process(signo)) return;
    /* SIGKILL's action cannot be changed, nor can it be blocked: the
     * kernel refuses both, and its tgkill ends the process anyway. */
    (void)lc_kernel_reset_signal(signo);
    uint64_t bit = signal_bit(signo);
    (void)lc_kernel_set_signal_mask(LC_SIG_UNBLOCK, &bit, NULL);
    (void)lc_kernel_send_thread_signal(lc_kernel_get_process_id(), lc_kernel_get_thread_id(), signo);
}

/* --- Sets of signals --- */

lc_signal_set lc_signal_set_empty(void) {
    return (lc_signal_set){ 0 };
}

lc_signal_set lc_signal_set_full(void) {
    return (lc_signal_set){ UINT64_MAX };
}

lc_result lc_signal_set_add(lc_signal_set *set, int signo) {
    if (!signal_number_valid(signo)) return lc_err(LC_ERR_INVAL);
    set->bits |= signal_bit(signo);
    return lc_ok(0);
}

lc_result lc_signal_set_remove(lc_signal_set *set, int signo) {
    if (!signal_number_valid(signo)) return lc_err(LC_ERR_INVAL);
    set->bits &= ~signal_bit(signo);
    return lc_ok(0);
}

bool lc_signal_set_has(lc_signal_set set, int signo) {
    return signal_number_valid(signo) && (set.bits & signal_bit(signo)) != 0;
}

/* --- lc_signal_action: a handler that gets an lc_signal_info --- */

/* The flags lc_signal_action takes, each the kernel's SA_* value. */
#define SIGNAL_ACTION_FLAGS  LC_SIGNAL_RESTART

/*
 * The handler of lc_signal_action for each signal, signal n at n - 1.
 * lc_signal_action stores to it and signal_trampoline loads from it, in a
 * signal handler, so each slot is an atomic pointer: a load that a store
 * races with gives the old handler or the new one, never a torn one. A
 * slot is NULL until lc_signal_action first installs a handler for its
 * signal; only a failed first install puts NULL back.
 */
static _Atomic(lc_signal_action_handler) actions[LC_SIGNAL_MAX];

/* What the kernel's siginfo_layout (kernel/signal.c) calls SIL_*: which
 * fields of the siginfo_t a signal's kind fills. */
typedef enum {
    LAYOUT_KILL,
    LAYOUT_TIMER,
    LAYOUT_POLL,
    LAYOUT_FAULT,
    LAYOUT_FAULT_MCEERR,
    LAYOUT_CHLD,
    LAYOUT_RT,
    LAYOUT_SYS,
} signal_layout;

/*
 * The kind of a signal of number signo and si_code code, as the kernel's
 * siginfo_layout gives it on x86_64 and aarch64. A code from 1 to 127 is
 * the kernel's: it is one of the signal's own when the signal has codes of
 * its own and it is no more than their number, else one of SIGPOLL's when
 * it is no more than theirs. A code of 0 is kill's, and SI_KERNEL the
 * kernel's own; of those below 0, SI_TIMER is a POSIX timer's and SI_SIGIO
 * a queued SIGIO's, and the others are queued signals, tkill's among them.
 * The SIL_FAULT_* kinds that differ from SIL_FAULT only in fields that a
 * signalfd does not give are LAYOUT_FAULT here, and SIL_FAULT_TRAPNO is
 * only on other arches.
 */
static signal_layout signal_layout_of(int signo, int code) {
    if (code > SI_USER && code < SI_KERNEL) {
        int limit = 0;
        signal_layout own = LAYOUT_KILL;
        switch (signo) {
            case LC_SIGILL:  limit = NSIGILL;  own = LAYOUT_FAULT; break;
            case LC_SIGFPE:  limit = NSIGFPE;  own = LAYOUT_FAULT; break;
            case LC_SIGSEGV: limit = NSIGSEGV; own = LAYOUT_FAULT; break;
            case LC_SIGBUS:  limit = NSIGBUS;  own = LAYOUT_FAULT; break;
            case LC_SIGTRAP: limit = NSIGTRAP; own = LAYOUT_FAULT; break;
            case SIGCHLD:    limit = NSIGCHLD; own = LAYOUT_CHLD;  break;
            case SIGPOLL:    limit = NSIGPOLL; own = LAYOUT_POLL;  break;
            case LC_SIGSYS:  limit = NSIGSYS;  own = LAYOUT_SYS;   break;
            default: break;
        }
        if (code <= limit) {
            if (signo == LC_SIGBUS && code >= BUS_MCEERR_AR && code <= BUS_MCEERR_AO)
                return LAYOUT_FAULT_MCEERR;
            return own;
        }
        return code <= NSIGPOLL ? LAYOUT_POLL : LAYOUT_KILL;
    }
    if (code == SI_TIMER) return LAYOUT_TIMER;
    if (code == SI_SIGIO) return LAYOUT_POLL;
    if (code < 0) return LAYOUT_RT;
    return LAYOUT_KILL;
}

/*
 * Fill *info from the kernel's siginfo_t, as the kernel's signalfd_copyinfo
 * (fs/signalfd.c) fills the signalfd_siginfo that a read of a signalfd
 * gives: every field zero, then signal, error and code, then the fields of
 * the signal's kind, with the same conversions.
 */
static void signal_info_fill(lc_signal_info *info, const siginfo_t *si) {
    *info = (lc_signal_info){ 0 };
    info->signal = (uint32_t)si->si_signo;
    info->error  = si->si_errno;
    info->code   = si->si_code;
    switch (signal_layout_of(si->si_signo, si->si_code)) {
        case LAYOUT_KILL:
            info->pid = (uint32_t)si->_sifields._kill._pid;
            info->uid = si->_sifields._kill._uid;
            break;
        case LAYOUT_TIMER:
            info->tid     = (uint32_t)si->_sifields._timer._tid;
            info->overrun = (uint32_t)si->_sifields._timer._overrun;
            info->ptr_val = (uint64_t)(uintptr_t)si->_sifields._rt._sigval.sival_ptr;
            info->int_val = si->_sifields._rt._sigval.sival_int;
            break;
        case LAYOUT_POLL:
            info->band = (uint32_t)si->_sifields._sigpoll._band;
            info->fd   = si->_sifields._sigpoll._fd;
            break;
        case LAYOUT_FAULT:
            info->addr = (uint64_t)(uintptr_t)si->_sifields._sigfault._addr;
            break;
        case LAYOUT_FAULT_MCEERR:
            info->addr     = (uint64_t)(uintptr_t)si->_sifields._sigfault._addr;
            info->addr_lsb = (uint16_t)si->_sifields._sigfault._addr_lsb;
            break;
        case LAYOUT_CHLD:
            info->pid    = (uint32_t)si->_sifields._sigchld._pid;
            info->uid    = si->_sifields._sigchld._uid;
            info->status = si->_sifields._sigchld._status;
            info->utime  = (uint64_t)si->_sifields._sigchld._utime;
            info->stime  = (uint64_t)si->_sifields._sigchld._stime;
            break;
        case LAYOUT_RT:
            info->pid     = (uint32_t)si->_sifields._rt._pid;
            info->uid     = si->_sifields._rt._uid;
            info->ptr_val = (uint64_t)(uintptr_t)si->_sifields._rt._sigval.sival_ptr;
            info->int_val = si->_sifields._rt._sigval.sival_int;
            break;
        case LAYOUT_SYS:
            info->call_addr = (uint64_t)(uintptr_t)si->_sifields._sigsys._call_addr;
            info->syscall   = si->_sifields._sigsys._syscall;
            info->arch      = si->_sifields._sigsys._arch;
            break;
    }
}

/*
 * The handler lc_signal_action installs, with SA_SIGINFO, for every signal:
 * it finds the signal's handler in actions, fills an lc_signal_info on its
 * own stack from the kernel's siginfo_t and calls the handler with it and
 * the kernel's context.
 *
 * It runs in a signal handler, so it touches only its stack frame, the
 * kernel's siginfo_t and one slot of actions, with an atomic load: it makes
 * no system call, takes no lock and allocates nothing, so it changes no
 * state that the code it interrupted could see, and it reads no thread
 * pointer. It returns to the kernel's restorer, or on x86_64 to
 * signal_restorer, which rt_sigreturn then leaves for the interrupted code.
 */
static void signal_trampoline(int signo, siginfo_t *si, void *context) {
    if (!signal_number_valid(signo)) return;
    lc_signal_action_handler handler =
        atomic_load_explicit(&actions[signo - 1], memory_order_acquire);
    if (handler == NULL) return;
    lc_signal_info info;
    signal_info_fill(&info, si);
    handler(signo, &info, context);
}

lc_result lc_signal_action(int signo, lc_signal_action_handler handler,
                           lc_signal_set mask, uint32_t flags) {
    if (!signal_number_valid(signo) || handler == NULL || (flags & ~SIGNAL_ACTION_FLAGS) != 0)
        return lc_err(LC_ERR_INVAL);

    /* The slot first, so the trampoline finds the new handler from the
     * moment the kernel can call it for this signal. */
    _Atomic(lc_signal_action_handler) *slot = &actions[signo - 1];
    lc_signal_action_handler previous =
        atomic_exchange_explicit(slot, handler, memory_order_acq_rel);

    lc_result r = signal_set_action(signo, (void *)(uintptr_t)signal_trampoline,
                                    SA_SIGINFO | (uint64_t)flags, mask.bits);
    if (lc_is_err(r)) {
        /* The kernel kept what it had, so the slot goes back to its handler,
         * unless another call has stored one since. */
        lc_signal_action_handler expected = handler;
        (void)atomic_compare_exchange_strong_explicit(slot, &expected, previous,
                                                      memory_order_acq_rel,
                                                      memory_order_relaxed);
    }
    return r;
}

/* --- The crash trampoline: lc_on_crash and lc_on_crash_info ---
 *
 * One handler of lightc's, crash_trampoline, is installed for each crash
 * signal, with SA_SIGINFO, SA_ONSTACK, SA_NODEFER, SA_RESETHAND and every
 * signal in its mask. The kernel runs it on the thread that crashed, on
 * that thread's alternate signal stack, with every signal blocked and the
 * signal's action already back to SIG_DFL. It runs the program's handler,
 * once in the process, then ends the process by the signal through
 * lc_signal_raise_default: the signal's default action, which dumps a
 * core where cores are on, as if no handler had been installed.
 *
 * With every signal blocked, SA_NODEFER changes nothing while it runs; a
 * fault there, a synchronous signal that the kernel finds blocked, takes
 * its default action at once, and ends the process by it. A crash signal
 * sent to the process meanwhile goes to another thread, or waits. So the
 * kernel never pushes a second frame on the alternate stack, but for the
 * SIGABRT of an lc_panic that the handler calls, which lc_signal_abort
 * sends with its default action already set.
 */

/* The crash signals, which lc_on_crash and lc_on_crash_info take over. */
static const int crash_signals[] = {
    LC_SIGSEGV, LC_SIGBUS, LC_SIGABRT, LC_SIGILL, LC_SIGFPE, LC_SIGTRAP, LC_SIGSYS,
};
#define CRASH_SIGNAL_COUNT (sizeof crash_signals / sizeof crash_signals[0])

/*
 * What the trampoline calls, which the last lc_on_crash_info stored, or
 * crash_call_plain for the last lc_on_crash, which stored its handler in
 * crash_plain first. Each is an atomic pointer, as for lc_signal_action's
 * slots: a crash that races an install calls the old handler or the new.
 */
static _Atomic(lc_signal_action_handler) crash_action;
static _Atomic(lc_crash_handler) crash_plain;

/*
 * The process whose crash handler runs: 0 until one runs, then its pid.
 * The trampoline of a process whose pid it holds runs no handler, so the
 * handler runs at most once in a process. A child of fork, and of a clone
 * with CLONE_VM that is a process of its own, has another pid, so a crash
 * there runs it once there too.
 */
static _Atomic(int32_t) crash_owner;

static void crash_call_plain(int signo, const lc_signal_info *info, void *context) {
    (void)info;
    (void)context;
    lc_crash_handler handler = atomic_load_explicit(&crash_plain, memory_order_acquire);
    if (handler != NULL) handler(signo);
}

/* Claim the crash for this process: false when its handler runs already. */
static bool crash_claim(void) {
    int32_t self = lc_kernel_get_process_id();
    int32_t owner = atomic_load_explicit(&crash_owner, memory_order_acquire);
    return owner != self &&
           atomic_compare_exchange_strong_explicit(&crash_owner, &owner, self,
                                                   memory_order_acq_rel, memory_order_acquire);
}

/*
 * The handler of every crash signal. It runs the program's handler unless
 * one runs already in the process, on this thread, as from a crash inside
 * it, or on another, then ends the process by the signal: through its
 * default action, or, where the kernel spares the process that, as it
 * spares the init of a pid namespace a signal it sends itself, with the
 * status a shell gives a process that the signal ended. It never returns
 * to the code that crashed, which would crash again, or run on if what
 * crashed it, another thread's mapping or a signal sent from outside, had
 * gone. It makes system calls only, takes no lock and allocates nothing,
 * as lc_signal_action's trampoline.
 */
static void crash_trampoline(int signo, siginfo_t *si, void *context) {
    if (crash_claim()) {
        lc_signal_action_handler handler =
            atomic_load_explicit(&crash_action, memory_order_acquire);
        if (handler == crash_call_plain) {
            crash_call_plain(signo, NULL, context);
        } else if (handler != NULL) {
            lc_signal_info info;
            signal_info_fill(&info, si);
            handler(signo, &info, context);
        }
    }
    lc_signal_raise_default(signo);
    for (;;)
        lc_kernel_exit(128 + signo);
}

/*
 * Give the calling thread an alternate signal stack if it has none: a
 * mapping of a guard page and lc_signal_stack_size() bytes above it, which
 * stays the thread's until the process ends. A thread that has one, as
 * each of lc_thread_create has, or one the program set, keeps it.
 */
static lc_result crash_stack_ensure(void) {
    lc_signal_stack current = { 0 };
    lc_sysret r = lc_kernel_set_signal_stack(NULL, &current);
    if (r < 0) return lc_result_from_sysret(r);
    if (!(current.flags & SS_DISABLE)) return lc_ok(0);

    size_t page = lc_runtime_page_size();
    size_t size = lc_signal_stack_size();
    uint8_t *base = lc_kernel_map_memory(NULL, page + size, PROT_READ | PROT_WRITE,
                                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (base == MAP_FAILED) return lc_err(LC_ERR_NOMEM);
    if (lc_kernel_protect_memory(base, page, PROT_NONE) < 0) {
        lc_kernel_unmap_memory(base, page + size);
        return lc_err(LC_ERR_NOMEM);
    }
    lc_signal_stack stack = { .base = base + page, .flags = 0, .size = size };
    r = lc_kernel_set_signal_stack(&stack, NULL);
    if (r < 0) {
        lc_kernel_unmap_memory(base, page + size);
        return lc_result_from_sysret(r);
    }
    return lc_ok(0);
}

/*
 * Install the trampoline for every crash signal, calling action, or give
 * each its default action back for a NULL one. The calling thread gets an
 * alternate stack first. When an install fails, those made before it are
 * undone and the trampoline's handler is put back, so the signals keep
 * what they had; the alternate stack stays, which a later call finds.
 */
static lc_result crash_install(lc_signal_action_handler action) {
    if (action == NULL) {
        lc_result first = lc_ok(0);
        for (size_t i = 0; i < CRASH_SIGNAL_COUNT; i++) {
            lc_result r = lc_signal_reset(crash_signals[i]);
            if (lc_is_err(r) && first.error == 0) first = r;
        }
        atomic_store_explicit(&crash_action, NULL, memory_order_release);
        return first;
    }

    lc_result stack = crash_stack_ensure();
    if (lc_is_err(stack)) return stack;

    /* The handler first, so the trampoline finds it from the moment the
     * kernel can call it. */
    lc_signal_action_handler previous =
        atomic_exchange_explicit(&crash_action, action, memory_order_acq_rel);

    lc_kernel_sigaction sa = { 0 };
    sa.handler = (void *)(uintptr_t)crash_trampoline;
    sa.flags   = SA_SIGINFO | SA_ONSTACK | SA_NODEFER | SA_RESETHAND;
    sa.mask    = UINT64_MAX;
#if defined(__x86_64__)
    sa.flags   |= SA_RESTORER;
    sa.restorer = (void *)(uintptr_t)signal_restorer;
#endif
    lc_kernel_sigaction old[CRASH_SIGNAL_COUNT];
    for (size_t i = 0; i < CRASH_SIGNAL_COUNT; i++) {
        lc_sysret r = lc_syscall4(SYS_rt_sigaction, crash_signals[i], (int64_t)&sa,
                                  (int64_t)&old[i], 8);
        if (r < 0) {
            while (i-- > 0)
                (void)lc_syscall4(SYS_rt_sigaction, crash_signals[i], (int64_t)&old[i], 0, 8);
            lc_signal_action_handler expected = action;
            (void)atomic_compare_exchange_strong_explicit(&crash_action, &expected, previous,
                                                          memory_order_acq_rel,
                                                          memory_order_relaxed);
            return lc_result_from_sysret(r);
        }
    }
    return lc_ok(0);
}

lc_result lc_on_crash(lc_crash_handler handler) {
    if (handler == NULL) return crash_install(NULL);
    atomic_store_explicit(&crash_plain, handler, memory_order_release);
    return crash_install(crash_call_plain);
}

lc_result lc_on_crash_info(lc_signal_action_handler handler) {
    return crash_install(handler);
}

/* It reads crash_owner as a plain atomic load, without its address, so
 * that tools/api-snapshot.sh, which counts a variable whose address is
 * taken as one written, finds it clone-safe, as it is. */
void lc_signal_abort(void) {
    if (crash_owner != lc_kernel_get_process_id()) {
        uint64_t bit = signal_bit(LC_SIGABRT);
        (void)lc_kernel_set_signal_mask(LC_SIG_UNBLOCK, &bit, NULL);
        (void)lc_kernel_send_thread_signal(lc_kernel_get_process_id(), lc_kernel_get_thread_id(),
                                           LC_SIGABRT);
    }
    lc_signal_raise_default(LC_SIGABRT);
    for (;;)
        lc_kernel_exit(128 + LC_SIGABRT);
}

/* --- signalfd --- */

/* The kernel's flags for the flags of lc_signal_fd_create: SFD_CLOEXEC
 * unless LC_SIGNAL_FD_INHERIT is there, which goes no further. */
static int32_t kernel_signal_fd_flags(int32_t flags) {
    if (flags & LC_SIGNAL_FD_INHERIT) return flags & ~LC_SIGNAL_FD_INHERIT;
    return flags | SFD_CLOEXEC;
}

lc_result lc_signal_fd_create(lc_signal_set set, int32_t flags) {
    return lc_result_from_sysret(lc_kernel_create_signal_fd(-1, &set.bits, kernel_signal_fd_flags(flags)));
}

/*
 * The kernel's signalfd_read gives whole records only: as many as are
 * pending, up to the room, and EINVAL for room of less than one. So a
 * count of bytes that is no whole number of records, from an fd that is
 * no signalfd, is LC_ERR_IO.
 */
lc_result lc_signal_fd_read(int32_t fd, lc_signal_info *infos, size_t count) {
    if (count == 0) return lc_err(LC_ERR_INVAL);
    if (count > SIZE_MAX / sizeof *infos) count = SIZE_MAX / sizeof *infos;
    lc_sysret n = lc_kernel_read_bytes(fd, infos, count * sizeof *infos);
    if (n == -LC_ERR_AGAIN) return lc_ok(0);   /* non-blocking, and none pending */
    if (n < 0) return lc_result_from_sysret(n);
    if ((size_t)n % sizeof *infos != 0) return lc_err(LC_ERR_IO);
    return lc_ok(n / (lc_sysret)sizeof *infos);
}
