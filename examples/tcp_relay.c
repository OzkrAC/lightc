/*
 * tcp_relay: copy bytes both ways between two TCP connections, as a port
 * forwarder does, with lc_poll to a deadline.
 *
 * A client connects to the relay's listener, on 127.0.0.1 at a port the
 * kernel picks. The relay takes the connection, opens one of its own to a
 * server, and copies what each side sends to the other. Its two sockets
 * are non-blocking: lc_poll says which one it can read or write, and a
 * receive or send that would wait gives LC_ERR_AGAIN. A side that ends what
 * it sends makes the receive give 0, and the relay passes that end on, with
 * a shutdown of its writing to the other side. Once both sides have ended,
 * and each has had all the other sent, the relay is done.
 *
 * Here the client sends a megabyte and ends. The server reads to that end,
 * checking that each byte came, and in order, then answers and ends. Each
 * runs in a thread of its own, with blocking sockets, beside the relay in
 * main.
 */
#include <lightc/event.h>
#include <lightc/socket.h>
#include <lightc/string.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <lightc/time.h>

#include "checks.h"

#define PAYLOAD_SIZE (1024 * 1024)          /* what the client sends: more than the sockets hold */
#define DEADLINE_NS  (10 * 1000000000LL)    /* how long the relay may take */
#define ANSWER       "all in order"

/* Print a check's name and its result, with the name of the errno that
 * failed it, if one did. Returns whether it passed. */
static bool check(const char *name, bool passed, int32_t error) {
    checks_say(name);
    if (!passed && error != 0) {
        checks_say(" (");
        checks_say(lc_error_name(error));
        checks_say(")");
    }
    say_pass_fail(passed);
    return passed;
}

/* The byte at offset i of the payload. Its period, 251, is prime, so a
 * block that is lost, doubled or moved shows, whatever its size. */
static uint8_t payload_byte(size_t i) {
    return (uint8_t)(i % 251);
}

/* ---- The relay ---- */

/* One way through the relay: what it received from `from` that `to` has
 * not taken yet, buffer[sent..length). */
typedef struct {
    int32_t from, to;
    bool    ended;          /* from has ended what it sends, and to has been told */
    size_t  length, sent;
    uint8_t buffer[8192];
} relay_way;

/* Move one way on by what lc_poll found on its sockets: send what it holds
 * when `to` can take some, or else receive when `from` has data or its
 * end. 0, or the error that ends the relay. */
static int32_t relay_step(relay_way *way, int16_t from_events, int16_t to_events) {
    if (way->sent < way->length) {
        if ((to_events & (LC_POLLOUT | LC_POLLERR | LC_POLLHUP)) == 0) return 0;
        lc_result r = lc_socket_send(way->to, way->buffer + way->sent, way->length - way->sent);
        if (r.error == LC_ERR_AGAIN) return 0;
        if (lc_is_err(r)) return r.error;
        way->sent += (size_t)r.value;
        return 0;
    }
    if (way->ended || (from_events & (LC_POLLIN | LC_POLLERR | LC_POLLHUP)) == 0) return 0;
    lc_result r = lc_socket_receive(way->from, way->buffer, sizeof way->buffer);
    if (r.error == LC_ERR_AGAIN) return 0;
    if (lc_is_err(r)) return r.error;
    if (r.value == 0) {
        /* from's end, after all it sent: pass it on */
        way->ended = true;
        return lc_socket_shutdown(way->to, LC_SHUT_WRITE).error;
    }
    way->length = (size_t)r.value;
    way->sent = 0;
    return 0;
}

/* Relay between the connected, non-blocking sockets a and b until both
 * have ended, or until CLOCK_MONOTONIC reaches deadline_ns. 0, or the
 * error that stopped it: LC_ERR_TIMEDOUT at the deadline. */
