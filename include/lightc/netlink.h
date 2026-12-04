#ifndef LIGHTC_NETLINK_H
#define LIGHTC_NETLINK_H

#include "socket.h"
#include "types.h"

/*
 * Route netlink: the kernel's configuration of interfaces, addresses and
 * routes, which `ip` talks to, and the flags of an interface.
 *
 * A netlink socket carries messages. Each is a header, lc_nlmsghdr, then
 * the header of its kind, as an interface's lc_ifinfomsg, an address's
 * lc_ifaddrmsg or a route's lc_rtmsg, then attributes: each a length, a
 * type and a value, and each starting at a multiple of 4 bytes. A nested
 * attribute holds others as its value. The structures here have the
 * kernel's layouts, the constants the kernel's names and values, and
 * tests/abi_check.c checks each against the kernel's UAPI headers on both
 * arches.
 *
 * lc_socket_open(LC_AF_NETLINK, LC_SOCK_RAW, NETLINK_ROUTE) opens the
 * socket, close-on-exec. Then this sets eth0 up, as `ip link set eth0 up`
 * does:
 *
 *   static uint32_t request[64], reply[LC_NETLINK_REPLY_SIZE / 4];
 *   lc_netlink_builder b;
 *   lc_netlink_begin(&b, request, sizeof request, RTM_NEWLINK, 0, ++sequence);
 *   lc_ifinfomsg ifi = { .flags = IFF_UP, .change = IFF_UP };
 *   lc_netlink_add_data(&b, &ifi, sizeof ifi);
 *   lc_netlink_add_attr_string(&b, IFLA_IFNAME, "eth0");
 *   lc_result r = lc_netlink_request(fd, &b, reply, sizeof reply, NULL, NULL);
 *
 * and r.error is 0, or the errno with which the kernel refused it, as
 * LC_ERR_PERM without CAP_NET_ADMIN or LC_ERR_NODEV for no such interface.
 *
 * The builder writes a message into the caller's buffer, never past its
 * size. A call that does not fit writes nothing and returns false, and so
 * does every call after it, so a message can be built with no check after
 * each call: lc_netlink_finish, or lc_netlink_request, which calls it, gives
 * the first error.
 *
 * The reader walks the messages of a buffer, and the attributes of a
 * message or of a nested attribute, with a cursor that holds what is left
 * to read. It checks each length it reads against what is left: a length
 * shorter than its header, or one that runs past the end of the buffer,
 * of the message or of the nest it is in, gives LC_ERR_BADMSG, and it reads
 * no byte outside what it was given. What it gives points into the buffer,
 * which must outlive it. A value is 4-byte aligned only where the buffer
 * is, so copy one out, with lc_bytes_copy or lc_netlink_attr_u32, rather
 * than read it through a cast pointer.
 *
 * Interface flags: lc_ifreq is the struct ifreq of SIOCGIFFLAGS and
 * SIOCSIFFLAGS, which lc_kernel_device_control makes on any socket, as an
 * AF_INET datagram one. Bringing lo up so takes no netlink:
 *
 *   lc_ifreq ifr = { .name = "lo" };
 *   lc_kernel_device_control(fd, SIOCGIFFLAGS, &ifr);
 *   ifr.flags |= IFF_UP;
 *   lc_kernel_device_control(fd, SIOCSIFFLAGS, &ifr);
 *
 * No function here touches state of lightc's, so the child of a raw clone
 * can call one, and so can a signal handler, with objects of its own:
 * lc_netlink_request where its handler can be called there too. Only
 * lc_netlink_request makes system calls.
 */

/* --- Protocol (<linux/netlink.h>), lc_socket_open's for route netlink --- */

#define NETLINK_ROUTE           0

/* --- Netlink's own message types (<linux/netlink.h>) --- */

#define NLMSG_NOOP              0x1     /* nothing: pass it over */
#define NLMSG_ERROR             0x2     /* an lc_nlmsgerr: an acknowledgement, or a refusal */
#define NLMSG_DONE              0x3     /* the end of a dump; an int32_t, 0 or minus an errno */
#define NLMSG_OVERRUN           0x4     /* data lost */
#define NLMSG_MIN_TYPE          0x10    /* the first type of a family's own, as RTM_* */

/* --- Message flags, lc_nlmsghdr.flags (<linux/netlink.h>) --- */

