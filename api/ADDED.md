# What each release added

Every public function and type added to lightc since 0.1.1, by the release that added it, newest first, with the `LC_HAS_` macro of `<lightc/version.h>` that covers it. `sh tools/api-snapshot.sh` writes this file from `api/features.txt`, the list of those macros, and from the public headers, and `ninja api-check` fails when it differs from the tree, so do not edit it by hand: change `api/features.txt` or the header, and regenerate it. The comment at the top of `api/features.txt` says how a function or a type gets its macro.

- **Macro:** defined when the headers have every function and type of its rows, as the number of its release: the version as `lc_version()` gives it, times 100, plus the release candidate, or 99 for the release itself, so 0.2.0-rc2 is 20002. Once its release is out, a macro keeps its value and its rows. A later minor version that removes a function or type of its rows removes the macro too, so `#ifdef LC_HAS_PIDFD` always means that lightc has every name of its rows. Test it with `#ifdef` or `defined()`: `#if` works too, but `-Wundef` warns of it in a lightc too old to define it.
- **Purpose:** of a function, the first sentence of the comment above its declaration, as in `index.md`; of a type, its declaration, as in `decls.txt`.

| Release | Date | Number | Macros | Functions | Types |
| --- | --- | --- | --- | --- | --- |
| 0.2.2 | not out yet | 20299 | 1 | 4 | 0 |
| 0.2.1 | 2026-12-04 | 20199 | 3 | 11 | 2 |
| 0.2.0-rc3 | 2026-12-03 | 20003 | 12 | 18 | 9 |
| 0.2.0-rc2 | 2026-12-01 | 20002 | 69 | 190 | 40 |
| 0.2.0-rc1 | 2026-11-27 | 20001 | 16 | 16 | 0 |
| All | | | 101 | 239 | 51 |

## 0.2.2, not out yet

What the tree has added since 0.2.1. Until 0.2.2 is out, its macros may still change.

| Macro | Name | Header | Purpose |
| --- | --- | --- | --- |
| `LC_HAS_COROUTINE_CONTEXT` | `lc_coroutine_context_init` | `lightc/coroutine.h` | Set `context` so that the first lc_coroutine_switch to it enters `entry` on the stack mapped at [base, base + total), as lc_coroutine_stack_map gives them. |
| `LC_HAS_COROUTINE_CONTEXT` | `lc_coroutine_stack_map` | `lightc/coroutine.h` | Map a stack for a coroutine: `usable` bytes above a PROT_NONE guard of one page, so that an overflow faults where it starts instead of running into the mapping below. |
| `LC_HAS_COROUTINE_CONTEXT` | `lc_coroutine_stack_unmap` | `lightc/coroutine.h` | Unmap a stack that lc_coroutine_stack_map mapped, given the base and *total that call gave. |
| `LC_HAS_COROUTINE_CONTEXT` | `lc_coroutine_switch` | `lightc/coroutine.h` | Save the calling context into `save` and enter the one in `restore`, which goes on from where it last called this, or, the first time, enters the entry of lc_coroutine_context_init. |

## 0.2.1, 2026-12-04

What 0.2.1 added to 0.2.0-rc3.

| Macro | Name | Header | Purpose |
| --- | --- | --- | --- |
| `LC_HAS_DIGEST` | `lc_crc32_add` | `lightc/digest.h` | Add the length bytes at data to crc, a CRC-32 as gzip computes it, and return the CRC-32 of the bytes added so far. |
| `LC_HAS_DIGEST` | `lc_sha256` | `lightc/digest.h` | Write the SHA-256 digest of the length bytes at data, LC_SHA256_BYTES bytes, into digest. |
| `LC_HAS_DIGEST` | `lc_sha256_add` | `lightc/digest.h` | Add the length bytes at data to the SHA-256 hash in context. |
| `LC_HAS_DIGEST` | `lc_sha256_finish` | `lightc/digest.h` | Write the SHA-256 digest of the bytes added to context, LC_SHA256_BYTES bytes, into digest, and begin a new hash in context. |
| `LC_HAS_DIGEST` | `lc_sha256_hex` | `lightc/digest.h` | Write a SHA-256 digest as LC_SHA256_HEX lowercase hex digits and a NUL, 65 bytes, into hex. |
| `LC_HAS_DIGEST` | `lc_sha256_hex_valid` | `lightc/digest.h` | Say whether the length bytes at text are a SHA-256 digest in hex, as lc_sha256_hex writes it: exactly LC_SHA256_HEX digits, each '0' to '9' or 'a' to 'f'. |
| `LC_HAS_DIGEST` | `lc_sha256_start` | `lightc/digest.h` | Begin a SHA-256 hash in context, of no bytes yet. |
| `LC_HAS_DIGEST` | `lc_sha256_context` | `lightc/digest.h` | Type: `typedef struct { ... } lc_sha256_context;` |
| `LC_HAS_INFLATE` | `lc_inflate_start` | `lightc/deflate.h` | Begin decoding format in state, from its first byte. |
| `LC_HAS_INFLATE` | `lc_inflate_step` | `lightc/deflate.h` | Decode what it can of the input_size bytes at input into the output_size bytes of room at output, and say whether the stream needs input, needs room or has ended. |
| `LC_HAS_INFLATE` | `lc_inflate_state` | `lightc/deflate.h` | Type: `typedef struct { ... } lc_inflate_state;` |
| `LC_HAS_PARSE_FLOAT` | `lc_parse_f32` | `lightc/parse.h` | Read text as a decimal number, rounded to the nearest float. |
| `LC_HAS_PARSE_FLOAT` | `lc_parse_f64` | `lightc/parse.h` | Read text as a decimal number, rounded to the nearest double. |

## 0.2.0-rc3, 2026-12-03

What 0.2.0-rc3 added to 0.2.0-rc2.