static int32_t relay(int32_t a, int32_t b, int64_t deadline_ns) {
    relay_way ways[2] = { { .from = a, .to = b }, { .from = b, .to = a } };
    while (!ways[0].ended || !ways[1].ended) {
        /* ways[i] receives from fds[i] and sends to fds[1 - i]. A socket
         * with nothing to wait for gets fd -1, so that a hang-up the kernel
         * reports on it does not end each wait at once. */
        lc_pollfd fds[2] = { { .fd = a }, { .fd = b } };
        for (int i = 0; i < 2; i++) {
            if (ways[i].sent < ways[i].length) fds[1 - i].events |= LC_POLLOUT;
            else if (!ways[i].ended) fds[i].events |= LC_POLLIN;
        }
        for (int i = 0; i < 2; i++)
            if (fds[i].events == 0) fds[i].fd = -1;

        lc_result ready = lc_poll(fds, 2, deadline_ns);
        /* A signal handler ran: look at what it set, such as a flag that
         * asks to stop, then wait again, to the same deadline. */
        if (ready.error == LC_ERR_INTR) continue;
        if (lc_is_err(ready)) return ready.error;
        if (ready.value == 0) return LC_ERR_TIMEDOUT;
        for (int i = 0; i < 2; i++) {
            int32_t error = relay_step(&ways[i], fds[i].revents, fds[1 - i].revents);
            if (error != 0) return error;
        }
    }
    return 0;
}

/* ---- Connections ---- */

/* A listener on 127.0.0.1 at a port the kernel picks. value = its fd, and
 * *address is its address as getsockname reads it back, with that port. */
static lc_result listen_on_loopback(lc_socket_address *address) {
    *address = lc_socket_address_create(127, 0, 0, 1, 0);
    lc_result r = lc_socket_listen_on(address, 8);
    if (lc_is_err(r)) return r;
    uint32_t length = sizeof *address;
    lc_result named = lc_result_from_sysret(lc_kernel_getsockname((int32_t)r.value, address, &length));
    if (lc_is_ok(named)) return r;
    lc_socket_close((int32_t)r.value);
    return named;
}

/* Connect the non-blocking socket fd to address by deadline_ns. Its
 * connect gives LC_ERR_INPROGRESS while the handshake goes on; the socket
 * is writable once that ends, and LC_SO_ERROR then holds the connect's
 * errno, or 0. */
static lc_result connect_by(int32_t fd, const lc_socket_address *address, int64_t deadline_ns) {
    lc_result r = lc_socket_connect(fd, address);
    if (r.error != LC_ERR_INPROGRESS) return r;
    do {
        r = lc_wait_fd(fd, LC_POLLOUT, deadline_ns);
    } while (r.error == LC_ERR_INTR);     /* a signal handler ran: wait again */
    if (lc_is_err(r)) return r;
    int32_t error = 0;
    uint32_t length = sizeof error;
    r = lc_socket_get_option(fd, LC_SOL_SOCKET, LC_SO_ERROR, &error, &length);
    if (lc_is_err(r)) return r;
    return error != 0 ? lc_err(error) : lc_ok(0);
}

/* ---- The client and the server, each in a thread ---- */

typedef struct {
    int32_t fd;              /* connected and blocking */
    size_t  received;        /* the server: bytes before the client's end */
    bool    in_order;        /* the server: each was the payload's, at its offset */
    char    answer[64];      /* the client: what came back before the server's end */
    size_t  answer_length;
} peer;

/* The client: send the payload and end, then read the answer to its end.
 * Returns 0, or the errno that stopped it. */
static int32_t client_main(void *arg) {
    peer *client = arg;
    uint8_t block[4096];
    for (size_t sent = 0; sent < PAYLOAD_SIZE;) {
        size_t count = PAYLOAD_SIZE - sent < sizeof block ? PAYLOAD_SIZE - sent : sizeof block;
        for (size_t i = 0; i < count; i++) block[i] = payload_byte(sent + i);
        lc_result r = lc_socket_send(client->fd, block, count);
        if (lc_is_err(r)) return r.error;
        sent += (size_t)r.value;
    }
    lc_result r = lc_socket_shutdown(client->fd, LC_SHUT_WRITE);
    if (lc_is_err(r)) return r.error;
    for (;;) {
        size_t room = sizeof client->answer - client->answer_length;
        if (room == 0) return LC_ERR_NOBUFS;
        r = lc_socket_receive(client->fd, client->answer + client->answer_length, room);
        if (lc_is_err(r)) return r.error;
        if (r.value == 0) return 0;      /* the server's end */
        client->answer_length += (size_t)r.value;
    }
}

/* The server: read to the client's end, checking each byte, then answer
 * and end. Returns 0, or the errno that stopped it. */
