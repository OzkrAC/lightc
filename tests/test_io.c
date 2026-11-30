/*
 * test_io.c — tests for lightc buffered I/O (writer + reader).
 */

#include "test.h"
#include <lightc/io.h>
#include <lightc/syscall.h>
#include <lightc/string.h>
#include <lightc/signal.h>
#include <lightc/time.h>
#include <lightc/heap.h>
#include <lightc/format.h>
#include <lightc/thread.h>
#include <lightc/socket.h>

/* Helper: create a pipe pair, returning 0 on success. */
static int pipe_create(int32_t *read_fd, int32_t *write_fd) {
    int32_t fds[2];
    lc_sysret ret = lc_kernel_create_pipe(fds, 0);
    if (ret < 0) return -1;
    *read_fd  = fds[0];
    *write_fd = fds[1];
    return 0;
}

/* Helper: read exactly `count` bytes from a raw fd into buf. */
static size_t raw_read(int32_t fd, char *buf, size_t count) {
    size_t total = 0;
    while (total < count) {
        lc_sysret ret = lc_kernel_read_bytes(fd, buf + total, count - total);
        if (ret <= 0) break;
        total += (size_t)ret;
    }
    return total;
}

/* ===== Writer lifecycle ===== */

static void test_writer_create_destroy(void) {
    int32_t rfd, wfd;
    TEST_ASSERT_EQ(pipe_create(&rfd, &wfd), 0);

    lc_writer w = lc_writer_create(wfd, 256);
    TEST_ASSERT_NOT_NULL(w.buffer);
    TEST_ASSERT_EQ(w.fd, wfd);
    TEST_ASSERT_EQ(w.capacity, 256);
    TEST_ASSERT_EQ(w.used, 0);
    TEST_ASSERT_EQ(w.error, 0);

    TEST_ASSERT_OK(lc_writer_destroy(&w));
    TEST_ASSERT_NULL(w.buffer);
    TEST_ASSERT_EQ(w.capacity, 0);
    TEST_ASSERT_EQ(w.used, 0);

    lc_kernel_close_file(rfd);
}

/* ===== Writer: put_string + flush ===== */

static void test_writer_put_string_flush(void) {
    int32_t rfd, wfd;
    TEST_ASSERT_EQ(pipe_create(&rfd, &wfd), 0);

    lc_writer w = lc_writer_create(wfd, 256);
    lc_result put = lc_writer_put_string(&w, "hello", 5);
    TEST_ASSERT_OK(put);
    TEST_ASSERT_EQ(put.value, 5);
    lc_result flushed = lc_writer_flush(&w);
    TEST_ASSERT_OK(flushed);
    TEST_ASSERT_EQ(flushed.value, 5);
    lc_kernel_close_file(wfd);

    char buf[64];
    size_t n = raw_read(rfd, buf, sizeof(buf));
    TEST_ASSERT_EQ(n, 5);
    TEST_ASSERT_STR_EQ(buf, 5, "hello", 5);

    lc_kernel_close_file(rfd);
    /* buffer already freed by close; free manually since we flushed ourselves */
    TEST_ASSERT_OK(lc_writer_destroy(&w));
}

/* ===== Writer: put_byte ===== */

static void test_writer_put_byte(void) {
    int32_t rfd, wfd;
    TEST_ASSERT_EQ(pipe_create(&rfd, &wfd), 0);

    lc_writer w = lc_writer_create(wfd, 256);
    lc_writer_put_byte(&w, 0x41); /* 'A' */
    lc_writer_put_byte(&w, 0x42); /* 'B' */
    lc_writer_put_byte(&w, 0x43); /* 'C' */
    TEST_ASSERT_OK(lc_writer_flush(&w));
    lc_kernel_close_file(wfd);

    char buf[64];
    size_t n = raw_read(rfd, buf, sizeof(buf));
    TEST_ASSERT_EQ(n, 3);
    TEST_ASSERT_STR_EQ(buf, 3, "ABC", 3);

    lc_kernel_close_file(rfd);
    TEST_ASSERT_OK(lc_writer_destroy(&w));
}

/* ===== Writer: put_char ===== */

static void test_writer_put_char(void) {
    int32_t rfd, wfd;
    TEST_ASSERT_EQ(pipe_create(&rfd, &wfd), 0);

    lc_writer w = lc_writer_create(wfd, 256);
    lc_writer_put_char(&w, 'X');
    lc_writer_put_char(&w, 'Y');
    TEST_ASSERT_OK(lc_writer_flush(&w));
    lc_kernel_close_file(wfd);

    char buf[64];
    size_t n = raw_read(rfd, buf, sizeof(buf));
    TEST_ASSERT_EQ(n, 2);
    TEST_ASSERT_STR_EQ(buf, 2, "XY", 2);

    lc_kernel_close_file(rfd);
    TEST_ASSERT_OK(lc_writer_destroy(&w));
}

/* ===== Writer: put_line ===== */

static void test_writer_put_line(void) {
    int32_t rfd, wfd;
    TEST_ASSERT_EQ(pipe_create(&rfd, &wfd), 0);

    lc_writer w = lc_writer_create(wfd, 256);
    lc_result put = lc_writer_put_line(&w, "hello", 5);
    TEST_ASSERT_OK(put);
    TEST_ASSERT_EQ(put.value, 6);      /* the newline counts */
    TEST_ASSERT_OK(lc_writer_flush(&w));
    lc_kernel_close_file(wfd);

    char buf[64];
    size_t n = raw_read(rfd, buf, sizeof(buf));
    TEST_ASSERT_EQ(n, 6);
    TEST_ASSERT_STR_EQ(buf, 6, "hello\n", 6);

    lc_kernel_close_file(rfd);
    TEST_ASSERT_OK(lc_writer_destroy(&w));
}

/* ===== Writer: put_signed ===== */

static void test_writer_put_signed(void) {
    int32_t rfd, wfd;
    TEST_ASSERT_EQ(pipe_create(&rfd, &wfd), 0);

    lc_writer w = lc_writer_create(wfd, 256);

    /* positive */
    lc_writer_put_signed(&w, 42);
    lc_writer_put_char(&w, ',');

    /* negative: the sign counts */
    lc_result put = lc_writer_put_signed(&w, -99);
    TEST_ASSERT_OK(put);
    TEST_ASSERT_EQ(put.value, 3);
    lc_writer_put_char(&w, ',');

    /* zero */
    lc_writer_put_signed(&w, 0);

    TEST_ASSERT_OK(lc_writer_flush(&w));
    lc_kernel_close_file(wfd);

    char buf[64];
    size_t n = raw_read(rfd, buf, sizeof(buf));
    TEST_ASSERT_STR_EQ(buf, n, "42,-99,0", 8);

    lc_kernel_close_file(rfd);
    TEST_ASSERT_OK(lc_writer_destroy(&w));
}

/* ===== Writer: put_unsigned ===== */

static void test_writer_put_unsigned(void) {
    int32_t rfd, wfd;
    TEST_ASSERT_EQ(pipe_create(&rfd, &wfd), 0);

    lc_writer w = lc_writer_create(wfd, 256);

    lc_writer_put_unsigned(&w, 0);
    lc_writer_put_char(&w, ',');
    lc_writer_put_unsigned(&w, 12345);
    lc_writer_put_char(&w, ',');
    lc_writer_put_unsigned(&w, 18446744073709551615ULL);

    TEST_ASSERT_OK(lc_writer_flush(&w));
    lc_kernel_close_file(wfd);

    char buf[64];
    size_t n = raw_read(rfd, buf, sizeof(buf));
    TEST_ASSERT_STR_EQ(buf, n, "0,12345,18446744073709551615", 28);

    lc_kernel_close_file(rfd);
    TEST_ASSERT_OK(lc_writer_destroy(&w));
}

/* ===== Reader lifecycle ===== */

static void test_reader_create_destroy(void) {
    int32_t rfd, wfd;
    TEST_ASSERT_EQ(pipe_create(&rfd, &wfd), 0);

    lc_reader r = lc_reader_create(rfd, 128);
    TEST_ASSERT_NOT_NULL(r.buffer);
    TEST_ASSERT_EQ(r.fd, rfd);
    TEST_ASSERT_EQ(r.capacity, 128);
    TEST_ASSERT_EQ(r.filled, 0);
    TEST_ASSERT_EQ(r.position, 0);
    TEST_ASSERT(!r.end_of_file);

    lc_reader_destroy(&r);
    TEST_ASSERT_NULL(r.buffer);

    lc_kernel_close_file(rfd);
    lc_kernel_close_file(wfd);
}

/* ===== Reader: read_byte ===== */

static void test_reader_read_byte(void) {
    int32_t rfd, wfd;
    TEST_ASSERT_EQ(pipe_create(&rfd, &wfd), 0);

    /* Write raw bytes into pipe */
    lc_kernel_write_bytes(wfd, "ABC", 3);
    lc_kernel_close_file(wfd);

    lc_reader r = lc_reader_create(rfd, 128);
    TEST_ASSERT_EQ(lc_reader_read_byte(&r), 'A');
    TEST_ASSERT_EQ(lc_reader_read_byte(&r), 'B');
    TEST_ASSERT_EQ(lc_reader_read_byte(&r), 'C');
    TEST_ASSERT_EQ(lc_reader_read_byte(&r), -1); /* EOF */

    lc_reader_destroy(&r);
    lc_kernel_close_file(rfd);
}

/* ===== Reader: read_line ===== */

static void test_reader_read_line(void) {
    int32_t rfd, wfd;
    TEST_ASSERT_EQ(pipe_create(&rfd, &wfd), 0);

    lc_kernel_write_bytes(wfd, "first\nsecond\n", 13);
    lc_kernel_close_file(wfd);

    lc_reader r = lc_reader_create(rfd, 128);
    char line[64];

    int64_t len1 = lc_reader_read_line(&r, line, sizeof(line));
    TEST_ASSERT_EQ(len1, 5);
    TEST_ASSERT_STR_EQ(line, 5, "first", 5);

    int64_t len2 = lc_reader_read_line(&r, line, sizeof(line));
    TEST_ASSERT_EQ(len2, 6);
    TEST_ASSERT_STR_EQ(line, 6, "second", 6);

    /* EOF — no more data */
    int64_t len3 = lc_reader_read_line(&r, line, sizeof(line));
    TEST_ASSERT_EQ(len3, -1);

    lc_reader_destroy(&r);
    lc_kernel_close_file(rfd);
}

/* ===== Writer+Reader round-trip ===== */

static void test_writer_reader_roundtrip(void) {
    int32_t rfd, wfd;
    TEST_ASSERT_EQ(pipe_create(&rfd, &wfd), 0);

    /* Write via buffered writer */
    lc_writer w = lc_writer_create(wfd, 64);
    lc_writer_put_string(&w, "line1\n", 6);
    lc_writer_put_string(&w, "line2\n", 6);
    lc_writer_put_signed(&w, -42);
    lc_writer_put_char(&w, '\n');
    TEST_ASSERT_OK(lc_writer_flush(&w));
    lc_kernel_close_file(wfd);
    /* Destroy after closing fd to avoid double-flush to closed fd */
    w.fd = -1;
    TEST_ASSERT_OK(lc_writer_destroy(&w));

    /* Read via buffered reader */
    lc_reader r = lc_reader_create(rfd, 64);
    char line[64];

    int64_t n1 = lc_reader_read_line(&r, line, sizeof(line));
    TEST_ASSERT_EQ(n1, 5);
    TEST_ASSERT_STR_EQ(line, 5, "line1", 5);

    int64_t n2 = lc_reader_read_line(&r, line, sizeof(line));
    TEST_ASSERT_EQ(n2, 5);
    TEST_ASSERT_STR_EQ(line, 5, "line2", 5);

    int64_t n3 = lc_reader_read_line(&r, line, sizeof(line));
    TEST_ASSERT_EQ(n3, 3);
    TEST_ASSERT_STR_EQ(line, 3, "-42", 3);

    lc_reader_destroy(&r);
    lc_kernel_close_file(rfd);
}

/* ===== M1: writer with a failed buffer allocation must not spin ===== */

/* A writer whose buffer allocation failed has capacity 0. put_string's chunking
 * loop makes no progress at capacity 0 and, unguarded, spins forever. Such a
 * writer is unbuffered instead: each put writes straight to the fd. */
static void test_writer_put_string_no_buffer(void) {
    int32_t rfd, wfd;
    TEST_ASSERT_EQ(pipe_create(&rfd, &wfd), 0);

    lc_writer w = lc_writer_create(wfd, (size_t)-1);  /* SIZE_MAX -> allocation fails */
    TEST_ASSERT_NULL(w.buffer);
    TEST_ASSERT_EQ(w.capacity, (size_t)0);

    lc_result put = lc_writer_put_string(&w, "data", 4);  /* must return, not hang */
    TEST_ASSERT_OK(put);
    TEST_ASSERT_EQ(put.value, 4);
    TEST_ASSERT_OK(lc_writer_put_byte(&w, 'x'));
    TEST_ASSERT_OK(lc_writer_destroy(&w));
    lc_kernel_close_file(wfd);

    char buf[16];
    size_t n = raw_read(rfd, buf, sizeof(buf));
    TEST_ASSERT_STR_EQ(buf, n, "datax", 5);
    lc_kernel_close_file(rfd);
}

/* ===== M1: lc_file_write_all / lc_file_read_all round-trip ===== */

static void test_file_write_read_all(void) {
    const char *path = "build/m1_io_roundtrip.tmp";
    const char payload[] = "lightc file I/O round-trip \x01\x02\x03 payload";
    const size_t len = sizeof(payload) - 1;

    TEST_ASSERT_OK(lc_file_write_all(path, payload, len));

    uint8_t *data = NULL;
    size_t size = 0;
    TEST_ASSERT_OK(lc_file_read_all(path, &data, &size));
    TEST_ASSERT_EQ(size, len);
    TEST_ASSERT_NOT_NULL(data);
    TEST_ASSERT_STR_EQ((const char *)data, size, payload, len);

    lc_heap_free(data);
    (void)lc_kernel_unlinkat(AT_FDCWD, path, 0);
}

/* ===== M1: a signal must not truncate a buffered read (EINTR retry) ===== */

static volatile int32_t eintr_sig_count;
static void eintr_sig_handler(int signo) { (void)signo; eintr_sig_count++; }

/*
 * The reader blocks in a refill on an empty pipe; a child interrupts it with
 * SIGUSR1 (the handler is installed without SA_RESTART, so the read returns
 * EINTR), then delivers the data a moment later. With the EINTR-retry fix the
 * refill resumes and returns "PING"; without it, EINTR is mistaken for
 * end-of-file and the stream data is lost (read returns 0 bytes).
 */
static void test_io_reader_eintr(void) {
    int32_t rfd, wfd;
    TEST_ASSERT_EQ(pipe_create(&rfd, &wfd), 0);

    eintr_sig_count = 0;
    TEST_ASSERT_OK(lc_signal_handle(SIGUSR1, eintr_sig_handler));

    int32_t parent = lc_kernel_get_process_id();
    lc_sysret pid = lc_kernel_fork();
    TEST_ASSERT(pid >= 0);
    if (pid == 0) {
        /* Child: interrupt the parent's blocking read, then feed it the data. */
        lc_time_sleep_milliseconds(40);
        lc_kernel_send_signal(parent, SIGUSR1);
        lc_time_sleep_milliseconds(40);
        (void)lc_kernel_write_bytes(wfd, "PING", 4);
        lc_time_sleep_milliseconds(20);
        lc_kernel_exit(0);
    }

    lc_reader r = lc_reader_create(rfd, 64);
    char buf[8];
    lc_bytes_fill(buf, 0, sizeof(buf));
    size_t n = lc_reader_read_bytes(&r, buf, 4);

    int32_t status = 0;
    lc_kernel_wait_for_child((int32_t)pid, &status, 0);

    TEST_ASSERT_EQ(n, (size_t)4);            /* data survived the signal */
    TEST_ASSERT_STR_EQ(buf, n, "PING", 4);
    TEST_ASSERT(eintr_sig_count >= 1);       /* a signal really did interrupt */

    lc_reader_destroy(&r);
    (void)lc_signal_reset(SIGUSR1);
    lc_kernel_close_file(rfd);
    lc_kernel_close_file(wfd);
}

/* ===== main ===== */

/* directory_open must reject a non-directory (O_DIRECTORY) rather than "open"
 * a regular file and list it as empty. */
