/*
 * test_netlink — <lightc/netlink.h>: the builder over a caller's buffer,
 * the reader's checks of every length on crafted buffers, lc_netlink_request
 * against the kernel, and lc_ifreq's flag requests.
 *
 * The tests of the builder and the reader need no kernel, and those of
 * requests that need no privilege (a dump of the links, a request the
 * kernel refuses, a reply too big for its buffer, replies of other
 * requests and other senders) run in the machine's own network namespace,
 * so all of them run under qemu-user too. The tests that make and change
 * interfaces run in a sandbox of tests/sandbox.h, with its default maps,
 * whose body makes a network namespace of its own with
 * unshare(CLONE_NEWNET): the sandbox's user namespace owns it, so the body
 * has CAP_NET_ADMIN there, and nothing it makes is seen outside or
 * outlives it. Where sandboxes cannot be made, as under qemu-user, those
 * tests skip. In the faultinject build, a few more tests make the sends and
 * receives of lc_netlink_request fail as the kernel could.
 *
 * Both of lightc's targets are little-endian, which the expected bytes of
 * the builder's test are written for.
 */

#include "test.h"
#include "sandbox.h"
#include <lightc/memory.h>
#include <lightc/netlink.h>
#include <lightc/socket.h>
#include <lightc/syscall.h>
#include "../src/kernel.h"   /* MSG_DONTWAIT */
#ifdef LC_FAULTINJECT
#include <lightc/fault.h>
#endif

#define LE16(x) (uint8_t)((x) & 0xff), (uint8_t)(((x) >> 8) & 0xff)
#define LE32(x) LE16((x) & 0xffff), LE16(((uint32_t)(x) >> 16) & 0xffff)

static uint32_t reply[LC_NETLINK_REPLY_SIZE / 4];
static uint32_t request[1024];
static uint32_t sequence = 0;

/* --- The builder --- */

/* The message build_message makes, as the kernel lays it out: an
 * RTM_NEWLINK of a veth pair, as `ip link add lc0 mtu 1500 type veth peer
 * name lc1` sends, and one attribute of each of the builder's kinds. */
static const uint8_t expected_message[] = {
    LE32(124), LE16(RTM_NEWLINK), LE16(NLM_F_REQUEST | NLM_F_CREATE | NLM_F_EXCL), LE32(7), LE32(0),
    /* lc_ifinfomsg */
    0, 0, LE16(0), LE32(3), LE32(IFF_UP), LE32(IFF_UP),
    /* IFLA_IFNAME "lc0", with its NUL */
    LE16(8), LE16(IFLA_IFNAME), 'l', 'c', '0', 0,
    /* IFLA_LINKINFO, nested */
    LE16(48), LE16(IFLA_LINKINFO),
        LE16(9), LE16(IFLA_INFO_KIND), 'v', 'e', 't', 'h', 0, 0, 0, 0,
        LE16(32), LE16(IFLA_INFO_DATA),
            LE16(28), LE16(VETH_INFO_PEER),
                0, 0, LE16(0), LE32(0), LE32(0), LE32(0),
                LE16(8), LE16(IFLA_IFNAME), 'l', 'c', '1', 0,
    /* IFLA_MTU, a uint32_t */
    LE16(8), LE16(IFLA_MTU), LE32(1500),
    /* IFLA_CARRIER, a uint8_t, and its padding */
    LE16(5), LE16(IFLA_CARRIER), 1, 0, 0, 0,
    /* a uint16_t */
    LE16(6), LE16(0x1234), LE16(0xbeef), 0, 0,
    /* IFLA_IFALIAS, text without its NUL */
    LE16(6), LE16(IFLA_IFALIAS), 'a', 'b', 0, 0,
    /* an attribute with no value */
    LE16(4), LE16(99),
};

/* Builds the message of expected_message in buffer, of size bytes. Each
 * call's result is a bit of *results, the first call's bit 0. */
static uint32_t build_message(lc_netlink_builder *b, void *buffer, size_t size) {
    uint32_t results = 0, n = 0;
#define STEP(call) (results |= (uint32_t)(call) << n++)
    lc_ifinfomsg ifi = { .index = 3, .flags = IFF_UP, .change = IFF_UP };
    lc_ifinfomsg peer = { 0 };
    STEP(lc_netlink_begin(b, buffer, size, RTM_NEWLINK, NLM_F_CREATE | NLM_F_EXCL, 7));
    STEP(lc_netlink_add_data(b, &ifi, sizeof ifi));
    STEP(lc_netlink_add_attr_string(b, IFLA_IFNAME, "lc0"));
    STEP(lc_netlink_nest_begin(b, IFLA_LINKINFO));
    STEP(lc_netlink_add_attr_string(b, IFLA_INFO_KIND, "veth"));
    STEP(lc_netlink_nest_begin(b, IFLA_INFO_DATA));
    STEP(lc_netlink_nest_begin(b, VETH_INFO_PEER));
    STEP(lc_netlink_add_data(b, &peer, sizeof peer));
    STEP(lc_netlink_add_attr_string(b, IFLA_IFNAME, "lc1"));
    STEP(lc_netlink_nest_end(b));
    STEP(lc_netlink_nest_end(b));
    STEP(lc_netlink_nest_end(b));
    STEP(lc_netlink_add_attr_u32(b, IFLA_MTU, 1500));
    STEP(lc_netlink_add_attr_u8(b, IFLA_CARRIER, 1));
    STEP(lc_netlink_add_attr_u16(b, 0x1234, 0xbeef));
    STEP(lc_netlink_add_attr(b, IFLA_IFALIAS, "ab", 2));
    STEP(lc_netlink_add_attr(b, 99, NULL, 0));
#undef STEP
    return results;
}
#define BUILD_STEPS 17

/* The builder lays a message out as the kernel does: headers and
 * attributes at multiples of 4, zeros in the padding, each nest's length
 * that of all it holds, and the message's length in its header. */
static void test_builder_lays_out_a_message(void) {
    lc_netlink_builder b;
    static uint8_t buffer[256];
    lc_bytes_fill(buffer, 0xa5, sizeof buffer);
    TEST_ASSERT_EQ(build_message(&b, buffer, sizeof buffer), (1u << BUILD_STEPS) - 1);
    lc_result r = lc_netlink_finish(&b);
    TEST_REQUIRE_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)sizeof expected_message);
    TEST_ASSERT_EQ(b.length, sizeof expected_message);
    TEST_ASSERT(lc_bytes_compare(buffer, expected_message, sizeof expected_message) == 0);
    for (size_t i = sizeof expected_message; i < sizeof buffer; i++)
        TEST_ASSERT_EQ(buffer[i], 0xa5);
}

/* In a buffer of every size from 0 to the message's and past it: no byte
 * at or past the buffer's size is written, nor any byte past the message
 * built so far; once a call fails every later call fails too; and
 * lc_netlink_finish gives LC_ERR_NOBUFS for any buffer too small. */
static void test_builder_never_writes_past_its_buffer(void) {
    static uint8_t arena[256];
    size_t full = sizeof expected_message;
    for (size_t size = 0; size <= full + 8; size++) {
        lc_bytes_fill(arena, 0xa5, sizeof arena);
        lc_netlink_builder b;
        uint32_t results = build_message(&b, arena, size);
        bool all = results == (1u << BUILD_STEPS) - 1;
        /* the calls that returned true are a run from the first */
        TEST_ASSERT_EQ(results & (results + 1), 0u);
        TEST_ASSERT(b.length <= size);
        for (size_t i = b.length; i < sizeof arena; i++)
            if (arena[i] != 0xa5) {
                TEST_ASSERT_EQ(arena[i], 0xa5);
                break;
            }
        lc_result r = lc_netlink_finish(&b);
        if (size >= full) {
            TEST_ASSERT(all);
            TEST_ASSERT_OK(r);
            TEST_ASSERT(lc_bytes_compare(arena, expected_message, full) == 0);
        } else {
            TEST_ASSERT(!all);
            TEST_ASSERT_EQ(r.error, LC_ERR_NOBUFS);
            TEST_ASSERT_EQ(b.error, LC_ERR_NOBUFS);
        }
        /* lc_netlink_begin starts afresh after a failure */
        TEST_ASSERT(lc_netlink_begin(&b, arena, sizeof arena, RTM_GETLINK, 0, 1));
        TEST_ASSERT_EQ(lc_netlink_finish(&b).value, 16);
    }
}

