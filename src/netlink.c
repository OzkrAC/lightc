#include <lightc/netlink.h>
#include <lightc/socket.h>
#include <lightc/string.h>
#include <lightc/syscall.h>
#include "kernel.h"          /* MSG_TRUNC, MSG_DONTWAIT */

/*
 * Route netlink: a builder over the caller's buffer, a reader that checks
 * each length it reads, and a request that sends a message and reads the
 * kernel's reply to its end. Nothing here touches state of the library's.
 */

/* n rounded up to a multiple of 4, as messages and attributes are laid
 * out. n is at most 4 GiB here, so this does not wrap. */
static size_t align4(size_t n) {
    return (n + 3u) & ~(size_t)3u;
}

/* The bits of an attribute's type that are no part of the type. */
#define ATTR_TYPE_FLAGS ((uint16_t)(NLA_F_NESTED | NLA_F_NET_BYTEORDER))

/* The highest errno: library codes start above it. */
#define ERRNO_MAX 4095

/* --- The builder --- */

/* Keeps the first error, and returns false for the call that failed. */
static bool fail(lc_netlink_builder *b, int32_t error) {
    if (b->error == 0) b->error = error;
    return false;
}

/* Whether b can take more: a message begun, and no error yet. */
static bool usable(lc_netlink_builder *b) {
    if (b->error != 0) return false;
    if (b->buffer == NULL || b->length < sizeof(lc_nlmsghdr)) return fail(b, LC_ERR_INVAL);
    return true;
}

/* Whether `bytes` more fit, or the builder fails with LC_ERR_NOBUFS. b->length
 * is never past b->size, so the subtraction does not wrap. */
static bool room(lc_netlink_builder *b, size_t bytes) {
    if (bytes > b->size - b->length) return fail(b, LC_ERR_NOBUFS);
    return true;
}

/* Writes length bytes of data, then zeros to a multiple of 4, where room
 * has made sure they fit. */
static void put(lc_netlink_builder *b, const void *data, size_t length) {
    uint8_t *at = b->buffer + b->length;
    size_t padded = align4(length);
    if (length > 0) lc_bytes_copy(at, data, length);
    if (padded > length) lc_bytes_fill(at + length, 0, padded - length);
    b->length += padded;
}

/* Writes the message's length into its header. */
static void put_length(lc_netlink_builder *b) {
    uint32_t length = (uint32_t)b->length;
    lc_bytes_copy(b->buffer, &length, sizeof length);
}

bool lc_netlink_begin(lc_netlink_builder *b, void *buffer, size_t size, uint16_t type, uint16_t flags,
                      uint32_t sequence) {
    b->buffer = buffer;
    b->size = size > UINT32_MAX ? UINT32_MAX : size;   /* nlmsg_len has 32 bits */
    b->length = 0;
    b->error = 0;
    b->depth = 0;
    if (buffer == NULL) {
        b->size = 0;
        return fail(b, LC_ERR_INVAL);
    }
    lc_nlmsghdr header = {
        .length = sizeof header,
        .type = type,
        .flags = (uint16_t)(flags | NLM_F_REQUEST),
        .sequence = sequence,
        .port_id = 0,
    };
    if (!room(b, sizeof header)) return false;
    put(b, &header, sizeof header);
    return true;
}

bool lc_netlink_add_data(lc_netlink_builder *b, const void *data, size_t length) {
    if (!usable(b)) return false;
    if (data == NULL && length > 0) return fail(b, LC_ERR_INVAL);
    if (length > b->size - b->length) return fail(b, LC_ERR_NOBUFS);
    if (!room(b, align4(length))) return false;
    put(b, data, length);
    put_length(b);
    return true;
}

bool lc_netlink_add_attr(lc_netlink_builder *b, uint16_t type, const void *value, size_t length) {
    if (!usable(b)) return false;
    if (value == NULL && length > 0) return fail(b, LC_ERR_INVAL);
    if (length > 0xffffu - sizeof(lc_rtattr)) return fail(b, LC_ERR_MSGSIZE);
    if (!room(b, align4(sizeof(lc_rtattr) + length))) return false;
    lc_rtattr header = { .length = (uint16_t)(sizeof header + length), .type = type };
    put(b, &header, sizeof header);
    put(b, value, length);
    put_length(b);
    return true;
}

bool lc_netlink_add_attr_u8(lc_netlink_builder *b, uint16_t type, uint8_t value) {
    return lc_netlink_add_attr(b, type, &value, sizeof value);
}

