/*
 * httpd — a tiny async HTTP server built on lightc.
 *
 * No libc. Uses io_uring for async receives and sends on client
 * connections. Two threads: an accept thread takes each connection, claims
 * a slot for it and submits its first receive; the main thread processes
 * io_uring completions. Both submit to one ring, so a mutex guards it, but
 * the main thread waits for completions without the lock, with an
 * io_uring_enter of its own on the ring's fd, so that the accept thread can
 * submit while it waits.
 *
 * Usage:
 *   ./httpd [port]     (default 8080; 1 to 65535)
 *
 * Endpoints:
 *   GET /       — HTML page with lightc info
 *   GET /stats  — JSON with request count and active connections
 *   GET /hello  — plain text greeting
 *   anything else — 404
 *
 * A connection's life: its request is received, over as many receives as
 * it takes, until the blank line that ends its headers; the response is
 * sent, over as many sends as it takes; and the connection is closed. When
 * the client may have sent more than the server read, as with a request
 * it refused, the server first shuts its sending down and reads what the
 * client still sends, discarding it, until the client closes: a close with
 * unread bytes would send a reset, after which the client may drop the
 * response. Each connection has CONNECTION_TIMEOUT_MS from its accept for
 * all of it: a sweep, on an io_uring timeout every tenth of that, shuts
 * down the socket of each one past it, which ends the operation it has in
 * flight, and that completion closes it as any other end does. While every
 * slot is taken, the accept thread leaves new connections in the listen
 * backlog.
 *
 * The defects that the review of 2026-11 found here, folded as
 * EX-httpd-robustness, and what became of each. Each fix has a test in
 * tests/regress/EX-httpd-robustness.c, named by its id, and
 * tests/test_httpd.c drives the whole server:
 *
 *   httpd-1  64 idle connections held every slot for ever, and every
 *            other client was accepted and closed. Fixed: the sweep shuts a
 *            connection down CONNECTION_TIMEOUT_MS after its accept, and
 *            the next client waits in the backlog meanwhile
 *            (test_httpd_1_idle_connections_free_their_slots). Known
 *            limit: 64 clients that each open a new connection as soon as
 *            theirs is shut keep the slots full, as with any fixed number
 *            of slots and no limit per address; a real server limits each
 *            address and sizes its slots from RLIMIT_NOFILE.
 *   httpd-2  One receive per request: a request split over segments got
 *            400, and headers over 4 KiB a reset. Fixed: the receives go
 *            on until the headers end, a request that fills the buffer
 *            first gets 431, and its connection ends with the half close
 *            and the drain above (test_httpd_2_split_request_is_answered,
 *            test_httpd_2_oversized_headers_end_with_a_fin).
 *   httpd-3  A short send was taken for the whole response. Fixed: the
 *            rest is sent until all of it is
 *            (test_httpd_3_short_send_is_resumed).
 *   httpd-4  The port wrapped: 70000 listened on 4464. Fixed:
 *            lc_parse_uint64, from 1 to 65535
 *            (test_httpd_4_port_70000_is_refused).
 *   httpd-5  The accept thread spun at the fd limit, where accept4 fails
 *            with EMFILE at once. Fixed: after an error but ECONNABORTED
 *            and EINTR it waits, 10 ms doubling to 100 ms
 *            (test_httpd_5_accept_at_the_fd_limit_does_not_spin).
 *   httpd-6  Freeing a slot published it free before it cleared its fd,
 *            so a connection that claimed it in between lost its fd, and
 *            its response. Fixed: the fd is cleared first, then the slot is
 *            published free with a release store, which the claim's
 *            acquire load pairs with
 *            (test_httpd_6_slot_is_not_claimed_between_the_stores_of_its_free).
 *   v-httpd-clamp      A body that did not fit was cut, under the
 *            Content-Length of the whole. Fixed: build_response fails
 *            instead, and the client gets a 500
 *            (test_v_httpd_clamp_response_too_large_is_not_cut).
 *   v-httpd-loginject  The client's path reached the log raw, control
 *            bytes and all. Fixed: each byte that is not printable ASCII is
 *            logged as \xNN, and the path is cut at LOG_PATH_MAX
 *            (test_v_httpd_loginject_path_is_logged_escaped).
 */

