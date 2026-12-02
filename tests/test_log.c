/*
 * test_log.c — tests for lightc logging module.
 */

#include "test.h"
#include <lightc/format.h>
#include <lightc/heap.h>
#include <lightc/io.h>
#include <lightc/log.h>
#include <lightc/signal.h>
#include <lightc/syscall.h>
#include <lightc/string.h>
#include <lightc/thread.h>
#include <lightc/time.h>
#include <stdatomic.h>

/* ===== Helper: create pipe and redirect log output ===== */

static void setup_log_pipe(int32_t fds[2]) {
    lc_sysret r = lc_kernel_create_pipe(fds, O_NONBLOCK);
    /* fds[0] = read end, fds[1] = write end */
    (void)r;
    lc_log_set_output(fds[1]);
}

static void teardown_log_pipe(int32_t fds[2]) {
    lc_log_set_output(2); /* restore stderr */
    lc_kernel_close_file(fds[0]);
    lc_kernel_close_file(fds[1]);
}

/*
 * Read whatever is available from the pipe into buf.
 * Returns the number of bytes read.
 */
static size_t drain_pipe(int32_t read_fd, char *buf, size_t buf_size) {
    size_t total = 0;
    while (total < buf_size) {
        lc_sysret n = lc_kernel_read_bytes(read_fd, buf + total, buf_size - total);
        if (n <= 0) break;
        total += (size_t)n;
    }
    return total;
}

/* ===== lc_log_is_enabled / lc_log_set_level ===== */

static void test_log_set_level(void) {
    /* Set level to WARN */
    lc_log_set_level(LC_LOG_WARN);

    TEST_ASSERT(!lc_log_is_enabled(LC_LOG_DEBUG));
    TEST_ASSERT(!lc_log_is_enabled(LC_LOG_INFO));
    TEST_ASSERT(lc_log_is_enabled(LC_LOG_WARN));
    TEST_ASSERT(lc_log_is_enabled(LC_LOG_ERROR));

    /* Set level to DEBUG — everything enabled */
    lc_log_set_level(LC_LOG_DEBUG);

    TEST_ASSERT(lc_log_is_enabled(LC_LOG_DEBUG));
    TEST_ASSERT(lc_log_is_enabled(LC_LOG_INFO));
    TEST_ASSERT(lc_log_is_enabled(LC_LOG_WARN));
    TEST_ASSERT(lc_log_is_enabled(LC_LOG_ERROR));

    /* Set level to ERROR — only ERROR enabled */
    lc_log_set_level(LC_LOG_ERROR);

    TEST_ASSERT(!lc_log_is_enabled(LC_LOG_DEBUG));
    TEST_ASSERT(!lc_log_is_enabled(LC_LOG_INFO));
    TEST_ASSERT(!lc_log_is_enabled(LC_LOG_WARN));
    TEST_ASSERT(lc_log_is_enabled(LC_LOG_ERROR));

    /* Restore default */
    lc_log_set_level(LC_LOG_DEBUG);
}

/* ===== Level filtering: below-level messages produce no output ===== */

static void test_log_level_filtering(void) {
    int32_t fds[2];
    setup_log_pipe(fds);

    /* Set level to WARN */
    lc_log_set_level(LC_LOG_WARN);
    lc_log_set_format(LC_LOG_FORMAT_TEXT);

    /* DEBUG and INFO should be suppressed */
    lc_log(LC_LOG_DEBUG, "debug message");
    lc_log(LC_LOG_INFO, "info message");

    char buf[512];
    size_t n = drain_pipe(fds[0], buf, sizeof(buf));
    TEST_ASSERT_EQ(n, (size_t)0);

    /* WARN and ERROR should produce output */
    lc_log(LC_LOG_WARN, "warn message");
    lc_log(LC_LOG_ERROR, "error message");

    n = drain_pipe(fds[0], buf, sizeof(buf));
    TEST_ASSERT(n > 0);

    /* Verify WARN output present */
    TEST_ASSERT(lc_string_contains(buf, n, "warn message", 12));

    /* Verify ERROR output present */
    TEST_ASSERT(lc_string_contains(buf, n, "error message", 13));

    /* Restore default */
    lc_log_set_level(LC_LOG_DEBUG);
    teardown_log_pipe(fds);
}

/* ===== Text format contains expected markers ===== */

static void test_log_text_format(void) {
    int32_t fds[2];
    setup_log_pipe(fds);

    lc_log_set_level(LC_LOG_DEBUG);
    lc_log_set_format(LC_LOG_FORMAT_TEXT);

    lc_log(LC_LOG_INFO, "server started");

    char buf[512];
    size_t n = drain_pipe(fds[0], buf, sizeof(buf));
    TEST_ASSERT(n > 0);

    /* Should contain the level tag */
    TEST_ASSERT(lc_string_contains(buf, n, "[INFO", 5));

    /* Should contain the message text */
    TEST_ASSERT(lc_string_contains(buf, n, "server started", 14));

    /* Should contain tid: marker */
    TEST_ASSERT(lc_string_contains(buf, n, "tid:", 4));

    teardown_log_pipe(fds);
}

/* ===== JSON format contains expected fields ===== */

static void test_log_json_format(void) {
    int32_t fds[2];
    setup_log_pipe(fds);

    lc_log_set_level(LC_LOG_DEBUG);
    lc_log_set_format(LC_LOG_FORMAT_JSON);

    lc_log(LC_LOG_INFO, "json test msg");

    char buf[1024];
    size_t n = drain_pipe(fds[0], buf, sizeof(buf));
    TEST_ASSERT(n > 0);

    /* Should contain level field */
    TEST_ASSERT(lc_string_contains(buf, n, "\"level\":\"INFO\"", 14));

    /* Should contain the message field */
    TEST_ASSERT(lc_string_contains(buf, n, "\"msg\":\"json test msg\"", 21));

    /* Should contain ts field */
    TEST_ASSERT(lc_string_contains(buf, n, "\"ts\":", 5));

    /* Should contain tid field */
    TEST_ASSERT(lc_string_contains(buf, n, "\"tid\":", 6));

    /* Restore text format */
    lc_log_set_format(LC_LOG_FORMAT_TEXT);
    teardown_log_pipe(fds);
}