bool lc_netlink_add_attr_u16(lc_netlink_builder *b, uint16_t type, uint16_t value) {
    return lc_netlink_add_attr(b, type, &value, sizeof value);
}

bool lc_netlink_add_attr_u32(lc_netlink_builder *b, uint16_t type, uint32_t value) {
    return lc_netlink_add_attr(b, type, &value, sizeof value);
}

bool lc_netlink_add_attr_string(lc_netlink_builder *b, uint16_t type, const char *text) {
    if (!usable(b)) return false;
    if (text == NULL) return fail(b, LC_ERR_INVAL);
    return lc_netlink_add_attr(b, type, text, lc_string_length(text) + 1);
}

bool lc_netlink_nest_begin(lc_netlink_builder *b, uint16_t type) {
    if (!usable(b)) return false;
    if (b->depth == LC_NETLINK_NEST_MAX) return fail(b, LC_ERR_FULL);
    if (!room(b, sizeof(lc_rtattr))) return false;
    b->nests[b->depth++] = (uint32_t)b->length;
    lc_rtattr header = { .length = sizeof header, .type = type };
    put(b, &header, sizeof header);
    put_length(b);
    return true;
}

bool lc_netlink_nest_end(lc_netlink_builder *b) {
    if (!usable(b)) return false;
    if (b->depth == 0) return fail(b, LC_ERR_INVAL);
    size_t start = b->nests[b->depth - 1];
    size_t length = b->length - start;
    if (length > 0xffffu) return fail(b, LC_ERR_MSGSIZE);
    b->depth--;
    uint16_t field = (uint16_t)length;
    lc_bytes_copy(b->buffer + start, &field, sizeof field);
    return true;
}

lc_result lc_netlink_finish(lc_netlink_builder *b) {
    if (b->error != 0) return lc_err(b->error);
    if (b->buffer == NULL || b->length < sizeof(lc_nlmsghdr) || b->depth != 0) return lc_err(LC_ERR_INVAL);
    put_length(b);
    return lc_ok((int64_t)b->length);
}

/* --- The reader --- */

lc_netlink_cursor lc_netlink_messages(const void *buffer, size_t length) {
    return (lc_netlink_cursor){ .next = buffer, .left = buffer != NULL ? length : 0 };
}

/* Moves the cursor past an item of `length` bytes, which fit in what it
 * has left, and the padding after it, which may be missing at the end. */
static void step(lc_netlink_cursor *cursor, size_t length) {
    size_t padded = align4(length);
    if (padded > cursor->left) padded = cursor->left;
    cursor->next += padded;
    cursor->left -= padded;
}

lc_result lc_netlink_next_message(lc_netlink_cursor *cursor, lc_netlink_message *message) {
    if (cursor->left == 0) return lc_ok(0);
    lc_nlmsghdr header;
    if (cursor->left < sizeof header) return lc_err(LC_ERR_BADMSG);
    lc_bytes_copy(&header, cursor->next, sizeof header);
    if (header.length < sizeof header || header.length > cursor->left) return lc_err(LC_ERR_BADMSG);
    message->header = header;
    message->payload = cursor->next + sizeof header;
    message->payload_length = header.length - sizeof header;
    step(cursor, header.length);
    return lc_ok(1);
}

lc_result lc_netlink_read_header(const lc_netlink_message *message, void *header, size_t header_size,
                                 lc_netlink_cursor *attributes) {
    if (message->payload_length < header_size) return lc_err(LC_ERR_BADMSG);
    if (header != NULL && header_size > 0) lc_bytes_copy(header, message->payload, header_size);
    if (attributes != NULL) {
        size_t start = align4(header_size);
        if (start > message->payload_length) start = message->payload_length;
        *attributes = (lc_netlink_cursor){
            .next = message->payload + start,
            .left = message->payload_length - start,
        };
    }
    return lc_ok(0);
}

lc_result lc_netlink_next_attr(lc_netlink_cursor *cursor, lc_netlink_attr *attr) {
    if (cursor->left == 0) return lc_ok(0);
    lc_rtattr header;
    if (cursor->left < sizeof header) return lc_err(LC_ERR_BADMSG);
    lc_bytes_copy(&header, cursor->next, sizeof header);
    if (header.length < sizeof header || header.length > cursor->left) return lc_err(LC_ERR_BADMSG);
    attr->type = (uint16_t)(header.type & ~ATTR_TYPE_FLAGS);
    attr->flags = (uint16_t)(header.type & ATTR_TYPE_FLAGS);
    attr->value = cursor->next + sizeof header;
    attr->length = (size_t)header.length - sizeof header;
    step(cursor, header.length);
    return lc_ok(1);
}