#define NLM_F_REQUEST           0x01    /* a request: lc_netlink_begin sets it */
#define NLM_F_MULTI             0x02    /* a part of a reply of several messages */
#define NLM_F_ACK               0x04    /* answer with an acknowledgement */
#define NLM_F_ECHO              0x08    /* send the request back */
#define NLM_F_DUMP_INTR         0x10    /* the dump changed while it was read */
#define NLM_F_DUMP_FILTERED     0x20    /* the dump was filtered as asked */

/* of a GET request */
#define NLM_F_ROOT              0x100   /* every entry */
#define NLM_F_MATCH             0x200   /* every entry that matches */
#define NLM_F_ATOMIC            0x400   /* a snapshot of the table */
#define NLM_F_DUMP              (NLM_F_ROOT | NLM_F_MATCH)

/* of a NEW request */
#define NLM_F_REPLACE           0x100   /* replace what is there */
#define NLM_F_EXCL              0x200   /* fail with EEXIST where it is there */
#define NLM_F_CREATE            0x400   /* create it where it is not */
#define NLM_F_APPEND            0x800   /* add it after the others */

/* of a DELETE request */
#define NLM_F_NONREC            0x100   /* do not delete recursively */
#define NLM_F_BULK              0x200   /* delete every one that matches */

/* of an acknowledgement */
#define NLM_F_CAPPED            0x100   /* the request it echoes is cut to its header */
#define NLM_F_ACK_TLVS          0x200   /* extended acknowledgement attributes follow */

/* --- Attribute type bits, lc_rtattr.type (<linux/netlink.h>) --- */

#define NLA_F_NESTED            (1 << 15)   /* the value is attributes */
#define NLA_F_NET_BYTEORDER     (1 << 14)   /* the value is in network byte order */
#define NLA_TYPE_MASK           ~(NLA_F_NESTED | NLA_F_NET_BYTEORDER)

/* --- Route netlink's message types (<linux/rtnetlink.h>) --- */

#define RTM_NEWLINK             16      /* create an interface, or change one */
#define RTM_DELLINK             17
#define RTM_GETLINK             18
#define RTM_SETLINK             19
#define RTM_NEWADDR             20
#define RTM_DELADDR             21
#define RTM_GETADDR             22
#define RTM_NEWROUTE            24
#define RTM_DELROUTE            25
#define RTM_GETROUTE            26

/* --- An interface's attributes, after an lc_ifinfomsg (<linux/if_link.h>) --- */

#define IFLA_UNSPEC             0
#define IFLA_ADDRESS            1       /* its hardware address */
#define IFLA_BROADCAST          2
#define IFLA_IFNAME             3       /* its name, a string with its NUL */
#define IFLA_MTU                4       /* uint32_t */
#define IFLA_LINK               5       /* uint32_t: the index of the interface it is on */
#define IFLA_QDISC              6
#define IFLA_STATS              7
#define IFLA_MASTER             10      /* uint32_t: the index of its bridge or bond */
#define IFLA_TXQLEN             13
#define IFLA_OPERSTATE          16      /* uint8_t */
#define IFLA_LINKMODE           17
#define IFLA_LINKINFO           18      /* nested: IFLA_INFO_* */
#define IFLA_NET_NS_PID         19      /* uint32_t: move it to this process's network namespace */
#define IFLA_IFALIAS            20      /* text */
#define IFLA_STATS64            23
#define IFLA_AF_SPEC            26
#define IFLA_GROUP              27
#define IFLA_NET_NS_FD          28      /* uint32_t: move it to this fd's network namespace */
#define IFLA_EXT_MASK           29
#define IFLA_PROMISCUITY        30
#define IFLA_NUM_TX_QUEUES      31
#define IFLA_NUM_RX_QUEUES      32
#define IFLA_CARRIER            33      /* uint8_t */
#define IFLA_LINK_NETNSID       37
#define IFLA_MIN_MTU            50
#define IFLA_MAX_MTU            51
#define IFLA_ALT_IFNAME         53
#define IFLA_PERM_ADDRESS       54

/* in IFLA_LINKINFO */
#define IFLA_INFO_UNSPEC        0
#define IFLA_INFO_KIND          1       /* its driver, as "veth" or "bridge" */
#define IFLA_INFO_DATA          2       /* nested: the driver's own, as VETH_INFO_* */
#define IFLA_INFO_XSTATS        3
#define IFLA_INFO_SLAVE_KIND    4       /* the driver of its master, as "bridge" */
#define IFLA_INFO_SLAVE_DATA    5       /* nested: its master's settings of it, as IFLA_BRPORT_* */