/* The builder's other errors, each kept for lc_netlink_finish. */
static void test_builder_errors(void) {
    static uint8_t big[80 * 1024];
    uint8_t buffer[64];
    lc_netlink_builder b;

    /* a NULL buffer, and a builder no lc_netlink_begin set */
    TEST_ASSERT(!lc_netlink_begin(&b, NULL, 64, RTM_GETLINK, 0, 1));
    TEST_ASSERT_EQ(lc_netlink_finish(&b).error, LC_ERR_INVAL);
    lc_netlink_builder zero = { 0 };
    TEST_ASSERT(!lc_netlink_add_attr_u32(&zero, IFLA_MTU, 1));
    TEST_ASSERT_EQ(lc_netlink_finish(&zero).error, LC_ERR_INVAL);

    /* a buffer below a header's 16 bytes */
    TEST_ASSERT(!lc_netlink_begin(&b, buffer, 15, RTM_GETLINK, 0, 1));
    TEST_ASSERT_EQ(lc_netlink_finish(&b).error, LC_ERR_NOBUFS);

    /* a NULL value with a length */
    TEST_REQUIRE(lc_netlink_begin(&b, buffer, sizeof buffer, RTM_GETLINK, 0, 1));
    TEST_ASSERT(!lc_netlink_add_attr(&b, IFLA_IFNAME, NULL, 4));
    TEST_ASSERT(!lc_netlink_add_attr_u32(&b, IFLA_MTU, 1));   /* and after it, nothing */
    TEST_ASSERT_EQ(lc_netlink_finish(&b).error, LC_ERR_INVAL);
    TEST_REQUIRE(lc_netlink_begin(&b, buffer, sizeof buffer, RTM_GETLINK, 0, 1));
    TEST_ASSERT(!lc_netlink_add_data(&b, NULL, 4));
    TEST_ASSERT_EQ(lc_netlink_finish(&b).error, LC_ERR_INVAL);
    TEST_REQUIRE(lc_netlink_begin(&b, buffer, sizeof buffer, RTM_GETLINK, 0, 1));
    TEST_ASSERT(!lc_netlink_add_attr_string(&b, IFLA_IFNAME, NULL));
    TEST_ASSERT_EQ(lc_netlink_finish(&b).error, LC_ERR_INVAL);

    /* a nest closed that is not open, and one left open */
    TEST_REQUIRE(lc_netlink_begin(&b, buffer, sizeof buffer, RTM_GETLINK, 0, 1));
    TEST_ASSERT(!lc_netlink_nest_end(&b));
    TEST_ASSERT_EQ(lc_netlink_finish(&b).error, LC_ERR_INVAL);
    TEST_REQUIRE(lc_netlink_begin(&b, buffer, sizeof buffer, RTM_GETLINK, 0, 1));
    TEST_ASSERT(lc_netlink_nest_begin(&b, IFLA_LINKINFO));
    TEST_ASSERT_EQ(lc_netlink_finish(&b).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(b.error, 0);
    TEST_ASSERT(lc_netlink_nest_end(&b));
    TEST_ASSERT_EQ(lc_netlink_finish(&b).value, 20);

    /* LC_NETLINK_NEST_MAX nests open, and one more */
    TEST_REQUIRE(lc_netlink_begin(&b, buffer, sizeof buffer, RTM_GETLINK, 0, 1));
    for (uint32_t i = 0; i < LC_NETLINK_NEST_MAX; i++)
        TEST_ASSERT(lc_netlink_nest_begin(&b, (uint16_t)(i + 1)));
    TEST_ASSERT(!lc_netlink_nest_begin(&b, 99));
    TEST_ASSERT_EQ(lc_netlink_finish(&b).error, LC_ERR_FULL);

    /* a value longer than an attribute's 16-bit length holds */
    TEST_REQUIRE(lc_netlink_begin(&b, big, sizeof big, RTM_GETLINK, 0, 1));
    TEST_ASSERT(lc_netlink_add_attr(&b, 1, big + 1024, 65531));
    TEST_ASSERT(!lc_netlink_add_attr(&b, 1, big + 1024, 65532));
    TEST_ASSERT_EQ(lc_netlink_finish(&b).error, LC_ERR_MSGSIZE);

    /* a nest longer than its 16-bit length holds: 65532 bytes, a multiple
     * of 4 below 65536, is the most */
    TEST_REQUIRE(lc_netlink_begin(&b, big, sizeof big, RTM_GETLINK, 0, 1));
    TEST_ASSERT(lc_netlink_nest_begin(&b, IFLA_LINKINFO));
    TEST_ASSERT(lc_netlink_add_attr(&b, 1, big + 1024, 65524));
    TEST_ASSERT(lc_netlink_nest_end(&b));
    TEST_ASSERT_EQ(lc_netlink_finish(&b).value, 16 + 65532);
    TEST_REQUIRE(lc_netlink_begin(&b, big, sizeof big, RTM_GETLINK, 0, 1));
    TEST_ASSERT(lc_netlink_nest_begin(&b, IFLA_LINKINFO));
    TEST_ASSERT(lc_netlink_add_attr(&b, 1, big + 1024, 40000));
    TEST_ASSERT(lc_netlink_add_attr(&b, 1, big + 1024, 40000));
    TEST_ASSERT(!lc_netlink_nest_end(&b));
    TEST_ASSERT_EQ(lc_netlink_finish(&b).error, LC_ERR_MSGSIZE);
}

/* --- The reader --- */

/* Copies `length` bytes to the end of a page whose next page cannot be
 * read, and returns where they start: a read one byte past them kills
 * the test with SIGSEGV. */
static const uint8_t *guarded(const void *bytes, size_t length) {
    static uint8_t *pages = NULL;
    size_t page = lc_runtime_page_size();
    if (pages == NULL) {
        uint8_t *p = lc_kernel_map_memory(NULL, 2 * page, PROT_READ | PROT_WRITE,
                                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED || lc_kernel_protect_memory(p + page, page, PROT_NONE) != 0) return NULL;
        pages = p;
    }
    uint8_t *at = pages + page - length;
    lc_bytes_copy(at, bytes, length);
    return at;
}

/* Reads the bytes back that build_message wrote, as a message of a
 * receive: the header, the kind's header, every attribute and the nests'. */
static void test_reader_reads_back_a_message(void) {
    lc_netlink_cursor messages = lc_netlink_messages(guarded(expected_message, sizeof expected_message),
                                                     sizeof expected_message);
    lc_netlink_message m;
    TEST_REQUIRE_EQ(lc_netlink_next_message(&messages, &m).value, 1);
    TEST_ASSERT_EQ(m.header.length, (uint32_t)sizeof expected_message);
    TEST_ASSERT_EQ(m.header.type, (uint16_t)RTM_NEWLINK);
    TEST_ASSERT_EQ(m.header.flags, (uint16_t)(NLM_F_REQUEST | NLM_F_CREATE | NLM_F_EXCL));
    TEST_ASSERT_EQ(m.header.sequence, 7u);
    TEST_ASSERT_EQ(m.payload_length, sizeof expected_message - 16);

    lc_ifinfomsg ifi;
    lc_netlink_cursor attrs;
    TEST_REQUIRE_OK(lc_netlink_read_header(&m, &ifi, sizeof ifi, &attrs));
    TEST_ASSERT_EQ(ifi.index, 3);
    TEST_ASSERT_EQ(ifi.flags, (uint32_t)IFF_UP);

    lc_netlink_attr a;
    char text[IFNAMSIZ];
    TEST_REQUIRE_EQ(lc_netlink_next_attr(&attrs, &a).value, 1);
    TEST_ASSERT_EQ(a.type, (uint16_t)IFLA_IFNAME);
    TEST_ASSERT_EQ(lc_netlink_attr_string(&a, text, sizeof text).value, 3);
    TEST_ASSERT_STR_EQ(text, 3, "lc0", 3);

    TEST_REQUIRE_EQ(lc_netlink_next_attr(&attrs, &a).value, 1);
    TEST_ASSERT_EQ(a.type, (uint16_t)IFLA_LINKINFO);
    TEST_ASSERT_EQ(a.length, (size_t)44);
    lc_netlink_cursor info = lc_netlink_nested(&a), data, peer;
    lc_netlink_attr kind, d, p, name;
    TEST_REQUIRE_EQ(lc_netlink_find_attr(&info, IFLA_INFO_KIND, &kind).value, 1);
    TEST_ASSERT_EQ(lc_netlink_attr_string(&kind, text, sizeof text).value, 4);
    TEST_ASSERT_STR_EQ(text, 4, "veth", 4);
    TEST_REQUIRE_EQ(lc_netlink_find_attr(&info, IFLA_INFO_DATA, &d).value, 1);
    data = lc_netlink_nested(&d);
    TEST_REQUIRE_EQ(lc_netlink_next_attr(&data, &p).value, 1);
    TEST_ASSERT_EQ(p.type, (uint16_t)VETH_INFO_PEER);
    TEST_ASSERT_EQ(lc_netlink_next_attr(&data, &p).value, 0);     /* the nest's end */
    data = lc_netlink_nested(&d);
    TEST_REQUIRE_EQ(lc_netlink_find_attr(&data, VETH_INFO_PEER, &p).value, 1);
    lc_netlink_message peer_message = { .payload = p.value, .payload_length = p.length };
    TEST_REQUIRE_OK(lc_netlink_read_header(&peer_message, NULL, sizeof(lc_ifinfomsg), &peer));
    TEST_REQUIRE_EQ(lc_netlink_find_attr(&peer, IFLA_IFNAME, &name).value, 1);
    TEST_ASSERT_EQ(lc_netlink_attr_string(&name, text, sizeof text).value, 3);
    TEST_ASSERT_STR_EQ(text, 3, "lc1", 3);

    TEST_REQUIRE_EQ(lc_netlink_next_attr(&attrs, &a).value, 1);
    TEST_ASSERT_EQ(lc_netlink_attr_u32(&a).value, 1500);
    TEST_REQUIRE_EQ(lc_netlink_next_attr(&attrs, &a).value, 1);
    TEST_ASSERT_EQ(lc_netlink_attr_u8(&a).value, 1);
    TEST_REQUIRE_EQ(lc_netlink_next_attr(&attrs, &a).value, 1);
    TEST_ASSERT_EQ(a.type, (uint16_t)0x1234);
    TEST_ASSERT_EQ(lc_netlink_attr_u16(&a).value, 0xbeef);
    TEST_REQUIRE_EQ(lc_netlink_next_attr(&attrs, &a).value, 1);
    TEST_ASSERT_EQ(lc_netlink_attr_string(&a, text, sizeof text).value, 2);   /* no NUL */
    TEST_ASSERT_STR_EQ(text, 2, "ab", 2);
    TEST_REQUIRE_EQ(lc_netlink_next_attr(&attrs, &a).value, 1);
    TEST_ASSERT_EQ(a.type, (uint16_t)99);
    TEST_ASSERT_EQ(a.length, (size_t)0);
    TEST_ASSERT_EQ(lc_netlink_next_attr(&attrs, &a).value, 0);
    TEST_ASSERT_EQ(lc_netlink_next_message(&messages, &m).value, 0);

    /* find passes over the others, and does not move the cursor */
    lc_netlink_cursor again;
    TEST_REQUIRE_OK(lc_netlink_read_header(&m, NULL, sizeof ifi, &again));
    lc_netlink_cursor before = again;
    TEST_ASSERT_EQ(lc_netlink_find_attr(&again, IFLA_MTU, &a).value, 1);
    TEST_ASSERT_EQ(lc_netlink_find_attr(&again, IFLA_MASTER, &a).value, 0);
    TEST_ASSERT(again.next == before.next && again.left == before.left);
}

/* NLA_F_NESTED and NLA_F_NET_BYTEORDER are kept apart from the type, and
 * find matches the type without them. Two messages in one buffer, the
 * second without the padding after its last attribute. */
static void test_reader_type_bits_and_padding(void) {
    static const uint8_t bytes[] = {
        LE32(24), LE16(RTM_NEWADDR), LE16(NLM_F_MULTI), LE32(1), LE32(0),
        LE16(8), LE16(IFA_LOCAL | NLA_F_NET_BYTEORDER), 10, 0, 0, 1,
        LE32(21), LE16(NLMSG_DONE), LE16(NLM_F_MULTI), LE32(1), LE32(0),
        LE16(5), LE16(IFLA_LINKINFO | NLA_F_NESTED), 7,
    };
    lc_netlink_cursor messages = lc_netlink_messages(guarded(bytes, sizeof bytes), sizeof bytes);
    lc_netlink_message m;
    lc_netlink_cursor attrs;
    lc_netlink_attr a;
    TEST_REQUIRE_EQ(lc_netlink_next_message(&messages, &m).value, 1);
    TEST_REQUIRE_OK(lc_netlink_read_header(&m, NULL, 0, &attrs));
    TEST_REQUIRE_EQ(lc_netlink_find_attr(&attrs, IFA_LOCAL, &a).value, 1);
    TEST_ASSERT_EQ(a.type, (uint16_t)IFA_LOCAL);
    TEST_ASSERT_EQ(a.flags, (uint16_t)NLA_F_NET_BYTEORDER);
    TEST_ASSERT_EQ(lc_netlink_find_attr(&attrs, IFA_LOCAL | NLA_F_NESTED, &a).value, 1);
    TEST_REQUIRE_EQ(lc_netlink_next_message(&messages, &m).value, 1);
    TEST_ASSERT_EQ(m.header.type, (uint16_t)NLMSG_DONE);
    TEST_ASSERT_EQ(m.payload_length, (size_t)5);
    TEST_REQUIRE_OK(lc_netlink_read_header(&m, NULL, 0, &attrs));
    TEST_REQUIRE_EQ(lc_netlink_next_attr(&attrs, &a).value, 1);
    TEST_ASSERT_EQ(a.type, (uint16_t)IFLA_LINKINFO);
    TEST_ASSERT_EQ(a.flags, (uint16_t)NLA_F_NESTED);
    TEST_ASSERT_EQ(lc_netlink_attr_u8(&a).value, 7);
    TEST_ASSERT_EQ(lc_netlink_next_attr(&attrs, &a).value, 0);
    TEST_ASSERT_EQ(lc_netlink_next_message(&messages, &m).value, 0);
}

/* The first message of `bytes`, at the end of a guarded page, gives
 * LC_ERR_BADMSG, and the cursor stays where it was. */
static bool message_refused(const uint8_t *bytes, size_t length) {
    lc_netlink_cursor c = lc_netlink_messages(guarded(bytes, length), length);
    lc_netlink_cursor before = c;
    lc_netlink_message m;
    lc_result r = lc_netlink_next_message(&c, &m);
    return r.error == LC_ERR_BADMSG && c.next == before.next && c.left == before.left;
}

/* The first attribute of the payload of a message whose payload is
 * `bytes`, at the end of a guarded page, gives LC_ERR_BADMSG. */
static bool attr_refused(const uint8_t *bytes, size_t length) {
    lc_netlink_cursor c = { guarded(bytes, length), length };
    lc_netlink_cursor before = c;
    lc_netlink_attr a;
    lc_result r = lc_netlink_next_attr(&c, &a);
    return r.error == LC_ERR_BADMSG && c.next == before.next && c.left == before.left;
}

/* Messages whose lengths do not hold: each is refused with LC_ERR_BADMSG,
 * and nothing is read past the buffer, which ends where a page that cannot
 * be read starts. */
static void test_reader_refuses_bad_message_lengths(void) {
    static const uint8_t header[16] = { LE32(16), LE16(RTM_NEWLINK), LE16(0), LE32(1), LE32(0) };
    /* fewer bytes than a header */
    for (size_t n = 1; n < sizeof header; n++)
        TEST_ASSERT(message_refused(header, n));
    /* a length below the header's */
    static const uint32_t short_lengths[] = { 0, 1, 8, 15 };
    for (size_t i = 0; i < sizeof short_lengths / sizeof short_lengths[0]; i++) {
        uint8_t bytes[32] = { LE32(short_lengths[i]), LE16(RTM_NEWLINK), LE16(0), LE32(1), LE32(0) };
        TEST_ASSERT(message_refused(bytes, sizeof bytes));
    }
    /* a length past the end of the buffer */
    static const uint32_t long_lengths[] = { 17, 33, 0x10000, 0xffffffffu };
    for (size_t i = 0; i < sizeof long_lengths / sizeof long_lengths[0]; i++) {
        uint8_t bytes[16] = { LE32(long_lengths[i]), LE16(RTM_NEWLINK), LE16(0), LE32(1), LE32(0) };
        TEST_ASSERT(message_refused(bytes, sizeof bytes));
    }
    /* a good message, then a second cut short */
    static const uint8_t two[] = {
        LE32(20), LE16(RTM_NEWLINK), LE16(0), LE32(1), LE32(0), 1, 2, 3, 4,
        LE32(20), LE16(RTM_NEWLINK), LE16(0),
    };
    lc_netlink_cursor c = lc_netlink_messages(guarded(two, sizeof two), sizeof two);
    lc_netlink_message m;
    TEST_ASSERT_EQ(lc_netlink_next_message(&c, &m).value, 1);
    TEST_ASSERT_EQ(lc_netlink_next_message(&c, &m).error, LC_ERR_BADMSG);
    /* a good message, then 3 bytes */
    static const uint8_t tail[] = { LE32(16), LE16(RTM_NEWLINK), LE16(0), LE32(1), LE32(0), 0, 0, 0 };
    c = lc_netlink_messages(guarded(tail, sizeof tail), sizeof tail);
    TEST_ASSERT_EQ(lc_netlink_next_message(&c, &m).value, 1);
    TEST_ASSERT_EQ(lc_netlink_next_message(&c, &m).error, LC_ERR_BADMSG);
    /* a kind's header longer than the payload */
    static const uint8_t thin[] = { LE32(24), LE16(RTM_NEWLINK), LE16(0), LE32(1), LE32(0), 0, 0, 0, 0, 0, 0, 0, 0 };
    c = lc_netlink_messages(guarded(thin, sizeof thin), sizeof thin);
    TEST_REQUIRE_EQ(lc_netlink_next_message(&c, &m).value, 1);
    lc_netlink_cursor attrs;
    TEST_ASSERT_EQ(lc_netlink_read_header(&m, NULL, sizeof(lc_ifinfomsg), &attrs).error, LC_ERR_BADMSG);
    TEST_ASSERT_OK(lc_netlink_read_header(&m, NULL, sizeof(lc_ifaddrmsg), &attrs));
    TEST_ASSERT_EQ(attrs.left, (size_t)0);
    /* an empty buffer is the end, not an error */
    c = lc_netlink_messages(NULL, 16);
    TEST_ASSERT_EQ(lc_netlink_next_message(&c, &m).value, 0);
}

/* Attributes whose lengths do not hold, at the end of what is left: each
 * is refused with LC_ERR_BADMSG, and nothing is read past them. */
static void test_reader_refuses_bad_attr_lengths(void) {
    /* 1 to 3 bytes, fewer than a header */
    static const uint8_t ones[3] = { 4, 0, 1 };
    for (size_t n = 1; n <= 3; n++)
        TEST_ASSERT(attr_refused(ones, n));
    /* a length below the header's: 0 would never move on */
    for (uint16_t length = 0; length < 4; length++) {
        uint8_t bytes[8] = { LE16(length), LE16(IFLA_MTU), 0, 0, 0, 0 };
        TEST_ASSERT(attr_refused(bytes, sizeof bytes));
    }
    /* a length past the end */
    static const uint16_t long_lengths[] = { 9, 12, 0xffff };
    for (size_t i = 0; i < sizeof long_lengths / sizeof long_lengths[0]; i++) {
        uint8_t bytes[8] = { LE16(long_lengths[i]), LE16(IFLA_MTU), 1, 2, 3, 4 };
        TEST_ASSERT(attr_refused(bytes, sizeof bytes));
    }
    /* a good attribute, then 1 to 3 bytes */
    for (size_t extra = 1; extra <= 3; extra++) {
        uint8_t bytes[11] = { LE16(8), LE16(IFLA_MTU), 1, 2, 3, 4, 0, 0, 0 };
        lc_netlink_cursor c = { guarded(bytes, 8 + extra), 8 + extra };
        lc_netlink_attr a;
        TEST_ASSERT_EQ(lc_netlink_next_attr(&c, &a).value, 1);
        TEST_ASSERT_EQ(lc_netlink_next_attr(&c, &a).error, LC_ERR_BADMSG);
    }
    /* find meets the bad one before what it looks for */
    static const uint8_t bad_first[] = { LE16(8), LE16(IFLA_LINK), 1, 2, 3, 4, LE16(2), LE16(IFLA_MTU) };
    lc_netlink_cursor c = { guarded(bad_first, sizeof bad_first), sizeof bad_first };
    lc_netlink_attr a;
    TEST_ASSERT_EQ(lc_netlink_find_attr(&c, IFLA_MTU, &a).error, LC_ERR_BADMSG);
    TEST_ASSERT_EQ(lc_netlink_find_attr(&c, IFLA_LINK, &a).value, 1);
}

/* A nest whose attribute runs past the nest's own length is refused,
 * though the bytes after the nest, which the message still holds, would
 * make it whole: a nest bounds what it holds. And a nest that runs past
 * the message is refused as any attribute is. */
static void test_reader_nest_bounds_its_attrs(void) {
    static const uint8_t overflowing[] = {
        /* a nest of 12 bytes, whose attribute says 12 more */
        LE16(12), LE16(IFLA_LINKINFO | NLA_F_NESTED),
            LE16(12), LE16(IFLA_INFO_KIND), 'v', 'e', 't', 'h',
        /* what a reader that took the message's end for the nest's would take */
        0, 0, 0, 0,
    };
    lc_netlink_cursor c = { guarded(overflowing, sizeof overflowing), sizeof overflowing };
    lc_netlink_attr nest, inner;
    TEST_REQUIRE_EQ(lc_netlink_next_attr(&c, &nest).value, 1);
    TEST_ASSERT_EQ(nest.length, (size_t)8);
    lc_netlink_cursor in = lc_netlink_nested(&nest);
    TEST_ASSERT_EQ(lc_netlink_next_attr(&in, &inner).error, LC_ERR_BADMSG);
    TEST_ASSERT_EQ(lc_netlink_find_attr(&in, IFLA_INFO_KIND, &inner).error, LC_ERR_BADMSG);

    /* a nest that runs past the bytes left */
    static const uint8_t past[] = {
        LE16(16), LE16(IFLA_LINKINFO), LE16(8), LE16(IFLA_INFO_KIND), 'v', 'e', 't', 'h',
    };
    TEST_ASSERT(attr_refused(past, sizeof past));

    /* the nest ends the buffer, and its attribute says it has a byte more
     * than the nest holds: that byte would be the guarded page's first */
    static const uint8_t at_end[] = {
        LE16(12), LE16(IFLA_LINKINFO), LE16(9), LE16(IFLA_INFO_KIND), 'v', 'e', 't', 'h',
    };
    c = (lc_netlink_cursor){ guarded(at_end, sizeof at_end), sizeof at_end };
    TEST_REQUIRE_EQ(lc_netlink_next_attr(&c, &nest).value, 1);
    in = lc_netlink_nested(&nest);
    TEST_ASSERT_EQ(lc_netlink_next_attr(&in, &inner).error, LC_ERR_BADMSG);
}

/* The typed readers take only values of their size, and the text reader
 * a buffer with room for the NUL. */
static void test_reader_typed_values(void) {
    static const uint8_t bytes[] = { 1, 2, 3, 4, 5 };
    const uint8_t *v = guarded(bytes, sizeof bytes);
    for (size_t n = 0; n <= 5; n++) {
        lc_netlink_attr a = { .type = 1, .value = v + 5 - n, .length = n };
        TEST_ASSERT_EQ(lc_netlink_attr_u8(&a).error, n == 1 ? 0 : LC_ERR_BADMSG);
        TEST_ASSERT_EQ(lc_netlink_attr_u16(&a).error, n == 2 ? 0 : LC_ERR_BADMSG);
        TEST_ASSERT_EQ(lc_netlink_attr_u32(&a).error, n == 4 ? 0 : LC_ERR_BADMSG);
    }
    lc_netlink_attr four = { .type = 1, .value = v + 1, .length = 4 };
    TEST_ASSERT_EQ(lc_netlink_attr_u32(&four).value, 0x05040302);

    static const char name[] = { 'e', 't', 'h', '0' };    /* no NUL, at the page's end */
    lc_netlink_attr text = { .type = IFLA_IFNAME, .value = guarded(name, sizeof name), .length = 4 };
    char out[8];
    TEST_ASSERT_EQ(lc_netlink_attr_string(&text, out, 5).value, 4);
    TEST_ASSERT_STR_EQ(out, 4, "eth0", 4);
    TEST_ASSERT_EQ(out[4], '\0');
    out[0] = 'x';
    TEST_ASSERT_EQ(lc_netlink_attr_string(&text, out, 4).error, LC_ERR_NOBUFS);
    TEST_ASSERT_EQ(out[0], '\0');
    TEST_ASSERT_EQ(lc_netlink_attr_string(&text, out, 0).error, LC_ERR_NOBUFS);
    static const char with_tail[] = { 'l', 'o', 0, 'x' };   /* up to the first NUL */
    lc_netlink_attr lo = { .type = IFLA_IFNAME, .value = guarded(with_tail, 4), .length = 4 };
    TEST_ASSERT_EQ(lc_netlink_attr_string(&lo, out, 3).value, 2);
    TEST_ASSERT_STR_EQ(out, 2, "lo", 2);
}

/* --- Requests --- */

/* A route netlink socket, or -1. */
static int32_t route_socket(void) {
    lc_result r = lc_socket_open(LC_AF_NETLINK, LC_SOCK_RAW, NETLINK_ROUTE);
    return r.error == 0 ? (int32_t)r.value : -1;
}

/* What on_link finds of an interface. */
typedef struct {
    int32_t  index;
    uint32_t flags;
    int64_t  link;          /* IFLA_LINK, or -1 */
    char     name[IFNAMSIZ];
    uint32_t messages;
    bool     all_multi;     /* every message had NLM_F_MULTI */
    bool     lo_found;      /* a loopback interface named lo */
    uint32_t datagrams;     /* the messages at the start of reply: one per datagram */
    uint32_t sequence;      /* the sequence number of the last message */
} link_info;

static int32_t on_link(const lc_netlink_message *m, void *context) {
    link_info *l = context;
    if (m->header.type != RTM_NEWLINK) return LC_ERR_PROTO;
    lc_ifinfomsg ifi;
    lc_netlink_cursor attrs;
    lc_result r = lc_netlink_read_header(m, &ifi, sizeof ifi, &attrs);
    if (r.error != 0) return r.error;
    lc_netlink_attr a;
    r = lc_netlink_find_attr(&attrs, IFLA_IFNAME, &a);
    if (r.error != 0 || r.value == 0) return LC_ERR_BADMSG;
    r = lc_netlink_attr_string(&a, l->name, sizeof l->name);
    if (r.error != 0) return r.error;
    l->index = ifi.index;
    l->flags = ifi.flags;
    l->link = -1;
    r = lc_netlink_find_attr(&attrs, IFLA_LINK, &a);
    if (r.error != 0) return r.error;
    if (r.value == 1) l->link = lc_netlink_attr_u32(&a).value;
    if (l->messages++ == 0) l->all_multi = true;
    if (!(m->header.flags & NLM_F_MULTI)) l->all_multi = false;
    if ((ifi.flags & IFF_LOOPBACK) && lc_string_equal(l->name, lc_string_length(l->name), "lo", 2))
        l->lo_found = true;
    if (m->payload == (const uint8_t *)reply + sizeof(lc_nlmsghdr)) l->datagrams++;
    l->sequence = m->header.sequence;
    return 0;
}

/* RTM_GETLINK of the interface `name`, into *l. */
static lc_result link_get(int32_t fd, const char *name, link_info *l) {
    lc_netlink_builder b;
    lc_ifinfomsg ifi = { 0 };
    lc_bytes_fill(l, 0, sizeof *l);
    lc_netlink_begin(&b, request, sizeof request, RTM_GETLINK, 0, ++sequence);
    lc_netlink_add_data(&b, &ifi, sizeof ifi);
    lc_netlink_add_attr_string(&b, IFLA_IFNAME, name);
    return lc_netlink_request(fd, &b, reply, sizeof reply, on_link, l);
}

/* RTM_GETLINK of every interface, with a reply buffer of reply_size. */
static lc_result link_dump(int32_t fd, size_t reply_size, lc_netlink_handler handler, void *context) {
    lc_netlink_builder b;
    lc_ifinfomsg ifi = { 0 };
    lc_netlink_begin(&b, request, sizeof request, RTM_GETLINK, NLM_F_DUMP, ++sequence);
    lc_netlink_add_data(&b, &ifi, sizeof ifi);
    return lc_netlink_request(fd, &b, reply, reply_size, handler, context);
}

/* Whether fd holds nothing more to read. */
static bool nothing_queued(int32_t fd) {
    uint8_t byte;
    return lc_socket_receive_from_sockaddr(fd, &byte, 1, MSG_DONTWAIT, NULL, NULL).error == LC_ERR_AGAIN;
}

/* A dump of the links, which needs no privilege: lo is among them, every
 * message carries NLM_F_MULTI, and the reply is read to its end. */
static void test_request_dumps_links(void) {
    int32_t fd = route_socket();
    TEST_REQUIRE(fd >= 0);
    link_info l = { 0 };
    lc_result r;
    /* LC_ERR_INTR: a link of the machine's changed during the dump, which
     * is then to be made again */
    for (int tries = 0; tries < 3; tries++) {
        lc_bytes_fill(&l, 0, sizeof l);
        r = link_dump(fd, sizeof reply, on_link, &l);
        if (r.error != LC_ERR_INTR) break;
    }
    TEST_REQUIRE_OK(r);
    TEST_ASSERT(r.value >= 1);
    TEST_ASSERT_EQ(r.value, (int64_t)l.messages);
    TEST_ASSERT(l.lo_found);
    TEST_ASSERT(l.all_multi);
    TEST_ASSERT_EQ(l.sequence, sequence);
    TEST_ASSERT(nothing_queued(fd));
    /* lc_netlink_request added NLM_F_ACK to the message */
    lc_nlmsghdr sent;
    lc_bytes_copy(&sent, request, sizeof sent);
    TEST_ASSERT_EQ(sent.flags, (uint16_t)(NLM_F_REQUEST | NLM_F_ACK | NLM_F_DUMP));

    /* one interface, by name: one message, then the acknowledgement */
    link_info lo;
    r = link_get(fd, "lo", &lo);
    TEST_ASSERT_EQ(r.value, 1);
    TEST_ASSERT_EQ(r.error, 0);
    TEST_ASSERT(lo.lo_found);
    TEST_ASSERT(lo.index > 0);
    TEST_ASSERT(nothing_queued(fd));
    lc_socket_close(fd);
}

/* Requests the kernel refuses give the errno of its nlmsgerr: no such
 * interface, by name or index, for anyone, and a change of one without
 * CAP_NET_ADMIN, which the caller has only as root. */
static void test_request_returns_the_kernel_errno(void) {
    int32_t fd = route_socket();
    TEST_REQUIRE(fd >= 0);
    link_info l;
    TEST_ASSERT_EQ(link_get(fd, "lc-no-such-if", &l).error, LC_ERR_NODEV);
    TEST_ASSERT_EQ(l.messages, 0u);

    lc_netlink_builder b;
    lc_ifinfomsg ifi = { .index = 0x7ffffff0 };
    lc_netlink_begin(&b, request, sizeof request, RTM_GETLINK, 0, ++sequence);
    lc_netlink_add_data(&b, &ifi, sizeof ifi);
    TEST_ASSERT_EQ(lc_netlink_request(fd, &b, reply, sizeof reply, NULL, NULL).error, LC_ERR_NODEV);

    uint32_t uid = 1, gid = 1;
    TEST_REQUIRE(sandbox_caller_ids(&uid, &gid));
    lc_ifinfomsg none = { 0 };
    lc_netlink_begin(&b, request, sizeof request, RTM_DELLINK, 0, ++sequence);
    lc_netlink_add_data(&b, &none, sizeof none);
    lc_netlink_add_attr_string(&b, IFLA_IFNAME, "lc-no-such-if");
    TEST_ASSERT_EQ(lc_netlink_request(fd, &b, reply, sizeof reply, NULL, NULL).error,
                   uid == 0 ? LC_ERR_NODEV : LC_ERR_PERM);
    TEST_ASSERT(nothing_queued(fd));
    lc_socket_close(fd);
}

/* A reply longer than the buffer gives LC_ERR_MSGSIZE, and what was left
 * of it is dropped, so the socket's next request reads its own reply. A
 * refusal longer than the buffer, which echoes the request after its
 * errno, still gives the errno. */
static void test_request_reply_too_big(void) {
    int32_t fd = route_socket();
    TEST_REQUIRE(fd >= 0);
    lc_netlink_builder b;
    lc_ifinfomsg ifi = { 0 };
    lc_netlink_begin(&b, request, sizeof request, RTM_GETLINK, 0, ++sequence);
    lc_netlink_add_data(&b, &ifi, sizeof ifi);
    lc_netlink_add_attr_string(&b, IFLA_IFNAME, "lo");
    link_info lo;
    TEST_ASSERT_EQ(lc_netlink_request(fd, &b, reply, 64, on_link, &lo).error, LC_ERR_MSGSIZE);
    TEST_ASSERT(nothing_queued(fd));
    lc_result r = link_get(fd, "lo", &lo);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 1);

    /* a dump in a buffer that holds none of its parts */
    TEST_ASSERT_EQ(link_dump(fd, 64, NULL, NULL).error, LC_ERR_MSGSIZE);
    TEST_ASSERT(nothing_queued(fd));

    /* the refusal of 64 bytes in 36, after the reply to an earlier request
     * that is cut short too, and passed over by its sequence number */
    lc_netlink_begin(&b, request, sizeof request, RTM_GETLINK, 0, 1000);
    lc_netlink_add_data(&b, &ifi, sizeof ifi);
    lc_netlink_add_attr_string(&b, IFLA_IFNAME, "lo");
    TEST_REQUIRE_OK(lc_netlink_finish(&b));
    lc_sockaddr_nl kernel = { .family = LC_AF_NETLINK };
    TEST_REQUIRE_OK(lc_socket_send_to_sockaddr(fd, request, b.length, 0, &kernel, sizeof kernel));
    lc_netlink_begin(&b, request, sizeof request, RTM_GETLINK, 0, ++sequence);
    lc_netlink_add_data(&b, &ifi, sizeof ifi);
    lc_netlink_add_attr_string(&b, IFLA_IFNAME, "lc-none");
    TEST_ASSERT_EQ(lc_netlink_request(fd, &b, reply, 36, NULL, NULL).error, LC_ERR_NODEV);
    TEST_ASSERT(nothing_queued(fd));
    lc_socket_close(fd);
}