static void test_directory_open_notdir(void) {
    const char *path = "build/m_notdir.tmp";
    TEST_ASSERT_OK(lc_file_write_all(path, "x", 1));

    lc_directory dir;
    TEST_ASSERT_ERR(lc_directory_open(&dir, path));   /* a regular file: rejected */
    (void)lc_kernel_unlinkat(AT_FDCWD, path, 0);

    TEST_ASSERT_OK(lc_directory_open(&dir, "."));      /* a real directory: ok */
    lc_directory_close(&dir);
}

/* lc_directory's error: 0 after a listing that reached its end, the errno
 * of a failed open, which leaves no fd and nothing to list, and EBADF from
 * a next whose fd was closed underneath it. */
static void test_directory_error(void) {
    lc_directory dir;
    lc_directory_entry entry;
    TEST_REQUIRE_OK(lc_directory_open(&dir, "."));
    size_t entries = 0;
    while (entries < 100000 && lc_directory_next(&dir, &entry)) entries++;
    TEST_ASSERT(entries >= 2);   /* . and .. */
    TEST_ASSERT_EQ(dir.error, 0);
    lc_directory_close(&dir);

    TEST_ASSERT_ERR(lc_directory_open(&dir, "/nonexistent/lightc/test_io"));
    TEST_ASSERT_EQ(dir.error, LC_ERR_NOENT);
    TEST_ASSERT_EQ(dir.fd, -1);
    TEST_ASSERT(!lc_directory_next(&dir, &entry));
    lc_directory_close(&dir);

    TEST_REQUIRE_OK(lc_directory_open(&dir, "."));
    lc_kernel_close_file(dir.fd);   /* closed underneath the listing */
    TEST_ASSERT(!lc_directory_next(&dir, &entry));
    TEST_ASSERT_EQ(dir.error, LC_ERR_BADF);
    dir.fd = -1;                    /* closed already */
    lc_directory_close(&dir);
}

/* ===== Close-on-exec of the fds the io module opens ===== */

#define F_GETFD     1
#define F_GETFL     3
#define F_SETFL     4
#define FD_CLOEXEC  1
#define S_IFIFO     0010000
#define CLOEXEC_FIFO "build/test_io_cloexec.fifo"

static void test_directory_fd_close_on_exec(void) {
    lc_directory dir;
    TEST_REQUIRE_OK(lc_directory_open(&dir, "."));
    TEST_ASSERT((lc_syscall3(SYS_fcntl, dir.fd, F_GETFD, 0) & FD_CLOEXEC) != 0);
    lc_directory_close(&dir);
}

/* The octal flags in /proc/self/fdinfo of the fd of this process on the
 * FIFO other than `mine`, waiting up to 2 s for one; -1 when none comes. */
static int64_t fifo_fd_flags(int32_t mine) {
    for (int tries = 0; tries < 200; tries++) {
        for (int64_t fd = 0; fd < 1024; fd++) {
            if (fd == mine) continue;
            char path[64], target[256];
            lc_format f = lc_format_start(path, sizeof path);
            lc_format_add_text(&f, "/proc/self/fd/");
            lc_format_add_signed(&f, fd);
            lc_format_finish(&f);
            lc_sysret n = lc_kernel_readlinkat(AT_FDCWD, path, target, sizeof target);
            if (n <= 0 || !lc_string_ends_with(target, (size_t)n, "/test_io_cloexec.fifo", 21)) continue;

            f = lc_format_start(path, sizeof path);
            lc_format_add_text(&f, "/proc/self/fdinfo/");
            lc_format_add_signed(&f, fd);
            lc_format_finish(&f);
            uint8_t *info = NULL;
            size_t size = 0;
            if (lc_file_read_all(path, &info, &size).error) return -1;
            int64_t flags = -1;
            int64_t at = lc_string_find_substring((const char *)info, size, "flags:", 6);
            if (at >= 0) {
                size_t i = (size_t)at + 6;
                while (i < size && (info[i] == ' ' || info[i] == '\t')) i++;
                flags = 0;
                while (i < size && info[i] >= '0' && info[i] <= '7') flags = flags * 8 + (info[i++] - '0');
            }
            lc_heap_free(info);
            return flags;
        }
        lc_time_sleep_milliseconds(10);
    }
    return -1;
}

static int32_t read_all_of_fifo(void *arg) {
    (void)arg;
    uint8_t *data = NULL;
    size_t size = 0;
    if (lc_is_ok(lc_file_read_all(CLOEXEC_FIFO, &data, &size))) lc_heap_free(data);
    return 0;
}

static int32_t write_all_to_fifo(void *arg) {
    (void)arg;
    static char big[256 * 1024];   /* more than a pipe holds: the write waits */
    (void)lc_file_write_all(CLOEXEC_FIFO, big, sizeof big);
    return 0;
}

/* lc_file_read_all and lc_file_write_all hold their fd only during the
 * call, but a program another thread execs meanwhile would inherit it if
 * it were not close-on-exec. On a FIFO each call waits, in its read or its
 * write, while /proc/self/fdinfo shows the fd's flags. */
static void test_file_functions_close_on_exec(void) {
    (void)lc_kernel_unlinkat(AT_FDCWD, CLOEXEC_FIFO, 0);
    TEST_REQUIRE_EQ(lc_kernel_mknodat(AT_FDCWD, CLOEXEC_FIFO, S_IFIFO | 0600, 0), 0);

    lc_thread reader;
    TEST_REQUIRE_OK(lc_thread_create(&reader, read_all_of_fifo, NULL));
    lc_sysret writer_fd = lc_kernel_open_file(CLOEXEC_FIFO, O_WRONLY, 0);   /* meets the reader's open */
    TEST_REQUIRE(writer_fd >= 0);
    int64_t read_flags = fifo_fd_flags((int32_t)writer_fd);
    lc_kernel_close_file((int32_t)writer_fd);   /* the reader reaches the end */
    lc_thread_join(&reader);

    lc_thread writer;
    TEST_REQUIRE_OK(lc_thread_create(&writer, write_all_to_fifo, NULL));
    lc_sysret reader_fd = lc_kernel_open_file(CLOEXEC_FIFO, O_RDONLY, 0);
    TEST_REQUIRE(reader_fd >= 0);
    int64_t write_flags = fifo_fd_flags((int32_t)reader_fd);
    static char sink[65536];
    while (lc_kernel_read_bytes((int32_t)reader_fd, sink, sizeof sink) > 0) {}   /* until the writer closes */
    lc_kernel_close_file((int32_t)reader_fd);
    lc_thread_join(&writer);
    (void)lc_kernel_unlinkat(AT_FDCWD, CLOEXEC_FIFO, 0);

    TEST_ASSERT(read_flags >= 0 && (read_flags & O_CLOEXEC) != 0);
    TEST_ASSERT(write_flags >= 0 && (write_flags & O_CLOEXEC) != 0);
}

/* ===== lc_writer's flush goes on after EINTR ===== */

static volatile int32_t writer_alarms;
static void count_writer_alarm(int signo) { (void)signo; writer_alarms++; }

/* The flush waits for room in a full pipe; a SIGALRM interrupts it at
 * 20 ms, and a child makes room at 60 ms. The flush must go on and write
 * every byte. */
static void test_writer_flush_retries_eintr(void) {
    TEST_REQUIRE_OK(lc_signal_handle(LC_SIGALRM, count_writer_alarm));
    int32_t rfd, wfd;
    TEST_REQUIRE_EQ(pipe_create(&rfd, &wfd), 0);

    static char block[4096];
    int64_t flags = lc_syscall3(SYS_fcntl, wfd, F_GETFL, 0);
    TEST_REQUIRE(flags >= 0);
    TEST_REQUIRE_EQ(lc_syscall3(SYS_fcntl, wfd, F_SETFL, flags | O_NONBLOCK), 0);
    size_t filled = 0;
    for (;;) {
        lc_sysret n = lc_kernel_write_bytes(wfd, block, sizeof block);
        if (n <= 0) break;
        filled += (size_t)n;
    }
    TEST_REQUIRE_EQ(lc_syscall3(SYS_fcntl, wfd, F_SETFL, flags), 0);

    size_t total = filled + 100;
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        lc_kernel_close_file(wfd);   /* so a flush cut short ends the drain */
        lc_time_sleep_milliseconds(60);
        size_t drained = 0;
        while (drained < total) {
            lc_sysret n = lc_kernel_read_bytes(rfd, block, sizeof block);
            if (n <= 0) break;
            drained += (size_t)n;
        }
        lc_kernel_exit(drained == total ? 0 : 1);
    }
    TEST_REQUIRE(pid > 0);

    lc_writer w = lc_writer_create(wfd, 256);
    (void)lc_writer_put_string(&w, block, 100);
    writer_alarms = 0;
    int64_t timer[4] = { 0, 0, 0, 20000 };   /* struct itimerval: 20 ms, once */
    (void)lc_syscall3(SYS_setitimer, 0 /* ITIMER_REAL */, (int64_t)timer, 0);
    lc_result r = lc_writer_flush(&w);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(writer_alarms, 1);
    (void)lc_writer_destroy(&w);
    lc_kernel_close_file(wfd);
    int32_t status = -1;
    (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
    TEST_ASSERT_EQ(status, 0);   /* every byte arrived */
    lc_kernel_close_file(rfd);
    TEST_ASSERT_OK(lc_signal_reset(LC_SIGALRM));
}

/* /proc files report size 0 via SEEK_END; lc_file_read_all must still return
 * their contents by reading until EOF, not an empty buffer. */
static void test_file_read_all_proc(void) {
    uint8_t *data = NULL;
    size_t size = 0;
    lc_result r = lc_file_read_all("/proc/self/stat", &data, &size);
    TEST_ASSERT_OK(r);
    TEST_ASSERT(size > 0);
    TEST_ASSERT_NOT_NULL(data);
    lc_heap_free(data);
}

/* ===== lc_file_stat, lc_file_stat_at and lc_file_stat_fd ===== */

/* The tests make their files in STAT_DIR, and stat them relative to a dirfd
 * on it, as STAT_DIR "/" name from the current directory, or by an fd. */
#define STAT_DIR          "build"
#define STAT_FIFO         "test_io_stat.fifo"
#define STAT_SOCKET       "test_io_stat.sock"
#define STAT_WRITE_ONLY   "test_io_stat.write-only"
#define STAT_TARGET       "test_io_stat.target"
#define STAT_LINK         "test_io_stat.link"
#define STAT_MISSING      "test_io_stat.missing"
#define STAT_SYSFS        "/sys/devices/system/cpu/online"

/* struct stat, which fstat fills, has st_size at offset 48 on both arches,
 * and st_mode at 24 on x86_64 (asm/stat.h) and at 16 on aarch64
 * (asm-generic/stat.h). */
#define STAT_SIZE_OFFSET  48
#if defined(__x86_64__)
#define STAT_MODE_OFFSET  24
#elif defined(__aarch64__)
#define STAT_MODE_OFFSET  16
#endif

/* An AF_UNIX socket address: struct sockaddr_un of <linux/un.h>. */
typedef struct {
    uint16_t family;
    char     path[108];
} test_sockaddr_un;