#include <lightc/syscall.h>
#include <lightc/string.h>
#include <lightc/print.h>
#include <lightc/parse.h>
#include <lightc/socket.h>
#include <lightc/async.h>
#include <lightc/thread.h>
#include <lightc/time.h>
#include <stdatomic.h>

/* ========================================================================
 * Configuration
 * ======================================================================== */

#define MAX_CONNECTIONS   64
#define REQUEST_BUF_SIZE  4096
#define RESPONSE_BUF_SIZE 8192
#define RING_QUEUE_SIZE   256

/* How long a connection may take, from its accept to its close. A build
 * may set another, as with -DCONNECTION_TIMEOUT_MS=30000. */
#ifndef CONNECTION_TIMEOUT_MS
#define CONNECTION_TIMEOUT_MS 10000
#endif

/* The longest path the log shows; a longer one is cut, with "..." */
#define LOG_PATH_MAX      256

/* Shorthand for string literal + length */
#define S(literal) literal, sizeof(literal) - 1

/* io_uring user_data tag encoding: high 32 = slot index, low 32 = op type */
#define OP_READ  0    /* receiving the request */
#define OP_WRITE 1    /* sending the response */
#define OP_DRAIN 2    /* receiving what the client sent past the request, until it closes */
#define MAKE_TAG(slot, op)  (((uint64_t)(slot) << 32) | (uint64_t)(op))
#define TAG_SLOT(tag)       ((uint32_t)((tag) >> 32))
#define TAG_OP(tag)         ((uint32_t)((tag) & 0xFFFFFFFF))
#define TAG_SWEEP           MAKE_TAG(MAX_CONNECTIONS, 0)   /* the sweep's timeout */

/* From <linux/io_uring.h>: lc_async_submit_raw takes any opcode */
#define IORING_OP_TIMEOUT       11
#define IORING_ENTER_GETEVENTS  1

/* ========================================================================
 * Connection state
 * ======================================================================== */

/* A slot is free while active is false. The accept thread claims a free
 * one, and the main thread frees it; each sets the other fields first and
 * then active, with a release store that the other's acquire load of
 * active pairs with, so each sees the fields as the other left them. */
typedef struct {
    int32_t       fd;
    _Atomic(bool) active;
    int64_t       deadline;      /* CLOCK_MONOTONIC, in ns: past it, the sweep shuts it down */
    uint32_t      request_len;   /* bytes of the request received so far */
    size_t        sent;          /* bytes of the response sent so far */
    bool          drain;         /* the client may have sent more than was read */
    uint8_t       request[REQUEST_BUF_SIZE];
    uint8_t       response[RESPONSE_BUF_SIZE];
    size_t        response_len;
} connection;

static connection      connections[MAX_CONNECTIONS];
static _Atomic(uint64_t) request_count   = 0;
static _Atomic(int32_t)  active_count    = 0;

/* The lock under which both threads use the ring. A mutex, not a spinlock:
 * its holder may be in io_uring_enter, which can send on a socket there and
 * then, and a thread that waits for it sleeps instead of spinning, which on
 * one CPU would spin out the holder's turn. */
static lc_mutex ring_lock = LC_MUTEX_INIT;

/* The sweep's timeout, and whether one is in flight: the main thread's */
static lc_timespec sweep_interval;
static bool        sweep_armed = false;

/* ========================================================================
 * Connection slot management
 * ======================================================================== */

/* Claim a free slot for client_fd, on the accept thread. Returns it, or -1
 * when every slot is taken. */
static int32_t connection_allocate(int32_t client_fd) {
    for (int32_t i = 0; i < MAX_CONNECTIONS; i++) {
        connection *conn = &connections[i];
        if (!atomic_load_explicit(&conn->active, memory_order_acquire)) {
            conn->fd           = client_fd;
            conn->deadline     = lc_time_now_monotonic() + (int64_t)CONNECTION_TIMEOUT_MS * 1000000;
            conn->request_len  = 0;
            conn->sent         = 0;
            conn->response_len = 0;
            conn->drain        = false;
            atomic_store_explicit(&conn->active, true, memory_order_release);
            atomic_fetch_add(&active_count, 1);
            return i;
        }
    }
    return -1;
}