lc_result lc_netlink_find_attr(const lc_netlink_cursor *cursor, uint16_t type, lc_netlink_attr *attr) {
    lc_netlink_cursor at = *cursor;
    uint16_t wanted = (uint16_t)(type & ~ATTR_TYPE_FLAGS);
    for (;;) {
        lc_netlink_attr found;
        lc_result r = lc_netlink_next_attr(&at, &found);
        if (r.error != 0 || r.value == 0) return r;
        if (found.type == wanted) {
            *attr = found;
            return lc_ok(1);
        }
    }
}

lc_netlink_cursor lc_netlink_nested(const lc_netlink_attr *attr) {
    return (lc_netlink_cursor){ .next = attr->value, .left = attr->length };
}

lc_result lc_netlink_attr_u8(const lc_netlink_attr *attr) {
    if (attr->length != sizeof(uint8_t)) return lc_err(LC_ERR_BADMSG);
    return lc_ok(attr->value[0]);
}

lc_result lc_netlink_attr_u16(const lc_netlink_attr *attr) {
    uint16_t value;
    if (attr->length != sizeof value) return lc_err(LC_ERR_BADMSG);
    lc_bytes_copy(&value, attr->value, sizeof value);
    return lc_ok(value);
}

lc_result lc_netlink_attr_u32(const lc_netlink_attr *attr) {
    uint32_t value;
    if (attr->length != sizeof value) return lc_err(LC_ERR_BADMSG);
    lc_bytes_copy(&value, attr->value, sizeof value);
    return lc_ok(value);
}

lc_result lc_netlink_attr_string(const lc_netlink_attr *attr, char *text, size_t size) {
    size_t length = 0;
    while (length < attr->length && attr->value[length] != '\0') length++;
    if (length >= size) {
        if (size > 0) text[0] = '\0';
        return lc_err(LC_ERR_NOBUFS);
    }
    lc_bytes_copy(text, attr->value, length);
    text[length] = '\0';
    return lc_ok((int64_t)length);
}

/* --- A request --- */

/* One receive into reply, again while a signal interrupts it. value = the
 * datagram's whole length, as MSG_TRUNC makes it, which may exceed
 * reply_size. *from is its sender's address when from is not NULL. */
static lc_result receive(int32_t fd, void *reply, size_t reply_size, int32_t flags, lc_sockaddr_nl *from) {
    lc_result r;
    do {
        uint32_t from_size = sizeof *from;
        if (from != NULL) lc_bytes_fill(from, 0, sizeof *from);
        r = lc_socket_receive_from_sockaddr(fd, reply, reply_size, flags | MSG_TRUNC, from,
                                            from != NULL ? &from_size : NULL);
        if (r.error == 0 && from != NULL && from_size != sizeof *from) from->family = 0;
    } while (r.error == LC_ERR_INTR);
    return r;
}

/* Reads and drops what fd holds, without waiting, and returns `error`.
 * After a reply it could not read to its end, so that the rest of it is
 * not taken for the next request's. The bound keeps a socket that is sent
 * to without pause from holding it for ever. */
static lc_result drop_queued(int32_t fd, void *reply, size_t reply_size, int32_t error) {
    for (uint32_t i = 0; i < 4096; i++)
        if (receive(fd, reply, reply_size, MSG_DONTWAIT, NULL).error != 0) break;
    return lc_err(error);
}

/* The errno in the int32_t that starts an NLMSG_ERROR's or an NLMSG_DONE's
 * payload, as 0 or a positive errno, or -1 for a value that is no errno. */
static int32_t reply_errno(const uint8_t *payload) {
    int32_t error;
    lc_bytes_copy(&error, payload, sizeof error);
    if (error > 0 || error < -ERRNO_MAX) return -1;
    return -error;
}

/* What the request returns once its reply ended: the handler's error
 * first, as it came first, then the kernel's, then a dump that changed. */
static lc_result outcome(int32_t handler_error, int32_t kernel_error, bool interrupted, int64_t handled) {
    if (handler_error != 0) return lc_err(handler_error);
    if (kernel_error != 0) return lc_err(kernel_error);
    if (interrupted) return lc_err(LC_ERR_INTR);
    return lc_ok(handled);
}