/* A dirfd on STAT_DIR, or a negative errno. */
static int32_t stat_dir(void) {
    return (int32_t)lc_kernel_open_file(STAT_DIR, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
}

/* The size and the type, as an LC_DT_*, that fstat gives for the file at
 * path, opened without blocking: a system call other than statx, to check
 * lc_file_stat_at against. false when the open or the fstat fails. */
static bool fstat_size_and_type(const char *path, uint64_t *size, uint32_t *type) {
    lc_sysret fd = lc_kernel_open_file(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC, 0);
    if (fd < 0) return false;
    static uint8_t st[256];   /* more than either arch's struct stat */
    lc_sysret ret = lc_syscall2(SYS_fstat, fd, (int64_t)st);
    lc_kernel_close_file((int32_t)fd);
    if (ret != 0) return false;
    uint32_t mode;
    lc_bytes_copy(size, st + STAT_SIZE_OFFSET, sizeof *size);
    lc_bytes_copy(&mode, st + STAT_MODE_OFFSET, sizeof mode);
    *type = mode >> 12;
    return true;
}

/* A FIFO: statx opens nothing, so it returns at once, with size 0. */
static void test_file_stat_at_fifo(void) {
    int32_t dir = stat_dir();
    TEST_REQUIRE(dir >= 0);
    (void)lc_kernel_unlinkat(dir, STAT_FIFO, 0);
    TEST_REQUIRE_EQ(lc_kernel_mknodat(dir, STAT_FIFO, S_IFIFO | 0600, 0), 0);
    TEST_ASSERT_EQ(lc_kernel_fchmodat(dir, STAT_FIFO, 0640, 0), 0);   /* whatever the umask */

    lc_file_info info;
    TEST_ASSERT_OK(lc_file_stat_at(dir, STAT_FIFO, 0, &info));
    TEST_ASSERT_EQ(info.mask & (LC_STATX_TYPE | LC_STATX_MODE | LC_STATX_SIZE),
                   LC_STATX_TYPE | LC_STATX_MODE | LC_STATX_SIZE);
    TEST_ASSERT_EQ(info.type, LC_DT_FIFO);
    TEST_ASSERT_EQ(info.mode, 0640);
    TEST_ASSERT_EQ(info.size, 0);

    lc_file_info by_path;
    TEST_ASSERT_OK(lc_file_stat(STAT_DIR "/" STAT_FIFO, &by_path));
    TEST_ASSERT_EQ(by_path.type, LC_DT_FIFO);
    TEST_ASSERT_EQ(by_path.inode, info.inode);

    TEST_ASSERT_EQ(lc_kernel_unlinkat(dir, STAT_FIFO, 0), 0);
    lc_kernel_close_file(dir);
}

/* An AF_UNIX socket bound to a path: the path is a socket of size 0, and so
 * is the file its fd is open on, an inode of sockfs. */
static void test_file_stat_at_socket(void) {
    int32_t dir = stat_dir();
    TEST_REQUIRE(dir >= 0);
    (void)lc_kernel_unlinkat(dir, STAT_SOCKET, 0);
    lc_result opened = lc_socket_open(LC_AF_UNIX, LC_SOCK_STREAM, 0);
    TEST_REQUIRE_OK(opened);
    int32_t fd = (int32_t)opened.value;
    test_sockaddr_un address = { .family = LC_AF_UNIX };
    lc_bytes_copy(address.path, STAT_DIR "/" STAT_SOCKET, sizeof(STAT_DIR "/" STAT_SOCKET));
    TEST_REQUIRE_EQ(lc_syscall3(SYS_bind, fd, (int64_t)&address, sizeof address), 0);

    lc_file_info info;
    TEST_ASSERT_OK(lc_file_stat_at(dir, STAT_SOCKET, 0, &info));
    TEST_ASSERT_EQ(info.type, LC_DT_SOCK);
    TEST_ASSERT_EQ(info.size, 0);

    lc_file_info by_fd;
    TEST_ASSERT_OK(lc_file_stat_fd(fd, &by_fd));
    TEST_ASSERT_EQ(by_fd.type, LC_DT_SOCK);
    TEST_ASSERT_EQ(by_fd.size, 0);

    lc_socket_close(fd);
    TEST_ASSERT_EQ(lc_kernel_unlinkat(dir, STAT_SOCKET, 0), 0);
    lc_kernel_close_file(dir);
}

/* A /proc file reports size 0, whatever it holds, as fstat says too. /proc/self
 * is a symlink, which AT_SYMLINK_NOFOLLOW stats, and without it the
 * directory it points at. The file is /proc/version, not one of /proc/self:
 * qemu-user, CI's aarch64 lane, answers an open of /proc/self/stat, maps,
 * auxv or cmdline with a file of its own, whose fstat gives that file's size,
 * while statx of the path reaches the kernel's. */
static void test_file_stat_at_proc(void) {
    lc_file_info info;
    TEST_ASSERT_OK(lc_file_stat_at(AT_FDCWD, "/proc/version", 0, &info));
    TEST_ASSERT_EQ(info.type, LC_DT_REG);
    TEST_ASSERT_EQ(info.size, 0);
    uint64_t size = 1;
    uint32_t type = 0;
    TEST_ASSERT(fstat_size_and_type("/proc/version", &size, &type));
    TEST_ASSERT_EQ(info.size, size);
    TEST_ASSERT_EQ(info.type, type);

    TEST_ASSERT_OK(lc_file_stat_at(AT_FDCWD, "/proc/self", AT_SYMLINK_NOFOLLOW, &info));
    TEST_ASSERT_EQ(info.type, LC_DT_LNK);
    TEST_ASSERT_OK(lc_file_stat_at(AT_FDCWD, "/proc/self", 0, &info));
    TEST_ASSERT_EQ(info.type, LC_DT_DIR);
}

/* A sysfs attribute reports a page, whatever it holds: the size fstat
 * gives, not that of what a read returns. */
static void test_file_stat_at_sysfs(void) {
    lc_file_info info;
    lc_result r = lc_file_stat_at(AT_FDCWD, STAT_SYSFS, 0, &info);
    if (r.error == LC_ERR_NOENT) TEST_SKIP("no sysfs at /sys");
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(info.type, LC_DT_REG);
    TEST_ASSERT(info.size > 0);
    uint64_t size = 0;
    uint32_t type = 0;
    TEST_REQUIRE(fstat_size_and_type(STAT_SYSFS, &size, &type));
    TEST_ASSERT_EQ(info.size, size);
    TEST_ASSERT_EQ(info.type, type);
    TEST_ASSERT_EQ(lc_file_get_size(STAT_SYSFS).value, (int64_t)size);
}

/* A file of mode 0200, which its owner may write but not read: statx needs
 * no read permission, and an fd opened to write gives the same file. */
static void test_file_stat_at_write_only(void) {
    int32_t dir = stat_dir();
    TEST_REQUIRE(dir >= 0);
    (void)lc_kernel_unlinkat(dir, STAT_WRITE_ONLY, 0);
    TEST_REQUIRE_OK(lc_file_write_all(STAT_DIR "/" STAT_WRITE_ONLY, "seventeen bytes!\n", 17));
    TEST_REQUIRE_EQ(lc_kernel_fchmodat(dir, STAT_WRITE_ONLY, 0200, 0), 0);

    lc_file_info info;
    TEST_ASSERT_OK(lc_file_stat_at(dir, STAT_WRITE_ONLY, 0, &info));
    TEST_ASSERT_EQ(info.type, LC_DT_REG);
    TEST_ASSERT_EQ(info.mode, 0200);
    TEST_ASSERT_EQ(info.size, 17);

    lc_sysret fd = lc_kernel_open_file_at(dir, STAT_WRITE_ONLY, O_WRONLY | O_CLOEXEC, 0);
    TEST_ASSERT(fd >= 0);
    if (fd >= 0) {
        lc_file_info by_fd;
        TEST_ASSERT_OK(lc_file_stat_fd((int32_t)fd, &by_fd));
        TEST_ASSERT_EQ(by_fd.type, LC_DT_REG);
        TEST_ASSERT_EQ(by_fd.size, 17);
        TEST_ASSERT_EQ(by_fd.inode, info.inode);
        TEST_ASSERT_EQ(by_fd.dev_major, info.dev_major);
        TEST_ASSERT_EQ(by_fd.dev_minor, info.dev_minor);
        lc_kernel_close_file((int32_t)fd);
    }

    TEST_ASSERT_EQ(lc_kernel_unlinkat(dir, STAT_WRITE_ONLY, 0), 0);
    lc_kernel_close_file(dir);
}

/* lc_file_stat follows a symlink, and lc_file_stat_at with
 * AT_SYMLINK_NOFOLLOW gives the symlink itself, whose size is the length
 * of its target. */
static void test_file_stat_symlink(void) {
    int32_t dir = stat_dir();
    TEST_REQUIRE(dir >= 0);
    (void)lc_kernel_unlinkat(dir, STAT_LINK, 0);
    (void)lc_kernel_unlinkat(dir, STAT_TARGET, 0);
    TEST_REQUIRE_OK(lc_file_write_all(STAT_DIR "/" STAT_TARGET, "five!", 5));
    TEST_REQUIRE_EQ(lc_kernel_symlinkat(STAT_TARGET, dir, STAT_LINK), 0);

    lc_file_info info;
    TEST_ASSERT_OK(lc_file_stat(STAT_DIR "/" STAT_LINK, &info));
    TEST_ASSERT_EQ(info.type, LC_DT_REG);
    TEST_ASSERT_EQ(info.size, 5);
    TEST_ASSERT_OK(lc_file_stat_at(dir, STAT_LINK, 0, &info));
    TEST_ASSERT_EQ(info.type, LC_DT_REG);
    TEST_ASSERT_OK(lc_file_stat_at(dir, STAT_LINK, AT_SYMLINK_NOFOLLOW, &info));
    TEST_ASSERT_EQ(info.type, LC_DT_LNK);
    TEST_ASSERT_EQ(info.size, sizeof(STAT_TARGET) - 1);

    TEST_ASSERT_EQ(lc_kernel_unlinkat(dir, STAT_LINK, 0), 0);
    TEST_ASSERT_EQ(lc_kernel_unlinkat(dir, STAT_TARGET, 0), 0);
    lc_kernel_close_file(dir);
}

/* The other fields of a new file: its owner, one link, its times, and the
 * device and mount it shares with the directory that holds it. */
static void test_file_stat_fields(void) {
    int32_t dir = stat_dir();
    TEST_REQUIRE(dir >= 0);
    (void)lc_kernel_unlinkat(dir, STAT_TARGET, 0);
    int64_t before = lc_time_now_unix();
    TEST_REQUIRE_OK(lc_file_write_all(STAT_DIR "/" STAT_TARGET, "five!", 5));

    lc_file_info info;
    TEST_ASSERT_OK(lc_file_stat_at(dir, STAT_TARGET, 0, &info));
    TEST_ASSERT(info.mask & LC_STATX_MNT_ID);
    TEST_ASSERT_EQ(info.uid, lc_kernel_getuid());
    TEST_ASSERT_EQ(info.links, 1);
    TEST_ASSERT(info.inode != 0);
    TEST_ASSERT(info.block_size > 0);
    TEST_ASSERT_EQ(info.rdev_major, 0);
    TEST_ASSERT_EQ(info.rdev_minor, 0);
    /* A day either way: the filesystem's clock need not be this one. */
    TEST_ASSERT(info.modified.seconds > before - 86400 && info.modified.seconds < before + 86400);
    TEST_ASSERT(info.modified.nanoseconds >= 0 && info.modified.nanoseconds < 1000000000);
    TEST_ASSERT(info.changed.nanoseconds >= 0 && info.changed.nanoseconds < 1000000000);
    TEST_ASSERT(info.accessed.nanoseconds >= 0 && info.accessed.nanoseconds < 1000000000);

    lc_file_info directory;
    TEST_ASSERT_OK(lc_file_stat_fd(dir, &directory));
    TEST_ASSERT_EQ(directory.type, LC_DT_DIR);
    TEST_ASSERT_EQ(directory.dev_major, info.dev_major);
    TEST_ASSERT_EQ(directory.dev_minor, info.dev_minor);
    TEST_ASSERT_EQ(directory.mount_id, info.mount_id);

    TEST_ASSERT_EQ(lc_kernel_unlinkat(dir, STAT_TARGET, 0), 0);
    lc_kernel_close_file(dir);
}

/* attributes: /proc is the root of a mount, and /proc/self, which is a
 * directory of that mount, is not. Linux 5.8 and later report the bit for
 * every file, so attributes_mask has it. */
static void test_file_stat_attributes(void) {
    lc_file_info root, self;
    TEST_REQUIRE_OK(lc_file_stat("/proc", &root));
    TEST_REQUIRE_OK(lc_file_stat("/proc/self", &self));
    TEST_ASSERT(root.attributes_mask & LC_STATX_ATTR_MOUNT_ROOT);
    TEST_ASSERT(self.attributes_mask & LC_STATX_ATTR_MOUNT_ROOT);
    TEST_ASSERT(root.attributes & LC_STATX_ATTR_MOUNT_ROOT);
    TEST_ASSERT(!(self.attributes & LC_STATX_ATTR_MOUNT_ROOT));
    TEST_ASSERT_EQ(root.mount_id, self.mount_id);
}

/* A pipe's fd is a FIFO. */
static void test_file_stat_fd_pipe(void) {
    int32_t rfd, wfd;
    TEST_REQUIRE_EQ(pipe_create(&rfd, &wfd), 0);
    lc_file_info info;
    TEST_ASSERT_OK(lc_file_stat_fd(rfd, &info));
    TEST_ASSERT_EQ(info.type, LC_DT_FIFO);
    TEST_ASSERT_OK(lc_file_stat_fd(wfd, &info));
    TEST_ASSERT_EQ(info.type, LC_DT_FIFO);
    lc_kernel_close_file(rfd);
    lc_kernel_close_file(wfd);
}

/* On an error *info is all zero, whatever it held: type LC_DT_UNKNOWN and
 * mask 0. A flag statx does not take, such as AT_REMOVEDIR, fails with
 * EINVAL from the kernel. */
static void test_file_stat_errors(void) {
    lc_file_info info;
    lc_bytes_fill(&info, 0xa5, sizeof info);
    lc_result r = lc_file_stat(STAT_DIR "/" STAT_MISSING, &info);
    TEST_ASSERT_EQ(r.error, LC_ERR_NOENT);
    TEST_ASSERT_EQ(info.type, LC_DT_UNKNOWN);
    TEST_ASSERT_EQ(info.mask, 0);
    TEST_ASSERT_EQ(info.size, 0);
    TEST_ASSERT_EQ(info.inode, 0);

    lc_bytes_fill(&info, 0xa5, sizeof info);
    TEST_ASSERT_EQ(lc_file_stat_at(AT_FDCWD, "/", AT_REMOVEDIR, &info).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(info.mask, 0);
    TEST_ASSERT_EQ(lc_file_stat_at(-1, "relative", 0, &info).error, LC_ERR_BADF);
    TEST_ASSERT_EQ(lc_file_stat_fd(-1, &info).error, LC_ERR_BADF);
    TEST_ASSERT_EQ(info.type, LC_DT_UNKNOWN);
}

/* True when every word of info's reserved space is 0. */
static bool reserved_is_zero(const lc_file_info *info) {
    for (size_t i = 0; i < sizeof info->reserved / sizeof info->reserved[0]; i++)
        if (info->reserved[i] != 0) return false;
    return true;
}

/* The reserved space is 0 after each of the three calls, whatever the
 * caller's struct held before, and after one that fails. */
static void test_file_stat_reserved_is_zero(void) {
    int32_t dir = stat_dir();
    TEST_REQUIRE(dir >= 0);
    (void)lc_kernel_unlinkat(dir, STAT_TARGET, 0);
    TEST_REQUIRE_OK(lc_file_write_all(STAT_DIR "/" STAT_TARGET, "five!", 5));

    lc_file_info info;
    lc_bytes_fill(&info, 0xa5, sizeof info);
    TEST_ASSERT_OK(lc_file_stat(STAT_DIR "/" STAT_TARGET, &info));
    TEST_ASSERT(reserved_is_zero(&info));

    lc_bytes_fill(&info, 0xa5, sizeof info);
    TEST_ASSERT_OK(lc_file_stat_at(dir, STAT_TARGET, AT_SYMLINK_NOFOLLOW, &info));
    TEST_ASSERT(reserved_is_zero(&info));

    lc_bytes_fill(&info, 0xa5, sizeof info);
    TEST_ASSERT_OK(lc_file_stat_fd(dir, &info));
    TEST_ASSERT(reserved_is_zero(&info));

    lc_bytes_fill(&info, 0xa5, sizeof info);
    TEST_ASSERT_EQ(lc_file_stat_at(dir, STAT_MISSING, 0, &info).error, LC_ERR_NOENT);
    TEST_ASSERT(reserved_is_zero(&info));

    TEST_ASSERT_EQ(lc_kernel_unlinkat(dir, STAT_TARGET, 0), 0);
    lc_kernel_close_file(dir);
}

/* lc_file_get_size is lc_file_stat's size: a directory's, and a device
 * node's st_size, 0 for /dev/null. */
static void test_file_get_size_is_stat_size(void) {
    lc_file_info info;
    TEST_REQUIRE_OK(lc_file_stat(STAT_DIR, &info));
    TEST_ASSERT_EQ(info.type, LC_DT_DIR);
    TEST_ASSERT_EQ(lc_file_get_size(STAT_DIR).value, (int64_t)info.size);
    TEST_REQUIRE_OK(lc_file_stat("/dev/null", &info));
    TEST_ASSERT_EQ(info.type, LC_DT_CHR);
    TEST_ASSERT_EQ(info.rdev_major, 1);   /* /dev/null is char device 1:3 */
    TEST_ASSERT_EQ(info.rdev_minor, 3);
    lc_result r = lc_file_get_size("/dev/null");
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 0);
    TEST_ASSERT_EQ(lc_file_get_size(STAT_DIR "/" STAT_MISSING).error, LC_ERR_NOENT);
}

/* ===== lc_file_write_all_flags and lc_file_sync_parent ===== */

/*
 * Each test of these makes WRITE_DIR, empty, at its start, and removes it
 * with what it holds at its end. One that fails before its end leaves the
 * directory for the next to empty.
 */
#define WRITE_DIR     "build/test_io_write.dir"
#define WRITE_TARGET  WRITE_DIR "/target"
#define RLIMIT_FSIZE  1
#define TEST_SIGXFSZ  25    /* the same on both arches */

static bool is_dot_or_dot_dot(const char *name) {
    return name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'));
}

/* path "/" name into out, of 512 bytes. */
static void join_path(char *out, const char *path, const char *name) {
    lc_format f = lc_format_start(out, 512);
    lc_format_add_text(&f, path);
    lc_format_add_char(&f, '/');
    lc_format_add_text(&f, name);
    lc_format_finish(&f);
}

/* Remove what the directory at path holds, with what the directories in
 * it hold, depth levels down. false when a removal fails. */
static bool dir_empty_out(const char *path, int depth) {
    lc_directory dir;
    if (lc_is_err(lc_directory_open(&dir, path))) return false;
    bool ok = true;
    lc_directory_entry entry;
    while (lc_directory_next(&dir, &entry)) {
        if (is_dot_or_dot_dot(entry.name)) continue;
        if (entry.type == LC_DT_DIR) {
            char inner[512];
            join_path(inner, path, entry.name);
            if (depth == 0 || !dir_empty_out(inner, depth - 1) ||
                    lc_kernel_unlinkat(dir.fd, entry.name, AT_REMOVEDIR) != 0)
                ok = false;
        } else if (lc_kernel_unlinkat(dir.fd, entry.name, 0) != 0) {
            ok = false;
        }
    }
    lc_directory_close(&dir);
    return ok;
}

/* Make WRITE_DIR, empty: true when it is there. */
static bool write_dir_make(void) {
    (void)dir_empty_out(WRITE_DIR, 2);
    (void)lc_kernel_unlinkat(AT_FDCWD, WRITE_DIR, AT_REMOVEDIR);
    return lc_kernel_mkdirat(AT_FDCWD, WRITE_DIR, 0700) == 0;
}

/* Remove WRITE_DIR and what it holds. */
static void write_dir_remove(void) {
    TEST_ASSERT(dir_empty_out(WRITE_DIR, 2));
    TEST_ASSERT_EQ(lc_kernel_unlinkat(AT_FDCWD, WRITE_DIR, AT_REMOVEDIR), 0);
}

/* How many entries the directory at path has, . and .. left out, or -1. */
static int64_t dir_count(const char *path) {
    lc_directory dir;
    if (lc_is_err(lc_directory_open(&dir, path))) return -1;
    int64_t count = 0;
    lc_directory_entry entry;
    while (lc_directory_next(&dir, &entry))
        if (!is_dot_or_dot_dot(entry.name)) count++;
    int64_t result = dir.error ? -1 : count;
    lc_directory_close(&dir);
    return result;
}

/* The content of path into buf, of cap bytes: its length, or -1. */
static int64_t read_file(const char *path, void *buf, size_t cap) {
    lc_sysret fd = lc_kernel_open_file(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return -1;
    lc_sysret n = lc_kernel_read_all((int32_t)fd, buf, cap);
    lc_kernel_close_file((int32_t)fd);
    return n;
}

/* Does the file at path hold text, and nothing more? */
static bool file_is(const char *path, const char *text) {
    char buf[256];
    int64_t n = read_file(path, buf, sizeof buf);
    size_t length = lc_string_length(text);
    return n == (int64_t)length && lc_bytes_compare(buf, text, length) == 0;
}

/* The status of path itself, a symlink's too; all zero, of type
 * LC_DT_UNKNOWN, when there is none. */
static lc_file_info info_of(const char *path) {
    lc_file_info info;
    (void)lc_file_stat_at(AT_FDCWD, path, AT_SYMLINK_NOFOLLOW, &info);
    return info;
}

/* The process's umask, from the Umask line of /proc/self/status, or -1. */
static int32_t process_umask(void) {
    static char status[16384];
    int64_t n = read_file("/proc/self/status", status, sizeof status);
    if (n <= 0) return -1;
    int64_t at = lc_string_find_substring(status, (size_t)n, "\nUmask:", 7);
    if (at < 0) return -1;
    size_t i = (size_t)at + 7;
    while (i < (size_t)n && (status[i] == ' ' || status[i] == '\t')) i++;
    int32_t mask = 0;
    size_t digits = 0;
    for (; i < (size_t)n && status[i] >= '0' && status[i] <= '7'; i++, digits++)
        mask = mask * 8 + (status[i] - '0');
    return digits > 0 ? mask : -1;
}

/* Set the soft limit of the size of a file the process writes to bytes,
 * and *old to the one before. A write past it fails with EFBIG and raises
 * SIGXFSZ. The test's own output goes to a regular file when the suite's
 * does, so each test puts the limit back before its checks. */
static bool limit_file_size(uint64_t bytes, uint64_t *old) {
    uint64_t limit[2];   /* struct rlimit: the soft and the hard limit */
    if (lc_syscall4(SYS_prlimit64, 0, RLIMIT_FSIZE, 0, (int64_t)limit) < 0) return false;
    *old = limit[0];
    limit[0] = bytes;
    return lc_syscall4(SYS_prlimit64, 0, RLIMIT_FSIZE, (int64_t)limit, 0) == 0;
}

/* The path of temporary file n of an atomic write of WRITE_TARGET by
 * thread tid, as <lightc/io.h> names it, into out, of 512 bytes. */
static void temp_path(char *out, int32_t tid, uint32_t n) {
    lc_format f = lc_format_start(out, 512);
    lc_format_add_text(&f, WRITE_DIR "/.target.tmp.");
    lc_format_add_signed(&f, tid);
    lc_format_add_char(&f, '.');
    lc_format_add_unsigned(&f, n);
    lc_format_finish(&f);
}

/* mode is that of a file the call makes, less the umask, plain or atomic:
 * 0600 makes 0600 under the umask of any test run, which leaves the
 * owner's bits, and 0 makes a file of mode 0, which the call still writes.
 * A plain write to a file that is there keeps its mode, and an atomic one
 * gives the new file mode. A mode outside 07777 makes nothing. */
static void test_file_write_flags_mode(void) {
    int32_t umask = process_umask();
    TEST_REQUIRE(umask >= 0);
    TEST_REQUIRE(write_dir_make());

    TEST_ASSERT_OK(lc_file_write_all_flags(WRITE_DIR "/plain", "x", 1, 0600, 0));
    TEST_ASSERT_EQ(info_of(WRITE_DIR "/plain").mode, 0600 & ~umask);
    TEST_ASSERT_OK(lc_file_write_all_flags(WRITE_DIR "/atomic", "x", 1, 0600, LC_FILE_WRITE_ATOMIC));
    TEST_ASSERT_EQ(info_of(WRITE_DIR "/atomic").mode, 0600 & ~umask);
    if ((umask & 0600) == 0) {
        TEST_ASSERT_EQ(info_of(WRITE_DIR "/plain").mode, 0600);
        TEST_ASSERT_EQ(info_of(WRITE_DIR "/atomic").mode, 0600);
    }
    TEST_ASSERT_OK(lc_file_write_all_flags(WRITE_DIR "/wide", "x", 1, 0666,
                                           LC_FILE_WRITE_ATOMIC | LC_FILE_WRITE_NO_SYNC));
    TEST_ASSERT_EQ(info_of(WRITE_DIR "/wide").mode, 0666 & ~umask);
    TEST_ASSERT_OK(lc_file_write_all_flags(WRITE_DIR "/none", "x", 1, 0, LC_FILE_WRITE_ATOMIC));
    TEST_ASSERT_EQ(info_of(WRITE_DIR "/none").mode, 0);

    TEST_REQUIRE_OK(lc_file_write_all(WRITE_TARGET, "old", 3));
    TEST_REQUIRE_EQ(lc_kernel_fchmodat(AT_FDCWD, WRITE_TARGET, 0644, 0), 0);
    TEST_ASSERT_OK(lc_file_write_all_flags(WRITE_TARGET, "new", 3, 0600, 0));
    TEST_ASSERT_EQ(info_of(WRITE_TARGET).mode, 0644);
    TEST_ASSERT_OK(lc_file_write_all_flags(WRITE_TARGET, "newer", 5, 0600, LC_FILE_WRITE_ATOMIC));
    TEST_ASSERT_EQ(info_of(WRITE_TARGET).mode, 0600 & ~umask);
    TEST_ASSERT(file_is(WRITE_TARGET, "newer"));

    static const int32_t bad_modes[] = { 010000, 0100644, -1, 0x7fffffff };
    for (size_t i = 0; i < sizeof bad_modes / sizeof bad_modes[0]; i++) {
        TEST_ASSERT_EQ(lc_file_write_all_flags(WRITE_DIR "/bad", "x", 1, bad_modes[i], 0).error, LC_ERR_INVAL);
        TEST_ASSERT_EQ(lc_file_write_all_flags(WRITE_DIR "/bad", "x", 1, bad_modes[i],
                                               LC_FILE_WRITE_ATOMIC).error, LC_ERR_INVAL);
    }
    TEST_ASSERT_EQ(dir_count(WRITE_DIR), 5);
    write_dir_remove();
}

/* With LC_FILE_WRITE_NOFOLLOW a symlink at the end of the path gives
 * LC_ERR_LOOP, plain, existing-only or atomic, and changes nothing: the
 * link, what it points to and the directory stay as they were. Without it
 * a plain write follows the link, and an atomic one replaces the link
 * itself, leaving what it pointed to, or making nothing where it pointed
 * nowhere. */
static void test_file_write_flags_nofollow(void) {
    TEST_REQUIRE(write_dir_make());
    TEST_REQUIRE_OK(lc_file_write_all(WRITE_TARGET, "old", 3));
    TEST_REQUIRE_EQ(lc_kernel_symlinkat("target", AT_FDCWD, WRITE_DIR "/link"), 0);
    TEST_REQUIRE_EQ(lc_kernel_symlinkat("nowhere", AT_FDCWD, WRITE_DIR "/dangling"), 0);

    static const int32_t refused[] = {
        LC_FILE_WRITE_NOFOLLOW,
        LC_FILE_WRITE_NOFOLLOW | LC_FILE_WRITE_EXISTING,
        LC_FILE_WRITE_NOFOLLOW | LC_FILE_WRITE_ATOMIC,
        LC_FILE_WRITE_NOFOLLOW | LC_FILE_WRITE_ATOMIC | LC_FILE_WRITE_NO_SYNC,
    };
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; i++) {
        TEST_ASSERT_EQ(lc_file_write_all_flags(WRITE_DIR "/link", "new", 3, 0600, refused[i]).error, LC_ERR_LOOP);
        TEST_ASSERT_EQ(lc_file_write_all_flags(WRITE_DIR "/dangling", "new", 3, 0600, refused[i]).error,
                       LC_ERR_LOOP);
    }
    TEST_ASSERT_EQ(info_of(WRITE_DIR "/link").type, LC_DT_LNK);
    TEST_ASSERT_EQ(info_of(WRITE_DIR "/dangling").type, LC_DT_LNK);
    TEST_ASSERT(file_is(WRITE_TARGET, "old"));
    TEST_ASSERT_EQ(dir_count(WRITE_DIR), 3);

    /* A directory at the end: refused before the write. */
    TEST_REQUIRE_EQ(lc_kernel_mkdirat(AT_FDCWD, WRITE_DIR "/sub", 0700), 0);
    TEST_ASSERT_EQ(lc_file_write_all_flags(WRITE_DIR "/sub", "new", 3, 0600,
                                           LC_FILE_WRITE_NOFOLLOW | LC_FILE_WRITE_ATOMIC).error, LC_ERR_ISDIR);
    TEST_ASSERT_EQ(dir_count(WRITE_DIR), 4);

    /* A symlink before the last component is followed. */
    TEST_ASSERT_EQ(lc_kernel_symlinkat("sub", AT_FDCWD, WRITE_DIR "/to-sub"), 0);
    TEST_ASSERT_OK(lc_file_write_all_flags(WRITE_DIR "/to-sub/inside", "in", 2, 0600,
                                           LC_FILE_WRITE_NOFOLLOW | LC_FILE_WRITE_ATOMIC));
    TEST_ASSERT(file_is(WRITE_DIR "/sub/inside", "in"));

    TEST_ASSERT_OK(lc_file_write_all_flags(WRITE_DIR "/link", "new", 3, 0600, 0));
    TEST_ASSERT(file_is(WRITE_TARGET, "new"));
    TEST_ASSERT_EQ(info_of(WRITE_DIR "/link").type, LC_DT_LNK);
    TEST_ASSERT_OK(lc_file_write_all_flags(WRITE_DIR "/link", "newest", 6, 0600, LC_FILE_WRITE_ATOMIC));
    TEST_ASSERT_EQ(info_of(WRITE_DIR "/link").type, LC_DT_REG);
    TEST_ASSERT(file_is(WRITE_DIR "/link", "newest"));
    TEST_ASSERT(file_is(WRITE_TARGET, "new"));
    TEST_ASSERT_OK(lc_file_write_all_flags(WRITE_DIR "/dangling", "made", 4, 0600, LC_FILE_WRITE_ATOMIC));
    TEST_ASSERT_EQ(info_of(WRITE_DIR "/dangling").type, LC_DT_REG);
    TEST_ASSERT_EQ(info_of(WRITE_DIR "/nowhere").type, LC_DT_UNKNOWN);
    TEST_ASSERT_EQ(dir_count(WRITE_DIR), 5);
    write_dir_remove();
}

/* With LC_FILE_WRITE_EXISTING a missing path gives LC_ERR_NOENT and makes
 * nothing, and a file that is there is rewritten: the same file, truncated,
 * its mode kept. A file of the kernel's takes its value so, and a missing
 * one of /proc gives LC_ERR_NOENT too. With LC_FILE_WRITE_ATOMIC it is
 * refused, and nothing changes. */
static void test_file_write_flags_existing(void) {
    TEST_REQUIRE(write_dir_make());
    TEST_ASSERT_EQ(lc_file_write_all_flags(WRITE_DIR "/missing", "1", 1, 0644,
                                           LC_FILE_WRITE_EXISTING).error, LC_ERR_NOENT);
    TEST_ASSERT_EQ(lc_file_write_all_flags(WRITE_DIR "/missing", "1", 1, 0644,
                                           LC_FILE_WRITE_EXISTING | LC_FILE_WRITE_NOFOLLOW).error, LC_ERR_NOENT);
    TEST_ASSERT_EQ(lc_file_write_all_flags(WRITE_DIR "/missing/file", "1", 1, 0644,
                                           LC_FILE_WRITE_EXISTING).error, LC_ERR_NOENT);
    TEST_ASSERT_EQ(dir_count(WRITE_DIR), 0);

    TEST_REQUIRE_OK(lc_file_write_all(WRITE_TARGET, "a longer old text", 17));
    TEST_REQUIRE_EQ(lc_kernel_fchmodat(AT_FDCWD, WRITE_TARGET, 0640, 0), 0);
    uint64_t inode = info_of(WRITE_TARGET).inode;
    lc_result r = lc_file_write_all_flags(WRITE_TARGET, "short", 5, 0600, LC_FILE_WRITE_EXISTING);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 5);
    TEST_ASSERT(file_is(WRITE_TARGET, "short"));
    TEST_ASSERT_EQ(info_of(WRITE_TARGET).mode, 0640);
    TEST_ASSERT_EQ(info_of(WRITE_TARGET).inode, inode);

    TEST_ASSERT_EQ(lc_file_write_all_flags(WRITE_TARGET, "atomic", 6, 0600,
                                           LC_FILE_WRITE_EXISTING | LC_FILE_WRITE_ATOMIC).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_file_write_all_flags(WRITE_DIR "/missing", "atomic", 6, 0600,
                                           LC_FILE_WRITE_EXISTING | LC_FILE_WRITE_ATOMIC).error, LC_ERR_INVAL);
    TEST_ASSERT(file_is(WRITE_TARGET, "short"));
    TEST_ASSERT_EQ(info_of(WRITE_TARGET).inode, inode);
    TEST_ASSERT_EQ(dir_count(WRITE_DIR), 1);

    char value[32];
    int64_t n = read_file("/proc/self/oom_score_adj", value, sizeof value);
    TEST_ASSERT(n > 0);
    if (n > 0)
        TEST_ASSERT_OK(lc_file_write_all_flags("/proc/self/oom_score_adj", value, (size_t)n, 0,
                                               LC_FILE_WRITE_EXISTING));
    TEST_ASSERT_EQ(lc_file_write_all_flags("/proc/self/lightc-no-such-file", "1", 1, 0644,
                                           LC_FILE_WRITE_EXISTING).error, LC_ERR_NOENT);
    write_dir_remove();
}