/* in IFLA_INFO_SLAVE_DATA of a bridge's port */
#define IFLA_BRPORT_ISOLATED    33      /* uint8_t: 1 keeps it from the bridge's other isolated ports */

/* in IFLA_INFO_DATA of a veth (<linux/veth.h>) */
#define VETH_INFO_UNSPEC        0
#define VETH_INFO_PEER          1       /* the peer: an lc_ifinfomsg, then its IFLA_* attributes */

/* --- An address's attributes, after an lc_ifaddrmsg (<linux/if_addr.h>) --- */

#define IFA_UNSPEC              0
#define IFA_ADDRESS             1       /* the address, or the peer's of a point-to-point link */
#define IFA_LOCAL               2       /* the local address */
#define IFA_LABEL               3       /* a string with its NUL */
#define IFA_BROADCAST           4
#define IFA_ANYCAST             5
#define IFA_CACHEINFO           6
#define IFA_MULTICAST           7
#define IFA_FLAGS               8       /* uint32_t */
#define IFA_RT_PRIORITY         9       /* uint32_t: the metric of its prefix route */

/* --- A route's attributes, after an lc_rtmsg (<linux/rtnetlink.h>) --- */

#define RTA_UNSPEC              0
#define RTA_DST                 1       /* the destination's address */
#define RTA_SRC                 2
#define RTA_IIF                 3       /* uint32_t: the index of the interface it comes in on */
#define RTA_OIF                 4       /* uint32_t: the index of the interface it goes out on */
#define RTA_GATEWAY             5       /* the gateway's address */
#define RTA_PRIORITY            6       /* uint32_t: its metric */
#define RTA_PREFSRC             7
#define RTA_METRICS             8
#define RTA_MULTIPATH           9
#define RTA_FLOW                11
#define RTA_CACHEINFO           12
#define RTA_TABLE               15      /* uint32_t: its table, which lc_rtmsg.table holds only up to 255 */
#define RTA_MARK                16
#define RTA_PREF                20

/* lc_rtmsg.table (<linux/rtnetlink.h>) */
#define RT_TABLE_UNSPEC         0
#define RT_TABLE_COMPAT         252
#define RT_TABLE_DEFAULT        253
#define RT_TABLE_MAIN           254
#define RT_TABLE_LOCAL          255

/* lc_rtmsg.scope and lc_ifaddrmsg.scope: how far it reaches */
#define RT_SCOPE_UNIVERSE       0
#define RT_SCOPE_SITE           200
#define RT_SCOPE_LINK           253
#define RT_SCOPE_HOST           254
#define RT_SCOPE_NOWHERE        255

/* lc_rtmsg.protocol: what made the route */
#define RTPROT_UNSPEC           0
#define RTPROT_REDIRECT         1
#define RTPROT_KERNEL           2
#define RTPROT_BOOT             3       /* the administrator, as `ip route add` does */
#define RTPROT_STATIC           4

/* lc_rtmsg.type */
#define RTN_UNSPEC              0
#define RTN_UNICAST             1       /* a gateway or a direct route */
#define RTN_LOCAL               2
#define RTN_BROADCAST           3
#define RTN_ANYCAST             4
#define RTN_MULTICAST           5
#define RTN_BLACKHOLE           6
#define RTN_UNREACHABLE         7
#define RTN_PROHIBIT            8
#define RTN_THROW               9
#define RTN_NAT                 10
#define RTN_XRESOLVE            11

/* --- An interface's flags, lc_ifinfomsg.flags and lc_ifreq.flags (<linux/if.h>) --- */

#define IFF_UP                  0x1     /* it is up: the administrator's setting */
#define IFF_BROADCAST           0x2
#define IFF_LOOPBACK            0x8
#define IFF_POINTOPOINT         0x10
#define IFF_RUNNING             0x40    /* it is up and has a carrier */
#define IFF_NOARP               0x80
#define IFF_PROMISC             0x100
#define IFF_ALLMULTI            0x200
#define IFF_MULTICAST           0x1000
#define IFF_LOWER_UP            0x10000 /* it has a carrier */

/* The size of an interface's name, with its NUL (<linux/if.h>). */
#define IFNAMSIZ                16

