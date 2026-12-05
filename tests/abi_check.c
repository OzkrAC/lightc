/*
 * abi_check.c — compile-time check of lightc's kernel ABI against the Linux
 * UAPI headers.
 *
 * Compiling this file is the whole check: it has no main and is never linked.
 * Each _Static_assert compares a value or a layout of lightc's headers with
 * the one the kernel headers give for the target arch, so compile it once
 * per arch, with that arch's kernel headers installed:
 *
 *   gcc -std=c2x -ffreestanding -Wall -Wextra -Wpedantic -Werror \
 *       -Iinclude -fsyntax-only tests/abi_check.c
 *   aarch64-linux-gnu-gcc (same flags)
 *
 * It checks:
 *
 *   - Every SYS_* number and LC_ERR_* errno value, against __NR_* and E*.
 *     The lists of syscalls and errnos are generated from syscalls.def, from
 *     which tools/gensyscalls.sh also generates the SYS_* and LC_ERR_*
 *     definitions, so every number and errno value in syscalls.def is
 *     checked.
 *   - Every number of <lightc/syscall_table.h>, generated from syscalls.def
 *     too: this arch's LC_SYS_<ARCH>_*, against __NR_*, and its (-1)s, each
 *     of a syscall this arch has no __NR_* for; and its AUDIT_ARCH_*,
 *     against <linux/audit.h>'s. The compile for the other arch checks the
 *     other arch's numbers.
 *   - Every macro of the public headers (include/, but for the generated
 *     syscall_nr.h files and syscall_table.h, whose SYS_* and LC_SYS_*
 *     names the syscall lists check) and of
 *     src/kernel.h, the kernel ABI that only the library's sources use. Each
 *     is in one of the lists below: compared with the UAPI value
 *     (UAPI_CONSTANTS, UAPI_CONSTANTS_X86_64, UAPI_RENAMED, UAPI_FUNCTIONS),
 *     or listed with the reason no UAPI header can check it (NO_UAPI_CHECK),
 *     or as lightc's own, no kernel value (LIGHTC_OWN). ci/abilint.sh fails
 *     when a macro of those headers is in none of these lists, so a new one
 *     needs a check or a reason, and when a name in them is no such macro.
 *   - Every struct lightc shares with the kernel: its size, and the offset
 *     and size of each field.
 *
 * Many lightc macros have the UAPI's names (O_*, MAP_*, SIG*, MS_*, ELF and
 * io_uring names, ...). Each such UAPI value is captured as an enum constant
 * UAPI_<name>, the UAPI macro is #undef'd, and only then are lightc's headers
 * included, so every assert compares lightc's definition with the kernel's.
 * src/kernel.h's Elf64_* typedefs would clash with <linux/elf.h>'s, its
 * struct statx and struct statx_timestamp with <linux/stat.h>'s and its
 * struct iovec with <linux/uio.h>'s, so that file is included with them
 * renamed lightc_Elf64_*, lightc_statx, lightc_statx_timestamp and
 * lightc_iovec. SYS_* numbers are
 * compared with __NR_* directly, and LC_ERR_* values with E* directly;
 * those names do not clash.
 *
 * The UAPI headers are those of Linux 6.8 in CI, and nothing here may need a
 * newer one.
 */

#include <stddef.h>          /* offsetof */

#include <asm/errno.h>       /* E* */
#include <asm/signal.h>      /* SIG*, SA_RESTORER, struct sigaction */
#include <asm/siginfo.h>     /* siginfo_t, SI_*, NSIG*, BUS_MCEERR_* */
#include <asm/socket.h>      /* SOL_SOCKET, SO_* */
#include <asm/statfs.h>      /* struct statfs */
#include <asm/termios.h>     /* struct termios, struct winsize, TC*, TIOC*, the modes' bits */
#include <asm/unistd.h>      /* __NR_* */
#include <linux/audit.h>     /* AUDIT_ARCH_*, which <lightc/syscall_table.h> defines too */
#include <linux/auxvec.h>    /* AT_NULL, AT_PAGESZ */
#include <linux/bpf.h>       /* BPF_*, union bpf_attr, struct bpf_insn, struct bpf_cgroup_dev_ctx */
#include <linux/capability.h>  /* CAP_*, _LINUX_CAPABILITY_*, struct __user_cap_* */
#include <linux/close_range.h>  /* CLOSE_RANGE_* */
#include <linux/elf.h>       /* Elf64_*, ELFMAG*, PT_*, DT_*, ... */
#include <linux/eventfd.h>   /* EFD_* */
#include <linux/fcntl.h>     /* O_*, AT_* */
#include <linux/fs.h>        /* SEEK_* */
#include <linux/futex.h>     /* FUTEX_* */
#include <linux/in.h>        /* IPPROTO_*, INADDR_*, struct sockaddr_in */
#include <linux/in6.h>       /* struct sockaddr_in6 */
#include <linux/io_uring.h>  /* struct io_uring_sqe, IORING_* */
#include <linux/limits.h>    /* XATTR_NAME_MAX, XATTR_SIZE_MAX, XATTR_LIST_MAX */
#include <linux/magic.h>     /* CGROUP_SUPER_MAGIC, CGROUP2_SUPER_MAGIC */
#include <linux/memfd.h>     /* MFD_* */
#include <linux/mman.h>      /* PROT_*, MAP_*, MADV_* */
#include <linux/mount.h>     /* MS_* */
#include <linux/openat2.h>   /* RESOLVE_*, struct open_how */
#include <linux/pidfd.h>     /* PIDFD_NONBLOCK */
#include <linux/poll.h>      /* POLL*, struct pollfd */
#include <linux/prctl.h>     /* PR_* */
#include <linux/random.h>    /* GRND_* */
#include <linux/resource.h>  /* struct rusage */
#include <linux/sched.h>     /* CLONE_* */
#include <linux/seccomp.h>   /* SECCOMP_MODE_* */
#include <linux/signal.h>    /* SS_ONSTACK, SS_DISABLE */
#include <linux/signalfd.h>  /* SFD_*, struct signalfd_siginfo */
#include <linux/stat.h>      /* S_IF*, STATX_*, struct statx */
#include <linux/timerfd.h>   /* TFD_* */
#include <linux/time.h>      /* CLOCK_* */
#include <linux/time_types.h>  /* struct __kernel_timespec */
#include <linux/uio.h>       /* struct iovec */
#include <linux/wait.h>      /* WNOHANG */
#include <linux/xattr.h>     /* XATTR_CREATE, XATTR_REPLACE */
#if defined(__x86_64__)
#include <asm/prctl.h>       /* ARCH_SET_FS */
#endif

/* <lightc/netlink.h>: route netlink and an interface's flags. <linux/if.h>
 * includes the C library's <sys/socket.h> for struct sockaddr, and this
 * file includes no header of a C library, so that header's guard is
 * defined, which makes its include do nothing, and struct sockaddr is the
 * kernel's own, from its include/linux/socket.h, which is not UAPI. */
#include <linux/netlink.h>   /* NETLINK_ROUTE, NLMSG_*, NLM_F_*, NLA_*, struct sockaddr_nl, nlmsghdr, nlmsgerr */
#include <linux/rtnetlink.h> /* RTM_*, RTA_*, RTN_*, RTPROT_*, RT_SCOPE_*, RT_TABLE_*, struct rtattr, rtmsg, ifinfomsg */
#include <linux/if_link.h>   /* IFLA_*, IFLA_INFO_*, IFLA_BRPORT_* */
#include <linux/if_addr.h>   /* IFA_*, struct ifaddrmsg */
#include <linux/veth.h>      /* VETH_INFO_* */
#include <linux/sockios.h>   /* SIOCGIFFLAGS, SIOCSIFFLAGS */
#define _SYS_SOCKET_H 1
struct sockaddr {
    __kernel_sa_family_t sa_family;
    char                 sa_data[14];
};
#include <linux/if.h>        /* IFF_*, IFNAMSIZ, struct ifreq */

/* --- The macros of lightc's headers, by how each is checked --- */

/* Macros with the UAPI name and value on both arches. */
#define UAPI_CONSTANTS(X)                                                   \
    /* <lightc/syscall.h> */                                                \
    X(AT_FDCWD) X(AT_REMOVEDIR) X(AT_EACCESS) X(AT_SYMLINK_NOFOLLOW)        \
    X(O_RDONLY) X(O_WRONLY) X(O_RDWR) X(O_CREAT) X(O_TRUNC) X(O_APPEND)     \
    X(O_NONBLOCK) X(O_CLOEXEC) X(O_DIRECT) X(O_DIRECTORY) X(O_NOFOLLOW)     \
    X(PROT_NONE) X(PROT_READ) X(PROT_WRITE) X(PROT_EXEC) X(MAP_SHARED)      \
    X(MAP_PRIVATE) X(MAP_FIXED) X(MAP_ANONYMOUS) X(MADV_DONTNEED)           \
    X(MADV_DONTFORK)                                                        \
    X(SEEK_SET) X(SEEK_CUR) X(SEEK_END) X(WNOHANG) X(SIGHUP) X(SIGINT)      \
    X(SIGQUIT) X(SIGKILL) X(SIGUSR1) X(SIGUSR2) X(SIGTERM) X(SIGCHLD)       \
    X(SFD_CLOEXEC) X(SFD_NONBLOCK) X(FUTEX_WAIT) X(FUTEX_WAKE)              \
    X(FUTEX_PRIVATE_FLAG) X(MS_RDONLY) X(MS_NOSUID) X(MS_NODEV)             \
    X(MS_NOEXEC) X(MS_REMOUNT) X(MS_BIND) X(MS_REC) X(MS_PRIVATE)           \
    X(MS_SLAVE) X(CLONE_NEWNS) X(CLONE_NEWUTS) X(CLONE_NEWIPC)              \
    X(CLONE_NEWUSER) X(CLONE_NEWPID) X(CLONE_NEWNET)                        \
    /* <lightc/syscall.h>: O_EXCL, and renameat2's flags, which             \
     * <linux/fs.h> gives */                                                \
    X(O_EXCL) X(RENAME_NOREPLACE) X(RENAME_EXCHANGE) X(RENAME_WHITEOUT)     \
    /* <lightc/syscall.h>: the other open flags, O_LARGEFILE and O_TMPFILE  \
     * per arch, the modes, the other *at flags, fcntl's commands, record   \
     * locks and seals, flock's operations, memfd_create's flags, mount's   \
     * access-time flags and the cgroup filesystems' magic numbers          \
     * (<asm/fcntl.h>, <linux/fcntl.h>, <linux/stat.h>, <linux/memfd.h>,    \
     * <linux/mount.h>, <linux/magic.h>) */                                 \
    X(O_ACCMODE) X(O_NOCTTY) X(O_DSYNC) X(O_NOATIME) X(O_PATH) X(O_SYNC)    \
    X(O_TMPFILE) X(O_LARGEFILE)                                             \
    X(S_IFMT) X(S_IFSOCK) X(S_IFLNK) X(S_IFREG) X(S_IFBLK) X(S_IFDIR)       \
    X(S_IFCHR) X(S_IFIFO) X(S_ISUID) X(S_ISGID) X(S_ISVTX) X(S_IRWXU)       \
    X(S_IRUSR) X(S_IWUSR) X(S_IXUSR) X(S_IRWXG) X(S_IRGRP) X(S_IWGRP)       \
    X(S_IXGRP) X(S_IRWXO) X(S_IROTH) X(S_IWOTH) X(S_IXOTH)                  \
    X(AT_SYMLINK_FOLLOW) X(AT_NO_AUTOMOUNT) X(AT_EMPTY_PATH)                \
    X(AT_STATX_SYNC_TYPE) X(AT_STATX_SYNC_AS_STAT) X(AT_STATX_FORCE_SYNC)   \
    X(AT_STATX_DONT_SYNC) X(AT_RECURSIVE)                                   \
    X(F_DUPFD) X(F_GETFD) X(F_SETFD) X(F_GETFL) X(F_SETFL)                  \
    X(F_DUPFD_CLOEXEC) X(F_SETPIPE_SZ) X(F_GETPIPE_SZ) X(F_ADD_SEALS)       \
    X(F_GET_SEALS) X(FD_CLOEXEC) X(F_GETLK) X(F_SETLK) X(F_SETLKW)          \
    X(F_OFD_GETLK) X(F_OFD_SETLK) X(F_OFD_SETLKW) X(F_RDLCK) X(F_WRLCK)     \
    X(F_UNLCK) X(F_SEAL_SEAL) X(F_SEAL_SHRINK) X(F_SEAL_GROW)               \
    X(F_SEAL_WRITE) X(F_SEAL_FUTURE_WRITE) X(F_SEAL_EXEC)                   \
    X(LOCK_SH) X(LOCK_EX) X(LOCK_NB) X(LOCK_UN)                             \
    X(MFD_CLOEXEC) X(MFD_ALLOW_SEALING) X(MFD_HUGETLB) X(MFD_NOEXEC_SEAL)   \
    X(MFD_EXEC) X(MS_NOATIME) X(MS_NODIRATIME) X(MS_RELATIME)               \
    X(MS_STRICTATIME) X(CGROUP_SUPER_MAGIC) X(CGROUP2_SUPER_MAGIC)          \
    /* <lightc/syscall.h>: the flags of eventfd2, timerfd_create,           \
     * timerfd_settime and sigaltstack */                                   \
    X(EFD_SEMAPHORE) X(EFD_CLOEXEC) X(EFD_NONBLOCK) X(TFD_CLOEXEC)          \
    X(TFD_NONBLOCK) X(TFD_TIMER_ABSTIME) X(TFD_TIMER_CANCEL_ON_SET)         \
    X(SS_ONSTACK) X(SS_DISABLE)                                             \
    /* <lightc/syscall.h>: pidfd_open's flag, waitid's idtypes and          \
     * options (<linux/pidfd.h>, <linux/wait.h>), and the si_codes of a     \
     * child's siginfo and of a queued signal (<asm/siginfo.h>) */          \
    X(PIDFD_NONBLOCK) X(P_ALL) X(P_PID) X(P_PGID) X(P_PIDFD) X(WSTOPPED)    \
    X(WEXITED) X(WCONTINUED) X(WNOWAIT) X(CLD_EXITED) X(CLD_KILLED)         \
    X(CLD_DUMPED) X(CLD_TRAPPED) X(CLD_STOPPED) X(CLD_CONTINUED)            \
    X(SI_QUEUE)                                                             \
    /* <lightc/syscall.h>: ppoll's events (<linux/poll.h>) */               \
    X(POLLIN) X(POLLPRI) X(POLLOUT) X(POLLERR) X(POLLHUP) X(POLLNVAL)       \
    X(POLLRDHUP)                                                            \
    /* <lightc/syscall.h>: the capabilities (<linux/capability.h>), the     \
     * privilege options of prctl (<linux/prctl.h>) and the seccomp modes   \
     * PR_SET_SECCOMP takes (<linux/seccomp.h>). UAPI headers of a Linux   \
     * that adds a capability fail CAP_LAST_CAP's check: name the new one,  \
     * and make CAP_LAST_CAP that */                                        \
    X(CAP_CHOWN) X(CAP_DAC_OVERRIDE) X(CAP_DAC_READ_SEARCH) X(CAP_FOWNER)   \
    X(CAP_FSETID) X(CAP_KILL) X(CAP_SETGID) X(CAP_SETUID) X(CAP_SETPCAP)    \
    X(CAP_LINUX_IMMUTABLE) X(CAP_NET_BIND_SERVICE) X(CAP_NET_BROADCAST)     \
    X(CAP_NET_ADMIN) X(CAP_NET_RAW) X(CAP_IPC_LOCK) X(CAP_IPC_OWNER)        \
    X(CAP_SYS_MODULE) X(CAP_SYS_RAWIO) X(CAP_SYS_CHROOT) X(CAP_SYS_PTRACE)  \
    X(CAP_SYS_PACCT) X(CAP_SYS_ADMIN) X(CAP_SYS_BOOT) X(CAP_SYS_NICE)       \
    X(CAP_SYS_RESOURCE) X(CAP_SYS_TIME) X(CAP_SYS_TTY_CONFIG) X(CAP_MKNOD)  \
    X(CAP_LEASE) X(CAP_AUDIT_WRITE) X(CAP_AUDIT_CONTROL) X(CAP_SETFCAP)     \
    X(CAP_MAC_OVERRIDE) X(CAP_MAC_ADMIN) X(CAP_SYSLOG) X(CAP_WAKE_ALARM)    \
    X(CAP_BLOCK_SUSPEND) X(CAP_AUDIT_READ) X(CAP_PERFMON) X(CAP_BPF)        \
    X(CAP_CHECKPOINT_RESTORE) X(CAP_LAST_CAP)                               \
    X(PR_GET_DUMPABLE) X(PR_SET_DUMPABLE) X(PR_GET_KEEPCAPS)                \
    X(PR_SET_KEEPCAPS) X(PR_SET_NAME) X(PR_GET_NAME) X(PR_GET_SECCOMP)      \
    X(PR_SET_SECCOMP) X(PR_CAPBSET_READ) X(PR_CAPBSET_DROP)                 \
    X(PR_SET_NO_NEW_PRIVS) X(PR_GET_NO_NEW_PRIVS) X(PR_CAP_AMBIENT)         \
    X(PR_CAP_AMBIENT_IS_SET) X(PR_CAP_AMBIENT_RAISE) X(PR_CAP_AMBIENT_LOWER) \
    X(PR_CAP_AMBIENT_CLEAR_ALL) X(SECCOMP_MODE_DISABLED)                    \
    X(SECCOMP_MODE_STRICT) X(SECCOMP_MODE_FILTER)                           \
    /* <lightc/syscall.h>: the terminal requests, the bits of the modes     \
     * that a raw mode changes, two control character indexes and their     \
     * count (<asm-generic/ioctls.h>, <asm-generic/termbits-common.h>,      \
     * <asm-generic/termbits.h>, which x86_64 and aarch64 both use) */      \
    X(TCGETS) X(TCSETS) X(TIOCSCTTY) X(TIOCGWINSZ) X(TIOCSWINSZ)            \
    X(TIOCSPTLCK) X(TIOCGPTPEER) X(IGNBRK) X(BRKINT) X(PARMRK) X(ISTRIP)    \
    X(INLCR) X(IGNCR) X(ICRNL) X(IXON) X(OPOST) X(CSIZE) X(CS8) X(PARENB)   \
    X(ISIG) X(ICANON) X(ECHO) X(ECHONL) X(IEXTEN) X(VTIME) X(VMIN) X(NCCS)  \
    /* <lightc/netlink.h>: route netlink's protocol, message types, flags   \
     * and attributes (<linux/netlink.h>, <linux/rtnetlink.h>,              \
     * <linux/if_link.h>, <linux/if_addr.h>, <linux/veth.h>), and an        \
     * interface's flags and their requests (<linux/if.h>,                  \
     * <linux/sockios.h>) */                                                \
    X(NETLINK_ROUTE) X(NLMSG_NOOP) X(NLMSG_ERROR) X(NLMSG_DONE)             \
    X(NLMSG_OVERRUN) X(NLMSG_MIN_TYPE) X(NLM_F_REQUEST) X(NLM_F_MULTI)      \
    X(NLM_F_ACK) X(NLM_F_ECHO) X(NLM_F_DUMP_INTR) X(NLM_F_DUMP_FILTERED)    \
    X(NLM_F_ROOT) X(NLM_F_MATCH) X(NLM_F_ATOMIC) X(NLM_F_DUMP)              \
    X(NLM_F_REPLACE) X(NLM_F_EXCL) X(NLM_F_CREATE) X(NLM_F_APPEND)          \
    X(NLM_F_NONREC) X(NLM_F_BULK) X(NLM_F_CAPPED) X(NLM_F_ACK_TLVS)         \
    X(NLA_F_NESTED) X(NLA_F_NET_BYTEORDER) X(NLA_TYPE_MASK) X(RTM_NEWLINK)  \
    X(RTM_DELLINK) X(RTM_GETLINK) X(RTM_SETLINK) X(RTM_NEWADDR)             \
    X(RTM_DELADDR) X(RTM_GETADDR) X(RTM_NEWROUTE) X(RTM_DELROUTE)           \
    X(RTM_GETROUTE) X(IFLA_UNSPEC) X(IFLA_ADDRESS) X(IFLA_BROADCAST)        \
    X(IFLA_IFNAME) X(IFLA_MTU) X(IFLA_LINK) X(IFLA_QDISC) X(IFLA_STATS)     \
    X(IFLA_MASTER) X(IFLA_TXQLEN) X(IFLA_OPERSTATE) X(IFLA_LINKMODE)        \
    X(IFLA_LINKINFO) X(IFLA_NET_NS_PID) X(IFLA_IFALIAS) X(IFLA_STATS64)     \
    X(IFLA_AF_SPEC) X(IFLA_GROUP) X(IFLA_NET_NS_FD) X(IFLA_EXT_MASK)        \
    X(IFLA_PROMISCUITY) X(IFLA_NUM_TX_QUEUES) X(IFLA_NUM_RX_QUEUES)         \
    X(IFLA_CARRIER) X(IFLA_LINK_NETNSID) X(IFLA_MIN_MTU) X(IFLA_MAX_MTU)    \
    X(IFLA_ALT_IFNAME) X(IFLA_PERM_ADDRESS) X(IFLA_INFO_UNSPEC)             \
    X(IFLA_INFO_KIND) X(IFLA_INFO_DATA) X(IFLA_INFO_XSTATS)                 \
    X(IFLA_INFO_SLAVE_KIND) X(IFLA_INFO_SLAVE_DATA) X(IFLA_BRPORT_ISOLATED) \
    X(VETH_INFO_UNSPEC) X(VETH_INFO_PEER) X(IFA_UNSPEC) X(IFA_ADDRESS)      \
    X(IFA_LOCAL) X(IFA_LABEL) X(IFA_BROADCAST) X(IFA_ANYCAST)               \
    X(IFA_CACHEINFO) X(IFA_MULTICAST) X(IFA_FLAGS) X(IFA_RT_PRIORITY)       \
    X(RTA_UNSPEC) X(RTA_DST) X(RTA_SRC) X(RTA_IIF) X(RTA_OIF)               \
    X(RTA_GATEWAY) X(RTA_PRIORITY) X(RTA_PREFSRC) X(RTA_METRICS)            \
    X(RTA_MULTIPATH) X(RTA_FLOW) X(RTA_CACHEINFO) X(RTA_TABLE) X(RTA_MARK)  \
    X(RTA_PREF) X(RT_TABLE_UNSPEC) X(RT_TABLE_COMPAT) X(RT_TABLE_DEFAULT)   \
    X(RT_TABLE_MAIN) X(RT_TABLE_LOCAL) X(RT_SCOPE_UNIVERSE)                 \
    X(RT_SCOPE_SITE) X(RT_SCOPE_LINK) X(RT_SCOPE_HOST) X(RT_SCOPE_NOWHERE)  \
    X(RTPROT_UNSPEC) X(RTPROT_REDIRECT) X(RTPROT_KERNEL) X(RTPROT_BOOT)     \
    X(RTPROT_STATIC) X(RTN_UNSPEC) X(RTN_UNICAST) X(RTN_LOCAL)              \
    X(RTN_BROADCAST) X(RTN_ANYCAST) X(RTN_MULTICAST) X(RTN_BLACKHOLE)       \
    X(RTN_UNREACHABLE) X(RTN_PROHIBIT) X(RTN_THROW) X(RTN_NAT)              \
    X(RTN_XRESOLVE) X(IFF_UP) X(IFF_BROADCAST) X(IFF_LOOPBACK)              \
    X(IFF_POINTOPOINT) X(IFF_RUNNING) X(IFF_NOARP) X(IFF_PROMISC)           \
    X(IFF_ALLMULTI) X(IFF_MULTICAST) X(IFF_LOWER_UP) X(IFNAMSIZ)            \
    X(SIOCGIFFLAGS) X(SIOCSIFFLAGS)                                         \
    /* <lightc/syscall.h>: openat2's resolve flags (<linux/openat2.h>) */   \
    X(RESOLVE_NO_XDEV) X(RESOLVE_NO_MAGICLINKS) X(RESOLVE_NO_SYMLINKS)      \
    X(RESOLVE_BENEATH) X(RESOLVE_IN_ROOT) X(RESOLVE_CACHED)                 \
    /* <lightc/syscall.h>: the cgroup and time namespaces' clone flags      \
     * (<linux/sched.h>), and the mount API's flags, attributes and         \
     * struct size (<linux/mount.h>) */                                     \
    X(CLONE_NEWCGROUP) X(CLONE_NEWTIME)                                     \
    X(OPEN_TREE_CLONE) X(OPEN_TREE_CLOEXEC) X(MOVE_MOUNT_F_SYMLINKS)        \
    X(MOVE_MOUNT_F_AUTOMOUNTS) X(MOVE_MOUNT_F_EMPTY_PATH)                   \
    X(MOVE_MOUNT_T_SYMLINKS) X(MOVE_MOUNT_T_AUTOMOUNTS)                     \
    X(MOVE_MOUNT_T_EMPTY_PATH) X(MOUNT_ATTR_RDONLY) X(MOUNT_ATTR_NOSUID)    \
    X(MOUNT_ATTR_NODEV) X(MOUNT_ATTR_NOEXEC) X(MOUNT_ATTR__ATIME)           \
    X(MOUNT_ATTR_RELATIME) X(MOUNT_ATTR_NOATIME) X(MOUNT_ATTR_STRICTATIME)  \
    X(MOUNT_ATTR_NODIRATIME) X(MOUNT_ATTR_IDMAP) X(MOUNT_ATTR_NOSYMFOLLOW)  \
    X(MOUNT_ATTR_SIZE_VER0)                                                 \
    /* <lightc/syscall.h>: madvise's MADV_WILLNEED (<linux/mman.h>), for    \
     * lc_file_map */                                                       \
    X(MADV_WILLNEED)                                                        \
    /* <lightc/syscall.h>: fsetxattr's flags (<linux/xattr.h>), and the     \
     * limits of an extended attribute's name, value and list               \
     * (<linux/limits.h>) */                                                \
    X(XATTR_CREATE) X(XATTR_REPLACE) X(XATTR_NAME_MAX) X(XATTR_SIZE_MAX)    \
    X(XATTR_LIST_MAX)                                                       \
    /* <lightc/syscall.h>: bpf's commands, the type and attach type of a    \
     * device program, its attach flags, the size of its name and the bits  \
     * of its context (<linux/bpf.h>), and the classes, sizes, modes,       \
     * operations and sources of an eBPF instruction (<linux/bpf_common.h>, \
     * <linux/bpf.h>). BPF_PROG_LOAD, BPF_PROG_ATTACH,                      \
     * BPF_PROG_TYPE_CGROUP_DEVICE, BPF_CGROUP_DEVICE and BPF_DEVCG_* are   \
     * enum constants of the UAPI, as IORING_OP_* are */                    \
    X(BPF_PROG_LOAD) X(BPF_PROG_ATTACH) X(BPF_PROG_TYPE_CGROUP_DEVICE)      \
    X(BPF_CGROUP_DEVICE) X(BPF_OBJ_NAME_LEN) X(BPF_F_ALLOW_OVERRIDE)        \
    X(BPF_F_ALLOW_MULTI) X(BPF_DEVCG_ACC_MKNOD) X(BPF_DEVCG_ACC_READ)       \
    X(BPF_DEVCG_ACC_WRITE) X(BPF_DEVCG_DEV_BLOCK) X(BPF_DEVCG_DEV_CHAR)     \
    X(BPF_LD) X(BPF_LDX) X(BPF_ST) X(BPF_STX) X(BPF_ALU) X(BPF_JMP)         \
    X(BPF_JMP32) X(BPF_ALU64) X(BPF_W) X(BPF_H) X(BPF_B) X(BPF_DW)          \
    X(BPF_IMM) X(BPF_ABS) X(BPF_IND) X(BPF_MEM) X(BPF_ADD) X(BPF_SUB)       \
    X(BPF_MUL) X(BPF_DIV) X(BPF_OR) X(BPF_AND) X(BPF_LSH) X(BPF_RSH)        \
    X(BPF_NEG) X(BPF_MOD) X(BPF_XOR) X(BPF_MOV) X(BPF_ARSH) X(BPF_END)      \
    X(BPF_TO_LE) X(BPF_TO_BE) X(BPF_JA) X(BPF_JEQ) X(BPF_JGT) X(BPF_JGE)    \
    X(BPF_JSET) X(BPF_JNE) X(BPF_JSGT) X(BPF_JSGE) X(BPF_CALL) X(BPF_EXIT)  \
    X(BPF_JLT) X(BPF_JLE) X(BPF_JSLT) X(BPF_JSLE) X(BPF_K) X(BPF_X)         \
    /* src/kernel.h */                                                      \
    X(IORING_OFF_SQ_RING) X(IORING_OFF_CQ_RING) X(IORING_OFF_SQES)          \
    X(IORING_OP_TIMEOUT) X(IORING_OP_ACCEPT) X(IORING_OP_READ)              \
    X(IORING_OP_WRITE) X(IORING_ENTER_GETEVENTS) X(IORING_FEAT_SINGLE_MMAP) \
    X(IORING_FEAT_NODROP) X(IORING_SQ_CQ_OVERFLOW) X(IORING_OP_SEND)        \
    X(IORING_OP_RECV)                                                       \
    X(IORING_OP_ASYNC_CANCEL)                                               \
    X(MAP_POPULATE) X(CLONE_VM) X(CLONE_FS) X(CLONE_FILES) X(CLONE_SIGHAND) \
    X(CLONE_THREAD) X(CLONE_SYSVSEM) X(CLONE_PARENT_SETTID)                 \
    X(CLONE_CHILD_CLEARTID) X(CLONE_SETTLS) X(SA_RESTORER) X(ELFMAG0)       \
    X(CLONE_VFORK)                                                          \
    /* <lightc/syscall.h>: close_range's flags (<linux/close_range.h>);     \
     * src/kernel.h: the clone flag and the limit lc_process_spawn and      \
     * lc_close_range use (<linux/sched.h>, <asm/resource.h>) */            \
    X(CLOSE_RANGE_UNSHARE) X(CLOSE_RANGE_CLOEXEC) X(CLONE_PIDFD)            \
    X(RLIMIT_NOFILE)                                                        \
    X(ELFMAG1) X(ELFMAG2) X(ELFMAG3) X(ELFCLASS64) X(ELFDATA2LSB) X(ET_DYN) \
    X(EM_X86_64) X(EM_AARCH64) X(PT_NULL) X(PT_LOAD) X(PT_DYNAMIC) X(PF_X)  \
    X(PF_W) X(PF_R) X(DT_NULL) X(DT_NEEDED) X(DT_HASH) X(DT_STRTAB)         \
    X(DT_SYMTAB) X(DT_RELA) X(DT_RELASZ) X(DT_RELAENT) X(DT_STRSZ)          \
    X(DT_SYMENT) X(DT_INIT) X(DT_FINI) X(DT_RELACOUNT) X(STB_GLOBAL)        \
    X(STB_WEAK) X(STT_FUNC) X(STT_OBJECT) X(SHN_UNDEF)                      \
    X(PT_TLS) X(PT_GNU_RELRO) X(DT_PLTRELSZ) X(DT_PLTREL) X(DT_JMPREL)      \
    /* src/kernel.h: a DT_REL table's tags, on which lc_start_relocate      \
     * stops */                                                             \
    X(DT_REL) X(DT_RELSZ) X(DT_RELENT)                                      \
    /* src/kernel.h: SA_SIGINFO and siginfo_t's codes, for signal.c */      \
    X(SA_SIGINFO) X(SIGPOLL) X(SI_USER) X(SI_KERNEL) X(SI_TIMER)            \
    X(SI_SIGIO) X(NSIGILL) X(NSIGFPE) X(NSIGSEGV) X(NSIGBUS) X(NSIGTRAP)    \
    X(NSIGCHLD) X(NSIGPOLL) X(NSIGSYS) X(BUS_MCEERR_AR) X(BUS_MCEERR_AO)    \
    /* src/kernel.h: the signals whose default action ends no process,      \
     * which lc_exit_by_signal does not send */                             \
    X(SIGCONT) X(SIGSTOP) X(SIGTSTP) X(SIGTTIN) X(SIGTTOU) X(SIGURG)        \
    X(SIGWINCH)                                                             \
    /* src/kernel.h: the sigaction flags of the crash trampoline of         \
     * lc_on_crash */                                                       \
    X(SA_ONSTACK) X(SA_NODEFER) X(SA_RESETHAND)                             \
    X(STT_TLS) X(SHN_ABS) X(DT_VERSYM)