| Macro | Name | Header | Purpose |
| --- | --- | --- | --- |
| `LC_HAS_BPF` | `lc_kernel_bpf` | `lightc/syscall.h` | Run the eBPF command cmd, as bpf(2) does, on the size bytes of union bpf_attr at attr. |
| `LC_HAS_BPF` | `lc_bpf_cgroup_dev_ctx` | `lightc/syscall.h` | Type: `typedef struct { ... } lc_bpf_cgroup_dev_ctx;` |
| `LC_HAS_BPF` | `lc_bpf_insn` | `lightc/syscall.h` | Type: `typedef struct { ... } lc_bpf_insn;` |
| `LC_HAS_BPF` | `lc_bpf_prog_attach` | `lightc/syscall.h` | Type: `typedef struct { ... } lc_bpf_prog_attach;` |
| `LC_HAS_BPF` | `lc_bpf_prog_load` | `lightc/syscall.h` | Type: `typedef struct { ... } lc_bpf_prog_load;` |
| `LC_HAS_CAPABILITIES` | `lc_kernel_capget` | `lightc/syscall.h` | Read the effective, permitted and inheritable capabilities of the thread header->pid names into data, as capget does. |
| `LC_HAS_CAPABILITIES` | `lc_kernel_capset` | `lightc/syscall.h` | Set the calling thread's effective, permitted and inheritable capabilities to those of data, as capset does. |
| `LC_HAS_CAPABILITIES` | `lc_cap_data` | `lightc/syscall.h` | Type: `typedef struct { ... } lc_cap_data;` |
| `LC_HAS_CAPABILITIES` | `lc_cap_header` | `lightc/syscall.h` | Type: `typedef struct { ... } lc_cap_header;` |
| `LC_HAS_CPU_AFFINITY` | `lc_cpu_count_available` | `lightc/cpu.h` | Count the CPUs the calling thread may run on, the bits of its affinity mask, which taskset and cpusets narrow. |
| `LC_HAS_CPU_AFFINITY` | `lc_kernel_sched_getaffinity` | `lightc/syscall.h` | Write the affinity mask of the thread `pid` names to the len bytes at mask, as sched_getaffinity does, and return how many bytes it wrote. |
| `LC_HAS_CPU_AFFINITY` | `lc_kernel_sched_setaffinity` | `lightc/syscall.h` | Set the affinity mask of the thread `pid` names to the CPUs of the len bytes at mask, as sched_setaffinity does. |
| `LC_HAS_FXATTR` | `lc_kernel_fgetxattr` | `lightc/syscall.h` | Read the value of the extended attribute name of the file fd is open on into the size bytes at value, as fgetxattr does, and return its length. |
| `LC_HAS_FXATTR` | `lc_kernel_flistxattr` | `lightc/syscall.h` | Write the names of the extended attributes of the file fd is open on into the size bytes at list, as flistxattr does, and return the list's length. |
| `LC_HAS_FXATTR` | `lc_kernel_fremovexattr` | `lightc/syscall.h` | Remove the extended attribute name from the file fd is open on, as fremovexattr does. |
| `LC_HAS_FXATTR` | `lc_kernel_fsetxattr` | `lightc/syscall.h` | Set the extended attribute name of the file fd is open on to the size bytes at value, as fsetxattr does. |
| `LC_HAS_GETCPU` | `lc_kernel_getcpu` | `lightc/syscall.h` | Store the number of the CPU the calling thread runs on in *cpu, and the NUMA node of that CPU in *node, as getcpu does. |
| `LC_HAS_GETEGID` | `lc_kernel_getegid` | `lightc/syscall.h` | The effective group id of the caller, the one the kernel checks access by. |
| `LC_HAS_GETEUID` | `lc_kernel_geteuid` | `lightc/syscall.h` | The effective user id of the caller, the one the kernel checks access by. |
| `LC_HAS_GETGID` | `lc_kernel_getgid` | `lightc/syscall.h` | The real group id of the caller. |
| `LC_HAS_HEAP_TRIM` | `lc_heap_collect` | `lightc/heap.h` | Give back the calling thread's slab pages that hold no block once the frees of other threads into them are applied, and the pages of exited threads that such frees emptied. |
| `LC_HAS_HEAP_TRIM` | `lc_heap_trim` | `lightc/heap.h` | Give back the calling thread's reserve pages, and unmap the oldest mappings of the large-block cache until it keeps at most `keep_bytes` of them. |
| `LC_HAS_LOG_REOPEN` | `lc_log_reopen` | `lightc/log.h` | Reopen the log at path: open the file and put it in place of the one the log fd refers to, as a daemon does once logrotate has renamed its log. |
| `LC_HAS_SORT` | `lc_sort` | `lightc/sort.h` | Sort the count elements of size bytes at base in place, into the order that compare gives. |
| `LC_HAS_SORT` | `lc_sort_compare` | `lightc/sort.h` | Type: `typedef int32_t (*lc_sort_compare)(const void *a, const void *b, void *context);` |
| `LC_HAS_TERMIOS` | `lc_termios` | `lightc/syscall.h` | Type: `typedef struct { ... } lc_termios;` |
| `LC_HAS_TERMIOS` | `lc_winsize` | `lightc/syscall.h` | Type: `typedef struct { ... } lc_winsize;` |

## 0.2.0-rc2, 2026-12-01

What 0.2.0-rc2 added to 0.2.0-rc1.