/* ===== A short write: the rest of the line follows, or the line stops ===== */

/* Longer than a pipe holds: 16 pages by default, 1 MiB with 64 KiB pages. */
#define LONG_MESSAGE (2u << 20)

static char    long_message[LONG_MESSAGE];
static char    long_output[LONG_MESSAGE + 64];
static size_t  long_output_length;
static int32_t long_pipe[2];
static bool    reader_blocked_signal;
static volatile int32_t short_write_signals;

static void short_write_handler(int signo) { (void)signo; short_write_signals++; }

static void fill_long_message(void) {
    for (size_t i = 0; i < LONG_MESSAGE; i++) long_message[i] = (char)('a' + i % 26);
}

/* Length of the "[INFO  tid:<tid>] " prefix that out starts with, or 0. */
static size_t info_prefix_length(const char *out, size_t length) {
    if (!lc_string_starts_with(out, length, "[INFO  tid:", 11)) return 0;
    for (size_t i = 11; i + 1 < length; i++)
        if (out[i] == ']' && out[i + 1] == ' ') return i + 2;
    return 0;
}

/*
 * Once it has read the first byte of the line, the main thread is in its
 * writev, which cannot finish while nothing reads: the line is longer than
 * the pipe holds. This thread blocks SIGUSR1, so the SIGUSR1 it then sends
 * goes to the main thread and cuts the writev short. It reads the rest
 * until the write end is closed.
 */
static int32_t read_long_line(void *arg) {
    (void)arg;
    reader_blocked_signal = lc_is_ok(lc_signal_block(SIGUSR1));
    lc_sysret n = lc_kernel_read_retry(long_pipe[0], long_output, 1);
    if (n != 1) return 1;
    long_output_length = 1;
    if (reader_blocked_signal)
        (void)lc_kernel_send_signal(lc_kernel_get_process_id(), SIGUSR1);
    for (;;) {
        n = lc_kernel_read_retry(long_pipe[0], long_output + long_output_length,
                                 sizeof(long_output) - long_output_length);
        if (n <= 0) return 0;
        long_output_length += (size_t)n;
    }
}

/* A signal cuts the writev of a line short: the rest must follow, and the
 * line come out whole. */
static void test_log_short_write_finishes_line(void) {
    fill_long_message();
    TEST_REQUIRE_EQ(lc_kernel_create_pipe(long_pipe, O_CLOEXEC), 0);
    short_write_signals = 0;
    TEST_REQUIRE_OK(lc_signal_handle(SIGUSR1, short_write_handler));
    lc_log_set_level(LC_LOG_DEBUG);
    lc_log_set_format(LC_LOG_FORMAT_TEXT);
    lc_log_set_output(long_pipe[1]);

    lc_thread reader;
    TEST_REQUIRE_OK(lc_thread_create(&reader, read_long_line, NULL));
    lc_log_string(LC_LOG_INFO, long_message, LONG_MESSAGE);
    lc_log_set_output(2);
    lc_kernel_close_file(long_pipe[1]);     /* the reader reads end of file */
    lc_thread_join(&reader);
    lc_kernel_close_file(long_pipe[0]);
    TEST_ASSERT_OK(lc_signal_reset(SIGUSR1));

    TEST_ASSERT(reader_blocked_signal);
    TEST_ASSERT_EQ(short_write_signals, 1);  /* the signal came during the writev */
    size_t prefix = info_prefix_length(long_output, long_output_length);
    TEST_ASSERT(prefix > 0);
    TEST_ASSERT_EQ(long_output_length, prefix + LONG_MESSAGE + 1);
    if (prefix > 0 && long_output_length == prefix + LONG_MESSAGE + 1) {
        TEST_ASSERT_EQ(lc_bytes_compare(long_output + prefix, long_message, LONG_MESSAGE), 0);
        TEST_ASSERT_EQ(long_output[long_output_length - 1], '\n');
    }
}

/* On a non-blocking pipe the writev stops once the pipe is full, and the
 * write of the rest fails at once. The line stops there, with no newline,
 * and the next line, which the pipe cannot take, is dropped. */
static void test_log_short_write_error_stops_line(void) {
    fill_long_message();
    int32_t fds[2];
    setup_log_pipe(fds);
    lc_log_set_level(LC_LOG_DEBUG);
    lc_log_set_format(LC_LOG_FORMAT_TEXT);

    lc_log_string(LC_LOG_INFO, long_message, LONG_MESSAGE);
    lc_log(LC_LOG_INFO, "next");

    size_t n = drain_pipe(fds[0], long_output, sizeof(long_output));
    teardown_log_pipe(fds);

    size_t prefix = info_prefix_length(long_output, n);
    TEST_ASSERT(prefix > 0);
    TEST_ASSERT(n > prefix && n < prefix + LONG_MESSAGE);
    if (prefix > 0 && n > prefix && n < prefix + LONG_MESSAGE)  /* the message's start */
        TEST_ASSERT_EQ(lc_bytes_compare(long_output + prefix, long_message, n - prefix), 0);
}

/* ===== main ===== */

/* Control bytes (< 0x20) must be escaped as \u00XX so the JSON stays valid, and
 * the line must still end with a well-formed "}\n". */
