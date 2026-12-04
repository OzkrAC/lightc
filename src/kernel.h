#ifndef LIGHTC_SRC_KERNEL_H
#define LIGHTC_SRC_KERNEL_H

/*
 * kernel.h — the kernel ABI that src/ uses and the public headers do not
 * define: the structs the kernel reads or writes, and the constants that go
 * with them. Internal: it is not installed.
 *
 * lightc builds without kernel headers, so each definition here is a copy
 * of the kernel's, from the Linux UAPI headers where they have it, and
 * named after it where that name is free. struct linux_dirent64, the
 * socket flags and some ELF values are in no UAPI header: tests/abi_check.c
 * says where each of them comes from. abi_check.c includes this file and
 * checks it against the UAPI headers of each arch: the size of each struct
 * and the offset and size of each field, and the value of each macro, or it
 * lists the macro with the reason no UAPI header can check it.
 * ci/abilint.sh fails when a macro here is in none of its lists. So a
 * kernel value that a file in src/ needs goes here or in a public header,
 * not in the .c file.
 */

#include <lightc/types.h>

/* --- io_uring (<linux/io_uring.h>), for async.c and lightio.c --- */

/* Submission Queue Entry — 64 bytes */
typedef struct {
    uint8_t  opcode;
    uint8_t  flags;
    uint16_t ioprio;
    int32_t  fd;
    uint64_t off;
    uint64_t addr;
    uint32_t len;
    uint32_t rw_flags;
    uint64_t user_data;
    uint16_t buf_index;
    uint16_t personality;
    int32_t  splice_fd_in;
    uint64_t _pad[2];
} io_uring_sqe;
_Static_assert(sizeof(io_uring_sqe) == 64, "SQE must be 64 bytes");

/* Completion Queue Entry — 16 bytes */
typedef struct {
    uint64_t user_data;
    int32_t  res;
    uint32_t flags;
} io_uring_cqe;
_Static_assert(sizeof(io_uring_cqe) == 16, "CQE must be 16 bytes");

/* Offsets into the mmap'd SQ ring */
typedef struct {
    uint32_t head, tail, ring_mask, ring_entries;
    uint32_t flags, dropped, array, resv1;
    uint64_t resv2;
} io_sqring_offsets;

/* Offsets into the mmap'd CQ ring */
typedef struct {
    uint32_t head, tail, ring_mask, ring_entries;
    uint32_t overflow, cqes, flags, resv1;
    uint64_t resv2;
} io_cqring_offsets;

/* Parameters for io_uring_setup */
typedef struct {
    uint32_t sq_entries, cq_entries, flags;
    uint32_t sq_thread_cpu, sq_thread_idle;
    uint32_t features, wq_fd;
    uint32_t resv[3];
    io_sqring_offsets sq_off;
    io_cqring_offsets cq_off;
} io_uring_params;

/* Kernel timespec layout for IORING_OP_TIMEOUT (struct __kernel_timespec) */
typedef struct {
    int64_t tv_sec;
    int64_t tv_nsec;
} lio_kernel_timespec;

#define IORING_OFF_SQ_RING  0ULL
#define IORING_OFF_CQ_RING  0x8000000ULL
#define IORING_OFF_SQES     0x10000000ULL

#define IORING_OP_TIMEOUT  11
#define IORING_OP_ACCEPT   13
#define IORING_OP_READ     22
#define IORING_OP_WRITE    23
#define IORING_OP_SEND     26
#define IORING_OP_RECV     27

/* Cancels the operation whose user_data is the SQE's addr, a timeout too
 * (Linux 5.5): lightio's loop takes its accept's backoff back with it */
#define IORING_OP_ASYNC_CANCEL  14

#define IORING_ENTER_GETEVENTS  (1U << 0)

/* io_uring_params.features */
#define IORING_FEAT_SINGLE_MMAP  (1U << 0)
#define IORING_FEAT_NODROP       (1U << 1)