/* The same, on x86_64 only: aarch64 has no arch_prctl. */
#define UAPI_CONSTANTS_X86_64(X)                                            \
    /* src/kernel.h */                                                      \
    X(ARCH_SET_FS)

/*
 * X(lightc's name, the UAPI's): macros with the value of a UAPI macro of
 * another name, or of an expression of UAPI values. getdents64 gives a
 * file's type as the kernel's S_DT(mode), bits 12 to 15 of its mode
 * (include/linux/fs_types.h), so each LC_DT_* is an S_IF* shifted right
 * by 12. The kernel's include/linux/net.h, which is not UAPI, defines
 * SOCK_CLOEXEC as O_CLOEXEC and SOCK_NONBLOCK as O_NONBLOCK.
 */
#define UAPI_RENAMED(X)                                                     \
    /* <lightc/syscall.h> */                                                \
    X(LC_SIG_BLOCK, SIG_BLOCK) X(LC_SIG_UNBLOCK, SIG_UNBLOCK)               \
    X(LC_SIG_SETMASK, SIG_SETMASK) X(LC_CLOCK_REALTIME, CLOCK_REALTIME)     \
    X(LC_CLOCK_MONOTONIC, CLOCK_MONOTONIC) X(LC_TIMER_ABSTIME, TIMER_ABSTIME) \
    /* <lightc/syscall.h>: the clock that goes on through a suspend */      \
    X(LC_CLOCK_BOOTTIME, CLOCK_BOOTTIME)                                    \
    /* <lightc/syscall.h>: getrandom's flags */                             \
    X(LC_GRND_NONBLOCK, GRND_NONBLOCK) X(LC_GRND_INSECURE, GRND_INSECURE)   \
    /* <lightc/signal.h> */                                                 \
    X(LC_SIGINT, SIGINT) X(LC_SIGQUIT, SIGQUIT) X(LC_SIGABRT, SIGABRT)      \
    X(LC_SIGBUS, SIGBUS) X(LC_SIGSEGV, SIGSEGV) X(LC_SIGPIPE, SIGPIPE)      \
    X(LC_SIGALRM, SIGALRM) X(LC_SIGTERM, SIGTERM)                           \
    X(LC_SIGHUP, SIGHUP) X(LC_SIGILL, SIGILL) X(LC_SIGTRAP, SIGTRAP)        \
    X(LC_SIGFPE, SIGFPE) X(LC_SIGUSR1, SIGUSR1) X(LC_SIGSYS, SIGSYS)        \
    /* <lightc/signal.h>: the other standard signals, from x86_64's         \
     * <asm/signal.h> and arm64's <asm-generic/signal.h>, so each is        \
     * checked on both arches */                                            \
    X(LC_SIGKILL, SIGKILL) X(LC_SIGUSR2, SIGUSR2) X(LC_SIGSTKFLT, SIGSTKFLT) \
    X(LC_SIGCHLD, SIGCHLD) X(LC_SIGCONT, SIGCONT) X(LC_SIGSTOP, SIGSTOP)    \
    X(LC_SIGTSTP, SIGTSTP) X(LC_SIGTTIN, SIGTTIN) X(LC_SIGTTOU, SIGTTOU)    \
    X(LC_SIGURG, SIGURG) X(LC_SIGXCPU, SIGXCPU) X(LC_SIGXFSZ, SIGXFSZ)      \
    X(LC_SIGVTALRM, SIGVTALRM) X(LC_SIGPROF, SIGPROF)                       \
    X(LC_SIGWINCH, SIGWINCH) X(LC_SIGIO, SIGIO) X(LC_SIGPWR, SIGPWR)        \
    /* <lightc/syscall.h>: capget's and capset's version 3, the kernel's    \
     * _LINUX_CAPABILITY_VERSION_3, and its count of lc_cap_data */         \
    X(LC_CAPABILITY_VERSION_3, _LINUX_CAPABILITY_VERSION_3)                 \
    X(LC_CAPABILITY_U32S_3, _LINUX_CAPABILITY_U32S_3)                       \
    X(LC_SIGNAL_RESTART, SA_RESTART)                                        \
    /* LC_SIGNAL_MAX is the kernel's _NSIG, which x86_64's UAPI headers do  \
     * not define: each bit of sigset_t is one signal. */                   \
    X(LC_SIGNAL_MAX, sizeof(sigset_t) * 8)                                  \
    /* <lightc/signal.h>, <lightc/time.h> and <lightc/event.h>: the flags   \
     * of the descriptors, by the kernel's names */                         \
    X(LC_SIGNAL_FD_NONBLOCK, SFD_NONBLOCK)                                  \
    X(LC_TIMER_FD_NONBLOCK, TFD_NONBLOCK)                                   \
    X(LC_TIMER_FD_ABSOLUTE, TFD_TIMER_ABSTIME)                              \
    X(LC_EVENT_FD_NONBLOCK, EFD_NONBLOCK)                                   \
    X(LC_EVENT_FD_SEMAPHORE, EFD_SEMAPHORE)                                 \
    /* <lightc/process.h>: lc_pidfd_open's flag and the wait flags */       \
    X(LC_PIDFD_NONBLOCK, PIDFD_NONBLOCK) X(LC_WAIT_NOHANG, WNOHANG)         \
    X(LC_WAIT_STOPPED, WSTOPPED) X(LC_WAIT_CONTINUED, WCONTINUED)           \
    X(LC_WAIT_NOWAIT, WNOWAIT)                                              \
    /* <lightc/process.h>: the flags of lc_close_range and                  \
     * lc_close_all_except */                                               \
    X(LC_CLOSE_RANGE_UNSHARE, CLOSE_RANGE_UNSHARE)                          \
    X(LC_CLOSE_RANGE_CLOEXEC, CLOSE_RANGE_CLOEXEC)                          \
    /* <lightc/event.h>: lc_poll's and lc_wait_fd's events */               \
    X(LC_POLLIN, POLLIN) X(LC_POLLPRI, POLLPRI) X(LC_POLLOUT, POLLOUT)      \
    X(LC_POLLERR, POLLERR) X(LC_POLLHUP, POLLHUP) X(LC_POLLNVAL, POLLNVAL)  \
    X(LC_POLLRDHUP, POLLRDHUP)                                              \
    /* <lightc/socket.h> */                                                 \
    X(LC_IPPROTO_TCP, IPPROTO_TCP) X(LC_IPPROTO_UDP, IPPROTO_UDP)           \
    X(LC_SOL_SOCKET, SOL_SOCKET) X(LC_SO_REUSEADDR, SO_REUSEADDR)           \
    X(LC_SO_REUSEPORT, SO_REUSEPORT) X(LC_INADDR_ANY, INADDR_ANY)           \
    X(LC_INADDR_LOOPBACK, INADDR_LOOPBACK) X(LC_SO_ERROR, SO_ERROR)         \
    X(LC_SOCK_NONBLOCK, O_NONBLOCK)                                         \
    /* <lightc/io.h> */                                                     \
    X(LC_DT_DIR, S_IFDIR >> 12) X(LC_DT_REG, S_IFREG >> 12)                 \
    X(LC_DT_LNK, S_IFLNK >> 12)                                             \
    X(LC_DT_FIFO, S_IFIFO >> 12) X(LC_DT_CHR, S_IFCHR >> 12)                \
    X(LC_DT_BLK, S_IFBLK >> 12) X(LC_DT_SOCK, S_IFSOCK >> 12)               \
    X(LC_STATX_TYPE, STATX_TYPE) X(LC_STATX_MODE, STATX_MODE)               \
    X(LC_STATX_NLINK, STATX_NLINK) X(LC_STATX_UID, STATX_UID)               \
    X(LC_STATX_GID, STATX_GID) X(LC_STATX_ATIME, STATX_ATIME)               \
    X(LC_STATX_MTIME, STATX_MTIME) X(LC_STATX_CTIME, STATX_CTIME)           \
    X(LC_STATX_INO, STATX_INO) X(LC_STATX_SIZE, STATX_SIZE)                 \
    X(LC_STATX_BLOCKS, STATX_BLOCKS)                                        \
    X(LC_STATX_BASIC_STATS, STATX_BASIC_STATS)                              \
    X(LC_STATX_MNT_ID, STATX_MNT_ID)                                        \
    X(LC_STATX_ATTR_COMPRESSED, STATX_ATTR_COMPRESSED)                      \
    X(LC_STATX_ATTR_IMMUTABLE, STATX_ATTR_IMMUTABLE)                        \
    X(LC_STATX_ATTR_APPEND, STATX_ATTR_APPEND)                              \
    X(LC_STATX_ATTR_NODUMP, STATX_ATTR_NODUMP)                              \
    X(LC_STATX_ATTR_ENCRYPTED, STATX_ATTR_ENCRYPTED)                        \
    X(LC_STATX_ATTR_AUTOMOUNT, STATX_ATTR_AUTOMOUNT)                        \
    X(LC_STATX_ATTR_MOUNT_ROOT, STATX_ATTR_MOUNT_ROOT)                      \
    X(LC_STATX_ATTR_VERITY, STATX_ATTR_VERITY)                              \
    X(LC_STATX_ATTR_DAX, STATX_ATTR_DAX)                                    \
    /* <lightc/memory.h> */                                                 \
    X(LC_AT_NULL, AT_NULL) X(LC_AT_EXECFD, AT_EXECFD)                       \
    X(LC_AT_PHDR, AT_PHDR) X(LC_AT_PHENT, AT_PHENT)                         \
    X(LC_AT_PHNUM, AT_PHNUM) X(LC_AT_PAGESZ, AT_PAGESZ)                     \
    X(LC_AT_BASE, AT_BASE) X(LC_AT_FLAGS, AT_FLAGS)                         \
    X(LC_AT_ENTRY, AT_ENTRY) X(LC_AT_UID, AT_UID) X(LC_AT_EUID, AT_EUID)    \
    X(LC_AT_GID, AT_GID) X(LC_AT_EGID, AT_EGID)                             \
    X(LC_AT_PLATFORM, AT_PLATFORM) X(LC_AT_HWCAP, AT_HWCAP)                 \
    X(LC_AT_CLKTCK, AT_CLKTCK) X(LC_AT_SECURE, AT_SECURE)                   \
    X(LC_AT_RANDOM, AT_RANDOM) X(LC_AT_HWCAP2, AT_HWCAP2)                   \
    X(LC_AT_RSEQ_FEATURE_SIZE, AT_RSEQ_FEATURE_SIZE)                        \
    X(LC_AT_RSEQ_ALIGN, AT_RSEQ_ALIGN) X(LC_AT_EXECFN, AT_EXECFN)           \
    X(LC_AT_SYSINFO_EHDR, AT_SYSINFO_EHDR)                                  \
    X(LC_AT_MINSIGSTKSZ, AT_MINSIGSTKSZ)                                    \
    /* src/kernel.h */                                                      \
    X(SOCK_CLOEXEC, O_CLOEXEC)                                              \
    /* src/lightio_kernel.h: lightio's own copies of the io_uring opcodes   \
     * it submits, enum constants of <linux/io_uring.h>, and of accept4's   \
     * SOCK_CLOEXEC */                                                      \
    X(LIO_IORING_OP_TIMEOUT, IORING_OP_TIMEOUT)                             \
    X(LIO_IORING_OP_ACCEPT, IORING_OP_ACCEPT)                               \
    X(LIO_IORING_OP_ASYNC_CANCEL, IORING_OP_ASYNC_CANCEL)                   \
    X(LIO_SOCK_CLOEXEC, O_CLOEXEC)