static void test_log_json_control_escape(void) {
    int32_t fds[2];
    setup_log_pipe(fds);
    lc_log_set_level(LC_LOG_DEBUG);
    lc_log_set_format(LC_LOG_FORMAT_JSON);

    lc_log_string(LC_LOG_INFO, "a\x01\x1fz", 4);   /* 0x01 and 0x1f are control bytes */

    char buf[1024];
    size_t n = drain_pipe(fds[0], buf, sizeof(buf));
    TEST_ASSERT(n >= 2);
    TEST_ASSERT(lc_string_contains(buf, n, "\\u0001", 6));
    TEST_ASSERT(lc_string_contains(buf, n, "\\u001f", 6));
    TEST_ASSERT_EQ(buf[n - 1], '\n');              /* well-formed line ending */
    TEST_ASSERT_EQ(buf[n - 2], '}');

    lc_log_set_format(LC_LOG_FORMAT_TEXT);
    teardown_log_pipe(fds);
}

/* ===== Text mode: a message is one line ===== */

/* The text of a message in a text line: \xNN for a control byte, \\ for a
 * backslash, every other byte as it is. Returns its length; out holds it
 * when out_size allows. */
static size_t escape_reference(const char *msg, size_t length, char *out, size_t out_size) {
    static const char hex[] = "0123456789abcdef";
    size_t n = 0;
    for (size_t i = 0; i < length; i++) {
        uint8_t c = (uint8_t)msg[i];
        char token[4];
        size_t size;
        if (c < 0x20 || c == 0x7f) {
            token[0] = '\\'; token[1] = 'x'; token[2] = hex[c >> 4]; token[3] = hex[c & 0xf];
            size = 4;
        } else if (c == '\\') {
            token[0] = '\\'; token[1] = '\\';
            size = 2;
        } else {
            token[0] = (char)c;
            size = 1;
        }
        for (size_t k = 0; k < size; k++, n++)
            if (n < out_size) out[n] = token[k];
    }
    return n;
}

static size_t count_byte(const char *text, size_t length, char byte) {
    size_t n = 0;
    for (size_t i = 0; i < length; i++)
        if (text[i] == byte) n++;
    return n;
}

/* The line in out, of n bytes, is "[INFO  tid:<tid>] ", body and a newline. */
static bool is_info_line(const char *out, size_t n, const char *body, size_t body_length) {
    size_t prefix = info_prefix_length(out, n);
    return prefix > 0 && n == prefix + body_length + 1 && out[n - 1] == '\n' &&
           lc_bytes_compare(out + prefix, body, body_length) == 0;
}

/* A newline in a message must not start a line of its own, through
 * lc_log, lc_log_string and an entry's builder alike. */
static void test_log_text_newline_stays_one_line(void) {
    int32_t fds[2];
    setup_log_pipe(fds);
    lc_log_set_level(LC_LOG_DEBUG);
    lc_log_set_format(LC_LOG_FORMAT_TEXT);
    char buf[512];

    lc_log(LC_LOG_INFO, "user bob\n[ERROR tid:1] forged");
    size_t n = drain_pipe(fds[0], buf, sizeof(buf));
    TEST_ASSERT_EQ(count_byte(buf, n, '\n'), (size_t)1);
    TEST_ASSERT(is_info_line(buf, n, "user bob\\x0a[ERROR tid:1] forged", 32));

    lc_log_string(LC_LOG_INFO, "a\r\nb", 4);
    n = drain_pipe(fds[0], buf, sizeof(buf));
    TEST_ASSERT_EQ(count_byte(buf, n, '\n'), (size_t)1);
    TEST_ASSERT(is_info_line(buf, n, "a\\x0d\\x0ab", 10));

    lc_log_entry entry;
    lc_log_begin(&entry, LC_LOG_INFO);
    LC_FORMAT_ADD(&entry.fmt, "port ", 8080, "\n", "next");
    lc_log_commit(&entry);
    n = drain_pipe(fds[0], buf, sizeof(buf));
    TEST_ASSERT_EQ(count_byte(buf, n, '\n'), (size_t)1);
    TEST_ASSERT(is_info_line(buf, n, "port 8080\\x0anext", 17));

    teardown_log_pipe(fds);
}

/* Every byte, 0 to 255: the 33 control bytes as \xNN, the backslash as \\,
 * the rest, UTF-8's bytes from 0x80 up among them, as they are. */
static void test_log_text_escapes_controls_and_backslash(void) {
    int32_t fds[2];
    setup_log_pipe(fds);
    lc_log_set_level(LC_LOG_DEBUG);
    lc_log_set_format(LC_LOG_FORMAT_TEXT);

    char message[256];
    for (size_t i = 0; i < sizeof(message); i++) message[i] = (char)i;
    char expected[512];
    size_t expected_length = escape_reference(message, sizeof(message), expected, sizeof(expected));
    TEST_ASSERT_EQ(expected_length, (size_t)(33 * 4 + 2 + 222));

    lc_log_string(LC_LOG_INFO, message, sizeof(message));
    char buf[1024];
    size_t n = drain_pipe(fds[0], buf, sizeof(buf));
    TEST_ASSERT_EQ(count_byte(buf, n, '\n'), (size_t)1);
    TEST_ASSERT(is_info_line(buf, n, expected, expected_length));
    TEST_ASSERT(lc_string_contains(buf, n, "\\x1b", 4));      /* ESC */
    TEST_ASSERT(lc_string_contains(buf, n, "\\x7f", 4));      /* DEL */
    TEST_ASSERT(lc_string_contains(buf, n, "[\\\\]", 4));     /* 0x5b 0x5c 0x5d */

    /* A message that spells an escape reads back as what it was. */
    lc_log(LC_LOG_INFO, "\\x0a");
    n = drain_pipe(fds[0], buf, sizeof(buf));
    TEST_ASSERT(is_info_line(buf, n, "\\\\x0a", 5));

    teardown_log_pipe(fds);
}