/* A flag lightc does not know gives LC_ERR_INVAL, and so does a path an
 * atomic write cannot replace, each before it opens anything:
 * LC_ERR_NOENT for "", LC_ERR_ISDIR for one that names a directory, and
 * LC_ERR_NAMETOOLONG for a directory part of 4096 bytes. Where the
 * directory is missing or no directory, its open fails. */
static void test_file_write_flags_refused(void) {
    TEST_REQUIRE(write_dir_make());
    TEST_REQUIRE_OK(lc_file_write_all(WRITE_DIR "/file", "x", 1));
    static const int32_t unknown[] = { 0x20, 0x40000000, -1 };
    for (size_t i = 0; i < sizeof unknown / sizeof unknown[0]; i++)
        TEST_ASSERT_EQ(lc_file_write_all_flags(WRITE_TARGET, "x", 1, 0600, unknown[i]).error, LC_ERR_INVAL);

    static char too_long[4200];
    size_t at = 0;
    while (at < 4098) {   /* a directory part of 4097 bytes */
        too_long[at++] = 'a';
        too_long[at++] = '/';
    }
    too_long[at++] = 'x';
    too_long[at] = '\0';
    static const struct { const char *path; int32_t error; } paths[] = {
        { "", LC_ERR_NOENT },
        { "/", LC_ERR_ISDIR },
        { WRITE_DIR "/", LC_ERR_ISDIR },
        { WRITE_DIR "/new/", LC_ERR_ISDIR },
        { WRITE_DIR "/.", LC_ERR_ISDIR },
        { WRITE_DIR "/..", LC_ERR_ISDIR },
        { ".", LC_ERR_ISDIR },
        { "..", LC_ERR_ISDIR },
        { WRITE_DIR "/missing/x", LC_ERR_NOENT },
        { WRITE_DIR "/file/x", LC_ERR_NOTDIR },
        { too_long, LC_ERR_NAMETOOLONG },
    };
    for (size_t i = 0; i < sizeof paths / sizeof paths[0]; i++)
        TEST_ASSERT_EQ(lc_file_write_all_flags(paths[i].path, "x", 1, 0600, LC_FILE_WRITE_ATOMIC).error,
                       paths[i].error);
    TEST_ASSERT_EQ(dir_count(WRITE_DIR), 1);

    /* LC_FILE_WRITE_NO_SYNC alone is a plain write. */
    TEST_ASSERT_OK(lc_file_write_all_flags(WRITE_TARGET, "plain", 5, 0600, LC_FILE_WRITE_NO_SYNC));
    TEST_ASSERT(file_is(WRITE_TARGET, "plain"));
    write_dir_remove();
}

/* An atomic write makes the file, or replaces it with a new one, and
 * leaves nothing else in the directory; a reader that has the old one
 * open reads it whole. An empty write, and one of NO_SYNC, are the same.
 * A last component of 250 bytes has a temporary file of 200 of them; a
 * path with no slash is in the current directory. */
