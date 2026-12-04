/*
 * test_bpf — lc_kernel_bpf and the eBPF names of <lightc/syscall.h>: the
 * encoding of an instruction, and cgroup device programs loaded and
 * attached as a container runtime loads and attaches them.
 *
 * The encoding tests need nothing of the kernel: they check opcodes and
 * whole programs byte by byte against the encoding the kernel documents
 * (Documentation/bpf/standardization/instruction-set.rst), and read
 * LC_BPF_REGISTERS's nibbles back through a struct declared as the kernel
 * declares struct bpf_insn, with its bit-fields. tests/abi_check.c checks
 * the rest of each struct against the UAPI headers.
 *
 * test_load_without_privilege_is_eperm loads a device program without
 * CAP_BPF and CAP_SYS_ADMIN, which the kernel refuses with EPERM; run as
 * root, it first drops to uid and gid 65534 in a forked child, which
 * leaves it no capabilities.
 *
 * The others need root in the initial user namespace, cgroup v2 at
 * /sys/fs/cgroup and bpf. Run as any other user they skip with "SKIP:
 * needs root:", and only so: tests/run.sh passes a suite that skips some
 * of its tests, and the native CI jobs, which fail on any other skip, let
 * those through and run the suite again under sudo, where none may skip.
 * The root of another user namespace skips with "needs root in the initial
 * user namespace", and a machine without cgroup v2 or bpf with a reason
 * that names it. The tests of device programs each make a scratch cgroup,
 * /sys/fs/cgroup/lightc-test-bpf.<pid of the test's process>, attach a
 * program to it, and fork a child that moves itself in, by writing 0 to
 * its cgroup.procs, opens a file and exits with 0 or the open's errno;
 * once the child is reaped, the test removes the cgroup, which detaches
 * the program. Only that child is ever in the cgroup.
 *
 * qemu-user has no bpf (ENOSYS), so there every test but the encoding
 * tests skips, as ci/qemu-skips.txt counts.
 */

#include "test.h"
#include <stddef.h>
#include <lightc/string.h>
#include <lightc/syscall.h>
#include <lightc/time.h>

/* --- Programs --- */

/* r0 = 1; exit: allows every access. */
static const lc_bpf_insn allow_all[] = {
    { .code = BPF_ALU64 | BPF_MOV | BPF_K, .registers = LC_BPF_REGISTERS(0, 0), .immediate = 1 },
    { .code = BPF_JMP | BPF_EXIT },
};

/* r0 = 0; exit: refuses every access. */
static const lc_bpf_insn deny_all[] = {
    { .code = BPF_ALU64 | BPF_MOV | BPF_K, .registers = LC_BPF_REGISTERS(0, 0), .immediate = 0 },
    { .code = BPF_JMP | BPF_EXIT },
};

/* Allows the character device 1:3, /dev/null, and refuses every other: it
 * reads the kind of device, its major and its minor from the context r1
 * points at, as a runtime's device policy does. */
static const lc_bpf_insn allow_only_dev_null[] = {
    /* 0: r2 = ctx->access_type */
    { .code = BPF_LDX | BPF_MEM | BPF_W, .registers = LC_BPF_REGISTERS(2, 1),
      .offset = (int16_t)offsetof(lc_bpf_cgroup_dev_ctx, access_type) },
    /* 1: r2 &= 0xffff, the kind of device */
    { .code = BPF_ALU64 | BPF_AND | BPF_K, .registers = LC_BPF_REGISTERS(2, 0), .immediate = 0xffff },
    /* 2: if r2 != BPF_DEVCG_DEV_CHAR goto 9 */
    { .code = BPF_JMP | BPF_JNE | BPF_K, .registers = LC_BPF_REGISTERS(2, 0), .offset = 6,
      .immediate = BPF_DEVCG_DEV_CHAR },
    /* 3: r2 = ctx->major */
    { .code = BPF_LDX | BPF_MEM | BPF_W, .registers = LC_BPF_REGISTERS(2, 1),
      .offset = (int16_t)offsetof(lc_bpf_cgroup_dev_ctx, major) },
    /* 4: if r2 != 1 goto 9 */
    { .code = BPF_JMP | BPF_JNE | BPF_K, .registers = LC_BPF_REGISTERS(2, 0), .offset = 4, .immediate = 1 },
    /* 5: r2 = ctx->minor */
    { .code = BPF_LDX | BPF_MEM | BPF_W, .registers = LC_BPF_REGISTERS(2, 1),
      .offset = (int16_t)offsetof(lc_bpf_cgroup_dev_ctx, minor) },
    /* 6: if r2 != 3 goto 9 */
    { .code = BPF_JMP | BPF_JNE | BPF_K, .registers = LC_BPF_REGISTERS(2, 0), .offset = 2, .immediate = 3 },
    /* 7, 8: return 1 */
    { .code = BPF_ALU64 | BPF_MOV | BPF_K, .registers = LC_BPF_REGISTERS(0, 0), .immediate = 1 },
    { .code = BPF_JMP | BPF_EXIT },
    /* 9, 10: return 0 */
    { .code = BPF_ALU64 | BPF_MOV | BPF_K, .registers = LC_BPF_REGISTERS(0, 0), .immediate = 0 },
    { .code = BPF_JMP | BPF_EXIT },
};

