/*
 * fuzz_readline — lc_reader against its input split by hand.
 *
 * The input chooses a stream, a pipe or a memfd, the size of the reader's
 * buffer, and a list of operations, which write pieces of the input to the
 * stream and read it back with the reader in between:
 *
 *   WRITE       write a piece of up to 255 bytes of the input: to the
 *               pipe, whose ends are both non-blocking, so a full pipe
 *               takes part of it or none; to the memfd at its end, with
 *               pwrite, so the reader's offset stays where it is
 *   READ_LINE   lc_reader_read_line into a buffer of 0 to 80 bytes, or
 *               4096
 *   READ_BYTE   lc_reader_read_byte
 *   READ_BYTES  lc_reader_read_bytes of 0 to 300 bytes
 *   IS_END      lc_reader_is_end
 *   CLOSE       close the pipe's write end; nothing more is written
 *
 * At the end of the input the pipe's write end is closed, and the reader
 * reads lines until it has none. Every buffer is allocated at its exact
 * size, so ASan stops a write past one, and reads of the fd go through
 * glibc's read, which ASan checks too (tests/fuzz/shim.c).
 *
 * The oracle is the bytes written so far, S, and the number p of them the
 * reader has given back, by the rules of <lightc/io.h>. A read that wants
 * a byte gets S[p] when p < |S|. When there is none, a pipe whose write
 * end is open gives LC_ERR_AGAIN, which ends no stream, and a closed pipe
 * or the memfd the end of the stream, which lasts: the reader reads no
 * more, so bytes written after it never come. Then:
 *
 *   - lc_reader_read_line with no byte there returns -1, and puts a NUL
 *     in the buffer when it has room for one; with a buffer of 0 bytes it
 *     returns -1 and touches nothing. Otherwise the line is the bytes up to
 *     the first '\n', which it takes too, or up to the last byte there:
 *     the input split at its newlines. It stores the first buf_size - 1
 *     bytes of the line, at most, and a NUL after them, and returns how
 *     many it stored. A line cut short by LC_ERR_AGAIN returns what came,
 *     and the next call the rest, as a line of its own.
 *   - lc_reader_read_byte gives S[p] or -1; lc_reader_read_bytes the bytes
 *     there, up to its count, stopping at the first that is not.
 *   - After each call that wanted a byte, the reader's error is 0 when it
 *     got one, LC_ERR_AGAIN when an open pipe had none, and 0 with
 *     lc_reader_is_end true at the end of the stream; a call that wanted
 *     none, as one with a buffer or count of 0, changes nothing.
 *
 * It allows no difference from those rules.
 *
 * Input, read with tests/fuzz/fuzz.h: a byte whose low bit chooses the
 * pipe (0) or the memfd (1); 2 bytes, the size of the reader's buffer,
 * modulo 513, where 0 is lc_reader_create's default of 4096; then
 * operations until the input ends, each a byte whose value modulo
 * READ_KINDS is its kind, then its arguments, as the code below reads
 * them. tests/fuzz/seeds.sh writes inputs of this form.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <lightc/io.h>

#include "fuzz.h"

#define TARGET "fuzz_readline"

#define MAX_OPS 4000
#define MAX_STREAM (1 << 18)
#define BIG_LINE 4096

enum kind { READ_WRITE, READ_LINE, READ_BYTE, READ_BYTES, READ_IS_END, READ_CLOSE, READ_KINDS };

/* --- The oracle --- */

static uint8_t stream[MAX_STREAM];
static size_t written;    /* |S| */
static size_t given;      /* p */
static bool pipe_mode;
static bool closed;       /* the write end is closed, or no more is written */
static bool ended;        /* the reader has seen the end of the stream */
static int32_t error;     /* the reader's error, by the rules */

/* A byte that a read wants: S[p], or -1 when there is none. */
static int model_next(void) {
    if (ended) return -1;
    if (given < written) {
        error = 0;
        return stream[given++];
    }
    if (pipe_mode && !closed) {
        error = LC_ERR_AGAIN;
    } else {
        ended = true;
        error = 0;
    }
    return -1;
}

/* What lc_reader_read_line returns, and the bytes it stores, in line. */
static int64_t model_read_line(uint8_t *line, size_t buf_size) {
    if (buf_size == 0) return -1;
    size_t length = 0, stored = 0;
    for (;;) {
        int byte = model_next();
        if (byte < 0) {
            if (length == 0) return -1;
            break;
        }
        length++;
        if (byte == '\n') break;
        if (stored < buf_size - 1) line[stored++] = (uint8_t)byte;
    }
    return (int64_t)stored;
}

/* --- Checks --- */

static void check_state(const lc_reader *reader, const char *after) {
    if (reader->error != error || lc_reader_is_end(reader) != ended)
        fuzz_fail(TARGET, "after %s: error %" PRId32 " and end %d, where the rules give %" PRId32 " and %d",
                  after, reader->error, lc_reader_is_end(reader), error, ended);
}