/* Free a slot, on the main thread. The fd is cleared before the slot is
 * published free: the other way round, the accept thread could claim the
 * slot between the two stores, and the clear would overwrite the fd of
 * the connection that claimed it (httpd-6). */
static void connection_free(int32_t slot) {
    connections[slot].fd = -1;
    atomic_store_explicit(&connections[slot].active, false, memory_order_release);
    atomic_fetch_sub(&active_count, 1);
}

static void connection_close(int32_t slot) {
    lc_socket_close(connections[slot].fd);
    connection_free(slot);
}

/* Queue the next operation of a connection, tagged with its slot, and hand
 * it to the kernel: a receive of more of the request, after what came
 * (OP_READ), a send of what is left of the response (OP_WRITE), or a
 * receive into the request's buffer, whose bytes are dropped (OP_DRAIN).
 * Both threads submit, so under the ring's lock. False when the queue is
 * full, which with one operation in flight for each connection it is only
 * while the kernel refuses entries: the caller then closes the connection. */
static bool connection_submit(lc_async_ring *ring, int32_t slot, uint32_t op) {
    connection *conn = &connections[slot];
    uint64_t tag = MAKE_TAG(slot, op);
    lc_result queued;
    lc_mutex_lock(&ring_lock);
    if (op == OP_WRITE)
        queued = lc_async_submit_send(ring, conn->fd, conn->response + conn->sent,
                                      (uint32_t)(conn->response_len - conn->sent), 0, tag);
    else if (op == OP_READ)
        queued = lc_async_submit_receive(ring, conn->fd, conn->request + conn->request_len,
                                         REQUEST_BUF_SIZE - conn->request_len, 0, tag);
    else
        queued = lc_async_submit_receive(ring, conn->fd, conn->request, REQUEST_BUF_SIZE, 0, tag);
    lc_async_flush(ring);
    lc_mutex_unlock(&ring_lock);
    return lc_is_ok(queued);
}

/* Shut down the socket of each connection past its deadline, on the main
 * thread, which alone closes them. The operation it has in flight then
 * ends, a receive with 0 and a send with an error, and that completion
 * closes it (httpd-1). */
static void sweep(void) {
    int64_t now = lc_time_now_monotonic();
    for (int32_t i = 0; i < MAX_CONNECTIONS; i++) {
        connection *conn = &connections[i];
        if (atomic_load_explicit(&conn->active, memory_order_acquire) && now > conn->deadline)
            (void)lc_socket_shutdown(conn->fd, LC_SHUT_BOTH);
    }
}

/* ========================================================================
 * Integer to string helper (no printf!)
 * ======================================================================== */

/* Write decimal representation of value into buf.
 * Returns number of bytes written. */
static size_t uint_to_string(uint64_t value, uint8_t *buf, size_t buf_size) {
    if (value == 0) {
        if (buf_size > 0) buf[0] = '0';
        return 1;
    }

    /* Write digits in reverse */
    uint8_t tmp[20];
    size_t len = 0;
    while (value > 0 && len < sizeof(tmp)) {
        tmp[len++] = '0' + (uint8_t)(value % 10);
        value /= 10;
    }

    /* Reverse into output buffer */
    size_t written = 0;
    for (size_t i = len; i > 0 && written < buf_size; i--) {
        buf[written++] = tmp[i - 1];
    }
    return written;
}

/* ========================================================================
 * Port parser
 * ======================================================================== */

/* The port that str gives, from 1 to 65535, or 0 when it gives none:
 * lc_parse_uint64 refuses a sign, a zero in front and anything after the
 * digits, and a number out of range, which it never wraps (httpd-4). */
static uint16_t parse_port(const char *str) {
    lc_result port = lc_parse_uint64(str, lc_string_length(str), 1, 65535);
    return lc_is_ok(port) ? (uint16_t)port.value : 0;
}

/* ========================================================================
 * HTTP response builder
 * ======================================================================== */

/* Append len bytes of data to buf at *pos, and move *pos past them. False,
 * with nothing appended, when they do not fit. */
static bool buffer_append(uint8_t *buf, size_t buf_size, size_t *pos,
                          const char *data, size_t len) {
    if (len > buf_size - *pos) return false;
    lc_bytes_copy(buf + *pos, data, len);
    *pos += len;
    return true;
}