/*
 * X(name, probe): function-like macros of the UAPI, which must give the
 * UAPI's result for the probe. Each probe has the fields of st_info or
 * r_info differ, and the bits on both sides of each edge of a field set,
 * so a mask or a shift one bit off, or the two macros of a pair swapped,
 * changes the result.
 */
#define UAPI_FUNCTIONS(X)                                                   \
    /* <lightc/syscall.h>: a capability's element and bit in an array of    \
     * lc_cap_data. 55 is in the second element, at bit 23: a shift one    \
     * bit off gives 3 or 0, a mask one bit narrower bit 7, and one wider   \
     * a shift past 31, which does not compile */                           \
    X(CAP_TO_INDEX, 55) X(CAP_TO_MASK, 55)                                  \
    /* <lightc/syscall.h>: the fields of an eBPF opcode. Each takes its     \
     * bits of 0xff, all of them set, so a mask one bit off gives another   \
     * result */                                                            \
    X(BPF_CLASS, 0xff) X(BPF_SIZE, 0xff) X(BPF_MODE, 0xff) X(BPF_OP, 0xff)  \
    X(BPF_SRC, 0xff)                                                        \
    /* src/kernel.h */                                                      \
    X(ELF64_ST_BIND, 0x9d) X(ELF64_ST_TYPE, 0x9d)                           \
    X(ELF64_R_SYM, 0x9234567987654321) X(ELF64_R_TYPE, 0x9234567987654321)

/*
 * Kernel values that no UAPI header can check, so nothing checks them at
 * compile time:
 *
 *   STDIN, STDOUT, STDERR  the descriptors every process starts with: no
 *                          header of the kernel names them.
 *   MAP_FAILED, SIG_DFL, SIG_IGN
 *                          pointers, which no constant expression can
 *                          compare. MAP_FAILED is libc's ((void *)-1),
 *                          which lc_kernel_map_memory returns for an error;
 *                          SIG_DFL and SIG_IGN are handlers 0 and 1, as in
 *                          asm-generic/signal-defs.h.
 *   MNT_DETACH             in the kernel's include/linux/fs.h, which is not
 *                          UAPI.
 *   F_OK, R_OK, W_OK, X_OK faccessat2's modes, which only libc's <unistd.h>
 *                          names.
 *   UTIME_NOW, UTIME_OMIT  in the kernel's include/linux/stat.h, which is
 *                          not UAPI. test_syscall's test_utimensat checks
 *                          that the kernel takes each as it should.
 *   ST_*                   lc_statfs's flags, in the kernel's
 *                          include/linux/statfs.h, which is not UAPI.
 *                          test_syscall's test_statfs_flags_of_mounts
 *                          checks the bits of mounts made with each MS_
 *                          flag that sets one.
 *   LC_AF_*, LC_SOCK_*, LC_SHUT_*, MSG_NOSIGNAL
 *                          in the kernel's include/linux/socket.h and
 *                          include/linux/net.h, which are not UAPI.
 *   LC_DT_UNKNOWN          the d_type of a file whose type getdents64
 *                          does not know: 0 in the kernel's
 *                          include/linux/fs_types.h, which is not UAPI.
 *   LC_USERNS_MAP_MAX_LINES
 *                          the most lines of a uid or gid map, the kernel's
 *                          UID_GID_MAP_MAX_EXTENTS, 340 since Linux 4.15,
 *                          in include/linux/user_namespace.h, which is not
 *                          UAPI. test_userns checks it against the kernel.
 *   DT_INIT_ARRAY, DT_FINI_ARRAY, DT_INIT_ARRAYSZ, DT_FINI_ARRAYSZ,
 *   DT_RELRSZ, DT_RELR, DT_RELRENT, DT_FLAGS, DF_STATIC_TLS, DT_GNU_HASH,
 *   STT_GNU_IFUNC, R_X86_64_*, R_AARCH64_*
 *                          ELF values that <linux/elf.h> leaves out: the
 *                          first nine are the ELF gABI's, DT_GNU_HASH and
 *                          STT_GNU_IFUNC are GNU's, and the relocation
 *                          types are each arch's psABI's, in the kernel's
 *                          arch/x86 and arch/arm64 asm/elf.h, which are not
 *                          UAPI.
 */
#define NO_UAPI_CHECK(X)                                                    \
    /* <lightc/syscall.h> */                                                \
    X(STDIN) X(STDOUT) X(STDERR) X(MAP_FAILED) X(SIG_DFL) X(SIG_IGN)        \
    X(MNT_DETACH) X(F_OK) X(R_OK) X(W_OK) X(X_OK)                           \
    X(UTIME_NOW) X(UTIME_OMIT) X(ST_RDONLY) X(ST_NOSUID) X(ST_NODEV)        \
    X(ST_NOEXEC) X(ST_SYNCHRONOUS) X(ST_VALID) X(ST_MANDLOCK) X(ST_NOATIME) \
    X(ST_NODIRATIME) X(ST_RELATIME) X(ST_NOSYMFOLLOW)                       \
    /* <lightc/socket.h> */                                                 \
    X(LC_AF_INET) X(LC_AF_INET6) X(LC_SOCK_STREAM) X(LC_SOCK_DGRAM)         \
    X(LC_AF_UNIX) X(LC_AF_NETLINK) X(LC_SOCK_RAW)                           \
    X(LC_SHUT_READ) X(LC_SHUT_WRITE) X(LC_SHUT_BOTH)                        \
    /* <lightc/io.h> */                                                     \
    X(LC_DT_UNKNOWN)                                                        \
    /* <lightc/userns.h> */                                                 \
    X(LC_USERNS_MAP_MAX_LINES)                                              \
    /* src/kernel.h: recvfrom's flags, for netlink.c, in the kernel's       \
     * include/linux/socket.h, which is not UAPI */                         \
    X(MSG_TRUNC) X(MSG_DONTWAIT)                                            \
    /* src/kernel.h */                                                      \
    X(DT_INIT_ARRAY) X(DT_FINI_ARRAY) X(DT_INIT_ARRAYSZ) X(DT_FINI_ARRAYSZ) \
    X(DT_RELRSZ) X(DT_RELR) X(DT_RELRENT) X(DT_FLAGS) X(DF_STATIC_TLS)      \
    X(DT_GNU_HASH) X(STT_GNU_IFUNC) X(R_X86_64_NONE) X(R_X86_64_64)         \
    X(R_X86_64_GLOB_DAT) X(R_X86_64_JUMP_SLOT) X(R_X86_64_RELATIVE)         \
    X(R_X86_64_DTPMOD64) X(R_X86_64_DTPOFF64) X(R_X86_64_TPOFF64)           \
    X(R_X86_64_TLSDESC) X(R_X86_64_IRELATIVE) X(R_AARCH64_NONE)             \
    X(R_AARCH64_RELATIVE) X(R_AARCH64_GLOB_DAT) X(R_AARCH64_JUMP_SLOT)      \
    X(R_AARCH64_ABS64) X(R_AARCH64_TLS_DTPMOD) X(R_AARCH64_TLS_DTPREL)      \
    X(R_AARCH64_TLS_TPREL) X(R_AARCH64_TLSDESC) X(R_AARCH64_IRELATIVE)      \
    X(MSG_NOSIGNAL)

/*
 * lightc's own sizes, limits, initializers and helpers: no kernel values.
 * LC_PAGE_SIZE is the page size lightc assumes when it is built;
 * lc_runtime_page_size gives the kernel's, from AT_PAGESZ. LC_SOCK_INHERIT
 * is a flag lightc takes off before the kernel sees the type or flags.
 */
#define LIGHTC_OWN(X)                                                       \
    /* <lightc/socket.h> */                                                 \
    X(LC_SOCK_INHERIT)                                                      \
    /* <lightc/netlink.h>: the size of reply buffer it advises, and how     \
     * many nests a builder holds open */                                   \
X(LC_NETLINK_REPLY_SIZE) X(LC_NETLINK_NEST_MAX)                             \
    /* <lightc/signal.h>, <lightc/time.h> and <lightc/event.h>: the same    \
     * flag, for the fds of signalfd4, timerfd_create and eventfd2 */       \
    X(LC_SIGNAL_FD_INHERIT) X(LC_TIMER_FD_INHERIT) X(LC_EVENT_FD_INHERIT)   \
    /* <lightc/io.h>: lc_file_write_all_flags's flags, which lightc turns   \
     * into open flags and steps of its own */                              \
    X(LC_FILE_WRITE_NOFOLLOW) X(LC_FILE_WRITE_EXISTING)                     \
    X(LC_FILE_WRITE_ATOMIC) X(LC_FILE_WRITE_NO_SYNC)                        \
    /* <lightc/userns.h>: lc_userns_set_maps's flag, which names a step of  \
     * its own, the bits of what it wrote, and its bound on a map's text,   \
     * the smallest page less one, whichever page the kernel has */         \
    X(LC_USERNS_DENY_SETGROUPS) X(LC_USERNS_WROTE_SETGROUPS)                \
    X(LC_USERNS_WROTE_GID_MAP) X(LC_USERNS_WROTE_UID_MAP)                   \
    X(LC_USERNS_MAP_MAX_BYTES)                                              \
    /* <lightc/time.h>: the deadline of a wait with no time limit, which    \
     * lc_poll turns into ppoll's NULL timeout */                           \
    X(LC_DEADLINE_NEVER)                                                    \
    /* <lightc/io.h>: lc_file_write_all_at's flag of a lookup in a root,    \
     * which lightc turns into openat2's resolve flags, and the walk's      \
     * visits, answers, flag and depth limit */                             \
    X(LC_FILE_WRITE_IN_ROOT)                                                \
    X(LC_WALK_PRE) X(LC_WALK_POST) X(LC_WALK_LEAF) X(LC_WALK_ERROR)         \
    X(LC_WALK_SKIP) X(LC_WALK_STOP) X(LC_WALK_SAME_MOUNT)                   \
    X(LC_WALK_DEPTH_MAX)                                                    \
    /* <lightc/io.h>: lc_file_map's flags, which lightc turns into an       \
     * madvise and an mmap flag */                                          \
    X(LC_FILE_MAP_WILLNEED) X(LC_FILE_MAP_POPULATE)                         \
    /* <lightc/syscall.h>: an eBPF instruction's registers byte, which the  \
     * kernel declares as two bit-fields (abi_check checks the byte, and    \
     * test_bpf the nibbles) */                                             \
    X(LC_BPF_REGISTERS)                                                     \
    /* <lightc/version.h> */                                                \
    X(LC_VERSION_MAJOR) X(LC_VERSION_MINOR) X(LC_VERSION_PATCH)             \
    X(LC_ABI_NAME_) X(LC_ABI_NAME) X(LC_ABI_STRING_) X(LC_ABI_STRING)       \
    X(LC_ABI_TAG)                                                           \
    /* <lightc/version.h>: the feature macros, one for each line of         \
     * api/features.txt, each the number of the release that added what     \
     * it covers */                                                         \
    X(LC_HAS_ASYNC_FLUSH_EX) X(LC_HAS_ASYNC_WAIT_EX)                        \
    X(LC_HAS_ASYNC_SUBMIT_SEND) X(LC_HAS_ASYNC_SUBMIT_RECEIVE)              \
    X(LC_HAS_FORMAT_LENGTH) X(LC_HAS_SOCKET_OPEN)                           \
    X(LC_HAS_SOCKET_ACCEPT_FLAGS) X(LC_HAS_SOCKET_GET_OPTION)               \
    X(LC_HAS_SOCKET_SET_OPTION) X(LC_HAS_SOCKET_SEND_TO_SOCKADDR)           \
    X(LC_HAS_SOCKET_RECEIVE_FROM_SOCKADDR) X(LC_HAS_GETSOCKNAME)            \
    X(LC_HAS_CLOCK_SLEEP) X(LC_HAS_TIME_NOW_NS) X(LC_HAS_TIME_SLEEP_UNTIL)  \
    X(LC_HAS_LIO_LOOP_ERROR) X(LC_HAS_ASSERT) X(LC_HAS_ASYNC_RING_FD)       \
    X(LC_HAS_CPU_FEATURES) X(LC_HAS_EVENT_FD) X(LC_HAS_POLL)                \
    X(LC_HAS_FORMAT_ARGS) X(LC_HAS_FILE_STAT)                               \
    X(LC_HAS_FILE_WRITE_ALL_FLAGS) X(LC_HAS_FILE_WRITE_ALL_AT)              \
    X(LC_HAS_FILE_SYNC_PARENT) X(LC_HAS_FILE_EXISTS)                        \
    X(LC_HAS_FILE_IS_DIRECTORY) X(LC_HAS_DIRECTORY_IS_EMPTY)                \
    X(LC_HAS_DIRECTORY_CREATE_ALL) X(LC_HAS_FILE_REMOVE_DURABLE)            \
    X(LC_HAS_OPENAT_IN) X(LC_HAS_DIRECTORY_WALK) X(LC_HAS_FILE_MAP)         \
    X(LC_HAS_ATFORK) X(LC_HAS_EXIT_BY_SIGNAL)                               \
    X(LC_HAS_LIFECYCLE_ENABLE_SHUTDOWN_SIGNALS_EX)                          \
    X(LC_HAS_LIFECYCLE_SHUTDOWN_FD) X(LC_HAS_MATH) X(LC_HAS_STARTUP_DATA)   \
    X(LC_HAS_NETLINK) X(LC_HAS_PARSE) X(LC_HAS_PATH) X(LC_HAS_PROBE)        \
    X(LC_HAS_PIDFD) X(LC_HAS_PROCESS_WAIT) X(LC_HAS_PROCESS_SPAWN)          \
    X(LC_HAS_CLOSE_RANGE) X(LC_HAS_PROC_PATH) X(LC_HAS_PROCESS_START_TIME)  \
    X(LC_HAS_RANDOM) X(LC_HAS_SIGNAL_ACTION) X(LC_HAS_SIGNAL_SET)           \
    X(LC_HAS_SIGNAL_FD) X(LC_HAS_ON_CRASH_INFO) X(LC_HAS_STRING_COPY)       \
    X(LC_HAS_STRING_HAS_CONTROL) X(LC_HAS_SEND_THREAD_SIGNAL)               \
    X(LC_HAS_SET_SIGNAL_STACK) X(LC_HAS_WAIT_FOR_SIGNAL) X(LC_HAS_FCHMOD)   \
    X(LC_HAS_FCHDIR) X(LC_HAS_CHROOT) X(LC_HAS_LINKAT) X(LC_HAS_UTIMENSAT)  \
    X(LC_HAS_UMASK) X(LC_HAS_FLOCK) X(LC_HAS_STATFS) X(LC_HAS_MEMFD_CREATE) \
    X(LC_HAS_EXECVEAT) X(LC_HAS_FCNTL) X(LC_HAS_SYNC_FILE)                  \
    X(LC_HAS_RENAMEAT2) X(LC_HAS_OPENAT2) X(LC_HAS_MOUNT_API)               \
    X(LC_HAS_SETRESUID) X(LC_HAS_SETRESGID) X(LC_HAS_THREAD_JOIN_RESULT)    \
    X(LC_HAS_THREAD_MIN_STACK_SIZE)                                         \
    X(LC_HAS_TLS_KEY_CREATE_WITH_DESTRUCTOR) X(LC_HAS_TIMER_FD)             \
    X(LC_HAS_TIME_MONOTONIC_MS) X(LC_HAS_TIME_BOOTTIME_MS) X(LC_HAS_USERNS) \
    X(LC_HAS_LIO_LOOP_CREATE_EX) X(LC_HAS_CAPABILITIES) X(LC_HAS_GETEUID)   \
    X(LC_HAS_GETGID) X(LC_HAS_GETEGID) X(LC_HAS_FXATTR) X(LC_HAS_TERMIOS)   \
    X(LC_HAS_CPU_AFFINITY) X(LC_HAS_GETCPU) X(LC_HAS_SORT)                  \
    X(LC_HAS_LOG_REOPEN) X(LC_HAS_BPF) X(LC_HAS_HEAP_TRIM)                  \
    /* <lightc/version.h>: 0.2.1's feature macros */                        \
    X(LC_HAS_DIGEST) X(LC_HAS_PARSE_FLOAT) X(LC_HAS_INFLATE)                \
    /* <lightc/version.h>: 0.2.2's feature macros */                        \
    X(LC_HAS_COROUTINE_CONTEXT)                                             \
    /* <lightc/digest.h>: the sizes of a SHA-256 digest, in bytes and in    \
     * hex digits */                                                        \
    X(LC_SHA256_BYTES) X(LC_SHA256_HEX)                                     \
    /* <lightc/heap.h> and <lightc/memory.h> */                             \
    X(LC_STATS)                                                             \
    /* <lightc/memory.h> */                                                 \
    X(LC_PAGE_SIZE) X(LC_DEFAULT_ALIGNMENT)                                 \
    /* <lightc/lifecycle.h> */                                              \
    X(LC_MAX_ATEXIT_HANDLERS)                                               \
    X(LC_MAX_ATFORK_HANDLERS)                                               \
    X(LC_SHUTDOWN_HANGUP)                                                   \
    /* <lightc/process.h>: lc_spawn_options's flags, which ask the spawn    \
     * for a pidfd and for a mask of the caller's choosing */               \
    X(LC_SPAWN_PIDFD) X(LC_SPAWN_SET_MASK)                                  \
    /* <lightc/coroutine.h> */                                              \
    X(LC_COROUTINE_STACK_SIZE) X(LC_MAX_COROUTINES)                         \
    /* <lightc/thread.h> */                                                 \
    X(LC_DEFAULT_STACK_SIZE) X(LC_THREAD_MIN_STACK_SIZE) X(LC_TLS_MAX_KEYS) \
    X(LC_TLS_DESTRUCTOR_ITERATIONS)                                         \
    X(LC_SPINLOCK_INIT)                                                     \
    X(LC_MUTEX_INIT) X(LC_CONDVAR_INIT) X(LC_RWLOCK_INIT) X(LC_ONCE_INIT)   \
    /* <lightc/log.h> */                                                    \
    X(LC_LOG_BUFFER_SIZE)                                                   \
    /* <lightc/fault.h>, in the faultinject build */                        \
    X(LC_FAULT_MAX_RULES)                                                   \
    /* <lightc/format.h>: the one-call formatter, its line's size, and the  \
     * helpers that make its array of arguments */                          \
    X(LC_FORMAT) X(LC_FORMAT_ADD) X(LC_PRINT_LINE) X(LC_PRINT_LINE_MAX)     \
    X(LC_FORMAT_ARG) X(LC_FORMAT_ARGS_) X(LC_FORMAT_LIST_)                  \
    X(LC_FORMAT_PICK_) X(LC_FORMAT_TOO_MANY_)                               \
    X(LC_FORMAT_1_) X(LC_FORMAT_2_) X(LC_FORMAT_3_) X(LC_FORMAT_4_)         \
    X(LC_FORMAT_5_) X(LC_FORMAT_6_) X(LC_FORMAT_7_) X(LC_FORMAT_8_)         \
    X(LC_FORMAT_9_) X(LC_FORMAT_10_) X(LC_FORMAT_11_) X(LC_FORMAT_12_)      \
    X(LC_FORMAT_13_) X(LC_FORMAT_14_) X(LC_FORMAT_15_) X(LC_FORMAT_16_)     \
    X(LC_FORMAT_17_) X(LC_FORMAT_18_) X(LC_FORMAT_19_) X(LC_FORMAT_20_)     \
    X(LC_FORMAT_21_) X(LC_FORMAT_22_) X(LC_FORMAT_23_) X(LC_FORMAT_24_)     \
    X(LC_FORMAT_25_) X(LC_FORMAT_26_) X(LC_FORMAT_27_) X(LC_FORMAT_28_)     \
    X(LC_FORMAT_29_) X(LC_FORMAT_30_) X(LC_FORMAT_31_) X(LC_FORMAT_32_)     \
    /* <lightc/math.h> */                                                   \
    X(lc_isnan) X(lc_isinf) X(lc_isfinite) X(lc_signbit)                    \
    X(LC_INFINITY) X(LC_NAN) X(LC_PI) X(LC_PI_F) X(LC_E) X(LC_E_F)          \
    X(LC_LN2) X(LC_LN2_F)                                                   \
    /* <lightc/assert.h>: an assertion and a panic, which print where and   \
     * end the process by SIGABRT */                                        \
    X(lc_assert) X(lc_panic)                                                \
    /* <lightc/cpu.h>: the bits of a set of CPU features, which lightc      \
     * reads from cpuid, XCR0 and the HWCAP bits that src/kernel.h's enum   \
     * gives, and the bits of each x86-64 level */                          \
    X(LC_CPU_X86_SSE3) X(LC_CPU_X86_SSSE3) X(LC_CPU_X86_SSE4_1)             \
    X(LC_CPU_X86_SSE4_2) X(LC_CPU_X86_POPCNT) X(LC_CPU_X86_AVX)             \
    X(LC_CPU_X86_AVX2) X(LC_CPU_X86_FMA) X(LC_CPU_X86_F16C)                 \
    X(LC_CPU_X86_BMI2) X(LC_CPU_X86_AVX512F) X(LC_CPU_X86_AVX512BW)         \
    X(LC_CPU_X86_AVX512DQ) X(LC_CPU_X86_AVX512VL) X(LC_CPU_X86_AVX512_VNNI) \
    X(LC_CPU_X86_AVX512_BF16) X(LC_CPU_X86_AVX512_FP16)                     \
    X(LC_CPU_X86_AVX_VNNI) X(LC_CPU_X86_AMX_TILE) X(LC_CPU_X86_AMX_INT8)    \
    X(LC_CPU_X86_AMX_BF16) X(LC_CPU_X86_ERMS) X(LC_CPU_X86_FSRM)            \
    X(LC_CPU_AARCH64_FP) X(LC_CPU_AARCH64_ASIMD) X(LC_CPU_AARCH64_FPHP)     \
    X(LC_CPU_AARCH64_ASIMDHP) X(LC_CPU_AARCH64_ASIMDDP)                     \
    X(LC_CPU_AARCH64_ASIMDFHM) X(LC_CPU_AARCH64_I8MM)                       \
    X(LC_CPU_AARCH64_BF16) X(LC_CPU_AARCH64_SVE) X(LC_CPU_AARCH64_SVE2)     \
    X(LC_CPU_AARCH64_SME) X(LC_CPU_ALL) X(LC_CPU_X86_64_V2_FEATURES)        \
    X(LC_CPU_X86_64_V3_FEATURES) X(LC_CPU_X86_64_V4_FEATURES)               \
    /* <lightdata/list.h> */                                                \
    X(lc_list_entry) X(lc_list_for_each) X(lc_list_for_each_safe)