lc_result lc_netlink_request(int32_t fd, lc_netlink_builder *request, void *reply, size_t reply_size,
                             lc_netlink_handler handler, void *context) {
    lc_result r = lc_netlink_finish(request);
    if (r.error != 0) return r;
    if (reply == NULL || reply_size < sizeof(lc_nlmsghdr) + sizeof(lc_nlmsgerr)) return lc_err(LC_ERR_INVAL);

    lc_nlmsghdr sent;
    lc_bytes_copy(&sent, request->buffer, sizeof sent);
    sent.flags |= NLM_F_ACK;
    lc_bytes_copy(request->buffer, &sent, sizeof sent);

    lc_sockaddr_nl kernel = { .family = LC_AF_NETLINK, ._pad = 0, .port_id = 0, .groups = 0 };
    do {
        r = lc_socket_send_to_sockaddr(fd, request->buffer, request->length, 0, &kernel, sizeof kernel);
    } while (r.error == LC_ERR_INTR);
    if (r.error != 0) return r;
    if ((size_t)r.value != request->length) return drop_queued(fd, reply, reply_size, LC_ERR_IO);

    /* The send bound the socket, if nothing had, so it has its port id. */
    lc_sockaddr_nl self = { 0 };
    uint32_t self_size = sizeof self;
    lc_sysret named = lc_kernel_getsockname(fd, &self, &self_size);
    if (named < 0) return drop_queued(fd, reply, reply_size, (int32_t)-named);
    if (self_size != sizeof self || self.family != LC_AF_NETLINK)
        return drop_queued(fd, reply, reply_size, LC_ERR_INVAL);

    const uint8_t *bytes = reply;
    int64_t handled = 0;
    int32_t handler_error = 0;
    bool interrupted = false;
    for (;;) {
        lc_sockaddr_nl from;
        r = receive(fd, reply, reply_size, 0, &from);
        if (r.error != 0) return drop_queued(fd, reply, reply_size, r.error);
        size_t length = (size_t)r.value;
        /* Only the kernel's own datagrams to this socket hold its reply. */
        if (from.family != LC_AF_NETLINK || from.port_id != 0 || from.groups != 0) continue;

        if (length > reply_size) {
            /* Cut short: the first message's header, and an NLMSG_ERROR's
             * error, are in the 36 bytes that fit. */
            lc_nlmsghdr first;
            lc_bytes_copy(&first, bytes, sizeof first);
            if (first.sequence != sent.sequence || first.port_id != self.port_id) continue;
            if (first.type == NLMSG_ERROR && first.length >= sizeof first + sizeof(int32_t)) {
                int32_t error = reply_errno(bytes + sizeof first);
                if (error < 0) return drop_queued(fd, reply, reply_size, LC_ERR_BADMSG);
                if (first.flags & NLM_F_DUMP_INTR) interrupted = true;
                return outcome(handler_error, error, interrupted, handled);
            }
            return drop_queued(fd, reply, reply_size, LC_ERR_MSGSIZE);
        }

        lc_netlink_cursor messages = lc_netlink_messages(reply, length);
        for (;;) {
            lc_netlink_message m;
            lc_result next = lc_netlink_next_message(&messages, &m);
            if (next.error != 0) return drop_queued(fd, reply, reply_size, next.error);
            if (next.value == 0) break;
            if (m.header.sequence != sent.sequence || m.header.port_id != self.port_id) continue;
            if (m.header.flags & NLM_F_DUMP_INTR) interrupted = true;
            if (m.header.type == NLMSG_ERROR || m.header.type == NLMSG_DONE) {
                int32_t error = 0;
                if (m.payload_length >= sizeof(int32_t))
                    error = reply_errno(m.payload);
                else if (m.header.type == NLMSG_ERROR)
                    error = -1;     /* an NLMSG_DONE may have no payload */
                if (error < 0) return drop_queued(fd, reply, reply_size, LC_ERR_BADMSG);
                return outcome(handler_error, error, interrupted, handled);
            }
            if (m.header.type < NLMSG_MIN_TYPE) continue;   /* NLMSG_NOOP, NLMSG_OVERRUN */
            handled++;
            if (handler != NULL && handler_error == 0) handler_error = handler(&m, context);
        }
    }
}