/* exit alone, which reads r0 before anything wrote it: the verifier
 * refuses it. */
static const lc_bpf_insn exit_alone[] = {
    { .code = BPF_JMP | BPF_EXIT },
};

#define COUNT(array) ((uint32_t)(sizeof(array) / sizeof((array)[0])))

/* Loads a device program of count instructions, with the verifier's log
 * written to the size bytes at log when log is not NULL. */
static lc_sysret load(const lc_bpf_insn *program, uint32_t count, char *log, uint32_t size) {
    lc_bpf_prog_load attr = {
        .program_type = BPF_PROG_TYPE_CGROUP_DEVICE,
        .instruction_count = count,
        .instructions = program,
        .license = "",
        .log_level = log ? 1 : 0,
        .log_size = log ? size : 0,
        .log_buffer = log,
        .name = "lightc_test",
    };
    return lc_kernel_bpf(BPF_PROG_LOAD, &attr, sizeof attr);
}

/* The status a forked child ended with, as an exit code: 128 plus the
 * signal that killed it. */
static int32_t reap(lc_sysret pid) {
    int32_t status = 0;
    while (lc_kernel_wait_for_child((int32_t)pid, &status, 0) == -LC_ERR_INTR) {}
    return (status & 0x7f) ? 128 + (status & 0x7f) : (status >> 8) & 0xff;
}

/* ===== The encoding ===== */

/* Each opcode a device program that reads the access, the kind of device
 * and its numbers uses, and more of each class, against the bytes the
 * kernel documents. */