/* A message left from an earlier request, whose sequence number is not
 * the request's, is passed over. */
static void test_request_passes_over_earlier_replies(void) {
    int32_t fd = route_socket();
    TEST_REQUIRE(fd >= 0);
    lc_netlink_builder b;
    lc_ifinfomsg ifi = { 0 };
    lc_netlink_begin(&b, request, sizeof request, RTM_GETLINK, 0, 1000);
    lc_netlink_add_data(&b, &ifi, sizeof ifi);
    lc_netlink_add_attr_string(&b, IFLA_IFNAME, "lo");
    TEST_REQUIRE_OK(lc_netlink_finish(&b));
    lc_sockaddr_nl kernel = { .family = LC_AF_NETLINK };
    TEST_REQUIRE_OK(lc_socket_send_to_sockaddr(fd, request, b.length, 0, &kernel, sizeof kernel));

    link_info lo;
    lc_result r = link_get(fd, "lo", &lo);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 1);
    TEST_ASSERT_EQ(lo.messages, 1u);
    TEST_ASSERT_EQ(lo.sequence, sequence);
    TEST_ASSERT(nothing_queued(fd));
    lc_socket_close(fd);
}

/* A message that another socket sent to fd's port, with the next
 * request's sequence number and fd's port id, comes from no kernel, so the
 * request passes it over. Sending to a port needs CAP_NET_ADMIN, which the
 * sandbox has in its network namespace. */