| Macro | Name | Header | Purpose |
| --- | --- | --- | --- |
| `LC_HAS_ASSERT` | `lc_panic_at` | `lightc/assert.h` | Print "FILE:LINE: MESSAGE" and a newline to fd 2, and end the process by SIGABRT. |
| `LC_HAS_ASYNC_RING_FD` | `lc_async_ring_fd` | `lightc/async.h` | Get the io_uring fd of the ring, for a call of the kernel's on the ring that this header does not make. |
| `LC_HAS_ATFORK` | `lc_atfork` | `lightc/lifecycle.h` | Register hooks to run around each fork of lc_kernel_fork, and each clone of lc_kernel_clone without CLONE_VM. |
| `LC_HAS_ATFORK` | `lc_atfork_func` | `lightc/lifecycle.h` | Type: `typedef void (*lc_atfork_func)(void);` |
| `LC_HAS_CHROOT` | `lc_kernel_chroot` | `lightc/syscall.h` | Make the directory at path the process's root, as chroot does. |
| `LC_HAS_CLOSE_RANGE` | `lc_close_all_except` | `lightc/process.h` | Close every open fd but the count fds that keep lists, or with LC_CLOSE_RANGE_CLOEXEC in flags mark each of those close-on-exec, leaving the listed ones as they were. |
| `LC_HAS_CLOSE_RANGE` | `lc_close_range` | `lightc/process.h` | Close every open fd from first to last, both included, or with LC_CLOSE_RANGE_CLOEXEC in flags mark each one close-on-exec. |
| `LC_HAS_CLOSE_RANGE` | `lc_kernel_close_range` | `lightc/syscall.h` | Close every open fd from first to last, both included, as close_range does, or with CLOSE_RANGE_CLOEXEC in flags mark each close-on-exec. |
| `LC_HAS_CPU_FEATURES` | `lc_cpu_features` | `lightc/cpu.h` | Give the set of CPU features this process may use, which is the same at every call for the life of the process. |
| `LC_HAS_CPU_FEATURES` | `lc_cpu_features_disable` | `lightc/cpu.h` | Take `features` out of the set lc_cpu_features will give, with every feature that needs one of them, if the set is not fixed yet. |
| `LC_HAS_CPU_FEATURES` | `lc_cpu_x86_64_level` | `lightc/cpu.h` | Give the x86-64 micro-architecture level of the set lc_cpu_features gives: 1 to 4 for x86-64 to x86-64-v4 on x86_64, by the psABI's table, and 0 on aarch64. |
| `LC_HAS_CPU_FEATURES` | `lc_cpu_feature_set` | `lightc/cpu.h` | Type: `typedef uint64_t lc_cpu_feature_set;` |
| `LC_HAS_DIRECTORY_CREATE_ALL` | `lc_directory_create_all` | `lightc/io.h` | Make the directory at path, with each directory above it that is missing, as mkdir -p does. |
| `LC_HAS_DIRECTORY_IS_EMPTY` | `lc_directory_is_empty` | `lightc/io.h` | Tell whether the directory at path holds no entry but "." and "..". |
| `LC_HAS_DIRECTORY_WALK` | `lc_directory_walk` | `lightc/io.h` | Walk the tree at path, relative to dirfd, calling visit(entry, arg) for the directory and each entry below it, depth first, and never following a symlink. |
| `LC_HAS_DIRECTORY_WALK` | `lc_directory_walk_path` | `lightc/io.h` | Write the path of entry from the walk's start into buf, of size bytes, with a NUL: "." for the start, the name for an entry of it, and the names of the directories between before it, each with a "/" after it, as "a/b/name", deeper. |
| `LC_HAS_DIRECTORY_WALK` | `lc_directory_walk_entry` | `lightc/io.h` | Type: `typedef struct { ... } lc_directory_walk_entry;` |
| `LC_HAS_DIRECTORY_WALK` | `lc_directory_walk_fn` | `lightc/io.h` | Type: `typedef int32_t (*lc_directory_walk_fn)(const lc_directory_walk_entry *entry, void *arg);` |
| `LC_HAS_DIRECTORY_WALK` | `lc_directory_walker` | `lightc/io.h` | Type: `struct lc_directory_walker;` |
| `LC_HAS_EVENT_FD` | `lc_event_fd_create` | `lightc/event.h` | Create an event counter, with its counter at initial. |
| `LC_HAS_EVENT_FD` | `lc_event_fd_read` | `lightc/event.h` | Read the counter of the event fd fd into *count, and set the counter to 0. |
| `LC_HAS_EVENT_FD` | `lc_event_fd_write` | `lightc/event.h` | Add amount to the counter of the event fd fd. |
| `LC_HAS_EVENT_FD` | `lc_kernel_create_event_fd` | `lightc/syscall.h` | Create an event counter descriptor, with its counter at initial, as eventfd2 does. |
| `LC_HAS_EXECVEAT` | `lc_kernel_execveat` | `lightc/syscall.h` | Replace the process image with the program at path, relative to dirfd, as execveat does. |
| `LC_HAS_EXIT_BY_SIGNAL` | `lc_exit_by_signal` | `lightc/lifecycle.h` | Run the exit handlers, then end the process by signal signo, as its default action does. |
| `LC_HAS_FCHDIR` | `lc_kernel_fchdir` | `lightc/syscall.h` | Make the directory that fd is open on the current directory, as fchdir does. |
| `LC_HAS_FCHMOD` | `lc_kernel_fchmod` | `lightc/syscall.h` | Change the permission bits of the file that fd is open on to mode, as fchmod does. |
| `LC_HAS_FCNTL` | `lc_kernel_fcntl` | `lightc/syscall.h` | Run fcntl's command on fd with an integer argument, or none, as fcntl does. |
| `LC_HAS_FCNTL` | `lc_kernel_fcntl_pointer` | `lightc/syscall.h` | Run fcntl's command on fd with a pointer argument, as fcntl does. |
| `LC_HAS_FCNTL` | `lc_flock` | `lightc/syscall.h` | Type: `typedef struct { ... } lc_flock;` |
| `LC_HAS_FILE_EXISTS` | `lc_file_exists` | `lightc/io.h` | Tell whether a file of any type is at path, following a symlink at its end. |
| `LC_HAS_FILE_IS_DIRECTORY` | `lc_file_is_directory` | `lightc/io.h` | Tell whether path names a directory, following a symlink at its end. |
| `LC_HAS_FILE_MAP` | `lc_file_map` | `lightc/io.h` | Map the whole of the regular file at path into memory, read-only and private, into *map, and close it. |
| `LC_HAS_FILE_MAP` | `lc_file_unmap` | `lightc/io.h` | Unmap a map that lc_file_map made, and leave it empty. |
| `LC_HAS_FILE_MAP` | `lc_file_mapping` | `lightc/io.h` | Type: `typedef struct { ... } lc_file_mapping;` |
| `LC_HAS_FILE_REMOVE_DURABLE` | `lc_file_remove_durable` | `lightc/io.h` | Remove the file at path, then fsync the directory that holds it with lc_file_sync_parent, so that the removal outlasts a power cut. |
| `LC_HAS_FILE_STAT` | `lc_file_stat` | `lightc/io.h` | Get the status of the file at `path` into *info, following a symlink at its end. |
| `LC_HAS_FILE_STAT` | `lc_file_stat_at` | `lightc/io.h` | Get the status of the file at `path`, relative to the directory `dirfd` (AT_FDCWD for the current one), into *info. |
| `LC_HAS_FILE_STAT` | `lc_file_stat_fd` | `lightc/io.h` | Get the status of the file that `fd` is open on into *info, from statx with AT_EMPTY_PATH. |
| `LC_HAS_FILE_STAT` | `lc_file_info` | `lightc/io.h` | Type: `typedef struct { ... } lc_file_info;` |
| `LC_HAS_FILE_STAT` | `lc_file_time` | `lightc/io.h` | Type: `typedef struct { ... } lc_file_time;` |
| `LC_HAS_FILE_SYNC_PARENT` | `lc_file_sync_parent` | `lightc/io.h` | Fsync the directory that holds path, so that a change of its entries, such as a file made, renamed or removed there, outlasts a power cut. |
| `LC_HAS_FILE_WRITE_ALL_AT` | `lc_file_write_all_at` | `lightc/io.h` | Write a buffer to the file at path, relative to the directory dirfd is open on, as lc_file_write_all_flags does with the same mode and flags: an absolute path is looked up as is, and AT_FDCWD is the current directory. |
| `LC_HAS_FILE_WRITE_ALL_FLAGS` | `lc_file_write_all_flags` | `lightc/io.h` | Write a buffer to a file, as lc_file_write_all does, with a mode and the LC_FILE_WRITE_* flags: refusing a symlink, only to a file that is there, or replacing the file in one step. |
| `LC_HAS_FLOCK` | `lc_kernel_flock` | `lightc/syscall.h` | Take or drop a lock of the whole file that fd is open on, as flock does. |
| `LC_HAS_FORMAT_ARGS` | `lc_format_add_args` | `lightc/format.h` | Add each argument of args, an array that ends with one of kind LC_FORMAT_ARG_END, to fmt. |
| `LC_HAS_FORMAT_ARGS` | `lc_format_arg_bool` | `lightc/format.h` | Make the argument that formats value as "true" or "false". |
| `LC_HAS_FORMAT_ARGS` | `lc_format_arg_char` | `lightc/format.h` | Make the argument that formats the character c itself. |
| `LC_HAS_FORMAT_ARGS` | `lc_format_arg_double` | `lightc/format.h` | Make the argument that formats value as lc_format_add_double adds it, with six digits after the point. |
| `LC_HAS_FORMAT_ARGS` | `lc_format_arg_pointer` | `lightc/format.h` | Make the argument that formats an address in hex, after "0x". |
| `LC_HAS_FORMAT_ARGS` | `lc_format_arg_signed` | `lightc/format.h` | Make the argument that formats value in decimal, with '-' when it is negative. |
| `LC_HAS_FORMAT_ARGS` | `lc_format_arg_text` | `lightc/format.h` | Make the argument that formats text, a string that ends with a NUL, or NULL, which formats as "(null)". |
| `LC_HAS_FORMAT_ARGS` | `lc_format_arg_unsigned` | `lightc/format.h` | Make the argument that formats value in decimal. |
| `LC_HAS_FORMAT_ARGS` | `lc_format_args` | `lightc/format.h` | Format each argument of args, an array that ends with one of kind LC_FORMAT_ARG_END, into buffer, of size bytes, and end the text with a NUL. |
| `LC_HAS_FORMAT_ARGS` | `lc_format_print_line` | `lightc/format.h` | Write each argument of args, an array that ends with one of kind LC_FORMAT_ARG_END, to fd as one line, with a newline, in one write. |
| `LC_HAS_FORMAT_ARGS` | `lc_format_arg` | `lightc/format.h` | Type: `typedef struct { ... } lc_format_arg;` |
| `LC_HAS_LIFECYCLE_ENABLE_SHUTDOWN_SIGNALS_EX` | `lc_lifecycle_enable_shutdown_signals_ex` | `lightc/lifecycle.h` | Make the shutdown signals run the exit handlers as lc_lifecycle_enable_shutdown_signals does, with SIGHUP among them when flags has LC_SHUTDOWN_HANGUP. |
| `LC_HAS_LIFECYCLE_SHUTDOWN_FD` | `lc_lifecycle_shutdown_fd` | `lightc/lifecycle.h` | Block the shutdown signals and get a signalfd that reads them, for a program that waits for them itself: value = the fd. |
| `LC_HAS_LINKAT` | `lc_kernel_linkat` | `lightc/syscall.h` | Give the file at old_path, relative to old_dirfd, a second name, new_path, relative to new_dirfd, as linkat does. |
| `LC_HAS_LIO_LOOP_CREATE_EX` | `lio_loop_create_ex` | `lightio/lightio.h` | Create an event loop as lio_loop_create does, and say why one cannot be made, where lio_loop_create returns NULL. |
| `LC_HAS_MATH` | `lc_ceil` | `lightc/math.h` | The smallest integer not below `x`: lc_ceilf for a double. |
| `LC_HAS_MATH` | `lc_ceilf` | `lightc/math.h` | The smallest integer not below `x`, as a float: -0 for -0.5. |
| `LC_HAS_MATH` | `lc_copysignf` | `lightc/math.h` | `x` with the sign bit of `y`, whatever `y` is, a NaN too: a NaN `x` keeps its other bits. |
| `LC_HAS_MATH` | `lc_cosf` | `lightc/math.h` | The cosine of `x`, correctly rounded. |
| `LC_HAS_MATH` | `lc_double_from_bits` | `lightc/math.h` | The double whose bits are `bits`, laid out as lc_double_to_bits gives them. |
| `LC_HAS_MATH` | `lc_double_isfinite` | `lightc/math.h` | Whether `x` is neither a NaN nor an infinity: lc_isfinite for a double. |
| `LC_HAS_MATH` | `lc_double_isinf` | `lightc/math.h` | Whether `x` is an infinity: lc_isinf for a double. |
| `LC_HAS_MATH` | `lc_double_isnan` | `lightc/math.h` | Whether `x` is a NaN: lc_isnan for a double. |
| `LC_HAS_MATH` | `lc_double_signbit` | `lightc/math.h` | Whether the sign bit of `x` is set: lc_signbit for a double. |
| `LC_HAS_MATH` | `lc_double_to_bits` | `lightc/math.h` | The bits of `x`: the sign in bit 63, the exponent in bits 62 to 52 and the fraction in bits 51 to 0. |
| `LC_HAS_MATH` | `lc_erff` | `lightc/math.h` | The error function of `x`, 2/sqrt(pi) times the integral of e^(-t^2) from 0 to `x`, correctly rounded. |
| `LC_HAS_MATH` | `lc_exp2f` | `lightc/math.h` | 2 to the power `x`, correctly rounded. |
| `LC_HAS_MATH` | `lc_expf` | `lightc/math.h` | e to the power `x`, correctly rounded. |
| `LC_HAS_MATH` | `lc_expm1f` | `lightc/math.h` | e to the power `x`, less 1, correctly rounded, also where that is near 0. |
| `LC_HAS_MATH` | `lc_fabsf` | `lightc/math.h` | `x` with its sign bit clear: a NaN keeps its other bits, a signalling one too. |
| `LC_HAS_MATH` | `lc_float_from_bits` | `lightc/math.h` | The float whose bits are `bits`, laid out as lc_float_to_bits gives them. |
| `LC_HAS_MATH` | `lc_float_isfinite` | `lightc/math.h` | Whether `x` is neither a NaN nor an infinity: lc_isfinite for a float. |
| `LC_HAS_MATH` | `lc_float_isinf` | `lightc/math.h` | Whether `x` is an infinity: lc_isinf for a float. |
| `LC_HAS_MATH` | `lc_float_isnan` | `lightc/math.h` | Whether `x` is a NaN: lc_isnan for a float. |
| `LC_HAS_MATH` | `lc_float_signbit` | `lightc/math.h` | Whether the sign bit of `x` is set: lc_signbit for a float. |
| `LC_HAS_MATH` | `lc_float_to_bits` | `lightc/math.h` | The bits of `x`: the sign in bit 31, the exponent in bits 30 to 23 and the fraction in bits 22 to 0. |
| `LC_HAS_MATH` | `lc_floor` | `lightc/math.h` | The largest integer not above `x`: lc_floorf for a double, where every double of 2^52 or more is an integer. |
| `LC_HAS_MATH` | `lc_floorf` | `lightc/math.h` | The largest integer not above `x`, as a float: -1 for -0.5, and `x` itself for ±0, an infinity and any float of 2^23 or more. |
| `LC_HAS_MATH` | `lc_fma` | `lightc/math.h` | `x` times `y`, plus `z`, rounded once: lc_fmaf for a double. |
| `LC_HAS_MATH` | `lc_fmaf` | `lightc/math.h` | `x` times `y`, plus `z`, rounded once: the exact x * y + z, correctly rounded. |
| `LC_HAS_MATH` | `lc_fmax` | `lightc/math.h` | The larger of `x` and `y`: lc_fmaxf for a double. |
| `LC_HAS_MATH` | `lc_fmaxf` | `lightc/math.h` | The larger of `x` and `y`: the number when one is a NaN, +0 for -0 and +0 in either order, and a quiet NaN when both are NaNs or either is a signalling NaN. |
| `LC_HAS_MATH` | `lc_fmin` | `lightc/math.h` | The smaller of `x` and `y`: lc_fminf for a double. |
| `LC_HAS_MATH` | `lc_fminf` | `lightc/math.h` | The smaller of `x` and `y`: the number when one is a NaN, -0 for -0 and +0 in either order, and a quiet NaN when both are NaNs or either is a signalling NaN. |
| `LC_HAS_MATH` | `lc_frexpf` | `lightc/math.h` | `x` split into a fraction and a power of 2: the result has the sign of `x` and a magnitude in [0.5, 1), and `x` is the result times 2 to the power stored in *exponent. |
| `LC_HAS_MATH` | `lc_ldexpf` | `lightc/math.h` | `x` times 2 to the power `n`, rounded once: exact unless the result is subnormal, and an infinity or ±0, of the sign of `x`, when it is too large or too small for a float. |
| `LC_HAS_MATH` | `lc_log1pf` | `lightc/math.h` | The natural logarithm of 1 + `x`, correctly rounded, also where 1 + `x` is not a float. |
| `LC_HAS_MATH` | `lc_log2f` | `lightc/math.h` | The base-2 logarithm of `x`, correctly rounded. |
| `LC_HAS_MATH` | `lc_logf` | `lightc/math.h` | The natural logarithm of `x`, correctly rounded. |
| `LC_HAS_MATH` | `lc_lrintf` | `lightc/math.h` | The long nearest `x`, ties to even, saturated: 0 for a NaN, LONG_MAX for 2^63, +infinity and every float between, and LONG_MIN for -infinity and every float below -2^63; -2^63 itself is LONG_MIN, exactly. |
| `LC_HAS_MATH` | `lc_nearbyint` | `lightc/math.h` | The integer nearest `x`, ties to even: lc_rint. |
| `LC_HAS_MATH` | `lc_nearbyintf` | `lightc/math.h` | The integer nearest `x`, as a float, ties to even: lc_rintf. |
| `LC_HAS_MATH` | `lc_powf` | `lightc/math.h` | `x` to the power `y`, within 1 ulp, with C23 Annex F's special values. |
| `LC_HAS_MATH` | `lc_rint` | `lightc/math.h` | The integer nearest `x`, ties to even: lc_rintf for a double. |
| `LC_HAS_MATH` | `lc_rintf` | `lightc/math.h` | The integer nearest `x`, as a float, ties to even: 2 for 2.5 and for 1.5, with the sign of `x`. |
| `LC_HAS_MATH` | `lc_round` | `lightc/math.h` | The integer nearest `x`, ties away from zero: lc_roundf for a double. |
| `LC_HAS_MATH` | `lc_roundf` | `lightc/math.h` | The integer nearest `x`, as a float, ties away from zero: 3 for 2.5 and -3 for -2.5, with the sign of `x`. |
| `LC_HAS_MATH` | `lc_scalbnf` | `lightc/math.h` | `x` times 2 to the power `n`, rounded once: lc_ldexpf, as a float's radix is 2. |
| `LC_HAS_MATH` | `lc_sincosf` | `lightc/math.h` | The sine and the cosine of `x`, stored in *sine and *cosine. |
| `LC_HAS_MATH` | `lc_sinf` | `lightc/math.h` | The sine of `x`, correctly rounded. |
| `LC_HAS_MATH` | `lc_sqrt` | `lightc/math.h` | The square root of `x`, correctly rounded: lc_sqrtf for a double. |
| `LC_HAS_MATH` | `lc_sqrtf` | `lightc/math.h` | The square root of `x`, correctly rounded: -0 for -0, and a NaN for any x below 0. |
| `LC_HAS_MATH` | `lc_tanhf` | `lightc/math.h` | The hyperbolic tangent of `x`, correctly rounded. |
| `LC_HAS_MATH` | `lc_trunc` | `lightc/math.h` | `x` rounded toward zero to an integer: lc_truncf for a double. |
| `LC_HAS_MATH` | `lc_truncf` | `lightc/math.h` | `x` rounded toward zero to an integer, as a float, with the sign of `x`: -0 for -0.5. |
| `LC_HAS_MEMFD_CREATE` | `lc_kernel_memfd_create` | `lightc/syscall.h` | Create a file in memory, as memfd_create does, and return an fd open on it to read and write. |
| `LC_HAS_MOUNT_API` | `lc_kernel_mount_setattr` | `lightc/syscall.h` | Change the attributes of the mount at path, relative to dirfd, as attr says, as mount_setattr does. |
| `LC_HAS_MOUNT_API` | `lc_kernel_move_mount` | `lightc/syscall.h` | Move the mount at from_path, relative to from_dirfd, onto to_path, relative to to_dirfd, as move_mount does. |
| `LC_HAS_MOUNT_API` | `lc_kernel_open_tree` | `lightc/syscall.h` | Open the mount at path, relative to dirfd, as open_tree does: return an fd of it, opened as with O_PATH. |
| `LC_HAS_MOUNT_API` | `lc_mount_attr` | `lightc/syscall.h` | Type: `typedef struct { ... } lc_mount_attr;` |
| `LC_HAS_NETLINK` | `lc_netlink_add_attr` | `lightc/netlink.h` | Add an attribute of `type` whose value is the length bytes at value, then zeros to a multiple of 4. |
| `LC_HAS_NETLINK` | `lc_netlink_add_attr_string` | `lightc/netlink.h` | Add an attribute of `type` whose value is text with its NUL, as names are given: IFLA_IFNAME, IFLA_INFO_KIND. |
| `LC_HAS_NETLINK` | `lc_netlink_add_attr_u16` | `lightc/netlink.h` | Add an attribute of `type` whose value is the uint16_t value. |
| `LC_HAS_NETLINK` | `lc_netlink_add_attr_u32` | `lightc/netlink.h` | Add an attribute of `type` whose value is the uint32_t value. |
| `LC_HAS_NETLINK` | `lc_netlink_add_attr_u8` | `lightc/netlink.h` | Add an attribute of `type` whose value is the byte value. |
| `LC_HAS_NETLINK` | `lc_netlink_add_data` | `lightc/netlink.h` | Add length bytes of data, then zeros to a multiple of 4: the header of the message's kind after lc_netlink_begin, as an lc_ifinfomsg, or a veth peer's in VETH_INFO_PEER. |
| `LC_HAS_NETLINK` | `lc_netlink_attr_string` | `lightc/netlink.h` | Copy the text of an attribute, up to its first NUL or its end, into text, of size bytes, with a NUL after it: value = its length. |
| `LC_HAS_NETLINK` | `lc_netlink_attr_u16` | `lightc/netlink.h` | The value of a 2-byte attribute, in .value. |
| `LC_HAS_NETLINK` | `lc_netlink_attr_u32` | `lightc/netlink.h` | The value of a 4-byte attribute, as IFLA_MTU or RTA_OIF, in .value. |
| `LC_HAS_NETLINK` | `lc_netlink_attr_u8` | `lightc/netlink.h` | The value of a 1-byte attribute, in .value. |
| `LC_HAS_NETLINK` | `lc_netlink_begin` | `lightc/netlink.h` | Begin a message in buffer, of size bytes: its header, with type, flags and NLM_F_REQUEST, and sequence as its sequence number. |
| `LC_HAS_NETLINK` | `lc_netlink_find_attr` | `lightc/netlink.h` | Find the first attribute of `type`, without its NLA_F_* bits, that the cursor has left, without moving it: value = 1 and *attr when there is one, 0 when there is none. |
| `LC_HAS_NETLINK` | `lc_netlink_finish` | `lightc/netlink.h` | Finish the message: value = its length in bytes, which its header holds. |
| `LC_HAS_NETLINK` | `lc_netlink_messages` | `lightc/netlink.h` | Make a cursor over the messages of the length bytes at buffer, as a receive on a netlink socket gives them. |
| `LC_HAS_NETLINK` | `lc_netlink_nest_begin` | `lightc/netlink.h` | Open a nested attribute of `type`, whose value is what is added until lc_netlink_nest_end. |
| `LC_HAS_NETLINK` | `lc_netlink_nest_end` | `lightc/netlink.h` | Close the nested attribute opened last, whose length is then what was added since. |
| `LC_HAS_NETLINK` | `lc_netlink_nested` | `lightc/netlink.h` | Make a cursor over the attributes that a nested attribute holds as its value, so none can run past the nest. |
| `LC_HAS_NETLINK` | `lc_netlink_next_attr` | `lightc/netlink.h` | Read the next attribute of cursor into *attr: value = 1 when there was one, and the cursor moves past it, or 0 at the end. |
| `LC_HAS_NETLINK` | `lc_netlink_next_message` | `lightc/netlink.h` | Read the next message of cursor into *message: value = 1 when there was one, and the cursor moves past it, or 0 at the end of the buffer. |
| `LC_HAS_NETLINK` | `lc_netlink_read_header` | `lightc/netlink.h` | Copy the header of the message's kind, which starts its payload, as an lc_ifinfomsg, into header, and set *attributes to a cursor over the attributes after it, which start at header_size rounded up to 4. |
| `LC_HAS_NETLINK` | `lc_netlink_request` | `lightc/netlink.h` | Send the message built in request to the kernel on the netlink socket fd, and read the kernel's reply into reply, of reply_size bytes. |
| `LC_HAS_NETLINK` | `lc_ifaddrmsg` | `lightc/netlink.h` | Type: `typedef struct { ... } lc_ifaddrmsg;` |
| `LC_HAS_NETLINK` | `lc_ifinfomsg` | `lightc/netlink.h` | Type: `typedef struct { ... } lc_ifinfomsg;` |
| `LC_HAS_NETLINK` | `lc_ifreq` | `lightc/netlink.h` | Type: `typedef struct { ... } lc_ifreq;` |
| `LC_HAS_NETLINK` | `lc_netlink_attr` | `lightc/netlink.h` | Type: `typedef struct { ... } lc_netlink_attr;` |
| `LC_HAS_NETLINK` | `lc_netlink_builder` | `lightc/netlink.h` | Type: `typedef struct { ... } lc_netlink_builder;` |
| `LC_HAS_NETLINK` | `lc_netlink_cursor` | `lightc/netlink.h` | Type: `typedef struct { ... } lc_netlink_cursor;` |
| `LC_HAS_NETLINK` | `lc_netlink_handler` | `lightc/netlink.h` | Type: `typedef int32_t (*lc_netlink_handler)(const lc_netlink_message *message, void *context);` |
| `LC_HAS_NETLINK` | `lc_netlink_message` | `lightc/netlink.h` | Type: `typedef struct { ... } lc_netlink_message;` |
| `LC_HAS_NETLINK` | `lc_nlmsgerr` | `lightc/netlink.h` | Type: `typedef struct { ... } lc_nlmsgerr;` |
| `LC_HAS_NETLINK` | `lc_nlmsghdr` | `lightc/netlink.h` | Type: `typedef struct { ... } lc_nlmsghdr;` |
| `LC_HAS_NETLINK` | `lc_rtattr` | `lightc/netlink.h` | Type: `typedef struct { ... } lc_rtattr;` |
| `LC_HAS_NETLINK` | `lc_rtmsg` | `lightc/netlink.h` | Type: `typedef struct { ... } lc_rtmsg;` |
| `LC_HAS_NETLINK` | `lc_sockaddr_nl` | `lightc/netlink.h` | Type: `typedef struct { ... } lc_sockaddr_nl;` |
| `LC_HAS_ON_CRASH_INFO` | `lc_on_crash_info` | `lightc/signal.h` | Install a handler for the crash signals that gets what the kernel tells of the crash: as lc_on_crash, but handler gets the signal's number, an lc_signal_info filled as a read of a signalfd fills it, and the kernel's ucontext_t of the code that crashed, as a handler of lc_signal_action does. |
| `LC_HAS_OPENAT2` | `lc_kernel_openat2` | `lightc/syscall.h` | Open path, relative to dirfd, as openat2 does: with how->flags and how->mode, as openat takes them, and looked up as how->resolve says. |
| `LC_HAS_OPENAT2` | `lc_open_how` | `lightc/syscall.h` | Type: `typedef struct { ... } lc_open_how;` |
| `LC_HAS_OPENAT_IN` | `lc_openat_in` | `lightc/io.h` | Open path in the root that root_fd is open on, so that neither "..", nor "/", nor a symlink, leads out of it, with openat2. |
| `LC_HAS_PARSE` | `lc_parse_duration_ms` | `lightc/parse.h` | Read text as a duration, in milliseconds, from min_ms to max_ms. |
| `LC_HAS_PARSE` | `lc_parse_int64` | `lightc/parse.h` | Read text as a whole number in decimal from min to max, with a '-' in front if it is negative. |
| `LC_HAS_PARSE` | `lc_parse_uint64` | `lightc/parse.h` | Read text as a whole number in decimal from min to max, with no sign. |
| `LC_HAS_PATH` | `lc_path_is_under` | `lightc/path.h` | Tell whether path is root, or below it, by comparing their components. |
| `LC_HAS_PATH` | `lc_path_join` | `lightc/path.h` | Write into buf the path that b names inside the directory a: a, one slash, and b. |
| `LC_HAS_PATH` | `lc_path_normalize` | `lightc/path.h` | Write into buf the one spelling of path: its components with one slash between each two, no "." component, and no slash at the end. |
| `LC_HAS_PATH` | `lc_path_parent` | `lightc/path.h` | Write into buf the path of the directory that holds path's last component. |
| `LC_HAS_PIDFD` | `lc_pidfd_open` | `lightc/process.h` | Open a pidfd for the process pid. |
| `LC_HAS_PIDFD` | `lc_pidfd_send_signal` | `lightc/process.h` | Send signal to the process that the pidfd pidfd refers to. |
| `LC_HAS_PIDFD` | `lc_kernel_pidfd_open` | `lightc/syscall.h` | Open a pidfd for the process pid, as pidfd_open does. |
| `LC_HAS_PIDFD` | `lc_kernel_pidfd_send_signal` | `lightc/syscall.h` | Send signal to the process that pidfd refers to, as pidfd_send_signal does. |
| `LC_HAS_PIDFD` | `lc_queued_signal` | `lightc/syscall.h` | Type: `typedef struct { ... } lc_queued_signal;` |
| `LC_HAS_POLL` | `lc_poll` | `lightc/event.h` | Wait until one of the count descriptors of fds is ready, or until CLOCK_MONOTONIC reaches deadline_ns. |
| `LC_HAS_POLL` | `lc_wait_fd` | `lightc/event.h` | Wait until the descriptor fd is ready for what events asks, such as LC_POLLIN to read, or until CLOCK_MONOTONIC reaches deadline_ns, as lc_poll does for one descriptor. |
| `LC_HAS_POLL` | `lc_kernel_ppoll` | `lightc/syscall.h` | Wait until one of the count descriptors of fds is ready, as ppoll does, and write to each entry's revents what the kernel found on its fd. |
| `LC_HAS_POLL` | `lc_pollfd` | `lightc/syscall.h` | Type: `typedef struct lc_pollfd { ... } lc_pollfd;` |
| `LC_HAS_PROBE` | `lc_probe_kernel` | `lightc/probe.h` | Test whether this process can use the kernel feature `feature`. |
| `LC_HAS_PROCESS_SPAWN` | `lc_process_spawn` | `lightc/process.h` | Start the program that options names in a new child process, after the count actions of actions, and write what it made to *result, unless result is NULL. |
| `LC_HAS_PROCESS_SPAWN` | `lc_spawn_action` | `lightc/process.h` | Type: `typedef struct { ... } lc_spawn_action;` |
| `LC_HAS_PROCESS_SPAWN` | `lc_spawn_options` | `lightc/process.h` | Type: `typedef struct { ... } lc_spawn_options;` |
| `LC_HAS_PROCESS_SPAWN` | `lc_spawn_result` | `lightc/process.h` | Type: `typedef struct { ... } lc_spawn_result;` |
| `LC_HAS_PROCESS_START_TIME` | `lc_process_start_time` | `lightc/process.h` | Read when the process pid started: field 22 of /proc/<pid>/stat, in clock ticks since boot. |
| `LC_HAS_PROCESS_WAIT` | `lc_process_wait` | `lightc/process.h` | Wait for the child that the pidfd pidfd refers to to end, reap it, and write how it ended to *status, unless status is NULL. |
| `LC_HAS_PROCESS_WAIT` | `lc_process_wait_pid` | `lightc/process.h` | Wait for a child named by pid to end, as wait4 names one, reap it, and write how it ended to *status, unless status is NULL. |
| `LC_HAS_PROCESS_WAIT` | `lc_wait_status_exit_code` | `lightc/process.h` | The exit status a shell gives a child that ended as *status says: its exit status if it exited, and 128 plus the signal if a signal killed or stopped it, as a shell's $? has it. |
| `LC_HAS_PROCESS_WAIT` | `lc_kernel_waitid` | `lightc/syscall.h` | Wait for a child of the caller to change state, as waitid does. |
| `LC_HAS_PROCESS_WAIT` | `lc_wait_status` | `lightc/process.h` | Type: `typedef struct { ... } lc_wait_status;` |
| `LC_HAS_PROCESS_WAIT` | `lc_child_info` | `lightc/syscall.h` | Type: `typedef struct { ... } lc_child_info;` |
| `LC_HAS_PROCESS_WAIT` | `lc_resource_usage` | `lightc/syscall.h` | Type: `typedef struct { ... } lc_resource_usage;` |
| `LC_HAS_PROC_PATH` | `lc_proc_path` | `lightc/process.h` | Write into buf the path of the file name in the /proc directory of process pid: "/proc/<pid>/<name>", or "/proc/self/<name>" for pid 0. |
| `LC_HAS_RANDOM` | `lc_random_bytes` | `lightc/random.h` | Fill the len bytes at buf with random bytes from the kernel's pool, as getrandom with flags 0 gives them. |
| `LC_HAS_RANDOM` | `lc_random_hex` | `lightc/random.h` | Fill the size bytes at buf with random hex digits, '0' to '9' and 'a' to 'f', each of them 4 random bits from lc_random_bytes. |
| `LC_HAS_RANDOM` | `lc_kernel_get_random` | `lightc/syscall.h` | Fill buf with up to len random bytes from the kernel's pool, as getrandom does, and return how many it wrote. |
| `LC_HAS_RENAMEAT2` | `lc_kernel_renameat2` | `lightc/syscall.h` | Rename old_path, relative to old_dirfd, to new_path, relative to new_dirfd, as renameat2 does. |
| `LC_HAS_SEND_THREAD_SIGNAL` | `lc_kernel_send_thread_signal` | `lightc/syscall.h` | Send a signal to the thread tid of the process tgid, as tgkill does. |
| `LC_HAS_SETRESGID` | `lc_kernel_setresgid` | `lightc/syscall.h` | Set the real, effective and saved group ids of the caller. |
| `LC_HAS_SETRESUID` | `lc_kernel_setresuid` | `lightc/syscall.h` | Set the real, effective and saved user ids of the caller. |
| `LC_HAS_SET_SIGNAL_STACK` | `lc_kernel_set_signal_stack` | `lightc/syscall.h` | Set the alternate signal stack of the calling thread to *new_stack, as sigaltstack does, and write the one before to *old_stack. |
| `LC_HAS_SET_SIGNAL_STACK` | `lc_signal_stack` | `lightc/syscall.h` | Type: `typedef struct { ... } lc_signal_stack;` |
| `LC_HAS_SIGNAL_ACTION` | `lc_signal_action` | `lightc/signal.h` | Install a handler for signal signo that gets what the kernel tells of each signal. |
| `LC_HAS_SIGNAL_ACTION` | `lc_signal_action_handler` | `lightc/signal.h` | Type: `typedef void (*lc_signal_action_handler)(int signo, const lc_signal_info *info, void *context);` |
| `LC_HAS_SIGNAL_FD` | `lc_signal_fd_create` | `lightc/signal.h` | Create a signalfd, a descriptor that reads the signals of set, as signalfd4 does. |
| `LC_HAS_SIGNAL_FD` | `lc_signal_fd_read` | `lightc/signal.h` | Read signals from the signalfd fd into infos, which has room for count records. |
| `LC_HAS_SIGNAL_SET` | `lc_signal_set_add` | `lightc/signal.h` | Add signal signo to *set. |
| `LC_HAS_SIGNAL_SET` | `lc_signal_set_empty` | `lightc/signal.h` | Get a set that holds no signal. |
| `LC_HAS_SIGNAL_SET` | `lc_signal_set_full` | `lightc/signal.h` | Get the set of every signal, 1 to LC_SIGNAL_MAX. |
| `LC_HAS_SIGNAL_SET` | `lc_signal_set_has` | `lightc/signal.h` | Tell whether set holds signal signo: false for a number outside 1 to LC_SIGNAL_MAX. |
| `LC_HAS_SIGNAL_SET` | `lc_signal_set_remove` | `lightc/signal.h` | Take signal signo out of *set. |
| `LC_HAS_SIGNAL_SET` | `lc_signal_set` | `lightc/signal.h` | Type: `typedef struct { ... } lc_signal_set;` |
| `LC_HAS_STARTUP_DATA` | `lc_auxv_get` | `lightc/memory.h` | Find the entry of type `type`, an LC_AT_* or any other number, in the auxiliary vector the kernel gave the program at exec. |
| `LC_HAS_STARTUP_DATA` | `lc_env_get` | `lightc/memory.h` | Find the environment variable named by the `length` bytes at `name` among those the program was started with. |
| `LC_HAS_STARTUP_DATA` | `lc_runtime_argc` | `lightc/memory.h` | The number of arguments the program was started with: main's argc. |
| `LC_HAS_STARTUP_DATA` | `lc_runtime_argv` | `lightc/memory.h` | The arguments the program was started with: main's argv, lc_runtime_argc() strings and a NULL. |
| `LC_HAS_STARTUP_DATA` | `lc_runtime_envp` | `lightc/memory.h` | The environment the program was started with: main's envp, a list of strings, each NAME=value by convention, that ends with a NULL. |
| `LC_HAS_STATFS` | `lc_kernel_fstatfs` | `lightc/syscall.h` | Fill *info with the statistics of the filesystem that holds the file fd is open on, as fstatfs does. |
| `LC_HAS_STATFS` | `lc_kernel_statfs` | `lightc/syscall.h` | Fill *info with the statistics of the filesystem that holds path, as statfs does, following a symlink at the end of path. |
| `LC_HAS_STATFS` | `lc_statfs` | `lightc/syscall.h` | Type: `typedef struct { ... } lc_statfs;` |
| `LC_HAS_STRING_COPY` | `lc_string_copy` | `lightc/string.h` | Copy the length bytes at src into dst, of size bytes, and end them with a NUL, cut to size - 1 bytes when they do not fit. |
| `LC_HAS_STRING_HAS_CONTROL` | `lc_string_has_control` | `lightc/string.h` | Tell whether text holds a control byte: one below 0x20, or 0x7f (DEL). |
| `LC_HAS_SYNC_FILE` | `lc_kernel_sync_file` | `lightc/syscall.h` | Flush what the file fd is open on holds to its storage, data and metadata, as fsync does, and wait until the device has it. |
| `LC_HAS_THREAD_JOIN_RESULT` | `lc_thread_join_result` | `lightc/thread.h` | Wait for a thread to finish, free its stack as lc_thread_join does, and return what its function returned, in .value. |
| `LC_HAS_THREAD_MIN_STACK_SIZE` | `lc_thread_min_stack_size` | `lightc/thread.h` | Get the least stack that a thread of lc_thread_create_with_stack gets on this machine, in bytes: the larger of LC_THREAD_MIN_STACK_SIZE and twice the AT_MINSIGSTKSZ of the auxiliary vector, the most a signal frame takes here, so that a frame that a signal pushes on the thread's stack takes at most half of it. |
| `LC_HAS_TIMER_FD` | `lc_kernel_create_timer_fd` | `lightc/syscall.h` | Create a timer descriptor on the clock clock_id, as timerfd_create does. |
| `LC_HAS_TIMER_FD` | `lc_kernel_set_timer_fd` | `lightc/syscall.h` | Set the timer of the timer descriptor fd to *new_value, as timerfd_settime does, and write its setting before to *old_value unless it is NULL. |
| `LC_HAS_TIMER_FD` | `lc_timer_fd_create` | `lightc/time.h` | Create a timer descriptor on the clock clock_id. |
| `LC_HAS_TIMER_FD` | `lc_timer_fd_read` | `lightc/time.h` | Read how many times the timer of the timer fd fd has expired since it was set or last read, and start that count again from 0. |
| `LC_HAS_TIMER_FD` | `lc_timer_fd_set` | `lightc/time.h` | Arm the timer of the timer fd fd to expire first_ns nanoseconds from now, then every interval_ns. |
| `LC_HAS_TIMER_FD` | `lc_timer_spec` | `lightc/syscall.h` | Type: `typedef struct { ... } lc_timer_spec;` |
| `LC_HAS_TIME_BOOTTIME_MS` | `lc_time_boottime_ms` | `lightc/time.h` | Read CLOCK_BOOTTIME in whole milliseconds: the time since boot, the time spent suspended included. |
| `LC_HAS_TIME_MONOTONIC_MS` | `lc_time_monotonic_ms` | `lightc/time.h` | Read CLOCK_MONOTONIC in whole milliseconds: the time since boot, less the time spent suspended. |
| `LC_HAS_TLS_KEY_CREATE_WITH_DESTRUCTOR` | `lc_tls_key_create_with_destructor` | `lightc/thread.h` | Allocate a new TLS key whose destructor runs at a thread's exit, for each thread that holds a value for it. |
| `LC_HAS_TLS_KEY_CREATE_WITH_DESTRUCTOR` | `lc_tls_destructor` | `lightc/thread.h` | Type: `typedef void (*lc_tls_destructor)(void *value);` |
| `LC_HAS_UMASK` | `lc_kernel_umask` | `lightc/syscall.h` | Set the mask of the permission bits that a new file's mode does without to mask & 0777, as umask does, and return the mask it had. |
| `LC_HAS_USERNS` | `lc_userns_set_maps` | `lightc/userns.h` | Write the uid and gid maps of a process in a new user namespace, and deny it setgroups when flags ask, each map in one write. |
| `LC_HAS_USERNS` | `lc_id_range` | `lightc/userns.h` | Type: `typedef struct { ... } lc_id_range;` |
| `LC_HAS_UTIMENSAT` | `lc_kernel_utimensat` | `lightc/syscall.h` | Set the access and modification times of the file at path, relative to dirfd, as utimensat does. |
| `LC_HAS_WAIT_FOR_SIGNAL` | `lc_kernel_wait_for_signal` | `lightc/syscall.h` | Wait for a signal of the set at `mask` and take it, as rt_sigtimedwait does: value = its number. |

