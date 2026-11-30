#ifndef LIGHTC_RANDOM_H
#define LIGHTC_RANDOM_H

#include "types.h"

/*
 * Random bytes from the kernel: lc_random_bytes fills a buffer from
 * getrandom(2), and lc_random_hex fills one with hex digits drawn from it.
 *
 * They are for what must not be guessed: temporary names, hash seeds, keys
 * and nonces. Every byte comes from the kernel's pool, which reseeds itself
 * and which a fork does not copy: lightc keeps no random state, so there is
 * nothing to seed, nothing a fork could hand to two processes, and nothing
 * to go stale. The pool must have been initialized once, early in boot;
 * after that a call never waits. If getrandom fails, as when a seccomp
 * filter refuses it, its error comes back: there is never a fallback to
 * /dev/urandom or a clock. A seedable generator, for tests and simulations
 * that want the same numbers again, is not here.
 */

/*
 * Fill the len bytes at buf with random bytes from the kernel's pool, as
 * getrandom with flags 0 gives them.
 *
 * It calls lc_kernel_get_random until all len bytes are written, so any
 * len comes back whole: after a call that writes fewer, as a handled
 * signal or the cap of older kernels makes a large one do, it goes on from
 * where that stopped, and after one that fails with EINTR, as a signal
 * during the wait for the pool makes it, it calls again. So a signal never
 * makes it fail or come back short. A call waits only while the pool has
 * never been initialized, early in boot.
 *
 * Returns error 0, with value 0, once every byte is written. Otherwise
 * .error is getrandom's errno, value 0, and none of buf is to be used:
 *
 *   LC_ERR_NOSYS  a seccomp filter answers getrandom with ENOSYS, as it
 *                 does a call it does not know; every kernel lightc runs
 *                 on has it.
 *   LC_ERR_PERM   a seccomp filter answers getrandom with EPERM.
 *   LC_ERR_FAULT  buf, NULL too, is not writable for len bytes.
 *   LC_ERR_IO     a call wrote no bytes, or more than it was asked for.
 *                 No kernel does that, but a seccomp filter that answers
 *                 with errno 0 can, and a tracer: it stops rather than
 *                 loop for ever.
 *
 * A filter's other errnos come back as they are. A len of 0 makes no system
 * call and returns error 0 at once, and buf may then be NULL.
 *
 * It makes no system call but getrandom, keeps no state, and uses no
 * memory but buf and a few words of the caller's stack, so the child of a
 * raw clone, a signal handler, and threads at the same time can call it.
 */
[[nodiscard]] lc_result lc_random_bytes(void *buf, size_t len);

/*
 * Fill the size bytes at buf with random hex digits, '0' to '9' and 'a' to
 * 'f', each of them 4 random bits from lc_random_bytes.
 *
 * It writes no NUL: a string of n digits needs n + 1 bytes, and the caller
 * ends it. lightbox's random_hex(out, n), which wrote 2n digits and a NUL,
 * is lc_random_hex(out, 2 * n) and then out[2 * n] = '\0'. size may be odd:
 * it draws (size + 1) / 2 bytes, into buf itself, then turns each into two
 * digits, high bits first, from the last byte down, dropping the low bits
 * of the last byte when size is odd.
 *
 * Returns error 0, with value 0, when every digit is written; otherwise
 * lc_random_bytes's error, with the bytes of buf not digits and not to be
 * used. A size of 0 makes no system call, and buf may then be NULL. As
 * lc_random_bytes, it keeps no state, so the child of a raw clone, a
 * signal handler, and threads at the same time can call it.
 */
[[nodiscard]] lc_result lc_random_hex(char *buf, size_t size);

#endif /* LIGHTC_RANDOM_H */
