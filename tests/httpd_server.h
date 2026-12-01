/*
 * httpd_server.h — run examples/httpd.c's server in a child process and
 * talk to it over loopback, for tests/test_httpd.c and
 * tests/regress/EX-httpd-robustness.c.
 *
 * It includes examples/httpd.c, with its main renamed httpd_main, so a test
 * starts the server by calling that in a child of fork, with the arguments
 * the shell would give it, and can reach the server's functions and data
 * in its own process too. The server runs in a child process, not in a
 * thread of the test's: it never returns, keeps its state in globals and
 * writes its log to fd 1, so in a child of its own each test gets a fresh
 * one, with its stdout and stderr on memfds the test reads, an fd limit of
 * its own where the test sets one, and an end by SIGKILL, as an operator
 * gives it. The child gets SIGKILL too when the test's thread that forked
 * it ends, so a test that fails half way leaves no server behind.
 *
 * httpd_start picks a free port, by binding port 0 and closing the socket,
 * starts the server on it, and waits until the server's log says that it
 * listens, which it prints once its socket listens: from then on a
 * connection waits in its backlog until the accept thread takes it. Should
 * another process take the port in between, the server fails to bind and
 * exits, and httpd_start tries another.
 *
 * Every wait has a deadline: for the server's start and end, through its
 * pidfd, and for each reply, with lc_wait_fd on the client's socket.
 *
 * Before it includes this header, a test may set httpd_timeout_ms, the
 * server's CONNECTION_TIMEOUT_MS, which httpd.c then reads at run time.
 * The server needs io_uring, which qemu-user lacks: httpd_have_io_uring
 * says whether a test can start one.
 */

#ifndef LIGHTC_TESTS_HTTPD_SERVER_H
#define LIGHTC_TESTS_HTTPD_SERVER_H

#include "test.h"
#include <lightc/async.h>
#include <lightc/event.h>
#include <lightc/heap.h>
#include <lightc/io.h>
#include <lightc/parse.h>
#include <lightc/process.h>
#include <lightc/socket.h>
#include <lightc/string.h>
#include <lightc/syscall.h>
#include <lightc/time.h>

/* The server's CONNECTION_TIMEOUT_MS, which a test may change before it
 * starts one: its child takes the value as it is at the fork. */
static int64_t httpd_timeout_ms = 10000;
#define CONNECTION_TIMEOUT_MS httpd_timeout_ms

int httpd_main(int argc, char **argv, char **envp);
#define main httpd_main
#include "../examples/httpd.c"
#undef main

#define HTTPD_START_MS   5000     /* for the server to listen, or to end */
#define HTTPD_REPLY_MS   5000     /* for a reply to end */
#define HTTPD_PR_SET_PDEATHSIG 1  /* <linux/prctl.h> */
#define HTTPD_RLIMIT_NOFILE    7  /* <asm-generic/resource.h> */
#define HTTPD_IPPROTO_TCP      6
#define HTTPD_TCP_NODELAY      1  /* <linux/tcp.h> */
#define HTTPD_SO_LINGER        13 /* <asm-generic/socket.h> */

/* ===== The server ===== */

typedef struct {
    int32_t  pid;
    int32_t  pidfd;
    uint16_t port;
    int32_t  out;    /* its stdout, the log, a memfd */
    int32_t  err;    /* its stderr, a memfd */
} httpd_server;

/* With fd_room above 0, the server's RLIMIT_NOFILE leaves it that many fds
 * for its clients, past the fds it starts with and the two it makes, its
 * ring's and its listener's. It counts from the lowest fd the server does
 * not hold at its start, so the test starts it before it opens others. */
static uint32_t httpd_fd_room = 0;

static inline bool httpd_have_io_uring(void) {
    lc_result_ptr ring = lc_async_ring_create(4);
    if (lc_ptr_is_err(ring)) return false;
    lc_async_ring_destroy(ring.value);
    return true;
}

static inline int64_t httpd_now_ms(void) {
    return lc_time_now_monotonic() / 1000000;
}

static inline int64_t httpd_deadline(int64_t ms) {
    return lc_time_now_monotonic() + ms * 1000000;
}

/* Writes value in decimal at text, with a NUL after it. */
static inline void httpd_decimal(uint64_t value, char text[21]) {
    size_t n = uint_to_string(value, (uint8_t *)text, 20);
    text[n] = '\0';
}