static void test_file_write_atomic_replace(void) {
    TEST_REQUIRE(write_dir_make());
    lc_result r = lc_file_write_all_flags(WRITE_TARGET, "first", 5, 0600, LC_FILE_WRITE_ATOMIC);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 5);
    TEST_ASSERT(file_is(WRITE_TARGET, "first"));
    TEST_ASSERT_EQ(dir_count(WRITE_DIR), 1);
    uint64_t first = info_of(WRITE_TARGET).inode;

    lc_sysret old_fd = lc_kernel_open_file(WRITE_TARGET, O_RDONLY | O_CLOEXEC, 0);
    TEST_REQUIRE(old_fd >= 0);
    r = lc_file_write_all_flags(WRITE_TARGET, "second version", 14, 0600, LC_FILE_WRITE_ATOMIC);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 14);
    TEST_ASSERT(file_is(WRITE_TARGET, "second version"));
    TEST_ASSERT(info_of(WRITE_TARGET).inode != first);
    TEST_ASSERT_EQ(dir_count(WRITE_DIR), 1);
    char old[16];
    TEST_ASSERT_EQ(lc_kernel_read_all((int32_t)old_fd, old, sizeof old), 5);
    TEST_ASSERT_STR_EQ(old, 5, "first", 5);
    lc_kernel_close_file((int32_t)old_fd);

    r = lc_file_write_all_flags(WRITE_TARGET, "", 0, 0600, LC_FILE_WRITE_ATOMIC);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 0);
    TEST_ASSERT(file_is(WRITE_TARGET, ""));
    TEST_ASSERT_OK(lc_file_write_all_flags(WRITE_TARGET, "volatile", 8, 0600,
                                           LC_FILE_WRITE_ATOMIC | LC_FILE_WRITE_NO_SYNC));
    TEST_ASSERT(file_is(WRITE_TARGET, "volatile"));
    TEST_ASSERT_EQ(dir_count(WRITE_DIR), 1);

    char long_name[512];
    lc_format f = lc_format_start(long_name, sizeof long_name);
    lc_format_add_text(&f, WRITE_DIR "/");
    lc_format_add_repeat(&f, 'n', 250);
    lc_format_finish(&f);
    TEST_ASSERT_OK(lc_file_write_all_flags(long_name, "long", 4, 0600, LC_FILE_WRITE_ATOMIC));
    TEST_ASSERT(file_is(long_name, "long"));
    TEST_ASSERT_EQ(dir_count(WRITE_DIR), 2);

    TEST_REQUIRE_EQ(lc_kernel_chdir(WRITE_DIR), 0);
    TEST_ASSERT_OK(lc_file_write_all_flags("here", "here", 4, 0600, LC_FILE_WRITE_ATOMIC));
    TEST_ASSERT_OK(lc_file_write_all_flags(".//there", "there", 5, 0600, LC_FILE_WRITE_ATOMIC));
    TEST_REQUIRE_EQ(lc_kernel_chdir("../.."), 0);
    TEST_ASSERT(file_is(WRITE_DIR "/here", "here"));
    TEST_ASSERT(file_is(WRITE_DIR "/there", "there"));
    TEST_ASSERT_EQ(dir_count(WRITE_DIR), 4);
    write_dir_remove();
}

/* A rename that fails, as over a directory, comes after the write: the
 * temporary file is removed, and the directory is as it was. A directory
 * the caller cannot write gets no file at all. */
static void test_file_write_atomic_rename_fails(void) {
    TEST_REQUIRE(write_dir_make());
    TEST_REQUIRE_EQ(lc_kernel_mkdirat(AT_FDCWD, WRITE_DIR "/full", 0700), 0);
    TEST_REQUIRE_OK(lc_file_write_all(WRITE_DIR "/full/inside", "kept", 4));
    TEST_REQUIRE_EQ(lc_kernel_mkdirat(AT_FDCWD, WRITE_DIR "/empty", 0700), 0);
    TEST_ASSERT_EQ(lc_file_write_all_flags(WRITE_DIR "/full", "data", 4, 0600, LC_FILE_WRITE_ATOMIC).error,
                   LC_ERR_ISDIR);
    TEST_ASSERT_EQ(lc_file_write_all_flags(WRITE_DIR "/empty", "data", 4, 0600, LC_FILE_WRITE_ATOMIC).error,
                   LC_ERR_ISDIR);
    TEST_ASSERT_EQ(dir_count(WRITE_DIR), 2);
    TEST_ASSERT_EQ(info_of(WRITE_DIR "/empty").type, LC_DT_DIR);
    TEST_ASSERT(file_is(WRITE_DIR "/full/inside", "kept"));

    /* Root writes in any directory, so there is nothing to see as root. */
    if (lc_kernel_getuid() != 0) {
        TEST_REQUIRE_EQ(lc_kernel_fchmodat(AT_FDCWD, WRITE_DIR "/empty", 0500, 0), 0);
        TEST_ASSERT_EQ(lc_file_write_all_flags(WRITE_DIR "/empty/file", "data", 4, 0600,
                                               LC_FILE_WRITE_ATOMIC).error, LC_ERR_ACCES);
        TEST_ASSERT_EQ(dir_count(WRITE_DIR "/empty"), 0);
        TEST_REQUIRE_EQ(lc_kernel_fchmodat(AT_FDCWD, WRITE_DIR "/empty", 0700, 0), 0);
    }
    write_dir_remove();
}

/* A temporary file's name that is taken, by a file of another writer or a
 * symlink, is not used: O_EXCL takes neither, so the write goes on with
 * the next, and what has the names stays as it was. With all 64 names of
 * the thread taken, LC_ERR_EXIST, and path as it was. */
static void test_file_write_atomic_temp_taken(void) {
    TEST_REQUIRE(write_dir_make());
    TEST_REQUIRE_OK(lc_file_write_all(WRITE_TARGET, "old", 3));
    TEST_REQUIRE_OK(lc_file_write_all(WRITE_DIR "/victim", "keep", 4));
    int32_t tid = lc_kernel_get_thread_id();
    char name[512];
    temp_path(name, tid, 0);
    TEST_REQUIRE_OK(lc_file_write_all(name, "planted", 7));
    temp_path(name, tid, 1);
    TEST_REQUIRE_EQ(lc_kernel_symlinkat("victim", AT_FDCWD, name), 0);

    TEST_ASSERT_OK(lc_file_write_all_flags(WRITE_TARGET, "new", 3, 0600, LC_FILE_WRITE_ATOMIC));
    TEST_ASSERT(file_is(WRITE_TARGET, "new"));
    TEST_ASSERT(file_is(WRITE_DIR "/victim", "keep"));
    temp_path(name, tid, 0);
    TEST_ASSERT(file_is(name, "planted"));
    temp_path(name, tid, 1);
    TEST_ASSERT_EQ(info_of(name).type, LC_DT_LNK);
    TEST_ASSERT_EQ(dir_count(WRITE_DIR), 4);

    for (uint32_t n = 2; n < 64; n++) {
        temp_path(name, tid, n);
        TEST_REQUIRE_OK(lc_file_write_all(name, "planted", 7));
    }
    TEST_ASSERT_EQ(lc_file_write_all_flags(WRITE_TARGET, "newer", 5, 0600, LC_FILE_WRITE_ATOMIC).error,
                   LC_ERR_EXIST);
    TEST_ASSERT(file_is(WRITE_TARGET, "new"));
    TEST_ASSERT(file_is(WRITE_DIR "/victim", "keep"));
    TEST_ASSERT_EQ(dir_count(WRITE_DIR), 66);
    write_dir_remove();
}

/* A replace that fails mid-write, at the file size limit with SIGXFSZ
 * ignored: the first write takes 4096 bytes, the next fails with EFBIG.
 * The temporary file goes, and path keeps its content. A plain write fails
 * the same way, but leaves the part it wrote. */
static void test_file_write_atomic_fails_midway(void) {
    TEST_REQUIRE(write_dir_make());
    TEST_REQUIRE_OK(lc_file_write_all_flags(WRITE_TARGET, "old content", 11, 0600, LC_FILE_WRITE_ATOMIC));
    TEST_REQUIRE_OK(lc_signal_ignore(TEST_SIGXFSZ));
    static char big[65536];
    lc_bytes_fill(big, 'b', sizeof big);
    uint64_t old_limit;
    TEST_REQUIRE(limit_file_size(4096, &old_limit));
    int32_t durable = lc_file_write_all_flags(WRITE_TARGET, big, sizeof big, 0600, LC_FILE_WRITE_ATOMIC).error;
    int64_t durable_count = dir_count(WRITE_DIR);
    int32_t no_sync = lc_file_write_all_flags(WRITE_TARGET, big, sizeof big, 0600,
                                              LC_FILE_WRITE_ATOMIC | LC_FILE_WRITE_NO_SYNC).error;
    int64_t no_sync_count = dir_count(WRITE_DIR);
    int32_t plain = lc_file_write_all_flags(WRITE_DIR "/plain", big, sizeof big, 0600, 0).error;
    uint64_t dummy;
    TEST_REQUIRE(limit_file_size(old_limit, &dummy));

    TEST_ASSERT_EQ(durable, LC_ERR_FBIG);
    TEST_ASSERT_EQ(durable_count, 1);
    TEST_ASSERT_EQ(no_sync, LC_ERR_FBIG);
    TEST_ASSERT_EQ(no_sync_count, 1);
    TEST_ASSERT(file_is(WRITE_TARGET, "old content"));
    TEST_ASSERT_EQ(plain, LC_ERR_FBIG);
    TEST_ASSERT_EQ(info_of(WRITE_DIR "/plain").size, 4096);
    write_dir_remove();
}

/* What see_write_dir_fds found: the target and the open flags of each fd
 * of the process on WRITE_DIR or a file in it. */
#define SEEN_MAX 8
static volatile int32_t seen_count;
static char    seen_target[SEEN_MAX][256];
static int64_t seen_flags[SEEN_MAX];

/* The octal flags of /proc/self/fdinfo/fd, or -1, with system calls alone. */
static int64_t fdinfo_flags(int64_t fd) {
    static char info[1024];
    char path[64];
    lc_format f = lc_format_start(path, sizeof path);
    lc_format_add_text(&f, "/proc/self/fdinfo/");
    lc_format_add_signed(&f, fd);
    lc_format_finish(&f);
    int64_t n = read_file(path, info, sizeof info);
    if (n <= 0) return -1;
    int64_t at = lc_string_find_substring(info, (size_t)n, "flags:", 6);
    if (at < 0) return -1;
    size_t i = (size_t)at + 6;
    while (i < (size_t)n && (info[i] == ' ' || info[i] == '\t')) i++;
    int64_t flags = 0;
    while (i < (size_t)n && info[i] >= '0' && info[i] <= '7') flags = flags * 8 + (info[i++] - '0');
    return flags;
}

/* A SIGXFSZ handler, which runs as the write past the limit returns, in
 * the middle of the call: it notes the fds the call holds then. */
static void see_write_dir_fds(int signo) {
    (void)signo;
    for (int64_t fd = 0; fd < 256 && seen_count < SEEN_MAX; fd++) {
        char path[64], target[256];
        lc_format f = lc_format_start(path, sizeof path);
        lc_format_add_text(&f, "/proc/self/fd/");
        lc_format_add_signed(&f, fd);
        lc_format_finish(&f);
        lc_sysret n = lc_kernel_readlinkat(AT_FDCWD, path, target, sizeof target - 1);
        if (n <= 0) continue;
        if (!lc_string_contains(target, (size_t)n, "/test_io_write.dir", 18)) continue;
        target[n] = '\0';
        lc_bytes_copy(seen_target[seen_count], target, (size_t)n + 1);
        seen_flags[seen_count] = fdinfo_flags(fd);
        seen_count++;
    }
}

/* The fds lc_file_write_all_flags holds are close-on-exec, as every fd a
 * module of lightc opens is: an atomic write's directory and temporary
 * file, and a plain write's file. A SIGXFSZ handler sees them in the call,
 * at the file size limit. */
static void test_file_write_flags_close_on_exec(void) {
    TEST_REQUIRE(write_dir_make());
    TEST_REQUIRE_OK(lc_signal_handle(TEST_SIGXFSZ, see_write_dir_fds));
    static char big[8192];
    uint64_t old_limit, dummy;
    TEST_REQUIRE(limit_file_size(4096, &old_limit));
    seen_count = 0;
    int32_t atomic = lc_file_write_all_flags(WRITE_TARGET, big, sizeof big, 0600, LC_FILE_WRITE_ATOMIC).error;
    int32_t atomic_seen = seen_count;
    TEST_REQUIRE(limit_file_size(old_limit, &dummy));

    TEST_ASSERT_EQ(atomic, LC_ERR_FBIG);
    TEST_ASSERT_EQ(atomic_seen, 2);
    bool dir = false, temp = false;
    for (int32_t i = 0; i < atomic_seen && i < SEEN_MAX; i++) {
        size_t n = lc_string_length(seen_target[i]);
        if (lc_string_ends_with(seen_target[i], n, "/test_io_write.dir", 18)) dir = true;
        if (lc_string_contains(seen_target[i], n, "/test_io_write.dir/.target.tmp.", 31)) temp = true;
        TEST_ASSERT(seen_flags[i] >= 0 && (seen_flags[i] & O_CLOEXEC) != 0);
    }
    TEST_ASSERT(dir);
    TEST_ASSERT(temp);

    TEST_REQUIRE(limit_file_size(4096, &old_limit));
    seen_count = 0;
    int32_t plain = lc_file_write_all_flags(WRITE_DIR "/plain", big, sizeof big, 0600, LC_FILE_WRITE_NOFOLLOW).error;
    TEST_REQUIRE(limit_file_size(old_limit, &dummy));
    TEST_ASSERT_EQ(plain, LC_ERR_FBIG);
    TEST_ASSERT_EQ(seen_count, 1);
    TEST_ASSERT(seen_flags[0] >= 0 && (seen_flags[0] & O_CLOEXEC) != 0);
    TEST_ASSERT_OK(lc_signal_reset(TEST_SIGXFSZ));
    write_dir_remove();
}

/* Version v of the file that test_file_write_atomic_reader replaces: v in
 * its first 4 bytes, then a fill byte of v's, to a size of v's, so that a
 * part of one, or parts of two, is not a version. */
#define READER_VERSIONS  1000
#define READER_MAX_SIZE  (8192 + 15 * 512)

static size_t version_size(uint32_t v) { return 8192 + (v % 16) * 512; }
static uint8_t version_fill(uint32_t v) { return (uint8_t)(v * 37 + 11); }

static void version_make(uint8_t *buf, uint32_t v) {
    lc_bytes_copy(buf, &v, sizeof v);
    lc_bytes_fill(buf + sizeof v, version_fill(v), version_size(v) - sizeof v);
}

/* Are the n bytes of buf a whole version? Sets *v to it. */
static bool version_whole(const uint8_t *buf, size_t n, uint32_t *v) {
    if (n < sizeof *v) return false;
    lc_bytes_copy(v, buf, sizeof *v);
    if (*v > READER_VERSIONS || n != version_size(*v)) return false;
    uint8_t fill = version_fill(*v);
    for (size_t i = sizeof *v; i < n; i++)
        if (buf[i] != fill) return false;
    return true;
}

/* What the reader saw. */
static volatile int32_t reader_stop;
static uint64_t reader_reads, reader_partial, reader_missing, reader_backwards, reader_versions;

/* Read the file whole, again and again, until reader_stop: each read must
 * be a whole version, no older than the one before it. */
static int32_t poll_versions(void *arg) {
    (void)arg;
    static uint8_t buf[READER_MAX_SIZE + 1];
    uint32_t last = 0;
    while (!__atomic_load_n(&reader_stop, __ATOMIC_ACQUIRE)) {
        lc_sysret fd = lc_kernel_open_file(WRITE_TARGET, O_RDONLY | O_CLOEXEC, 0);
        if (fd < 0) {
            reader_missing++;
            continue;
        }
        lc_sysret n = lc_kernel_read_all((int32_t)fd, buf, sizeof buf);
        lc_kernel_close_file((int32_t)fd);
        uint32_t v;
        if (n < 0 || !version_whole(buf, (size_t)n, &v)) {
            reader_partial++;
            continue;
        }
        if (v < last) reader_backwards++;
        if (v != last) reader_versions++;
        last = v;
        reader_reads++;
    }
    return 0;
}

/* A reader that polls the file through 1000 atomic replaces never finds
 * it missing or a part of one, nor a version older than one it read. Every
 * other replace is of LC_FILE_WRITE_NO_SYNC, which readers see the same. */
