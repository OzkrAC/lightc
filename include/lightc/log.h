#ifndef LIGHTC_LOG_H
#define LIGHTC_LOG_H

#include "types.h"
#include "format.h"

/*
 * Thread-safe logging, with no lock.
 *
 * Each log entry is built locally on the stack, then written with a
 * single syscall: a writev for a text line, a write for a JSON one. In an
 * O_APPEND regular file, and in a pipe when the line is at most PIPE_BUF
 * (4096) bytes, lines from other threads and processes never mix into it.
 * Only after a short write (a terminal, a socket, a full non-blocking
 * pipe, a signal) does the rest take a second write, and another line can
 * then come in between. As no lock is held, a child can log after fork.
 *
 * A message is always one line. In text mode each control byte of it,
 * below 0x20 or 0x7f, goes out as \xNN, with two lowercase hex digits, so
 * a newline in a message cannot start a line of its own, nor an ESC a
 * terminal's escape sequence; a backslash goes out as \\, so no message
 * can spell an escape, and the text reads back to the message's bytes.
 * Bytes from 0x80 up, UTF-8's, go out as they are. A message with no byte
 * to escape is written from where it is, whatever its length. A line with
 * one is built in a buffer of 1024 bytes on the stack, and one that does
 * not fit is cut after a whole escape and a whole UTF-8 sequence, and ends
 * in "..." before its newline, as LC_PRINT_LINE's does. A JSON line
 * escapes as JSON does, \n and \u001b, and is cut to 1024 bytes too,
 * staying valid JSON.
 *
 * Simple:
 *   lc_log(LC_LOG_INFO, "server started");
 *
 * Formatted (begin/commit pattern):
 *   lc_log_entry entry;
 *   lc_log_begin(&entry, LC_LOG_INFO);
 *   lc_format_add_text(&entry.fmt, "port ");
 *   lc_format_add_unsigned(&entry.fmt, 8080);
 *   lc_log_commit(&entry);
 *
 * Output:
 *   [INFO  tid:1234] server started
 *   [INFO  tid:1234] port 8080
 *
 * Do not copy the entry between begin and commit. lc_log_begin points
 * entry.fmt at entry.buffer, so a copy's fmt still points into the
 * original: text added through it goes to the original's buffer, or to
 * dead stack once the original is out of scope, and committing the copy
 * writes the copy's own buffer, which does not hold that text.
 */

typedef enum {
    LC_LOG_DEBUG,
    LC_LOG_INFO,
    LC_LOG_WARN,
    LC_LOG_ERROR
} lc_log_level;

#define LC_LOG_BUFFER_SIZE 512

/* A log entry being built. Lives on the caller's stack. */
typedef struct {
    lc_log_level level;
    lc_format    fmt;        /* format builder for the message body */
    char         buffer[LC_LOG_BUFFER_SIZE];
} lc_log_entry;

/* --- Configuration --- */

/* Set the minimum log level. Messages below this are discarded. Default: LC_LOG_DEBUG. */
void lc_log_set_level(lc_log_level min_level);

/* Set the output file descriptor. Default: STDERR (fd 2). The fd stays
 * the caller's: the log never closes it, and lc_log_reopen puts another
 * file behind it. */
void lc_log_set_output(int32_t fd);

/*
 * Reopen the log at path: open the file and put it in place of the one
 * the log fd refers to, as a daemon does once logrotate has renamed its log.
 *
 * It opens path with O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOCTTY,
 * so lines from several threads and processes never mix, and a terminal
 * never becomes the controlling one. A file it makes has mode 0600, less
 * the umask, since a log can hold what not every user of the machine may
 * read; a file that is there keeps its mode, as the one logrotate's create
 * makes does. It then dup3s the new fd over the log fd and closes the new
 * one. The log fd keeps its number and its close-on-exec flag and is never
 * closed, so a thread that logs meanwhile never writes to a closed fd, or
 * to one another open took: each line goes whole to the old file or whole
 * to the new one, as a writev that began before the dup3 holds the old
 * file until it returns. Only the tail of a line that a short write cut
 * short, written after it, can go to the new file.
 *
 * The log fd is the one lc_log_set_output gave, which stays the caller's,
 * now on the new file, or 2. With the default, 2, stderr itself becomes
 * the file, for every write to fd 2 and for the children the program
 * starts too: to keep stderr, open the first file with O_APPEND and give
 * it to lc_log_set_output. Two threads that reopen at once both succeed,
 * and the log goes on in the file of the dup3 that ran last. It takes no
 * lock, allocates nothing and writes no state of the library, so a signal
 * handler, of SIGHUP say, and the child of a raw clone can call it.
 *
 * Returns 0 in .value, or in .error the errno of the open, such as
 * LC_ERR_NOENT, LC_ERR_ACCES or LC_ERR_MFILE, or LC_ERR_INTR when a signal
 * cut short an open that waits, as one of a FIFO that no reader has opened
 * does; or LC_ERR_BADF when the log fd is not open, as after
 * lc_log_set_output(-1). The log then goes on as it was, and no file is
 * left open.
 */
[[nodiscard]] lc_result lc_log_reopen(const char *path);

/* --- Simple logging --- */

/* Log a null-terminated message. */
void lc_log(lc_log_level level, const char *message);

/* Log a message with known length. */
void lc_log_string(lc_log_level level, const char *message, size_t length);

/* --- Formatted logging (begin/commit) --- */

/* Initialize a log entry. Call this, then add content with lc_format_add_*,
 * then call lc_log_commit. The entry must be a local variable (stack-allocated). */
void lc_log_begin(lc_log_entry *entry, lc_log_level level);

/* Write the log entry as one line, with one syscall (see above), escaped
 * as lc_log's message is. An entry that lc_log_begin filtered writes
 * nothing, even if the level has been lowered since. */
void lc_log_commit(lc_log_entry *entry);

/* Check if a level would be logged (useful to skip expensive formatting). */
bool lc_log_is_enabled(lc_log_level level);

/* Log output format */
typedef enum {
    LC_LOG_FORMAT_TEXT,    /* default: [LEVEL tid:NNNN] message */
    LC_LOG_FORMAT_JSON     /* {"ts":..., "level":"...", "msg":"...", "tid":...} */
} lc_log_format;

/* Set the output format (default: LC_LOG_FORMAT_TEXT) */
void lc_log_set_format(lc_log_format format);

#endif /* LIGHTC_LOG_H */