static void forged_reply_passed_over(int32_t fd) {
    int32_t other = route_socket();
    TEST_REQUIRE(other >= 0);
    lc_sockaddr_nl self = { 0 };
    uint32_t self_size = sizeof self;
    TEST_REQUIRE_EQ(lc_kernel_getsockname(fd, &self, &self_size), 0);
    TEST_REQUIRE(self.port_id != 0);
    uint32_t next = sequence + 1;
    uint8_t forged[] = {
        LE32(36), LE16(NLMSG_ERROR), LE16(0), LE32(next), LE32(self.port_id),
        LE32((uint32_t)-LC_ERR_PERM), LE32(32), LE16(RTM_GETLINK), LE16(NLM_F_REQUEST), LE32(next), LE32(0),
    };
    lc_sockaddr_nl to_fd = { .family = LC_AF_NETLINK, .port_id = self.port_id };
    TEST_REQUIRE_OK(lc_socket_send_to_sockaddr(other, forged, sizeof forged, 0, &to_fd, sizeof to_fd));
    link_info lo;
    lc_result r = link_get(fd, "lo", &lo);
    TEST_ASSERT_EQ(sequence, next);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(lo.messages, 1u);
    TEST_ASSERT(nothing_queued(fd));
    lc_socket_close(other);
}

