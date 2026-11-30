/*
 * signal_internal.h — what src/signal.c gives the library's other sources
 * and its tests, and no program may use: the re-raise that ends the
 * process by a signal's default action, and the size of the alternate
 * signal stacks that the crash trampoline of lc_on_crash runs on.
 *
 * No lightc header declares it, so it is no public function, and
 * api/index.md has no row for it; liblightc.a defines it. A test reaches it
 * by including "../src/signal_internal.h".
 */

#ifndef LIGHTC_SRC_SIGNAL_INTERNAL_H
#define LIGHTC_SRC_SIGNAL_INTERNAL_H

#include <stdbool.h>
#include <lightc/memory.h>   /* lc_auxv_get, LC_AT_MINSIGSTKSZ, lc_runtime_page_size */

/*
 * Whether signal signo's default action ends the process, with or without
 * a core: false for a number outside 1 to LC_SIGNAL_MAX, and for SIGCHLD,
 * SIGCONT, SIGURG and SIGWINCH, which it ignores, and SIGSTOP, SIGTSTP,
 * SIGTTIN and SIGTTOU, which stop it. Every other signal, the real-time
 * ones too, ends it.
 */
bool lc_signal_default_ends_process(int signo);

/*
 * End the process by signal signo, as its default action does: reset its
 * action to SIG_DFL, unblock it in the calling thread, and send it to the
 * calling thread alone with tgkill, so that the kernel ends the process by
 * it on the way out of that call, with a core for the signals whose
 * default action dumps one, and a parent's wait sees WIFSIGNALED with
 * signo. For a signal whose default action does not end the process, as
 * lc_signal_default_ends_process says, it does nothing, as the kernel
 * would stop the process, or go on, instead.
 *
 * It returns when the process did not end: for such a signal, and when the
 * kernel drops the signal, as it drops one that the init of a pid
 * namespace, a process of pid 1 there, sends itself with SIG_DFL, or a
 * system call fails. The caller then ends the process itself, as
 * lc_exit_by_signal does with exit_group(128 + signo). It makes system
 * calls only, and takes no lock, so a signal handler may call it, as a
 * crash handler that ends the process by its signal will.
 */
void lc_signal_raise_default(int signo);

/*
 * End the process by SIGABRT, as lc_panic and a failed lc_assert of
 * <lightc/assert.h> do, through the handler of SIGABRT if it has one.
 *
 * Unless a crash handler of lc_on_crash already runs in the process, it
 * unblocks SIGABRT in the calling thread and sends it there with tgkill:
 * the crash trampoline then runs the program's crash handler and ends the
 * process by SIGABRT, and a handler of the program's own runs. When that
 * returns, or SIGABRT is ignored, or the crash handler runs already, as
 * when it is what failed an lc_assert, it ends the process as
 * lc_signal_raise_default(SIGABRT) does, so with a core where cores are
 * on, and where even that returns, with exit_group(128 + SIGABRT), 134. It
 * makes system calls only, and takes no lock, so a signal handler and the
 * child of a raw clone may call it.
 */
void lc_signal_abort(void) __attribute__((noreturn));

/*
 * The size of each alternate signal stack of lightc's: that of main, which
 * lc_on_crash maps, and that of each thread of lc_thread_create, in its
 * stack's mapping. Each holds the frame the kernel pushes for a signal,
 * and what the handler then puts on it.
 *
 * The frame takes at most AT_MINSIGSTKSZ bytes, which grows with the
 * register state the kernel saves: a few KiB with AVX-512, 11952 bytes
 * with AMX, more with a large SME state on aarch64. Below 8 KiB, and on a
 * kernel that gives no AT_MINSIGSTKSZ, as x86_64's before Linux 5.14 do,
 * 8 KiB is kept for it: no such kernel saves AMX's tiles, which came in
 * 5.16, and the largest frame it can make is AVX-512's. Then 32 KiB more,
 * for the handler: the trampoline's lc_signal_info and calls take a few
 * hundred bytes, and a handler that formats and writes a report, or walks
 * the stack, has room to spare. The kernel pushes no second frame on it
 * while the trampoline runs, as every signal is blocked then, a fault
 * there ends the process by its default action, and lc_panic there raises
 * SIGABRT with its default action. The total is rounded up to a whole
 * page; a guard page goes below it, so a handler that runs past its
 * bottom faults there, and the process ends by SIGSEGV.
 *
 * It makes no system call, so a raw clone's child, and a fork's, compute
 * the same as their parent.
 */
static inline size_t lc_signal_stack_size(void) {
    size_t frame = 8 * 1024;
    lc_result minimum = lc_auxv_get(LC_AT_MINSIGSTKSZ);
    if (minimum.error == 0 && (uint64_t)minimum.value > frame &&
        (uint64_t)minimum.value <= (uint64_t)1 << 30)
        frame = (size_t)minimum.value;
    size_t page = lc_runtime_page_size();
    return (frame + 32 * 1024 + page - 1) & ~(page - 1);
}

#endif /* LIGHTC_SRC_SIGNAL_INTERNAL_H */