static void read_line(lc_reader *reader, size_t buf_size) {
    char *buf = malloc(buf_size);
    if (buf == NULL && buf_size > 0) abort();
    if (buf_size > 0) buf[0] = 'x';
    size_t at = given;
    static uint8_t line[BIG_LINE];
    int64_t want = model_read_line(line, buf_size);
    int64_t got = lc_reader_read_line(reader, buf, buf_size);
    bool ok = got == want;
    if (ok && want >= 0) ok = memcmp(buf, line, (size_t)want) == 0 && buf[want] == '\0';
    if (ok && want < 0 && buf_size > 0) ok = buf[0] == '\0';
    if (!ok) {
        fuzz_report(TARGET, "lc_reader_read_line into %zu bytes at byte %zu of %zu returned %" PRId64 ", where the rules give %" PRId64,
                    buf_size, at, written, got, want);
        if (got >= 0 && (size_t)got < buf_size) fuzz_print_bytes("lightc", buf, (size_t)got);
        if (want >= 0) fuzz_print_bytes("rules", line, (size_t)want);
        fuzz_print_bytes("stream from there", stream + at, written - at < 80 ? written - at : 80);
        fuzz_abort();
    }
    free(buf);
    check_state(reader, "lc_reader_read_line");
}

static void read_byte(lc_reader *reader) {
    size_t at = given;
    int want = model_next();
    int32_t got = lc_reader_read_byte(reader);
    if (got != want)
        fuzz_fail(TARGET, "lc_reader_read_byte at byte %zu of %zu gave %" PRId32 ", not %d", at, written, got, want);
    check_state(reader, "lc_reader_read_byte");
}

static void read_bytes(lc_reader *reader, size_t count) {
    uint8_t *buf = malloc(count);
    if (buf == NULL && count > 0) abort();
    size_t at = given, want = 0;
    for (; want < count; want++)
        if (model_next() < 0) break;
    size_t got = lc_reader_read_bytes(reader, buf, count);
    if (got != want || memcmp(buf, stream + at, want) != 0) {
        fuzz_report(TARGET, "lc_reader_read_bytes of %zu at byte %zu of %zu gave %zu, not %zu",
                    count, at, written, got, want);
        fuzz_print_bytes("lightc", buf, got < count ? got : count);
        fuzz_print_bytes("stream", stream + at, want);
        fuzz_abort();
    }
    free(buf);
    check_state(reader, "lc_reader_read_bytes");
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    fuzz_input in = fuzz_input_of(data, size);
    pipe_mode = (fuzz_take_u8(&in) & 1) == 0;
    size_t capacity = (size_t)fuzz_take_upto(&in, 512);
    written = given = 0;
    closed = ended = false;
    error = 0;

    int read_fd, write_fd = -1;
    if (pipe_mode) {
        int fds[2];
        if (pipe2(fds, O_NONBLOCK | O_CLOEXEC) != 0) abort();
        read_fd = fds[0];
        write_fd = fds[1];
    } else {
        read_fd = memfd_create("fuzz_readline", MFD_CLOEXEC);
        if (read_fd < 0) abort();
    }
    lc_reader reader = lc_reader_create(read_fd, capacity);
    if (reader.buffer == NULL) abort();

    for (size_t op = 0; op < MAX_OPS && !fuzz_is_done(&in); op++) {
        switch ((enum kind)(fuzz_take_u8(&in) % READ_KINDS)) {
        case READ_WRITE: {
            size_t got;
            const uint8_t *piece = fuzz_take_bytes(&in, fuzz_take_u8(&in), &got);
            if (closed || got > MAX_STREAM - written) break;
            ssize_t n = pipe_mode ? write(write_fd, piece, got) : pwrite(read_fd, piece, got, (off_t)written);
            if (n < 0 && errno != EAGAIN) abort();
            if (n > 0) {
                memcpy(stream + written, piece, (size_t)n);
                written += (size_t)n;
            }
            break;
        }
        case READ_LINE: {
            uint8_t spec = fuzz_take_u8(&in);
            read_line(&reader, spec == 255 ? BIG_LINE : spec % 81);
            break;
        }
        case READ_BYTE:
            read_byte(&reader);
            break;
        case READ_BYTES:
            read_bytes(&reader, (size_t)fuzz_take_upto(&in, 300));
            break;
        case READ_IS_END:
            check_state(&reader, "lc_reader_is_end");
            break;
        case READ_CLOSE:
            if (write_fd >= 0) {
                close(write_fd);
                write_fd = -1;
            }
            closed = true;
            break;
        case READ_KINDS:
            break;
        }
    }

    /* The rest, line by line, to the end of the stream. */
    if (write_fd >= 0) close(write_fd);
    closed = true;
    while (!ended) read_line(&reader, BIG_LINE);
    check_state(&reader, "the last line");

    lc_reader_destroy(&reader);
    close(read_fd);
    return 0;
}