/* ioctl requests on any socket: read and write an interface's flags
 * through an lc_ifreq (<linux/sockios.h>). Writing them needs
 * CAP_NET_ADMIN in the user namespace of its network namespace. */
#define SIOCGIFFLAGS            0x8913
#define SIOCSIFFLAGS            0x8914

/* --- Buffers --- */

/* A reply buffer of this many bytes holds every part of a dump, and the
 * kernel's usual single replies. The kernel fills each part of a dump up
 * to the larger of two sizes: a page or 8 KiB, whichever is less, and the
 * largest buffer a receive on the socket has taken, up to 32 KiB less the
 * kernel's own overhead. So a buffer below 8 KiB may not hold a part, and
 * a socket that once received into a larger buffer than a request's may
 * send it parts too large: give each request on a socket the same size. A
 * reply that does not fit gives LC_ERR_MSGSIZE, never a reply cut short. */
#define LC_NETLINK_REPLY_SIZE   32768

/* The most nested attributes a builder holds open at once. */
#define LC_NETLINK_NEST_MAX     8

/* --- Structures: the kernel's, with its layouts --- */

/* struct sockaddr_nl: a netlink socket's address. The kernel's is port 0. */
typedef struct {
    uint16_t family;            /* nl_family: LC_AF_NETLINK */
    uint16_t _pad;
    uint32_t port_id;           /* nl_pid: the socket's port id, 0 for the kernel */
    uint32_t groups;            /* nl_groups: a mask of multicast groups */
} lc_sockaddr_nl;
_Static_assert(sizeof(lc_sockaddr_nl) == 12, "lc_sockaddr_nl must be 12 bytes (struct sockaddr_nl)");

/* struct nlmsghdr: the header of every message. */
typedef struct {
    uint32_t length;            /* nlmsg_len: the message's, with this header */
    uint16_t type;              /* nlmsg_type: NLMSG_* or RTM_* */
    uint16_t flags;             /* nlmsg_flags: NLM_F_* */
    uint32_t sequence;          /* nlmsg_seq: a reply has its request's */
    uint32_t port_id;           /* nlmsg_pid: the requester's port id */
} lc_nlmsghdr;
_Static_assert(sizeof(lc_nlmsghdr) == 16, "lc_nlmsghdr must be 16 bytes (struct nlmsghdr)");

/* struct nlmsgerr: what an NLMSG_ERROR message holds. A refusal echoes the
 * whole request after it, unless the socket set NETLINK_CAP_ACK. */
typedef struct {
    int32_t     error;          /* 0 for an acknowledgement, or minus an errno */
    lc_nlmsghdr message;        /* msg: the header of the request it answers */
} lc_nlmsgerr;
_Static_assert(sizeof(lc_nlmsgerr) == 20, "lc_nlmsgerr must be 20 bytes (struct nlmsgerr)");

/* struct rtattr: the header of an attribute. Its value follows, then
 * padding to a multiple of 4 bytes. */
typedef struct {
    uint16_t length;            /* rta_len: with this header, without the padding */
    uint16_t type;              /* rta_type */
} lc_rtattr;
_Static_assert(sizeof(lc_rtattr) == 4, "lc_rtattr must be 4 bytes (struct rtattr)");

/* struct ifinfomsg: the header of an RTM_*LINK message. */
typedef struct {
    uint8_t  family;            /* ifi_family: 0, AF_UNSPEC */
    uint8_t  _pad;
    uint16_t type;              /* ifi_type: the hardware's, ARPHRD_* */
    int32_t  index;             /* ifi_index: the interface's, or 0 to name it by IFLA_IFNAME */
    uint32_t flags;             /* ifi_flags: IFF_* */
    uint32_t change;            /* ifi_change: the IFF_* of flags a request changes */
} lc_ifinfomsg;
_Static_assert(sizeof(lc_ifinfomsg) == 16, "lc_ifinfomsg must be 16 bytes (struct ifinfomsg)");

/* struct ifaddrmsg: the header of an RTM_*ADDR message. */
typedef struct {
    uint8_t  family;            /* ifa_family: LC_AF_INET or LC_AF_INET6 */
    uint8_t  prefix_length;     /* ifa_prefixlen: the bits of the network's prefix */
    uint8_t  flags;             /* ifa_flags */
    uint8_t  scope;             /* ifa_scope: RT_SCOPE_* */
    uint32_t index;             /* ifa_index: the interface's */
} lc_ifaddrmsg;
_Static_assert(sizeof(lc_ifaddrmsg) == 8, "lc_ifaddrmsg must be 8 bytes (struct ifaddrmsg)");

