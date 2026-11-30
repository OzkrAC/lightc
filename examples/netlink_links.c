/*
 * netlink_links: list the network interfaces, as `ip link` does, with a
 * route netlink dump, which needs no privilege.
 *
 * An RTM_GETLINK request with NLM_F_DUMP asks for every interface of the
 * caller's network namespace. lc_netlink_request sends it and reads the
 * whole reply, part after part, into a buffer of LC_NETLINK_REPLY_SIZE
 * bytes, which holds any part of a dump, and calls the handler with each
 * interface's message: an lc_ifinfomsg, with the interface's index and
 * IFF_* flags, then attributes, of which IFLA_IFNAME is its name. What the
 * handler is given points into the buffer, so it copies out what it keeps.
 */
#include <lightc/netlink.h>
#include <lightc/print.h>
#include <lightc/socket.h>
#include <lightc/string.h>

#include "checks.h"

/* The request and the reply, as arrays of uint32_t, so that both are
 * 4-byte aligned, as netlink's messages are. The reply is static, as its
 * 32 KiB is much for a stack. */
static uint32_t request[64];
static uint32_t reply[LC_NETLINK_REPLY_SIZE / 4];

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

/* What the handler found. */
typedef struct {
    uint32_t links;
    bool     lo_is_loopback;     /* lo is there, with IFF_LOOPBACK */
} links_found;

/* The handler: called with each message of the reply that carries data,
 * here an interface. Prints its index, name and two of its flags. Returns
 * 0 to go on, or an error, which stops the request with it. */
static int32_t on_link(const lc_netlink_message *message, void *context) {
    links_found *found = context;
    if (message->header.type != RTM_NEWLINK) return LC_ERR_PROTO;

    lc_ifinfomsg link;
    lc_netlink_cursor attributes;
    lc_result r = lc_netlink_read_header(message, &link, sizeof link, &attributes);
    if (lc_is_err(r)) return r.error;
    lc_netlink_attr attribute;
    r = lc_netlink_find_attr(&attributes, IFLA_IFNAME, &attribute);
    if (lc_is_err(r)) return r.error;
    if (r.value == 0) return LC_ERR_BADMSG;     /* every interface has a name */
    char name[IFNAMSIZ];
    r = lc_netlink_attr_string(&attribute, name, sizeof name);
    if (lc_is_err(r)) return r.error;

    checks_say("  ");
    lc_print_signed(STDOUT, link.index);
    checks_say(": ");
    checks_say(name);
    if (link.flags & IFF_LOOPBACK) checks_say(" LOOPBACK");
    if (link.flags & IFF_UP) checks_say(" UP");
    lc_print_newline(STDOUT);

    found->links++;
    if (lc_string_equal(name, (size_t)r.value, "lo", 2) && (link.flags & IFF_LOOPBACK))
        found->lo_is_loopback = true;
    return 0;
}

int main(int argc, char **argv, char **envp) {
    (void)argc; (void)argv; (void)envp;

    lc_result r = lc_socket_open(LC_AF_NETLINK, LC_SOCK_RAW, NETLINK_ROUTE);
    if (!check("netlink_socket", lc_is_ok(r), r.error)) return checks_summary();
    int32_t fd = (int32_t)r.value;

    /* The builder's calls need no check each: the first that fails makes
     * the rest fail too, and lc_netlink_request returns its error. Each
     * request on a socket gets a sequence number of its own, by which
     * lc_netlink_request tells its reply. A dump during which an interface
     * changed gives LC_ERR_INTR, once read to its end: what the handler
     * saw may not hang together, so dump again. */
    links_found found;
    uint32_t sequence = 0;
    for (int tries = 0; tries < 3; tries++) {
        found = (links_found){ 0 };
        lc_netlink_builder b;
        lc_ifinfomsg every = { 0 };     /* family 0, index 0: every interface */
        lc_netlink_begin(&b, request, sizeof request, RTM_GETLINK, NLM_F_DUMP, ++sequence);
        lc_netlink_add_data(&b, &every, sizeof every);
        r = lc_netlink_request(fd, &b, reply, sizeof reply, on_link, &found);
        if (r.error != LC_ERR_INTR) break;
    }
    lc_socket_close(fd);

    /* value is the number of messages that carried data, each an interface */
    check("dump_links", lc_is_ok(r) && r.value >= 1 && r.value == found.links, r.error);
    check("lo_is_loopback", found.lo_is_loopback, 0);
    return checks_summary();
}