/* Build a whole response in buf. Returns its length, or 0 when it does not
 * fit: a response is never cut short, as a body cut short would contradict
 * its Content-Length (v-httpd-clamp). */
static size_t build_response(uint8_t *buf, size_t buf_size,
                             const char *status, size_t status_len,
                             const char *content_type, size_t content_type_len,
                             const char *body, size_t body_len) {
    uint8_t len_str[20];
    size_t len_str_len = uint_to_string(body_len, len_str, sizeof(len_str));
    size_t pos = 0;
    bool fits = buffer_append(buf, buf_size, &pos, S("HTTP/1.1 ")) &&
                buffer_append(buf, buf_size, &pos, status, status_len) &&
                buffer_append(buf, buf_size, &pos, S("\r\nContent-Type: ")) &&
                buffer_append(buf, buf_size, &pos, content_type, content_type_len) &&
                buffer_append(buf, buf_size, &pos, S("\r\nContent-Length: ")) &&
                buffer_append(buf, buf_size, &pos, (const char *)len_str, len_str_len) &&
                buffer_append(buf, buf_size, &pos, S("\r\nConnection: close\r\n"
                                                     "Server: lightc-httpd\r\n\r\n")) &&
                buffer_append(buf, buf_size, &pos, body, body_len);
    return fits ? pos : 0;
}

/* ========================================================================
 * Response bodies
 * ======================================================================== */

static const char INDEX_BODY[] =
    "<!DOCTYPE html>\n"
    "<html>\n"
    "<head><title>lightc httpd</title>\n"
    "<style>\n"
    "  body { font-family: monospace; background: #0a0a0a; color: #e0e0e0;\n"
    "         max-width: 640px; margin: 40px auto; padding: 0 20px; }\n"
    "  h1 { color: #f0c040; }\n"
    "  a { color: #60b0ff; }\n"
    "  .tag { background: #222; border: 1px solid #444;\n"
    "         padding: 2px 8px; border-radius: 4px; font-size: 0.85em; }\n"
    "</style></head>\n"
    "<body>\n"
    "<h1>lightc httpd</h1>\n"
    "<p>A tiny HTTP server with <b>zero libc dependencies</b>.</p>\n"
    "<p>\n"
    "  <span class=\"tag\">C23</span>\n"
    "  <span class=\"tag\">io_uring</span>\n"
    "  <span class=\"tag\">raw syscalls</span>\n"
    "  <span class=\"tag\">no libc</span>\n"
    "</p>\n"
    "<p>Built entirely on <b>lightc</b> &mdash; a freestanding C library that talks\n"
    "   directly to the Linux kernel via syscalls. No glibc, no musl, no\n"
    "   runtime overhead.</p>\n"
    "<h2>Endpoints</h2>\n"
    "<ul>\n"
    "  <li><a href=\"/\">/</a> &mdash; this page</li>\n"
    "  <li><a href=\"/stats\">/stats</a> &mdash; server statistics (JSON)</li>\n"
    "  <li><a href=\"/hello\">/hello</a> &mdash; a greeting</li>\n"
    "</ul>\n"
    "<h2>Architecture</h2>\n"
    "<ul>\n"
    "  <li>Accept thread: blocking <code>accept4</code> syscall</li>\n"
    "  <li>Main thread: <code>io_uring</code> completion processing</li>\n"
    "  <li>Async read/write on client sockets via io_uring</li>\n"
    "  <li>Mutex-protected submission ring for thread safety</li>\n"
    "</ul>\n"
    "<p style=\"color:#666;margin-top:40px;\">"
    "lightc &mdash; no libc, no problem.</p>\n"
    "</body></html>\n";

static const char HELLO_BODY[] =
    "Hello from lightc httpd!\n\n"
    "This response was served without any C library.\n"
    "Just raw syscalls, io_uring, and a dream.\n";

static const char NOT_FOUND_BODY[] =
    "<!DOCTYPE html>\n"
    "<html><head><title>404</title>\n"
    "<style>body{font-family:monospace;background:#0a0a0a;color:#e0e0e0;"
    "text-align:center;padding-top:80px;}</style></head>\n"
    "<body><h1>404 &mdash; Not Found</h1>\n"
    "<p>Nothing here. Try <a href=\"/\" style=\"color:#60b0ff;\">/</a></p>\n"
    "</body></html>\n";