/* A handler's error stops the handler, and the request returns it once it
 * has read the rest of the reply, so nothing of it is left. */
static int32_t stop_at_first(const lc_netlink_message *m, void *context) {
    (void)m;
    (*(uint32_t *)context)++;
    return LC_ERR_CANCELED;
}

static void test_request_handler_error(void) {
    int32_t fd = route_socket();
    TEST_REQUIRE(fd >= 0);
    uint32_t calls = 0;
    TEST_ASSERT_EQ(link_dump(fd, sizeof reply, stop_at_first, &calls).error, LC_ERR_CANCELED);
    TEST_ASSERT_EQ(calls, 1u);
    TEST_ASSERT(nothing_queued(fd));
    link_info lo;
    TEST_ASSERT_EQ(link_get(fd, "lo", &lo).value, 1);
    lc_socket_close(fd);
}

/* What lc_netlink_request refuses before it sends: a builder's error, a
 * nest left open, and a reply buffer below 36 bytes. fd -1 would give
 * LC_ERR_BADF had it sent. */
static void test_request_refuses_before_sending(void) {
    lc_netlink_builder b;
    uint8_t small[20];
    lc_netlink_begin(&b, small, sizeof small, RTM_GETLINK, 0, 1);
    TEST_ASSERT(!lc_netlink_add_attr_string(&b, IFLA_IFNAME, "lo"));
    TEST_ASSERT_EQ(lc_netlink_request(-1, &b, reply, sizeof reply, NULL, NULL).error, LC_ERR_NOBUFS);
    lc_netlink_begin(&b, request, sizeof request, RTM_GETLINK, 0, 1);
    lc_netlink_nest_begin(&b, IFLA_LINKINFO);
    TEST_ASSERT_EQ(lc_netlink_request(-1, &b, reply, sizeof reply, NULL, NULL).error, LC_ERR_INVAL);
    lc_netlink_nest_end(&b);
    TEST_ASSERT_EQ(lc_netlink_request(-1, &b, reply, 35, NULL, NULL).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_netlink_request(-1, &b, NULL, sizeof reply, NULL, NULL).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_netlink_request(-1, &b, reply, 36, NULL, NULL).error, LC_ERR_BADF);
}

/* lc_ifreq with SIOCGIFFLAGS on an AF_INET datagram socket: lo is a
 * loopback interface, and a name that no interface has gives ENODEV. */
