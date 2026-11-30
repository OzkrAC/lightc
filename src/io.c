#include <lightc/io.h>
#include <lightc/syscall.h>
#include <lightc/string.h>
#include <lightc/heap.h>
#include "kernel.h"          /* struct linux_dirent64, struct statx */

/* ========================================================================
 * Buffered Writer
 * ======================================================================== */

lc_writer lc_writer_create(int32_t fd, size_t buffer_size) {
    lc_writer w;
    w.fd       = fd;
    w.error    = 0;
    lc_result_ptr alloc = lc_heap_allocate(buffer_size);
    w.buffer   = alloc.value;
    w.capacity = w.buffer ? buffer_size : 0;
    w.used     = 0;
    return w;
}

lc_result lc_writer_destroy(lc_writer *writer) {
    lc_result r = lc_writer_flush(writer);
    lc_heap_free(writer->buffer);
    writer->buffer   = NULL;
    writer->capacity = 0;
    writer->used     = 0;
    return r;
}

/* The result of a call that got `count` bytes through before `error`
 * stopped it: unlike lc_err, it keeps the count. */
static lc_result writer_result(size_t count, int32_t error) {
    return (lc_result){ .value = (int64_t)count, .error = error };
}

/*
 * Write `count` bytes of `data` to the fd, retrying EINTR and looping over
 * short writes, and set *written to the number the fd took. Returns 0 when
 * it took them all, LC_ERR_AGAIN when the fd would block, or the error that
 * stopped the write, which becomes the writer's sticky error.
 */
static int32_t writer_write(lc_writer *writer, const uint8_t *data, size_t count, size_t *written) {
    size_t done = 0;
    int32_t error = 0;
    while (done < count) {
        lc_sysret ret = lc_kernel_write_bytes(writer->fd, data + done, count - done);
        if (ret == -LC_ERR_INTR) continue;
        if (ret == -LC_ERR_AGAIN) {
            error = LC_ERR_AGAIN;
            break;
        }
        if (ret <= 0) {
            /* A write that takes no byte would never finish: an I/O error. */
            error = ret < 0 ? (int32_t)(-ret) : LC_ERR_IO;
            writer->error = error;
            break;
        }
        done += (size_t)ret;
    }
    *written = done;
    return error;
}

lc_result lc_writer_flush(lc_writer *writer) {
    if (writer->error) return lc_err(writer->error);

    size_t written;
    int32_t error = writer_write(writer, writer->buffer, writer->used, &written);

    /* Keep the bytes the fd did not take at the front of the buffer: after
     * LC_ERR_AGAIN, the next flush writes them. */
    writer->used -= written;
    if (writer->used > 0) lc_bytes_move(writer->buffer, writer->buffer + written, writer->used);
    return writer_result(written, error);
}

lc_result lc_writer_put_byte(lc_writer *writer, uint8_t byte) {
    if (writer->error == 0 && writer->used < writer->capacity) {
        writer->buffer[writer->used++] = byte;
        return lc_ok(1);
    }
    return lc_writer_put_string(writer, (const char *)&byte, 1);
}

lc_result lc_writer_put_string(lc_writer *writer, const char *str, size_t length) {
    if (writer->error) return lc_err(writer->error);

    const uint8_t *src = (const uint8_t *)str;
    size_t accepted = 0;

    while (accepted < length) {
        size_t remaining = length - accepted;

        /* The buffer is empty and the rest would fill it (always, for an
         * unbuffered writer, whose capacity is 0): write it straight from
         * the caller's memory instead of copying it through. */
        if (writer->used == 0 && remaining >= writer->capacity) {
            size_t written;
            int32_t error = writer_write(writer, src + accepted, remaining, &written);
            return writer_result(accepted + written, error);
        }

        size_t space = writer->capacity - writer->used;
        if (space == 0) {
            lc_result flushed = lc_writer_flush(writer);
            /* Stop on a sticky error, or when the fd would block and took
             * no byte, so the buffer is still full. */
            if (writer->error || writer->used == writer->capacity)
                return writer_result(accepted, flushed.error);
            continue;
        }

        size_t chunk = remaining < space ? remaining : space;
        lc_bytes_copy(writer->buffer + writer->used, src + accepted, chunk);
        writer->used += chunk;
        accepted     += chunk;
    }
    return lc_ok((int64_t)accepted);
}

lc_result lc_writer_put_char(lc_writer *writer, char c) {
    return lc_writer_put_byte(writer, (uint8_t)c);
}

lc_result lc_writer_put_line(lc_writer *writer, const char *str, size_t length) {
    lc_result r = lc_writer_put_string(writer, str, length);
    if (lc_is_err(r)) return r;
    lc_result newline = lc_writer_put_char(writer, '\n');
    newline.value += r.value;
    return newline;
}

/* Write the decimal digits of `value` so that they end at `end`, and return
 * where they start. */
static char *format_decimal(char *end, uint64_t value) {
    do {
        *--end = (char)('0' + value % 10);
        value /= 10;
    } while (value > 0);
    return end;
}

lc_result lc_writer_put_unsigned(lc_writer *writer, uint64_t value) {
    char buf[20];   /* max uint64_t is 20 digits */
    char *p = format_decimal(buf + sizeof(buf), value);
    return lc_writer_put_string(writer, p, (size_t)(buf + sizeof(buf) - p));
}

lc_result lc_writer_put_signed(lc_writer *writer, int64_t value) {
    char buf[20];   /* "-" + up to 19 digits */
    /* Handle INT64_MIN: -(INT64_MIN) overflows, cast first */
    uint64_t magnitude = value < 0 ? (uint64_t)(-(value + 1)) + 1 : (uint64_t)value;
    char *p = format_decimal(buf + sizeof(buf), magnitude);
    if (value < 0) *--p = '-';
    return lc_writer_put_string(writer, p, (size_t)(buf + sizeof(buf) - p));
}

static const char io_hex_digits[] = "0123456789abcdef";

lc_result lc_writer_put_hex(lc_writer *writer, uint64_t value) {
    char buf[18]; /* "0x" + up to 16 hex digits */
    char *p = buf + sizeof(buf);

    if (value == 0) {
        return lc_writer_put_string(writer, "0x0", 3);
    }

    while (value > 0) {
        *--p = io_hex_digits[value & 0xf];
        value >>= 4;
    }

    *--p = 'x';
    *--p = '0';

    return lc_writer_put_string(writer, p, (size_t)(buf + sizeof(buf) - p));
}