static const char BAD_REQUEST_BODY[] =
    "400 Bad Request\n";

static const char TOO_LARGE_BODY[] =
    "431 Request Header Fields Too Large\n";

static const char SERVER_ERROR_BODY[] =
    "500 Internal Server Error\n";

/* Build a JSON stats response into the provided buffer.
 * Returns the number of bytes written, or 0 when they do not fit. */
static size_t build_stats_body(uint8_t *buf, size_t buf_size) {
    uint8_t requests[20], active[20];
    size_t requests_len = uint_to_string(atomic_load(&request_count), requests, sizeof(requests));
    int32_t ac = atomic_load(&active_count);
    size_t active_len = uint_to_string((uint64_t)(ac > 0 ? ac : 0), active, sizeof(active));

    size_t pos = 0;
    bool fits = buffer_append(buf, buf_size, &pos, S("{\"requests\":")) &&
                buffer_append(buf, buf_size, &pos, (const char *)requests, requests_len) &&
                buffer_append(buf, buf_size, &pos, S(",\"active_connections\":")) &&
                buffer_append(buf, buf_size, &pos, (const char *)active, active_len) &&
                buffer_append(buf, buf_size, &pos, S("}\n"));
    return fits ? pos : 0;
}

/* ========================================================================
 * HTTP request parsing
 * ======================================================================== */

/* The length of the request's head, through the blank line that ends its
 * headers: "\r\n\r\n", or "\n\n" from a client that ends its lines with
 * "\n" alone. 0 while they have not ended. */
static size_t request_head_length(const uint8_t *request, size_t request_len) {
    int64_t crlf = lc_string_find_substring((const char *)request, request_len, S("\r\n\r\n"));
    int64_t lf   = lc_string_find_substring((const char *)request, request_len, S("\n\n"));
    size_t end = crlf >= 0 ? (size_t)crlf + 4 : 0;
    if (lf >= 0 && (end == 0 || (size_t)lf + 2 < end)) end = (size_t)lf + 2;
    return end;
}

/* Extract the request path from a raw HTTP request.
 * Looks for "GET /path HTTP/1.x\r\n".
 * On success: sets *path and *path_len, returns true.
 * Only supports GET. */
static bool parse_request(const uint8_t *request, size_t request_len,
                          const char **path, size_t *path_len,
                          bool *is_get) {
    *is_get   = false;
    *path     = "/";
    *path_len = 1;

    if (request_len < 14) return false;  /* minimum: "GET / HTTP/1.1\r\n" */

    /* Check method */
    if (request[0] == 'G' && request[1] == 'E' && request[2] == 'T' &&
        request[3] == ' ') {
        *is_get = true;
    } else {
        return false;  /* unsupported method */
    }

    /* Find path: starts at position 4, ends at next space */
    const char *start = (const char *)request + 4;
    size_t remaining  = request_len - 4;

    int64_t space_idx = lc_string_find_byte(start, remaining, ' ');
    if (space_idx <= 0) return false;

    *path     = start;
    *path_len = (size_t)space_idx;

    return true;
}

/* ========================================================================
 * Request handling — parse request, build response, log it
 * ======================================================================== */

/* Log one request, "[httpd] GET <path> -> <code>", in one write, so that
 * the accept thread's lines do not split it; path is NULL for a request
 * that is no GET. The path is the client's, so each byte of it that is not
 * printable ASCII, and the backslash, is written as \xNN: raw, an ESC
 * would reach the operator's terminal, and a newline forge a line of the
 * log (v-httpd-loginject). */