/* The SQ ring's flags: the kernel holds completions the CQ had no room for */
#define IORING_SQ_CQ_OVERFLOW    (1U << 1)

/* mmap flag for the rings: <lightc/syscall.h> has the others */
#define MAP_POPULATE  0x008000

/* --- getdents64, for io.c --- */

/*
 * The kernel's getdents64 returns entries in this format. No UAPI header
 * defines it: fs/readdir.c does, and getdents64(2) documents it.
 */
struct linux_dirent64 {
    uint64_t d_ino;
    int64_t  d_off;
    uint16_t d_reclen;
    uint8_t  d_type;
    char     d_name[];
};

/* --- statx (<linux/stat.h>), for io.c --- */

/* One of the four times of struct statx. */
struct statx_timestamp {
    int64_t  tv_sec;
    uint32_t tv_nsec;
    int32_t  _reserved;
};
_Static_assert(sizeof(struct statx_timestamp) == 16, "struct statx_timestamp must be 16 bytes");

/*
 * statx fills all 256 bytes of struct statx. lc_file_stat and its kin copy
 * the fields up to stx_mnt_id into an lc_file_info. The fields after it,
 * which Linux 6.1 and later fill, are one array here.
 */
struct statx {
    uint32_t stx_mask;
    uint32_t stx_blksize;
    uint64_t stx_attributes;
    uint32_t stx_nlink;
    uint32_t stx_uid;
    uint32_t stx_gid;
    uint16_t stx_mode;
    uint16_t _spare0;
    uint64_t stx_ino;
    uint64_t stx_size;
    uint64_t stx_blocks;
    uint64_t stx_attributes_mask;
    struct statx_timestamp stx_atime;
    struct statx_timestamp stx_btime;
    struct statx_timestamp stx_ctime;
    struct statx_timestamp stx_mtime;
    uint32_t stx_rdev_major;
    uint32_t stx_rdev_minor;
    uint32_t stx_dev_major;
    uint32_t stx_dev_minor;
    uint64_t stx_mnt_id;
    uint64_t _rest[13];     /* stx_dio_mem_align to the end */
};
_Static_assert(sizeof(struct statx) == 256, "struct statx must be 256 bytes");

/* --- writev (<linux/uio.h>), for log.c --- */

/* One buffer of a writev. The kernel's iov_base is a void *; writev only
 * reads the buffer, so it is const here. */
struct iovec {
    const void *iov_base;
    size_t      iov_len;
};

/* --- Sockets, for socket.c --- */

/* socket and accept4 flag: the kernel's include/linux/net.h defines it as
 * O_CLOEXEC */
#define SOCK_CLOEXEC  02000000

/* send flag: fail with EPIPE instead of raising SIGPIPE (the kernel's
 * include/linux/socket.h) */
#define MSG_NOSIGNAL  0x4000

/* --- Receive flags, for netlink.c (the kernel's include/linux/socket.h) --- */

/* recvfrom gives the datagram's whole length, even where it was longer
 * than the buffer and was cut, so the caller can tell. */
#define MSG_TRUNC     0x20

/* recvfrom returns EAGAIN where nothing is queued, instead of waiting. */
#define MSG_DONTWAIT  0x40

/* --- clone (<linux/sched.h>), for thread.c, which says what each is for --- */

#define CLONE_VM              0x00000100
#define CLONE_FS              0x00000200
#define CLONE_FILES           0x00000400
#define CLONE_SIGHAND         0x00000800
#define CLONE_THREAD          0x00010000
#define CLONE_SYSVSEM         0x00040000
#define CLONE_PARENT_SETTID   0x00100000
#define CLONE_CHILD_CLEARTID  0x00200000

#define CLONE_SETTLS          0x00080000

/* --- clone (<linux/sched.h>), for process.c: a child that runs while its
 * parent waits, until it execs or exits --- */