lc_result lc_writer_put_newline(lc_writer *writer) {
    return lc_writer_put_char(writer, '\n');
}

/* ========================================================================
 * Buffered Reader
 * ======================================================================== */

lc_reader lc_reader_create(int32_t fd, size_t buffer_size) {
    /* A 0-byte buffer could take no byte, so every read would end the
     * stream at once. */
    if (buffer_size == 0) buffer_size = 4096;

    lc_reader r;
    r.fd          = fd;
    lc_result_ptr alloc = lc_heap_allocate(buffer_size);
    r.buffer      = alloc.value;
    r.capacity    = r.buffer ? buffer_size : 0;
    r.filled      = 0;
    r.position    = 0;
    /* With no buffer the stream ends at once, with the allocation's error. */
    r.end_of_file = r.buffer == NULL;
    r.error       = r.buffer ? 0 : alloc.error;
    return r;
}

void lc_reader_destroy(lc_reader *reader) {
    if (reader->buffer == NULL) return;
    lc_heap_free(reader->buffer);
    reader->buffer   = NULL;
    reader->capacity = 0;
    reader->filled   = 0;
    reader->position = 0;
}

/* Refill the internal buffer from the file descriptor. */
static void reader_refill(lc_reader *reader) {
    if (reader->end_of_file) return;

    reader->position = 0;
    reader->filled   = 0;

    /* Retry EINTR so a signal mid-read is not mistaken for end-of-file. */
    lc_sysret ret = lc_kernel_read_retry(reader->fd, reader->buffer, reader->capacity);
    if (ret > 0) {
        reader->filled = (size_t)ret;
        reader->error  = 0;
        return;
    }
    /* A non-blocking fd with no data yet: not the end of the stream. */
    if (ret == -LC_ERR_AGAIN) {
        reader->error = LC_ERR_AGAIN;
        return;
    }
    /* EOF (0) or a read error ends the stream; error tells them apart. */
    reader->end_of_file = true;
    reader->error       = (int32_t)(-ret);
}

int32_t lc_reader_read_byte(lc_reader *reader) {
    if (reader->buffer == NULL) return -1;
    if (reader->position >= reader->filled) {
        reader_refill(reader);
        if (reader->position >= reader->filled) return -1;
    }
    return (int32_t)reader->buffer[reader->position++];
}

size_t lc_reader_read_bytes(lc_reader *reader, void *buf, size_t count) {
    if (reader->buffer == NULL) return 0;
    uint8_t *dst = (uint8_t *)buf;
    size_t total = 0;

    while (total < count) {
        /* If buffer is exhausted, refill */
        if (reader->position >= reader->filled) {
            reader_refill(reader);
            if (reader->position >= reader->filled) break;
        }

        size_t available = reader->filled - reader->position;
        size_t want      = count - total;
        size_t chunk     = want < available ? want : available;

        lc_bytes_copy(dst + total, reader->buffer + reader->position, chunk);
        reader->position += chunk;
        total            += chunk;
    }

    return total;
}

int64_t lc_reader_read_line(lc_reader *reader, char *buf, size_t buf_size) {
    if (reader->buffer == NULL) return -1;
    if (buf_size == 0) return -1;

    size_t length = 0;
    size_t max    = buf_size - 1; /* leave room for null terminator */

    while (length < max) {
        int32_t byte = lc_reader_read_byte(reader);
        if (byte < 0) {
            /* EOF */
            if (length == 0) {
                buf[0] = '\0';
                return -1;
            }
            break;
        }
        if ((char)byte == '\n') {
            break;
        }
        buf[length++] = (char)byte;
    }

    /* If we stopped because buffer is full, consume rest of line */
    if (length == max) {
        bool consumed = false;
        for (;;) {
            int32_t byte = lc_reader_read_byte(reader);
            if (byte < 0) break;
            consumed = true;
            if ((char)byte == '\n') break;
        }
        /* buf_size 1 stores no byte: only the rest of the line, when
         * there was one, tells a line from the end. */
        if (max == 0 && !consumed) {
            buf[0] = '\0';
            return -1;
        }
    }

    buf[length] = '\0';
    return (int64_t)length;
}

bool lc_reader_is_end(const lc_reader *reader) {
    return reader->end_of_file && reader->position >= reader->filled;
}

/* ========================================================================
 * File Utilities
 * ======================================================================== */

lc_result lc_file_read_all(const char *path, uint8_t **out_data, size_t *out_size) {
    *out_data = NULL;
    *out_size = 0;

    lc_sysret fd_ret = lc_kernel_open_file(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd_ret < 0) return lc_err((int32_t)(-fd_ret));
    int32_t fd = (int32_t)fd_ret;

    /* The size seek to end reports is only a hint for the first allocation:
     * pipes and /proc report 0 or do not support lseek at all, every /sys
     * attribute reports a page whatever it holds, and a file can grow or
     * shrink while it is read. So always read until EOF, into a buffer that
     * grows. One byte more than the hint lets a right hint reach EOF without
     * a reallocation. (A genuinely empty regular file reads 0 bytes
     * immediately and returns the empty result.) */
    lc_sysret end = lc_kernel_seek_position(fd, 0, SEEK_END);
    size_t cap = 4096, len = 0;
    if (end > 0) {
        if (lc_kernel_seek_position(fd, 0, SEEK_SET) < 0) {
            lc_kernel_close_file(fd);
            return lc_err(LC_ERR_IO);
        }
        cap = (size_t)end + 1;
    }

    lc_result_ptr a = lc_heap_allocate(cap);
    if (lc_ptr_is_err(a)) { lc_kernel_close_file(fd); return lc_err(LC_ERR_NOMEM); }
    uint8_t *buf = a.value;
    for (;;) {
        if (len == cap) {
            lc_result_ptr g = lc_heap_reallocate(buf, cap * 2);
            if (lc_ptr_is_err(g)) { lc_heap_free(buf); lc_kernel_close_file(fd); return lc_err(LC_ERR_NOMEM); }
            buf = g.value;
            cap *= 2;
        }
        lc_sysret n = lc_kernel_read_retry(fd, buf + len, cap - len);
        if (n < 0) { lc_heap_free(buf); lc_kernel_close_file(fd); return lc_err((int32_t)(-n)); }
        if (n == 0) break;  /* EOF */
        len += (size_t)n;
    }
    lc_kernel_close_file(fd);
    if (len == 0) { lc_heap_free(buf); return lc_ok(0); }
    *out_data = buf;
    *out_size = len;
    return lc_ok((int64_t)len);
}

/* --- Opening in a root, which the writes below take too --- */