/* struct rtmsg: the header of an RTM_*ROUTE message. */
typedef struct {
    uint8_t  family;            /* rtm_family: LC_AF_INET or LC_AF_INET6 */
    uint8_t  dst_length;        /* rtm_dst_len: the bits of the destination's prefix, 0 for a default route */
    uint8_t  src_length;        /* rtm_src_len */
    uint8_t  tos;               /* rtm_tos */
    uint8_t  table;             /* rtm_table: RT_TABLE_* */
    uint8_t  protocol;          /* rtm_protocol: RTPROT_* */
    uint8_t  scope;             /* rtm_scope: RT_SCOPE_* */
    uint8_t  type;              /* rtm_type: RTN_* */
    uint32_t flags;             /* rtm_flags */
} lc_rtmsg;
_Static_assert(sizeof(lc_rtmsg) == 12, "lc_rtmsg must be 12 bytes (struct rtmsg)");

/* struct ifreq as SIOCGIFFLAGS and SIOCSIFFLAGS use it: the interface's
 * name, and its flags. The rest of the kernel's union is padding here, to
 * the 40 bytes the kernel copies. */
typedef struct {
    char    name[IFNAMSIZ];     /* ifr_name, with its NUL */
    int16_t flags;              /* ifr_flags: the low 16 bits of IFF_* */
    uint8_t _pad[22];
} lc_ifreq;
_Static_assert(sizeof(lc_ifreq) == 40, "lc_ifreq must be 40 bytes (struct ifreq)");

/* --- The builder --- */

/* A message being built in the caller's buffer. lc_netlink_begin sets
 * every field; read error and length, and change none. */
typedef struct {
    uint8_t *buffer;            /* the caller's buffer, which holds the message */
    size_t   size;              /* the bytes it has, up to 4 GiB less 1 */
    size_t   length;            /* the message's, a multiple of 4 */
    int32_t  error;             /* 0, or the first error, which every later call keeps */
    uint32_t depth;             /* the nested attributes open */
    uint32_t nests[LC_NETLINK_NEST_MAX];    /* where each starts */
} lc_netlink_builder;

/*
 * Begin a message in buffer, of size bytes: its header, with type, flags
 * and NLM_F_REQUEST, and sequence as its sequence number.
 *
 * Every call of the builder returns true when what it adds fits, and
 * otherwise false, writing nothing, and so does every later call on b
 * until lc_netlink_begin starts another message: b->error then holds the
 * first error, which lc_netlink_finish returns. A call writes no byte at
 * or past buffer + size, and the buffer holds a whole message after each
 * call that returns true, with its length in the header. The errors:
 * LC_ERR_NOBUFS when it does not fit, here when size is below the 16 bytes
 * of the header; LC_ERR_INVAL for a NULL buffer.
 */
bool lc_netlink_begin(lc_netlink_builder *b, void *buffer, size_t size, uint16_t type, uint16_t flags,
                      uint32_t sequence);

/* Add length bytes of data, then zeros to a multiple of 4: the header of
 * the message's kind after lc_netlink_begin, as an lc_ifinfomsg, or a veth
 * peer's in VETH_INFO_PEER. LC_ERR_INVAL for a NULL data with a length. */
bool lc_netlink_add_data(lc_netlink_builder *b, const void *data, size_t length);

/* Add an attribute of `type` whose value is the length bytes at value, then
 * zeros to a multiple of 4. LC_ERR_MSGSIZE for a length over 65531, which
 * the attribute's 16-bit length cannot hold with its header. */
bool lc_netlink_add_attr(lc_netlink_builder *b, uint16_t type, const void *value, size_t length);

/* Add an attribute of `type` whose value is the byte value. */
bool lc_netlink_add_attr_u8(lc_netlink_builder *b, uint16_t type, uint8_t value);

/* Add an attribute of `type` whose value is the uint16_t value. */
bool lc_netlink_add_attr_u16(lc_netlink_builder *b, uint16_t type, uint16_t value);

/* Add an attribute of `type` whose value is the uint32_t value. */
bool lc_netlink_add_attr_u32(lc_netlink_builder *b, uint16_t type, uint32_t value);