/* --- Capture every UAPI value that lightc's headers define too --- */

#define CAPTURE(name) UAPI_##name = (name),
#define CAPTURE_AS(lc, uapi) UAPI_AS_##lc = (uapi),
/*
 * An enum constant must fit in an int, and ELF64_R_SYM's and ELF64_R_TYPE's
 * results for their probe do not, so each result is kept in two: its low
 * 16 bits and the rest.
 */
#define CAPTURE_FUNCTION(name, probe)                                       \
    UAPI_LOW_##name = name(probe) & 0xffff,                                 \
    UAPI_HIGH_##name = name(probe) >> 16,
enum { UAPI_CONSTANTS(CAPTURE) };
#if defined(__x86_64__)
enum { UAPI_CONSTANTS_X86_64(CAPTURE) };
#endif
enum { UAPI_RENAMED(CAPTURE_AS) };
enum { UAPI_FUNCTIONS(CAPTURE_FUNCTION) };
#undef CAPTURE
#undef CAPTURE_AS
#undef CAPTURE_FUNCTION

/*
 * The names of UAPI_CONSTANTS, UAPI_CONSTANTS_X86_64 and UAPI_FUNCTIONS,
 * and the pointer constants SIG_DFL and SIG_IGN, which <lightc/syscall.h>
 * also defines. IORING_OP_* are enum constants in <linux/io_uring.h>, not
 * macros, so their #undef does nothing: src/kernel.h's macros then hide
 * them.
 */
#undef AT_FDCWD
#undef AT_REMOVEDIR
#undef AT_EACCESS
#undef AT_SYMLINK_NOFOLLOW
#undef O_RDONLY
#undef O_WRONLY
#undef O_RDWR
#undef O_CREAT
#undef O_TRUNC
#undef O_APPEND
#undef O_NONBLOCK
#undef O_CLOEXEC
#undef O_DIRECT
#undef O_DIRECTORY
#undef O_NOFOLLOW
#undef PROT_NONE
#undef PROT_READ
#undef PROT_WRITE
#undef PROT_EXEC
#undef MAP_SHARED
#undef MAP_PRIVATE
#undef MAP_FIXED
#undef MAP_ANONYMOUS
#undef MADV_DONTNEED
#undef MADV_DONTFORK
#undef SEEK_SET
#undef SEEK_CUR
#undef SEEK_END
#undef WNOHANG
#undef SIGHUP
#undef SIGINT
#undef SIGQUIT
#undef SIGKILL
#undef SIGUSR1
#undef SIGUSR2
#undef SIGTERM
#undef SIGCHLD
#undef SIG_DFL
#undef SIG_IGN
#undef SFD_CLOEXEC
#undef SFD_NONBLOCK
#undef EFD_SEMAPHORE
#undef EFD_CLOEXEC
#undef EFD_NONBLOCK
#undef TFD_CLOEXEC
#undef TFD_NONBLOCK
#undef TFD_TIMER_ABSTIME
#undef TFD_TIMER_CANCEL_ON_SET
#undef SS_ONSTACK
#undef SS_DISABLE
#undef FUTEX_WAIT
#undef FUTEX_WAKE
#undef FUTEX_PRIVATE_FLAG
#undef MS_RDONLY
#undef MS_NOSUID
#undef MS_NODEV
#undef MS_NOEXEC
#undef MS_REMOUNT
#undef MS_BIND
#undef MS_REC
#undef MS_PRIVATE
#undef MS_SLAVE
#undef CLONE_NEWNS
#undef CLONE_NEWUTS
#undef CLONE_NEWIPC
#undef CLONE_NEWUSER
#undef CLONE_NEWPID
#undef CLONE_NEWNET
#undef O_EXCL
#undef RENAME_NOREPLACE
#undef RENAME_EXCHANGE
#undef RENAME_WHITEOUT
#undef O_ACCMODE
#undef O_NOCTTY
#undef O_DSYNC
#undef O_NOATIME
#undef O_PATH
#undef O_SYNC
#undef O_TMPFILE
#undef O_LARGEFILE
#undef S_IFMT
#undef S_IFSOCK
#undef S_IFLNK
#undef S_IFREG
#undef S_IFBLK
#undef S_IFDIR
#undef S_IFCHR
#undef S_IFIFO
#undef S_ISUID
#undef S_ISGID
#undef S_ISVTX
#undef S_IRWXU
#undef S_IRUSR
#undef S_IWUSR
#undef S_IXUSR
#undef S_IRWXG
#undef S_IRGRP
#undef S_IWGRP
#undef S_IXGRP
#undef S_IRWXO
#undef S_IROTH
#undef S_IWOTH
#undef S_IXOTH
#undef AT_SYMLINK_FOLLOW
#undef AT_NO_AUTOMOUNT
#undef AT_STATX_SYNC_TYPE
#undef AT_STATX_SYNC_AS_STAT
#undef AT_STATX_FORCE_SYNC
#undef AT_STATX_DONT_SYNC
#undef AT_RECURSIVE
#undef F_DUPFD
#undef F_GETFD
#undef F_SETFD
#undef F_GETFL
#undef F_SETFL
#undef F_DUPFD_CLOEXEC
#undef F_SETPIPE_SZ
#undef F_GETPIPE_SZ
#undef F_ADD_SEALS
#undef F_GET_SEALS
#undef FD_CLOEXEC
#undef F_GETLK
#undef F_SETLK
#undef F_SETLKW
#undef F_OFD_GETLK
#undef F_OFD_SETLK
#undef F_OFD_SETLKW
#undef F_RDLCK
#undef F_WRLCK
#undef F_UNLCK
#undef F_SEAL_SEAL
#undef F_SEAL_SHRINK
#undef F_SEAL_GROW
#undef F_SEAL_WRITE
#undef F_SEAL_FUTURE_WRITE
#undef F_SEAL_EXEC
#undef LOCK_SH
#undef LOCK_EX
#undef LOCK_NB
#undef LOCK_UN
#undef MFD_CLOEXEC
#undef MFD_ALLOW_SEALING
#undef MFD_HUGETLB
#undef MFD_NOEXEC_SEAL
#undef MFD_EXEC
#undef MS_NOATIME
#undef MS_NODIRATIME
#undef MS_RELATIME
#undef MS_STRICTATIME
#undef CGROUP_SUPER_MAGIC
#undef CGROUP2_SUPER_MAGIC
#undef IORING_OFF_SQ_RING
#undef IORING_OFF_CQ_RING
#undef IORING_OFF_SQES
#undef IORING_OP_TIMEOUT
#undef IORING_OP_ACCEPT
#undef IORING_OP_READ
#undef IORING_OP_WRITE
#undef IORING_OP_SEND
#undef IORING_OP_RECV
#undef IORING_OP_ASYNC_CANCEL
#undef IORING_ENTER_GETEVENTS
#undef IORING_FEAT_SINGLE_MMAP
#undef IORING_FEAT_NODROP
#undef IORING_SQ_CQ_OVERFLOW
#undef MAP_POPULATE
#undef CLONE_VM
#undef CLONE_FS
#undef CLONE_FILES
#undef CLONE_SIGHAND
#undef CLONE_THREAD
#undef CLONE_SYSVSEM
#undef CLONE_PARENT_SETTID
#undef CLONE_CHILD_CLEARTID
#undef CLONE_SETTLS
#undef CLONE_VFORK
#undef CLOSE_RANGE_UNSHARE
#undef CLOSE_RANGE_CLOEXEC
#undef CLONE_PIDFD
#undef RLIMIT_NOFILE
#undef SA_RESTORER
#undef SA_SIGINFO
#undef SIGPOLL
#undef SIGCONT
#undef SIGSTOP
#undef SIGTSTP
#undef SIGTTIN
#undef SIGTTOU
#undef SIGURG
#undef SIGWINCH
#undef SA_ONSTACK
#undef SA_NODEFER
#undef SA_RESETHAND
#undef SI_USER
#undef SI_KERNEL
#undef SI_TIMER
#undef SI_SIGIO
#undef NSIGILL
#undef NSIGFPE
#undef NSIGSEGV
#undef NSIGBUS
#undef NSIGTRAP
#undef NSIGCHLD
#undef NSIGPOLL
#undef NSIGSYS
#undef BUS_MCEERR_AR
#undef BUS_MCEERR_AO
#undef ELFMAG0
#undef ELFMAG1
#undef ELFMAG2
#undef ELFMAG3
#undef ELFCLASS64
#undef ELFDATA2LSB
#undef ET_DYN
#undef EM_X86_64
#undef EM_AARCH64
#undef PT_NULL
#undef PT_LOAD
#undef PT_DYNAMIC
#undef PF_X
#undef PF_W
#undef PF_R
#undef DT_NULL
#undef DT_NEEDED
#undef DT_HASH
#undef DT_STRTAB
#undef DT_SYMTAB
#undef DT_RELA
#undef DT_RELASZ
#undef DT_RELAENT
#undef DT_STRSZ
#undef DT_SYMENT
#undef DT_INIT
#undef DT_FINI
#undef DT_RELACOUNT
#undef STB_GLOBAL
#undef STB_WEAK
#undef STT_FUNC
#undef STT_OBJECT
#undef SHN_UNDEF
#undef AT_EMPTY_PATH
#undef PT_TLS
#undef PT_GNU_RELRO
#undef DT_PLTRELSZ
#undef DT_PLTREL
#undef DT_JMPREL
#undef DT_REL
#undef DT_RELSZ
#undef DT_RELENT
#undef STT_TLS
#undef SHN_ABS
#undef DT_VERSYM
#undef ARCH_SET_FS
#undef ELF64_ST_BIND
#undef ELF64_ST_TYPE
#undef ELF64_R_SYM
#undef ELF64_R_TYPE
#undef PIDFD_NONBLOCK
#undef P_ALL
#undef P_PID
#undef P_PGID
#undef P_PIDFD
#undef WSTOPPED
#undef WEXITED
#undef WCONTINUED
#undef WNOWAIT
#undef CLD_EXITED
#undef CLD_KILLED
#undef CLD_DUMPED
#undef CLD_TRAPPED
#undef CLD_STOPPED
#undef CLD_CONTINUED
#undef SI_QUEUE
#undef POLLIN
#undef POLLPRI
#undef POLLOUT
#undef POLLERR
#undef POLLHUP
#undef POLLNVAL
#undef POLLRDHUP
/* <lightc/syscall.h>'s capabilities, prctl options and seccomp modes */
#undef CAP_CHOWN
#undef CAP_DAC_OVERRIDE
#undef CAP_DAC_READ_SEARCH
#undef CAP_FOWNER
#undef CAP_FSETID
#undef CAP_KILL
#undef CAP_SETGID
#undef CAP_SETUID
#undef CAP_SETPCAP
#undef CAP_LINUX_IMMUTABLE
#undef CAP_NET_BIND_SERVICE
#undef CAP_NET_BROADCAST
#undef CAP_NET_ADMIN
#undef CAP_NET_RAW
#undef CAP_IPC_LOCK
#undef CAP_IPC_OWNER
#undef CAP_SYS_MODULE
#undef CAP_SYS_RAWIO
#undef CAP_SYS_CHROOT
#undef CAP_SYS_PTRACE
#undef CAP_SYS_PACCT
#undef CAP_SYS_ADMIN
#undef CAP_SYS_BOOT
#undef CAP_SYS_NICE
#undef CAP_SYS_RESOURCE
#undef CAP_SYS_TIME
#undef CAP_SYS_TTY_CONFIG
#undef CAP_MKNOD
#undef CAP_LEASE
#undef CAP_AUDIT_WRITE
#undef CAP_AUDIT_CONTROL
#undef CAP_SETFCAP
#undef CAP_MAC_OVERRIDE
#undef CAP_MAC_ADMIN
#undef CAP_SYSLOG
#undef CAP_WAKE_ALARM
#undef CAP_BLOCK_SUSPEND
#undef CAP_AUDIT_READ
#undef CAP_PERFMON
#undef CAP_BPF
#undef CAP_CHECKPOINT_RESTORE
#undef CAP_LAST_CAP
#undef CAP_TO_INDEX
#undef CAP_TO_MASK
#undef PR_GET_DUMPABLE
#undef PR_SET_DUMPABLE
#undef PR_GET_KEEPCAPS
#undef PR_SET_KEEPCAPS
#undef PR_SET_NAME
#undef PR_GET_NAME
#undef PR_GET_SECCOMP
#undef PR_SET_SECCOMP
#undef PR_CAPBSET_READ
#undef PR_CAPBSET_DROP
#undef PR_SET_NO_NEW_PRIVS
#undef PR_GET_NO_NEW_PRIVS
#undef PR_CAP_AMBIENT
#undef PR_CAP_AMBIENT_IS_SET
#undef PR_CAP_AMBIENT_RAISE
#undef PR_CAP_AMBIENT_LOWER
#undef PR_CAP_AMBIENT_CLEAR_ALL
#undef SECCOMP_MODE_DISABLED
#undef SECCOMP_MODE_STRICT
#undef SECCOMP_MODE_FILTER
/* <lightc/syscall.h>'s terminal requests, mode bits and indexes */
#undef TCGETS
#undef TCSETS
#undef TIOCSCTTY
#undef TIOCGWINSZ
#undef TIOCSWINSZ
#undef TIOCSPTLCK
#undef TIOCGPTPEER
#undef IGNBRK
#undef BRKINT
#undef PARMRK
#undef ISTRIP
#undef INLCR
#undef IGNCR
#undef ICRNL
#undef IXON
#undef OPOST
#undef CSIZE
#undef CS8
#undef PARENB
#undef ISIG
#undef ICANON
#undef ECHO
#undef ECHONL
#undef IEXTEN
#undef VTIME
#undef VMIN
#undef NCCS
/* <lightc/netlink.h>'s. IFLA_*, IFA_*, RTA_*, RTN_*, RT_SCOPE_*, RT_TABLE_*,
 * VETH_INFO_* and IFLA_INFO_* are enum constants of the UAPI, some with a
 * macro of the same name too: an #undef of one without does nothing, and
 * <lightc/netlink.h>'s macros then hide it. */