/* The whole of a memfd, by a path of its own, so that the read moves no
 * offset that the server's writes use: NULL when it cannot be read. The
 * caller frees it with lc_heap_free. */
static inline uint8_t *httpd_read_memfd(int32_t fd, size_t *size) {
    char path[48] = "/proc/self/fd/";
    httpd_decimal((uint64_t)fd, path + lc_string_length(path));
    uint8_t *data = NULL;
    *size = 0;
    if (lc_is_err(lc_file_read_all(path, &data, size))) return NULL;
    return data;
}

/* Whether the memfd fd holds text. */
static inline bool httpd_memfd_has(int32_t fd, const char *text) {
    size_t size;
    uint8_t *data = httpd_read_memfd(fd, &size);
    bool found = data != NULL &&
                 lc_string_contains((const char *)data, size, text, lc_string_length(text));
    if (data) lc_heap_free(data);
    return found;
}

/* A port that nothing listens on now, or 0. */
static inline uint16_t httpd_free_port(void) {
    lc_result s = lc_socket_open(LC_AF_INET, LC_SOCK_STREAM, 0);
    if (lc_is_err(s)) return 0;
    int32_t fd = (int32_t)s.value;
    lc_socket_address any = lc_socket_address_any(0);
    lc_socket_address bound;
    uint32_t length = sizeof bound;
    uint16_t port = 0;
    if (lc_is_ok(lc_socket_bind(fd, &any)) && lc_kernel_getsockname(fd, &bound, &length) == 0)
        port = lc_network_to_host_16(bound.port);
    lc_socket_close(fd);
    return port;
}

/* The server, in the child: stdin on /dev/null, stdout and stderr on the
 * memfds, the fd limit if the test sets one, and SIGKILL when the test's
 * thread that forked it ends. */
__attribute__((noreturn)) static inline void httpd_child(int32_t out, int32_t err,
                                                          const char *port_arg) {
    (void)lc_kernel_prctl(HTTPD_PR_SET_PDEATHSIG, SIGKILL, 0, 0, 0);
    lc_sysret null = lc_kernel_open_file("/dev/null", O_RDONLY, 0);
    if (null < 0 || (null != 0 && lc_kernel_duplicate_fd((int32_t)null, 0, 0) < 0) ||
        lc_kernel_duplicate_fd(out, 1, 0) < 0 || lc_kernel_duplicate_fd(err, 2, 0) < 0)
        lc_kernel_exit(120);
    if (null != 0) lc_kernel_close_file((int32_t)null);
    lc_kernel_close_file(out);
    lc_kernel_close_file(err);
    if (httpd_fd_room > 0) {
        lc_sysret lowest = lc_kernel_open_file("/dev/null", O_RDONLY, 0);
        if (lowest < 0) lc_kernel_exit(121);
        lc_kernel_close_file((int32_t)lowest);
        uint64_t room = (uint64_t)lowest + 2 + httpd_fd_room;
        uint64_t limit[2] = { room, room };   /* struct rlimit */
        if (lc_syscall4(SYS_prlimit64, 0, HTTPD_RLIMIT_NOFILE, (int64_t)limit, 0) < 0)
            lc_kernel_exit(122);
    }
    char *argv[] = { "httpd", (char *)port_arg, NULL };
    lc_kernel_exit(httpd_main(port_arg ? 2 : 1, argv, NULL));
}

/* Starts the server with port_arg as its argument: forks it, and returns
 * at once. False if it cannot be forked. */
static inline bool httpd_spawn(httpd_server *s, const char *port_arg) {
    lc_sysret out = lc_kernel_memfd_create("httpd-out", MFD_CLOEXEC);
    lc_sysret err = lc_kernel_memfd_create("httpd-err", MFD_CLOEXEC);
    if (out < 0 || err < 0) return false;
    s->out = (int32_t)out;
    s->err = (int32_t)err;
    s->port = 0;
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) httpd_child(s->out, s->err, port_arg);
    if (pid < 0) return false;
    s->pid = (int32_t)pid;
    lc_result pidfd = lc_pidfd_open(s->pid, 0);
    s->pidfd = lc_is_ok(pidfd) ? (int32_t)pidfd.value : -1;
    return s->pidfd >= 0;
}

static inline void httpd_release(httpd_server *s) {
    lc_kernel_close_file(s->pidfd);
    lc_kernel_close_file(s->out);
    lc_kernel_close_file(s->err);
    s->pidfd = s->out = s->err = -1;
}