/* How many times lc_openat_in makes openat2 while it gives EAGAIN. */
#define OPENAT_IN_TRIES 32

/* lc_openat_in, as the kernel's result: the fd, or -errno. */
static lc_sysret openat_in(int32_t root_fd, const char *path, int32_t flags, int32_t mode) {
    /* Through uint32_t, so that no flag or mode is sign-extended into bits
     * that openat2 would take for flags of its own. */
    lc_open_how how = {
        .flags   = (uint32_t)(flags | O_CLOEXEC),
        .mode    = (uint32_t)mode,
        .resolve = RESOLVE_IN_ROOT | RESOLVE_NO_MAGICLINKS,
    };
    /* EAGAIN says that a rename or mount raced a ".." of the lookup: the
     * next try sees the tree after it. Never openat: that would follow
     * what the root does not hold. */
    lc_sysret fd = -LC_ERR_AGAIN;
    for (uint32_t tries = 0; tries < OPENAT_IN_TRIES && fd == -LC_ERR_AGAIN; tries++)
        fd = lc_kernel_openat2(root_fd, path, &how, sizeof how);
    return fd;
}

lc_result lc_openat_in(int32_t root_fd, const char *path, int32_t flags, int32_t mode) {
    lc_sysret fd = openat_in(root_fd, path, flags, mode);
    if (fd < 0) return lc_err((int32_t)(-fd));
    return lc_ok(fd);
}

/* Open path, relative to dirfd, with open_flags and mode: in the root that
 * dirfd is with in_root, as lc_openat_in does, which takes a mode only with
 * O_CREAT, or with openat. */
static lc_sysret open_relative(int32_t dirfd, const char *path, int32_t open_flags, int32_t mode,
                               bool in_root) {
    if (in_root) return openat_in(dirfd, path, open_flags, (open_flags & O_CREAT) ? mode : 0);
    return lc_kernel_open_file_at(dirfd, path, open_flags, mode);
}

/* Write the whole of data to the file that the open opened, fd_ret, or
 * fail with the open's error, and close it: lc_file_write_all, and
 * lc_file_write_all_at without LC_FILE_WRITE_ATOMIC. The caller opens, so
 * that lc_file_write_all, which opens with openat alone, makes no other
 * open. */
static lc_result file_write_opened(lc_sysret fd_ret, const void *data, size_t size) {
    if (fd_ret < 0) return lc_err((int32_t)(-fd_ret));
    int32_t fd = (int32_t)fd_ret;

    /* Write everything, retrying EINTR and looping over partial writes. */
    lc_sysret w = lc_kernel_write_all(fd, data, size);

    lc_kernel_close_file(fd);

    if (w < 0) return lc_err((int32_t)(-w));  /* real error, not an interrupted write */
    if ((size_t)w != size) return lc_err(LC_ERR_IO);
    return lc_ok((int64_t)size);
}

lc_result lc_file_write_all(const char *path, const void *data, size_t size) {
    return file_write_opened(lc_kernel_open_file(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644),
                             data, size);
}

/* The room for the directory part of a path, with its NUL: PATH_MAX, the
 * longest path the kernel takes, NUL counted. */
#define FILE_DIR_MAX 4096

/* An atomic write's temporary file is ".NAME.tmp.TID.N": NAME is at most
 * FILE_TEMP_KEEP bytes of the last component, so that the name stays under
 * NAME_MAX, 255, with a TID of up to 10 digits and an N of up to 2. */
#define FILE_TEMP_KEEP   200
#define FILE_TEMP_SIZE   256
#define FILE_TEMP_TRIES  64

#define FILE_WRITE_FLAGS (LC_FILE_WRITE_NOFOLLOW | LC_FILE_WRITE_EXISTING | \
                          LC_FILE_WRITE_ATOMIC | LC_FILE_WRITE_NO_SYNC | \
                          LC_FILE_WRITE_IN_ROOT)

/*
 * The directory that holds the last component of path[0, end), as POSIX
 * dirname gives it, into dir, with a NUL: "." when it has no slash, and "/"
 * when the slashes before that component are its only ones. path[end - 1]
 * is no slash. Sets *base to where the last component starts. Returns 0,
 * or LC_ERR_NAMETOOLONG when the directory does not fit in FILE_DIR_MAX.
 */
static int32_t parent_of(const char *path, size_t end, char *dir, size_t *base) {
    size_t start = end;
    while (start > 0 && path[start - 1] != '/') start--;
    *base = start;
    if (start == 0) {
        dir[0] = '.';
        dir[1] = '\0';
        return 0;
    }
    /* Drop the slashes before the last component, all but the first when
     * nothing else comes before it: "a//b" is in "a", and "//b" in "/". */
    size_t length = start;
    while (length > 1 && path[length - 1] == '/') length--;
    if (length >= FILE_DIR_MAX) return LC_ERR_NAMETOOLONG;
    lc_bytes_copy(dir, path, length);
    dir[length] = '\0';
    return 0;
}

/* fsync fd, again after an EINTR, which only some network filesystems give. */
static lc_sysret sync_fd(int32_t fd) {
    lc_sysret ret;
    do {
        ret = lc_kernel_sync_file(fd);
    } while (ret == -LC_ERR_INTR);
    return ret;
}

/* The name of temporary file n for the component name, of name_length
 * bytes, of thread tid, into tmp, of FILE_TEMP_SIZE bytes. */
static void temp_name(char *tmp, const char *name, size_t name_length, int32_t tid, uint32_t n) {
    size_t at = 0, keep = name_length < FILE_TEMP_KEEP ? name_length : FILE_TEMP_KEEP;
    tmp[at++] = '.';
    lc_bytes_copy(tmp + at, name, keep);
    at += keep;
    lc_bytes_copy(tmp + at, ".tmp.", 5);
    at += 5;
    char digits[20];
    char *p = format_decimal(digits + sizeof digits, (uint32_t)tid);
    size_t count = (size_t)(digits + sizeof digits - p);
    lc_bytes_copy(tmp + at, p, count);
    at += count;
    tmp[at++] = '.';
    p = format_decimal(digits + sizeof digits, n);
    count = (size_t)(digits + sizeof digits - p);
    lc_bytes_copy(tmp + at, p, count);
    at += count;
    tmp[at] = '\0';
}

/*
 * Steps 1 to 5 of an atomic write, as <lightc/io.h> gives them, of the
 * file name, the last component of the path, in the directory dirfd is
 * open on. name ends with its NUL, name_length bytes on.
 */
