/*
 * shim.c — what the hosted lane links in place of lightc's heap and its
 * system calls (see "The hosted lane" in configure).
 *
 * lc_heap_allocate, lc_heap_allocate_zeroed, lc_heap_reallocate and
 * lc_heap_free are malloc, calloc, realloc and free, each asked for the
 * exact size, so ASan sees the bounds of every block the library
 * allocates and every use after a free, and LeakSanitizer every block it
 * leaks. They keep lightc's rules: a reallocation to 0 bytes frees the
 * block and gives NULL, and one of NULL allocates.
 *
 * lc_syscall0 to lc_syscall6 make their system call with syscall(2) and
 * give -errno on failure, as lightc's do. read, write and writev go through
 * glibc's functions of those names instead, which ASan intercepts, so it
 * checks the buffers the kernel fills or reads.
 *
 * <lightc/syscall.h> comes before glibc's headers: both define a few names,
 * as WSTOPPED, and glibc's, which are the system's, redefine them without a
 * warning. Nothing here uses them. _GNU_SOURCE, before any header, has
 * glibc declare syscall(2) under -std=c23.
 */
#define _GNU_SOURCE
#include <lightc/heap.h>
#include <lightc/syscall.h>

#include <errno.h>
#include <stdlib.h>
#include <sys/uio.h>
#include <unistd.h>

lc_result_ptr lc_heap_allocate(size_t size) {
    void *block = malloc(size);
    return block != NULL || size == 0 ? lc_ok_ptr(block) : lc_err_ptr(LC_ERR_NOMEM);
}

lc_result_ptr lc_heap_allocate_zeroed(size_t size) {
    void *block = calloc(1, size);
    return block != NULL || size == 0 ? lc_ok_ptr(block) : lc_err_ptr(LC_ERR_NOMEM);
}

lc_result_ptr lc_heap_reallocate(void *ptr, size_t new_size) {
    if (new_size == 0) {
        free(ptr);
        return lc_ok_ptr(NULL);
    }
    void *block = realloc(ptr, new_size);
    return block != NULL ? lc_ok_ptr(block) : lc_err_ptr(LC_ERR_NOMEM);
}

void lc_heap_free(void *ptr) {
    free(ptr);
}

/* A result of glibc's, -1 and errno on failure, as lightc gives it. */
static lc_sysret sysret(long result) {
    return result == -1 ? -(lc_sysret)errno : (lc_sysret)result;
}

lc_sysret lc_syscall0(int64_t nr) {
    return sysret(syscall(nr));
}

lc_sysret lc_syscall1(int64_t nr, int64_t a0) {
    return sysret(syscall(nr, a0));
}

lc_sysret lc_syscall2(int64_t nr, int64_t a0, int64_t a1) {
    return sysret(syscall(nr, a0, a1));
}

lc_sysret lc_syscall3(int64_t nr, int64_t a0, int64_t a1, int64_t a2) {
    switch (nr) {
    case SYS_read:
        return sysret(read((int)a0, (void *)(uintptr_t)a1, (size_t)a2));
    case SYS_write:
        return sysret(write((int)a0, (const void *)(uintptr_t)a1, (size_t)a2));
    case SYS_writev:
        return sysret(writev((int)a0, (const struct iovec *)(uintptr_t)a1, (int)a2));
    default:
        return sysret(syscall(nr, a0, a1, a2));
    }
}

lc_sysret lc_syscall4(int64_t nr, int64_t a0, int64_t a1, int64_t a2, int64_t a3) {
    return sysret(syscall(nr, a0, a1, a2, a3));
}

lc_sysret lc_syscall5(int64_t nr, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4) {
    return sysret(syscall(nr, a0, a1, a2, a3, a4));
}

lc_sysret lc_syscall6(int64_t nr, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5) {
    return sysret(syscall(nr, a0, a1, a2, a3, a4, a5));
}