static void test_ifreq_reads_flags(void) {
    lc_result s = lc_socket_open(LC_AF_INET, LC_SOCK_DGRAM, 0);
    TEST_REQUIRE_OK(s);
    int32_t fd = (int32_t)s.value;
    lc_ifreq ifr = { .name = "lo" };
    TEST_REQUIRE_EQ(lc_kernel_device_control(fd, SIOCGIFFLAGS, &ifr), 0);
    TEST_ASSERT((ifr.flags & IFF_LOOPBACK) != 0);
    lc_ifreq none = { .name = "lc-no-such-if" };
    TEST_ASSERT_EQ(lc_kernel_device_control(fd, SIOCGIFFLAGS, &none), -LC_ERR_NODEV);
    lc_socket_close(fd);
}

/* --- In a network namespace of the sandbox's --- */

/* RTM_NEWLINK of a veth pair, name and peer; with peer_pid > 0, the peer
 * goes to that process's network namespace, as lightbox's does to the
 * container's. */
static lc_result veth_add(int32_t fd, const char *name, const char *peer, int32_t peer_pid) {
    lc_netlink_builder b;
    lc_ifinfomsg ifi = { 0 };
    lc_netlink_begin(&b, request, sizeof request, RTM_NEWLINK, NLM_F_CREATE | NLM_F_EXCL, ++sequence);
    lc_netlink_add_data(&b, &ifi, sizeof ifi);
    lc_netlink_add_attr_string(&b, IFLA_IFNAME, name);
    lc_netlink_nest_begin(&b, IFLA_LINKINFO);
    lc_netlink_add_attr_string(&b, IFLA_INFO_KIND, "veth");
    lc_netlink_nest_begin(&b, IFLA_INFO_DATA);
    lc_netlink_nest_begin(&b, VETH_INFO_PEER);
    lc_netlink_add_data(&b, &ifi, sizeof ifi);
    lc_netlink_add_attr_string(&b, IFLA_IFNAME, peer);
    if (peer_pid > 0) lc_netlink_add_attr_u32(&b, IFLA_NET_NS_PID, (uint32_t)peer_pid);
    lc_netlink_nest_end(&b);
    lc_netlink_nest_end(&b);
    lc_netlink_nest_end(&b);
    return lc_netlink_request(fd, &b, reply, sizeof reply, NULL, NULL);
}

/* RTM_NEWLINK that sets the interface `name` up, with a reply buffer of
 * reply_size bytes. */
static lc_result link_up(int32_t fd, const char *name, size_t reply_size) {
    lc_netlink_builder b;
    lc_ifinfomsg ifi = { .flags = IFF_UP, .change = IFF_UP };
    lc_netlink_begin(&b, request, sizeof request, RTM_NEWLINK, 0, ++sequence);
    lc_netlink_add_data(&b, &ifi, sizeof ifi);
    lc_netlink_add_attr_string(&b, IFLA_IFNAME, name);
    return lc_netlink_request(fd, &b, reply, reply_size, NULL, NULL);
}

/* RTM_DELLINK of the interface `name`. */
static lc_result link_delete(int32_t fd, const char *name) {
    lc_netlink_builder b;
    lc_ifinfomsg ifi = { 0 };
    lc_netlink_begin(&b, request, sizeof request, RTM_DELLINK, 0, ++sequence);
    lc_netlink_add_data(&b, &ifi, sizeof ifi);
    lc_netlink_add_attr_string(&b, IFLA_IFNAME, name);
    return lc_netlink_request(fd, &b, reply, sizeof reply, NULL, NULL);
}

/* RTM_NEWADDR of the IPv4 address `address`/prefix on interface index. */
static lc_result address_add(int32_t fd, int32_t index, const uint8_t address[4], uint8_t prefix) {
    lc_netlink_builder b;
    lc_ifaddrmsg ifa = {
        .family = LC_AF_INET, .prefix_length = prefix, .scope = RT_SCOPE_UNIVERSE, .index = (uint32_t)index,
    };
    lc_netlink_begin(&b, request, sizeof request, RTM_NEWADDR, NLM_F_CREATE | NLM_F_EXCL, ++sequence);
    lc_netlink_add_data(&b, &ifa, sizeof ifa);
    lc_netlink_add_attr(&b, IFA_LOCAL, address, 4);
    lc_netlink_add_attr(&b, IFA_ADDRESS, address, 4);
    return lc_netlink_request(fd, &b, reply, sizeof reply, NULL, NULL);
}

/* RTM_NEWROUTE of the default route through gateway on interface index,
 * as `ip route add default via gateway dev index` makes it. */
static lc_result default_route_add(int32_t fd, const uint8_t gateway[4], int32_t index) {
    lc_netlink_builder b;
    lc_rtmsg rt = {
        .family = LC_AF_INET, .table = RT_TABLE_MAIN, .protocol = RTPROT_BOOT,
        .scope = RT_SCOPE_UNIVERSE, .type = RTN_UNICAST,
    };
    lc_netlink_begin(&b, request, sizeof request, RTM_NEWROUTE, NLM_F_CREATE | NLM_F_EXCL, ++sequence);
    lc_netlink_add_data(&b, &rt, sizeof rt);
    lc_netlink_add_attr(&b, RTA_GATEWAY, gateway, 4);
    lc_netlink_add_attr_u32(&b, RTA_OIF, (uint32_t)index);
    return lc_netlink_request(fd, &b, reply, sizeof reply, NULL, NULL);
}

/* What on_address finds: the address of interface `index`. */
typedef struct {
    uint32_t index;
    bool     found;
    uint8_t  prefix;
    uint8_t  local[4];
    char     label[IFNAMSIZ];
} address_info;

static int32_t on_address(const lc_netlink_message *m, void *context) {
    address_info *a = context;
    lc_ifaddrmsg ifa;
    lc_netlink_cursor attrs;
    lc_result r = lc_netlink_read_header(m, &ifa, sizeof ifa, &attrs);
    if (r.error != 0) return r.error;
    if (m->header.type != RTM_NEWADDR || ifa.family != LC_AF_INET || ifa.index != a->index) return 0;
    lc_netlink_attr local, label;
    if (lc_netlink_find_attr(&attrs, IFA_LOCAL, &local).value != 1 || local.length != 4) return LC_ERR_BADMSG;
    if (lc_netlink_find_attr(&attrs, IFA_LABEL, &label).value != 1) return LC_ERR_BADMSG;
    if (lc_netlink_attr_string(&label, a->label, sizeof a->label).error != 0) return LC_ERR_BADMSG;
    lc_bytes_copy(a->local, local.value, 4);
    a->prefix = ifa.prefix_length;
    a->found = true;
    return 0;
}

/* RTM_GETADDR of every IPv4 address, for the one of interface index. */
static lc_result address_find(int32_t fd, int32_t index, address_info *a) {
    lc_netlink_builder b;
    lc_ifaddrmsg ifa = { .family = LC_AF_INET };
    lc_bytes_fill(a, 0, sizeof *a);
    a->index = (uint32_t)index;
    lc_netlink_begin(&b, request, sizeof request, RTM_GETADDR, NLM_F_DUMP, ++sequence);
    lc_netlink_add_data(&b, &ifa, sizeof ifa);
    return lc_netlink_request(fd, &b, reply, sizeof reply, on_address, a);
}

/* What on_route finds: the interface and gateway of the main table's
 * default route, as lightbox's rtnl_default_route_index reads it. */
typedef struct {
    int32_t index;
    uint8_t gateway[4];
} route_info;

static int32_t on_route(const lc_netlink_message *m, void *context) {
    route_info *route = context;
    lc_rtmsg rt;
    lc_netlink_cursor attrs;
    lc_result r = lc_netlink_read_header(m, &rt, sizeof rt, &attrs);
    if (r.error != 0) return r.error;
    if (m->header.type != RTM_NEWROUTE || rt.family != LC_AF_INET || rt.dst_length != 0 ||
        rt.type != RTN_UNICAST)
        return 0;
    lc_netlink_attr a;
    uint32_t table = rt.table;
    if (lc_netlink_find_attr(&attrs, RTA_TABLE, &a).value == 1) table = (uint32_t)lc_netlink_attr_u32(&a).value;
    if (table != RT_TABLE_MAIN) return 0;
    if (lc_netlink_find_attr(&attrs, RTA_OIF, &a).value != 1) return LC_ERR_BADMSG;
    route->index = (int32_t)lc_netlink_attr_u32(&a).value;
    if (lc_netlink_find_attr(&attrs, RTA_GATEWAY, &a).value != 1 || a.length != 4) return LC_ERR_BADMSG;
    lc_bytes_copy(route->gateway, a.value, 4);
    return 0;
}

static lc_result default_route_find(int32_t fd, route_info *route) {
    lc_netlink_builder b;
    lc_rtmsg rt = { .family = LC_AF_INET };
    lc_bytes_fill(route, 0, sizeof *route);
    lc_netlink_begin(&b, request, sizeof request, RTM_GETROUTE, NLM_F_DUMP, ++sequence);
    lc_netlink_add_data(&b, &rt, sizeof rt);
    return lc_netlink_request(fd, &b, reply, sizeof reply, on_route, route);
}

/* Gives an interface its address and its default route through gateway,
 * once it is up, as lightbox's container_interface_up does, and checks
 * each by reading it back. */
