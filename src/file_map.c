/*
 * file_map.c: a whole file mapped into memory, read-only, as a model
 * loader maps its weights. <lightc/io.h>'s section Mapped Files gives the
 * contract.
 *
 * No state and no allocation: lc_file_map uses only the caller's stack and
 * writes only *map, so a signal handler, and the child of a raw clone, can
 * call it, and lc_file_unmap.
 */

#include <lightc/io.h>
#include <lightc/syscall.h>
#include "kernel.h"          /* MAP_POPULATE */

#define FILE_MAP_FLAGS (LC_FILE_MAP_WILLNEED | LC_FILE_MAP_POPULATE)

/* statx gives a size of at most 2^63 - 1, the kernel's loff_t, which a
 * size_t holds on both arches: no size is cut. */
_Static_assert(sizeof(size_t) == sizeof(uint64_t), "size_t must hold any file size");

/* The open's flags. O_NONBLOCK, so that the open of a FIFO returns at once
 * rather than wait for a writer, and the statx then refuses it; O_NOCTTY,
 * so that a terminal's does not become the caller's. Neither changes the
 * open of a regular file, nor its map. */
#define FILE_MAP_OPEN (O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY)

/*
 * The fd's file as a size to map: 0 with *size set, for a regular file,
 * or the error that refuses it. The type and the size are the fd's, from
 * one statx of it, so they are those of the file the open found, whatever
 * is renamed to its path meanwhile.
 */
static int32_t regular_size(int32_t fd, size_t *size) {
    lc_file_info info;
    lc_result r = lc_file_stat_fd(fd, &info);
    if (lc_is_err(r)) return r.error;
    if ((info.mask & (LC_STATX_TYPE | LC_STATX_SIZE)) != (LC_STATX_TYPE | LC_STATX_SIZE))
        return LC_ERR_NODATA;
    if (info.type == LC_DT_DIR) return LC_ERR_ISDIR;
    if (info.type != LC_DT_REG) return LC_ERR_NODEV;   /* mmap's errno for what it cannot map */
    *size = (size_t)info.size;
    return 0;
}

lc_result lc_file_map(const char *path, int32_t flags, lc_file_mapping *map) {
    if (map == NULL) return lc_err(LC_ERR_INVAL);
    *map = (lc_file_mapping){ .data = NULL, .size = 0 };
    if (path == NULL || (flags & ~FILE_MAP_FLAGS) != 0) return lc_err(LC_ERR_INVAL);

    lc_sysret fd_ret = lc_kernel_open_file(path, FILE_MAP_OPEN, 0);
    if (fd_ret < 0) return lc_err((int32_t)(-fd_ret));
    int32_t fd = (int32_t)fd_ret;

    size_t size = 0;
    int32_t error = regular_size(fd, &size);
    if (error != 0 || size == 0) {
        /* A zero-length file is an empty map: mmap of 0 bytes is EINVAL. */
        lc_kernel_close_file(fd);
        return error != 0 ? lc_err(error) : lc_ok(0);
    }

    /* The raw call, not lc_kernel_map_memory, which turns every error into
     * MAP_FAILED: the caller gets mmap's errno, such as ENOMEM for a file
     * larger than the address space left. The map holds the file, so the
     * fd can go once it is made, made or not. */
    int32_t map_flags = MAP_PRIVATE | ((flags & LC_FILE_MAP_POPULATE) ? MAP_POPULATE : 0);
    lc_sysret addr = lc_syscall6(SYS_mmap, 0, (int64_t)size, PROT_READ, map_flags, fd, 0);
    lc_kernel_close_file(fd);   /* the error of closing a read-only fd tells nothing */
    if (addr < 0) return lc_err((int32_t)(-addr));   /* no user address is negative */

    /* Advice: its error, as EPERM from a seccomp filter, leaves the map
     * whole, so it is not the call's. */
    if (flags & LC_FILE_MAP_WILLNEED)
        (void)lc_kernel_advise_memory((void *)(uintptr_t)addr, size, MADV_WILLNEED);

    map->data = (const uint8_t *)(uintptr_t)addr;
    map->size = size;
    return lc_ok((int64_t)size);
}

void lc_file_unmap(lc_file_mapping *map) {
    /* munmap of the whole of a map has nothing to split, so nothing to fail
     * on; the map is left empty whatever it gives, so a second unmap makes
     * no call. */
    if (map->data != NULL && map->size != 0)
        (void)lc_kernel_unmap_memory((void *)(uintptr_t)map->data, map->size);
    map->data = NULL;
    map->size = 0;
}
