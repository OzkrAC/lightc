#ifndef LIGHTC_ASSERT_H
#define LIGHTC_ASSERT_H

/*
 * Assertions and panics: lc_assert checks a condition that the program
 * relies on, and lc_panic stops a program that cannot go on. Each prints
 * where it is, as FILE:LINE, and what went wrong to standard error, fd 2,
 * then ends the process by SIGABRT: through the crash handler of
 * lc_on_crash (<lightc/signal.h>) when one is installed, which runs as for
 * any other crash, and then by SIGABRT's default action, so a parent's
 * wait sees WIFSIGNALED with SIGABRT, a shell gives status 134, and a core
 * is dumped where cores are on.
 *
 * lc_assert is checked in every build. lightc has no NDEBUG, and its build
 * modes are the library's, not the program's: a check that release
 * dropped would let a program run on past a condition it relies on, and
 * one whose condition has a side effect would behave another way there.
 * When the condition holds it costs its test and one branch, which the
 * compiler lays out as the one taken: the call is out of line, in a
 * function marked cold, and it evaluates the condition once. A program
 * that wants a check only in its own debug builds wraps lc_assert in a
 * macro of its own.
 */

/*
 * Print "FILE:LINE: MESSAGE" and a newline to fd 2, and end the process by
 * SIGABRT. A NULL file prints as "?", a NULL message as "panic". The line
 * goes out in one write when it fits in 512 bytes, so that lines of two
 * threads do not mix, and in pieces when it does not.
 *
 * Unless a crash handler of lc_on_crash already runs in the process, it
 * unblocks SIGABRT in the calling thread and sends it there with tgkill,
 * so a handler of SIGABRT runs first: the crash handler, once, or one of
 * the program's own. When that returns, or SIGABRT is ignored, it gives
 * SIGABRT its default action, unblocks it and sends it again, as the crash
 * handler's trampoline does once the handler returns; inside the crash
 * handler, as when the handler fails an lc_assert, it does that at once,
 * and the handler does not run again. Where the process lives on even
 * then, as the init of a pid namespace does, it ends it with exit_group
 * and status 134.
 *
 * It makes system calls only, takes no lock and allocates nothing, so a
 * signal handler and the child of a raw clone may call it.
 */
void lc_panic_at(const char *file, int line, const char *message) __attribute__((noreturn, cold));

/* Print the file and line of the call and message, a string, to fd 2,
 * and end the process by SIGABRT, as lc_panic_at does. */
#define lc_panic(message) lc_panic_at(__FILE__, __LINE__, (message))

/* Check that the condition holds, which is evaluated once: when it does
 * not, print "FILE:LINE: assertion failed: CONDITION", the condition as
 * the program wrote it, and end the process by SIGABRT, as lc_panic_at
 * does. It is an expression of type void, and takes a condition with
 * commas in it, such as a compound literal's. */
#define lc_assert(...)                                                          \
    (__builtin_expect(!!(__VA_ARGS__), 1)                                       \
         ? (void)0                                                              \
         : lc_panic_at(__FILE__, __LINE__, "assertion failed: " #__VA_ARGS__))

#endif /* LIGHTC_ASSERT_H */