#undef NETLINK_ROUTE
#undef NLMSG_NOOP
#undef NLMSG_ERROR
#undef NLMSG_DONE
#undef NLMSG_OVERRUN
#undef NLMSG_MIN_TYPE
#undef NLM_F_REQUEST
#undef NLM_F_MULTI
#undef NLM_F_ACK
#undef NLM_F_ECHO
#undef NLM_F_DUMP_INTR
#undef NLM_F_DUMP_FILTERED
#undef NLM_F_ROOT
#undef NLM_F_MATCH
#undef NLM_F_ATOMIC
#undef NLM_F_DUMP
#undef NLM_F_REPLACE
#undef NLM_F_EXCL
#undef NLM_F_CREATE
#undef NLM_F_APPEND
#undef NLM_F_NONREC
#undef NLM_F_BULK
#undef NLM_F_CAPPED
#undef NLM_F_ACK_TLVS
#undef NLA_F_NESTED
#undef NLA_F_NET_BYTEORDER
#undef NLA_TYPE_MASK
#undef RTM_NEWLINK
#undef RTM_DELLINK
#undef RTM_GETLINK
#undef RTM_SETLINK
#undef RTM_NEWADDR
#undef RTM_DELADDR
#undef RTM_GETADDR
#undef RTM_NEWROUTE
#undef RTM_DELROUTE
#undef RTM_GETROUTE
#undef IFLA_UNSPEC
#undef IFLA_ADDRESS
#undef IFLA_BROADCAST
#undef IFLA_IFNAME
#undef IFLA_MTU
#undef IFLA_LINK
#undef IFLA_QDISC
#undef IFLA_STATS
#undef IFLA_MASTER
#undef IFLA_TXQLEN
#undef IFLA_OPERSTATE
#undef IFLA_LINKMODE
#undef IFLA_LINKINFO
#undef IFLA_NET_NS_PID
#undef IFLA_IFALIAS
#undef IFLA_STATS64
#undef IFLA_AF_SPEC
#undef IFLA_GROUP
#undef IFLA_NET_NS_FD
#undef IFLA_EXT_MASK
#undef IFLA_PROMISCUITY
#undef IFLA_NUM_TX_QUEUES
#undef IFLA_NUM_RX_QUEUES
#undef IFLA_CARRIER
#undef IFLA_LINK_NETNSID
#undef IFLA_MIN_MTU
#undef IFLA_MAX_MTU
#undef IFLA_ALT_IFNAME
#undef IFLA_PERM_ADDRESS
#undef IFLA_INFO_UNSPEC
#undef IFLA_INFO_KIND
#undef IFLA_INFO_DATA
#undef IFLA_INFO_XSTATS
#undef IFLA_INFO_SLAVE_KIND
#undef IFLA_INFO_SLAVE_DATA
#undef IFLA_BRPORT_ISOLATED
#undef VETH_INFO_UNSPEC
#undef VETH_INFO_PEER
#undef IFA_UNSPEC
#undef IFA_ADDRESS
#undef IFA_LOCAL
#undef IFA_LABEL
#undef IFA_BROADCAST
#undef IFA_ANYCAST
#undef IFA_CACHEINFO
#undef IFA_MULTICAST
#undef IFA_FLAGS
#undef IFA_RT_PRIORITY
#undef RTA_UNSPEC
#undef RTA_DST
#undef RTA_SRC
#undef RTA_IIF
#undef RTA_OIF
#undef RTA_GATEWAY
#undef RTA_PRIORITY
#undef RTA_PREFSRC
#undef RTA_METRICS
#undef RTA_MULTIPATH
#undef RTA_FLOW
#undef RTA_CACHEINFO
#undef RTA_TABLE
#undef RTA_MARK
#undef RTA_PREF
#undef RT_TABLE_UNSPEC
#undef RT_TABLE_COMPAT
#undef RT_TABLE_DEFAULT
#undef RT_TABLE_MAIN
#undef RT_TABLE_LOCAL
#undef RT_SCOPE_UNIVERSE
#undef RT_SCOPE_SITE
#undef RT_SCOPE_LINK
#undef RT_SCOPE_HOST
#undef RT_SCOPE_NOWHERE
#undef RTPROT_UNSPEC
#undef RTPROT_REDIRECT
#undef RTPROT_KERNEL
#undef RTPROT_BOOT
#undef RTPROT_STATIC
#undef RTN_UNSPEC
#undef RTN_UNICAST
#undef RTN_LOCAL
#undef RTN_BROADCAST
#undef RTN_ANYCAST
#undef RTN_MULTICAST
#undef RTN_BLACKHOLE
#undef RTN_UNREACHABLE
#undef RTN_PROHIBIT
#undef RTN_THROW
#undef RTN_NAT
#undef RTN_XRESOLVE
#undef IFF_UP
#undef IFF_BROADCAST
#undef IFF_LOOPBACK
#undef IFF_POINTOPOINT
#undef IFF_RUNNING
#undef IFF_NOARP
#undef IFF_PROMISC
#undef IFF_ALLMULTI
#undef IFF_MULTICAST
#undef IFF_LOWER_UP
#undef IFNAMSIZ
#undef SIOCGIFFLAGS
#undef SIOCSIFFLAGS
#undef RESOLVE_NO_XDEV
#undef RESOLVE_NO_MAGICLINKS
#undef RESOLVE_NO_SYMLINKS
#undef RESOLVE_BENEATH
#undef RESOLVE_IN_ROOT
#undef RESOLVE_CACHED
#undef CLONE_NEWCGROUP
#undef CLONE_NEWTIME
#undef OPEN_TREE_CLONE
#undef OPEN_TREE_CLOEXEC
#undef MOVE_MOUNT_F_SYMLINKS
#undef MOVE_MOUNT_F_AUTOMOUNTS
#undef MOVE_MOUNT_F_EMPTY_PATH
#undef MOVE_MOUNT_T_SYMLINKS
#undef MOVE_MOUNT_T_AUTOMOUNTS
#undef MOVE_MOUNT_T_EMPTY_PATH
#undef MOUNT_ATTR_RDONLY
#undef MOUNT_ATTR_NOSUID
#undef MOUNT_ATTR_NODEV
#undef MOUNT_ATTR_NOEXEC
#undef MOUNT_ATTR__ATIME
#undef MOUNT_ATTR_RELATIME
#undef MOUNT_ATTR_NOATIME
#undef MOUNT_ATTR_STRICTATIME
#undef MOUNT_ATTR_NODIRATIME
#undef MOUNT_ATTR_IDMAP
#undef MOUNT_ATTR_NOSYMFOLLOW
#undef MOUNT_ATTR_SIZE_VER0
#undef MADV_WILLNEED
#undef XATTR_CREATE
#undef XATTR_REPLACE
#undef XATTR_NAME_MAX
#undef XATTR_SIZE_MAX
#undef XATTR_LIST_MAX
/* <lightc/syscall.h>'s bpf names. The enum constants' #undef does
 * nothing, and <lightc/syscall.h>'s macros then hide them. */
#undef BPF_PROG_LOAD
#undef BPF_PROG_ATTACH
#undef BPF_PROG_TYPE_CGROUP_DEVICE
#undef BPF_CGROUP_DEVICE
#undef BPF_OBJ_NAME_LEN
#undef BPF_F_ALLOW_OVERRIDE
#undef BPF_F_ALLOW_MULTI
#undef BPF_DEVCG_ACC_MKNOD
#undef BPF_DEVCG_ACC_READ
#undef BPF_DEVCG_ACC_WRITE
#undef BPF_DEVCG_DEV_BLOCK
#undef BPF_DEVCG_DEV_CHAR
#undef BPF_LD
#undef BPF_LDX
#undef BPF_ST
#undef BPF_STX
#undef BPF_ALU
#undef BPF_JMP
#undef BPF_JMP32
#undef BPF_ALU64
#undef BPF_W
#undef BPF_H
#undef BPF_B
#undef BPF_DW
#undef BPF_IMM
#undef BPF_ABS
#undef BPF_IND
#undef BPF_MEM
#undef BPF_ADD
#undef BPF_SUB
#undef BPF_MUL
#undef BPF_DIV
#undef BPF_OR
#undef BPF_AND
#undef BPF_LSH
#undef BPF_RSH
#undef BPF_NEG
#undef BPF_MOD
#undef BPF_XOR
#undef BPF_MOV
#undef BPF_ARSH
#undef BPF_END
#undef BPF_TO_LE
#undef BPF_TO_BE
#undef BPF_JA
#undef BPF_JEQ
#undef BPF_JGT
#undef BPF_JGE
#undef BPF_JSET
#undef BPF_JNE
#undef BPF_JSGT
#undef BPF_JSGE
#undef BPF_CALL
#undef BPF_EXIT
#undef BPF_JLT
#undef BPF_JLE
#undef BPF_JSLT
#undef BPF_JSLE
#undef BPF_K
#undef BPF_X
#undef BPF_CLASS
#undef BPF_SIZE
#undef BPF_MODE
#undef BPF_OP
#undef BPF_SRC

/*
 * src/kernel.h's HWCAP_* and HWCAP2_*, the bits of AT_HWCAP and AT_HWCAP2
 * that cpu.c reads, are enum constants, not macros, as only aarch64's UAPI
 * has <asm/hwcap.h>: on aarch64 each UAPI value is captured and its macro
 * #undef'd here, so that the enum gets its names, and compared below.
 */
#if defined(__aarch64__)
#include <asm/hwcap.h>       /* HWCAP_*, HWCAP2_* */
#define AARCH64_HWCAPS(X)                                                   \
    X(HWCAP_FP) X(HWCAP_ASIMD) X(HWCAP_FPHP) X(HWCAP_ASIMDHP)               \
    X(HWCAP_ASIMDDP) X(HWCAP_SVE) X(HWCAP_ASIMDFHM) X(HWCAP2_SVE2)          \
    X(HWCAP2_I8MM) X(HWCAP2_BF16) X(HWCAP2_SME)
#define CAPTURE_HWCAP(name) UAPI_##name = (name),
enum { AARCH64_HWCAPS(CAPTURE_HWCAP) };
#undef CAPTURE_HWCAP
#undef HWCAP_FP
#undef HWCAP_ASIMD
#undef HWCAP_FPHP
#undef HWCAP_ASIMDHP
#undef HWCAP_ASIMDDP
#undef HWCAP_SVE
#undef HWCAP_ASIMDFHM
#undef HWCAP2_SVE2
#undef HWCAP2_I8MM
#undef HWCAP2_BF16
#undef HWCAP2_SME
#endif

/* src/kernel.h, with its Elf64_* typedefs renamed lightc_Elf64_*, its
 * struct statx renamed lightc_statx, its struct statx_timestamp
 * lightc_statx_timestamp and its struct iovec lightc_iovec */
#define Elf64_Addr   lightc_Elf64_Addr
#define Elf64_Off    lightc_Elf64_Off
#define Elf64_Half   lightc_Elf64_Half
#define Elf64_Word   lightc_Elf64_Word
#define Elf64_Sword  lightc_Elf64_Sword
#define Elf64_Xword  lightc_Elf64_Xword
#define Elf64_Sxword lightc_Elf64_Sxword
#define Elf64_Ehdr   lightc_Elf64_Ehdr
#define Elf64_Phdr   lightc_Elf64_Phdr
#define Elf64_Dyn    lightc_Elf64_Dyn
#define Elf64_Sym    lightc_Elf64_Sym
#define Elf64_Rela   lightc_Elf64_Rela
#define statx        lightc_statx
#define statx_timestamp lightc_statx_timestamp
#define iovec        lightc_iovec
/* and its siginfo_t lightc_siginfo_t */
#define siginfo_t    lightc_siginfo_t
#include "../src/kernel.h"
#undef Elf64_Addr
#undef Elf64_Off
#undef Elf64_Half
#undef Elf64_Word
#undef Elf64_Sword
#undef Elf64_Xword
#undef Elf64_Sxword
#undef Elf64_Ehdr
#undef Elf64_Phdr
#undef Elf64_Dyn
#undef Elf64_Sym
#undef Elf64_Rela
#undef statx
#undef statx_timestamp
#undef iovec
#undef siginfo_t

#include <lightc/event.h>
#include <lightc/io.h>
#include <lightc/memory.h>
#include <lightc/netlink.h>
#include <lightc/process.h>
#include <lightc/signal.h>
#include <lightc/socket.h>
#include <lightc/syscall.h>
#include <lightc/time.h>
/* lightio's own kernel values, which go with it */
#include "../src/lightio_kernel.h"

/* --- Constants --- */

