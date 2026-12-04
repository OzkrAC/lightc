#ifndef LIGHTC_SYSCALL_NR_AARCH64_H
#define LIGHTC_SYSCALL_NR_AARCH64_H

/*
 * aarch64 syscall numbers, from include/uapi/asm-generic/unistd.h,
 * in number order, each with the number of arguments it takes.
 * aarch64 has no syscall for SYS_open or SYS_arch_prctl.
 *
 * Generated from syscalls.def by tools/gensyscalls.sh: edit syscalls.def,
 * not this file, then run sh tools/gensyscalls.sh.
 */

#define SYS_fsetxattr         7    /* 5 args */
#define SYS_fgetxattr         10   /* 4 args */
#define SYS_flistxattr        13   /* 3 args */
#define SYS_fremovexattr      16   /* 2 args */
#define SYS_eventfd2          19   /* 2 args */
#define SYS_dup3              24   /* 3 args */
#define SYS_fcntl             25   /* 3 args */
#define SYS_ioctl             29   /* 3 args */
#define SYS_flock             32   /* 2 args */
#define SYS_mknodat           33   /* 4 args */
#define SYS_mkdirat           34   /* 3 args */
#define SYS_unlinkat          35   /* 3 args */
#define SYS_symlinkat         36   /* 3 args */
#define SYS_linkat            37   /* 5 args */
#define SYS_umount2           39   /* 2 args */
#define SYS_mount             40   /* 5 args */
#define SYS_pivot_root        41   /* 2 args */
#define SYS_statfs            43   /* 2 args */
#define SYS_fstatfs           44   /* 2 args */
#define SYS_chdir             49   /* 1 arg */
#define SYS_fchdir            50   /* 1 arg */
#define SYS_chroot            51   /* 1 arg */
#define SYS_fchmod            52   /* 2 args */
#define SYS_fchmodat          53   /* 3 args */
#define SYS_fchownat          54   /* 5 args */
#define SYS_openat            56   /* 4 args */
#define SYS_close             57   /* 1 arg */
#define SYS_pipe2             59   /* 2 args */
#define SYS_getdents64        61   /* 3 args */
#define SYS_lseek             62   /* 3 args */
#define SYS_read              63   /* 3 args */
#define SYS_write             64   /* 3 args */
#define SYS_writev            66   /* 3 args */
#define SYS_ppoll             73   /* 5 args */
#define SYS_signalfd4         74   /* 4 args */
#define SYS_readlinkat        78   /* 4 args */
#define SYS_fstat             80   /* 2 args */
#define SYS_fsync             82   /* 1 arg */
#define SYS_timerfd_create    85   /* 2 args */
#define SYS_timerfd_settime   86   /* 4 args */
#define SYS_utimensat         88   /* 4 args */
#define SYS_capget            90   /* 2 args */
#define SYS_capset            91   /* 2 args */
#define SYS_exit              93   /* 1 arg */
#define SYS_exit_group        94   /* 1 arg */
#define SYS_waitid            95   /* 5 args */
#define SYS_unshare           97   /* 1 arg */
#define SYS_futex             98   /* 6 args */
#define SYS_nanosleep         101  /* 2 args */
#define SYS_setitimer         103  /* 3 args */
#define SYS_clock_gettime     113  /* 2 args */
#define SYS_clock_nanosleep   115  /* 4 args */
#define SYS_sched_setaffinity 122  /* 3 args */
#define SYS_sched_getaffinity 123  /* 3 args */
#define SYS_sched_yield       124  /* 0 args */
#define SYS_kill              129  /* 2 args */
#define SYS_tgkill            131  /* 3 args */
#define SYS_sigaltstack       132  /* 2 args */
#define SYS_rt_sigaction      134  /* 4 args */
#define SYS_rt_sigprocmask    135  /* 4 args */
#define SYS_rt_sigtimedwait   137  /* 4 args */
#define SYS_setgid            144  /* 1 arg */
#define SYS_setuid            146  /* 1 arg */
#define SYS_setresuid         147  /* 3 args */
#define SYS_setresgid         149  /* 3 args */
#define SYS_setsid            157  /* 0 args */
#define SYS_setgroups         159  /* 2 args */
#define SYS_sethostname       161  /* 2 args */
#define SYS_umask             166  /* 1 arg */
#define SYS_prctl             167  /* 5 args */
#define SYS_getcpu            168  /* 3 args */
#define SYS_getpid            172  /* 0 args */
#define SYS_getuid            174  /* 0 args */
#define SYS_geteuid           175  /* 0 args */
#define SYS_getgid            176  /* 0 args */
#define SYS_getegid           177  /* 0 args */
#define SYS_gettid            178  /* 0 args */
#define SYS_socket            198  /* 3 args */
#define SYS_bind              200  /* 3 args */
#define SYS_listen            201  /* 2 args */
#define SYS_connect           203  /* 3 args */
#define SYS_getsockname       204  /* 3 args */
#define SYS_sendto            206  /* 6 args */
#define SYS_recvfrom          207  /* 6 args */
#define SYS_setsockopt        208  /* 5 args */
#define SYS_getsockopt        209  /* 5 args */
#define SYS_shutdown          210  /* 2 args */
#define SYS_brk               214  /* 1 arg */
#define SYS_munmap            215  /* 2 args */
#define SYS_clone             220  /* 5 args */
#define SYS_execve            221  /* 3 args */
#define SYS_mmap              222  /* 6 args */
#define SYS_mprotect          226  /* 3 args */
#define SYS_madvise           233  /* 3 args */
#define SYS_accept4           242  /* 4 args */
#define SYS_wait4             260  /* 4 args */
#define SYS_prlimit64         261  /* 4 args */
#define SYS_setns             268  /* 2 args */
#define SYS_renameat2         276  /* 5 args */
#define SYS_seccomp           277  /* 3 args */
#define SYS_getrandom         278  /* 3 args */
#define SYS_memfd_create      279  /* 2 args */
#define SYS_bpf               280  /* 3 args */
#define SYS_execveat          281  /* 5 args */
#define SYS_statx             291  /* 5 args */
#define SYS_pidfd_send_signal 424  /* 4 args */
#define SYS_io_uring_setup    425  /* 2 args */
#define SYS_io_uring_enter    426  /* 6 args */
#define SYS_io_uring_register 427  /* 4 args */
#define SYS_open_tree         428  /* 3 args */
#define SYS_move_mount        429  /* 5 args */
#define SYS_fsopen            430  /* 2 args */
#define SYS_fsconfig          431  /* 5 args */
#define SYS_fsmount           432  /* 3 args */
#define SYS_fspick            433  /* 3 args */
#define SYS_pidfd_open        434  /* 2 args */
#define SYS_clone3            435  /* 2 args */
#define SYS_close_range       436  /* 3 args */
#define SYS_openat2           437  /* 4 args */
#define SYS_faccessat2        439  /* 4 args */
#define SYS_mount_setattr     442  /* 5 args */
#define SYS_fchmodat2         452  /* 4 args */

#endif /* LIGHTC_SYSCALL_NR_AARCH64_H */