static int32_t server_main(void *arg) {
    peer *server = arg;
    uint8_t block[4096];
    server->in_order = true;
    for (;;) {
        lc_result r = lc_socket_receive(server->fd, block, sizeof block);
        if (lc_is_err(r)) return r.error;
        if (r.value == 0) break;         /* the client's end */
        for (size_t i = 0; i < (size_t)r.value; i++)
            if (block[i] != payload_byte(server->received + i)) server->in_order = false;
        server->received += (size_t)r.value;
    }
    lc_result r = lc_socket_send(server->fd, ANSWER, sizeof ANSWER - 1);
    if (lc_is_ok(r)) r = lc_socket_shutdown(server->fd, LC_SHUT_WRITE);
    return r.error;
}

/* What a thread returned, or the join's error. */
static int32_t thread_error(lc_thread *thread) {
    lc_result r = lc_thread_join_result(thread);
    return lc_is_err(r) ? r.error : (int32_t)r.value;
}

int main(int argc, char **argv, char **envp) {
    (void)argc; (void)argv; (void)envp;
    int32_t front = -1, back = -1, near = -1, far = -1;
    peer client = { .fd = -1 }, server = { .fd = -1 };
    int64_t deadline = lc_time_now_ns(LC_CLOCK_MONOTONIC) + DEADLINE_NS;

    /* The relay's listener, and the server's. */
    lc_socket_address front_address, back_address;
    lc_result r = listen_on_loopback(&front_address);
    if (lc_is_ok(r)) {
        front = (int32_t)r.value;
        r = listen_on_loopback(&back_address);
    }
    if (lc_is_ok(r)) back = (int32_t)r.value;
    if (!check("listen_on_loopback",
               lc_is_ok(r) && front_address.port != 0
                   && front_address.addr == lc_host_to_network_32(LC_INADDR_LOOPBACK),
               r.error))
        goto done;

    /* The client connects to the relay, which takes the connection
     * non-blocking, and connects on to the server, non-blocking too. A
     * connect to a listener on this machine is done once the kernel has
     * queued it for the listener's accept. */
    r = lc_socket_open(LC_AF_INET, LC_SOCK_STREAM, 0);
    if (lc_is_ok(r)) {
        client.fd = (int32_t)r.value;
        r = lc_socket_connect(client.fd, &front_address);
    }
    if (lc_is_ok(r)) r = lc_socket_accept_flags(front, NULL, NULL, LC_SOCK_NONBLOCK);
    if (lc_is_ok(r)) {
        near = (int32_t)r.value;
        r = lc_socket_open(LC_AF_INET, LC_SOCK_STREAM | LC_SOCK_NONBLOCK, 0);
    }
    if (lc_is_ok(r)) {
        far = (int32_t)r.value;
        r = connect_by(far, &back_address, deadline);
    }
    if (lc_is_ok(r)) r = lc_socket_accept_flags(back, NULL, NULL, 0);
    if (lc_is_ok(r)) server.fd = (int32_t)r.value;
    if (!check("connect_through_the_relay", lc_is_ok(r), r.error)) goto done;

    /* The relay runs here while the client and the server run in their
     * threads. Then the relay closes its sockets, which also ends any wait
     * of theirs had it stopped early. A handle whose create failed joins
     * at once. */
    lc_thread client_thread = { 0 }, server_thread = { 0 };
    r = lc_thread_create(&server_thread, server_main, &server);
    if (lc_is_ok(r)) r = lc_thread_create(&client_thread, client_main, &client);
    int32_t relayed = lc_is_ok(r) ? relay(near, far, deadline) : r.error;
    lc_socket_close(near);
    lc_socket_close(far);
    near = far = -1;
    int32_t client_error = thread_error(&client_thread);
    int32_t server_error = thread_error(&server_thread);

    check("relay_ends_on_eof", relayed == 0, relayed);
    check("bytes_whole_and_in_order",
          server_error == 0 && server.received == PAYLOAD_SIZE && server.in_order, server_error);
    check("answer_relayed_back",
          client_error == 0 && lc_string_equal(client.answer, client.answer_length, ANSWER, sizeof ANSWER - 1),
          client_error);

done:
    if (server.fd >= 0) lc_socket_close(server.fd);
    if (client.fd >= 0) lc_socket_close(client.fd);
    if (far >= 0) lc_socket_close(far);
    if (near >= 0) lc_socket_close(near);
    if (back >= 0) lc_socket_close(back);
    if (front >= 0) lc_socket_close(front);
    return checks_summary();
}
