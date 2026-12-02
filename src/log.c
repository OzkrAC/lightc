#include <lightc/log.h>
#include <lightc/syscall.h>
#include <lightc/string.h>
#include <lightc/format.h>
#include "kernel.h"          /* struct iovec */

/* Global state */
static lc_log_level  log_min_level = LC_LOG_DEBUG;
static int32_t       log_fd = 2;  /* STDERR */
static lc_log_format log_format = LC_LOG_FORMAT_TEXT;

/* A JSON line, and a text line whose message has a byte to escape, is built
 * whole in a buffer of this many bytes on the stack, and cut to fit it. */
#define LOG_LINE_MAX 1024

static const char HEX[] = "0123456789abcdef";

static const char *level_tags[] = {
    "[DEBUG ",
    "[INFO  ",
    "[WARN  ",
    "[ERROR "
};

static const size_t level_tag_lens[] = { 7, 7, 7, 7 };

/* --- Configuration --- */

void lc_log_set_level(lc_log_level min_level) {
    log_min_level = min_level;
}

void lc_log_set_output(int32_t fd) {
    log_fd = fd;
}

void lc_log_set_format(lc_log_format format) {
    log_format = format;
}

bool lc_log_is_enabled(lc_log_level level) {
    return level >= log_min_level;
}

/*
 * Open path, then dup3 the new fd over the log fd and close the new one.
 * The log fd keeps its number throughout, so a thread that loaded it
 * before or during the call writes to a file that is open: the old one
 * until dup3 swaps the fd's file, which the kernel does in one step under
 * the fd table's lock, the new one after. A writev that began before the
 * swap holds its own reference to the old file, so it writes all of its
 * line there. log_fd is read once and never written.
 */
lc_result lc_log_reopen(const char *path) {
    int32_t fd = log_fd;

    /* The log fd must be open: a dup3 over a free number would take it
     * from whatever another thread opens next. Its close-on-exec flag is
     * kept: fd 2 stays inherited, a caller's O_CLOEXEC fd stays closed. */
    lc_sysret fd_flags = lc_kernel_fcntl(fd, F_GETFD, 0);
    if (fd_flags < 0) return lc_result_from_sysret(fd_flags);
    int32_t keep = (fd_flags & FD_CLOEXEC) ? O_CLOEXEC : 0;

    lc_sysret opened = lc_kernel_open_file(path,
        O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOCTTY, 0600);
    if (opened < 0) return lc_result_from_sysret(opened);
    int32_t new_fd = (int32_t)opened;

    if (new_fd == fd) {
        /* The log fd was closed after the check and the open took its
         * number: the new file is in place already. dup3 would refuse
         * the same number, and closing it would close the log. */
        if (keep == 0) (void)lc_kernel_fcntl(fd, F_SETFD, 0);
        return lc_ok(0);
    }
    lc_sysret swapped = lc_kernel_duplicate_fd(new_fd, fd, keep);
    (void)lc_kernel_close_file(new_fd);
    if (swapped < 0) return lc_result_from_sysret(swapped);
    return lc_ok(0);
}

static const char *level_names[] = {
    "DEBUG", "INFO", "WARN", "ERROR"
};

static const size_t level_name_lens[] = { 5, 4, 4, 5 };

/*
 * Build the log prefix into a buffer:
 *   [LEVEL tid:NNNN]
 * Returns the length written.
 */
static size_t build_prefix(char *buf, size_t buf_size, lc_log_level level) {
    lc_format fmt = lc_format_start(buf, buf_size);
    lc_format_add_string(&fmt, level_tags[level], level_tag_lens[level]);
    lc_format_add_text(&fmt, "tid:");
    lc_format_add_unsigned(&fmt, (uint64_t)(uint32_t)lc_kernel_get_thread_id());
    lc_format_add_text(&fmt, "] ");
    lc_format_finish(&fmt);
    return lc_format_length(&fmt);
}

/*
 * A message cut before msg[i] must not end on part of a UTF-8 sequence:
 * when msg[i] continues one, the number of bytes of it before i, at most
 * three continuation bytes and their lead byte, else 0. Both formats copy
 * bytes from 0x80 up one for one, so those are the last bytes the line
 * holds, and the caller takes them back off.
 */
static size_t utf8_partial(const char *msg, size_t i) {
    if (((uint8_t)msg[i] & 0xC0) != 0x80) return 0;
    size_t start = i;
    while (start > 0 && i - start < 3 && ((uint8_t)msg[start - 1] & 0xC0) == 0x80) start--;
    if (start > 0 && (uint8_t)msg[start - 1] >= 0xC0) start--;
    if (start < i && ((uint8_t)msg[start] & 0xC0) == 0xC0) return i - start;
    return 0;
}

/*
 * Add a JSON-escaped version of the message to the format builder.
 * Escapes " \ \n \r \t specially, and every other control byte (< 0x20) as
 * \u00XX — a raw control byte would make the line invalid JSON. Stops early
 * once `soft_limit` bytes have been used, and never emits a partial escape, so
 * the caller can always append the closing `"}` and newline and stay valid.
 * Nor does it end on part of a UTF-8 sequence, which JSON's UTF-8 does not
 * allow: when it stops inside one, it drops the bytes of it already added.
 */