static void test_opcodes_as_the_kernel_encodes_them(void) {
    TEST_ASSERT_EQ(BPF_ALU64 | BPF_MOV | BPF_K, 0xb7);
    TEST_ASSERT_EQ(BPF_ALU64 | BPF_MOV | BPF_X, 0xbf);
    TEST_ASSERT_EQ(BPF_ALU64 | BPF_AND | BPF_K, 0x57);
    TEST_ASSERT_EQ(BPF_ALU64 | BPF_RSH | BPF_K, 0x77);
    TEST_ASSERT_EQ(BPF_ALU64 | BPF_ADD | BPF_X, 0x0f);
    TEST_ASSERT_EQ(BPF_ALU | BPF_MOV | BPF_K, 0xb4);
    TEST_ASSERT_EQ(BPF_ALU | BPF_END | BPF_TO_BE, 0xdc);
    TEST_ASSERT_EQ(BPF_ALU | BPF_END | BPF_TO_LE, 0xd4);
    TEST_ASSERT_EQ(BPF_LDX | BPF_MEM | BPF_W, 0x61);
    TEST_ASSERT_EQ(BPF_LDX | BPF_MEM | BPF_H, 0x69);
    TEST_ASSERT_EQ(BPF_LDX | BPF_MEM | BPF_B, 0x71);
    TEST_ASSERT_EQ(BPF_LDX | BPF_MEM | BPF_DW, 0x79);
    TEST_ASSERT_EQ(BPF_STX | BPF_MEM | BPF_DW, 0x7b);
    TEST_ASSERT_EQ(BPF_ST | BPF_MEM | BPF_W, 0x62);
    TEST_ASSERT_EQ(BPF_LD | BPF_IMM | BPF_DW, 0x18);
    TEST_ASSERT_EQ(BPF_LD | BPF_ABS | BPF_W, 0x20);
    TEST_ASSERT_EQ(BPF_LD | BPF_IND | BPF_B, 0x50);
    TEST_ASSERT_EQ(BPF_JMP | BPF_JA, 0x05);
    TEST_ASSERT_EQ(BPF_JMP | BPF_JEQ | BPF_K, 0x15);
    TEST_ASSERT_EQ(BPF_JMP | BPF_JNE | BPF_K, 0x55);
    TEST_ASSERT_EQ(BPF_JMP | BPF_JSET | BPF_K, 0x45);
    TEST_ASSERT_EQ(BPF_JMP | BPF_JLT | BPF_K, 0xa5);
    TEST_ASSERT_EQ(BPF_JMP | BPF_JGT | BPF_K, 0x25);
    TEST_ASSERT_EQ(BPF_JMP | BPF_JLT | BPF_X, 0xad);
    TEST_ASSERT_EQ(BPF_JMP | BPF_JSLE | BPF_K, 0xd5);
    TEST_ASSERT_EQ(BPF_JMP32 | BPF_JEQ | BPF_K, 0x16);
    TEST_ASSERT_EQ(BPF_JMP | BPF_CALL, 0x85);
    TEST_ASSERT_EQ(BPF_JMP | BPF_EXIT, 0x95);

    /* and each field taken back out */
    TEST_ASSERT_EQ(BPF_CLASS(0x61), BPF_LDX);
    TEST_ASSERT_EQ(BPF_SIZE(0x61), BPF_W);
    TEST_ASSERT_EQ(BPF_MODE(0x61), BPF_MEM);
    TEST_ASSERT_EQ(BPF_CLASS(0x79), BPF_LDX);
    TEST_ASSERT_EQ(BPF_SIZE(0x79), BPF_DW);
    TEST_ASSERT_EQ(BPF_CLASS(0xad), BPF_JMP);
    TEST_ASSERT_EQ(BPF_OP(0xad), BPF_JLT);
    TEST_ASSERT_EQ(BPF_SRC(0xad), BPF_X);
    TEST_ASSERT_EQ(BPF_CLASS(0x16), BPF_JMP32);
    TEST_ASSERT_EQ(BPF_SRC(0x57), BPF_K);
    TEST_ASSERT_EQ(BPF_OP(0x57), BPF_AND);
    TEST_ASSERT_EQ(BPF_CLASS(0x57), BPF_ALU64);
}

/* The two-instruction programs, byte by byte: opcode, registers, offset
 * and immediate, little-endian. */