/* Is text, all of it, whole UTF-8 sequences and single bytes below 0x80? */
static bool ends_on_whole_utf8(const char *text, size_t length) {
    size_t i = 0;
    while (i < length) {
        uint8_t c = (uint8_t)text[i];
        size_t size = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 0;
        if (size == 0 || i + size > length) return false;
        for (size_t k = 1; k < size; k++)
            if (((uint8_t)text[i + k] & 0xC0) != 0x80) return false;
        i += size;
    }
    return true;
}

static char long_escaped[4 * 1024];

/*
 * A line with an escape is built in 1024 bytes: one whose text fits them
 * exactly goes out whole, one a byte longer is cut after a whole escape
 * and ends in "...", and a cut never splits a UTF-8 sequence.
 */
static void test_log_text_escaped_line_is_cut_to_1024_bytes(void) {
    int32_t fds[2];
    setup_log_pipe(fds);
    lc_log_set_level(LC_LOG_DEBUG);
    lc_log_set_format(LC_LOG_FORMAT_TEXT);
    char buf[2048];

    lc_log(LC_LOG_INFO, "x");
    size_t prefix = info_prefix_length(buf, drain_pipe(fds[0], buf, sizeof(buf)));
    TEST_REQUIRE(prefix > 0 && prefix < 64);
    size_t room = 1023 - prefix;           /* the message's bytes in a full line */

    /* A newline, then 'y' to fill the line: exactly, then one byte over. */
    char message[1024];
    message[0] = '\n';
    for (size_t i = 1; i < sizeof(message); i++) message[i] = 'y';
    size_t exact = room - 3;                /* 4 + (exact - 1) == room */
    lc_log_string(LC_LOG_INFO, message, exact);
    size_t n = drain_pipe(fds[0], buf, sizeof(buf));
    TEST_ASSERT_EQ(n, (size_t)1024);
    size_t expected_length = escape_reference(message, exact, long_escaped, sizeof(long_escaped));
    TEST_ASSERT_EQ(expected_length, room);
    TEST_ASSERT(is_info_line(buf, n, long_escaped, expected_length));

    lc_log_string(LC_LOG_INFO, message, exact + 1);
    n = drain_pipe(fds[0], buf, sizeof(buf));
    TEST_ASSERT_EQ(count_byte(buf, n, '\n'), (size_t)1);
    TEST_ASSERT(n <= 1024 && n >= 1024 - 3);
    TEST_ASSERT(lc_string_ends_with(buf, n, "...\n", 4));
    TEST_ASSERT_EQ(lc_bytes_compare(buf + prefix, long_escaped, n - prefix - 4), 0);

    /* 600 newlines: 2400 bytes of escapes, cut after a whole one. */
    for (size_t i = 0; i < 600; i++) message[i] = '\n';
    lc_log_string(LC_LOG_INFO, message, 600);
    n = drain_pipe(fds[0], buf, sizeof(buf));
    TEST_ASSERT_EQ(count_byte(buf, n, '\n'), (size_t)1);
    TEST_ASSERT(n <= 1024 && n > 1024 - 4);
    TEST_ASSERT(lc_string_ends_with(buf, n, "...\n", 4));
    size_t body = n - prefix - 4;
    TEST_ASSERT_EQ(body % 4, (size_t)0);
    bool all_escapes = true;
    for (size_t i = 0; i + 4 <= body; i += 4)
        all_escapes &= lc_bytes_compare(buf + prefix + i, "\\x0a", 4) == 0;
    TEST_ASSERT(all_escapes);

    /* A tab, then U+20AC, 3 bytes each, at shifts 0 to 2: the cut never
     * leaves part of a sequence before "...". */
    for (size_t shift = 0; shift < 3; shift++) {
        size_t length = 0;
        message[length++] = '\t';
        for (size_t i = 0; i < shift; i++) message[length++] = 'a';
        while (length + 3 <= sizeof(message)) {
            message[length++] = (char)0xE2;
            message[length++] = (char)0x82;
            message[length++] = (char)0xAC;
        }
        lc_log_string(LC_LOG_INFO, message, length);
        n = drain_pipe(fds[0], buf, sizeof(buf));
        TEST_ASSERT_EQ(count_byte(buf, n, '\n'), (size_t)1);
        TEST_ASSERT(n <= 1024 && n >= 1024 - 3 - 2);
        TEST_ASSERT(lc_string_ends_with(buf, n, "...\n", 4));
        escape_reference(message, length, long_escaped, sizeof(long_escaped));
        TEST_ASSERT_EQ(lc_bytes_compare(buf + prefix, long_escaped, n - prefix - 4), 0);
        TEST_ASSERT(ends_on_whole_utf8(buf, n - 4));
    }

    teardown_log_pipe(fds);
}

/* JSON's escaping is JSON's: \n and \\, and DEL as it is, on one line. */
static void test_log_json_escapes_as_json(void) {
    int32_t fds[2];
    setup_log_pipe(fds);
    lc_log_set_level(LC_LOG_DEBUG);
    lc_log_set_format(LC_LOG_FORMAT_JSON);

    lc_log_string(LC_LOG_INFO, "a\nb\\c\x7f", 6);
    char buf[1024];
    size_t n = drain_pipe(fds[0], buf, sizeof(buf));
    TEST_ASSERT_EQ(count_byte(buf, n, '\n'), (size_t)1);
    static const char field[] = "\"msg\":\"a\\nb\\\\c\x7f\"";
    TEST_ASSERT(lc_string_contains(buf, n, field, sizeof(field) - 1));
    TEST_ASSERT(!lc_string_contains(buf, n, "\\x", 2));

    lc_log_set_format(LC_LOG_FORMAT_TEXT);
    teardown_log_pipe(fds);
}

/* ===== lc_log_reopen ===== */

#define REOPEN_DIR  "build/test_log_reopen.dir"
#define REOPEN_LOG  REOPEN_DIR "/log"
#define REOPEN_OTHER REOPEN_DIR "/other"
#define REOPEN_FIFO REOPEN_DIR "/fifo"