static void format_add_json_escaped(lc_format *fmt, const char *msg, size_t len,
                                    size_t soft_limit) {
    for (size_t i = 0; i < len; i++) {
        /* An escape is at most 6 bytes (\u00XX); stop if it would not leave room
         * under the soft limit, so the fixed closing always fits afterwards. */
        if (fmt->used + 6 > soft_limit) {
            size_t partial = utf8_partial(msg, i);
            if (fmt->used >= partial) fmt->used -= partial;
            break;
        }
        char c = msg[i];
        switch (c) {
        case '"':  lc_format_add_string(fmt, "\\\"", 2); break;
        case '\\': lc_format_add_string(fmt, "\\\\", 2); break;
        case '\n': lc_format_add_string(fmt, "\\n", 2); break;
        case '\r': lc_format_add_string(fmt, "\\r", 2); break;
        case '\t': lc_format_add_string(fmt, "\\t", 2); break;
        default:
            if ((uint8_t)c < 0x20) {
                char esc[6] = { '\\', 'u', '0', '0', HEX[((uint8_t)c >> 4) & 0xF], HEX[(uint8_t)c & 0xF] };
                lc_format_add_string(fmt, esc, 6);
            } else {
                lc_format_add_char(fmt, c);
            }
            break;
        }
    }
}

/*
 * Write a JSON-formatted log line, built whole in one buffer, with one
 * write: lc_kernel_write_all writes the rest only after a short write.
 * {"ts":<seconds>,"level":"...","msg":"...","tid":<tid>}
 */
static void write_json_line(lc_log_level level, const char *message, size_t msg_len) {
    char buf[LOG_LINE_MAX];
    lc_format fmt = lc_format_start(buf, sizeof(buf));

    /* Get timestamp: 0 when the clock cannot be read, as lc_time_now gives,
     * rather than what the stack held */
    lc_timespec ts = {0};
    if (lc_kernel_get_clock(LC_CLOCK_REALTIME, &ts) < 0) ts.seconds = 0;

    /* Build JSON */
    lc_format_add_text(&fmt, "{\"ts\":");
    lc_format_add_signed(&fmt, ts.seconds);
    lc_format_add_text(&fmt, ",\"level\":\"");
    lc_format_add_string(&fmt, level_names[level], level_name_lens[level]);
    lc_format_add_text(&fmt, "\",\"msg\":\"");
    /* Reserve the tail so the closing `","tid":<n>}` + newline always fits and
     * the line stays valid JSON even when the message is longer than the buffer. */
    format_add_json_escaped(&fmt, message, msg_len,
                            fmt.capacity > 40 ? fmt.capacity - 40 : 0);
    lc_format_add_text(&fmt, "\",\"tid\":");
    lc_format_add_unsigned(&fmt, (uint64_t)(uint32_t)lc_kernel_get_thread_id());
    lc_format_add_text(&fmt, "}\n");

    lc_format_finish(&fmt);
    lc_kernel_write_all(log_fd, buf, lc_format_length(&fmt));
}

/*
 * Write the parts of a line to fd with one writev, with no lock. Linux
 * does not mix another thread's or process's bytes into a pipe write of
 * at most PIPE_BUF bytes, or into a write to an O_APPEND regular file. A
 * short write (a terminal, a socket, a full non-blocking pipe, a signal)
 * leaves a tail, written after it, and another line can come in between.
 * An error, or a writev that writes nothing, drops the line.
 */
static void write_parts(int32_t fd, struct iovec *line, size_t parts) {
    lc_sysret written;
    do {
        written = lc_syscall3(SYS_writev, fd, (int64_t)line, (int64_t)parts);
    } while (written == -LC_ERR_INTR);
    if (written <= 0) return;

    /* After a short write, write the rest of the part it stopped in and the
     * parts after it, and stop at the first that does not go out whole. */
    size_t done = (size_t)written;
    for (size_t i = 0; i < parts; i++) {
        if (done >= line[i].iov_len) {
            done -= line[i].iov_len;
            continue;
        }
        size_t rest = line[i].iov_len - done;
        if (lc_kernel_write_all(fd, (const char *)line[i].iov_base + done, rest)
            != (lc_sysret)rest)
            return;
        done = 0;
    }
}

/*
 * The bytes a text line holds for message byte c: 4 for a control byte,
 * below 0x20 or 0x7f, as \xNN, so that no newline ends the line early and
 * no ESC starts a terminal's escape sequence; 2 for a backslash, as \\, so
 * that a message cannot spell an escape; and 1 for any other byte, which
 * goes out as it is, as UTF-8's bytes from 0x80 up do.
 */
static size_t text_size(uint8_t c) {
    if (c < 0x20 || c == 0x7f) return 4;
    return c == '\\' ? 2 : 1;
}