#define CLONE_VFORK           0x00004000

/* --- clone and prlimit64, for spawn.c: the pidfd that a clone gives the
 * parent, and the limit below which a process's new fds are --- */

/* <linux/sched.h>: the kernel writes a pidfd of the child, close-on-exec,
 * to clone's parent_tid */
#define CLONE_PIDFD           0x00001000

/* <asm-generic/resource.h>, both arches: prlimit64's resource for the
 * number of fds, one more than the highest a new fd can take */
#define RLIMIT_NOFILE         7

/* --- arch_prctl (<asm/prctl.h>, x86_64 only), for heap.c --- */

#if defined(__x86_64__)
#define ARCH_SET_FS 0x1002
#endif

/* --- Hardware capabilities (<asm/hwcap.h>, aarch64 only), for cpu.c: the
 * bits of AT_HWCAP and AT_HWCAP2 that <lightc/cpu.h>'s features come from.
 * Enum constants, not macros: tests/abi_check.c checks each against the
 * UAPI's on aarch64, the one arch whose UAPI has the header, and
 * ci/abilint.sh has a list of macros of one arch for x86_64 only. --- */

#if defined(__aarch64__)
enum {
    HWCAP_FP       = 1 << 0,
    HWCAP_ASIMD    = 1 << 1,
    HWCAP_FPHP     = 1 << 9,
    HWCAP_ASIMDHP  = 1 << 10,
    HWCAP_ASIMDDP  = 1 << 20,
    HWCAP_SVE      = 1 << 22,
    HWCAP_ASIMDFHM = 1 << 23,
};
enum {
    HWCAP2_SVE2    = 1 << 1,
    HWCAP2_I8MM    = 1 << 13,
    HWCAP2_BF16    = 1 << 14,
    HWCAP2_SME     = 1 << 23,
};
#endif

/* --- Signals (<asm/signal.h>), for signal.c --- */

/* SA_RESTORER flag — required on x86_64, not used on aarch64 */
#define SA_RESTORER 0x04000000

/* sigaction flag: call the handler with the siginfo_t and the context */
#define SA_SIGINFO  4

/* SIGIO's other name, which the kernel's tables use */
#define SIGPOLL  29

/* The signals whose default action does not end the process, beside
 * SIGCHLD of <lightc/syscall.h> (signal(7)): SIGCONT, SIGURG and SIGWINCH
 * are ignored, and SIGSTOP, SIGTSTP, SIGTTIN and SIGTTOU stop it. The
 * re-raise of lc_exit_by_signal sends none of them. */
#define SIGCONT   18
#define SIGSTOP   19
#define SIGTSTP   20
#define SIGTTIN   21
#define SIGTTOU   22
#define SIGURG    23
#define SIGWINCH  28

/* The sigaction flags of the crash trampoline of lc_on_crash
 * (<asm-generic/signal-defs.h>, the same on both arches): SA_ONSTACK runs
 * the handler on the thread's alternate signal stack, SA_NODEFER leaves
 * the signal out of the mask the kernel adds while it runs, and
 * SA_RESETHAND gives the signal its default action back as the kernel
 * delivers it. */
#define SA_ONSTACK    0x08000000
#define SA_NODEFER    0x40000000
#define SA_RESETHAND  0x80000000U

/*
 * siginfo_t (<asm-generic/siginfo.h>), which the kernel gives a handler
 * installed with SA_SIGINFO: 128 bytes on both arches. After si_code comes
 * a union, whose member the signal and si_code choose, as the kernel's
 * siginfo_layout (kernel/signal.c) does: _kill for kill and the kernel's
 * own, _timer for a POSIX timer, _rt for a queued signal or tkill,
 * _sigchld for SIGCHLD, _sigfault for a fault, _sigpoll for SIGIO and
 * _sigsys for a seccomp filter's SIGSYS. Each member has the UAPI's name;
 * _sigfault leaves out the fields of other arches and of the fault kinds
 * whose fields a signalfd does not give.
 */