static void log_request(const char *path, size_t path_len, const uint8_t *code) {
    static const char hex[] = "0123456789abcdef";
    uint8_t line[LOG_PATH_MAX * 4 + 64];
    size_t pos = 0;
    (void)buffer_append(line, sizeof(line), &pos, S("[httpd] "));
    if (path == NULL) {
        (void)buffer_append(line, sizeof(line), &pos, S("(bad request)"));
    } else {
        (void)buffer_append(line, sizeof(line), &pos, S("GET "));
        for (size_t i = 0; i < path_len && i < LOG_PATH_MAX; i++) {
            uint8_t c = (uint8_t)path[i];
            if (c >= 0x20 && c < 0x7f && c != '\\') {
                line[pos++] = c;
            } else {
                char escaped[4] = { '\\', 'x', hex[c >> 4], hex[c & 15] };
                (void)buffer_append(line, sizeof(line), &pos, escaped, 4);
            }
        }
        if (path_len > LOG_PATH_MAX) (void)buffer_append(line, sizeof(line), &pos, S("..."));
    }
    (void)buffer_append(line, sizeof(line), &pos, S(" -> "));
    (void)buffer_append(line, sizeof(line), &pos, (const char *)code, 3);
    (void)buffer_append(line, sizeof(line), &pos, S("\n"));
    lc_print_string(STDOUT, (const char *)line, pos);
}

/* Build the response in conn, or a 500 when it does not fit. */
static void respond(connection *conn, const char *status, size_t status_len,
                    const char *content_type, size_t content_type_len,
                    const char *body, size_t body_len) {
    conn->response_len = build_response(conn->response, RESPONSE_BUF_SIZE, status, status_len,
                                        content_type, content_type_len, body, body_len);
    if (conn->response_len == 0)
        conn->response_len = build_response(conn->response, RESPONSE_BUF_SIZE,
                                            S("500 Internal Server Error"), S("text/plain"),
                                            SERVER_ERROR_BODY, sizeof(SERVER_ERROR_BODY) - 1);
}

/* Answer the request in the slot, whose head is head_len bytes long, or
 * 0 when it filled the buffer before its headers ended. */
static void handle_request(int32_t slot, size_t head_len) {
    connection *conn = &connections[slot];

    atomic_fetch_add(&request_count, 1);

    const char *path = NULL;
    size_t path_len = 0;
    bool is_get = false;

    /* Bytes past the head, or a request refused before its end, as one
     * with a body may be: the client may send more than was read */
    conn->drain = head_len == 0 || head_len < conn->request_len;

    if (head_len == 0) {
        respond(conn, S("431 Request Header Fields Too Large"), S("text/plain"),
                TOO_LARGE_BODY, sizeof(TOO_LARGE_BODY) - 1);
    } else if (!parse_request(conn->request, head_len, &path, &path_len, &is_get) ||
               !is_get) {
        path = NULL;
        conn->drain = true;
        respond(conn, S("400 Bad Request"), S("text/plain"),
                BAD_REQUEST_BODY, sizeof(BAD_REQUEST_BODY) - 1);
    } else if (lc_string_equal(path, path_len, S("/"))) {
        /* Root: HTML info page */
        respond(conn, S("200 OK"), S("text/html; charset=utf-8"),
                INDEX_BODY, sizeof(INDEX_BODY) - 1);
    } else if (lc_string_equal(path, path_len, S("/hello"))) {
        /* Greeting */
        respond(conn, S("200 OK"), S("text/plain"),
                HELLO_BODY, sizeof(HELLO_BODY) - 1);
    } else if (lc_string_equal(path, path_len, S("/stats"))) {
        /* Stats JSON */
        uint8_t stats_buf[256];
        size_t stats_len = build_stats_body(stats_buf, sizeof(stats_buf));
        respond(conn, S("200 OK"), S("application/json"),
                (const char *)stats_buf, stats_len);
    } else {
        /* 404 Not Found */
        respond(conn, S("404 Not Found"), S("text/html; charset=utf-8"),
                NOT_FOUND_BODY, sizeof(NOT_FOUND_BODY) - 1);
    }

    /* The status code follows "HTTP/1.1 " */
    log_request(path, path_len, conn->response + 9);
}

/* ========================================================================
 * io_uring completion handler
 * ======================================================================== */

/* Submit the connection's next operation, or close it when the ring
 * cannot take it. */
static void connection_next(lc_async_ring *ring, int32_t slot, uint32_t op) {
    if (!connection_submit(ring, slot, op)) connection_close(slot);
}