#define CHECK(name) \
    _Static_assert((name) == UAPI_##name, #name " differs from the UAPI value");
#define CHECK_AS(lc, uapi) \
    _Static_assert((lc) == UAPI_AS_##lc, #lc " differs from the UAPI " #uapi);
#define CHECK_FUNCTION(name, probe)                                         \
    _Static_assert((name(probe) & 0xffff) == UAPI_LOW_##name &&             \
                   (name(probe) >> 16) == UAPI_HIGH_##name,                 \
                   #name "(" #probe ") differs from the UAPI value");
UAPI_CONSTANTS(CHECK)
#if defined(__x86_64__)
UAPI_CONSTANTS_X86_64(CHECK)
#endif
UAPI_RENAMED(CHECK_AS)
UAPI_FUNCTIONS(CHECK_FUNCTION)
#if defined(__aarch64__)
/* Each side an enum constant of its own enum: compared as numbers. */
#define CHECK_HWCAP(name) \
    _Static_assert((long long)(name) == (long long)UAPI_##name, #name " differs from the UAPI value");
AARCH64_HWCAPS(CHECK_HWCAP)
#endif

/* --- Syscall numbers --- */

/*
 * The syscalls of syscalls.def: SYSCALLS lists those both arches have, and
 * SYSCALLS_<ARCH>_ONLY those only one has. For a syscall syscalls.def gives
 * no number on an arch, an #error of the abi-syscall-table region below
 * checks that the arch has no __NR_ for it.
 */
/* BEGIN GENERATED abi-syscalls: from syscalls.def by tools/gensyscalls.sh */
#define SYSCALLS(X)                                                         \
    X(read) X(write) X(close) X(lseek) X(mmap) X(mprotect) X(munmap) X(brk) \
    X(ioctl) X(writev) X(openat) X(getpid) X(madvise) X(clone) X(exit)      \
    X(gettid) X(futex) X(exit_group) X(getdents64) X(socket) X(connect)     \
    X(sendto) X(recvfrom) X(shutdown) X(bind) X(listen) X(getsockname)      \
    X(setsockopt) X(getsockopt) X(accept4) X(clock_gettime) X(nanosleep)    \
    X(clock_nanosleep) X(setitimer) X(execve) X(wait4) X(pipe2) X(dup3)     \
    X(fcntl) X(setsid) X(prlimit64) X(rt_sigaction) X(rt_sigprocmask)       \
    X(kill) X(signalfd4) X(eventfd2) X(timerfd_create) X(timerfd_settime)   \
    X(tgkill) X(sigaltstack) X(rt_sigtimedwait) X(mount) X(umount2)         \
    X(pivot_root) X(chdir) X(fstat) X(statx) X(mknodat) X(mkdirat)          \
    X(symlinkat) X(unlinkat) X(readlinkat) X(fchownat) X(fchmodat)          \
    X(fchmodat2) X(faccessat2) X(fsync) X(renameat2) X(fchmod) X(fchdir)    \
    X(chroot) X(linkat) X(utimensat) X(umask) X(flock) X(statfs) X(fstatfs) \
    X(memfd_create) X(execveat) X(fsetxattr) X(fgetxattr) X(flistxattr)     \
    X(fremovexattr) X(unshare) X(setns) X(sethostname) X(prctl) X(seccomp)  \
    X(getuid) X(setuid) X(setgid) X(setgroups) X(setresuid) X(setresgid)    \
    X(geteuid) X(getgid) X(getegid) X(capget) X(capset) X(io_uring_setup)   \
    X(io_uring_enter) X(io_uring_register) X(open_tree) X(move_mount)       \
    X(fsopen) X(fsconfig) X(fsmount) X(fspick) X(pidfd_open) X(clone3)      \
    X(close_range) X(openat2) X(mount_setattr) X(pidfd_send_signal)         \
    X(waitid) X(ppoll) X(getrandom) X(sched_setaffinity)                    \
    X(sched_getaffinity) X(getcpu) X(bpf) X(sched_yield)
#define SYSCALLS_X86_64_ONLY(X)                                             \
    X(open) X(arch_prctl)
#define SYSCALLS_AARCH64_ONLY(X)
/* END GENERATED abi-syscalls */

#define CHECK_NR(name) \
    _Static_assert(SYS_##name == __NR_##name, "SYS_" #name " differs from __NR_" #name);
SYSCALLS(CHECK_NR)

#if defined(__x86_64__)
SYSCALLS_X86_64_ONLY(CHECK_NR)
#elif defined(__aarch64__)
SYSCALLS_AARCH64_ONLY(CHECK_NR)
#endif

/* --- Both arches' syscall numbers: <lightc/syscall_table.h> --- */

/*
 * <lightc/syscall_table.h> gives each syscall of syscalls.def, of its
 * syscall lines and of its number lines, as LC_SYS_X86_64_<name> and
 * LC_SYS_AARCH64_<name>, (-1) where that arch has none. TABLE_<ARCH> lists
 * the syscalls an arch numbers, and the compile for that arch compares each
 * of its numbers with __NR_<name>; TABLE_<ARCH>_NONE lists those it does
 * not, each of which must be (-1), and for each an #error checks that the
 * arch has no __NR_<name>. Where both lines name a syscall, its SYS_<name>
 * is its number in the table too.
 *
 * The header spells AUDIT_ARCH_X86_64 and AUDIT_ARCH_AARCH64, and the
 * EM_X86_64, EM_AARCH64, __AUDIT_ARCH_64BIT and __AUDIT_ARCH_LE they are
 * made of, as the kernel's headers do, so that a program may include it and
 * <linux/audit.h> in either order. <linux/audit.h> is included above and
 * its macros are not #undef'd, so the header's are second definitions, which
 * GCC and clang accept with -Werror only when they have the same tokens:
 * this compile fails if one is spelled otherwise. EM_X86_64 and EM_AARCH64
 * are src/kernel.h's here, which UAPI_CONSTANTS checks.
 */
#include <lightc/syscall_table.h>

/* BEGIN GENERATED abi-syscall-table: from syscalls.def by tools/gensyscalls.sh */
#define TABLE_X86_64(X)                                                     \
    X(read) X(write) X(open) X(close) X(lseek) X(mmap) X(mprotect)          \
    X(munmap) X(brk) X(ioctl) X(writev) X(openat) X(getpid) X(madvise)      \
    X(clone) X(arch_prctl) X(exit) X(gettid) X(futex) X(exit_group)         \
    X(getdents64) X(socket) X(connect) X(sendto) X(recvfrom) X(shutdown)    \
    X(bind) X(listen) X(getsockname) X(setsockopt) X(getsockopt) X(accept4) \
    X(clock_gettime) X(nanosleep) X(clock_nanosleep) X(setitimer) X(execve) \
    X(wait4) X(pipe2) X(dup3) X(fcntl) X(setsid) X(prlimit64)               \
    X(rt_sigaction) X(rt_sigprocmask) X(kill) X(signalfd4) X(eventfd2)      \
    X(timerfd_create) X(timerfd_settime) X(tgkill) X(sigaltstack)           \
    X(rt_sigtimedwait) X(mount) X(umount2) X(pivot_root) X(chdir) X(fstat)  \
    X(statx) X(mknodat) X(mkdirat) X(symlinkat) X(unlinkat) X(readlinkat)   \
    X(fchownat) X(fchmodat) X(fchmodat2) X(faccessat2) X(fsync)             \
    X(renameat2) X(fchmod) X(fchdir) X(chroot) X(linkat) X(utimensat)       \
    X(umask) X(flock) X(statfs) X(fstatfs) X(memfd_create) X(execveat)      \
    X(fsetxattr) X(fgetxattr) X(flistxattr) X(fremovexattr) X(unshare)      \
    X(setns) X(sethostname) X(prctl) X(seccomp) X(getuid) X(setuid)         \
    X(setgid) X(setgroups) X(setresuid) X(setresgid) X(geteuid) X(getgid)   \
    X(getegid) X(capget) X(capset) X(io_uring_setup) X(io_uring_enter)      \
    X(io_uring_register) X(open_tree) X(move_mount) X(fsopen) X(fsconfig)   \
    X(fsmount) X(fspick) X(pidfd_open) X(clone3) X(close_range) X(openat2)  \
    X(mount_setattr) X(pidfd_send_signal) X(waitid) X(ppoll) X(getrandom)   \
    X(sched_setaffinity) X(sched_getaffinity) X(getcpu) X(bpf)              \
    X(sched_yield) X(accept) X(acct) X(add_key) X(adjtimex) X(cachestat)    \
    X(clock_adjtime) X(clock_getres) X(clock_settime) X(copy_file_range)    \
    X(delete_module) X(dup) X(epoll_create1) X(epoll_ctl) X(epoll_pwait)    \
    X(epoll_pwait2) X(faccessat) X(fadvise64) X(fallocate) X(fanotify_mark) \
    X(fchown) X(fdatasync) X(finit_module) X(ftruncate) X(futex_requeue)    \
    X(futex_wait) X(futex_waitv) X(futex_wake) X(get_mempolicy)             \
    X(get_robust_list) X(getcwd) X(getgroups) X(getitimer) X(getpeername)   \
    X(getpgid) X(getppid) X(getpriority) X(getresgid) X(getresuid)          \
    X(getrlimit) X(getrusage) X(getsid) X(gettimeofday) X(getxattr)         \
    X(init_module) X(inotify_add_watch) X(inotify_init1)                    \
    X(inotify_rm_watch) X(io_cancel) X(io_destroy) X(io_getevents)          \
    X(io_pgetevents) X(io_setup) X(io_submit) X(ioprio_get) X(ioprio_set)   \
    X(kcmp) X(kexec_file_load) X(kexec_load) X(keyctl) X(landlock_add_rule) \
    X(landlock_create_ruleset) X(landlock_restrict_self) X(lgetxattr)       \
    X(listmount) X(listxattr) X(llistxattr) X(lookup_dcookie)               \
    X(lremovexattr) X(lsetxattr) X(map_shadow_stack) X(mbind) X(membarrier) \
    X(memfd_secret) X(migrate_pages) X(mincore) X(mlock) X(mlock2)          \
    X(mlockall) X(move_pages) X(mq_getsetattr) X(mq_notify) X(mq_open)      \
    X(mq_timedreceive) X(mq_timedsend) X(mq_unlink) X(mremap) X(msgctl)     \
    X(msgget) X(msgrcv) X(msgsnd) X(msync) X(munlock) X(munlockall)         \
    X(name_to_handle_at) X(newfstatat) X(nfsservctl) X(open_by_handle_at)   \
    X(perf_event_open) X(personality) X(pidfd_getfd) X(pkey_alloc)          \
    X(pkey_free) X(pkey_mprotect) X(pread64) X(preadv) X(preadv2)           \
    X(process_madvise) X(process_mrelease) X(process_vm_readv)              \
    X(process_vm_writev) X(pselect6) X(ptrace) X(pwrite64) X(pwritev)       \
    X(pwritev2) X(quotactl) X(readahead) X(readv) X(reboot) X(recvmmsg)     \
    X(recvmsg) X(remap_file_pages) X(removexattr) X(renameat)               \
    X(request_key) X(restart_syscall) X(rseq) X(rt_sigpending)              \
    X(rt_sigqueueinfo) X(rt_sigreturn) X(rt_sigsuspend)                     \
    X(rt_tgsigqueueinfo) X(sched_get_priority_max)                          \
    X(sched_get_priority_min) X(sched_getattr) X(sched_getparam)            \
    X(sched_getscheduler) X(sched_rr_get_interval) X(sched_setattr)         \
    X(sched_setparam) X(sched_setscheduler) X(semctl) X(semget) X(semop)    \
    X(semtimedop) X(sendfile) X(sendmmsg) X(sendmsg) X(set_mempolicy)       \
    X(set_mempolicy_home_node) X(set_robust_list) X(set_tid_address)        \
    X(setfsgid) X(setfsuid) X(setpgid) X(setpriority) X(setregid)           \
    X(setreuid) X(setrlimit) X(settimeofday) X(setxattr) X(shmat) X(shmctl) \
    X(shmdt) X(shmget) X(socketpair) X(splice) X(statmount) X(swapoff)      \
    X(swapon) X(sync) X(sync_file_range) X(syncfs) X(sysinfo) X(tee)        \
    X(timer_create) X(timer_delete) X(timer_getoverrun) X(timer_gettime)    \
    X(timer_settime) X(timerfd_gettime) X(times) X(tkill) X(truncate)       \
    X(uname) X(userfaultfd) X(vmsplice) X(_sysctl) X(access) X(alarm)       \
    X(chmod) X(chown) X(creat) X(create_module) X(dup2) X(epoll_create)     \
    X(epoll_wait) X(eventfd) X(fork) X(futimesat) X(get_kernel_syms)        \
    X(get_thread_area) X(getdents) X(getpgrp) X(inotify_init) X(ioperm)     \
    X(iopl) X(lchown) X(link) X(lstat) X(mkdir) X(mknod) X(pause) X(pipe)   \
    X(poll) X(query_module) X(readlink) X(rename) X(rmdir) X(select)        \
    X(set_thread_area) X(signalfd) X(stat) X(symlink) X(sysfs) X(time)      \
    X(unlink) X(uselib) X(ustat) X(utime) X(utimes) X(vfork)
#define TABLE_AARCH64(X)                                                    \
    X(read) X(write) X(close) X(lseek) X(mmap) X(mprotect) X(munmap) X(brk) \
    X(ioctl) X(writev) X(openat) X(getpid) X(madvise) X(clone) X(exit)      \
    X(gettid) X(futex) X(exit_group) X(getdents64) X(socket) X(connect)     \
    X(sendto) X(recvfrom) X(shutdown) X(bind) X(listen) X(getsockname)      \
    X(setsockopt) X(getsockopt) X(accept4) X(clock_gettime) X(nanosleep)    \
    X(clock_nanosleep) X(setitimer) X(execve) X(wait4) X(pipe2) X(dup3)     \
    X(fcntl) X(setsid) X(prlimit64) X(rt_sigaction) X(rt_sigprocmask)       \
    X(kill) X(signalfd4) X(eventfd2) X(timerfd_create) X(timerfd_settime)   \
    X(tgkill) X(sigaltstack) X(rt_sigtimedwait) X(mount) X(umount2)         \
    X(pivot_root) X(chdir) X(fstat) X(statx) X(mknodat) X(mkdirat)          \
    X(symlinkat) X(unlinkat) X(readlinkat) X(fchownat) X(fchmodat)          \
    X(fchmodat2) X(faccessat2) X(fsync) X(renameat2) X(fchmod) X(fchdir)    \
    X(chroot) X(linkat) X(utimensat) X(umask) X(flock) X(statfs) X(fstatfs) \
    X(memfd_create) X(execveat) X(fsetxattr) X(fgetxattr) X(flistxattr)     \
    X(fremovexattr) X(unshare) X(setns) X(sethostname) X(prctl) X(seccomp)  \
    X(getuid) X(setuid) X(setgid) X(setgroups) X(setresuid) X(setresgid)    \
    X(geteuid) X(getgid) X(getegid) X(capget) X(capset) X(io_uring_setup)   \
    X(io_uring_enter) X(io_uring_register) X(open_tree) X(move_mount)       \
    X(fsopen) X(fsconfig) X(fsmount) X(fspick) X(pidfd_open) X(clone3)      \
    X(close_range) X(openat2) X(mount_setattr) X(pidfd_send_signal)         \
    X(waitid) X(ppoll) X(getrandom) X(sched_setaffinity)                    \
    X(sched_getaffinity) X(getcpu) X(bpf) X(sched_yield) X(accept) X(acct)  \
    X(add_key) X(adjtimex) X(cachestat) X(clock_adjtime) X(clock_getres)    \
    X(clock_settime) X(copy_file_range) X(delete_module) X(dup)             \
    X(epoll_create1) X(epoll_ctl) X(epoll_pwait) X(epoll_pwait2)            \
    X(faccessat) X(fadvise64) X(fallocate) X(fanotify_mark) X(fchown)       \
    X(fdatasync) X(finit_module) X(ftruncate) X(futex_requeue)              \
    X(futex_wait) X(futex_waitv) X(futex_wake) X(get_mempolicy)             \
    X(get_robust_list) X(getcwd) X(getgroups) X(getitimer) X(getpeername)   \
    X(getpgid) X(getppid) X(getpriority) X(getresgid) X(getresuid)          \
    X(getrlimit) X(getrusage) X(getsid) X(gettimeofday) X(getxattr)         \
    X(init_module) X(inotify_add_watch) X(inotify_init1)                    \
    X(inotify_rm_watch) X(io_cancel) X(io_destroy) X(io_getevents)          \
    X(io_pgetevents) X(io_setup) X(io_submit) X(ioprio_get) X(ioprio_set)   \
    X(kcmp) X(kexec_file_load) X(kexec_load) X(keyctl) X(landlock_add_rule) \
    X(landlock_create_ruleset) X(landlock_restrict_self) X(lgetxattr)       \
    X(listmount) X(listxattr) X(llistxattr) X(lookup_dcookie)               \
    X(lremovexattr) X(lsetxattr) X(map_shadow_stack) X(mbind) X(membarrier) \
    X(memfd_secret) X(migrate_pages) X(mincore) X(mlock) X(mlock2)          \
    X(mlockall) X(move_pages) X(mq_getsetattr) X(mq_notify) X(mq_open)      \
    X(mq_timedreceive) X(mq_timedsend) X(mq_unlink) X(mremap) X(msgctl)     \
    X(msgget) X(msgrcv) X(msgsnd) X(msync) X(munlock) X(munlockall)         \
    X(name_to_handle_at) X(newfstatat) X(nfsservctl) X(open_by_handle_at)   \
    X(perf_event_open) X(personality) X(pidfd_getfd) X(pkey_alloc)          \
    X(pkey_free) X(pkey_mprotect) X(pread64) X(preadv) X(preadv2)           \
    X(process_madvise) X(process_mrelease) X(process_vm_readv)              \
    X(process_vm_writev) X(pselect6) X(ptrace) X(pwrite64) X(pwritev)       \
    X(pwritev2) X(quotactl) X(readahead) X(readv) X(reboot) X(recvmmsg)     \
    X(recvmsg) X(remap_file_pages) X(removexattr) X(renameat)               \
    X(request_key) X(restart_syscall) X(rseq) X(rt_sigpending)              \
    X(rt_sigqueueinfo) X(rt_sigreturn) X(rt_sigsuspend)                     \
    X(rt_tgsigqueueinfo) X(sched_get_priority_max)                          \
    X(sched_get_priority_min) X(sched_getattr) X(sched_getparam)            \
    X(sched_getscheduler) X(sched_rr_get_interval) X(sched_setattr)         \
    X(sched_setparam) X(sched_setscheduler) X(semctl) X(semget) X(semop)    \
    X(semtimedop) X(sendfile) X(sendmmsg) X(sendmsg) X(set_mempolicy)       \
    X(set_mempolicy_home_node) X(set_robust_list) X(set_tid_address)        \
    X(setfsgid) X(setfsuid) X(setpgid) X(setpriority) X(setregid)           \
    X(setreuid) X(setrlimit) X(settimeofday) X(setxattr) X(shmat) X(shmctl) \
    X(shmdt) X(shmget) X(socketpair) X(splice) X(statmount) X(swapoff)      \
    X(swapon) X(sync) X(sync_file_range) X(syncfs) X(sysinfo) X(tee)        \
    X(timer_create) X(timer_delete) X(timer_getoverrun) X(timer_gettime)    \
    X(timer_settime) X(timerfd_gettime) X(times) X(tkill) X(truncate)       \
    X(uname) X(userfaultfd) X(vmsplice)
#define TABLE_X86_64_NONE(X)
#define TABLE_AARCH64_NONE(X)                                               \
    X(open) X(arch_prctl) X(_sysctl) X(access) X(alarm) X(chmod) X(chown)   \
    X(creat) X(create_module) X(dup2) X(epoll_create) X(epoll_wait)         \
    X(eventfd) X(fork) X(futimesat) X(get_kernel_syms) X(get_thread_area)   \
    X(getdents) X(getpgrp) X(inotify_init) X(ioperm) X(iopl) X(lchown)      \
    X(link) X(lstat) X(mkdir) X(mknod) X(pause) X(pipe) X(poll)             \
    X(query_module) X(readlink) X(rename) X(rmdir) X(select)                \
    X(set_thread_area) X(signalfd) X(stat) X(symlink) X(sysfs) X(time)      \
    X(unlink) X(uselib) X(ustat) X(utime) X(utimes) X(vfork)
#if defined(__aarch64__) && defined(__NR_open)
#error "syscalls.def gives open no aarch64 number, but aarch64 has __NR_open"
#endif
#if defined(__aarch64__) && defined(__NR_arch_prctl)
#error "syscalls.def gives arch_prctl no aarch64 number, but aarch64 has __NR_arch_prctl"
#endif
#if defined(__aarch64__) && defined(__NR__sysctl)
#error "syscalls.def gives _sysctl no aarch64 number, but aarch64 has __NR__sysctl"
#endif
#if defined(__aarch64__) && defined(__NR_access)
#error "syscalls.def gives access no aarch64 number, but aarch64 has __NR_access"
#endif
#if defined(__aarch64__) && defined(__NR_alarm)
#error "syscalls.def gives alarm no aarch64 number, but aarch64 has __NR_alarm"
#endif
#if defined(__aarch64__) && defined(__NR_chmod)
#error "syscalls.def gives chmod no aarch64 number, but aarch64 has __NR_chmod"
#endif
#if defined(__aarch64__) && defined(__NR_chown)
#error "syscalls.def gives chown no aarch64 number, but aarch64 has __NR_chown"
#endif
#if defined(__aarch64__) && defined(__NR_creat)
#error "syscalls.def gives creat no aarch64 number, but aarch64 has __NR_creat"
#endif
#if defined(__aarch64__) && defined(__NR_create_module)
#error "syscalls.def gives create_module no aarch64 number, but aarch64 has __NR_create_module"
#endif
#if defined(__aarch64__) && defined(__NR_dup2)
#error "syscalls.def gives dup2 no aarch64 number, but aarch64 has __NR_dup2"
#endif
#if defined(__aarch64__) && defined(__NR_epoll_create)
#error "syscalls.def gives epoll_create no aarch64 number, but aarch64 has __NR_epoll_create"
#endif
#if defined(__aarch64__) && defined(__NR_epoll_wait)
#error "syscalls.def gives epoll_wait no aarch64 number, but aarch64 has __NR_epoll_wait"
#endif
#if defined(__aarch64__) && defined(__NR_eventfd)
#error "syscalls.def gives eventfd no aarch64 number, but aarch64 has __NR_eventfd"
#endif
#if defined(__aarch64__) && defined(__NR_fork)
#error "syscalls.def gives fork no aarch64 number, but aarch64 has __NR_fork"
#endif
#if defined(__aarch64__) && defined(__NR_futimesat)
#error "syscalls.def gives futimesat no aarch64 number, but aarch64 has __NR_futimesat"
#endif
#if defined(__aarch64__) && defined(__NR_get_kernel_syms)
#error "syscalls.def gives get_kernel_syms no aarch64 number, but aarch64 has __NR_get_kernel_syms"
#endif
#if defined(__aarch64__) && defined(__NR_get_thread_area)
#error "syscalls.def gives get_thread_area no aarch64 number, but aarch64 has __NR_get_thread_area"
#endif
#if defined(__aarch64__) && defined(__NR_getdents)
#error "syscalls.def gives getdents no aarch64 number, but aarch64 has __NR_getdents"
#endif
#if defined(__aarch64__) && defined(__NR_getpgrp)
#error "syscalls.def gives getpgrp no aarch64 number, but aarch64 has __NR_getpgrp"
#endif
#if defined(__aarch64__) && defined(__NR_inotify_init)
#error "syscalls.def gives inotify_init no aarch64 number, but aarch64 has __NR_inotify_init"
#endif
#if defined(__aarch64__) && defined(__NR_ioperm)
#error "syscalls.def gives ioperm no aarch64 number, but aarch64 has __NR_ioperm"
#endif
#if defined(__aarch64__) && defined(__NR_iopl)
#error "syscalls.def gives iopl no aarch64 number, but aarch64 has __NR_iopl"
#endif
#if defined(__aarch64__) && defined(__NR_lchown)
#error "syscalls.def gives lchown no aarch64 number, but aarch64 has __NR_lchown"
#endif
#if defined(__aarch64__) && defined(__NR_link)
#error "syscalls.def gives link no aarch64 number, but aarch64 has __NR_link"
#endif
#if defined(__aarch64__) && defined(__NR_lstat)
#error "syscalls.def gives lstat no aarch64 number, but aarch64 has __NR_lstat"
#endif
#if defined(__aarch64__) && defined(__NR_mkdir)
#error "syscalls.def gives mkdir no aarch64 number, but aarch64 has __NR_mkdir"
#endif
#if defined(__aarch64__) && defined(__NR_mknod)
#error "syscalls.def gives mknod no aarch64 number, but aarch64 has __NR_mknod"
#endif
#if defined(__aarch64__) && defined(__NR_pause)
#error "syscalls.def gives pause no aarch64 number, but aarch64 has __NR_pause"
#endif
#if defined(__aarch64__) && defined(__NR_pipe)
#error "syscalls.def gives pipe no aarch64 number, but aarch64 has __NR_pipe"
#endif
#if defined(__aarch64__) && defined(__NR_poll)
#error "syscalls.def gives poll no aarch64 number, but aarch64 has __NR_poll"
#endif
#if defined(__aarch64__) && defined(__NR_query_module)
#error "syscalls.def gives query_module no aarch64 number, but aarch64 has __NR_query_module"
#endif
#if defined(__aarch64__) && defined(__NR_readlink)
#error "syscalls.def gives readlink no aarch64 number, but aarch64 has __NR_readlink"
#endif
#if defined(__aarch64__) && defined(__NR_rename)
#error "syscalls.def gives rename no aarch64 number, but aarch64 has __NR_rename"
#endif
#if defined(__aarch64__) && defined(__NR_rmdir)
#error "syscalls.def gives rmdir no aarch64 number, but aarch64 has __NR_rmdir"
#endif
#if defined(__aarch64__) && defined(__NR_select)
#error "syscalls.def gives select no aarch64 number, but aarch64 has __NR_select"
#endif
#if defined(__aarch64__) && defined(__NR_set_thread_area)
#error "syscalls.def gives set_thread_area no aarch64 number, but aarch64 has __NR_set_thread_area"
#endif
#if defined(__aarch64__) && defined(__NR_signalfd)
#error "syscalls.def gives signalfd no aarch64 number, but aarch64 has __NR_signalfd"
#endif
#if defined(__aarch64__) && defined(__NR_stat)
#error "syscalls.def gives stat no aarch64 number, but aarch64 has __NR_stat"
#endif
#if defined(__aarch64__) && defined(__NR_symlink)
#error "syscalls.def gives symlink no aarch64 number, but aarch64 has __NR_symlink"
#endif
#if defined(__aarch64__) && defined(__NR_sysfs)
#error "syscalls.def gives sysfs no aarch64 number, but aarch64 has __NR_sysfs"
#endif
#if defined(__aarch64__) && defined(__NR_time)
#error "syscalls.def gives time no aarch64 number, but aarch64 has __NR_time"
#endif
#if defined(__aarch64__) && defined(__NR_unlink)
#error "syscalls.def gives unlink no aarch64 number, but aarch64 has __NR_unlink"
#endif
#if defined(__aarch64__) && defined(__NR_uselib)
#error "syscalls.def gives uselib no aarch64 number, but aarch64 has __NR_uselib"
#endif
#if defined(__aarch64__) && defined(__NR_ustat)
#error "syscalls.def gives ustat no aarch64 number, but aarch64 has __NR_ustat"
#endif
#if defined(__aarch64__) && defined(__NR_utime)
#error "syscalls.def gives utime no aarch64 number, but aarch64 has __NR_utime"
#endif
#if defined(__aarch64__) && defined(__NR_utimes)
#error "syscalls.def gives utimes no aarch64 number, but aarch64 has __NR_utimes"
#endif
#if defined(__aarch64__) && defined(__NR_vfork)
#error "syscalls.def gives vfork no aarch64 number, but aarch64 has __NR_vfork"
#endif
/* END GENERATED abi-syscall-table */

#if defined(__x86_64__)
#define CHECK_TABLE_NR(name) \
    _Static_assert(LC_SYS_X86_64_##name == __NR_##name, "LC_SYS_X86_64_" #name " differs from __NR_" #name);
#define CHECK_TABLE_NONE(name) \
    _Static_assert(LC_SYS_X86_64_##name == -1, "LC_SYS_X86_64_" #name " is not -1");
#define CHECK_TABLE_SYS(name) \
    _Static_assert(SYS_##name == LC_SYS_X86_64_##name, "SYS_" #name " differs from LC_SYS_X86_64_" #name);
TABLE_X86_64(CHECK_TABLE_NR)
TABLE_X86_64_NONE(CHECK_TABLE_NONE)
SYSCALLS_X86_64_ONLY(CHECK_TABLE_SYS)
_Static_assert(AUDIT_ARCH_X86_64 == 0xc000003eU, "AUDIT_ARCH_X86_64 differs from the kernel's");
#elif defined(__aarch64__)
#define CHECK_TABLE_NR(name) \
    _Static_assert(LC_SYS_AARCH64_##name == __NR_##name, "LC_SYS_AARCH64_" #name " differs from __NR_" #name);
#define CHECK_TABLE_NONE(name) \
    _Static_assert(LC_SYS_AARCH64_##name == -1, "LC_SYS_AARCH64_" #name " is not -1");
#define CHECK_TABLE_SYS(name) \
    _Static_assert(SYS_##name == LC_SYS_AARCH64_##name, "SYS_" #name " differs from LC_SYS_AARCH64_" #name);
TABLE_AARCH64(CHECK_TABLE_NR)
TABLE_AARCH64_NONE(CHECK_TABLE_NONE)
SYSCALLS_AARCH64_ONLY(CHECK_TABLE_SYS)
_Static_assert(AUDIT_ARCH_AARCH64 == 0xc00000b7U, "AUDIT_ARCH_AARCH64 differs from the kernel's");
#endif
SYSCALLS(CHECK_TABLE_SYS)

/* --- Errno values --- */

/* The errnos of syscalls.def, without their leading E. */
/* BEGIN GENERATED abi-errnos: from syscalls.def by tools/gensyscalls.sh */
#define ERRNOS(X)                                                           \
    X(PERM) X(NOENT) X(SRCH) X(INTR) X(IO) X(NXIO) X(2BIG) X(NOEXEC)        \
    X(BADF) X(CHILD) X(AGAIN) X(NOMEM) X(ACCES) X(FAULT) X(NOTBLK) X(BUSY)  \
    X(EXIST) X(XDEV) X(NODEV) X(NOTDIR) X(ISDIR) X(INVAL) X(NFILE) X(MFILE) \
    X(NOTTY) X(TXTBSY) X(FBIG) X(NOSPC) X(SPIPE) X(ROFS) X(MLINK) X(PIPE)   \
    X(DOM) X(RANGE) X(DEADLK) X(NAMETOOLONG) X(NOLCK) X(NOSYS) X(NOTEMPTY)  \
    X(LOOP) X(WOULDBLOCK) X(NOMSG) X(IDRM) X(CHRNG) X(L2NSYNC) X(L3HLT)     \
    X(L3RST) X(LNRNG) X(UNATCH) X(NOCSI) X(L2HLT) X(BADE) X(BADR) X(XFULL)  \
    X(NOANO) X(BADRQC) X(BADSLT) X(DEADLOCK) X(BFONT) X(NOSTR) X(NODATA)    \
    X(TIME) X(NOSR) X(NONET) X(NOPKG) X(REMOTE) X(NOLINK) X(ADV) X(SRMNT)   \
    X(COMM) X(PROTO) X(MULTIHOP) X(DOTDOT) X(BADMSG) X(OVERFLOW) X(NOTUNIQ) \
    X(BADFD) X(REMCHG) X(LIBACC) X(LIBBAD) X(LIBSCN) X(LIBMAX) X(LIBEXEC)   \
    X(ILSEQ) X(RESTART) X(STRPIPE) X(USERS) X(NOTSOCK) X(DESTADDRREQ)       \
    X(MSGSIZE) X(PROTOTYPE) X(NOPROTOOPT) X(PROTONOSUPPORT)                 \
    X(SOCKTNOSUPPORT) X(OPNOTSUPP) X(PFNOSUPPORT) X(AFNOSUPPORT)            \
    X(ADDRINUSE) X(ADDRNOTAVAIL) X(NETDOWN) X(NETUNREACH) X(NETRESET)       \
    X(CONNABORTED) X(CONNRESET) X(NOBUFS) X(ISCONN) X(NOTCONN) X(SHUTDOWN)  \
    X(TOOMANYREFS) X(TIMEDOUT) X(CONNREFUSED) X(HOSTDOWN) X(HOSTUNREACH)    \
    X(ALREADY) X(INPROGRESS) X(STALE) X(UCLEAN) X(NOTNAM) X(NAVAIL)         \
    X(ISNAM) X(REMOTEIO) X(DQUOT) X(NOMEDIUM) X(MEDIUMTYPE) X(CANCELED)     \
    X(NOKEY) X(KEYEXPIRED) X(KEYREVOKED) X(KEYREJECTED) X(OWNERDEAD)        \
    X(NOTRECOVERABLE) X(RFKILL) X(HWPOISON)
/* END GENERATED abi-errnos */

#define CHECK_ERRNO(name) \
    _Static_assert(LC_ERR_##name == E##name, "LC_ERR_" #name " differs from E" #name);
ERRNOS(CHECK_ERRNO)

/* --- Structs the kernel reads or writes --- */

/* lightc's type t has the size of the kernel's type k. */
#define SAME_SIZE(t, k)                                                     \
    _Static_assert(sizeof(t) == sizeof(k),                                  \
                   "sizeof(" #t ") differs from sizeof(" #k ")");

/* Field f of t is at the offset of field kf of k, and as large. */
#define SAME_FIELD(t, f, k, kf)                                             \
    SAME_OFFSET(t, f, k, kf)                                                \
    _Static_assert(sizeof(((t *)0)->f) == sizeof(((k *)0)->kf),             \
                   #t "." #f " differs in size from " #k "." #kf);

/* Field f of t starts where field kf of k does: for padding. */
#define SAME_OFFSET(t, f, k, kf)                                            \
    _Static_assert(offsetof(t, f) == offsetof(k, kf),                       \
                   #t "." #f " is not at the offset of " #k "." #kf);

/* clock_gettime and nanosleep take a struct __kernel_timespec. */
SAME_SIZE(lc_timespec, struct __kernel_timespec)
SAME_FIELD(lc_timespec, seconds, struct __kernel_timespec, tv_sec)
SAME_FIELD(lc_timespec, nanoseconds, struct __kernel_timespec, tv_nsec)

/* timerfd_settime reads and writes a struct __kernel_itimerspec. */
SAME_SIZE(lc_timer_spec, struct __kernel_itimerspec)
SAME_FIELD(lc_timer_spec, interval, struct __kernel_itimerspec, it_interval)
SAME_FIELD(lc_timer_spec, value, struct __kernel_itimerspec, it_value)

/* sigaltstack reads and writes a stack_t. */
SAME_SIZE(lc_signal_stack, stack_t)
SAME_FIELD(lc_signal_stack, base, stack_t, ss_sp)
SAME_FIELD(lc_signal_stack, flags, stack_t, ss_flags)
SAME_FIELD(lc_signal_stack, size, stack_t, ss_size)

/* rt_sigaction copies the whole struct in and out. */
SAME_SIZE(lc_kernel_sigaction, struct sigaction)
SAME_FIELD(lc_kernel_sigaction, handler, struct sigaction, sa_handler)
SAME_FIELD(lc_kernel_sigaction, flags, struct sigaction, sa_flags)
SAME_FIELD(lc_kernel_sigaction, restorer, struct sigaction, sa_restorer)
SAME_FIELD(lc_kernel_sigaction, mask, struct sigaction, sa_mask)

/* A read from a signalfd gives one struct signalfd_siginfo per signal. */
SAME_SIZE(lc_signal_info, struct signalfd_siginfo)
SAME_FIELD(lc_signal_info, signal, struct signalfd_siginfo, ssi_signo)
SAME_FIELD(lc_signal_info, error, struct signalfd_siginfo, ssi_errno)
SAME_FIELD(lc_signal_info, code, struct signalfd_siginfo, ssi_code)
SAME_FIELD(lc_signal_info, pid, struct signalfd_siginfo, ssi_pid)
SAME_FIELD(lc_signal_info, uid, struct signalfd_siginfo, ssi_uid)
SAME_FIELD(lc_signal_info, fd, struct signalfd_siginfo, ssi_fd)
SAME_FIELD(lc_signal_info, tid, struct signalfd_siginfo, ssi_tid)
SAME_FIELD(lc_signal_info, band, struct signalfd_siginfo, ssi_band)
SAME_FIELD(lc_signal_info, overrun, struct signalfd_siginfo, ssi_overrun)
SAME_FIELD(lc_signal_info, trapno, struct signalfd_siginfo, ssi_trapno)
SAME_FIELD(lc_signal_info, status, struct signalfd_siginfo, ssi_status)
SAME_FIELD(lc_signal_info, int_val, struct signalfd_siginfo, ssi_int)
SAME_FIELD(lc_signal_info, ptr_val, struct signalfd_siginfo, ssi_ptr)
SAME_FIELD(lc_signal_info, utime, struct signalfd_siginfo, ssi_utime)
SAME_FIELD(lc_signal_info, stime, struct signalfd_siginfo, ssi_stime)
SAME_FIELD(lc_signal_info, addr, struct signalfd_siginfo, ssi_addr)
SAME_FIELD(lc_signal_info, addr_lsb, struct signalfd_siginfo, ssi_addr_lsb)
SAME_FIELD(lc_signal_info, _pad2, struct signalfd_siginfo, __pad2)
SAME_FIELD(lc_signal_info, syscall, struct signalfd_siginfo, ssi_syscall)
SAME_FIELD(lc_signal_info, call_addr, struct signalfd_siginfo, ssi_call_addr)
SAME_FIELD(lc_signal_info, arch, struct signalfd_siginfo, ssi_arch)
SAME_FIELD(lc_signal_info, _pad, struct signalfd_siginfo, __pad)

/* bind, connect, accept4, sendto and recvfrom take the socket addresses. */
SAME_SIZE(lc_socket_address, struct sockaddr_in)
SAME_FIELD(lc_socket_address, family, struct sockaddr_in, sin_family)
SAME_FIELD(lc_socket_address, port, struct sockaddr_in, sin_port)
SAME_FIELD(lc_socket_address, addr, struct sockaddr_in, sin_addr)
SAME_FIELD(lc_socket_address, _pad, struct sockaddr_in, __pad)

SAME_SIZE(lc_socket_address6, struct sockaddr_in6)
SAME_FIELD(lc_socket_address6, family, struct sockaddr_in6, sin6_family)
SAME_FIELD(lc_socket_address6, port, struct sockaddr_in6, sin6_port)
SAME_FIELD(lc_socket_address6, flowinfo, struct sockaddr_in6, sin6_flowinfo)
SAME_FIELD(lc_socket_address6, addr, struct sockaddr_in6, sin6_addr)
SAME_FIELD(lc_socket_address6, scope_id, struct sockaddr_in6, sin6_scope_id)

/* statfs and fstatfs fill a struct statfs, whose fields are all of the
 * kernel's long on both arches, but f_fsid, a __kernel_fsid_t of two ints. */
SAME_SIZE(lc_statfs, struct statfs)
SAME_FIELD(lc_statfs, type, struct statfs, f_type)
SAME_FIELD(lc_statfs, block_size, struct statfs, f_bsize)
SAME_FIELD(lc_statfs, blocks, struct statfs, f_blocks)
SAME_FIELD(lc_statfs, blocks_free, struct statfs, f_bfree)
SAME_FIELD(lc_statfs, blocks_available, struct statfs, f_bavail)
SAME_FIELD(lc_statfs, files, struct statfs, f_files)
SAME_FIELD(lc_statfs, files_free, struct statfs, f_ffree)
SAME_FIELD(lc_statfs, fsid, struct statfs, f_fsid)
SAME_FIELD(lc_statfs, name_max, struct statfs, f_namelen)
SAME_FIELD(lc_statfs, fragment_size, struct statfs, f_frsize)
SAME_FIELD(lc_statfs, flags, struct statfs, f_flags)
SAME_FIELD(lc_statfs, spare, struct statfs, f_spare)

/* fcntl's record locks read and write a struct flock (<asm-generic/fcntl.h>,
 * which neither arch replaces). */
SAME_SIZE(lc_flock, struct flock)
SAME_FIELD(lc_flock, type, struct flock, l_type)
SAME_FIELD(lc_flock, whence, struct flock, l_whence)
SAME_FIELD(lc_flock, start, struct flock, l_start)
SAME_FIELD(lc_flock, length, struct flock, l_len)
SAME_FIELD(lc_flock, pid, struct flock, l_pid)

/* openat2 reads a struct open_how, of the size it is given (<linux/openat2.h>). */
SAME_SIZE(lc_open_how, struct open_how)
SAME_FIELD(lc_open_how, flags, struct open_how, flags)
SAME_FIELD(lc_open_how, mode, struct open_how, mode)
SAME_FIELD(lc_open_how, resolve, struct open_how, resolve)
/* mount_setattr reads a struct mount_attr (<linux/mount.h>), whose size
 * the call takes beside it, so lc_mount_attr must be the size of the
 * first version, which every kernel from 5.12 takes. */
SAME_SIZE(lc_mount_attr, struct mount_attr)
_Static_assert(sizeof(lc_mount_attr) == MOUNT_ATTR_SIZE_VER0,
               "lc_mount_attr is not MOUNT_ATTR_SIZE_VER0 bytes");
SAME_FIELD(lc_mount_attr, set, struct mount_attr, attr_set)
SAME_FIELD(lc_mount_attr, clear, struct mount_attr, attr_clr)
SAME_FIELD(lc_mount_attr, propagation, struct mount_attr, propagation)
SAME_FIELD(lc_mount_attr, userns_fd, struct mount_attr, userns_fd)

/*
 * src/kernel.h: io_uring. The kernel's sqe ends in a union whose first
 * member is addr3, so lightc's _pad starts there. user_addr, Linux 6.5's
 * name for the last field of the ring offsets, is lightc's resv2.
 */
SAME_SIZE(io_uring_sqe, struct io_uring_sqe)
SAME_FIELD(io_uring_sqe, opcode, struct io_uring_sqe, opcode)
SAME_FIELD(io_uring_sqe, flags, struct io_uring_sqe, flags)
SAME_FIELD(io_uring_sqe, ioprio, struct io_uring_sqe, ioprio)
SAME_FIELD(io_uring_sqe, fd, struct io_uring_sqe, fd)
SAME_FIELD(io_uring_sqe, off, struct io_uring_sqe, off)
SAME_FIELD(io_uring_sqe, addr, struct io_uring_sqe, addr)
SAME_FIELD(io_uring_sqe, len, struct io_uring_sqe, len)
SAME_FIELD(io_uring_sqe, rw_flags, struct io_uring_sqe, rw_flags)
SAME_FIELD(io_uring_sqe, user_data, struct io_uring_sqe, user_data)
SAME_FIELD(io_uring_sqe, buf_index, struct io_uring_sqe, buf_index)
SAME_FIELD(io_uring_sqe, personality, struct io_uring_sqe, personality)
SAME_FIELD(io_uring_sqe, splice_fd_in, struct io_uring_sqe, splice_fd_in)
SAME_OFFSET(io_uring_sqe, _pad, struct io_uring_sqe, addr3)

SAME_SIZE(io_uring_cqe, struct io_uring_cqe)
SAME_FIELD(io_uring_cqe, user_data, struct io_uring_cqe, user_data)
SAME_FIELD(io_uring_cqe, res, struct io_uring_cqe, res)
SAME_FIELD(io_uring_cqe, flags, struct io_uring_cqe, flags)

SAME_SIZE(io_sqring_offsets, struct io_sqring_offsets)
SAME_FIELD(io_sqring_offsets, head, struct io_sqring_offsets, head)
SAME_FIELD(io_sqring_offsets, tail, struct io_sqring_offsets, tail)
SAME_FIELD(io_sqring_offsets, ring_mask, struct io_sqring_offsets, ring_mask)
SAME_FIELD(io_sqring_offsets, ring_entries, struct io_sqring_offsets, ring_entries)
SAME_FIELD(io_sqring_offsets, flags, struct io_sqring_offsets, flags)
SAME_FIELD(io_sqring_offsets, dropped, struct io_sqring_offsets, dropped)
SAME_FIELD(io_sqring_offsets, array, struct io_sqring_offsets, array)
SAME_FIELD(io_sqring_offsets, resv1, struct io_sqring_offsets, resv1)
SAME_FIELD(io_sqring_offsets, resv2, struct io_sqring_offsets, user_addr)

SAME_SIZE(io_cqring_offsets, struct io_cqring_offsets)
SAME_FIELD(io_cqring_offsets, head, struct io_cqring_offsets, head)
SAME_FIELD(io_cqring_offsets, tail, struct io_cqring_offsets, tail)
SAME_FIELD(io_cqring_offsets, ring_mask, struct io_cqring_offsets, ring_mask)
SAME_FIELD(io_cqring_offsets, ring_entries, struct io_cqring_offsets, ring_entries)
SAME_FIELD(io_cqring_offsets, overflow, struct io_cqring_offsets, overflow)
SAME_FIELD(io_cqring_offsets, cqes, struct io_cqring_offsets, cqes)
SAME_FIELD(io_cqring_offsets, flags, struct io_cqring_offsets, flags)
SAME_FIELD(io_cqring_offsets, resv1, struct io_cqring_offsets, resv1)
SAME_FIELD(io_cqring_offsets, resv2, struct io_cqring_offsets, user_addr)

SAME_SIZE(io_uring_params, struct io_uring_params)
SAME_FIELD(io_uring_params, sq_entries, struct io_uring_params, sq_entries)
SAME_FIELD(io_uring_params, cq_entries, struct io_uring_params, cq_entries)
SAME_FIELD(io_uring_params, flags, struct io_uring_params, flags)
SAME_FIELD(io_uring_params, sq_thread_cpu, struct io_uring_params, sq_thread_cpu)
SAME_FIELD(io_uring_params, sq_thread_idle, struct io_uring_params, sq_thread_idle)
SAME_FIELD(io_uring_params, features, struct io_uring_params, features)
SAME_FIELD(io_uring_params, wq_fd, struct io_uring_params, wq_fd)
SAME_FIELD(io_uring_params, resv, struct io_uring_params, resv)
SAME_FIELD(io_uring_params, sq_off, struct io_uring_params, sq_off)
SAME_FIELD(io_uring_params, cq_off, struct io_uring_params, cq_off)

/* IORING_OP_TIMEOUT reads a struct __kernel_timespec. */
SAME_SIZE(lio_kernel_timespec, struct __kernel_timespec)
SAME_FIELD(lio_kernel_timespec, tv_sec, struct __kernel_timespec, tv_sec)
SAME_FIELD(lio_kernel_timespec, tv_nsec, struct __kernel_timespec, tv_nsec)

/* src/lightio_kernel.h: lightio's own copy, which its IORING_OP_TIMEOUTs
 * read. */
SAME_SIZE(lio_timespec, struct __kernel_timespec)
SAME_FIELD(lio_timespec, tv_sec, struct __kernel_timespec, tv_sec)
SAME_FIELD(lio_timespec, tv_nsec, struct __kernel_timespec, tv_nsec)

/*
 * src/kernel.h: getdents64's records. No UAPI header defines struct
 * linux_dirent64 (fs/readdir.c does, and getdents64(2) documents it), so
 * this checks it against the offsets and sizes the kernel's has on every
 * arch.
 */
#define AT_OFFSET(t, f, offset, size)                                       \
    _Static_assert(offsetof(t, f) == (offset),                              \
                   #t "." #f " is not at offset " #offset);                 \
    _Static_assert(sizeof(((t *)0)->f) == (size),                           \
                   #t "." #f " is not " #size " bytes");
AT_OFFSET(struct linux_dirent64, d_ino, 0, 8)
AT_OFFSET(struct linux_dirent64, d_off, 8, 8)
AT_OFFSET(struct linux_dirent64, d_reclen, 16, 2)
AT_OFFSET(struct linux_dirent64, d_type, 18, 1)
_Static_assert(offsetof(struct linux_dirent64, d_name) == 19,
               "struct linux_dirent64.d_name is not at offset 19");

/*
 * src/kernel.h: statx fills the whole struct, and lc_file_stat and its kin
 * read the fields up to stx_mnt_id. lightc's _rest is the UAPI's fields
 * from stx_dio_mem_align on, which Linux 6.1 added.
 */
SAME_SIZE(struct lightc_statx_timestamp, struct statx_timestamp)
SAME_FIELD(struct lightc_statx_timestamp, tv_sec, struct statx_timestamp, tv_sec)
SAME_FIELD(struct lightc_statx_timestamp, tv_nsec, struct statx_timestamp, tv_nsec)
SAME_FIELD(struct lightc_statx_timestamp, _reserved, struct statx_timestamp, __reserved)

SAME_SIZE(struct lightc_statx, struct statx)
SAME_FIELD(struct lightc_statx, stx_mask, struct statx, stx_mask)
SAME_FIELD(struct lightc_statx, stx_blksize, struct statx, stx_blksize)
SAME_FIELD(struct lightc_statx, stx_attributes, struct statx, stx_attributes)
SAME_FIELD(struct lightc_statx, stx_nlink, struct statx, stx_nlink)
SAME_FIELD(struct lightc_statx, stx_uid, struct statx, stx_uid)
SAME_FIELD(struct lightc_statx, stx_gid, struct statx, stx_gid)
SAME_FIELD(struct lightc_statx, stx_mode, struct statx, stx_mode)
SAME_FIELD(struct lightc_statx, _spare0, struct statx, __spare0)
SAME_FIELD(struct lightc_statx, stx_ino, struct statx, stx_ino)
SAME_FIELD(struct lightc_statx, stx_size, struct statx, stx_size)
SAME_FIELD(struct lightc_statx, stx_blocks, struct statx, stx_blocks)
SAME_FIELD(struct lightc_statx, stx_attributes_mask, struct statx, stx_attributes_mask)
SAME_FIELD(struct lightc_statx, stx_atime, struct statx, stx_atime)
SAME_FIELD(struct lightc_statx, stx_btime, struct statx, stx_btime)
SAME_FIELD(struct lightc_statx, stx_ctime, struct statx, stx_ctime)
SAME_FIELD(struct lightc_statx, stx_mtime, struct statx, stx_mtime)
SAME_FIELD(struct lightc_statx, stx_rdev_major, struct statx, stx_rdev_major)
SAME_FIELD(struct lightc_statx, stx_rdev_minor, struct statx, stx_rdev_minor)
SAME_FIELD(struct lightc_statx, stx_dev_major, struct statx, stx_dev_major)
SAME_FIELD(struct lightc_statx, stx_dev_minor, struct statx, stx_dev_minor)
SAME_FIELD(struct lightc_statx, stx_mnt_id, struct statx, stx_mnt_id)
SAME_OFFSET(struct lightc_statx, _rest, struct statx, stx_dio_mem_align)

/* src/kernel.h: writev reads an array of struct iovec, for log.c. */
SAME_SIZE(struct lightc_iovec, struct iovec)
SAME_FIELD(struct lightc_iovec, iov_base, struct iovec, iov_base)
SAME_FIELD(struct lightc_iovec, iov_len, struct iovec, iov_len)

/* rt_sigprocmask, rt_sigaction and signalfd4 take a sigset_t of 8 bytes,
 * whose bit n - 1 is signal n: lc_signal_set is one. */
SAME_SIZE(lc_signal_set, sigset_t)
AT_OFFSET(lc_signal_set, bits, 0, 8)

/*
 * waitid writes a child's siginfo_t with the UAPI's si_* names, which are
 * the fields of _sifields._kill and _sifields._sigchld, and its struct
 * rusage. pidfd_send_signal reads a queued signal's siginfo_t, whose
 * fields after si_code are those of _sifields._rt.
 */
SAME_SIZE(lc_child_info, siginfo_t)
SAME_FIELD(lc_child_info, signal, siginfo_t, si_signo)
SAME_FIELD(lc_child_info, error, siginfo_t, si_errno)
SAME_FIELD(lc_child_info, code, siginfo_t, si_code)
SAME_FIELD(lc_child_info, pid, siginfo_t, si_pid)
SAME_FIELD(lc_child_info, uid, siginfo_t, si_uid)
SAME_FIELD(lc_child_info, status, siginfo_t, si_status)

SAME_SIZE(lc_queued_signal, siginfo_t)
SAME_FIELD(lc_queued_signal, signal, siginfo_t, si_signo)
SAME_FIELD(lc_queued_signal, error, siginfo_t, si_errno)
SAME_FIELD(lc_queued_signal, code, siginfo_t, si_code)
SAME_FIELD(lc_queued_signal, pid, siginfo_t, _sifields._rt._pid)
SAME_FIELD(lc_queued_signal, uid, siginfo_t, _sifields._rt._uid)
SAME_FIELD(lc_queued_signal, value, siginfo_t, si_value)

/* capget and capset read a struct __user_cap_header_struct and read or
 * write an array of struct __user_cap_data_struct (<linux/capability.h>). */
SAME_SIZE(lc_cap_header, struct __user_cap_header_struct)
SAME_FIELD(lc_cap_header, version, struct __user_cap_header_struct, version)
SAME_FIELD(lc_cap_header, pid, struct __user_cap_header_struct, pid)
SAME_SIZE(lc_cap_data, struct __user_cap_data_struct)
SAME_FIELD(lc_cap_data, effective, struct __user_cap_data_struct, effective)
SAME_FIELD(lc_cap_data, permitted, struct __user_cap_data_struct, permitted)
SAME_FIELD(lc_cap_data, inheritable, struct __user_cap_data_struct, inheritable)

SAME_SIZE(lc_resource_usage, struct rusage)
SAME_FIELD(lc_resource_usage, user_seconds, struct rusage, ru_utime.tv_sec)
SAME_FIELD(lc_resource_usage, user_microseconds, struct rusage, ru_utime.tv_usec)
SAME_FIELD(lc_resource_usage, system_seconds, struct rusage, ru_stime.tv_sec)
SAME_FIELD(lc_resource_usage, system_microseconds, struct rusage, ru_stime.tv_usec)
SAME_FIELD(lc_resource_usage, max_resident_kib, struct rusage, ru_maxrss)
SAME_FIELD(lc_resource_usage, shared_kib, struct rusage, ru_ixrss)
SAME_FIELD(lc_resource_usage, data_kib, struct rusage, ru_idrss)
SAME_FIELD(lc_resource_usage, stack_kib, struct rusage, ru_isrss)
SAME_FIELD(lc_resource_usage, minor_faults, struct rusage, ru_minflt)
SAME_FIELD(lc_resource_usage, major_faults, struct rusage, ru_majflt)
SAME_FIELD(lc_resource_usage, swaps, struct rusage, ru_nswap)
SAME_FIELD(lc_resource_usage, blocks_in, struct rusage, ru_inblock)
SAME_FIELD(lc_resource_usage, blocks_out, struct rusage, ru_oublock)
SAME_FIELD(lc_resource_usage, messages_sent, struct rusage, ru_msgsnd)
SAME_FIELD(lc_resource_usage, messages_received, struct rusage, ru_msgrcv)
SAME_FIELD(lc_resource_usage, signals, struct rusage, ru_nsignals)
SAME_FIELD(lc_resource_usage, voluntary_switches, struct rusage, ru_nvcsw)
SAME_FIELD(lc_resource_usage, involuntary_switches, struct rusage, ru_nivcsw)

/* ppoll reads an array of struct pollfd and writes each one's revents. */
SAME_SIZE(lc_pollfd, struct pollfd)
SAME_FIELD(lc_pollfd, fd, struct pollfd, fd)
SAME_FIELD(lc_pollfd, events, struct pollfd, events)
SAME_FIELD(lc_pollfd, revents, struct pollfd, revents)

/* TCGETS and TCSETS read and write the kernel's struct termios of
 * <asm-generic/termbits.h>, which both arches use: 36 bytes, with no
 * speeds, unlike the C library's. TIOCGWINSZ and TIOCSWINSZ take a struct
 * winsize (<asm-generic/termios.h>). */
SAME_SIZE(lc_termios, struct termios)
SAME_FIELD(lc_termios, input_flags, struct termios, c_iflag)
SAME_FIELD(lc_termios, output_flags, struct termios, c_oflag)
SAME_FIELD(lc_termios, control_flags, struct termios, c_cflag)
SAME_FIELD(lc_termios, local_flags, struct termios, c_lflag)
SAME_FIELD(lc_termios, line_discipline, struct termios, c_line)
SAME_FIELD(lc_termios, control_characters, struct termios, c_cc)

SAME_SIZE(lc_winsize, struct winsize)
SAME_FIELD(lc_winsize, rows, struct winsize, ws_row)
SAME_FIELD(lc_winsize, columns, struct winsize, ws_col)
SAME_FIELD(lc_winsize, width_pixels, struct winsize, ws_xpixel)
SAME_FIELD(lc_winsize, height_pixels, struct winsize, ws_ypixel)

/*
 * bpf reads a union bpf_attr (<linux/bpf.h>) as long as the size it is
 * given, and takes the rest as 0: lc_bpf_prog_load is its part that
 * BPF_PROG_LOAD reads, to the end of prog_name, and lc_bpf_prog_attach
 * the part that BPF_PROG_ATTACH reads, to the end of attach_flags. Each
 * pointer of lc_bpf_prog_load is one of the union's __aligned_u64 fields,
 * which are as large on both arches.
 */
SAME_FIELD(lc_bpf_prog_load, program_type, union bpf_attr, prog_type)
SAME_FIELD(lc_bpf_prog_load, instruction_count, union bpf_attr, insn_cnt)
SAME_FIELD(lc_bpf_prog_load, instructions, union bpf_attr, insns)
SAME_FIELD(lc_bpf_prog_load, license, union bpf_attr, license)
SAME_FIELD(lc_bpf_prog_load, log_level, union bpf_attr, log_level)
SAME_FIELD(lc_bpf_prog_load, log_size, union bpf_attr, log_size)
SAME_FIELD(lc_bpf_prog_load, log_buffer, union bpf_attr, log_buf)
SAME_FIELD(lc_bpf_prog_load, kernel_version, union bpf_attr, kern_version)
SAME_FIELD(lc_bpf_prog_load, flags, union bpf_attr, prog_flags)
SAME_FIELD(lc_bpf_prog_load, name, union bpf_attr, prog_name)
_Static_assert(sizeof(lc_bpf_prog_load) == offsetof(union bpf_attr, prog_name) + BPF_OBJ_NAME_LEN,
               "lc_bpf_prog_load does not end where union bpf_attr's prog_name does");

SAME_FIELD(lc_bpf_prog_attach, target_fd, union bpf_attr, target_fd)
SAME_FIELD(lc_bpf_prog_attach, program_fd, union bpf_attr, attach_bpf_fd)
SAME_FIELD(lc_bpf_prog_attach, attach_type, union bpf_attr, attach_type)
SAME_FIELD(lc_bpf_prog_attach, flags, union bpf_attr, attach_flags)
_Static_assert(sizeof(lc_bpf_prog_attach) ==
                   offsetof(union bpf_attr, attach_flags) + sizeof(((union bpf_attr *)0)->attach_flags),
               "lc_bpf_prog_attach does not end where union bpf_attr's attach_flags does");

/*
 * struct bpf_insn's registers are the bit-fields dst_reg and src_reg,
 * which offsetof cannot see: lc_bpf_insn's registers is the byte between
 * code and off, where they are. test_bpf's test_registers_as_the_kernel_
 * lays_them_out reads the nibbles back through a struct declared as the
 * kernel declares struct bpf_insn, and its programs show the kernel reads
 * them so.
 */
SAME_SIZE(lc_bpf_insn, struct bpf_insn)
SAME_FIELD(lc_bpf_insn, code, struct bpf_insn, code)
_Static_assert(offsetof(lc_bpf_insn, registers) == offsetof(struct bpf_insn, code) + 1 &&
               offsetof(lc_bpf_insn, registers) + 1 == offsetof(struct bpf_insn, off),
               "lc_bpf_insn.registers is not the byte between struct bpf_insn's code and off");
SAME_FIELD(lc_bpf_insn, offset, struct bpf_insn, off)
SAME_FIELD(lc_bpf_insn, immediate, struct bpf_insn, imm)

/* A device program's context. */
SAME_SIZE(lc_bpf_cgroup_dev_ctx, struct bpf_cgroup_dev_ctx)
SAME_FIELD(lc_bpf_cgroup_dev_ctx, access_type, struct bpf_cgroup_dev_ctx, access_type)
SAME_FIELD(lc_bpf_cgroup_dev_ctx, major, struct bpf_cgroup_dev_ctx, major)
SAME_FIELD(lc_bpf_cgroup_dev_ctx, minor, struct bpf_cgroup_dev_ctx, minor)

/*
 * src/kernel.h: the siginfo_t the kernel gives a handler of SA_SIGINFO,
 * for signal.c, which fills an lc_signal_info from it. Each field is
 * checked against the UAPI's si_* macro for it where there is one, which
 * the kernel's signalfd_copyinfo reads. lightc's _sifields ends in a pad
 * to the end of the 128 bytes, where the UAPI's union is only as large as
 * its largest member, so only its offset is checked.
 */
SAME_SIZE(lightc_siginfo_t, siginfo_t)
SAME_FIELD(lightc_siginfo_t, si_signo, siginfo_t, si_signo)
SAME_FIELD(lightc_siginfo_t, si_errno, siginfo_t, si_errno)
SAME_FIELD(lightc_siginfo_t, si_code, siginfo_t, si_code)
SAME_OFFSET(lightc_siginfo_t, _sifields, siginfo_t, _sifields)
SAME_FIELD(lightc_siginfo_t, _sifields._kill._pid, siginfo_t, si_pid)
SAME_FIELD(lightc_siginfo_t, _sifields._kill._uid, siginfo_t, si_uid)
SAME_FIELD(lightc_siginfo_t, _sifields._timer._tid, siginfo_t, si_tid)
SAME_FIELD(lightc_siginfo_t, _sifields._timer._overrun, siginfo_t, si_overrun)
SAME_FIELD(lightc_siginfo_t, _sifields._timer._sigval, siginfo_t, _sifields._timer._sigval)
SAME_FIELD(lightc_siginfo_t, _sifields._timer._sigval.sival_int, siginfo_t, _sifields._timer._sigval.sival_int)
SAME_FIELD(lightc_siginfo_t, _sifields._timer._sigval.sival_ptr, siginfo_t, _sifields._timer._sigval.sival_ptr)
SAME_FIELD(lightc_siginfo_t, _sifields._rt._pid, siginfo_t, _sifields._rt._pid)
SAME_FIELD(lightc_siginfo_t, _sifields._rt._uid, siginfo_t, _sifields._rt._uid)
SAME_FIELD(lightc_siginfo_t, _sifields._rt._sigval, siginfo_t, si_value)
SAME_FIELD(lightc_siginfo_t, _sifields._rt._sigval.sival_int, siginfo_t, si_int)
SAME_FIELD(lightc_siginfo_t, _sifields._rt._sigval.sival_ptr, siginfo_t, si_ptr)
SAME_FIELD(lightc_siginfo_t, _sifields._sigchld._pid, siginfo_t, _sifields._sigchld._pid)
SAME_FIELD(lightc_siginfo_t, _sifields._sigchld._uid, siginfo_t, _sifields._sigchld._uid)
SAME_FIELD(lightc_siginfo_t, _sifields._sigchld._status, siginfo_t, si_status)
SAME_FIELD(lightc_siginfo_t, _sifields._sigchld._utime, siginfo_t, si_utime)
SAME_FIELD(lightc_siginfo_t, _sifields._sigchld._stime, siginfo_t, si_stime)
SAME_FIELD(lightc_siginfo_t, _sifields._sigfault._addr, siginfo_t, si_addr)
SAME_FIELD(lightc_siginfo_t, _sifields._sigfault._addr_lsb, siginfo_t, si_addr_lsb)
SAME_FIELD(lightc_siginfo_t, _sifields._sigpoll._band, siginfo_t, si_band)
SAME_FIELD(lightc_siginfo_t, _sifields._sigpoll._fd, siginfo_t, si_fd)
SAME_FIELD(lightc_siginfo_t, _sifields._sigsys._call_addr, siginfo_t, si_call_addr)
SAME_FIELD(lightc_siginfo_t, _sifields._sigsys._syscall, siginfo_t, si_syscall)
SAME_FIELD(lightc_siginfo_t, _sifields._sigsys._arch, siginfo_t, si_arch)

/* src/kernel.h: ELF, as lc_library_open reads it from a shared object. */
SAME_SIZE(lightc_Elf64_Addr, Elf64_Addr)
SAME_SIZE(lightc_Elf64_Off, Elf64_Off)
SAME_SIZE(lightc_Elf64_Half, Elf64_Half)
SAME_SIZE(lightc_Elf64_Word, Elf64_Word)
SAME_SIZE(lightc_Elf64_Sword, Elf64_Sword)
SAME_SIZE(lightc_Elf64_Xword, Elf64_Xword)
SAME_SIZE(lightc_Elf64_Sxword, Elf64_Sxword)

SAME_SIZE(lightc_Elf64_Ehdr, Elf64_Ehdr)
SAME_FIELD(lightc_Elf64_Ehdr, e_ident, Elf64_Ehdr, e_ident)
SAME_FIELD(lightc_Elf64_Ehdr, e_type, Elf64_Ehdr, e_type)
SAME_FIELD(lightc_Elf64_Ehdr, e_machine, Elf64_Ehdr, e_machine)
SAME_FIELD(lightc_Elf64_Ehdr, e_version, Elf64_Ehdr, e_version)
SAME_FIELD(lightc_Elf64_Ehdr, e_entry, Elf64_Ehdr, e_entry)
SAME_FIELD(lightc_Elf64_Ehdr, e_phoff, Elf64_Ehdr, e_phoff)
SAME_FIELD(lightc_Elf64_Ehdr, e_shoff, Elf64_Ehdr, e_shoff)
SAME_FIELD(lightc_Elf64_Ehdr, e_flags, Elf64_Ehdr, e_flags)
SAME_FIELD(lightc_Elf64_Ehdr, e_ehsize, Elf64_Ehdr, e_ehsize)
SAME_FIELD(lightc_Elf64_Ehdr, e_phentsize, Elf64_Ehdr, e_phentsize)
SAME_FIELD(lightc_Elf64_Ehdr, e_phnum, Elf64_Ehdr, e_phnum)
SAME_FIELD(lightc_Elf64_Ehdr, e_shentsize, Elf64_Ehdr, e_shentsize)
SAME_FIELD(lightc_Elf64_Ehdr, e_shnum, Elf64_Ehdr, e_shnum)
SAME_FIELD(lightc_Elf64_Ehdr, e_shstrndx, Elf64_Ehdr, e_shstrndx)

SAME_SIZE(lightc_Elf64_Phdr, Elf64_Phdr)
SAME_FIELD(lightc_Elf64_Phdr, p_type, Elf64_Phdr, p_type)
SAME_FIELD(lightc_Elf64_Phdr, p_flags, Elf64_Phdr, p_flags)
SAME_FIELD(lightc_Elf64_Phdr, p_offset, Elf64_Phdr, p_offset)
SAME_FIELD(lightc_Elf64_Phdr, p_vaddr, Elf64_Phdr, p_vaddr)
SAME_FIELD(lightc_Elf64_Phdr, p_paddr, Elf64_Phdr, p_paddr)
SAME_FIELD(lightc_Elf64_Phdr, p_filesz, Elf64_Phdr, p_filesz)
SAME_FIELD(lightc_Elf64_Phdr, p_memsz, Elf64_Phdr, p_memsz)
SAME_FIELD(lightc_Elf64_Phdr, p_align, Elf64_Phdr, p_align)

SAME_SIZE(lightc_Elf64_Dyn, Elf64_Dyn)
SAME_FIELD(lightc_Elf64_Dyn, d_tag, Elf64_Dyn, d_tag)
SAME_FIELD(lightc_Elf64_Dyn, d_un, Elf64_Dyn, d_un)
SAME_FIELD(lightc_Elf64_Dyn, d_un.d_val, Elf64_Dyn, d_un.d_val)
SAME_FIELD(lightc_Elf64_Dyn, d_un.d_ptr, Elf64_Dyn, d_un.d_ptr)

SAME_SIZE(lightc_Elf64_Sym, Elf64_Sym)
SAME_FIELD(lightc_Elf64_Sym, st_name, Elf64_Sym, st_name)
SAME_FIELD(lightc_Elf64_Sym, st_info, Elf64_Sym, st_info)
SAME_FIELD(lightc_Elf64_Sym, st_other, Elf64_Sym, st_other)
SAME_FIELD(lightc_Elf64_Sym, st_shndx, Elf64_Sym, st_shndx)
SAME_FIELD(lightc_Elf64_Sym, st_value, Elf64_Sym, st_value)
SAME_FIELD(lightc_Elf64_Sym, st_size, Elf64_Sym, st_size)

SAME_SIZE(lightc_Elf64_Rela, Elf64_Rela)
SAME_FIELD(lightc_Elf64_Rela, r_offset, Elf64_Rela, r_offset)
SAME_FIELD(lightc_Elf64_Rela, r_info, Elf64_Rela, r_info)
SAME_FIELD(lightc_Elf64_Rela, r_addend, Elf64_Rela, r_addend)

/*
 * <lightc/netlink.h>: route netlink's address, the headers of a message,
 * of an error and of an attribute, and those of the three kinds of
 * request; and the struct ifreq of SIOCGIFFLAGS and SIOCSIFFLAGS, of which
 * the kernel copies all 40 bytes: lc_ifreq's _pad is the rest of the
 * kernel's union, from the end of ifr_flags to the end of the struct.
 */
SAME_SIZE(lc_sockaddr_nl, struct sockaddr_nl)
SAME_FIELD(lc_sockaddr_nl, family, struct sockaddr_nl, nl_family)
SAME_FIELD(lc_sockaddr_nl, _pad, struct sockaddr_nl, nl_pad)
SAME_FIELD(lc_sockaddr_nl, port_id, struct sockaddr_nl, nl_pid)
SAME_FIELD(lc_sockaddr_nl, groups, struct sockaddr_nl, nl_groups)

SAME_SIZE(lc_nlmsghdr, struct nlmsghdr)
SAME_FIELD(lc_nlmsghdr, length, struct nlmsghdr, nlmsg_len)
SAME_FIELD(lc_nlmsghdr, type, struct nlmsghdr, nlmsg_type)
SAME_FIELD(lc_nlmsghdr, flags, struct nlmsghdr, nlmsg_flags)
SAME_FIELD(lc_nlmsghdr, sequence, struct nlmsghdr, nlmsg_seq)
SAME_FIELD(lc_nlmsghdr, port_id, struct nlmsghdr, nlmsg_pid)

SAME_SIZE(lc_nlmsgerr, struct nlmsgerr)
SAME_FIELD(lc_nlmsgerr, error, struct nlmsgerr, error)
SAME_FIELD(lc_nlmsgerr, message, struct nlmsgerr, msg)

SAME_SIZE(lc_rtattr, struct rtattr)
SAME_FIELD(lc_rtattr, length, struct rtattr, rta_len)
SAME_FIELD(lc_rtattr, type, struct rtattr, rta_type)

SAME_SIZE(lc_ifinfomsg, struct ifinfomsg)
SAME_FIELD(lc_ifinfomsg, family, struct ifinfomsg, ifi_family)
SAME_FIELD(lc_ifinfomsg, _pad, struct ifinfomsg, __ifi_pad)
SAME_FIELD(lc_ifinfomsg, type, struct ifinfomsg, ifi_type)
SAME_FIELD(lc_ifinfomsg, index, struct ifinfomsg, ifi_index)
SAME_FIELD(lc_ifinfomsg, flags, struct ifinfomsg, ifi_flags)
SAME_FIELD(lc_ifinfomsg, change, struct ifinfomsg, ifi_change)

SAME_SIZE(lc_ifaddrmsg, struct ifaddrmsg)
SAME_FIELD(lc_ifaddrmsg, family, struct ifaddrmsg, ifa_family)
SAME_FIELD(lc_ifaddrmsg, prefix_length, struct ifaddrmsg, ifa_prefixlen)
SAME_FIELD(lc_ifaddrmsg, flags, struct ifaddrmsg, ifa_flags)
SAME_FIELD(lc_ifaddrmsg, scope, struct ifaddrmsg, ifa_scope)
SAME_FIELD(lc_ifaddrmsg, index, struct ifaddrmsg, ifa_index)

SAME_SIZE(lc_rtmsg, struct rtmsg)
SAME_FIELD(lc_rtmsg, family, struct rtmsg, rtm_family)
SAME_FIELD(lc_rtmsg, dst_length, struct rtmsg, rtm_dst_len)
SAME_FIELD(lc_rtmsg, src_length, struct rtmsg, rtm_src_len)
SAME_FIELD(lc_rtmsg, tos, struct rtmsg, rtm_tos)
SAME_FIELD(lc_rtmsg, table, struct rtmsg, rtm_table)
SAME_FIELD(lc_rtmsg, protocol, struct rtmsg, rtm_protocol)
SAME_FIELD(lc_rtmsg, scope, struct rtmsg, rtm_scope)
SAME_FIELD(lc_rtmsg, type, struct rtmsg, rtm_type)
SAME_FIELD(lc_rtmsg, flags, struct rtmsg, rtm_flags)

SAME_SIZE(lc_ifreq, struct ifreq)
SAME_FIELD(lc_ifreq, name, struct ifreq, ifr_name)
SAME_FIELD(lc_ifreq, flags, struct ifreq, ifr_flags)
_Static_assert(offsetof(lc_ifreq, _pad) == offsetof(struct ifreq, ifr_flags) + sizeof(((struct ifreq *)0)->ifr_flags) &&
               offsetof(lc_ifreq, _pad) + sizeof(((lc_ifreq *)0)->_pad) == sizeof(struct ifreq),
               "lc_ifreq._pad is not the rest of struct ifreq after ifr_flags");