static lc_result write_atomic_in(int32_t dirfd, const char *name, size_t name_length,
                                 const void *data, size_t size, int32_t mode, int32_t flags) {
    /* 1. Only the type: a symlink, or a directory that the rename would
     * refuse only after the whole write. No file there is no error. */
    if (flags & LC_FILE_WRITE_NOFOLLOW) {
        struct statx stx;
        lc_sysret ret = lc_syscall5(SYS_statx, dirfd, (int64_t)name, AT_SYMLINK_NOFOLLOW,
                                    LC_STATX_TYPE, (int64_t)&stx);
        if (ret < 0 && ret != -LC_ERR_NOENT) return lc_err((int32_t)(-ret));
        if (ret == 0 && (stx.stx_mask & LC_STATX_TYPE)) {
            if ((stx.stx_mode >> 12) == LC_DT_LNK) return lc_err(LC_ERR_LOOP);
            if ((stx.stx_mode >> 12) == LC_DT_DIR) return lc_err(LC_ERR_ISDIR);
        }
    }

    /* 2. O_EXCL makes a new file or fails, and follows no symlink. */
    char tmp[FILE_TEMP_SIZE];
    int32_t tid = lc_kernel_get_thread_id();
    lc_sysret fd_ret = -LC_ERR_EXIST;
    for (uint32_t n = 0; n < FILE_TEMP_TRIES && fd_ret == -LC_ERR_EXIST; n++) {
        temp_name(tmp, name, name_length, tid, n);
        fd_ret = lc_kernel_open_file_at(dirfd, tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode);
    }
    if (fd_ret < 0) return lc_err((int32_t)(-fd_ret));
    int32_t fd = (int32_t)fd_ret;

    /* 3. A close can report a write that failed, as NFS's does, so its
     * error is one too. Linux has closed the fd even then, and EINTR says
     * no more than that. */
    bool sync = !(flags & LC_FILE_WRITE_NO_SYNC);
    lc_sysret ret = lc_kernel_write_all(fd, data, size);
    if (ret >= 0 && (size_t)ret != size) ret = -LC_ERR_IO;
    if (ret >= 0 && sync) ret = sync_fd(fd);
    lc_sysret closed = lc_kernel_close_file(fd);
    if (ret >= 0 && closed < 0 && closed != -LC_ERR_INTR) ret = closed;

    /* 4. */
    if (ret >= 0) ret = lc_kernel_renameat2(dirfd, tmp, dirfd, name, 0);
    if (ret < 0) {
        (void)lc_kernel_unlinkat(dirfd, tmp, 0);
        return lc_err((int32_t)(-ret));
    }

    /* 5. The rename is done: an error now leaves the new file in place. */
    if (sync) {
        ret = sync_fd(dirfd);
        if (ret < 0) return lc_err((int32_t)(-ret));
    }
    return lc_ok((int64_t)size);
}

/* An atomic write: the checks of path, then the directory's open, relative
 * to dirfd or in the root it is, then write_atomic_in. */
static lc_result write_atomic(int32_t dirfd, const char *path, const void *data, size_t size,
                              int32_t mode, int32_t flags) {
    size_t end = lc_string_length(path);
    if (end == 0) return lc_err(LC_ERR_NOENT);
    if (path[end - 1] == '/') return lc_err(LC_ERR_ISDIR);
    char dir[FILE_DIR_MAX];
    size_t base;
    int32_t error = parent_of(path, end, dir, &base);
    if (error) return lc_err(error);
    const char *name = path + base;
    size_t name_length = end - base;
    if (name[0] == '.' && (name_length == 1 || (name_length == 2 && name[1] == '.')))
        return lc_err(LC_ERR_ISDIR);

    /* Only the fsync of step 5 reads the directory: without it, O_PATH
     * holds it for the *at calls, with search permission alone. */
    int32_t access = (flags & LC_FILE_WRITE_NO_SYNC) ? O_PATH : O_RDONLY;
    lc_sysret held = open_relative(dirfd, dir, access | O_DIRECTORY | O_CLOEXEC, 0,
                                   (flags & LC_FILE_WRITE_IN_ROOT) != 0);
    if (held < 0) return lc_err((int32_t)(-held));
    lc_result result = write_atomic_in((int32_t)held, name, name_length, data, size, mode, flags);
    lc_kernel_close_file((int32_t)held);
    return result;
}

lc_result lc_file_write_all_at(int32_t dirfd, const char *path, const void *data, size_t size,
                               int32_t mode, int32_t flags) {
    if ((flags & ~FILE_WRITE_FLAGS) || (mode & ~07777)) return lc_err(LC_ERR_INVAL);
    if (flags & LC_FILE_WRITE_ATOMIC) {
        if (flags & LC_FILE_WRITE_EXISTING) return lc_err(LC_ERR_INVAL);
        return write_atomic(dirfd, path, data, size, mode, flags);
    }
    int32_t open_flags = O_WRONLY | O_TRUNC | O_CLOEXEC;
    if (!(flags & LC_FILE_WRITE_EXISTING)) open_flags |= O_CREAT;
    if (flags & LC_FILE_WRITE_NOFOLLOW) open_flags |= O_NOFOLLOW;
    return file_write_opened(open_relative(dirfd, path, open_flags, mode, (flags & LC_FILE_WRITE_IN_ROOT) != 0),
                             data, size);
}

lc_result lc_file_write_all_flags(const char *path, const void *data, size_t size,
                                  int32_t mode, int32_t flags) {
    return lc_file_write_all_at(AT_FDCWD, path, data, size, mode, flags);
}