static void handle_completion(lc_async_ring *ring, const lc_async_result *result) {
    if (result->tag == TAG_SWEEP) {
        /* The sweep's timeout ended: sweep, and let the loop arm the next */
        sweep();
        sweep_armed = false;
        return;
    }

    uint32_t slot = TAG_SLOT(result->tag);
    uint32_t op   = TAG_OP(result->tag);

    if (slot >= MAX_CONNECTIONS ||
        !atomic_load_explicit(&connections[slot].active, memory_order_acquire)) {
        return;  /* stale completion */
    }

    connection *conn = &connections[slot];
    int32_t res = result->result;

    if (res <= 0) {
        /* The client closed (0), the connection failed, or the sweep shut
         * it down: close it, whatever it was doing */
        connection_close((int32_t)slot);

    } else if (op == OP_READ) {
        /* More of the request: receive on until its headers end, then
         * answer it (httpd-2) */
        conn->request_len += (uint32_t)res;
        size_t head_len = request_head_length(conn->request, conn->request_len);
        if (head_len == 0 && conn->request_len < REQUEST_BUF_SIZE) {
            connection_next(ring, (int32_t)slot, OP_READ);
            return;
        }
        handle_request((int32_t)slot, head_len);
        connection_next(ring, (int32_t)slot, OP_WRITE);

    } else if (op == OP_WRITE) {
        /* A send can be short: send the rest (httpd-3) */
        conn->sent += (size_t)res;
        if (conn->sent < conn->response_len) {
            connection_next(ring, (int32_t)slot, OP_WRITE);
            return;
        }
        if (!conn->drain) {
            connection_close((int32_t)slot);
            return;
        }
        /* Shut the sending down, and drain until the client closes */
        (void)lc_socket_shutdown(conn->fd, LC_SHUT_WRITE);
        connection_next(ring, (int32_t)slot, OP_DRAIN);

    } else {
        /* OP_DRAIN: the client sent more; drop it and receive again */
        connection_next(ring, (int32_t)slot, OP_DRAIN);
    }
}

/* ========================================================================
 * Accept thread — blocks on accept, submits async reads
 * ======================================================================== */

typedef struct {
    int32_t         server_fd;
    lc_async_ring  *ring;
} accept_thread_arg;

static int32_t accept_thread_func(void *arg) {
    accept_thread_arg *a = (accept_thread_arg *)arg;
    int32_t server_fd    = a->server_fd;
    lc_async_ring *ring  = a->ring;
    int64_t backoff_ms   = 0;

    for (;;) {
        /* Every slot taken: leave the next connection in the listen
         * backlog until one is freed, rather than accept it to close it */
        while (atomic_load(&active_count) >= MAX_CONNECTIONS) lc_time_sleep_milliseconds(1);

        /* Blocking accept — waits for a new connection */
        lc_result r = lc_socket_accept_flags(server_fd, NULL, NULL, 0);
        if (lc_is_err(r)) {
            /* ECONNABORTED and EINTR end one accept: try again at once.
             * Another error, as EMFILE at the fd limit, lasts until
             * something changes, and accept4 fails at once while it does,
             * so wait before trying again: 10 ms, doubling to 100 ms
             * (httpd-5). The connections wait in the listen backlog. */
            if (r.error != LC_ERR_CONNABORTED && r.error != LC_ERR_INTR) {
                backoff_ms = backoff_ms == 0 ? 10 : backoff_ms >= 50 ? 100 : backoff_ms * 2;
                lc_time_sleep_milliseconds(backoff_ms);
            }
            continue;
        }
        backoff_ms = 0;
        int32_t client_fd = (int32_t)r.value;

        /* Allocate a connection slot */
        int32_t slot = connection_allocate(client_fd);
        if (slot < 0) {
            /* No free slots — reject */
            lc_print_line(STDOUT, S("[httpd] connection rejected: max reached"));
            lc_socket_close(client_fd);
            continue;
        }

        /* Submit async receive for the HTTP request */
        if (!connection_submit(ring, slot, OP_READ)) connection_close(slot);
    }

    return 0;
}

/* ========================================================================
 * Main — setup and event loop
 * ======================================================================== */