typedef struct {
    int32_t si_signo;
    int32_t si_errno;
    int32_t si_code;
    union {
        struct {
            int32_t  _pid;
            uint32_t _uid;
        } _kill;
        struct {
            int32_t _tid;
            int32_t _overrun;
            union {
                int32_t sival_int;
                void   *sival_ptr;
            } _sigval;
        } _timer;
        struct {
            int32_t  _pid;
            uint32_t _uid;
            union {
                int32_t sival_int;
                void   *sival_ptr;
            } _sigval;
        } _rt;
        struct {
            int32_t  _pid;
            uint32_t _uid;
            int32_t  _status;
            int64_t  _utime;
            int64_t  _stime;
        } _sigchld;
        struct {
            void   *_addr;
            int16_t _addr_lsb;
        } _sigfault;
        struct {
            int64_t _band;
            int32_t _fd;
        } _sigpoll;
        struct {
            void    *_call_addr;
            int32_t  _syscall;
            uint32_t _arch;
        } _sigsys;
        uint8_t _pad[112];
    } _sifields;
} siginfo_t;
_Static_assert(sizeof(siginfo_t) == 128, "siginfo_t must be 128 bytes");

/* si_code: who sent the signal, when it is 0 or less, or SI_KERNEL */
#define SI_USER    0
#define SI_KERNEL  0x80
#define SI_TIMER   (-2)
#define SI_SIGIO   (-5)

/* The number of si_codes of each signal that has codes of its own:
 * siginfo_layout reads a code above it as not the signal's. These are
 * the UAPI headers' that tests/abi_check.c checks against; a later kernel
 * may add codes, which signal.c then reads as one without them would. */
#define NSIGILL   11
#define NSIGFPE   15
#define NSIGSEGV  10
#define NSIGBUS   5
#define NSIGTRAP  6
#define NSIGCHLD  6
#define NSIGPOLL  6
#define NSIGSYS   2

/* SIGBUS's codes for a memory error, whose siginfo has _addr_lsb */
#define BUS_MCEERR_AR  4
#define BUS_MCEERR_AO  5

/* --- ELF64 (<linux/elf.h>), for library.c --- */

typedef uint64_t Elf64_Addr;
typedef uint64_t Elf64_Off;
typedef uint16_t Elf64_Half;
typedef uint32_t Elf64_Word;
typedef int32_t  Elf64_Sword;
typedef uint64_t Elf64_Xword;
typedef int64_t  Elf64_Sxword;

/* ELF header */
typedef struct {
    uint8_t    e_ident[16];
    Elf64_Half e_type;
    Elf64_Half e_machine;
    Elf64_Word e_version;
    Elf64_Addr e_entry;
    Elf64_Off  e_phoff;
    Elf64_Off  e_shoff;
    Elf64_Word e_flags;
    Elf64_Half e_ehsize;
    Elf64_Half e_phentsize;
    Elf64_Half e_phnum;
    Elf64_Half e_shentsize;
    Elf64_Half e_shnum;
    Elf64_Half e_shstrndx;
} Elf64_Ehdr;

/* Program header */
typedef struct {
    Elf64_Word  p_type;
    Elf64_Word  p_flags;
    Elf64_Off   p_offset;
    Elf64_Addr  p_vaddr;
    Elf64_Addr  p_paddr;
    Elf64_Xword p_filesz;
    Elf64_Xword p_memsz;
    Elf64_Xword p_align;
} Elf64_Phdr;

/* Dynamic section entry */
typedef struct {
    Elf64_Sxword d_tag;
    union {
        Elf64_Xword d_val;
        Elf64_Addr  d_ptr;
    } d_un;
} Elf64_Dyn;

/* Symbol table entry */
typedef struct {
    Elf64_Word  st_name;
    uint8_t     st_info;
    uint8_t     st_other;
    Elf64_Half  st_shndx;
    Elf64_Addr  st_value;
    Elf64_Xword st_size;
} Elf64_Sym;