lc_result lc_file_sync_parent(const char *path) {
    size_t end = lc_string_length(path);
    if (end == 0) return lc_err(LC_ERR_NOENT);
    while (end > 1 && path[end - 1] == '/') end--;
    char dir[FILE_DIR_MAX];
    if (path[end - 1] == '/') {
        /* Only slashes: the root, which holds itself. */
        dir[0] = '/';
        dir[1] = '\0';
    } else {
        size_t base;
        int32_t error = parent_of(path, end, dir, &base);
        if (error) return lc_err(error);
    }
    lc_sysret fd = lc_kernel_open_file(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (fd < 0) return lc_err((int32_t)(-fd));
    lc_sysret ret = sync_fd((int32_t)fd);
    lc_kernel_close_file((int32_t)fd);
    if (ret < 0) return lc_err((int32_t)(-ret));
    return lc_ok(0);
}

lc_result lc_file_get_size(const char *path) {
    /* statx does not open the file: a FIFO does not block it, it needs no
     * read permission, and a device sees no open. */
    lc_file_info info;
    lc_result r = lc_file_stat(path, &info);
    if (lc_is_err(r)) return r;
    return lc_ok((int64_t)info.size);
}

/* ========================================================================
 * Directory Listing
 * ======================================================================== */

/*
 * getdents64 returns entries in the format of struct linux_dirent64
 * (kernel.h). Only its offsets are used: lc_directory_next copies each
 * field out of the record, as it did when the buffer sat at offset 4 and
 * every record was 4 bytes off the struct's alignment (IO-dirent-align).
 * The buffer is aligned to 8 now, as getdents64 aligns its records.
 */
_Static_assert(offsetof(lc_directory, buffer) % 8 == 0, "lc_directory's buffer must be aligned to 8");

lc_result lc_directory_open(lc_directory *dir, const char *path) {
    /* Empty and done before the open, so that one that fails leaves no fd
     * of someone else's to close: the caller's dir may hold anything. */
    dir->fd       = -1;
    dir->error    = 0;
    dir->filled   = 0;
    dir->position = 0;
    dir->done     = true;

    /* O_DIRECTORY makes the kernel reject a non-directory at open (-ENOTDIR),
     * instead of "opening" a regular file and later conflating getdents's
     * -ENOTDIR with end-of-directory. O_CLOEXEC keeps the fd out of exec'd
     * children. */
    lc_sysret fd_ret = lc_kernel_open_file(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (fd_ret < 0) {
        dir->error = (int32_t)(-fd_ret);
        return lc_err(dir->error);
    }

    dir->fd   = (int32_t)fd_ret;
    dir->done = false;
    return lc_ok((int64_t)dir->fd);
}

bool lc_directory_next(lc_directory *dir, lc_directory_entry *entry) {
    for (;;) {
        /* If we have data in the buffer, return the next entry */
        if (dir->position < dir->filled) {
            const uint8_t *record = dir->buffer + dir->position;
            uint16_t reclen;
            lc_bytes_copy(&reclen, record + offsetof(struct linux_dirent64, d_reclen), sizeof(reclen));
            /* Guard against a corrupt record: d_reclen == 0 would spin forever,
             * and a record claiming to extend past the filled bytes would read
             * out of bounds. Either means the stream is unusable — stop. */
            if (reclen == 0 || dir->position + reclen > dir->filled) {
                dir->done  = true;
                dir->error = LC_ERR_IO;
                return false;
            }
            entry->name = (const char *)record + offsetof(struct linux_dirent64, d_name);
            entry->type = record[offsetof(struct linux_dirent64, d_type)];
            dir->position += reclen;
            return true;
        }

        /* Buffer exhausted — try to read more */
        if (dir->done) return false;

        lc_sysret ret = lc_kernel_read_directory(dir->fd, dir->buffer, sizeof(dir->buffer));
        if (ret <= 0) {
            /* 0 is the end; a negative return is an error that ends the
             * listing early, which the caller can tell by dir->error. */
            dir->done = true;
            if (ret < 0) dir->error = (int32_t)(-ret);
            return false;
        }

        dir->filled   = (size_t)ret;
        dir->position = 0;
    }
}

void lc_directory_close(lc_directory *dir) {
    if (dir->fd >= 0) {
        lc_kernel_close_file(dir->fd);
        dir->fd = -1;
    }
    /* Empty the buffer too: entries left in it would otherwise come back
     * from a lc_directory_next after the close. */
    dir->filled   = 0;
    dir->position = 0;
    dir->done     = true;
}

/* ========================================================================
 * File Status
 * ======================================================================== */

/* A time of struct statx as an lc_file_time. */
static lc_file_time file_time(struct statx_timestamp t) {
    return (lc_file_time){ .seconds = t.tv_sec, .nanoseconds = t.tv_nsec };
}

/*
 * statx(dirfd, path, flags) into *info, asking for every field that
 * lc_file_info holds. The kernel checks the flags, and fails with EINVAL on
 * one it does not take. On an error statx writes nothing, and *info is
 * zeroed instead.
 */
static lc_result file_stat(int32_t dirfd, const char *path, int32_t flags, lc_file_info *info) {
    struct statx stx;
    lc_sysret ret = lc_syscall5(SYS_statx, dirfd, (int64_t)path, flags,
                                LC_STATX_BASIC_STATS | LC_STATX_MNT_ID, (int64_t)&stx);
    if (ret < 0) {
        *info = (lc_file_info){ 0 };
        return lc_err((int32_t)(-ret));
    }
    /* The type is the mode's top four bits, S_IFMT, which shifted down by
     * 12 are the d_type values that LC_DT_* name. */
    info->mask            = stx.stx_mask;
    info->type            = (stx.stx_mask & LC_STATX_TYPE) ? (uint8_t)(stx.stx_mode >> 12) : LC_DT_UNKNOWN;
    info->mode            = (uint16_t)(stx.stx_mode & 07777);
    info->links           = stx.stx_nlink;
    info->uid             = stx.stx_uid;
    info->gid             = stx.stx_gid;
    info->block_size      = stx.stx_blksize;
    info->inode           = stx.stx_ino;
    info->size            = stx.stx_size;
    info->blocks          = stx.stx_blocks;
    info->attributes      = stx.stx_attributes;
    info->attributes_mask = stx.stx_attributes_mask;
    info->accessed        = file_time(stx.stx_atime);
    info->modified        = file_time(stx.stx_mtime);
    info->changed         = file_time(stx.stx_ctime);
    info->rdev_major      = stx.stx_rdev_major;
    info->rdev_minor      = stx.stx_rdev_minor;
    info->dev_major       = stx.stx_dev_major;
    info->dev_minor       = stx.stx_dev_minor;
    info->mount_id        = stx.stx_mnt_id;
    /* 0 whatever the caller's struct held, as io.h promises: a later
     * release that fills it says so with a new bit in mask. */
    lc_bytes_fill(info->reserved, 0, sizeof info->reserved);
    return lc_ok(0);
}

lc_result lc_file_stat(const char *path, lc_file_info *info) {
    return file_stat(AT_FDCWD, path, 0, info);
}

lc_result lc_file_stat_at(int32_t dirfd, const char *path, int32_t flags, lc_file_info *info) {
    return file_stat(dirfd, path, flags, info);
}

lc_result lc_file_stat_fd(int32_t fd, lc_file_info *info) {
    /* The empty path names the file fd is open on. Linux 6.11 takes NULL
     * for it too, but "" works on every kernel. */
    return file_stat(fd, "", AT_EMPTY_PATH, info);
}

/* ========================================================================
 * File Helpers
 * ======================================================================== */

/*
 * The type of the file at path, a symlink at its end followed, with one
 * statx that asks for the type alone and mounts no automount point: 0
 * with *type its LC_DT_*, -LC_ERR_NODATA when the filesystem did not
 * report the type, or statx's -errno.
 */
static lc_sysret path_type(const char *path, uint8_t *type) {
    struct statx stx;
    lc_sysret ret = lc_syscall5(SYS_statx, AT_FDCWD, (int64_t)path, AT_NO_AUTOMOUNT,
                                LC_STATX_TYPE, (int64_t)&stx);
    if (ret < 0) return ret;
    if (!(stx.stx_mask & LC_STATX_TYPE)) return -LC_ERR_NODATA;
    *type = (uint8_t)(stx.stx_mode >> 12);
    return 0;
}

/* Whether a lookup's error proves that nothing is at the path: no such
 * file, or a file that is no directory where the path needs one. */
static bool lookup_says_none(lc_sysret ret) {
    return ret == -LC_ERR_NOENT || ret == -LC_ERR_NOTDIR;
}

lc_result lc_file_exists(const char *path) {
    uint8_t type;
    lc_sysret ret = path_type(path, &type);
    /* A file whose type the filesystem keeps to itself is still there. */
    if (ret == 0 || ret == -LC_ERR_NODATA) return lc_ok(1);
    if (lookup_says_none(ret)) return lc_ok(0);
    return lc_err((int32_t)(-ret));
}

lc_result lc_file_is_directory(const char *path) {
    uint8_t type;
    lc_sysret ret = path_type(path, &type);
    if (ret == 0) return lc_ok(type == LC_DT_DIR);
    if (lookup_says_none(ret)) return lc_ok(0);
    return lc_err((int32_t)(-ret));
}

/* Whether a directory entry's name is "." or "..". */
static bool is_dot_entry(const char *name) {
    return name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'));
}

lc_result lc_directory_is_empty(const char *path) {
    lc_directory dir;
    lc_result opened = lc_directory_open(&dir, path);
    if (lc_is_err(opened)) return lc_err(opened.error);
    /* The first entry but "." and ".." answers: no need to read on. */
    lc_directory_entry entry;
    bool empty = true;
    while (empty && lc_directory_next(&dir, &entry))
        if (!is_dot_entry(entry.name)) empty = false;
    int32_t error = empty ? dir.error : 0;
    lc_directory_close(&dir);
    if (error) return lc_err(error);
    return lc_ok(empty);
}

/* What lc_directory_create_all returns: the directories it made, on an
 * error too. */
static lc_result create_result(int64_t made, int32_t error) {
    return (lc_result){ .value = made, .error = error };
}

/* Why mkdirat gave EEXIST for path, the last component of a
 * lc_directory_create_all: 0 when a directory is there, or a symlink to
 * one, LC_ERR_NOTDIR when a file of another type is, or statx's error, as
 * LC_ERR_NOENT for a dangling symlink. */
static int32_t directory_is_there(const char *path) {
    uint8_t type;
    lc_sysret ret = path_type(path, &type);
    if (ret < 0) return (int32_t)(-ret);
    return type == LC_DT_DIR ? 0 : LC_ERR_NOTDIR;
}

lc_result lc_directory_create_all(const char *path, int32_t mode) {
    if (mode & ~07777) return lc_err(LC_ERR_INVAL);
    size_t length = lc_string_length(path);
    if (length == 0) return lc_err(LC_ERR_NOENT);
    if (length >= FILE_DIR_MAX) return lc_err(LC_ERR_NAMETOOLONG);

    /* The whole path at once: the directory is there, or its parent is. */
    lc_sysret ret = lc_kernel_mkdirat(AT_FDCWD, path, mode);
    if (ret == 0) return lc_ok(1);
    if (ret == -LC_ERR_EXIST) return create_result(0, directory_is_there(path));
    if (ret != -LC_ERR_NOENT) return lc_err((int32_t)(-ret));

    /* A directory above it is missing: make each component in turn, from
     * the first, in a copy of path cut after each in turn. The slashes at
     * the end go, but the first: a path of slashes alone is "/", which the
     * whole path's mkdirat finds, and which has no component to make. */
    char prefix[FILE_DIR_MAX];
    size_t end = length;
    while (end > 1 && path[end - 1] == '/') end--;
    lc_bytes_copy(prefix, path, end);
    prefix[end] = '\0';
    int64_t made = 0;
    for (size_t at = 1; at <= end; at++) {
        /* A component ends at a slash after something that is not one,
         * or at the end: "a//b" has two, "/a" one. */
        if (at < end && prefix[at] != '/') continue;
        if (prefix[at - 1] == '/') continue;
        char kept = prefix[at];
        prefix[at] = '\0';
        ret = lc_kernel_mkdirat(AT_FDCWD, prefix, mode);
        prefix[at] = kept;
        if (ret == 0) {
            made++;
        } else if (ret == -LC_ERR_EXIST) {
            /* There already, or made by another meanwhile. Before the last
             * component, the next mkdirat finds what it is: ENOTDIR for a
             * file, ENOENT for a dangling symlink. */
            if (at == end) return create_result(made, directory_is_there(prefix));
        } else {
            return create_result(made, (int32_t)(-ret));
        }
    }
    return create_result(made, 0);
}

lc_result lc_file_remove_durable(const char *path) {
    lc_sysret ret = lc_kernel_unlinkat(AT_FDCWD, path, 0);
    if (ret < 0 && ret != -LC_ERR_NOENT) return lc_err((int32_t)(-ret));
    /* Removed now, or by someone before: sync either way, so the removal
     * is on the disk when the call succeeds. */
    lc_result synced = lc_file_sync_parent(path);
    return (lc_result){ .value = ret == 0, .error = synced.error };
}

/* ========================================================================
 * Directory Walk
 * ======================================================================== */

/* How the walk opens each directory: by one name, relative to the fd of
 * the one that holds it, and never through a symlink. */
#define WALK_OPEN (O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)

#define WALK_FLAGS LC_WALK_SAME_MOUNT

/* A directory the walk is in: its fd and listing, and its name, which
 * points into the listing of the level above, unchanged while the walk is
 * below it, or is the start's path. */
typedef struct {
    lc_directory dir;
    const char  *name;
} walk_level;

/* What lc_directory_walk_path reads: the levels from the start down. A
 * level is made the first time the walk gets that deep, and kept, closed,
 * for the next directory at that depth. */
struct lc_directory_walker {
    walk_level *levels[LC_WALK_DEPTH_MAX + 1];
};

/* The rest of a walk's state. */
typedef struct {
    struct lc_directory_walker walker;
    lc_directory_walk_fn       visit;
    void                      *arg;
    int32_t                    flags;
    int64_t                    count;      /* LC_WALK_PRE and LC_WALK_LEAF visits */
    int32_t                    end;        /* the error a WALK_END ends with */
    /* The start's mount, with LC_WALK_SAME_MOUNT. */
    bool                       has_mount_id;
    uint64_t                   mount_id;
    uint32_t                   dev_major, dev_minor;
} walk_state;

/* What the walk does after a visit. */
enum { WALK_GO_ON, WALK_PASS, WALK_END };

/* Makes the visit described, and turns what it returned into what the walk
 * does: WALK_PASS for LC_WALK_SKIP, and WALK_END, with s->end set, for an
 * end. */
static int32_t walk_visit(walk_state *s, int32_t visit, int32_t error, int32_t parent_fd, int32_t fd,
                          const char *name, uint8_t type, uint32_t depth) {
    lc_directory_walk_entry entry = {
        .visit = visit, .error = error, .parent_fd = parent_fd, .fd = fd,
        .name = name, .type = type, .depth = depth, .walker = &s->walker,
    };
    if (visit == LC_WALK_PRE || visit == LC_WALK_LEAF) s->count++;
    int32_t answer = s->visit(&entry, s->arg);
    if (answer == LC_WALK_SKIP) return WALK_PASS;
    if (answer == 0 && visit != LC_WALK_ERROR) return WALK_GO_ON;
    if (answer == 0) s->end = error;          /* an error nobody passed over */
    else if (answer == LC_WALK_STOP) s->end = 0;
    else if (answer > 0) s->end = answer;
    else s->end = LC_ERR_INVAL;
    return WALK_END;
}

/* The type of name in dirfd, a symlink's own, from statx, mounting no
 * automount point: 0 with *type its LC_DT_*, -LC_ERR_NODATA when statx
 * gives none, or statx's -errno. */
static lc_sysret walk_type(int32_t dirfd, const char *name, uint8_t *type) {
    struct statx stx;
    lc_sysret ret = lc_syscall5(SYS_statx, dirfd, (int64_t)name, AT_SYMLINK_NOFOLLOW | AT_NO_AUTOMOUNT,
                                LC_STATX_TYPE, (int64_t)&stx);
    if (ret < 0) return ret;
    if (!(stx.stx_mask & LC_STATX_TYPE)) return -LC_ERR_NODATA;
    *type = (uint8_t)(stx.stx_mode >> 12);
    return 0;
}

/* The mount of the directory fd is open on, from statx: 0, with *other
 * whether it is another than the start's, or with the start's set when
 * start is true; or statx's -errno. */
static lc_sysret walk_mount(walk_state *s, int32_t fd, bool start, bool *other) {
    struct statx stx;
    lc_sysret ret = lc_syscall5(SYS_statx, fd, (int64_t)"", AT_EMPTY_PATH, LC_STATX_MNT_ID, (int64_t)&stx);
    if (ret < 0) return ret;
    bool has_id = (stx.stx_mask & LC_STATX_MNT_ID) != 0;
    if (start) {
        s->has_mount_id = has_id;
        s->mount_id     = stx.stx_mnt_id;
        s->dev_major    = stx.stx_dev_major;
        s->dev_minor    = stx.stx_dev_minor;
        return 0;
    }
    /* The root of a mount, a bind mount's too, is one; so is a directory
     * of another device or mount id, which a filesystem or an emulator
     * that does not report the attribute still gives. */
    *other = (stx.stx_attributes_mask & LC_STATX_ATTR_MOUNT_ROOT) &&
             (stx.stx_attributes & LC_STATX_ATTR_MOUNT_ROOT);
    if (stx.stx_dev_major != s->dev_major || stx.stx_dev_minor != s->dev_minor) *other = true;
    if (has_id && s->has_mount_id && stx.stx_mnt_id != s->mount_id) *other = true;
    return 0;
}

/* Level depth, made if it is not yet, open on fd and named name: false
 * when there is no memory for it. */
static bool walk_enter(walk_state *s, uint32_t depth, int32_t fd, const char *name) {
    walk_level *level = s->walker.levels[depth];
    if (level == NULL) {
        lc_result_ptr made = lc_heap_allocate(sizeof(walk_level));
        if (lc_ptr_is_err(made)) return false;
        level = made.value;
        s->walker.levels[depth] = level;
    }
    level->dir.fd       = fd;
    level->dir.error    = 0;
    level->dir.filled   = 0;
    level->dir.position = 0;
    level->dir.done     = false;
    level->name         = name;
    return true;
}

/* The walk of lc_directory_walk, from its start's open on. Returns 0 when
 * it went through, or ended with LC_WALK_STOP, or the error that ended it.
 * The levels it leaves open lc_directory_walk closes. */
static int32_t walk_tree(walk_state *s, int32_t dirfd, const char *path) {
    walk_level **levels = s->walker.levels;

    lc_sysret fd = lc_kernel_open_file_at(dirfd, path, WALK_OPEN, 0);
    if (fd < 0) {
        if (walk_visit(s, LC_WALK_ERROR, (int32_t)(-fd), dirfd, -1, path, LC_DT_UNKNOWN, 0) == WALK_END)
            return s->end;
        return 0;
    }
    if (s->flags & LC_WALK_SAME_MOUNT) {
        lc_sysret ret = walk_mount(s, (int32_t)fd, true, NULL);
        if (ret < 0) {
            lc_kernel_close_file((int32_t)fd);
            if (walk_visit(s, LC_WALK_ERROR, (int32_t)(-ret), dirfd, -1, path, LC_DT_DIR, 0) == WALK_END)
                return s->end;
            return 0;
        }
    }
    if (!walk_enter(s, 0, (int32_t)fd, path)) {
        lc_kernel_close_file((int32_t)fd);
        if (walk_visit(s, LC_WALK_ERROR, LC_ERR_NOMEM, dirfd, -1, path, LC_DT_DIR, 0) == WALK_END)
            return s->end;
        return 0;
    }
    int32_t done = walk_visit(s, LC_WALK_PRE, 0, dirfd, (int32_t)fd, path, LC_DT_DIR, 0);
    if (done == WALK_END) return s->end;
    if (done == WALK_PASS) return 0;

    /* The level the walk is in, and what it does next: each turn of the
     * loop reads one entry of it, or leaves it at its end. */
    uint32_t depth = 0;
    for (;;) {
        walk_level *level = levels[depth];
        lc_directory_entry read;
        if (!lc_directory_next(&level->dir, &read)) {
            /* The end of its listing, or an error that ended it. */
            int32_t parent_fd = depth > 0 ? levels[depth - 1]->dir.fd : dirfd;
            int32_t error = level->dir.error;
            done = walk_visit(s, error ? LC_WALK_ERROR : LC_WALK_POST, error, parent_fd, level->dir.fd,
                              level->name, LC_DT_DIR, depth);
            lc_directory_close(&level->dir);
            if (done == WALK_END) return s->end;
            if (depth == 0) return 0;
            depth--;
            continue;
        }
        if (is_dot_entry(read.name)) continue;

        int32_t parent_fd = level->dir.fd;
        uint32_t below = depth + 1;
        uint8_t type = read.type;
        if (type == LC_DT_UNKNOWN) {
            lc_sysret ret = walk_type(parent_fd, read.name, &type);
            if (ret == -LC_ERR_NOENT) continue;
            if (ret < 0) {
                done = walk_visit(s, LC_WALK_ERROR, (int32_t)(-ret), parent_fd, -1, read.name, LC_DT_UNKNOWN, below);
                if (done == WALK_END) return s->end;
                continue;
            }
        }
        if (type != LC_DT_DIR) {
            if (walk_visit(s, LC_WALK_LEAF, 0, parent_fd, -1, read.name, type, below) == WALK_END)
                return s->end;
            continue;
        }

        /* A directory: open it by its name, through no symlink. */
        if (below > LC_WALK_DEPTH_MAX) {
            done = walk_visit(s, LC_WALK_ERROR, LC_ERR_FULL, parent_fd, -1, read.name, LC_DT_DIR, below);
            if (done == WALK_END) return s->end;
            continue;
        }
        lc_sysret child = lc_kernel_open_file_at(parent_fd, read.name, WALK_OPEN, 0);
        if (child == -LC_ERR_NOENT) continue;
        if (child == -LC_ERR_NOTDIR || child == -LC_ERR_LOOP) {
            /* No directory now: a symlink, or another file, took its place
             * after the listing. Visit what is there, unless it is a
             * directory again, which the open did not see. */
            lc_sysret ret = walk_type(parent_fd, read.name, &type);
            if (ret == -LC_ERR_NOENT) continue;
            if (ret == 0 && type != LC_DT_DIR) {
                if (walk_visit(s, LC_WALK_LEAF, 0, parent_fd, -1, read.name, type, below) == WALK_END)
                    return s->end;
                continue;
            }
        }
        if (child < 0) {
            done = walk_visit(s, LC_WALK_ERROR, (int32_t)(-child), parent_fd, -1, read.name, LC_DT_DIR, below);
            if (done == WALK_END) return s->end;
            continue;
        }
        if (s->flags & LC_WALK_SAME_MOUNT) {
            bool other = false;
            lc_sysret ret = walk_mount(s, (int32_t)child, false, &other);
            if (ret < 0 || other) {
                lc_kernel_close_file((int32_t)child);
                done = ret < 0
                    ? walk_visit(s, LC_WALK_ERROR, (int32_t)(-ret), parent_fd, -1, read.name, LC_DT_DIR, below)
                    : walk_visit(s, LC_WALK_LEAF, 0, parent_fd, -1, read.name, LC_DT_DIR, below);
                if (done == WALK_END) return s->end;
                continue;
            }
        }
        if (!walk_enter(s, below, (int32_t)child, read.name)) {
            lc_kernel_close_file((int32_t)child);
            done = walk_visit(s, LC_WALK_ERROR, LC_ERR_NOMEM, parent_fd, -1, read.name, LC_DT_DIR, below);
            if (done == WALK_END) return s->end;
            continue;
        }
        depth = below;
        done = walk_visit(s, LC_WALK_PRE, 0, parent_fd, (int32_t)child, read.name, LC_DT_DIR, depth);
        if (done == WALK_END) return s->end;
        if (done == WALK_PASS) {
            lc_directory_close(&levels[depth]->dir);
            depth--;
        }
    }
}

lc_result lc_directory_walk(int32_t dirfd, const char *path, int32_t flags,
                            lc_directory_walk_fn visit, void *arg) {
    if ((flags & ~WALK_FLAGS) || visit == NULL || path == NULL) return lc_err(LC_ERR_INVAL);
    walk_state s;
    lc_bytes_fill(&s, 0, sizeof s);
    s.visit = visit;
    s.arg   = arg;
    s.flags = flags;
    int32_t error = walk_tree(&s, dirfd, path);
    /* Close what an early end left open, and free every level. A level
     * that is closed has fd -1, which lc_directory_close leaves alone. */
    for (uint32_t depth = 0; depth <= LC_WALK_DEPTH_MAX && s.walker.levels[depth] != NULL; depth++) {
        lc_directory_close(&s.walker.levels[depth]->dir);
        lc_heap_free(s.walker.levels[depth]);
    }
    return (lc_result){ .value = s.count, .error = error };
}

lc_result lc_directory_walk_path(const lc_directory_walk_entry *entry, char *buf, size_t size) {
    if (size > 0) buf[0] = '\0';
    if (entry->depth == 0) {
        if (size < 2) return lc_err(LC_ERR_NAMETOOLONG);
        buf[0] = '.';
        buf[1] = '\0';
        return lc_ok(1);
    }
    if (entry->walker == NULL || entry->depth > LC_WALK_DEPTH_MAX + 1) return lc_err(LC_ERR_INVAL);
    /* The directories between the start and the entry are levels 1 to
     * depth - 1: each is open while the walk is below it. */
    size_t at = 0;
    for (uint32_t depth = 1; depth <= entry->depth; depth++) {
        const char *name = depth < entry->depth ? entry->walker->levels[depth]->name : entry->name;
        size_t length = lc_string_length(name);
        /* The name, its "/" or the NUL. */
        if (length + 1 > size - at) {
            if (size > 0) buf[0] = '\0';
            return lc_err(LC_ERR_NAMETOOLONG);
        }
        lc_bytes_copy(buf + at, name, length);
        at += length;
        buf[at++] = depth < entry->depth ? '/' : '\0';
    }
    return lc_ok((int64_t)(at - 1));
}