static void test_file_write_atomic_reader(void) {
    TEST_REQUIRE(write_dir_make());
    static uint8_t version[READER_MAX_SIZE];
    version_make(version, 0);
    TEST_REQUIRE_OK(lc_file_write_all_flags(WRITE_TARGET, version, version_size(0), 0600, LC_FILE_WRITE_ATOMIC));

    reader_stop = 0;
    lc_thread reader;
    TEST_REQUIRE_OK(lc_thread_create(&reader, poll_versions, NULL));
    uint32_t failed = 0;
    for (uint32_t v = 1; v <= READER_VERSIONS; v++) {
        version_make(version, v);
        int32_t flags = LC_FILE_WRITE_ATOMIC | (v % 2 ? LC_FILE_WRITE_NO_SYNC : 0);
        if (lc_is_err(lc_file_write_all_flags(WRITE_TARGET, version, version_size(v), 0600, flags)))
            failed++;
    }
    __atomic_store_n(&reader_stop, 1, __ATOMIC_RELEASE);
    lc_thread_join(&reader);

    _test_print_text("  ");
    lc_print_unsigned(TEST_FD, reader_reads);
    _test_print_text(" whole reads saw ");
    lc_print_unsigned(TEST_FD, reader_versions);
    _test_print_text(" of the versions\n");
    TEST_ASSERT_EQ(failed, 0);
    TEST_ASSERT_EQ(reader_partial, 0);
    TEST_ASSERT_EQ(reader_missing, 0);
    TEST_ASSERT_EQ(reader_backwards, 0);
    TEST_ASSERT(reader_versions >= 2);

    static uint8_t last[READER_MAX_SIZE + 1];
    int64_t n = read_file(WRITE_TARGET, last, sizeof last);
    uint32_t v = 0;
    TEST_ASSERT(n > 0 && version_whole(last, (size_t)n, &v));
    TEST_ASSERT_EQ(v, READER_VERSIONS);
    TEST_ASSERT_EQ(dir_count(WRITE_DIR), 1);
    write_dir_remove();
}

/* Writers at once, four threads and a process, each with 25 atomic
 * replaces of one file: none collides with another, each write succeeds,
 * and the file ends whole, one writer's, with nothing else left. */
#define CONCURRENT_WRITES 25
#define CONCURRENT_SIZE   4096
static volatile int32_t concurrent_failures;

static int32_t write_as(void *arg) {
    uint8_t who = (uint8_t)(uintptr_t)arg;
    static uint8_t contents[5][CONCURRENT_SIZE];
    lc_bytes_fill(contents[who], (uint8_t)('A' + who), CONCURRENT_SIZE);
    int32_t failures = 0;
    for (int i = 0; i < CONCURRENT_WRITES; i++)
        if (lc_is_err(lc_file_write_all_flags(WRITE_TARGET, contents[who], CONCURRENT_SIZE, 0600,
                                              LC_FILE_WRITE_ATOMIC)))
            failures++;
    __atomic_fetch_add(&concurrent_failures, failures, __ATOMIC_RELAXED);
    return failures;
}

static void test_file_write_atomic_concurrent(void) {
    TEST_REQUIRE(write_dir_make());
    concurrent_failures = 0;
    lc_sysret pid = lc_kernel_fork();
    TEST_REQUIRE(pid >= 0);
    if (pid == 0) lc_kernel_exit(write_as((void *)(uintptr_t)4) == 0 ? 0 : 1);
    lc_thread threads[4];
    for (uintptr_t i = 0; i < 4; i++) TEST_REQUIRE_OK(lc_thread_create(&threads[i], write_as, (void *)i));
    for (int i = 0; i < 4; i++) lc_thread_join(&threads[i]);
    int32_t status = -1;
    (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
    TEST_ASSERT_EQ(status, 0);
    TEST_ASSERT_EQ(concurrent_failures, 0);

    static uint8_t final[CONCURRENT_SIZE + 1];
    int64_t n = read_file(WRITE_TARGET, final, sizeof final);
    TEST_ASSERT_EQ(n, CONCURRENT_SIZE);
    bool whole = n == CONCURRENT_SIZE && final[0] >= 'A' && final[0] <= 'E';
    for (int64_t i = 1; whole && i < n; i++) whole = final[i] == final[0];
    TEST_ASSERT(whole);
    TEST_ASSERT_EQ(dir_count(WRITE_DIR), 1);
    write_dir_remove();
}

/* An atomic write with LC_FILE_WRITE_NO_SYNC opens its directory O_PATH,
 * so a directory the caller may write and search but not read takes one;
 * without the flag the fsync needs it open to read, and the write gives
 * LC_ERR_ACCES, with nothing made. Root reads any directory, so as root
 * only the write with the flag is checked. */
static void test_file_write_atomic_no_sync_needs_no_read(void) {
    TEST_REQUIRE(write_dir_make());
    TEST_REQUIRE_EQ(lc_kernel_mkdirat(AT_FDCWD, WRITE_DIR "/unread", 0300), 0);
    TEST_REQUIRE_EQ(lc_kernel_fchmodat(AT_FDCWD, WRITE_DIR "/unread", 0300, 0), 0);
    TEST_ASSERT_OK(lc_file_write_all_flags(WRITE_DIR "/unread/f", "volatile", 8, 0600,
                                           LC_FILE_WRITE_ATOMIC | LC_FILE_WRITE_NO_SYNC));
    TEST_ASSERT_OK(lc_file_write_all_flags(WRITE_DIR "/unread/f", "again", 5, 0600,
                                           LC_FILE_WRITE_ATOMIC | LC_FILE_WRITE_NO_SYNC | LC_FILE_WRITE_NOFOLLOW));
    if (lc_kernel_getuid() != 0) {
        TEST_ASSERT_EQ(lc_file_write_all_flags(WRITE_DIR "/unread/g", "durable", 7, 0600,
                                               LC_FILE_WRITE_ATOMIC).error, LC_ERR_ACCES);
        TEST_ASSERT_EQ(info_of(WRITE_DIR "/unread/g").type, LC_DT_UNKNOWN);
    }
    TEST_ASSERT_EQ(lc_kernel_fchmodat(AT_FDCWD, WRITE_DIR "/unread", 0700, 0), 0);
    TEST_ASSERT(file_is(WRITE_DIR "/unread/f", "again"));
    TEST_ASSERT_EQ(dir_count(WRITE_DIR "/unread"), 1);
    write_dir_remove();
}

/* lc_file_sync_parent syncs the directory that holds path, which need not
 * exist: a path with no slash is in ".", the slashes at the end are
 * dropped first, so "missing/" is in WRITE_DIR while "missing/x" is in a
 * directory that is not there, and "/" holds itself. /proc has no fsync. */
static void test_file_sync_parent(void) {
    TEST_REQUIRE(write_dir_make());
    TEST_REQUIRE_OK(lc_file_write_all(WRITE_TARGET, "x", 1));
    lc_result r = lc_file_sync_parent(WRITE_TARGET);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 0);
    static const char *const synced[] = {
        WRITE_DIR "/missing", WRITE_DIR "/missing/", WRITE_DIR "/missing//", WRITE_DIR "/",
        "build//test_io_write.dir", "/", "//", "/no-such-file-of-lightc",
    };
    for (size_t i = 0; i < sizeof synced / sizeof synced[0]; i++) TEST_ASSERT_OK(lc_file_sync_parent(synced[i]));

    TEST_REQUIRE_EQ(lc_kernel_chdir(WRITE_DIR), 0);
    TEST_ASSERT_OK(lc_file_sync_parent("target"));
    TEST_ASSERT_OK(lc_file_sync_parent("missing"));
    TEST_ASSERT_OK(lc_file_sync_parent("missing/"));
    TEST_ASSERT_OK(lc_file_sync_parent(".."));
    TEST_REQUIRE_EQ(lc_kernel_chdir("../.."), 0);

    static char too_long[4200];
    size_t at = 0;
    while (at < 4098) {   /* a directory part of 4097 bytes */
        too_long[at++] = 'a';
        too_long[at++] = '/';
    }
    too_long[at++] = 'x';
    too_long[at] = '\0';
    TEST_ASSERT_EQ(lc_file_sync_parent("").error, LC_ERR_NOENT);
    TEST_ASSERT_EQ(lc_file_sync_parent(WRITE_DIR "/missing/x").error, LC_ERR_NOENT);
    TEST_ASSERT_EQ(lc_file_sync_parent(WRITE_TARGET "/x").error, LC_ERR_NOTDIR);
    TEST_ASSERT_EQ(lc_file_sync_parent(too_long).error, LC_ERR_NAMETOOLONG);
    TEST_ASSERT_EQ(lc_file_sync_parent("/proc/self").error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(dir_count(WRITE_DIR), 1);
    write_dir_remove();
}

/* ===== File helpers ===== */

/*
 * Each test of these makes HELPER_DIR, empty, at its start, and removes it
 * with what it holds, up to HELPER_DEPTH levels down, at its end. A test
 * that takes a permission bit away puts it back before its end.
 */
#define HELPER_DIR    "build/test_io_helpers.dir"
#define HELPER_DEPTH  8

/* Make HELPER_DIR, empty: true when it is there. */
static bool helper_dir_make(void) {
    (void)dir_empty_out(HELPER_DIR, HELPER_DEPTH);
    (void)lc_kernel_unlinkat(AT_FDCWD, HELPER_DIR, AT_REMOVEDIR);
    return lc_kernel_mkdirat(AT_FDCWD, HELPER_DIR, 0700) == 0;
}

/* Remove HELPER_DIR and what it holds. */
static void helper_dir_remove(void) {
    TEST_ASSERT(dir_empty_out(HELPER_DIR, HELPER_DEPTH));
    TEST_ASSERT_EQ(lc_kernel_unlinkat(AT_FDCWD, HELPER_DIR, AT_REMOVEDIR), 0);
}

/* Make a FIFO at path, of mode 0600 less the umask. */
static bool make_fifo(const char *path) {
    return lc_kernel_mknodat(AT_FDCWD, path, S_IFIFO | 0600, 0) == 0;
}

/* A relative path of length bytes, of components of 100 'a's, into out,
 * which has room for length + 1. */
static void long_path(char *out, size_t length) {
    for (size_t i = 0; i < length; i++) out[i] = (i % 101 == 100) ? '/' : 'a';
    out[length] = '\0';
}

/* Check that call answers answer, with error 0. */
#define ASSERT_ANSWER(call, answer) do {          \
        lc_result answer_ = (call);                \
        TEST_ASSERT_EQ(answer_.error, 0);          \
        TEST_ASSERT_EQ(answer_.value, (answer));   \
    } while (0)

/* Check that call fails with the error code, with the value done. */
#define ASSERT_ERROR(call, code, done) do {       \
        lc_result failed_ = (call);                \
        TEST_ASSERT_EQ(failed_.error, (code));     \
        TEST_ASSERT_EQ(failed_.value, (done));     \
    } while (0)

/* lc_file_exists and lc_file_is_directory: yes and no for each type of
 * file, a symlink followed at the end, a dangling one and "file/x" a no
 * with error 0, and a loop, a name too long and a directory the caller may
 * not search each an error, which is no "no". */
static void test_file_exists_and_is_directory(void) {
    TEST_REQUIRE(helper_dir_make());
    TEST_REQUIRE_OK(lc_file_write_all(HELPER_DIR "/file", "x", 1));
    TEST_REQUIRE_EQ(lc_kernel_mkdirat(AT_FDCWD, HELPER_DIR "/dir", 0700), 0);
    TEST_REQUIRE(make_fifo(HELPER_DIR "/fifo"));
    TEST_REQUIRE_EQ(lc_kernel_symlinkat("file", AT_FDCWD, HELPER_DIR "/to-file"), 0);
    TEST_REQUIRE_EQ(lc_kernel_symlinkat("dir", AT_FDCWD, HELPER_DIR "/to-dir"), 0);
    TEST_REQUIRE_EQ(lc_kernel_symlinkat("missing", AT_FDCWD, HELPER_DIR "/dangling"), 0);
    TEST_REQUIRE_EQ(lc_kernel_symlinkat("loop", AT_FDCWD, HELPER_DIR "/loop"), 0);

    static const struct { const char *path; int64_t exists, is_directory; } answers[] = {
        { HELPER_DIR "/file",        1, 0 },
        { HELPER_DIR "/dir",         1, 1 },
        { HELPER_DIR "/dir/",        1, 1 },
        { HELPER_DIR "/fifo",        1, 0 },   /* statx opens nothing: no block */
        { HELPER_DIR "/to-file",     1, 0 },
        { HELPER_DIR "/to-dir",      1, 1 },
        { HELPER_DIR "/to-dir/",     1, 1 },
        { HELPER_DIR "/dangling",    0, 0 },   /* LC_ERR_NOENT at its target */
        { HELPER_DIR "/missing",     0, 0 },
        { HELPER_DIR "/missing/x",   0, 0 },
        { HELPER_DIR "/file/x",      0, 0 },   /* LC_ERR_NOTDIR */
        { HELPER_DIR "/file/",       0, 0 },   /* LC_ERR_NOTDIR */
        { HELPER_DIR "/to-file/x",   0, 0 },   /* LC_ERR_NOTDIR */
        { "",                        0, 0 },
        { "/",                       1, 1 },
        { ".",                       1, 1 },
        { "/proc/self",              1, 1 },
        { "/dev/null",               1, 0 },
    };
    for (size_t i = 0; i < sizeof answers / sizeof answers[0]; i++) {
        ASSERT_ANSWER(lc_file_exists(answers[i].path), answers[i].exists);
        ASSERT_ANSWER(lc_file_is_directory(answers[i].path), answers[i].is_directory);
    }

    ASSERT_ERROR(lc_file_exists(HELPER_DIR "/loop"), LC_ERR_LOOP, 0);
    ASSERT_ERROR(lc_file_is_directory(HELPER_DIR "/loop"), LC_ERR_LOOP, 0);
    static char name[300], too_long[4200];
    lc_bytes_fill(name, 'n', sizeof name - 1);
    name[sizeof name - 1] = '\0';
    ASSERT_ERROR(lc_file_exists(name), LC_ERR_NAMETOOLONG, 0);
    ASSERT_ERROR(lc_file_is_directory(name), LC_ERR_NAMETOOLONG, 0);
    long_path(too_long, 4096);
    ASSERT_ERROR(lc_file_exists(too_long), LC_ERR_NAMETOOLONG, 0);
    ASSERT_ERROR(lc_file_is_directory(too_long), LC_ERR_NAMETOOLONG, 0);

    /* A directory the caller may search but not read is still one, and
     * one it may not search hides what it holds: LC_ERR_ACCES, not a no.
     * Root may search any, so there is nothing to see as root. */
    TEST_REQUIRE_EQ(lc_kernel_fchmodat(AT_FDCWD, HELPER_DIR "/dir", 0100, 0), 0);
    ASSERT_ANSWER(lc_file_is_directory(HELPER_DIR "/dir"), 1);
    if (lc_kernel_getuid() != 0) {
        TEST_REQUIRE_EQ(lc_kernel_fchmodat(AT_FDCWD, HELPER_DIR "/dir", 0600, 0), 0);
        ASSERT_ANSWER(lc_file_is_directory(HELPER_DIR "/dir"), 1);
        ASSERT_ERROR(lc_file_exists(HELPER_DIR "/dir/x"), LC_ERR_ACCES, 0);
        ASSERT_ERROR(lc_file_is_directory(HELPER_DIR "/dir/x"), LC_ERR_ACCES, 0);
        ASSERT_ERROR(lc_file_exists(HELPER_DIR "/to-dir/x"), LC_ERR_ACCES, 0);
    }
    TEST_REQUIRE_EQ(lc_kernel_fchmodat(AT_FDCWD, HELPER_DIR "/dir", 0700, 0), 0);
    helper_dir_remove();
}

/* lc_directory_is_empty tells an empty directory from one that holds a
 * dot-file, or any other entry, follows a symlink at the end, and gives an
 * error, no answer, for what is no directory, without opening a FIFO, and
 * for a directory it may not read. */