/* Waits until the deadline for the server to end, reaps it and releases
 * its fds. False, with the server running still, at the deadline. */
static inline bool httpd_wait_end(httpd_server *s, int64_t deadline_ns, lc_wait_status *status) {
    lc_result ended;
    do ended = lc_wait_fd(s->pidfd, LC_POLLIN, deadline_ns);
    while (ended.error == LC_ERR_INTR);
    if (lc_is_err(ended)) return false;
    lc_wait_status got = { 0 };
    (void)lc_process_wait(s->pidfd, 0, &got);
    if (status) *status = got;
    return true;
}

/* Ends the server with SIGKILL, reaps it and releases its fds. */
static inline void httpd_stop(httpd_server *s) {
    if (s->pidfd < 0) return;
    (void)lc_pidfd_send_signal(s->pidfd, SIGKILL);
    (void)httpd_wait_end(s, httpd_deadline(HTTPD_START_MS), NULL);
    httpd_release(s);
}

/* Starts the server on a free port and waits until it listens. False if
 * it does not within HTTPD_START_MS, or ends first other than for a port
 * taken meanwhile. */
static inline bool httpd_start(httpd_server *s) {
    for (int attempt = 0; attempt < 5; attempt++) {
        uint16_t port = httpd_free_port();
        char port_text[21];
        httpd_decimal(port, port_text);
        if (port == 0 || !httpd_spawn(s, port_text)) return false;
        int64_t deadline = httpd_deadline(HTTPD_START_MS);
        for (;;) {
            if (httpd_memfd_has(s->out, "listening on port")) {
                s->port = port;
                return true;
            }
            int64_t soon = httpd_deadline(2);
            lc_result ended = lc_wait_fd(s->pidfd, LC_POLLIN, soon < deadline ? soon : deadline);
            if (lc_is_ok(ended)) break;   /* it ended */
            if (lc_time_now_monotonic() >= deadline) {
                httpd_stop(s);
                return false;
            }
        }
        bool taken = httpd_memfd_has(s->err, "failed to bind");
        (void)httpd_wait_end(s, httpd_deadline(HTTPD_START_MS), NULL);
        httpd_release(s);
        if (!taken) return false;
    }
    return false;
}

/* The number of fds the server holds, from /proc, or -1. */
static inline int32_t httpd_fd_count(const httpd_server *s) {
    char path[48] = "/proc/";
    httpd_decimal((uint64_t)s->pid, path + lc_string_length(path));
    lc_bytes_copy(path + lc_string_length(path), "/fd", 4);
    static lc_directory dir;
    if (lc_is_err(lc_directory_open(&dir, path))) return -1;
    int32_t count = 0;
    lc_directory_entry entry;
    while (lc_directory_next(&dir, &entry)) {
        if (entry.name[0] != '.') count++;
    }
    bool listed = dir.error == 0;
    lc_directory_close(&dir);
    return listed ? count : -1;
}

/* Waits until the server holds count fds, or until the deadline. */
static inline bool httpd_wait_fd_count(const httpd_server *s, int32_t count, int64_t deadline_ns) {
    for (;;) {
        if (httpd_fd_count(s) == count) return true;
        if (lc_time_now_monotonic() >= deadline_ns) return false;
        lc_time_sleep_milliseconds(2);
    }
}

/* ===== Clients ===== */

/* A reply, or what came of one. */
typedef struct {
    char    data[16384];
    size_t  length;
    int32_t end;      /* 0 when the server closed its sending (FIN), else the errno
                         that ended the reading: LC_ERR_CONNRESET for a reset, and
                         LC_ERR_TIMEDOUT at the deadline */
} httpd_reply;

/* A client connected to the server on loopback, or -1. */
static inline int32_t httpd_connect(uint16_t port) {
    lc_result c = lc_socket_connect_to(127, 0, 0, 1, port);
    return lc_is_ok(c) ? (int32_t)c.value : -1;
}

/* Sends each part of a request as a segment of its own, with TCP_NODELAY,
 * waiting gap_ms between them. */
static inline bool httpd_send_parts(int32_t fd, const char *const *parts, size_t count, int64_t gap_ms) {
    int32_t one = 1;
    (void)lc_socket_set_option(fd, HTTPD_IPPROTO_TCP, HTTPD_TCP_NODELAY, &one, sizeof one);
    for (size_t i = 0; i < count; i++) {
        if (i > 0) lc_time_sleep_milliseconds(gap_ms);
        size_t length = lc_string_length(parts[i]);
        for (size_t sent = 0; sent < length;) {
            lc_result n = lc_socket_send(fd, parts[i] + sent, length - sent);
            if (lc_is_err(n)) return false;
            sent += (size_t)n.value;
        }
    }
    return true;
}