/*
 * The index of the first byte of the message that text_size grows, or
 * length when none does. It tests 8 bytes at a time first, as a word: the
 * word has a byte below 0x20 exactly when (word - 0x20 in each byte) &
 * ~word has a top bit set, and a byte equal to 0x7f or to a backslash
 * exactly when the word XORed with that byte in each byte has a zero
 * byte, found the same way with 0x01. Then it finds the byte one at a time.
 */
static size_t first_to_escape(const char *message, size_t length) {
    const uint64_t ones = 0x0101010101010101u, tops = 0x8080808080808080u;
    size_t i = 0;
    for (; i + 8 <= length; i += 8) {
        uint64_t word;
        __builtin_memcpy(&word, message + i, sizeof word);
        uint64_t del = word ^ (ones * 0x7f);
        uint64_t backslash = word ^ (ones * '\\');
        uint64_t found = ((word - ones * 0x20) & ~word) |
                         ((del - ones) & ~del) |
                         ((backslash - ones) & ~backslash);
        if (found & tops) break;
    }
    for (; i < length; i++)
        if (text_size((uint8_t)message[i]) != 1) return i;
    return length;
}

/*
 * Write a text line whose message has a byte to escape, escaping it as the
 * line is built, in one buffer of LOG_LINE_MAX bytes, prefix and newline
 * with it, and written with one writev. A line that does not fit is cut at
 * a whole escape and a whole UTF-8 sequence and ends in "..." before its
 * newline, as LC_PRINT_LINE's does. Not inlined, so that a line with
 * nothing to escape does not take the buffer's stack.
 */
[[gnu::noinline]]
static void write_escaped_text_line(int32_t fd, lc_log_level level,
                                    const char *message, size_t length) {
    char line[LOG_LINE_MAX];
    size_t used = build_prefix(line, sizeof line, level);

    /* Does the whole message fit, with its newline? Count no further than
     * the room, so a long message costs no more than the buffer. */
    size_t room = sizeof line - 1 - used;
    size_t need = 0;
    for (size_t i = 0; i < length && need <= room; i++)
        need += text_size((uint8_t)message[i]);
    size_t end = need > room ? sizeof line - 4 : sizeof line - 1;

    size_t i = 0;
    for (; i < length; i++) {
        uint8_t c = (uint8_t)message[i];
        size_t n = text_size(c);
        if (used + n > end) break;
        if (n == 4) {
            line[used]     = '\\';
            line[used + 1] = 'x';
            line[used + 2] = HEX[c >> 4];
            line[used + 3] = HEX[c & 0xF];
        } else if (n == 2) {
            line[used]     = '\\';
            line[used + 1] = '\\';
        } else {
            line[used] = (char)c;
        }
        used += n;
    }
    if (i < length) {
        used -= utf8_partial(message, i);
        line[used++] = '.';
        line[used++] = '.';
        line[used++] = '.';
    }
    line[used++] = '\n';

    struct iovec whole[] = { { line, used } };
    write_parts(fd, whole, 1);
}

/*
 * Write a complete log line: prefix, message and newline in one writev.
 * A message with no byte to escape, the usual one, goes out from where it
 * is, whatever its length; one with a byte to escape is built in a buffer.
 */
static void write_log_line(lc_log_level level, const char *message, size_t msg_len) {
    if (log_format == LC_LOG_FORMAT_JSON) {
        write_json_line(level, message, msg_len);
        return;
    }

    int32_t fd = log_fd;     /* the tail goes where the line went */
    if (first_to_escape(message, msg_len) < msg_len) {
        write_escaped_text_line(fd, level, message, msg_len);
        return;
    }

    /* Build prefix on the stack */
    char prefix[48];
    size_t prefix_len = build_prefix(prefix, sizeof(prefix), level);

    struct iovec line[] = {
        { prefix, prefix_len }, { message, msg_len }, { "\n", 1 },
    };
    write_parts(fd, line, sizeof(line) / sizeof(line[0]));
}

/* --- Simple logging --- */

void lc_log(lc_log_level level, const char *message) {
    if (level < log_min_level) return;
    lc_log_string(level, message, lc_string_length(message));
}

void lc_log_string(lc_log_level level, const char *message, size_t length) {
    if (level < log_min_level) return;
    write_log_line(level, message, length);
}

/* --- Formatted logging --- */

void lc_log_begin(lc_log_entry *entry, lc_log_level level) {
    entry->level = level;
    if (level < log_min_level) {
        entry->fmt = lc_format_start(entry->buffer, 0);
    } else {
        entry->fmt = lc_format_start(entry->buffer, LC_LOG_BUFFER_SIZE);
    }
}

void lc_log_commit(lc_log_entry *entry) {
    /* lc_log_begin filtered the entry: its zero-length builder has a NULL
     * buffer and stored nothing, so write nothing, even if the level has
     * been lowered since. */
    if (entry->fmt.buffer == NULL || entry->level < log_min_level) return;

    lc_format_finish(&entry->fmt);
    write_log_line(entry->level, entry->buffer, lc_format_length(&entry->fmt));
}
