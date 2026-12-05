#ifndef LIGHTC_VERSION_H
#define LIGHTC_VERSION_H

#include <stdint.h>

/*
 * The version of lightc, and the one place it is written: configure reads it
 * from here for lightc.pc. <lightc/types.h> includes this header, so every
 * lightc header gives the version.
 */
#define LC_VERSION_MAJOR 0
#define LC_VERSION_MINOR 2
#define LC_VERSION_PATCH 1

/* The version as one integer: major * 10000 + minor * 100 + patch. */
[[gnu::const]]
static inline int32_t lc_version(void) {
    return LC_VERSION_MAJOR * 10000 + LC_VERSION_MINOR * 100 + LC_VERSION_PATCH;
}

/*
 * The ABI tag, lc_abi_MAJOR_MINOR, such as lc_abi_0_2: liblightc.a defines
 * it, and each object compiled with these headers refers to it. A program
 * built with the headers of one minor version and linked with the library
 * of another then fails to link, with "undefined reference to `lc_abi_...'",
 * instead of running with structs laid out two ways. Patch versions share a
 * tag: they keep the ABI.
 *
 * The reference is a word in .lightc_abi, a section that is not loaded, so
 * it costs the program no memory, and the library defines the tag as an
 * absolute symbol, which takes no space. A shared object compiled with
 * -fPIC has no reference: a plugin is linked with no liblightc.a, and the
 * loader that runs it is the program's own lightc. A PIE program has one.
 */
#define LC_ABI_NAME_(major, minor) lc_abi_##major##_##minor
#define LC_ABI_NAME(major, minor)  LC_ABI_NAME_(major, minor)
#define LC_ABI_STRING_(name)       #name
#define LC_ABI_STRING(name)        LC_ABI_STRING_(name)
#define LC_ABI_TAG                 LC_ABI_NAME(LC_VERSION_MAJOR, LC_VERSION_MINOR)

#if !defined(__PIC__) || defined(__PIE__)
__asm__(".pushsection .lightc_abi,\"\",%progbits\n\t"
        ".quad " LC_ABI_STRING(LC_ABI_TAG) "\n\t"
        ".popsection");
#endif

/*
 * Feature macros. LC_HAS_<NAME> is defined when these headers have every
 * function and type that api/features.txt lists for it: LC_HAS_SOCKET_OPEN
 * when they have lc_socket_open, LC_HAS_PIDFD the pidfd calls of both
 * layers. So a program tests for what it uses rather than for a version:
 *
 *     #ifndef LC_HAS_PIDFD
 *     ... its own pidfd_open ...
 *     #endif
 *
 * Each function and type added since 0.1.1 is under one, alone or in its
 * family, and api/ADDED.md lists them by the release that added them.
 *
 * The value of each is that release's number: its version as lc_version()
 * gives it, times 100, plus its release candidate, or 99 for the release
 * itself. 0.2.0-rc1 is 20001, 0.2.0-rc2 20002, and 0.2.0 would be 20099:
 * LC_VERSION_* do not give the rc. A tree between two releases has the
 * macros of the next, with its number. Once its release is out, a macro
 * keeps its value and what it covers. A later minor version that removes a
 * function or type it covers removes the macro too, so #ifdef LC_HAS_PIDFD
 * always means that lightc has all the macro covers. #if LC_HAS_PIDFD works
 * too, but -Wundef warns of it where the macro is not defined, as in a
 * lightc older than its release.
 */

/* 0.2.0-rc1 */
#define LC_HAS_ASYNC_FLUSH_EX                        20001
#define LC_HAS_ASYNC_WAIT_EX                         20001
#define LC_HAS_ASYNC_SUBMIT_SEND                     20001
#define LC_HAS_ASYNC_SUBMIT_RECEIVE                  20001
#define LC_HAS_FORMAT_LENGTH                         20001
#define LC_HAS_SOCKET_OPEN                           20001
#define LC_HAS_SOCKET_ACCEPT_FLAGS                   20001
#define LC_HAS_SOCKET_GET_OPTION                     20001
#define LC_HAS_SOCKET_SET_OPTION                     20001
#define LC_HAS_SOCKET_SEND_TO_SOCKADDR               20001
#define LC_HAS_SOCKET_RECEIVE_FROM_SOCKADDR          20001
#define LC_HAS_GETSOCKNAME                           20001
#define LC_HAS_CLOCK_SLEEP                           20001
#define LC_HAS_TIME_NOW_NS                           20001
#define LC_HAS_TIME_SLEEP_UNTIL                      20001
#define LC_HAS_LIO_LOOP_ERROR                        20001

