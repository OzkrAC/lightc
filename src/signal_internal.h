/*
 * signal_internal.h — what src/signal.c gives the library's other sources
 * and its tests, and no program may use: the re-raise that ends the
 * process by a signal's default action.
 *
 * No lightc header declares it, so it is no public function, and
 * api/index.md has no row for it; liblightc.a defines it. A test reaches it
 * by including "../src/signal_internal.h".
 */

#ifndef LIGHTC_SRC_SIGNAL_INTERNAL_H
#define LIGHTC_SRC_SIGNAL_INTERNAL_H

#include <stdbool.h>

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

#endif /* LIGHTC_SRC_SIGNAL_INTERNAL_H */