static void test_directory_is_empty(void) {
    TEST_REQUIRE(helper_dir_make());
    const char *empty = HELPER_DIR "/empty";
    TEST_REQUIRE_EQ(lc_kernel_mkdirat(AT_FDCWD, empty, 0700), 0);
    ASSERT_ANSWER(lc_directory_is_empty(empty), 1);
    ASSERT_ANSWER(lc_directory_is_empty(HELPER_DIR "/empty/"), 1);

    TEST_REQUIRE_OK(lc_file_write_all(HELPER_DIR "/empty/.keep", "", 0));
    ASSERT_ANSWER(lc_directory_is_empty(empty), 0);
    TEST_REQUIRE_EQ(lc_kernel_unlinkat(AT_FDCWD, HELPER_DIR "/empty/.keep", 0), 0);
    ASSERT_ANSWER(lc_directory_is_empty(empty), 1);
    TEST_REQUIRE_EQ(lc_kernel_mkdirat(AT_FDCWD, HELPER_DIR "/empty/..x", 0700), 0);
    ASSERT_ANSWER(lc_directory_is_empty(empty), 0);
    TEST_REQUIRE_EQ(lc_kernel_unlinkat(AT_FDCWD, HELPER_DIR "/empty/..x", AT_REMOVEDIR), 0);
    TEST_REQUIRE_EQ(lc_kernel_symlinkat("nowhere", AT_FDCWD, HELPER_DIR "/empty/link"), 0);
    ASSERT_ANSWER(lc_directory_is_empty(empty), 0);
    TEST_REQUIRE_EQ(lc_kernel_unlinkat(AT_FDCWD, HELPER_DIR "/empty/link", 0), 0);
    ASSERT_ANSWER(lc_directory_is_empty(empty), 1);
    ASSERT_ANSWER(lc_directory_is_empty(HELPER_DIR), 0);
    ASSERT_ANSWER(lc_directory_is_empty("/"), 0);

    /* More entries than one getdents64 reads: the first is enough. */
    const char *full = HELPER_DIR "/full";
    TEST_REQUIRE_EQ(lc_kernel_mkdirat(AT_FDCWD, full, 0700), 0);
    for (int i = 0; i < 200; i++) {
        char path[512];
        lc_format f = lc_format_start(path, sizeof path);
        lc_format_add_text(&f, HELPER_DIR "/full/an-entry-with-a-long-name-");
        lc_format_add_signed(&f, i);
        lc_format_finish(&f);
        TEST_REQUIRE_OK(lc_file_write_all(path, "", 0));
    }
    ASSERT_ANSWER(lc_directory_is_empty(full), 0);

    TEST_REQUIRE_EQ(lc_kernel_symlinkat("empty", AT_FDCWD, HELPER_DIR "/to-empty"), 0);
    ASSERT_ANSWER(lc_directory_is_empty(HELPER_DIR "/to-empty"), 1);
    TEST_REQUIRE_OK(lc_file_write_all(HELPER_DIR "/file", "x", 1));
    TEST_REQUIRE(make_fifo(HELPER_DIR "/fifo"));
    ASSERT_ERROR(lc_directory_is_empty(HELPER_DIR "/file"), LC_ERR_NOTDIR, 0);
    ASSERT_ERROR(lc_directory_is_empty(HELPER_DIR "/fifo"), LC_ERR_NOTDIR, 0);
    ASSERT_ERROR(lc_directory_is_empty("/dev/null"), LC_ERR_NOTDIR, 0);
    ASSERT_ERROR(lc_directory_is_empty(HELPER_DIR "/missing"), LC_ERR_NOENT, 0);
    ASSERT_ERROR(lc_directory_is_empty(HELPER_DIR "/file/x"), LC_ERR_NOTDIR, 0);
    ASSERT_ERROR(lc_directory_is_empty(""), LC_ERR_NOENT, 0);

    /* Listing needs read permission, which root has on any directory. */
    if (lc_kernel_getuid() != 0) {
        TEST_REQUIRE_EQ(lc_kernel_fchmodat(AT_FDCWD, empty, 0300, 0), 0);
        ASSERT_ERROR(lc_directory_is_empty(empty), LC_ERR_ACCES, 0);
        TEST_REQUIRE_EQ(lc_kernel_fchmodat(AT_FDCWD, empty, 0700, 0), 0);
    }
    helper_dir_remove();
}

/* The permission bits of a directory made with mode under the process's
 * umask. */
static uint16_t made_mode(int32_t mode) {
    int32_t mask = process_umask();
    return (uint16_t)(mode & ~(mask < 0 ? 0 : mask));
}

/* A three-level path made twice: three directories, of the mode less the
 * umask, then none. Then a path whose last component alone is missing,
 * repeated and trailing slashes, "." and ".." in a path, a relative path,
 * and paths that are directories already. */
static void test_directory_create_all_twice(void) {
    TEST_REQUIRE(helper_dir_make());
    const char *three = HELPER_DIR "/one/two/three";
    lc_result r = lc_directory_create_all(three, 0750);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 3);
    static const char *const levels[] = { HELPER_DIR "/one", HELPER_DIR "/one/two", HELPER_DIR "/one/two/three" };
    for (size_t i = 0; i < 3; i++) {
        lc_file_info info = info_of(levels[i]);
        TEST_ASSERT_EQ(info.type, LC_DT_DIR);
        TEST_ASSERT_EQ(info.mode, made_mode(0750));
    }
    r = lc_directory_create_all(three, 0750);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 0);
    ASSERT_ANSWER(lc_directory_is_empty(three), 1);
    TEST_ASSERT_EQ(dir_count(HELPER_DIR), 1);

    ASSERT_ANSWER(lc_directory_create_all(HELPER_DIR "/one/two/four", 0700), 1);
    ASSERT_ANSWER(lc_directory_create_all(HELPER_DIR "//five///six//", 0700), 2);
    TEST_ASSERT_EQ(info_of(HELPER_DIR "/five/six").type, LC_DT_DIR);
    ASSERT_ANSWER(lc_directory_create_all(HELPER_DIR "/five/six/", 0700), 0);
    ASSERT_ANSWER(lc_directory_create_all(HELPER_DIR "/seven/./eight/../nine", 0700), 3);
    TEST_ASSERT_EQ(info_of(HELPER_DIR "/seven/nine").type, LC_DT_DIR);
    TEST_ASSERT_EQ(info_of(HELPER_DIR "/seven/eight").type, LC_DT_DIR);
    ASSERT_ANSWER(lc_directory_create_all(HELPER_DIR "/seven/..", 0700), 0);

    TEST_REQUIRE_EQ(lc_kernel_chdir(HELPER_DIR), 0);
    ASSERT_ANSWER(lc_directory_create_all("ten/eleven", 0700), 2);
    ASSERT_ANSWER(lc_directory_create_all("ten", 0700), 0);
    ASSERT_ANSWER(lc_directory_create_all("twelve", 0700), 1);
    TEST_REQUIRE_EQ(lc_kernel_chdir("../.."), 0);
    TEST_ASSERT_EQ(info_of(HELPER_DIR "/ten/eleven").type, LC_DT_DIR);
    TEST_ASSERT_EQ(info_of(HELPER_DIR "/twelve").type, LC_DT_DIR);

    static const char *const there[] = { "/", "//", ".", "..", "./", "build", "/proc/self" };
    for (size_t i = 0; i < sizeof there / sizeof there[0]; i++)
        ASSERT_ANSWER(lc_directory_create_all(there[i], 0700), 0);
    TEST_ASSERT_EQ(dir_count(HELPER_DIR), 5);
    helper_dir_remove();
}

/* Where a file stands in the path, before its last component or as it,
 * LC_ERR_NOTDIR, with the directories made before it counted, and the file
 * as it was. A symlink is followed: one to a directory is that directory,
 * one to a file is the file, and a dangling one gives LC_ERR_NOENT, its
 * target not made. */
static void test_directory_create_all_not_a_directory(void) {
    TEST_REQUIRE(helper_dir_make());
    TEST_REQUIRE_OK(lc_file_write_all(HELPER_DIR "/file", "x", 1));
    ASSERT_ERROR(lc_directory_create_all(HELPER_DIR "/file", 0700), LC_ERR_NOTDIR, 0);
    ASSERT_ERROR(lc_directory_create_all(HELPER_DIR "/file/", 0700), LC_ERR_NOTDIR, 0);
    ASSERT_ERROR(lc_directory_create_all(HELPER_DIR "/file/a", 0700), LC_ERR_NOTDIR, 0);
    ASSERT_ERROR(lc_directory_create_all(HELPER_DIR "/file/a/b/c", 0700), LC_ERR_NOTDIR, 0);
    /* The walk: "new" is missing, so the whole path's mkdirat gives ENOENT;
     * the walk makes "new", then finds the file through "new/..". */
    ASSERT_ERROR(lc_directory_create_all(HELPER_DIR "/new/../file", 0700), LC_ERR_NOTDIR, 1);
    ASSERT_ERROR(lc_directory_create_all(HELPER_DIR "/newer/../file/a/b", 0700), LC_ERR_NOTDIR, 1);
    TEST_ASSERT(file_is(HELPER_DIR "/file", "x"));
    TEST_ASSERT_EQ(dir_count(HELPER_DIR), 3);

    TEST_REQUIRE_EQ(lc_kernel_mkdirat(AT_FDCWD, HELPER_DIR "/dir", 0700), 0);
    TEST_REQUIRE_EQ(lc_kernel_symlinkat("dir", AT_FDCWD, HELPER_DIR "/to-dir"), 0);
    TEST_REQUIRE_EQ(lc_kernel_symlinkat("file", AT_FDCWD, HELPER_DIR "/to-file"), 0);
    TEST_REQUIRE_EQ(lc_kernel_symlinkat("target", AT_FDCWD, HELPER_DIR "/dangling"), 0);
    ASSERT_ANSWER(lc_directory_create_all(HELPER_DIR "/to-dir", 0700), 0);
    ASSERT_ANSWER(lc_directory_create_all(HELPER_DIR "/to-dir/a/b", 0700), 2);
    TEST_ASSERT_EQ(info_of(HELPER_DIR "/dir/a/b").type, LC_DT_DIR);
    ASSERT_ERROR(lc_directory_create_all(HELPER_DIR "/to-file", 0700), LC_ERR_NOTDIR, 0);
    ASSERT_ERROR(lc_directory_create_all(HELPER_DIR "/to-file/a", 0700), LC_ERR_NOTDIR, 0);
    ASSERT_ERROR(lc_directory_create_all(HELPER_DIR "/dangling", 0700), LC_ERR_NOENT, 0);
    ASSERT_ERROR(lc_directory_create_all(HELPER_DIR "/dangling/a/b", 0700), LC_ERR_NOENT, 0);
    ASSERT_ERROR(lc_directory_create_all(HELPER_DIR "/newest/../dangling", 0700), LC_ERR_NOENT, 1);
    TEST_ASSERT_EQ(info_of(HELPER_DIR "/target").type, LC_DT_UNKNOWN);
    TEST_ASSERT_EQ(info_of(HELPER_DIR "/to-file").type, LC_DT_LNK);
    TEST_ASSERT_EQ(dir_count(HELPER_DIR), 8);

    /* A FIFO stands in the way as a file does, and is not opened. */
    TEST_REQUIRE(make_fifo(HELPER_DIR "/fifo"));
    ASSERT_ERROR(lc_directory_create_all(HELPER_DIR "/fifo", 0700), LC_ERR_NOTDIR, 0);
    ASSERT_ERROR(lc_directory_create_all("/dev/null/x", 0700), LC_ERR_NOTDIR, 0);
    helper_dir_remove();
}

/* The mode and the path's length are checked before any system call; the
 * kernel gives the rest. A mode without the owner's write and search bits
 * makes a directory that the next one cannot be made in, but by root. */
static void test_directory_create_all_refused(void) {
    TEST_REQUIRE(helper_dir_make());
    static char name[300], too_long[4200];
    lc_bytes_fill(name, 'n', sizeof name - 1);
    name[sizeof name - 1] = '\0';
    long_path(too_long, 4096);
    ASSERT_ERROR(lc_directory_create_all(HELPER_DIR "/a", 010000), LC_ERR_INVAL, 0);
    ASSERT_ERROR(lc_directory_create_all(HELPER_DIR "/a", -1), LC_ERR_INVAL, 0);
    ASSERT_ERROR(lc_directory_create_all("", 0700), LC_ERR_NOENT, 0);
    ASSERT_ERROR(lc_directory_create_all(too_long, 0700), LC_ERR_NAMETOOLONG, 0);
    ASSERT_ERROR(lc_directory_create_all(name, 0700), LC_ERR_NAMETOOLONG, 0);
    TEST_ASSERT_EQ(dir_count(HELPER_DIR), 0);

    if (lc_kernel_getuid() != 0) {
        ASSERT_ERROR(lc_directory_create_all(HELPER_DIR "/locked/inner", 0500), LC_ERR_ACCES, 1);
        TEST_ASSERT_EQ(info_of(HELPER_DIR "/locked").mode, made_mode(0500));
        TEST_REQUIRE_EQ(lc_kernel_fchmodat(AT_FDCWD, HELPER_DIR "/locked", 0700, 0), 0);
        TEST_ASSERT_EQ(dir_count(HELPER_DIR "/locked"), 0);
    }
    helper_dir_remove();
}

/* Threads that make one deep path at once all succeed, and each directory
 * is made once: by the thread whose mkdirat came first, while the others
 * take its EEXIST as made. Each round has a path of its own, of
 * RACE_LEVELS new directories. */
#define RACE_THREADS  4
#define RACE_ROUNDS   40
#define RACE_LEVELS   5

static int32_t race_go;
static char race_path[RACE_ROUNDS][128];
static lc_result race_result[RACE_THREADS];

/* Thread round * RACE_THREADS + i: wait for the round to start, then make
 * its path. */
static int32_t race_create(void *arg) {
    uintptr_t who = (uintptr_t)arg;
    int32_t round = (int32_t)(who / RACE_THREADS);
    while (__atomic_load_n(&race_go, __ATOMIC_ACQUIRE) <= round) (void)lc_syscall0(SYS_sched_yield);
    race_result[who % RACE_THREADS] = lc_directory_create_all(race_path[round], 0700);
    return 0;
}

static void test_directory_create_all_race(void) {
    TEST_REQUIRE(helper_dir_make());
    int32_t shared = 0;
    for (int32_t round = 0; round < RACE_ROUNDS; round++) {
        lc_format f = lc_format_start(race_path[round], sizeof race_path[round]);
        lc_format_add_text(&f, HELPER_DIR "/round-");
        lc_format_add_signed(&f, round);
        lc_format_add_text(&f, "/a/b/c/d");
        lc_format_finish(&f);

        lc_thread threads[RACE_THREADS];
        for (uintptr_t i = 0; i < RACE_THREADS; i++)
            TEST_REQUIRE_OK(lc_thread_create(&threads[i], race_create,
                                             (void *)((uintptr_t)round * RACE_THREADS + i)));
        __atomic_store_n(&race_go, round + 1, __ATOMIC_RELEASE);
        for (int i = 0; i < RACE_THREADS; i++) lc_thread_join(&threads[i]);

        int64_t made = 0, makers = 0;
        for (int i = 0; i < RACE_THREADS; i++) {
            TEST_ASSERT_OK(race_result[i]);
            made += race_result[i].value;
            if (race_result[i].value > 0) makers++;
        }
        TEST_ASSERT_EQ(made, RACE_LEVELS);
        TEST_ASSERT_EQ(info_of(race_path[round]).type, LC_DT_DIR);
        if (makers > 1) shared++;
    }
    /* How often the race was run, rather than won by one thread alone. */
    _test_print_text("  ");
    lc_print_signed(TEST_FD, shared);
    _test_print_text(" of ");
    lc_print_signed(TEST_FD, RACE_ROUNDS);
    _test_print_text(" rounds had their directories made by more than one thread\n");
    helper_dir_remove();
}

/* lc_file_remove_durable removes a file, then finds none, which is no
 * error. It removes a symlink, not its target, and no directory. A sync
 * that fails after the unlink gives its error with value 1. */
