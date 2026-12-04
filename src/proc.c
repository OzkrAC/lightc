/*
 * proc.c — <lightc/process.h>: a process's files in /proc, and its start
 * time from /proc/<pid>/stat.
 *
 * Neither function allocates or touches any state of lightc's: each works
 * on the caller's stack and buffer, so the child of a raw clone can call
 * it. lc_process_start_time opens, reads and closes one file.
 */
#include <lightc/process.h>
#include <lightc/parse.h>
#include <lightc/path.h>
#include <lightc/string.h>
#include <lightc/syscall.h>

/* "/proc/" and then "self" for pid 0, or pid in decimal: 16 bytes at most,
 * "/proc/2147483647", and a NUL. pid is 0 or more. Returns the length. */
static size_t proc_directory(char directory[24], int32_t pid) {
    size_t n = 0;
    for (const char *p = "/proc/"; *p != '\0'; p++) directory[n++] = *p;
    if (pid == 0) {
        for (const char *p = "self"; *p != '\0'; p++) directory[n++] = *p;
    } else {
        char digits[10];
        size_t count = 0;
        for (uint32_t v = (uint32_t)pid; v != 0; v /= 10) digits[count++] = (char)('0' + v % 10);
        while (count > 0) directory[n++] = digits[--count];
    }
    directory[n] = '\0';
    return n;
}

lc_result lc_proc_path(char *buf, size_t size, int32_t pid, const char *name) {
    if (buf == NULL && size > 0) return lc_err(LC_ERR_INVAL);
    if (pid < 0) {
        if (size > 0) buf[0] = '\0';
        return lc_err(LC_ERR_INVAL);
    }
    char directory[24];
    size_t length = proc_directory(directory, pid);
    /* lc_path_join checks name and buf, and empties buf on an error. */
    if (name != NULL) return lc_path_join(buf, size, directory, name);
    if (length >= size) {
        if (size > 0) buf[0] = '\0';
        return (lc_result){ .value = (int64_t)length, .error = LC_ERR_NAMETOOLONG };
    }
    lc_bytes_copy(buf, directory, length + 1);
    return lc_ok((int64_t)length);
}

/*
 * The bytes of /proc/<pid>/stat that lc_process_start_time reads. Field 22
 * ends within the first 500 of the line whatever the process: before it
 * are the pid, of at most 7 digits, the name, of at most 63 bytes, in
 * parentheses, the state, of one letter, and 18 numbers of at most 20
 * characters each, and it is a number of at most 20 digits itself, each
 * field after a space.
 */
#define STAT_BYTES 1024

/*
 * Field 22 of the stat line text[0] to text[length - 1], which may be cut
 * short: the name ends at the line's last ')', and the fields after it are
 * one space apart, the first of them field 3. Each field before 22 has at
 * least one byte, and 22 ends at a space or a newline, within length.
 */
static lc_result start_time_field(const char *text, size_t length) {
    size_t at = length;
    for (size_t i = 0; i < length; i++)
        if (text[i] == ')') at = i + 1;
    if (at == length) return lc_err(LC_ERR_BADMSG);   /* no ')', or nothing after it */
    for (int field = 3; ; field++) {
        if (at >= length || text[at] != ' ') return lc_err(LC_ERR_BADMSG);
        size_t start = ++at;
        while (at < length && text[at] != ' ' && text[at] != '\n') at++;
        if (field == 22) {
            if (at == length) return lc_err(LC_ERR_BADMSG);   /* it may go on past what was read */
            lc_result r = lc_parse_uint64(text + start, at - start, 0, (uint64_t)INT64_MAX);
            return r.error ? lc_err(LC_ERR_BADMSG) : r;
        }
        if (at == start) return lc_err(LC_ERR_BADMSG);
    }
}

lc_result lc_process_start_time(int32_t pid) {
    if (pid < 0) return lc_err(LC_ERR_INVAL);
    char path[32];
    lc_result p = lc_proc_path(path, sizeof path, pid, "stat");
    if (p.error) return lc_err(p.error);
    lc_sysret fd = lc_kernel_open_file(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return lc_err(fd == -LC_ERR_NOENT ? LC_ERR_SRCH : (int32_t)-fd);
    char text[STAT_BYTES];
    lc_sysret n = lc_kernel_read_all((int32_t)fd, text, sizeof text);
    (void)lc_kernel_close_file((int32_t)fd);
    if (n < 0) return lc_err((int32_t)-n);   /* ESRCH, once the process is reaped, is LC_ERR_SRCH */
    return start_time_field(text, (size_t)n);
}