## 0.2.0-rc1, 2026-11-27

What 0.2.0-rc1 added to 0.1.1.

| Macro | Name | Header | Purpose |
| --- | --- | --- | --- |
| `LC_HAS_ASYNC_FLUSH_EX` | `lc_async_flush_ex` | `lightc/async.h` | Submit all queued operations to the kernel, and report what failed. |
| `LC_HAS_ASYNC_SUBMIT_RECEIVE` | `lc_async_submit_receive` | `lightc/async.h` | Queue a receive on a socket. |
| `LC_HAS_ASYNC_SUBMIT_SEND` | `lc_async_submit_send` | `lightc/async.h` | Queue a send on a socket. |
| `LC_HAS_ASYNC_WAIT_EX` | `lc_async_wait_ex` | `lightc/async.h` | Submit pending ops, wait for at least one completion, and report what failed. |
| `LC_HAS_CLOCK_SLEEP` | `lc_kernel_clock_sleep` | `lightc/syscall.h` | Sleep on the clock `clock_id` until `*request`, a deadline on it when flags has LC_TIMER_ABSTIME, or else for `*request` as a duration. |
| `LC_HAS_FORMAT_LENGTH` | `lc_format_length` | `lightc/format.h` | Return the length of the text the buffer holds: at most its size less the terminator's byte, and less than lc_format_finish's after an overflow. |
| `LC_HAS_GETSOCKNAME` | `lc_kernel_getsockname` | `lightc/syscall.h` | Copy the local address of socket fd into addr, which has room for *addr_length bytes, and set *addr_length to the address's full size. |
| `LC_HAS_LIO_LOOP_ERROR` | `lio_loop_error` | `lightio/lightio.h` | Return the errno that made the last lio_loop_run or lio_loop_run_threaded return, or 0 when it returned because the loop was stopped or had no work. |
| `LC_HAS_SOCKET_ACCEPT_FLAGS` | `lc_socket_accept_flags` | `lightc/socket.h` | Accept a connection, with accept4's flags. |
| `LC_HAS_SOCKET_GET_OPTION` | `lc_socket_get_option` | `lightc/socket.h` | Read a socket option. |
| `LC_HAS_SOCKET_OPEN` | `lc_socket_open` | `lightc/socket.h` | Open a socket of any family, type and protocol. |
| `LC_HAS_SOCKET_RECEIVE_FROM_SOCKADDR` | `lc_socket_receive_from_sockaddr` | `lightc/socket.h` | Receive data and the sender's address of any family, with recvfrom's flags. |
| `LC_HAS_SOCKET_SEND_TO_SOCKADDR` | `lc_socket_send_to_sockaddr` | `lightc/socket.h` | Send data to an address of any family, with sendto's flags. |
| `LC_HAS_SOCKET_SET_OPTION` | `lc_socket_set_option` | `lightc/socket.h` | Set a socket option to the `length` bytes at value. |
| `LC_HAS_TIME_NOW_NS` | `lc_time_now_ns` | `lightc/time.h` | Read the clock `clock_id`, LC_CLOCK_REALTIME, LC_CLOCK_MONOTONIC or LC_CLOCK_BOOTTIME, in nanoseconds. |
| `LC_HAS_TIME_SLEEP_UNTIL` | `lc_time_sleep_until` | `lightc/time.h` | Sleep until CLOCK_MONOTONIC reaches `deadline_ns`, a time of lc_time_now_ns(LC_CLOCK_MONOTONIC). |