/* Relocation entry with addend */
typedef struct {
    Elf64_Addr    r_offset;
    Elf64_Xword   r_info;
    Elf64_Sxword  r_addend;
} Elf64_Rela;

/* ELF identification */
#define ELFMAG0    0x7f
#define ELFMAG1    'E'
#define ELFMAG2    'L'
#define ELFMAG3    'F'
#define ELFCLASS64 2
#define ELFDATA2LSB 1
#define ET_DYN     3

/* Machine types */
#define EM_X86_64  62
#define EM_AARCH64 183

/* Program header types */
#define PT_NULL      0
#define PT_LOAD      1
#define PT_DYNAMIC   2
#define PT_TLS       7
#define PT_GNU_RELRO 0x6474e552

/* Program header flags */
#define PF_X 1
#define PF_W 2
#define PF_R 4

/* Dynamic tags */
#define DT_NULL         0
#define DT_NEEDED       1
#define DT_PLTRELSZ     2
#define DT_HASH         4
#define DT_STRTAB       5
#define DT_SYMTAB       6
#define DT_RELA         7
#define DT_RELASZ       8
#define DT_RELAENT      9
#define DT_REL          17
#define DT_RELSZ        18
#define DT_RELENT       19
#define DT_STRSZ        10
#define DT_SYMENT       11
#define DT_INIT         12
#define DT_FINI         13
#define DT_PLTREL       20
#define DT_JMPREL       23
#define DT_INIT_ARRAY   25
#define DT_FINI_ARRAY   26
#define DT_INIT_ARRAYSZ 27
#define DT_FINI_ARRAYSZ 28
#define DT_RELRSZ       35
#define DT_RELR         36
#define DT_RELRENT      37
#define DT_GNU_HASH     0x6ffffef5
#define DT_RELACOUNT    0x6ffffff9
#define DT_FLAGS        30
#define DT_VERSYM       0x6ffffff0

/* DT_FLAGS: the object uses the static TLS model */
#define DF_STATIC_TLS   0x10

/* Symbol binding/type extraction */
#define ELF64_ST_BIND(i)  ((i) >> 4)
#define ELF64_ST_TYPE(i)  ((i) & 0xf)
#define STB_GLOBAL 1
#define STB_WEAK   2
#define STT_FUNC   2
#define STT_OBJECT 1
#define STT_TLS    6
#define STT_GNU_IFUNC 10
#define SHN_UNDEF  0
#define SHN_ABS    0xfff1

/* Relocation types (x86_64) */
#define R_X86_64_NONE      0
#define R_X86_64_64        1
#define R_X86_64_GLOB_DAT  6
#define R_X86_64_JUMP_SLOT 7
#define R_X86_64_RELATIVE  8
#define R_X86_64_DTPMOD64  16
#define R_X86_64_DTPOFF64  17
#define R_X86_64_TPOFF64   18
#define R_X86_64_TLSDESC   36
#define R_X86_64_IRELATIVE 37

/* Relocation types (aarch64) */
#define R_AARCH64_NONE      0
#define R_AARCH64_RELATIVE  1027
#define R_AARCH64_GLOB_DAT  1025
#define R_AARCH64_JUMP_SLOT 1026
#define R_AARCH64_ABS64     257
#define R_AARCH64_TLS_DTPMOD 1028
#define R_AARCH64_TLS_DTPREL 1029
#define R_AARCH64_TLS_TPREL  1030
#define R_AARCH64_TLSDESC    1031
#define R_AARCH64_IRELATIVE  1032

/* Relocation info extraction */
#define ELF64_R_SYM(i)   ((i) >> 32)
#define ELF64_R_TYPE(i)  ((i) & 0xffffffff)

#endif /* LIGHTC_SRC_KERNEL_H */