/* Up to 101 files: the log and the 100 names a rotation gave it. */
#define REOPEN_ROUNDS 100

static char *rotated_name(char *buf, size_t size, int round) {
    (void)LC_FORMAT(buf, size, REOPEN_LOG ".", round);
    return buf;
}

/* Removes what the reopen tests leave in REOPEN_DIR, then the directory. */
static void reopen_clean(void) {
    char name[128];
    (void)lc_kernel_unlinkat(AT_FDCWD, REOPEN_LOG, 0);
    (void)lc_kernel_unlinkat(AT_FDCWD, REOPEN_OTHER, 0);
    (void)lc_kernel_unlinkat(AT_FDCWD, REOPEN_FIFO, 0);
    for (int r = 1; r <= REOPEN_ROUNDS; r++)
        (void)lc_kernel_unlinkat(AT_FDCWD, rotated_name(name, sizeof(name), r), 0);
    (void)lc_kernel_unlinkat(AT_FDCWD, REOPEN_DIR "/missing", AT_REMOVEDIR);
    (void)lc_kernel_unlinkat(AT_FDCWD, REOPEN_DIR, AT_REMOVEDIR);
}

/* A clean REOPEN_DIR, and the log in REOPEN_LOG on an fd of the test's. */
static int32_t reopen_start(void) {
    reopen_clean();
    lc_sysret made = lc_kernel_mkdirat(AT_FDCWD, REOPEN_DIR, 0700);
    if (made != 0 && made != -LC_ERR_EXIST) return -1;
    lc_sysret fd = lc_kernel_open_file(REOPEN_LOG,
        O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    lc_log_set_level(LC_LOG_DEBUG);
    lc_log_set_format(LC_LOG_FORMAT_TEXT);
    lc_log_set_output((int32_t)fd);
    return (int32_t)fd;
}

/* Whether each fd from 0 to 255 is open. */
#define FD_PROBE 256
static void open_fds(bool open[FD_PROBE]) {
    for (int32_t fd = 0; fd < FD_PROBE; fd++)
        open[fd] = lc_kernel_fcntl(fd, F_GETFD, 0) >= 0;
}

static bool same_fds(const bool a[FD_PROBE], const bool b[FD_PROBE]) {
    for (int32_t fd = 0; fd < FD_PROBE; fd++)
        if (a[fd] != b[fd]) return false;
    return true;
}

/* Is the file at path one line of the log, "[INFO  tid:N] " and body? */
static bool file_is_log_line(const char *path, const char *body) {
    uint8_t *data = NULL;
    size_t size = 0;
    if (lc_file_read_all(path, &data, &size).error) return false;
    bool is = is_info_line((const char *)data, size, body, lc_string_length(body));
    lc_heap_free(data);
    return is;
}

static uint64_t inode_of_fd(int32_t fd) {
    lc_file_info info;
    return lc_file_stat_fd(fd, &info).error ? 0 : info.inode;
}

static uint64_t inode_of(const char *path) {
    lc_file_info info;
    return lc_file_stat(path, &info).error ? 1 : info.inode;
}

/*
 * As logrotate does: the log is renamed, and the reopen makes a new file at
 * its name, behind the same fd, which keeps its FD_CLOEXEC. The new file
 * has mode 0600 less the umask; a file that is there keeps its mode and
 * what it holds, as O_APPEND writes after it.
 */
static void test_log_reopen_moves_the_log_to_a_new_file(void) {
    int32_t fd = reopen_start();
    TEST_REQUIRE(fd >= 0);
    (void)lc_syscall1(SYS_umask, 0);

    lc_log(LC_LOG_INFO, "before");
    TEST_REQUIRE_EQ(lc_kernel_renameat2(AT_FDCWD, REOPEN_LOG, AT_FDCWD, REOPEN_LOG ".1", 0), 0);
    TEST_ASSERT_OK(lc_log_reopen(REOPEN_LOG));
    lc_log(LC_LOG_INFO, "after");

    TEST_ASSERT(file_is_log_line(REOPEN_LOG ".1", "before"));
    TEST_ASSERT(file_is_log_line(REOPEN_LOG, "after"));
    TEST_ASSERT_EQ(inode_of_fd(fd), inode_of(REOPEN_LOG));   /* same fd, new file */
    TEST_ASSERT_EQ(lc_kernel_fcntl(fd, F_GETFD, 0), (lc_sysret)FD_CLOEXEC);
    lc_file_info info;
    TEST_ASSERT_OK(lc_file_stat(REOPEN_LOG, &info));
    TEST_ASSERT_EQ(info.mode, (uint16_t)0600);

    /* A file that is there: kept, appended to, its mode as it was. */
    lc_sysret other = lc_kernel_open_file(REOPEN_OTHER, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
    TEST_REQUIRE(other >= 0);
    TEST_ASSERT_EQ(lc_kernel_write_all((int32_t)other, "kept\n", 5), (lc_sysret)5);
    lc_kernel_close_file((int32_t)other);
    TEST_ASSERT_OK(lc_log_reopen(REOPEN_OTHER));
    lc_log(LC_LOG_INFO, "appended");
    uint8_t *data = NULL;
    size_t size = 0;
    TEST_ASSERT_OK(lc_file_read_all(REOPEN_OTHER, &data, &size));
    TEST_ASSERT(size > 5 && lc_bytes_compare(data, "kept\n", 5) == 0 &&
                is_info_line((const char *)data + 5, size - 5, "appended", 8));
    lc_heap_free(data);
    TEST_ASSERT_OK(lc_file_stat(REOPEN_OTHER, &info));
    TEST_ASSERT_EQ(info.mode, (uint16_t)0644);
    TEST_ASSERT(file_is_log_line(REOPEN_LOG, "after"));

    lc_log_set_output(2);
    lc_kernel_close_file(fd);
    reopen_clean();
}

/* With the default output, fd 2, stderr itself becomes the file, and
 * stays without FD_CLOEXEC, so a child it starts inherits it. */
static void test_log_reopen_of_stderr_replaces_stderr(void) {
    int32_t fd = reopen_start();
    TEST_REQUIRE(fd >= 0);
    lc_log_set_output(2);
    lc_kernel_close_file(fd);
    TEST_REQUIRE_EQ(lc_kernel_fcntl(2, F_SETFD, 0), 0);

    TEST_ASSERT_OK(lc_log_reopen(REOPEN_OTHER));
    TEST_ASSERT_EQ(lc_kernel_fcntl(2, F_GETFD, 0), 0);
    TEST_ASSERT_EQ(inode_of_fd(2), inode_of(REOPEN_OTHER));
    lc_log(LC_LOG_WARN, "to the file");
    TEST_ASSERT_EQ(lc_kernel_write_all(2, "plain\n", 6), (lc_sysret)6);
    uint8_t *data = NULL;
    size_t size = 0;
    TEST_ASSERT_OK(lc_file_read_all(REOPEN_OTHER, &data, &size));
    TEST_ASSERT(lc_string_contains((const char *)data, size, "[WARN  tid:", 11));
    TEST_ASSERT(lc_string_ends_with((const char *)data, size, "] to the file\nplain\n", 20));
    lc_heap_free(data);
    reopen_clean();
}

/* A reopen that fails changes nothing: the log goes on in its file, and
 * no fd is left open. With no log fd open it makes no file. */
static void test_log_reopen_failure_keeps_the_log(void) {
    int32_t fd = reopen_start();
    TEST_REQUIRE(fd >= 0);
    bool before[FD_PROBE], after[FD_PROBE];
    open_fds(before);

    lc_result r = lc_log_reopen(REOPEN_DIR "/missing/log");
    TEST_ASSERT_EQ(r.error, LC_ERR_NOENT);
    r = lc_log_reopen(REOPEN_DIR);                  /* a directory */
    TEST_ASSERT_EQ(r.error, LC_ERR_ISDIR);
    lc_log(LC_LOG_INFO, "still here");
    TEST_ASSERT(file_is_log_line(REOPEN_LOG, "still here"));
    open_fds(after);
    TEST_ASSERT(same_fds(before, after));

    lc_log_set_output(-1);
    r = lc_log_reopen(REOPEN_OTHER);
    TEST_ASSERT_EQ(r.error, LC_ERR_BADF);
    TEST_ASSERT_EQ(lc_file_exists(REOPEN_OTHER).value, (int64_t)0);

    lc_log_set_output(fd);
    lc_kernel_close_file(fd);                        /* the caller closed it */
    r = lc_log_reopen(REOPEN_OTHER);
    TEST_ASSERT_EQ(r.error, LC_ERR_BADF);
    TEST_ASSERT_EQ(lc_file_exists(REOPEN_OTHER).value, (int64_t)0);
    open_fds(after);
    before[fd] = false;
    TEST_ASSERT(same_fds(before, after));

    lc_log_set_output(2);
    reopen_clean();
}

static volatile int32_t hup_error = -1;
static void reopen_on_hup(int signo) {
    (void)signo;
    hup_error = lc_log_reopen(REOPEN_LOG).error;
}

/* A daemon's SIGHUP handler can reopen the log. */
static void test_log_reopen_in_a_signal_handler(void) {
    int32_t fd = reopen_start();
    TEST_REQUIRE(fd >= 0);
    TEST_REQUIRE_OK(lc_signal_handle(LC_SIGHUP, reopen_on_hup));

    lc_log(LC_LOG_INFO, "before");
    TEST_REQUIRE_EQ(lc_kernel_renameat2(AT_FDCWD, REOPEN_LOG, AT_FDCWD, REOPEN_LOG ".1", 0), 0);
    TEST_ASSERT_EQ(lc_kernel_send_signal(lc_kernel_get_process_id(), LC_SIGHUP), 0);
    TEST_ASSERT_EQ(hup_error, 0);
    lc_log(LC_LOG_INFO, "after");
    TEST_ASSERT(file_is_log_line(REOPEN_LOG ".1", "before"));
    TEST_ASSERT(file_is_log_line(REOPEN_LOG, "after"));

    lc_log_set_output(2);
    lc_kernel_close_file(fd);
    reopen_clean();
}

static atomic_int interrupted_open_done;
static int32_t    interrupted_tid;
static void ignore_signal(int signo) { (void)signo; }

/* Sends SIGUSR1 to the thread of interrupted_tid every 10 ms until its
 * reopen has returned, so that one comes while the open waits, however
 * late the thread gets to it. */
static int32_t interrupt_until_done(void *arg) {
    (void)arg;
    while (!atomic_load(&interrupted_open_done)) {
        (void)lc_syscall3(SYS_tgkill, lc_kernel_get_process_id(), interrupted_tid, LC_SIGUSR1);
        lc_time_sleep_milliseconds(10);
    }
    return 0;
}

/* A signal that cuts the open short, as of a FIFO no reader has opened,
 * gives LC_ERR_INTR, and the log goes on in its file. */
static void test_log_reopen_interrupted_open(void) {
    int32_t fd = reopen_start();
    TEST_REQUIRE(fd >= 0);
    TEST_REQUIRE_EQ(lc_kernel_mknodat(AT_FDCWD, REOPEN_FIFO, S_IFIFO | 0600, 0), 0);
    TEST_REQUIRE_OK(lc_signal_handle(LC_SIGUSR1, ignore_signal));
    interrupted_tid = lc_kernel_get_thread_id();
    atomic_store(&interrupted_open_done, 0);
    lc_thread interrupter;
    TEST_REQUIRE_OK(lc_thread_create(&interrupter, interrupt_until_done, NULL));

    lc_result r = lc_log_reopen(REOPEN_FIFO);
    atomic_store(&interrupted_open_done, 1);
    lc_thread_join(&interrupter);
    TEST_ASSERT_EQ(r.error, LC_ERR_INTR);
    lc_log(LC_LOG_INFO, "still here");
    TEST_ASSERT(file_is_log_line(REOPEN_LOG, "still here"));

    lc_log_set_output(2);
    lc_kernel_close_file(fd);
    reopen_clean();
}

/* --- Threads that log across reopens --- */

#define LOGGERS     4
#define LOGGER_CAP  50000           /* the most lines one thread logs */

static int32_t           logger_fd;
static atomic_int        loggers_stop;
static atomic_uint       logger_lines[LOGGERS];
static atomic_uint       logger_badf;
static uint8_t           line_seen[LOGGERS][LOGGER_CAP];

/* Logs "w<thread> n<line>" until told to stop, checking after each line
 * that the log fd is open. */
static int32_t log_across_reopens(void *arg) {
    uint32_t t = (uint32_t)(uintptr_t)arg;
    for (uint32_t n = 0; n < LOGGER_CAP && !atomic_load(&loggers_stop); n++) {
        lc_log_entry entry;
        lc_log_begin(&entry, LC_LOG_INFO);
        LC_FORMAT_ADD(&entry.fmt, "w", t, " n", n);
        lc_log_commit(&entry);
        if (lc_kernel_fcntl(logger_fd, F_GETFD, 0) < 0) atomic_fetch_add(&logger_badf, 1);
        atomic_store(&logger_lines[t], n + 1);
    }
    return 0;
}

/*
 * Waits until each logger below `count` has logged 2 lines more than now,
 * or reached its cap. Of the lines counted now, the next may be in a
 * writev already, but the one after begins after this call: after a
 * reopen, it goes to the new file.
 */
static void wait_for_lines(uint32_t count) {
    uint32_t since[LOGGERS];
    for (uint32_t t = 0; t < count; t++) since[t] = atomic_load(&logger_lines[t]);
    for (uint32_t t = 0; t < count; t++) {
        while (atomic_load(&logger_lines[t]) < since[t] + 2 &&
               atomic_load(&logger_lines[t]) < LOGGER_CAP)
            lc_time_sleep_microseconds(20);
    }
}

static void start_loggers(lc_thread threads[LOGGERS], uint32_t count, int32_t fd) {
    logger_fd = fd;
    atomic_store(&loggers_stop, 0);
    atomic_store(&logger_badf, 0);
    for (uint32_t t = 0; t < LOGGERS; t++) atomic_store(&logger_lines[t], 0);
    lc_bytes_fill(line_seen, 0, sizeof(line_seen));
    for (uint32_t t = 0; t < count; t++)
        TEST_ASSERT_OK(lc_thread_create(&threads[t], log_across_reopens, (void *)(uintptr_t)t));
}

/* Reads a number of digits at text[*at], up to end. */
static bool read_number(const char *text, size_t end, size_t *at, uint64_t *value) {
    size_t start = *at;
    *value = 0;
    while (*at < end && text[*at] >= '0' && text[*at] <= '9' && *at - start < 10)
        *value = *value * 10 + (uint64_t)(text[(*at)++] - '0');
    return *at > start;
}

typedef struct {
    size_t lines;      /* whole lines of a logger */
    size_t broken;     /* lines that are not, and a file's unended tail */
} line_count;

/* Counts the lines of the file at path into *count, marking each in
 * line_seen. A missing file counts as empty. Returns the file's lines. */
static size_t count_log_lines(const char *path, line_count *count) {
    uint8_t *data = NULL;
    size_t size = 0;
    if (lc_file_read_all(path, &data, &size).error) return 0;
    const char *text = (const char *)data;
    size_t lines = 0, at = 0;
    while (at < size) {
        size_t end = at;
        while (end < size && text[end] != '\n') end++;
        if (end == size) {                  /* no newline: a line cut short */
            count->broken++;
            break;
        }
        uint64_t tid = 0, t = 0, n = 0;
        size_t i = at;
        bool whole = end - at > 11 && lc_bytes_compare(text + at, "[INFO  tid:", 11) == 0;
        i += 11;
        whole = whole && read_number(text, end, &i, &tid) &&
                end - i > 3 && lc_bytes_compare(text + i, "] w", 3) == 0;
        i += 3;
        whole = whole && read_number(text, end, &i, &t) && t < LOGGERS &&
                end - i > 2 && lc_bytes_compare(text + i, " n", 2) == 0;
        i += 2;
        whole = whole && read_number(text, end, &i, &n) && n < LOGGER_CAP && i == end;
        if (whole) {
            if (line_seen[t][n] < 255) line_seen[t][n]++;
            count->lines++;
        } else {
            count->broken++;
        }
        lines++;
        at = end + 1;
    }
    lc_heap_free(data);
    return lines;
}

/* Each logger's lines 0 to its count were seen once: none lost, none twice. */
static void check_every_line_once(uint32_t count) {
    size_t lost = 0, twice = 0, logged = 0;
    for (uint32_t t = 0; t < count; t++) {
        uint32_t lines = atomic_load(&logger_lines[t]);
        logged += lines;
        for (uint32_t n = 0; n < lines; n++) {
            if (line_seen[t][n] == 0) lost++;
            if (line_seen[t][n] > 1) twice++;
        }
        for (uint32_t n = lines; n < LOGGER_CAP; n++)
            if (line_seen[t][n] != 0) twice++;
    }
    TEST_ASSERT(logged > 0);
    TEST_ASSERT_EQ(lost, (size_t)0);
    TEST_ASSERT_EQ(twice, (size_t)0);
}

/*
 * 4 threads log while the main thread renames the log and reopens it, 100
 * times: every line logged is in one of the 101 files, once and whole, no
 * thread ever finds the log fd closed, and each file got lines, so the
 * reopens came while the threads logged.
 */
static void test_log_reopen_while_four_threads_log(void) {
    int32_t fd = reopen_start();
    TEST_REQUIRE(fd >= 0);
    lc_thread threads[LOGGERS];
    start_loggers(threads, LOGGERS, fd);

    char name[128];
    int failed = 0;
    wait_for_lines(LOGGERS);
    for (int r = 1; r <= REOPEN_ROUNDS; r++) {
        if (lc_kernel_renameat2(AT_FDCWD, REOPEN_LOG, AT_FDCWD, rotated_name(name, sizeof(name), r), 0) != 0)
            failed++;
        if (lc_log_reopen(REOPEN_LOG).error) failed++;
        wait_for_lines(LOGGERS);
    }
    atomic_store(&loggers_stop, 1);
    for (uint32_t t = 0; t < LOGGERS; t++) lc_thread_join(&threads[t]);
    lc_log_set_output(2);
    lc_kernel_close_file(fd);
    TEST_ASSERT_EQ(failed, 0);
    TEST_ASSERT_EQ(atomic_load(&logger_badf), 0u);

    line_count count = {0};
    size_t files_with_lines = 0;
    bool capped = false;
    for (uint32_t t = 0; t < LOGGERS; t++) capped |= atomic_load(&logger_lines[t]) == LOGGER_CAP;
    for (int r = 1; r <= REOPEN_ROUNDS + 1; r++) {
        const char *path = r <= REOPEN_ROUNDS ? rotated_name(name, sizeof(name), r) : REOPEN_LOG;
        if (count_log_lines(path, &count) > 0) files_with_lines++;
    }
    TEST_ASSERT_EQ(count.broken, (size_t)0);
    check_every_line_once(LOGGERS);
    if (!capped) TEST_ASSERT_EQ(files_with_lines, (size_t)REOPEN_ROUNDS + 1);
    reopen_clean();
}

static atomic_int reopener_failures;
static atomic_int reopeners_go;

/* Waits for reopeners_go, so that both reopeners start together, then
 * reopens the log at path 100 times. */
static int32_t reopen_hundred_times(void *arg) {
    const char *path = arg;
    while (!atomic_load(&reopeners_go)) lc_time_sleep_microseconds(10);
    for (int r = 0; r < REOPEN_ROUNDS; r++)
        if (lc_log_reopen(path).error) atomic_fetch_add(&reopener_failures, 1);
    return 0;
}

/*
 * Two threads reopen, 100 times each, one to the log and one to another
 * file, while 2 threads log: every reopen succeeds, every line is in one
 * of the two files, once and whole, the log fd ends on one of them, and
 * no fd is left open.
 */
static void test_log_reopen_from_two_threads_at_once(void) {
    int32_t fd = reopen_start();
    TEST_REQUIRE(fd >= 0);
    bool before[FD_PROBE], after[FD_PROBE];
    open_fds(before);
    lc_thread threads[LOGGERS];
    start_loggers(threads, 2, fd);
    atomic_store(&reopener_failures, 0);
    atomic_store(&reopeners_go, 0);

    lc_thread reopeners[2];
    TEST_REQUIRE_OK(lc_thread_create(&reopeners[0], reopen_hundred_times, (void *)REOPEN_LOG));
    TEST_REQUIRE_OK(lc_thread_create(&reopeners[1], reopen_hundred_times, (void *)REOPEN_OTHER));
    wait_for_lines(2);                       /* the loggers are logging */
    atomic_store(&reopeners_go, 1);
    lc_thread_join(&reopeners[0]);
    lc_thread_join(&reopeners[1]);
    wait_for_lines(2);
    atomic_store(&loggers_stop, 1);
    for (uint32_t t = 0; t < 2; t++) lc_thread_join(&threads[t]);

    TEST_ASSERT_EQ(atomic_load(&reopener_failures), 0);
    TEST_ASSERT_EQ(atomic_load(&logger_badf), 0u);
    uint64_t now = inode_of_fd(fd);
    TEST_ASSERT(now == inode_of(REOPEN_LOG) || now == inode_of(REOPEN_OTHER));
    open_fds(after);
    TEST_ASSERT(same_fds(before, after));
    lc_log_set_output(2);
    lc_kernel_close_file(fd);

    line_count count = {0};
    count_log_lines(REOPEN_LOG, &count);
    count_log_lines(REOPEN_OTHER, &count);
    TEST_ASSERT_EQ(count.broken, (size_t)0);
    check_every_line_once(2);
    reopen_clean();
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);

    /* lc_log_set_level / lc_log_is_enabled */
    TEST_RUN(test_log_set_level);

    /* level filtering */
    TEST_RUN(test_log_level_filtering);

    /* text format output */
    TEST_RUN(test_log_text_format);

    /* JSON format output */
    TEST_RUN(test_log_json_format);
    TEST_RUN(test_log_json_control_escape);

    /* a short write */
    TEST_RUN(test_log_short_write_finishes_line);
    TEST_RUN(test_log_short_write_error_stops_line);

    /* text mode: a message is one line */
    TEST_RUN(test_log_text_newline_stays_one_line);
    TEST_RUN(test_log_text_escapes_controls_and_backslash);
    TEST_RUN(test_log_text_escaped_line_is_cut_to_1024_bytes);
    TEST_RUN(test_log_json_escapes_as_json);

    /* lc_log_reopen */
    TEST_RUN(test_log_reopen_moves_the_log_to_a_new_file);
    TEST_RUN(test_log_reopen_of_stderr_replaces_stderr);
    TEST_RUN(test_log_reopen_failure_keeps_the_log);
    TEST_RUN(test_log_reopen_in_a_signal_handler);
    TEST_RUN(test_log_reopen_interrupted_open);
    TEST_RUN(test_log_reopen_while_four_threads_log);
    TEST_RUN(test_log_reopen_from_two_threads_at_once);

    return test_main();
}