int main(int argc, char **argv, char **envp) {
    (void)envp;

    /* Parse port from argv[1] or default to 8080 */
    uint16_t port = 8080;
    if (argc > 1) {
        port = parse_port(argv[1]);
        if (port == 0) {
            lc_print_line(STDERR, S("httpd: invalid port number: give one from 1 to 65535"));
            return 1;
        }
    }

    /* Initialize connection slots */
    for (int32_t i = 0; i < MAX_CONNECTIONS; i++) {
        connections[i].fd     = -1;
        connections[i].active = false;
    }

    /* The sweep runs every tenth of a connection's time */
    int64_t sweep_ms = CONNECTION_TIMEOUT_MS / 10 > 0 ? CONNECTION_TIMEOUT_MS / 10 : 1;
    sweep_interval.seconds     = sweep_ms / 1000;
    sweep_interval.nanoseconds = (sweep_ms % 1000) * 1000000;

    /* Create io_uring ring */
    lc_result_ptr ring_r = lc_async_ring_create(RING_QUEUE_SIZE);
    if (lc_ptr_is_err(ring_r)) {
        lc_print_line(STDERR, S("httpd: failed to create io_uring ring"));
        return 1;
    }
    lc_async_ring *ring = ring_r.value;

    /* Create and bind server socket */
    lc_socket_address listen_addr = lc_socket_address_any(port);
    lc_result r = lc_socket_listen_on(&listen_addr, 128);
    if (lc_is_err(r)) {
        lc_print_line(STDERR, S("httpd: failed to bind server socket"));
        lc_async_ring_destroy(ring);
        return 1;
    }
    int32_t server_fd = (int32_t)r.value;

    /* Print startup message */
    lc_print_string(STDOUT, S("[httpd] lightc httpd listening on port "));
    lc_print_unsigned(STDOUT, port);
    lc_print_newline(STDOUT);
    lc_print_line(STDOUT, S("[httpd] endpoints: /  /hello  /stats"));

    /* Start the accept thread */
    accept_thread_arg thread_arg = { .server_fd = server_fd, .ring = ring };
    lc_thread accept_thread;
    if (lc_is_err(lc_thread_create(&accept_thread, accept_thread_func, &thread_arg))) {
        lc_print_line(STDERR, S("httpd: failed to create accept thread"));
        lc_socket_close(server_fd);
        lc_async_ring_destroy(ring);
        return 1;
    }

    /* Main event loop — process io_uring completions.
     *
     * We cannot call lc_async_wait while holding the lock, because
     * it blocks until a completion arrives — and the accept thread needs
     * the lock to submit the read that would produce that completion.
     *
     * Instead we split the wait into three steps:
     *   1. Lock -> arm the sweep's timeout if it is not -> flush -> unlock
     *   2. io_uring_enter on the ring's fd (blocking wait, no lock needed)
     *   3. Lock -> peek completions -> unlock, then handle them
     *
     * The enter of step 2 submits nothing and touches nothing of the
     * ring's in our memory, and the kernel takes it on the ring's fd
     * beside the accept thread's submissions. */
    for (;;) {
        lc_async_result results[32];

        /* Step 1 */
        lc_mutex_lock(&ring_lock);
        if (!sweep_armed)
            sweep_armed = lc_is_ok(lc_async_submit_raw(ring, IORING_OP_TIMEOUT, -1,
                                                       (uint64_t)(uintptr_t)&sweep_interval,
                                                       1, 0, 0, TAG_SWEEP));
        lc_async_flush(ring);
        lc_mutex_unlock(&ring_lock);

        /* Step 2: block until at least one completion is ready. A signal
         * ends the wait early (EINTR), and EAGAIN and EBUSY pass once
         * completions are reaped; any other error is the ring's own, and
         * ends the server rather than spin here. */
        lc_sysret entered = lc_kernel_io_ring_enter(lc_async_ring_fd(ring), 0, 1,
                                                    IORING_ENTER_GETEVENTS);
        if (entered < 0 && entered != -LC_ERR_INTR && entered != -LC_ERR_AGAIN &&
            entered != -LC_ERR_BUSY) {
            const char *name = lc_error_name((int32_t)-entered);
            lc_print_string(STDERR, S("httpd: io_uring_enter failed: "));
            lc_print_line(STDERR, name, lc_string_length(name));
            return 1;   /* the process ends, and the accept thread with it */
        }

        /* Step 3 */
        lc_mutex_lock(&ring_lock);
        uint32_t n = lc_async_peek(ring, results, 32);
        lc_mutex_unlock(&ring_lock);

        /* Handle each completed operation */
        for (uint32_t i = 0; i < n; i++) {
            handle_completion(ring, &results[i]);
        }
    }
}