/* Add an attribute of `type` whose value is text with its NUL, as names
 * are given: IFLA_IFNAME, IFLA_INFO_KIND. For text without it, as `ip`
 * gives IFLA_IFALIAS, use lc_netlink_add_attr. */
bool lc_netlink_add_attr_string(lc_netlink_builder *b, uint16_t type, const char *text);

/* Open a nested attribute of `type`, whose value is what is added until
 * lc_netlink_nest_end. type is written as given: or NLA_F_NESTED into it
 * where the kernel wants that bit. LC_ERR_FULL when LC_NETLINK_NEST_MAX
 * are open. */
bool lc_netlink_nest_begin(lc_netlink_builder *b, uint16_t type);

/* Close the nested attribute opened last, whose length is then what was
 * added since. LC_ERR_INVAL when none is open; LC_ERR_MSGSIZE when it
 * holds more than its 16-bit length can, 65535 bytes with its header. */
bool lc_netlink_nest_end(lc_netlink_builder *b);

/*
 * Finish the message: value = its length in bytes, which its header holds.
 * error = b->error, the first call that failed, or LC_ERR_INVAL when a
 * nested attribute is still open or no lc_netlink_begin made a message.
 */
[[nodiscard]] lc_result lc_netlink_finish(lc_netlink_builder *b);

/* --- The reader --- */

/* What is left to read: the messages of a buffer, or the attributes of a
 * message or of a nested attribute. */
typedef struct {
    const uint8_t *next;
    size_t         left;
} lc_netlink_cursor;

/* A message, as the reader gives it: a copy of its header, and where its
 * payload is in the buffer, the header's length less the header. */
typedef struct {
    lc_nlmsghdr    header;
    const uint8_t *payload;
    size_t         payload_length;
} lc_netlink_message;

/* An attribute, as the reader gives it. */
typedef struct {
    uint16_t       type;        /* without NLA_F_NESTED and NLA_F_NET_BYTEORDER */
    uint16_t       flags;       /* which of those two its type had */
    const uint8_t *value;       /* in the buffer */
    size_t         length;      /* of the value: its length less the 4 of its header */
} lc_netlink_attr;

/* Make a cursor over the messages of the length bytes at buffer, as a
 * receive on a netlink socket gives them. */
[[gnu::const]]
lc_netlink_cursor lc_netlink_messages(const void *buffer, size_t length);

/*
 * Read the next message of cursor into *message: value = 1 when there was
 * one, and the cursor moves past it, or 0 at the end of the buffer.
 * LC_ERR_BADMSG, the cursor left where it was, when the bytes left are
 * fewer than a header, or the header's length is below the header's 16
 * bytes or runs past the bytes left. The padding after the last message
 * may be missing.
 */
[[nodiscard]] lc_result lc_netlink_next_message(lc_netlink_cursor *cursor, lc_netlink_message *message);

/*
 * Copy the header of the message's kind, which starts its payload, as an
 * lc_ifinfomsg, into header, and set *attributes to a cursor over the
 * attributes after it, which start at header_size rounded up to 4. header
 * or attributes may be NULL. LC_ERR_BADMSG when the payload is shorter
 * than header_size.
 */
[[nodiscard]] lc_result lc_netlink_read_header(const lc_netlink_message *message, void *header,
                                               size_t header_size, lc_netlink_cursor *attributes);

/*
 * Read the next attribute of cursor into *attr: value = 1 when there was
 * one, and the cursor moves past it, or 0 at the end. LC_ERR_BADMSG, the
 * cursor left where it was, when 1 to 3 bytes are left, or the attribute's
 * length is below its 4-byte header or runs past the bytes left: past the
 * end of the message, or of the nested attribute the cursor is over.
 */
[[nodiscard]] lc_result lc_netlink_next_attr(lc_netlink_cursor *cursor, lc_netlink_attr *attr);

/* Find the first attribute of `type`, without its NLA_F_* bits, that the
 * cursor has left, without moving it: value = 1 and *attr when there is
 * one, 0 when there is none. LC_ERR_BADMSG for a malformed attribute
 * before it, as lc_netlink_next_attr gives. */
[[nodiscard]] lc_result lc_netlink_find_attr(const lc_netlink_cursor *cursor, uint16_t type,
                                             lc_netlink_attr *attr);