static void configure_interface(int32_t fd, const char *name, const uint8_t address[4], const uint8_t gateway[4]) {
    link_info l;
    TEST_REQUIRE_OK(link_get(fd, name, &l));
    TEST_ASSERT_EQ(l.flags & IFF_UP, 0u);
    TEST_ASSERT_OK(link_up(fd, name, 36));          /* an acknowledgement takes 36 bytes */
    TEST_REQUIRE_OK(link_get(fd, name, &l));
    TEST_ASSERT((l.flags & IFF_UP) != 0);

    TEST_ASSERT_OK(address_add(fd, l.index, address, 24));
    address_info a;
    TEST_REQUIRE_OK(address_find(fd, l.index, &a));
    TEST_ASSERT(a.found);
    TEST_ASSERT(lc_bytes_compare(a.local, address, 4) == 0);
    TEST_ASSERT_EQ(a.prefix, 24);
    TEST_ASSERT_STR_EQ(a.label, lc_string_length(a.label), name, lc_string_length(name));

    TEST_ASSERT_OK(default_route_add(fd, gateway, l.index));
    route_info route;
    TEST_REQUIRE_OK(default_route_find(fd, &route));
    TEST_ASSERT_EQ(route.index, l.index);
    TEST_ASSERT(lc_bytes_compare(route.gateway, gateway, 4) == 0);
}

/* Unshares a network namespace and opens a route netlink socket in it, or
 * fails the body. */
static int32_t own_network(void) {
    lc_sysret r = lc_kernel_unshare(CLONE_NEWNET);
    if (r != 0) {
        TEST_ASSERT_EQ(r, 0);
        return -1;
    }
    return route_socket();
}

/* The item's own check: a veth pair made, one end set up, an address
 * added and read back; and lo brought up through lc_ifreq. */
static void veth_body(void *arg) {
    (void)arg;
    int32_t fd = own_network();
    TEST_REQUIRE(fd >= 0);

    /* lo, down in a new namespace, comes up through SIOCSIFFLAGS */
    lc_result s = lc_socket_open(LC_AF_INET, LC_SOCK_DGRAM, 0);
    TEST_REQUIRE_OK(s);
    lc_ifreq ifr = { .name = "lo" };
    TEST_REQUIRE_EQ(lc_kernel_device_control((int32_t)s.value, SIOCGIFFLAGS, &ifr), 0);
    TEST_ASSERT_EQ(ifr.flags & IFF_UP, 0);
    ifr.flags |= IFF_UP;
    TEST_ASSERT_EQ(lc_kernel_device_control((int32_t)s.value, SIOCSIFFLAGS, &ifr), 0);
    lc_socket_close((int32_t)s.value);
    link_info lo;
    TEST_REQUIRE_OK(link_get(fd, "lo", &lo));
    TEST_ASSERT((lo.flags & IFF_UP) != 0);

    TEST_REQUIRE_OK(veth_add(fd, "lc0", "lc1", 0));
    link_info l0, l1;
    TEST_REQUIRE_OK(link_get(fd, "lc0", &l0));
    TEST_REQUIRE_OK(link_get(fd, "lc1", &l1));
    TEST_ASSERT(l0.index > 0 && l1.index > 0 && l0.index != l1.index);
    TEST_ASSERT_EQ(l0.link, (int64_t)l1.index);      /* each end names the other */
    TEST_ASSERT_EQ(l1.link, (int64_t)l0.index);

    static const uint8_t address[4] = { 10, 11, 12, 1 }, gateway[4] = { 10, 11, 12, 254 };
    configure_interface(fd, "lc0", address, gateway);
    TEST_REQUIRE_OK(link_get(fd, "lc1", &l1));
    TEST_ASSERT_EQ(l1.flags & IFF_UP, 0u);           /* only the one end */

    /* the kernel's refusals there */
    TEST_ASSERT_EQ(veth_add(fd, "lc0", "lc2", 0).error, LC_ERR_EXIST);
    TEST_ASSERT_EQ(address_add(fd, l0.index, address, 24).error, LC_ERR_EXIST);
    TEST_ASSERT_EQ(address_add(fd, 0x7ffffff0, address, 24).error, LC_ERR_NODEV);
    TEST_ASSERT_EQ(link_delete(fd, "lc-none").error, LC_ERR_NODEV);

    forged_reply_passed_over(fd);

    /* deleting one end deletes the pair */
    TEST_ASSERT_OK(link_delete(fd, "lc1"));
    TEST_ASSERT_EQ(link_get(fd, "lc0", &l0).error, LC_ERR_NODEV);
    lc_socket_close(fd);
}

static void test_veth_pair_up_with_an_address(void) {
    SANDBOX_RUN(veth_body, NULL, SANDBOX_DENY_SETGROUPS);
}

/* lightbox's way: the host's end in this namespace, the peer moved into a
 * child's by IFLA_NET_NS_PID, and the child, in its own namespace, sets
 * its end up and gives it an address and a default route. Each side
 * waits for what the other has done, through two pipes. */
static int32_t read_byte(int32_t fd) {
    char c = 0;
    return lc_kernel_read_retry(fd, &c, 1) == 1 ? c : -1;
}

static void write_byte(int32_t fd, char c) {
    (void)lc_kernel_write_all(fd, &c, 1);
}

static void container_side(int32_t from_parent, int32_t to_parent) {
    if (lc_kernel_unshare(CLONE_NEWNET) != 0) lc_kernel_exit(2);
    write_byte(to_parent, 'r');                         /* its namespace is there */
    if (read_byte(from_parent) != 'g') lc_kernel_exit(3);
    int32_t fd = route_socket();
    TEST_ASSERT(fd >= 0);
    static const uint8_t address[4] = { 10, 20, 0, 2 }, gateway[4] = { 10, 20, 0, 1 };
    if (fd >= 0) configure_interface(fd, "lcc0", address, gateway);
    write_byte(to_parent, 'd');
    if (read_byte(from_parent) != 'e') lc_kernel_exit(4);
    link_info l;
    TEST_ASSERT_EQ(link_get(fd, "lcc0", &l).error, LC_ERR_NODEV);   /* it went with its peer */
    lc_kernel_exit(_test_current_failed > 0 ? 1 : 0);
}

static void namespace_body(void *arg) {
    (void)arg;
    int32_t down[2], up[2];
    TEST_REQUIRE_EQ(lc_kernel_create_pipe(down, O_CLOEXEC), 0);
    TEST_REQUIRE_EQ(lc_kernel_create_pipe(up, O_CLOEXEC), 0);
    lc_sysret child = lc_kernel_fork();
    TEST_REQUIRE(child >= 0);
    if (child == 0) {
        lc_kernel_close_file(down[1]);
        lc_kernel_close_file(up[0]);
        container_side(down[0], up[1]);
    }
    lc_kernel_close_file(down[0]);
    lc_kernel_close_file(up[1]);

    int32_t fd = own_network();
    bool made = false;
    if (fd >= 0 && read_byte(up[0]) == 'r') {
        TEST_ASSERT_OK(veth_add(fd, "lch0", "lcc0", (int32_t)child));
        TEST_ASSERT_OK(link_up(fd, "lch0", sizeof reply));
        made = _test_current_failed == 0;
    }
    write_byte(down[1], made ? 'g' : 'x');
    if (made) {
        TEST_ASSERT_EQ(read_byte(up[0]), 'd');
        link_info l;
        TEST_ASSERT_EQ(link_get(fd, "lcc0", &l).error, LC_ERR_NODEV);   /* it is the child's */
        TEST_ASSERT_OK(link_get(fd, "lch0", &l));
        TEST_ASSERT_OK(link_delete(fd, "lch0"));
        write_byte(down[1], 'e');
    }
    int32_t status = -1;
    while (lc_kernel_wait_for_child((int32_t)child, &status, 0) == -LC_ERR_INTR) {}
    TEST_ASSERT_EQ(status, 0);
}

static void test_veth_peer_in_another_namespace(void) {
    SANDBOX_RUN(namespace_body, NULL, SANDBOX_DENY_SETGROUPS);
}

/* What on_port finds of a bridge's port: its master and alias, and in its
 * IFLA_LINKINFO, nested two deep, its master's kind and its isolation. */
typedef struct {
    int64_t master;         /* -1 for none */
    char    alias[32];
    char    kind[IFNAMSIZ];
    char    slave_kind[IFNAMSIZ];
    int64_t isolated;       /* -1 for none */
} port_info;

static int32_t on_port(const lc_netlink_message *m, void *context) {
    port_info *p = context;
    lc_netlink_cursor attrs;
    lc_result r = lc_netlink_read_header(m, NULL, sizeof(lc_ifinfomsg), &attrs);
    if (r.error != 0) return r.error;
    p->master = p->isolated = -1;
    p->alias[0] = p->kind[0] = p->slave_kind[0] = '\0';
    lc_netlink_attr a, info, data;
    if (lc_netlink_find_attr(&attrs, IFLA_MASTER, &a).value == 1) p->master = lc_netlink_attr_u32(&a).value;
    if (lc_netlink_find_attr(&attrs, IFLA_IFALIAS, &a).value == 1)
        (void)lc_netlink_attr_string(&a, p->alias, sizeof p->alias);
    if (lc_netlink_find_attr(&attrs, IFLA_LINKINFO, &info).value != 1) return 0;
    lc_netlink_cursor in = lc_netlink_nested(&info);
    if (lc_netlink_find_attr(&in, IFLA_INFO_KIND, &a).value == 1)
        (void)lc_netlink_attr_string(&a, p->kind, sizeof p->kind);
    if (lc_netlink_find_attr(&in, IFLA_INFO_SLAVE_KIND, &a).value == 1)
        (void)lc_netlink_attr_string(&a, p->slave_kind, sizeof p->slave_kind);
    if (lc_netlink_find_attr(&in, IFLA_INFO_SLAVE_DATA, &data).value != 1) return 0;
    lc_netlink_cursor port = lc_netlink_nested(&data);
    if (lc_netlink_find_attr(&port, IFLA_BRPORT_ISOLATED, &a).value == 1) p->isolated = lc_netlink_attr_u8(&a).value;
    return 0;
}

static lc_result port_get(int32_t fd, const char *name, port_info *p) {
    lc_netlink_builder b;
    lc_ifinfomsg ifi = { 0 };
    lc_netlink_begin(&b, request, sizeof request, RTM_GETLINK, 0, ++sequence);
    lc_netlink_add_data(&b, &ifi, sizeof ifi);
    lc_netlink_add_attr_string(&b, IFLA_IFNAME, name);
    return lc_netlink_request(fd, &b, reply, sizeof reply, on_port, p);
}