/* Reads from fd into the reply until want bytes have come, the server
 * closes or fails the connection, or the deadline. */
static inline void httpd_receive(int32_t fd, httpd_reply *reply, size_t want, int64_t deadline_ns) {
    reply->length = 0;
    reply->end = LC_ERR_NOBUFS;
    if (want > sizeof reply->data) want = sizeof reply->data;
    while (reply->length < want) {
        lc_result ready = lc_wait_fd(fd, LC_POLLIN, deadline_ns);
        if (ready.error == LC_ERR_INTR) continue;
        if (lc_is_err(ready)) {
            reply->end = ready.error;
            return;
        }
        lc_result n = lc_socket_receive(fd, reply->data + reply->length, want - reply->length);
        if (lc_is_err(n) || n.value == 0) {
            reply->end = n.error;
            return;
        }
        reply->length += (size_t)n.value;
    }
}

/* Sends request on a new connection and reads the reply to its end.
 * False if the connection or the send fails. */
static inline bool httpd_request(uint16_t port, const char *request, httpd_reply *reply) {
    int32_t fd = httpd_connect(port);
    if (fd < 0) return false;
    const char *parts[] = { request };
    bool sent = httpd_send_parts(fd, parts, 1, 0);
    if (sent) httpd_receive(fd, reply, sizeof reply->data, httpd_deadline(HTTPD_REPLY_MS));
    lc_socket_close(fd);
    return sent;
}

/* The status code of the reply, or -1 when it has none. */
static inline int32_t httpd_status(const httpd_reply *reply) {
    if (reply->length < 12 || !lc_string_starts_with(reply->data, 9, S("HTTP/1.1 "))) return -1;
    lc_result code = lc_parse_uint64(reply->data + 9, 3, 100, 599);
    return lc_is_ok(code) ? (int32_t)code.value : -1;
}

/* The body of the reply, after the blank line that ends its headers, or
 * NULL. */
static inline const char *httpd_body(const httpd_reply *reply, size_t *length) {
    int64_t at = lc_string_find_substring(reply->data, reply->length, S("\r\n\r\n"));
    *length = 0;
    if (at < 0) return NULL;
    *length = reply->length - (size_t)at - 4;
    return reply->data + at + 4;
}

/* The value of the header name, as "Content-Length", in the reply. */
static inline bool httpd_header(const httpd_reply *reply, const char *name,
                         const char **value, size_t *length) {
    size_t name_length = lc_string_length(name);
    size_t head_length;
    const char *body = httpd_body(reply, &head_length);
    size_t end = body ? (size_t)(body - reply->data) : reply->length;
    for (size_t at = 0; at < end;) {
        int64_t line_end = lc_string_find_substring(reply->data + at, end - at, S("\r\n"));
        size_t line_length = line_end < 0 ? end - at : (size_t)line_end;
        const char *line = reply->data + at;
        if (line_length > name_length + 2 && lc_string_starts_with(line, line_length, name, name_length) &&
            line[name_length] == ':' && line[name_length + 1] == ' ') {
            *value = line + name_length + 2;
            *length = line_length - name_length - 2;
            return true;
        }
        at += line_length + 2;
    }
    return false;
}

/* Whether the reply is a whole response: a status, and a body of the
 * length its Content-Length gives. */
static inline bool httpd_whole(const httpd_reply *reply) {
    const char *value = NULL;
    size_t value_length = 0, body_length = 0;
    if (httpd_status(reply) < 0 || !httpd_header(reply, "Content-Length", &value, &value_length) ||
        httpd_body(reply, &body_length) == NULL)
        return false;
    lc_result declared = lc_parse_uint64(value, value_length, 0, sizeof reply->data);
    return lc_is_ok(declared) && (size_t)declared.value == body_length;
}

/* Closes fd with a reset: SO_LINGER with a time of 0. */
static inline void httpd_close_with_reset(int32_t fd) {
    struct { int32_t onoff, seconds; } linger = { 1, 0 };
    (void)lc_socket_set_option(fd, LC_SOL_SOCKET, HTTPD_SO_LINGER, &linger, sizeof linger);
    lc_socket_close(fd);
}

#endif /* LIGHTC_TESTS_HTTPD_SERVER_H */