static void test_file_remove_durable(void) {
    TEST_REQUIRE(helper_dir_make());
    const char *file = HELPER_DIR "/file";
    TEST_REQUIRE_OK(lc_file_write_all(file, "x", 1));
    ASSERT_ANSWER(lc_file_remove_durable(file), 1);
    ASSERT_ANSWER(lc_file_exists(file), 0);
    ASSERT_ANSWER(lc_file_remove_durable(file), 0);

    TEST_REQUIRE_OK(lc_file_write_all(HELPER_DIR "/target", "kept", 4));
    TEST_REQUIRE_EQ(lc_kernel_symlinkat("target", AT_FDCWD, HELPER_DIR "/link"), 0);
    TEST_REQUIRE_EQ(lc_kernel_symlinkat("nowhere", AT_FDCWD, HELPER_DIR "/dangling"), 0);
    ASSERT_ANSWER(lc_file_remove_durable(HELPER_DIR "/link"), 1);
    ASSERT_ANSWER(lc_file_remove_durable(HELPER_DIR "/dangling"), 1);
    TEST_ASSERT(file_is(HELPER_DIR "/target", "kept"));
    TEST_REQUIRE(make_fifo(HELPER_DIR "/fifo"));
    ASSERT_ANSWER(lc_file_remove_durable(HELPER_DIR "/fifo"), 1);

    TEST_REQUIRE_EQ(lc_kernel_mkdirat(AT_FDCWD, HELPER_DIR "/dir", 0700), 0);
    ASSERT_ERROR(lc_file_remove_durable(HELPER_DIR "/dir"), LC_ERR_ISDIR, 0);
    TEST_ASSERT_EQ(info_of(HELPER_DIR "/dir").type, LC_DT_DIR);
    ASSERT_ERROR(lc_file_remove_durable(HELPER_DIR "/target/x"), LC_ERR_NOTDIR, 0);
    ASSERT_ERROR(lc_file_remove_durable(HELPER_DIR "/missing/x"), LC_ERR_NOENT, 0);
    ASSERT_ERROR(lc_file_remove_durable(""), LC_ERR_NOENT, 0);
    /* Nothing to remove, in a directory with no fsync: the sync's error. */
    ASSERT_ERROR(lc_file_remove_durable("/proc/self/lightc-test"), LC_ERR_INVAL, 0);
    TEST_ASSERT_EQ(dir_count(HELPER_DIR), 2);

    TEST_REQUIRE_EQ(lc_kernel_chdir(HELPER_DIR), 0);
    TEST_REQUIRE_OK(lc_file_write_all("here", "x", 1));
    ASSERT_ANSWER(lc_file_remove_durable("here"), 1);
    TEST_REQUIRE_EQ(lc_kernel_chdir("../.."), 0);

    /* A directory the caller may write but not read: the unlink works and
     * the sync cannot open it, so the file is gone, with the sync's error.
     * Root may read any directory. */
    if (lc_kernel_getuid() != 0) {
        TEST_REQUIRE_OK(lc_file_write_all(HELPER_DIR "/dir/inside", "x", 1));
        TEST_REQUIRE_EQ(lc_kernel_fchmodat(AT_FDCWD, HELPER_DIR "/dir", 0300, 0), 0);
        ASSERT_ERROR(lc_file_remove_durable(HELPER_DIR "/dir/inside"), LC_ERR_ACCES, 1);
        ASSERT_ANSWER(lc_file_exists(HELPER_DIR "/dir/inside"), 0);
        TEST_REQUIRE_EQ(lc_kernel_fchmodat(AT_FDCWD, HELPER_DIR "/dir", 0700, 0), 0);
    }
    helper_dir_remove();
}

#ifdef LC_FAULTINJECT
#include <lightc/fault.h>

/* Arm a rule that fails call nth of system call nr, and count calls from
 * there, with error: its id, or -1. */
static int64_t fail_calls(int64_t nr, uint32_t nth, uint32_t count, int32_t error) {
    lc_fault_rule rule = { .nr = nr, .nth = nth, .count = count, .error = error };
    lc_result r = lc_fault_arm(&rule);
    return r.error ? -1 : r.value;
}

/* Each step of an atomic write that fails before the rename removes the
 * temporary file and leaves path as it was, with that step's error: the
 * temporary file's creation (the second openat, after the directory's), its
 * write, its fsync and its close, and the rename. The directory's fsync
 * fails after the rename: its error, with the new file in place. Only a
 * removal that fails too leaves the temporary file. */
static void test_file_write_atomic_fault_steps(void) {
    TEST_REQUIRE(write_dir_make());
    TEST_REQUIRE_OK(lc_file_write_all_flags(WRITE_TARGET, "old", 3, 0600, LC_FILE_WRITE_ATOMIC));
    static const struct { int64_t nr; uint32_t nth; int32_t error; } steps[] = {
        { SYS_openat, 2, LC_ERR_NOSPC },
        { SYS_write, 1, LC_ERR_NOSPC },
        { SYS_fsync, 1, LC_ERR_IO },
        { SYS_close, 1, LC_ERR_IO },
        { SYS_renameat2, 1, LC_ERR_XDEV },
    };
    for (size_t i = 0; i < sizeof steps / sizeof steps[0]; i++) {
        lc_fault_reset();
        int64_t rule = fail_calls(steps[i].nr, steps[i].nth, 1, steps[i].error);
        TEST_REQUIRE(rule >= 0);
        TEST_ASSERT_EQ(lc_file_write_all_flags(WRITE_TARGET, "new", 3, 0600, LC_FILE_WRITE_ATOMIC).error,
                       steps[i].error);
        TEST_ASSERT_EQ(lc_fault_hits(rule), 1);
        lc_fault_reset();
        TEST_ASSERT(file_is(WRITE_TARGET, "old"));
        TEST_ASSERT_EQ(dir_count(WRITE_DIR), 1);
    }

    TEST_REQUIRE(fail_calls(SYS_fsync, 2, 1, LC_ERR_IO) >= 0);
    TEST_ASSERT_EQ(lc_file_write_all_flags(WRITE_TARGET, "new", 3, 0600, LC_FILE_WRITE_ATOMIC).error, LC_ERR_IO);
    lc_fault_reset();
    TEST_ASSERT(file_is(WRITE_TARGET, "new"));
    TEST_ASSERT_EQ(dir_count(WRITE_DIR), 1);

    TEST_REQUIRE(fail_calls(SYS_renameat2, 1, 1, LC_ERR_XDEV) >= 0);
    TEST_REQUIRE(fail_calls(SYS_unlinkat, 1, 1, LC_ERR_IO) >= 0);
    TEST_ASSERT_EQ(lc_file_write_all_flags(WRITE_TARGET, "newer", 5, 0600, LC_FILE_WRITE_ATOMIC).error,
                   LC_ERR_XDEV);
    lc_fault_reset();
    TEST_ASSERT(file_is(WRITE_TARGET, "new"));
    TEST_ASSERT_EQ(dir_count(WRITE_DIR), 2);
    write_dir_remove();
}

/* LC_FILE_WRITE_NO_SYNC makes no fsync, nor does a plain write; an atomic
 * one without it, and lc_file_sync_parent, give fsync's error. */
static void test_file_write_no_sync_makes_no_fsync(void) {
    TEST_REQUIRE(write_dir_make());
    lc_fault_reset();
    int64_t rule = fail_calls(SYS_fsync, 1, 0, LC_ERR_IO);
    TEST_REQUIRE(rule >= 0);
    TEST_ASSERT_OK(lc_file_write_all_flags(WRITE_TARGET, "volatile", 8, 0600,
                                           LC_FILE_WRITE_ATOMIC | LC_FILE_WRITE_NO_SYNC));
    TEST_ASSERT_OK(lc_file_write_all_flags(WRITE_DIR "/plain", "plain", 5, 0600, 0));
    TEST_ASSERT_EQ(lc_fault_hits(rule), 0);
    TEST_ASSERT_EQ(lc_file_write_all_flags(WRITE_TARGET, "durable", 7, 0600, LC_FILE_WRITE_ATOMIC).error,
                   LC_ERR_IO);
    TEST_ASSERT_EQ(lc_file_sync_parent(WRITE_TARGET).error, LC_ERR_IO);
    TEST_ASSERT_EQ(lc_fault_hits(rule), 2);
    lc_fault_reset();
    TEST_ASSERT(file_is(WRITE_TARGET, "volatile"));
    TEST_ASSERT_EQ(dir_count(WRITE_DIR), 2);
    write_dir_remove();
}

/* Each file helper with one of its system calls made to fail once: the
 * call's error is that one, never a "no", value says what it did before,
 * and that stays done. HELPER_DIR's path has two components, so the walk
 * of HELPER_DIR "/a/b/c" makes mkdirat 4 and 5 for "a" and "b", after the
 * whole path's, 1, and the two of HELPER_DIR, 2 and 3. */
static void test_file_helpers_fault_steps(void) {
    TEST_REQUIRE(helper_dir_make());
    const char *three = HELPER_DIR "/a/b/c";
    static const struct { int64_t nr; uint32_t nth; int32_t error; int64_t made; } creates[] = {
        { SYS_mkdirat, 1, LC_ERR_IO, 0 },        /* the whole path's */
        { SYS_mkdirat, 5, LC_ERR_NOSPC, 1 },     /* "b": "a" stays */
        { SYS_mkdirat, 5, LC_ERR_DQUOT, 0 },     /* "b" again: "a" is there */
    };
    for (size_t i = 0; i < sizeof creates / sizeof creates[0]; i++) {
        lc_fault_reset();
        int64_t rule = fail_calls(creates[i].nr, creates[i].nth, 1, creates[i].error);
        TEST_REQUIRE(rule >= 0);
        ASSERT_ERROR(lc_directory_create_all(three, 0700), creates[i].error, creates[i].made);
        TEST_ASSERT_EQ(lc_fault_hits(rule), 1);
    }
    lc_fault_reset();
    TEST_ASSERT_EQ(info_of(HELPER_DIR "/a").type, LC_DT_DIR);
    TEST_ASSERT_EQ(info_of(HELPER_DIR "/a/b").type, LC_DT_UNKNOWN);
    ASSERT_ANSWER(lc_directory_create_all(three, 0700), 2);
    /* There already: mkdirat's EEXIST, then the statx that looks. */
    TEST_REQUIRE(fail_calls(SYS_statx, 1, 1, LC_ERR_IO) >= 0);
    ASSERT_ERROR(lc_directory_create_all(three, 0700), LC_ERR_IO, 0);
    lc_fault_reset();
    /* A mode outside 07777 makes no system call. */
    int64_t any = fail_calls(SYS_mkdirat, 1, 0, LC_ERR_IO);
    TEST_REQUIRE(any >= 0);
    ASSERT_ERROR(lc_directory_create_all(HELPER_DIR "/d", 010000), LC_ERR_INVAL, 0);
    TEST_ASSERT_EQ(lc_fault_hits(any), 0);
    lc_fault_reset();

    /* lc_file_exists and lc_file_is_directory: statx's error. */
    static const int32_t stat_errors[] = { LC_ERR_IO, LC_ERR_ACCES, LC_ERR_NOMEM };
    for (size_t i = 0; i < sizeof stat_errors / sizeof stat_errors[0]; i++) {
        TEST_REQUIRE(fail_calls(SYS_statx, 1, 2, stat_errors[i]) >= 0);
        ASSERT_ERROR(lc_file_exists(three), stat_errors[i], 0);
        ASSERT_ERROR(lc_file_is_directory(three), stat_errors[i], 0);
        lc_fault_reset();
    }

    /* lc_directory_is_empty: the open's error, getdents64's on an empty
     * directory and on one with an entry, and none from the close, which
     * comes after the answer. */
    static const struct { int64_t nr; int32_t error; const char *path; } lists[] = {
        { SYS_openat, LC_ERR_MFILE, HELPER_DIR "/a/b/c" },
        { SYS_getdents64, LC_ERR_IO, HELPER_DIR "/a/b/c" },
        { SYS_getdents64, LC_ERR_IO, HELPER_DIR "/a" },
    };
    for (size_t i = 0; i < sizeof lists / sizeof lists[0]; i++) {
        int64_t rule = fail_calls(lists[i].nr, 1, 1, lists[i].error);
        TEST_REQUIRE(rule >= 0);
        ASSERT_ERROR(lc_directory_is_empty(lists[i].path), lists[i].error, 0);
        TEST_ASSERT_EQ(lc_fault_hits(rule), 1);
        lc_fault_reset();
    }
    TEST_REQUIRE(fail_calls(SYS_close, 1, 1, LC_ERR_IO) >= 0);
    ASSERT_ANSWER(lc_directory_is_empty(three), 1);
    lc_fault_reset();

    /* lc_file_remove_durable: an unlink that fails leaves the file and
     * syncs nothing. A sync that fails after the unlink gives its error
     * with value 1, the file gone; the next call finds no file and syncs
     * again. */
    const char *file = HELPER_DIR "/file";
    TEST_REQUIRE_OK(lc_file_write_all(file, "x", 1));
    int64_t unlink_rule = fail_calls(SYS_unlinkat, 1, 1, LC_ERR_BUSY);
    int64_t fsyncs = fail_calls(SYS_fsync, 1, 0, LC_ERR_IO);
    TEST_REQUIRE(unlink_rule >= 0 && fsyncs >= 0);
    ASSERT_ERROR(lc_file_remove_durable(file), LC_ERR_BUSY, 0);
    TEST_ASSERT_EQ(lc_fault_hits(fsyncs), 0);
    TEST_ASSERT(file_is(file, "x"));
    ASSERT_ERROR(lc_file_remove_durable(file), LC_ERR_IO, 1);
    TEST_ASSERT_EQ(lc_fault_hits(fsyncs), 1);
    ASSERT_ANSWER(lc_file_exists(file), 0);
    ASSERT_ERROR(lc_file_remove_durable(file), LC_ERR_IO, 0);
    TEST_ASSERT_EQ(lc_fault_hits(fsyncs), 2);
    lc_fault_reset();
    ASSERT_ANSWER(lc_file_remove_durable(file), 0);
    TEST_REQUIRE_OK(lc_file_write_all(file, "x", 1));
    TEST_REQUIRE(fail_calls(SYS_openat, 1, 1, LC_ERR_MFILE) >= 0);
    ASSERT_ERROR(lc_file_remove_durable(file), LC_ERR_MFILE, 1);
    lc_fault_reset();
    ASSERT_ANSWER(lc_file_exists(file), 0);
    helper_dir_remove();
}
#endif

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);

    /* Writer lifecycle */
    TEST_RUN(test_writer_create_destroy);

    /* Writer output */
    TEST_RUN(test_writer_put_string_flush);
    TEST_RUN(test_writer_put_byte);
    TEST_RUN(test_writer_put_char);
    TEST_RUN(test_writer_put_line);
    TEST_RUN(test_writer_put_signed);
    TEST_RUN(test_writer_put_unsigned);

    /* Reader lifecycle */
    TEST_RUN(test_reader_create_destroy);

    /* Reader input */
    TEST_RUN(test_reader_read_byte);
    TEST_RUN(test_reader_read_line);

    /* Round-trip */
    TEST_RUN(test_writer_reader_roundtrip);

    /* M1: EINTR / partial-I/O handling */
    TEST_RUN(test_writer_put_string_no_buffer);
    TEST_RUN(test_file_write_read_all);
    TEST_RUN(test_io_reader_eintr);
    TEST_RUN(test_directory_open_notdir);
    TEST_RUN(test_directory_error);
    TEST_RUN(test_directory_fd_close_on_exec);
    TEST_RUN(test_file_functions_close_on_exec);
    TEST_RUN(test_writer_flush_retries_eintr);
    TEST_RUN(test_file_read_all_proc);

    /* File status */
    TEST_RUN(test_file_stat_at_fifo);
    TEST_RUN(test_file_stat_at_socket);
    TEST_RUN(test_file_stat_at_proc);
    TEST_RUN(test_file_stat_at_sysfs);
    TEST_RUN(test_file_stat_at_write_only);
    TEST_RUN(test_file_stat_symlink);
    TEST_RUN(test_file_stat_fields);
    TEST_RUN(test_file_stat_attributes);
    TEST_RUN(test_file_stat_fd_pipe);
    TEST_RUN(test_file_stat_errors);
    TEST_RUN(test_file_stat_reserved_is_zero);
    TEST_RUN(test_file_get_size_is_stat_size);

    /* Safe file writes */
    TEST_RUN(test_file_write_flags_mode);
    TEST_RUN(test_file_write_flags_nofollow);
    TEST_RUN(test_file_write_flags_existing);
    TEST_RUN(test_file_write_flags_refused);
    TEST_RUN(test_file_write_atomic_replace);
    TEST_RUN(test_file_write_atomic_rename_fails);
    TEST_RUN(test_file_write_atomic_temp_taken);
    TEST_RUN(test_file_write_atomic_fails_midway);
    TEST_RUN(test_file_write_flags_close_on_exec);
    /* 500 replaces fsync the file and the directory: about 1 s on an SSD,
     * and a slower disk's fsyncs take longer. */
    TEST_RUN_TIMEOUT(test_file_write_atomic_reader, 30000);
    TEST_RUN(test_file_write_atomic_concurrent);
    TEST_RUN(test_file_write_atomic_no_sync_needs_no_read);
    TEST_RUN(test_file_sync_parent);
#ifdef LC_FAULTINJECT
    TEST_RUN(test_file_write_atomic_fault_steps);
    TEST_RUN(test_file_write_no_sync_makes_no_fsync);
#endif

    /* File helpers */
    TEST_RUN(test_file_exists_and_is_directory);
    TEST_RUN(test_directory_is_empty);
    TEST_RUN(test_directory_create_all_twice);
    TEST_RUN(test_directory_create_all_not_a_directory);
    TEST_RUN(test_directory_create_all_refused);
    TEST_RUN(test_directory_create_all_race);
    TEST_RUN(test_file_remove_durable);
#ifdef LC_FAULTINJECT
    TEST_RUN(test_file_helpers_fault_steps);
#endif

    return test_main();
}