/* Make a cursor over the attributes that a nested attribute holds as its
 * value, so none can run past the nest. */
[[gnu::pure]]
lc_netlink_cursor lc_netlink_nested(const lc_netlink_attr *attr);

/* The value of a 1-byte attribute, in .value. LC_ERR_BADMSG for a value of
 * another length. */
[[nodiscard]] lc_result lc_netlink_attr_u8(const lc_netlink_attr *attr);

/* The value of a 2-byte attribute, in .value. LC_ERR_BADMSG for a value of
 * another length. */
[[nodiscard]] lc_result lc_netlink_attr_u16(const lc_netlink_attr *attr);

/* The value of a 4-byte attribute, as IFLA_MTU or RTA_OIF, in .value.
 * LC_ERR_BADMSG for a value of another length. */
[[nodiscard]] lc_result lc_netlink_attr_u32(const lc_netlink_attr *attr);

/* Copy the text of an attribute, up to its first NUL or its end, into
 * text, of size bytes, with a NUL after it: value = its length. A name has
 * its NUL, and an alias may not. LC_ERR_NOBUFS when it does not fit with
 * its NUL, and text is then "" if size is not 0. */
[[nodiscard]] lc_result lc_netlink_attr_string(const lc_netlink_attr *attr, char *text, size_t size);

/* --- A request --- */

/* What lc_netlink_request calls with each message of the reply that
 * carries data, of type NLMSG_MIN_TYPE and up. It returns 0 to go on, or an
 * error, an LC_ERR_* or one of the caller's from 4096 up, to stop: the rest
 * of the reply is then read and passed over, and lc_netlink_request returns
 * that error. message and what it points to last until it returns. */
typedef int32_t (*lc_netlink_handler)(const lc_netlink_message *message, void *context);

/*
 * Send the message built in request to the kernel on the netlink socket
 * fd, and read the kernel's reply into reply, of reply_size bytes. value
 * is the number of the reply's messages that carried data, each of which
 * it passed to handler, which may be NULL; error is 0 when the kernel
 * acknowledged the request, or the errno with which it refused it, as
 * LC_ERR_EXIST, LC_ERR_NODEV or LC_ERR_PERM.
 *
 * It finishes the message first, with lc_netlink_finish, and returns that
 * error without sending anything, as it does with LC_ERR_INVAL for a
 * reply_size below 36 bytes, an acknowledgement's. It adds NLM_F_ACK to
 * the message's flags, so every reply ends in a message it can tell: an
 * NLMSG_ERROR, whose error is 0 for an acknowledgement and minus the errno
 * of a refusal, or for a dump, NLM_F_DUMP, an NLMSG_DONE after its last
 * part, whose error is the dump's. It reads until then, datagram after
 * datagram and message after message, so it reads a reply of several
 * parts, NLM_F_MULTI, whole.
 *
 * A message is the reply's when its datagram comes from the kernel, port
 * 0 and no multicast group, and its header has the request's sequence
 * number and the socket's port id, which getsockname gives after the send.
 * It passes over any other, as a notification of a group the socket
 * joined, or what is left of the reply to an earlier request that ended
 * in an error. So give each request on a socket a sequence number of its
 * own, as from a counter.
 *
 * A send or a receive that a signal interrupts, EINTR, is made again: the
 * kernel has queued the whole reply of a route netlink request, or the
 * next part of a dump, by the time the call before it returns, so neither
 * waits. It receives with MSG_TRUNC, so it sees a datagram longer than
 * reply_size whole: then it returns LC_ERR_MSGSIZE, never a reply cut
 * short, but for a refusal, whose errno it reads from the part that fits
 * before the request it echoes. After an LC_ERR_MSGSIZE, an LC_ERR_BADMSG
 * for a reply that is not well formed, or an error of the receive, it
 * reads and drops what the socket holds, without waiting, so the rest of
 * that reply is not taken for the next one's.
 *
 * A dump whose parts carry NLM_F_DUMP_INTR, as the kernel marks one that
 * changed while it was read, is read to its end and gives LC_ERR_INTR:
 * what handler saw may be inconsistent, so dump again.
 */
[[nodiscard]] lc_result lc_netlink_request(int32_t fd, lc_netlink_builder *request, void *reply,
                                           size_t reply_size, lc_netlink_handler handler, void *context);

#endif /* LIGHTC_NETLINK_H */