static void test_allow_all_and_deny_all_bytes(void) {
    static const uint8_t allow_bytes[16] = {
        0xb7, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
        0x95, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    static const uint8_t deny_bytes[16] = {
        0xb7, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x95, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    TEST_REQUIRE_EQ(sizeof allow_all, sizeof allow_bytes);
    TEST_REQUIRE_EQ(sizeof deny_all, sizeof deny_bytes);
    const uint8_t *allow = (const uint8_t *)allow_all;
    const uint8_t *deny = (const uint8_t *)deny_all;
    for (size_t i = 0; i < sizeof allow_bytes; i++) {
        TEST_ASSERT_EQ(allow[i], allow_bytes[i]);
        TEST_ASSERT_EQ(deny[i], deny_bytes[i]);
    }

    /* r2 = *(u32 *)(r1 + 4), and if r2 != 3 goto +2: a negative offset and
     * immediate too, in two's complement */
    lc_bpf_insn load_major = { .code = BPF_LDX | BPF_MEM | BPF_W,
                               .registers = LC_BPF_REGISTERS(2, 1), .offset = 4 };
    static const uint8_t load_major_bytes[8] = { 0x61, 0x12, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00 };
    lc_bpf_insn back = { .code = BPF_JMP | BPF_JNE | BPF_K,
                         .registers = LC_BPF_REGISTERS(9, 0), .offset = -3, .immediate = -2 };
    static const uint8_t back_bytes[8] = { 0x55, 0x09, 0xfd, 0xff, 0xfe, 0xff, 0xff, 0xff };
    const uint8_t *a = (const uint8_t *)&load_major;
    const uint8_t *b = (const uint8_t *)&back;
    for (size_t i = 0; i < 8; i++) {
        TEST_ASSERT_EQ(a[i], load_major_bytes[i]);
        TEST_ASSERT_EQ(b[i], back_bytes[i]);
    }
}

/* The kernel's struct bpf_insn, as <linux/bpf.h> declares it. */
struct kernel_bpf_insn {
    uint8_t code;
    uint8_t dst_reg : 4;
    uint8_t src_reg : 4;
    int16_t off;
    int32_t imm;
};

_Static_assert(sizeof(struct kernel_bpf_insn) == sizeof(lc_bpf_insn),
               "struct kernel_bpf_insn is not lc_bpf_insn's size");

/* LC_BPF_REGISTERS puts dst and src where the kernel's dst_reg and src_reg
 * bit-fields are, for each pair of r0 to r10, and keeps only 4 bits of
 * each. */
static void test_registers_as_the_kernel_lays_them_out(void) {
    for (uint8_t dst = 0; dst <= 10; dst++) {
        for (uint8_t src = 0; src <= 10; src++) {
            union {
                lc_bpf_insn lightc;
                struct kernel_bpf_insn kernel;
            } insn = { .lightc = { .code = 0xbf, .registers = LC_BPF_REGISTERS(dst, src),
                                   .offset = -1, .immediate = -1 } };
            TEST_ASSERT_EQ(insn.kernel.code, 0xbf);
            TEST_ASSERT_EQ((int)insn.kernel.dst_reg, (int)dst);
            TEST_ASSERT_EQ((int)insn.kernel.src_reg, (int)src);
            TEST_ASSERT_EQ(insn.kernel.off, -1);
            TEST_ASSERT_EQ(insn.kernel.imm, -1);
        }
    }
    TEST_ASSERT_EQ(LC_BPF_REGISTERS(0x1f, 0x2e), 0xef);
    TEST_ASSERT_EQ(LC_BPF_REGISTERS(10, 0), 0x0a);
    TEST_ASSERT_EQ(LC_BPF_REGISTERS(0, 10), 0xa0);
}

/* ===== Without privilege ===== */

/* Loads allow_all, which must give -EPERM; with exit code 2 for ENOSYS. */
static void load_must_give_eperm(void) {
    lc_sysret fd = load(allow_all, COUNT(allow_all), NULL, 0);
    if (fd == -LC_ERR_NOSYS) lc_kernel_exit(2);
    TEST_ASSERT_EQ(fd, -LC_ERR_PERM);
    if (fd >= 0) lc_kernel_close_file((int32_t)fd);
}

/* A load without CAP_BPF and CAP_SYS_ADMIN gives EPERM, however
 * kernel.unprivileged_bpf_disabled is set: a device program needs them. */
static void test_load_without_privilege_is_eperm(void) {
    if (lc_kernel_geteuid() != 0) {
        lc_sysret fd = load(allow_all, COUNT(allow_all), NULL, 0);
        if (fd == -LC_ERR_NOSYS) TEST_SKIP("bpf gives ENOSYS: the kernel has no bpf, or this is qemu-user");
        TEST_ASSERT_EQ(fd, -LC_ERR_PERM);
        if (fd >= 0) lc_kernel_close_file((int32_t)fd);
        return;
    }
    /* root: drop to nobody in a child, which takes every capability away.
     * The root of a user namespace that maps no 65534 cannot, but has no
     * capability of the initial namespace to lose, so it loads as root. */
    lc_sysret pid = lc_kernel_fork();
    TEST_REQUIRE(pid >= 0);
    if (pid == 0) {
        _test_current_failed = 0;
        if (lc_kernel_setgid(65534) == 0) {
            TEST_ASSERT_EQ(lc_kernel_setuid(65534), 0);
            TEST_ASSERT_EQ(lc_kernel_geteuid(), 65534u);
        }
        load_must_give_eperm();
        lc_kernel_exit(_test_current_failed > 0 ? 1 : 0);
    }
    int32_t code = reap(pid);
    if (code == 2) TEST_SKIP("bpf gives ENOSYS: the kernel has no bpf, or this is qemu-user");
    TEST_ASSERT_EQ(code, 0);
}

/* ===== As root: a scratch cgroup ===== */

#define SCRATCH_PREFIX "/sys/fs/cgroup/lightc-test-bpf."
#define PROCS_SUFFIX   "/cgroup.procs"

/* A scratch cgroup under /sys/fs/cgroup, its cgroup.procs and an fd of its
 * directory. A pid has 10 digits at most. */
typedef struct {
    char path[sizeof SCRATCH_PREFIX + 10];
    char procs[sizeof SCRATCH_PREFIX + 10 + sizeof PROCS_SUFFIX];
    int32_t fd;
} scratch_cgroup;

static void append(char *to, size_t *at, const char *text) {
    while (*text) to[(*at)++] = *text++;
    to[*at] = '\0';
}

static void append_unsigned(char *to, size_t *at, uint32_t value) {
    char digits[10];
    size_t n = 0;
    do {
        digits[n++] = (char)('0' + value % 10);
        value /= 10;
    } while (value != 0);
    while (n > 0) to[(*at)++] = digits[--n];
    to[*at] = '\0';
}

/* Makes /sys/fs/cgroup/lightc-test-bpf.<pid> and opens it: 0, or the
 * negative errno of the step that failed, with nothing left made. */
static lc_sysret scratch_make(scratch_cgroup *cgroup) {
    size_t at = 0;
    append(cgroup->path, &at, SCRATCH_PREFIX);
    append_unsigned(cgroup->path, &at, (uint32_t)lc_kernel_get_process_id());
    at = 0;
    append(cgroup->procs, &at, cgroup->path);
    append(cgroup->procs, &at, PROCS_SUFFIX);
    cgroup->fd = -1;
    lc_sysret made = lc_kernel_mkdirat(AT_FDCWD, cgroup->path, 0755);
    if (made < 0) return made;
    lc_sysret fd = lc_kernel_open_file(cgroup->path, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (fd < 0) {
        (void)lc_kernel_unlinkat(AT_FDCWD, cgroup->path, AT_REMOVEDIR);
        return fd;
    }
    cgroup->fd = (int32_t)fd;
    return 0;
}

/* Removes the scratch cgroup, which detaches its programs: 0 or the
 * negative errno. A cgroup whose last task has exited can be removed at
 * once; EBUSY is retried for up to a second, all the same. */
static lc_sysret scratch_remove(scratch_cgroup *cgroup) {
    if (cgroup->fd >= 0) lc_kernel_close_file(cgroup->fd);
    cgroup->fd = -1;
    lc_sysret removed = 0;
    for (int tries = 0; tries < 100; tries++) {
        removed = lc_kernel_unlinkat(AT_FDCWD, cgroup->path, AT_REMOVEDIR);
        if (removed != -LC_ERR_BUSY) break;
        lc_time_sleep_milliseconds(10);
    }
    return removed;
}

/* What the root tests need, or NULL when it is all there: root in the
 * initial user namespace, cgroup v2 at /sys/fs/cgroup, and bpf. Each skip
 * reason that is not about root names what is missing. */
static const char *cannot_run_as_root(void) {
    if (lc_kernel_geteuid() != 0)
        return "needs root: loading a device program needs CAP_BPF or CAP_SYS_ADMIN "
               "(CI runs this suite again under sudo)";
    lc_statfs info;
    if (lc_kernel_statfs("/sys/fs/cgroup", &info) != 0 || info.type != CGROUP2_SUPER_MAGIC)
        return "no cgroup v2 at /sys/fs/cgroup";
    lc_sysret fd = load(allow_all, COUNT(allow_all), NULL, 0);
    if (fd == -LC_ERR_NOSYS) return "bpf gives ENOSYS: the kernel has no bpf, or this is qemu-user";
    if (fd == -LC_ERR_PERM) return "needs root in the initial user namespace: the load gave EPERM";
    if (fd >= 0) lc_kernel_close_file((int32_t)fd);
    return NULL;
}

#define REQUIRE_ROOT()                                                      \
    do {                                                                    \
        const char *why_ = cannot_run_as_root();                            \
        if (why_) TEST_SKIP(why_);                                          \
    } while (0)

/* Exit codes of open_in_cgroup's child before its open. */
enum { CHILD_NO_PROCS = 250, CHILD_NO_MOVE = 251 };

/* Forks a child that moves itself into the cgroup whose cgroup.procs is
 * procs, opens path for reading and exits: returns 0 when the open
 * succeeded, its errno when it failed, CHILD_NO_PROCS or CHILD_NO_MOVE when
 * the move did, 128 plus a signal that killed the child, or -1 when the
 * fork failed. */
static int32_t open_in_cgroup(const char *procs, const char *path) {
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        lc_sysret fd = lc_kernel_open_file(procs, O_WRONLY | O_CLOEXEC, 0);
        if (fd < 0) lc_kernel_exit(CHILD_NO_PROCS);
        if (lc_kernel_write_bytes((int32_t)fd, "0", 1) != 1) lc_kernel_exit(CHILD_NO_MOVE);
        lc_kernel_close_file((int32_t)fd);
        lc_sysret opened = lc_kernel_open_file(path, O_RDONLY | O_CLOEXEC, 0);
        if (opened < 0) lc_kernel_exit((int32_t)-opened);
        lc_kernel_close_file((int32_t)opened);
        lc_kernel_exit(0);
    }
    if (pid < 0) return -1;
    return reap(pid);
}

/* Loads program, attaches it to a scratch cgroup with flags 0, closes the
 * program's fd, which the cgroup keeps, and opens each of count paths in a
 * child in the cgroup, its result in results[i] as open_in_cgroup gives it.
 * Fails the test, after removing the cgroup, when a step fails. */
static void open_under_program(const lc_bpf_insn *program, uint32_t instructions,
                               const char *const *paths, int32_t *results, size_t count) {
    for (size_t i = 0; i < count; i++) results[i] = -1;
    lc_sysret program_fd = load(program, instructions, NULL, 0);
    TEST_REQUIRE(program_fd >= 0);

    scratch_cgroup cgroup;
    lc_sysret made = scratch_make(&cgroup);
    if (made < 0) lc_kernel_close_file((int32_t)program_fd);
    TEST_REQUIRE_EQ(made, 0);

    lc_bpf_prog_attach attach = {
        .target_fd = cgroup.fd,
        .program_fd = (int32_t)program_fd,
        .attach_type = BPF_CGROUP_DEVICE,
        .flags = 0,
    };
    lc_sysret attached = lc_kernel_bpf(BPF_PROG_ATTACH, &attach, sizeof attach);
    lc_kernel_close_file((int32_t)program_fd);
    TEST_ASSERT_EQ(attached, 0);
    if (attached == 0) {
        for (size_t i = 0; i < count; i++) results[i] = open_in_cgroup(cgroup.procs, paths[i]);
    }
    TEST_ASSERT_EQ(scratch_remove(&cgroup), 0);
}

/* ===== As root: device programs ===== */

/* allow_all, the two instructions, loads and attaches, and a child in the
 * cgroup then opens /dev/null. */
static void test_allow_all_lets_dev_null_open(void) {
    REQUIRE_ROOT();
    const char *const paths[] = { "/dev/null", "/dev/zero" };
    int32_t results[2];
    open_under_program(allow_all, COUNT(allow_all), paths, results, 2);
    TEST_ASSERT_EQ(results[0], 0);
    TEST_ASSERT_EQ(results[1], 0);
}

/* deny_all makes the same open fail with EPERM, and only a device's: a
 * file that is no device still opens. */
static void test_deny_all_makes_dev_null_eperm(void) {
    REQUIRE_ROOT();
    const char *const paths[] = { "/dev/null", "/proc/version" };
    int32_t results[2];
    open_under_program(deny_all, COUNT(deny_all), paths, results, 2);
    TEST_ASSERT_EQ(results[0], LC_ERR_PERM);
    TEST_ASSERT_EQ(results[1], 0);
}

/* A program that reads its context, lc_bpf_cgroup_dev_ctx, allows
 * /dev/null, char 1:3, and refuses /dev/zero, char 1:5. */
static void test_program_reads_major_and_minor(void) {
    REQUIRE_ROOT();
    const char *const paths[] = { "/dev/null", "/dev/zero" };
    int32_t results[2];
    open_under_program(allow_only_dev_null, COUNT(allow_only_dev_null), paths, results, 2);
    TEST_ASSERT_EQ(results[0], 0);
    TEST_ASSERT_EQ(results[1], LC_ERR_PERM);
}

/* A program the verifier refuses gives EACCES, and its log, in
 * lc_bpf_prog_load's log fields, says why: exit read r0, which nothing
 * wrote. */
static void test_refused_program_shows_the_verifier_log(void) {
    REQUIRE_ROOT();
    static char log[4096];
    lc_sysret fd = load(exit_alone, COUNT(exit_alone), log, sizeof log);
    if (fd >= 0) lc_kernel_close_file((int32_t)fd);
    TEST_ASSERT_EQ(fd, -LC_ERR_ACCES);
    size_t length = lc_string_length(log);
    TEST_ASSERT(length > 0 && length < sizeof log);
    TEST_ASSERT(lc_string_contains(log, length, "R0 !read_ok", 11));

    /* a program it takes leaves the log as it found it, or with the
     * verifier's count of instructions */
    log[0] = '\0';
    fd = load(allow_all, COUNT(allow_all), log, sizeof log);
    TEST_ASSERT(fd >= 0);
    if (fd >= 0) lc_kernel_close_file((int32_t)fd);
    TEST_ASSERT(!lc_string_contains(log, lc_string_length(log), "!read_ok", 8));
}

/* The union is versioned by size: a longer attr, of zeros past
 * lc_bpf_prog_load, loads as lc_bpf_prog_load does, and one with a byte
 * past the kernel's union that is not 0 gives E2BIG. */
static void test_longer_attr_needs_zeros_past_the_kernels(void) {
    REQUIRE_ROOT();
    static union {
        lc_bpf_prog_load load;
        uint8_t bytes[4096];
    } attr;
    attr.load = (lc_bpf_prog_load){
        .program_type = BPF_PROG_TYPE_CGROUP_DEVICE,
        .instruction_count = COUNT(allow_all),
        .instructions = allow_all,
        .license = "GPL",
    };
    lc_sysret fd = lc_kernel_bpf(BPF_PROG_LOAD, &attr, sizeof attr);
    TEST_ASSERT(fd >= 0);
    if (fd >= 0) lc_kernel_close_file((int32_t)fd);

    attr.bytes[sizeof attr - 1] = 1;
    fd = lc_kernel_bpf(BPF_PROG_LOAD, &attr, sizeof attr);
    if (fd >= 0) lc_kernel_close_file((int32_t)fd);
    TEST_ASSERT_EQ(fd, -LC_ERR_2BIG);
}

/* BPF_PROG_ATTACH to a directory of no cgroup gives EBADF, and a cgroup
 * refuses an fd that is no program with EINVAL. */
static void test_attach_refuses_what_is_no_cgroup_or_program(void) {
    REQUIRE_ROOT();
    lc_sysret program_fd = load(allow_all, COUNT(allow_all), NULL, 0);
    TEST_REQUIRE(program_fd >= 0);
    lc_sysret root = lc_kernel_open_file("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    TEST_ASSERT(root >= 0);
    lc_bpf_prog_attach attach = {
        .target_fd = (int32_t)root,
        .program_fd = (int32_t)program_fd,
        .attach_type = BPF_CGROUP_DEVICE,
    };
    TEST_ASSERT_EQ(lc_kernel_bpf(BPF_PROG_ATTACH, &attach, sizeof attach), -LC_ERR_BADF);
    if (root >= 0) lc_kernel_close_file((int32_t)root);

    scratch_cgroup cgroup;
    lc_sysret made = scratch_make(&cgroup);
    TEST_ASSERT_EQ(made, 0);
    if (made == 0) {
        attach.target_fd = cgroup.fd;
        attach.program_fd = cgroup.fd;
        TEST_ASSERT_EQ(lc_kernel_bpf(BPF_PROG_ATTACH, &attach, sizeof attach), -LC_ERR_INVAL);
        TEST_ASSERT_EQ(scratch_remove(&cgroup), 0);
    }
    lc_kernel_close_file((int32_t)program_fd);
}

int main(int argc, char **argv, char **envp) {
    test_init(argc, argv);
    test_chaos_init(envp);
    TEST_RUN(test_opcodes_as_the_kernel_encodes_them);
    TEST_RUN(test_allow_all_and_deny_all_bytes);
    TEST_RUN(test_registers_as_the_kernel_lays_them_out);
    TEST_RUN(test_load_without_privilege_is_eperm);
    TEST_RUN(test_allow_all_lets_dev_null_open);
    TEST_RUN(test_deny_all_makes_dev_null_eperm);
    TEST_RUN(test_program_reads_major_and_minor);
    TEST_RUN(test_refused_program_shows_the_verifier_log);
    TEST_RUN(test_longer_attr_needs_zeros_past_the_kernels);
    TEST_RUN(test_attach_refuses_what_is_no_cgroup_or_program);
    return test_main();
}
