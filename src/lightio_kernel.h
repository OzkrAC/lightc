/*
 * lightio_kernel.h — lightio's own copies of the kernel values it uses that
 * lightc's public headers do not give: the io_uring opcodes it submits
 * through lc_async_submit_raw, which takes a raw opcode, the accept4 flag
 * of its accepts, and the timespec its timeouts read. They belong to
 * lightio, not to lightc: src/lightio.c includes lightc's public headers
 * and this file, and no other of src/. tests/abi_check.c checks each value,
 * and the timespec's layout, against the UAPI headers.
 *
 * The names have lightio's prefix, so that they clash neither with the
 * UAPI's nor with lightc's own, src/kernel.h's.
 */

#ifndef LIGHTIO_SRC_LIGHTIO_KERNEL_H
#define LIGHTIO_SRC_LIGHTIO_KERNEL_H

#include <stdint.h>

/* The io_uring opcodes of <linux/io_uring.h> that lightio submits: a
 * timeout (Linux 5.4), an accept (5.5) and a cancel of a request in flight,
 * found by its user_data (5.5). */
#define LIO_IORING_OP_TIMEOUT       11
#define LIO_IORING_OP_ACCEPT        13
#define LIO_IORING_OP_ASYNC_CANCEL  14

/* accept4's flag that makes the accepted socket close-on-exec, which an
 * IORING_OP_ACCEPT takes in its op flags. The kernel's include/linux/net.h,
 * which is not UAPI, defines SOCK_CLOEXEC as O_CLOEXEC. */
#define LIO_SOCK_CLOEXEC            02000000

/* struct __kernel_timespec of <linux/time_types.h>, which an
 * IORING_OP_TIMEOUT reads at its addr: 64-bit seconds and nanoseconds on
 * both arches. */
typedef struct {
    int64_t tv_sec;
    int64_t tv_nsec;
} lio_timespec;

#endif /* LIGHTIO_SRC_LIGHTIO_KERNEL_H */