/* 0.2.0-rc2 */
#define LC_HAS_ASSERT                                20002
#define LC_HAS_ASYNC_RING_FD                         20002
#define LC_HAS_CPU_FEATURES                          20002
#define LC_HAS_EVENT_FD                              20002
#define LC_HAS_POLL                                  20002
#define LC_HAS_FORMAT_ARGS                           20002
#define LC_HAS_FILE_STAT                             20002
#define LC_HAS_FILE_WRITE_ALL_FLAGS                  20002
#define LC_HAS_FILE_WRITE_ALL_AT                     20002
#define LC_HAS_FILE_SYNC_PARENT                      20002
#define LC_HAS_FILE_EXISTS                           20002
#define LC_HAS_FILE_IS_DIRECTORY                     20002
#define LC_HAS_DIRECTORY_IS_EMPTY                    20002
#define LC_HAS_DIRECTORY_CREATE_ALL                  20002
#define LC_HAS_FILE_REMOVE_DURABLE                   20002
#define LC_HAS_OPENAT_IN                             20002
#define LC_HAS_DIRECTORY_WALK                        20002
#define LC_HAS_FILE_MAP                              20002
#define LC_HAS_ATFORK                                20002
#define LC_HAS_EXIT_BY_SIGNAL                        20002
#define LC_HAS_LIFECYCLE_ENABLE_SHUTDOWN_SIGNALS_EX  20002
#define LC_HAS_LIFECYCLE_SHUTDOWN_FD                 20002
#define LC_HAS_MATH                                  20002
#define LC_HAS_STARTUP_DATA                          20002
#define LC_HAS_NETLINK                               20002
#define LC_HAS_PARSE                                 20002
#define LC_HAS_PATH                                  20002
#define LC_HAS_PROBE                                 20002
#define LC_HAS_PIDFD                                 20002
#define LC_HAS_PROCESS_WAIT                          20002
#define LC_HAS_PROCESS_SPAWN                         20002
#define LC_HAS_CLOSE_RANGE                           20002
#define LC_HAS_PROC_PATH                             20002
#define LC_HAS_PROCESS_START_TIME                    20002
#define LC_HAS_RANDOM                                20002
#define LC_HAS_SIGNAL_ACTION                         20002
#define LC_HAS_SIGNAL_SET                            20002
#define LC_HAS_SIGNAL_FD                             20002
#define LC_HAS_ON_CRASH_INFO                         20002
#define LC_HAS_STRING_COPY                           20002
#define LC_HAS_STRING_HAS_CONTROL                    20002
#define LC_HAS_SEND_THREAD_SIGNAL                    20002
#define LC_HAS_SET_SIGNAL_STACK                      20002
#define LC_HAS_WAIT_FOR_SIGNAL                       20002
#define LC_HAS_FCHMOD                                20002
#define LC_HAS_FCHDIR                                20002
#define LC_HAS_CHROOT                                20002
#define LC_HAS_LINKAT                                20002
#define LC_HAS_UTIMENSAT                             20002
#define LC_HAS_UMASK                                 20002
#define LC_HAS_FLOCK                                 20002
#define LC_HAS_STATFS                                20002
#define LC_HAS_MEMFD_CREATE                          20002
#define LC_HAS_EXECVEAT                              20002
#define LC_HAS_FCNTL                                 20002
#define LC_HAS_SYNC_FILE                             20002
#define LC_HAS_RENAMEAT2                             20002
#define LC_HAS_OPENAT2                               20002
#define LC_HAS_MOUNT_API                             20002
#define LC_HAS_SETRESUID                             20002
#define LC_HAS_SETRESGID                             20002
#define LC_HAS_THREAD_JOIN_RESULT                    20002
#define LC_HAS_THREAD_MIN_STACK_SIZE                 20002
#define LC_HAS_TLS_KEY_CREATE_WITH_DESTRUCTOR        20002
#define LC_HAS_TIMER_FD                              20002
#define LC_HAS_TIME_MONOTONIC_MS                     20002
#define LC_HAS_TIME_BOOTTIME_MS                      20002
#define LC_HAS_USERNS                                20002
#define LC_HAS_LIO_LOOP_CREATE_EX                    20002

/* 0.2.0-rc3 */
#define LC_HAS_CAPABILITIES                          20003
#define LC_HAS_GETEUID                               20003
#define LC_HAS_GETGID                                20003
#define LC_HAS_GETEGID                               20003
#define LC_HAS_FXATTR                                20003
#define LC_HAS_TERMIOS                               20003
#define LC_HAS_CPU_AFFINITY                          20003
#define LC_HAS_GETCPU                                20003
#define LC_HAS_SORT                                  20003
#define LC_HAS_LOG_REOPEN                            20003
#define LC_HAS_BPF                                   20003
#define LC_HAS_HEAP_TRIM                             20003

/* 0.2.1 */
#define LC_HAS_DIGEST                                20199
#define LC_HAS_PARSE_FLOAT                           20199
#define LC_HAS_INFLATE                               20199

/* 0.2.2 */
#define LC_HAS_COROUTINE_CONTEXT                     20299

#endif /* LIGHTC_VERSION_H */