/* lightbox's bridge: a bridge made, a veth end given an alias and the
 * bridge as its master in one request, then isolated as the bridge's
 * port, each read back from the kernel's RTM_GETLINK. */
static void bridge_body(void *arg) {
    (void)arg;
    int32_t fd = own_network();
    TEST_REQUIRE(fd >= 0);
    TEST_REQUIRE_OK(veth_add(fd, "lcp0", "lcp1", 0));

    lc_netlink_builder b;
    lc_ifinfomsg ifi = { 0 };
    lc_netlink_begin(&b, request, sizeof request, RTM_NEWLINK, NLM_F_CREATE | NLM_F_EXCL, ++sequence);
    lc_netlink_add_data(&b, &ifi, sizeof ifi);
    lc_netlink_add_attr_string(&b, IFLA_IFNAME, "lcbr0");
    lc_netlink_nest_begin(&b, IFLA_LINKINFO);
    lc_netlink_add_attr_string(&b, IFLA_INFO_KIND, "bridge");
    lc_netlink_nest_end(&b);
    TEST_REQUIRE_OK(lc_netlink_request(fd, &b, reply, sizeof reply, NULL, NULL));
    link_info bridge;
    TEST_REQUIRE_OK(link_get(fd, "lcbr0", &bridge));

    /* `ip link set dev lcp0 alias box-1 master lcbr0`, the alias without its NUL */
    lc_netlink_begin(&b, request, sizeof request, RTM_NEWLINK, 0, ++sequence);
    lc_netlink_add_data(&b, &ifi, sizeof ifi);
    lc_netlink_add_attr_string(&b, IFLA_IFNAME, "lcp0");
    lc_netlink_add_attr(&b, IFLA_IFALIAS, "box-1", 5);
    lc_netlink_add_attr_u32(&b, IFLA_MASTER, (uint32_t)bridge.index);
    TEST_ASSERT_OK(lc_netlink_request(fd, &b, reply, sizeof reply, NULL, NULL));

    /* `ip link set dev lcp0 type bridge_slave isolated on` */
    lc_netlink_begin(&b, request, sizeof request, RTM_NEWLINK, 0, ++sequence);
    lc_netlink_add_data(&b, &ifi, sizeof ifi);
    lc_netlink_add_attr_string(&b, IFLA_IFNAME, "lcp0");
    lc_netlink_nest_begin(&b, IFLA_LINKINFO);
    lc_netlink_add_attr_string(&b, IFLA_INFO_SLAVE_KIND, "bridge");
    lc_netlink_nest_begin(&b, IFLA_INFO_SLAVE_DATA);
    lc_netlink_add_attr_u8(&b, IFLA_BRPORT_ISOLATED, 1);
    lc_netlink_nest_end(&b);
    lc_netlink_nest_end(&b);
    TEST_ASSERT_OK(lc_netlink_request(fd, &b, reply, sizeof reply, NULL, NULL));

    port_info p;
    TEST_REQUIRE_EQ(port_get(fd, "lcp0", &p).value, 1);
    TEST_ASSERT_EQ(p.master, (int64_t)bridge.index);
    TEST_ASSERT_STR_EQ(p.alias, lc_string_length(p.alias), "box-1", 5);
    TEST_ASSERT_STR_EQ(p.kind, lc_string_length(p.kind), "veth", 4);
    TEST_ASSERT_STR_EQ(p.slave_kind, lc_string_length(p.slave_kind), "bridge", 6);
    TEST_ASSERT_EQ(p.isolated, 1);
    TEST_REQUIRE_EQ(port_get(fd, "lcbr0", &p).value, 1);
    TEST_ASSERT_STR_EQ(p.kind, lc_string_length(p.kind), "bridge", 6);
    TEST_ASSERT_EQ(p.master, -1);
}

static void test_bridge_port(void) {
    SANDBOX_RUN(bridge_body, NULL, SANDBOX_DENY_SETGROUPS);
}

/* A dump of more links than a datagram holds: it comes in several, each
 * message with NLM_F_MULTI, and the request reads them all. */
static void parts_body(void *arg) {
    (void)arg;
    int32_t fd = own_network();
    TEST_REQUIRE(fd >= 0);
    enum { PAIRS = 12 };
    for (int i = 0; i < PAIRS; i++) {
        char name[8] = "lca", peer[8] = "lcb";
        name[3] = peer[3] = (char)('a' + i);
        name[4] = peer[4] = '\0';
        TEST_REQUIRE_OK(veth_add(fd, name, peer, 0));
    }
    /* A socket that has received with a larger buffer gets parts as large,
     * so the dump is made on one that has received with none. */
    int32_t dump = route_socket();
    TEST_REQUIRE(dump >= 0);
    link_info l = { 0 };
    lc_result r = link_dump(dump, 8192, on_link, &l);
    TEST_ASSERT_EQ(r.error, 0);
    TEST_ASSERT_EQ(r.value, 2 * PAIRS + 1);           /* and lo */
    TEST_ASSERT_EQ(l.messages, (uint32_t)(2 * PAIRS + 1));
    TEST_ASSERT(l.all_multi);
    TEST_ASSERT(l.datagrams >= 2);
    _test_print_text("  ");
    lc_print_unsigned(TEST_FD, l.datagrams);
    _test_print_text(" datagrams of 8192 bytes or less\n");
    TEST_ASSERT(nothing_queued(dump));
}

static void test_dump_in_several_datagrams(void) {
    SANDBOX_RUN(parts_body, NULL, SANDBOX_DENY_SETGROUPS);
}

/* --- Failures of the kernel's, in the faultinject build --- */

#ifdef LC_FAULTINJECT

static int64_t arm(int64_t nr, uint32_t nth, uint32_t count, int32_t error) {
    lc_fault_rule rule = { .nr = nr, .nth = nth, .count = count, .error = error };
    lc_result r = lc_fault_arm(&rule);
    return r.error == 0 ? r.value : -1;
}

/* A send and receives that a signal interrupts are made again. */
static void test_request_retries_eintr(void) {
    int32_t fd = route_socket();
    TEST_REQUIRE(fd >= 0);
    int64_t send = arm(SYS_sendto, 1, 2, LC_ERR_INTR), receive = arm(SYS_recvfrom, 1, 2, LC_ERR_INTR);
    TEST_REQUIRE(send >= 0 && receive >= 0);
    link_info l;
    lc_result r = link_dump(fd, sizeof reply, on_link, &l);
    TEST_ASSERT_OK(r);
    TEST_ASSERT(l.lo_found);
    TEST_ASSERT_EQ(lc_fault_hits(send), 2u);
    TEST_ASSERT_EQ(lc_fault_hits(receive), 2u);
    lc_fault_reset();
    TEST_ASSERT(nothing_queued(fd));
}

/* A receive that fails gives its error, and the reply is dropped. So does
 * a getsockname that fails after the send, and a send that fails sends
 * nothing to drop. */
static void test_request_receive_and_name_errors(void) {
    int32_t fd = route_socket();
    TEST_REQUIRE(fd >= 0);
    link_info l;
    int64_t rule = arm(SYS_recvfrom, 1, 1, LC_ERR_NOBUFS);
    TEST_REQUIRE(rule >= 0);
    TEST_ASSERT_EQ(link_dump(fd, sizeof reply, on_link, &l).error, LC_ERR_NOBUFS);
    lc_fault_reset();
    TEST_ASSERT(nothing_queued(fd));
    TEST_ASSERT_EQ(link_get(fd, "lo", &l).value, 1);

    rule = arm(SYS_getsockname, 1, 1, LC_ERR_NOBUFS);
    TEST_REQUIRE(rule >= 0);
    TEST_ASSERT_EQ(link_get(fd, "lo", &l).error, LC_ERR_NOBUFS);
    lc_fault_reset();
    TEST_ASSERT(nothing_queued(fd));

    rule = arm(SYS_sendto, 1, 1, LC_ERR_NOMEM);
    TEST_REQUIRE(rule >= 0);
    TEST_ASSERT_EQ(link_get(fd, "lo", &l).error, LC_ERR_NOMEM);
    lc_fault_reset();
    TEST_ASSERT(nothing_queued(fd));
    TEST_ASSERT_EQ(link_get(fd, "lo", &l).value, 1);
}

#endif /* LC_FAULTINJECT */

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    TEST_RUN(test_builder_lays_out_a_message);
    TEST_RUN(test_builder_never_writes_past_its_buffer);
    TEST_RUN(test_builder_errors);
    TEST_RUN(test_reader_reads_back_a_message);
    TEST_RUN(test_reader_type_bits_and_padding);
    TEST_RUN(test_reader_refuses_bad_message_lengths);
    TEST_RUN(test_reader_refuses_bad_attr_lengths);
    TEST_RUN(test_reader_nest_bounds_its_attrs);
    TEST_RUN(test_reader_typed_values);
    TEST_RUN(test_request_dumps_links);
    TEST_RUN(test_request_returns_the_kernel_errno);
    TEST_RUN(test_request_reply_too_big);
    TEST_RUN(test_request_passes_over_earlier_replies);
    TEST_RUN(test_request_handler_error);
    TEST_RUN(test_request_refuses_before_sending);
    TEST_RUN(test_ifreq_reads_flags);
    TEST_RUN(test_veth_pair_up_with_an_address);
    TEST_RUN(test_veth_peer_in_another_namespace);
    TEST_RUN(test_bridge_port);
    TEST_RUN(test_dump_in_several_datagrams);
#ifdef LC_FAULTINJECT
    TEST_RUN(test_request_retries_eintr);
    TEST_RUN(test_request_receive_and_name_errors);
#endif
    return test_main();
}
