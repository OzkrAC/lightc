/*
 * test_index — a function does what api/index.md and api/syscalls.tsv say.
 *
 * tools/api-snapshot.sh derives, from the library's sources, the system
 * calls each public function can make and whether the child of a raw clone
 * can call it. This suite checks both claims by running the functions: each
 * function of the headers in `covered` below, the ones whose calls a
 * seccomp filter has to list.
 *
 * Each function has a case: a few lines that set up what the call needs,
 * then enter(), then the call. Each case runs in a forked child, and enter()
 * puts that child under a seccomp filter that allows only exit_group and the
 * system calls api/syscalls.tsv lists for the function on this arch. Any
 * other call traps, and the SIGSYS handler reports it to the parent through
 * a shared page. For a function that api/index.md calls clone-safe, enter()
 * first also makes the program's writable segment read-only and points the
 * thread pointer at a page that holds no control block: the child of a raw
 * clone has no lightc thread, so a write to a variable of lightc, or a use
 * of TLS or of the heap, then kills the child with SIGSEGV. On x86_64 that
 * page holds the canary of the stack protector at 0x28, which code built
 * with it reads there, and nothing else a load can follow
 * (tests/thread_pointer_guard.h); on aarch64, whose canary is a global, it
 * cannot be read. A case still running after 10 s dies of SIGALRM.
 *
 * A call that could block or change the machine gets arguments that make
 * the kernel refuse it, such as fd -1. The filter sees a system call when it
 * is made, whatever its arguments, so the call is still checked.
 *
 * test_every_function_has_a_case fails when a function of those headers has
 * no case, or a case names no function of the index. The suite reads api/
 * and syscalls.def from the source root, the directory above its own,
 * build/. qemu-user does not run a guest's seccomp filter, so there every
 * test but that one skips.
 */

#include "test.h"
#include <lightc/assert.h>
#include <lightc/async.h>
#include <lightc/coroutine.h>
#include <lightc/event.h>
#include <lightc/heap.h>
#include <lightc/io.h>
#include <lightc/log.h>
#include <lightc/memory.h>
#include <lightc/netlink.h>
#include <lightc/print.h>
#include <lightc/probe.h>
#include <lightc/process.h>
#include <lightc/random.h>
#include <lightc/signal.h>
#include <lightc/socket.h>
#include <lightc/string.h>
#include <lightc/syscall.h>
#include <lightc/time.h>
#include <lightc/userns.h>
#include <lightc/path.h>
#include <lightc/parse.h>
#include <lightc/cpu.h>
#include <lightc/sort.h>
#include <lightc/digest.h>
#include <lightc/deflate.h>
#include "../src/kernel.h"   /* SA_RESTORER, ARCH_SET_FS, Elf64_Ehdr, Elf64_Phdr */
#include "thread_pointer_guard.h"

/* --- seccomp and BPF, as <linux/seccomp.h> and <linux/filter.h> give them --- */

#define PR_SET_NO_NEW_PRIVS      38
#define PR_GET_DUMPABLE          3
#define SECCOMP_SET_MODE_FILTER  1
#define SECCOMP_RET_KILL_PROCESS 0x80000000u
#define SECCOMP_RET_TRAP         0x00030000u
#define SECCOMP_RET_ALLOW        0x7fff0000u
#define BPF_LD_W_ABS             0x20    /* BPF_LD | BPF_W | BPF_ABS */
#define BPF_JEQ_K                0x15    /* BPF_JMP | BPF_JEQ | BPF_K */
#define BPF_RET_K                0x06    /* BPF_RET | BPF_K */
#define SA_SIGINFO               4
#define SIGSYS_NUMBER            31
#define ITIMER_REAL              0
#define PF_W                     2

#if defined(__x86_64__)
#define AUDIT_ARCH_THIS 0xc000003eu
#define THIS_ARCH "x86_64"
#elif defined(__aarch64__)
#define AUDIT_ARCH_THIS 0xc00000b7u
#define THIS_ARCH "aarch64"
#endif

typedef struct {
    uint16_t code;
    uint8_t  jt;
    uint8_t  jf;
    uint32_t k;
} bpf_insn;

typedef struct {
    uint16_t  length;
    bpf_insn *filter;
} bpf_program;

/* --- The files the suite reads --- */

typedef struct {
    uint8_t *data;
    size_t   size;
} text;

static text tsv, index_md, defs;
static bool loaded = false;

static char root[4096];

/* Sets root to the directory above the suite's, with a trailing '/'. */
static void find_root(const char *argv0) {
    static char exe[4096];
    const char *self = argv0;
    size_t dir = 0;
    for (size_t i = 0; self[i] != '\0'; i++)
        if (self[i] == '/') dir = i + 1;
    if (dir == 0) {
        lc_sysret n = lc_kernel_readlinkat(AT_FDCWD, "/proc/self/exe", exe, sizeof exe - 1);
        if (n > 0) {
            exe[n] = '\0';
            self = exe;
            for (size_t i = 0; self[i] != '\0'; i++)
                if (self[i] == '/') dir = i + 1;
        }
    }
    if (dir + 4 >= sizeof root) dir = 0;
    lc_bytes_copy(root, self, dir);
    lc_bytes_copy(root + dir, "../", 4);
}

static bool load(text *t, const char *name) {
    static char path[4096 + 64];
    size_t r = lc_string_length(root), n = lc_string_length(name);
    lc_bytes_copy(path, root, r);
    lc_bytes_copy(path + r, name, n + 1);
    if (lc_file_read_all(path, &t->data, &t->size).error) {
        _test_print_text("  cannot read ");
        _test_print_text(path);
        _test_print_text("\n");
        return false;
    }
    return true;
}

static bool load_all(void) {
    if (!loaded)
        loaded = load(&tsv, "api/syscalls.tsv") && load(&index_md, "api/index.md") &&
                 load(&defs, "syscalls.def");
    return loaded;
}

/* A line of t from *at, without its '\n'; false at the end. */
static bool next_line(const text *t, size_t *at, const char **line, size_t *length) {
    if (*at >= t->size) return false;
    const char *s = (const char *)t->data + *at;
    size_t n = 0;
    while (*at + n < t->size && s[n] != '\n') n++;
    *line = s;
    *length = n;
    *at += n + 1;
    return true;
}

/* Field `which`, from 0, of a line split at `sep`, or false. With sep ' ', a
 * run of spaces is one separator, and spaces before the first field are
 * skipped. */
static bool field(const char *line, size_t length, char sep, size_t which,
                  const char **out, size_t *out_length) {
    size_t i = 0;
    if (sep == ' ')
        while (i < length && line[i] == ' ') i++;
    for (;;) {
        size_t start = i;
        while (i < length && line[i] != sep) i++;
        if (which == 0) {
            *out = line + start;
            *out_length = i - start;
            return sep != ' ' || i > start;
        }
        if (i >= length) return false;
        which--;
        i++;
        if (sep == ' ')
            while (i < length && line[i] == ' ') i++;
    }
}

static bool same(const char *a, size_t a_length, const char *b) {
    size_t n = lc_string_length(b);
    return a_length == n && lc_bytes_compare(a, b, n) == 0;
}

/* Has the space-separated list s the word w? */
static bool has_word(const char *s, size_t length, const char *w) {
    const char *f;
    size_t n;
    for (size_t i = 0; field(s, length, ' ', i, &f, &n); i++)
        if (same(f, n, w)) return true;
    return false;
}

/* The number of the system call `name` on this arch, from syscalls.def, or -1. */
static int32_t syscall_number(const char *name, size_t length) {
    size_t at = 0;
    const char *line, *f;
    size_t n, fn;
    while (next_line(&defs, &at, &line, &n)) {
        if (!field(line, n, ' ', 0, &f, &fn) || !same(f, fn, "syscall")) continue;
        if (!field(line, n, ' ', 1, &f, &fn) || fn != length || lc_bytes_compare(f, name, length) != 0) continue;
#if defined(__x86_64__)
        if (!field(line, n, ' ', 2, &f, &fn)) return -1;
#else
        if (!field(line, n, ' ', 3, &f, &fn)) return -1;
#endif
        int32_t nr = 0;
        for (size_t i = 0; i < fn; i++) {
            if (f[i] < '0' || f[i] > '9') return -1;
            nr = nr * 10 + (f[i] - '0');
        }
        return nr;
    }
    return -1;
}

/* Prints the name of system call nr, or the number when syscalls.def lacks it. */
static void print_syscall(int32_t nr) {
    size_t at = 0;
    const char *line, *name;
    size_t n, nn;
    while (next_line(&defs, &at, &line, &n)) {
        const char *f;
        size_t fn;
        if (!field(line, n, ' ', 0, &f, &fn) || !same(f, fn, "syscall")) continue;
        if (!field(line, n, ' ', 1, &name, &nn)) continue;
        if (syscall_number(name, nn) == nr) {
            lc_print_string(TEST_FD, name, nn);
            _test_print_text(" (");
            lc_print_signed(TEST_FD, nr);
            _test_print_text(")");
            return;
        }
    }
    _test_print_text("system call ");
    lc_print_signed(TEST_FD, nr);
}

/* The row of api/index.md for `name`, or false. */
static bool index_row(const char *name, const char **row, size_t *length) {
    size_t at = 0, n = lc_string_length(name);
    const char *line;
    size_t ln;
    while (next_line(&index_md, &at, &line, &ln)) {
        if (ln > n + 4 && lc_bytes_compare(line, "| `", 3) == 0 &&
                lc_bytes_compare(line + 3, name, n) == 0 && line[3 + n] == '`') {
            *row = line;
            *length = ln;
            return true;
        }
    }
    return false;
}

/* The header cell of a row, without its backticks. */
static bool row_header(const char *row, size_t length, const char **h, size_t *n) {
    size_t i = 3;
    while (i < length && row[i] != '`') i++;
    i += 5;   /* "` | `" */
    if (i >= length) return false;
    size_t start = i;
    while (i < length && row[i] != '`') i++;
    *h = row + start;
    *n = i - start;
    return true;
}

/* Does the Clone-safe cell, the last of the row, start with "yes"? A | in a
 * cell is written \|, so a " | " separates cells. */
static bool row_clone_safe(const char *row, size_t length) {
    if (length < 6) return false;
    size_t end = length - 2;   /* the space before the closing " |" */
    for (size_t j = end - 1; j >= 1; j--) {
        if (row[j] == '|' && row[j - 1] == ' ' && row[j + 1] == ' ')
            return end >= j + 2 + 3 && lc_bytes_compare(row + j + 2, "yes", 3) == 0;
    }
    return false;
}

/* --- The child's restrictions --- */

#define MAX_ALLOWED 64

typedef struct {
    volatile int32_t entered;
    volatile int32_t syscall;
} report_page;

static report_page *report;
static bpf_insn     filter[4 + 2 * MAX_ALLOWED + 2];
static bpf_program  program;
static bool         clone_safe;
static void        *tls_guard;
static uintptr_t    data_start, data_end;

/* The writable PT_LOAD of the program, page-aligned, from the program
 * headers of its file. AT_PHDR cannot give them: the kernel sets it only when
 * a PT_LOAD maps the headers, and lightc.ld starts the first one after them.
 * The addresses are those of the file plus the base the program was loaded
 * at: AT_ENTRY less the file's e_entry, which is 0 for a static executable
 * and the kernel's choice for a static PIE. */
static bool find_data_segment(void) {
    uint8_t *exe = NULL;
    size_t size = 0;
    if (lc_file_read_all("/proc/self/exe", &exe, &size).error) return false;
    bool found = false;
    Elf64_Ehdr eh;
    lc_result entry = lc_auxv_get(LC_AT_ENTRY);
    if (size >= sizeof eh && entry.error == 0) {
        lc_bytes_copy(&eh, exe, sizeof eh);
        uint64_t page = lc_runtime_page_size();
        uint64_t base = (uint64_t)entry.value - eh.e_entry;
        for (uint64_t i = 0; i < eh.e_phnum && !found; i++) {
            Elf64_Phdr ph;
            uint64_t at = eh.e_phoff + i * sizeof ph;
            if (at > size || size - at < sizeof ph) break;
            lc_bytes_copy(&ph, exe + at, sizeof ph);
            if (ph.p_type != PT_LOAD || !(ph.p_flags & PF_W)) continue;
            data_start = (uintptr_t)((base + ph.p_vaddr) & ~(page - 1));
            data_end = (uintptr_t)((base + ph.p_vaddr + ph.p_memsz + page - 1) & ~(page - 1));
            found = true;
        }
    }
    lc_heap_free(exe);
    return found;
}

static void on_sigsys(int signo, void *info, void *context) {
    (void)signo;
    (void)context;
    /* si_syscall: after si_signo, si_errno, si_code, a pad and si_call_addr */
    int32_t nr;
    lc_bytes_copy(&nr, (const uint8_t *)info + 24, sizeof nr);
    report->syscall = nr;
    lc_kernel_exit(99);
}

/* Puts the child under what the index says of the function its case calls
 * next. It writes nothing of the program's own data. */
static void enter(void) {
    report->entered = 1;
    if (clone_safe) {
        (void)lc_kernel_protect_memory((void *)data_start, data_end - data_start, PROT_READ);
#if defined(__x86_64__)
        (void)lc_syscall2(SYS_arch_prctl, ARCH_SET_FS, (int64_t)(uintptr_t)tls_guard);
#else
        __asm__ volatile("msr tpidr_el0, %0" :: "r"(tls_guard));
#endif
    }
    lc_kernel_sigaction sa = {0};
    sa.handler = (void *)(uintptr_t)on_sigsys;
    sa.flags = SA_SIGINFO;
#if defined(__x86_64__)
    /* The handler exits, so the restorer is never called; x86_64 wants one. */
    sa.flags |= SA_RESTORER;
    sa.restorer = (void *)(uintptr_t)on_sigsys;
#endif
    (void)lc_syscall4(SYS_rt_sigaction, SIGSYS_NUMBER, (int64_t)&sa, 0, 8);
    (void)lc_kernel_prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
    if (lc_kernel_seccomp(SECCOMP_SET_MODE_FILTER, 0, &program) != 0) lc_kernel_exit(98);
}

static void build_filter(const int32_t *allowed, size_t count) {
    size_t k = 0;
    filter[k++] = (bpf_insn){ BPF_LD_W_ABS, 0, 0, 4 };                    /* arch */
    filter[k++] = (bpf_insn){ BPF_JEQ_K, 1, 0, AUDIT_ARCH_THIS };
    filter[k++] = (bpf_insn){ BPF_RET_K, 0, 0, SECCOMP_RET_KILL_PROCESS };
    filter[k++] = (bpf_insn){ BPF_LD_W_ABS, 0, 0, 0 };                    /* nr */
    for (size_t i = 0; i < count; i++) {
        filter[k++] = (bpf_insn){ BPF_JEQ_K, 0, 1, (uint32_t)allowed[i] };
        filter[k++] = (bpf_insn){ BPF_RET_K, 0, 0, SECCOMP_RET_ALLOW };
    }
    filter[k++] = (bpf_insn){ BPF_RET_K, 0, 0, SECCOMP_RET_TRAP };
    program.length = (uint16_t)k;
    program.filter = filter;
}

/* --- Cases --- */

static int32_t devnull(void) {
    return (int32_t)lc_kernel_open_file("/dev/null", O_RDWR | O_CLOEXEC, 0);
}

static int clone_child(void *arg) {
    (void)arg;
    return 0;
}

static void any_handler(int signo) {
    (void)signo;
}

/* lightc/syscall.h */

static void case_lc_syscall0(void) { enter(); (void)lc_syscall0(SYS_getpid); }
static void case_lc_syscall1(void) { enter(); (void)lc_syscall1(SYS_close, -1); }
static void case_lc_syscall2(void) { enter(); (void)lc_syscall2(SYS_munmap, 0, 0); }
static void case_lc_syscall3(void) { enter(); (void)lc_syscall3(SYS_write, -1, 0, 0); }
static void case_lc_syscall4(void) { enter(); (void)lc_syscall4(SYS_rt_sigprocmask, LC_SIG_BLOCK, 0, 0, 8); }
static void case_lc_syscall5(void) { enter(); (void)lc_syscall5(SYS_prctl, PR_GET_DUMPABLE, 0, 0, 0, 0); }
static void case_lc_syscall6(void) { enter(); (void)lc_syscall6(SYS_futex, 0, 0, 0, 0, 0, 0); }
static void case_lc_kernel_exit(void) { enter(); lc_kernel_exit(0); }
static void case_lc_kernel_get_process_id(void) { enter(); (void)lc_kernel_get_process_id(); }
static void case_lc_kernel_fork(void) {
    enter();
    if (lc_kernel_fork() == 0) lc_kernel_exit(0);
}
static void case_lc_kernel_clone(void) {
    void *stack = lc_kernel_map_memory(NULL, 65536, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    enter();
    (void)lc_kernel_clone(SIGCHLD, (uint8_t *)stack + 65536, clone_child, NULL);
}
static void case_lc_kernel_execute(void) {
    char *none[] = { NULL };
    enter();
    (void)lc_kernel_execute("/nonexistent-lightc", none, none);
}
static void case_lc_kernel_wait_for_child(void) {
    int32_t status;
    enter();
    (void)lc_kernel_wait_for_child(-1, &status, 1 /* WNOHANG */);
}
static void case_lc_kernel_create_pipe(void) { int32_t fds[2]; enter(); (void)lc_kernel_create_pipe(fds, O_CLOEXEC); }
static void case_lc_kernel_duplicate_fd(void) { enter(); (void)lc_kernel_duplicate_fd(-1, 100, 0); }
static void case_lc_kernel_create_session(void) { enter(); (void)lc_kernel_create_session(); }
static void case_lc_kernel_open_file(void) { enter(); (void)lc_kernel_open_file("/dev/null", O_RDONLY, 0); }
static void case_lc_kernel_open_file_at(void) { enter(); (void)lc_kernel_open_file_at(AT_FDCWD, "/dev/null", O_RDONLY, 0); }
static void case_lc_kernel_close_file(void) { enter(); (void)lc_kernel_close_file(-1); }
static void case_lc_kernel_read_bytes(void) { int32_t fd = devnull(); char b[8]; enter(); (void)lc_kernel_read_bytes(fd, b, sizeof b); }
static void case_lc_kernel_write_bytes(void) { int32_t fd = devnull(); enter(); (void)lc_kernel_write_bytes(fd, "x", 1); }
static void case_lc_kernel_write_all(void) { int32_t fd = devnull(); enter(); (void)lc_kernel_write_all(fd, "xy", 2); }
static void case_lc_kernel_read_retry(void) { int32_t fd = devnull(); char b[8]; enter(); (void)lc_kernel_read_retry(fd, b, sizeof b); }
static void case_lc_kernel_read_all(void) { int32_t fd = devnull(); char b[8]; enter(); (void)lc_kernel_read_all(fd, b, sizeof b); }
static void case_lc_kernel_seek_position(void) { int32_t fd = devnull(); enter(); (void)lc_kernel_seek_position(fd, 0, 0); }
static void case_lc_kernel_device_control(void) {
    int32_t fd = devnull();
    uint8_t buf[64];
    enter();
    (void)lc_kernel_device_control(fd, 0x5401 /* TCGETS */, buf);
}
static void case_lc_kernel_read_directory(void) {
    int32_t fd = (int32_t)lc_kernel_open_file("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    uint8_t buf[1024];
    enter();
    (void)lc_kernel_read_directory(fd, buf, sizeof buf);
}
static void case_lc_kernel_getsockname(void) {
    int32_t fd = (int32_t)lc_socket_open(LC_AF_INET, LC_SOCK_STREAM, 0).value;
    uint8_t addr[64];
    uint32_t length = sizeof addr;
    enter();
    (void)lc_kernel_getsockname(fd, addr, &length);
}
static void case_lc_kernel_map_memory(void) {
    enter();
    (void)lc_kernel_map_memory(NULL, 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
}
static void *page(void) {
    return lc_kernel_map_memory(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
}
static void case_lc_kernel_unmap_memory(void) { void *p = page(); enter(); (void)lc_kernel_unmap_memory(p, 4096); }
static void case_lc_kernel_protect_memory(void) { void *p = page(); enter(); (void)lc_kernel_protect_memory(p, 4096, PROT_READ); }
static void case_lc_kernel_set_heap_end(void) { enter(); (void)lc_kernel_set_heap_end(NULL); }
static void case_lc_kernel_advise_memory(void) { void *p = page(); enter(); (void)lc_kernel_advise_memory(p, 4096, MADV_DONTNEED); }
static void case_lc_kernel_get_thread_id(void) { enter(); (void)lc_kernel_get_thread_id(); }
static void case_lc_kernel_futex_wait(void) { int32_t w = 0; enter(); (void)lc_kernel_futex_wait(&w, 1); }
static void case_lc_kernel_futex_wake(void) { int32_t w = 0; enter(); (void)lc_kernel_futex_wake(&w, 1); }
static void case_lc_kernel_get_clock(void) { lc_timespec ts; enter(); (void)lc_kernel_get_clock(LC_CLOCK_MONOTONIC, &ts); }
static void case_lc_kernel_sleep(void) { lc_timespec ts = { 0, 0 }; enter(); (void)lc_kernel_sleep(&ts); }
static void case_lc_kernel_clock_sleep(void) { lc_timespec ts = { 0, 0 }; enter(); (void)lc_kernel_clock_sleep(LC_CLOCK_MONOTONIC, LC_TIMER_ABSTIME, &ts, NULL); }
static void case_lc_kernel_reset_signal(void) { enter(); (void)lc_kernel_reset_signal(LC_SIGQUIT); }
static void case_lc_kernel_set_signal_mask(void) { uint64_t none = 0; enter(); (void)lc_kernel_set_signal_mask(LC_SIG_BLOCK, &none, NULL); }
static void case_lc_kernel_create_signal_fd(void) { uint64_t none = 0; enter(); (void)lc_kernel_create_signal_fd(-1, &none, 0); }
static void case_lc_kernel_send_signal(void) {
    int32_t self = lc_kernel_get_process_id();
    enter();
    (void)lc_kernel_send_signal(self, 0);
}
static void case_lc_kernel_mount(void) { enter(); (void)lc_kernel_mount(NULL, NULL, NULL, 0, NULL); }
static void case_lc_kernel_umount(void) { enter(); (void)lc_kernel_umount("/nonexistent-lightc", 0); }
static void case_lc_kernel_pivot_root(void) { enter(); (void)lc_kernel_pivot_root("/nonexistent-lightc", "/nonexistent-lightc"); }
static void case_lc_kernel_chdir(void) { enter(); (void)lc_kernel_chdir("/"); }
static void case_lc_kernel_mkdirat(void) { enter(); (void)lc_kernel_mkdirat(-1, "x", 0); }
static void case_lc_kernel_mknodat(void) { enter(); (void)lc_kernel_mknodat(-1, "x", 0, 0); }
static void case_lc_kernel_symlinkat(void) { enter(); (void)lc_kernel_symlinkat("x", -1, "y"); }
static void case_lc_kernel_unlinkat(void) { enter(); (void)lc_kernel_unlinkat(-1, "x", 0); }
static void case_lc_kernel_readlinkat(void) { char b[16]; enter(); (void)lc_kernel_readlinkat(-1, "x", b, sizeof b); }
static void case_lc_kernel_fchownat(void) { enter(); (void)lc_kernel_fchownat(-1, "x", 0, 0, 0); }
static void case_lc_kernel_fchmodat(void) {
    enter();
    (void)lc_kernel_fchmodat(-1, "x", 0, 0);
    (void)lc_kernel_fchmodat(-1, "x", 0, AT_SYMLINK_NOFOLLOW);
}
static void case_lc_kernel_faccessat2(void) { enter(); (void)lc_kernel_faccessat2(-1, "x", F_OK, 0); }
static void case_lc_kernel_unshare(void) { enter(); (void)lc_kernel_unshare(0); }
static void case_lc_kernel_setns(void) { enter(); (void)lc_kernel_setns(-1, 0); }
static void case_lc_kernel_sethostname(void) { enter(); (void)lc_kernel_sethostname("x", 1000); }
static void case_lc_kernel_prctl(void) { enter(); (void)lc_kernel_prctl(PR_GET_DUMPABLE, 0, 0, 0, 0); }
static void case_lc_kernel_seccomp(void) { enter(); (void)lc_kernel_seccomp(0xffff, 0, NULL); }
static void case_lc_kernel_getuid(void) { enter(); (void)lc_kernel_getuid(); }
static void case_lc_kernel_setuid(void) { enter(); (void)lc_kernel_setuid((uint32_t)-1); }
static void case_lc_kernel_setgid(void) { enter(); (void)lc_kernel_setgid((uint32_t)-1); }
static void case_lc_kernel_setgroups(void) { enter(); (void)lc_kernel_setgroups(70000, NULL); }
static void case_lc_kernel_setresuid(void) { enter(); (void)lc_kernel_setresuid((uint32_t)-1, (uint32_t)-1, (uint32_t)-1); }
static void case_lc_kernel_setresgid(void) { enter(); (void)lc_kernel_setresgid((uint32_t)-1, (uint32_t)-1, (uint32_t)-1); }
/* The ids beside getuid's, and the capability sets: capget and capset with
 * version 0 and no data, which only ask the kernel its version. */
static void case_lc_kernel_geteuid(void) { enter(); (void)lc_kernel_geteuid(); }
static void case_lc_kernel_getgid(void) { enter(); (void)lc_kernel_getgid(); }
static void case_lc_kernel_getegid(void) { enter(); (void)lc_kernel_getegid(); }
static void case_lc_kernel_capget(void) { lc_cap_header h = { 0, 0 }; enter(); (void)lc_kernel_capget(&h, NULL); }
static void case_lc_kernel_capset(void) { lc_cap_header h = { 0, 0 }; enter(); (void)lc_kernel_capset(&h, NULL); }
static void case_lc_kernel_io_ring_setup(void) { uint8_t params[128] = {0}; enter(); (void)lc_kernel_io_ring_setup(0, params); }
static void case_lc_kernel_io_ring_enter(void) { enter(); (void)lc_kernel_io_ring_enter(-1, 0, 0, 0); }
static void case_lc_kernel_create_timer_fd(void) { enter(); (void)lc_kernel_create_timer_fd(LC_CLOCK_MONOTONIC, TFD_CLOEXEC); }
static void case_lc_kernel_set_timer_fd(void) { lc_timer_spec t = { 0 }; enter(); (void)lc_kernel_set_timer_fd(-1, 0, &t, NULL); }
static void case_lc_kernel_send_thread_signal(void) {
    int32_t pid = lc_kernel_get_process_id(), tid = lc_kernel_get_thread_id();
    enter();
    (void)lc_kernel_send_thread_signal(pid, tid, 0);
}
static void case_lc_kernel_set_signal_stack(void) { lc_signal_stack old; enter(); (void)lc_kernel_set_signal_stack(NULL, &old); }
static void case_lc_kernel_create_event_fd(void) { enter(); (void)lc_kernel_create_event_fd(0, EFD_CLOEXEC); }
static void case_lc_kernel_sync_file(void) { enter(); (void)lc_kernel_sync_file(-1); }
static void case_lc_kernel_renameat2(void) { enter(); (void)lc_kernel_renameat2(-1, "x", -1, "y", 0); }
static void case_lc_kernel_pidfd_open(void) { enter(); (void)lc_kernel_pidfd_open(-1, 0); }
static void case_lc_kernel_close_range(void) { enter(); (void)lc_kernel_close_range(100000, 100001, 0); }
static void case_lc_kernel_pidfd_send_signal(void) { enter(); (void)lc_kernel_pidfd_send_signal(-1, 0, NULL, 0); }
static void case_lc_kernel_waitid(void) {
    lc_child_info info;
    lc_resource_usage usage;
    enter();
    (void)lc_kernel_waitid(P_ALL, 0, &info, WEXITED | WNOHANG, &usage);
}
static void case_lc_kernel_fchmod(void) { enter(); (void)lc_kernel_fchmod(-1, 0600); }
static void case_lc_kernel_fchdir(void) { enter(); (void)lc_kernel_fchdir(-1); }
static void case_lc_kernel_chroot(void) { enter(); (void)lc_kernel_chroot("/nonexistent-lightc"); }
static void case_lc_kernel_linkat(void) { enter(); (void)lc_kernel_linkat(-1, "x", -1, "y", 0); }
static void case_lc_kernel_utimensat(void) { enter(); (void)lc_kernel_utimensat(-1, "x", NULL, 0); }
static void case_lc_kernel_umask(void) { enter(); (void)lc_kernel_umask(022); }
static void case_lc_kernel_flock(void) { enter(); (void)lc_kernel_flock(-1, LOCK_SH | LOCK_NB); }
static void case_lc_kernel_fcntl(void) { enter(); (void)lc_kernel_fcntl(-1, F_GETFD, 0); }
static void case_lc_kernel_fcntl_pointer(void) {
    lc_flock lock = { .type = F_RDLCK, .whence = SEEK_SET };
    enter();
    (void)lc_kernel_fcntl_pointer(-1, F_OFD_GETLK, &lock);
}
static void case_lc_kernel_statfs(void) { lc_statfs info; enter(); (void)lc_kernel_statfs("/nonexistent-lightc", &info); }
static void case_lc_kernel_fstatfs(void) { lc_statfs info; enter(); (void)lc_kernel_fstatfs(-1, &info); }
static void case_lc_kernel_memfd_create(void) { enter(); (void)lc_kernel_memfd_create("x", 0xffffffffu); }
static void case_lc_kernel_execveat(void) {
    char *none[] = { NULL };
    enter();
    (void)lc_kernel_execveat(-1, "", none, none, AT_EMPTY_PATH);
}
/* The extended attributes' fd forms, on fd -1 */
static void case_lc_kernel_fsetxattr(void) { enter(); (void)lc_kernel_fsetxattr(-1, "user.x", "x", 1, XATTR_CREATE); }
static void case_lc_kernel_fgetxattr(void) { char b[16]; enter(); (void)lc_kernel_fgetxattr(-1, "user.x", b, sizeof b); }
static void case_lc_kernel_flistxattr(void) { char b[16]; enter(); (void)lc_kernel_flistxattr(-1, b, sizeof b); }
static void case_lc_kernel_fremovexattr(void) { enter(); (void)lc_kernel_fremovexattr(-1, "user.x"); }
static void case_lc_kernel_ppoll(void) { lc_timespec ts = { 0, 0 }; enter(); (void)lc_kernel_ppoll(NULL, 0, &ts, NULL, 0); }
static void case_lc_kernel_wait_for_signal(void) {
    uint64_t none = 0;
    lc_timespec now = { 0, 0 };
    enter();
    (void)lc_kernel_wait_for_signal(&none, NULL, &now);
}
static void case_lc_kernel_openat2(void) {
    lc_open_how how = { .flags = O_RDONLY, .resolve = RESOLVE_IN_ROOT };
    enter();
    (void)lc_kernel_openat2(-1, "x", &how, sizeof how);
}
/* The mount API, with arguments each call refuses before it does anything:
 * an unknown flag, and for mount_setattr a size of 0. */
static void case_lc_kernel_open_tree(void) { enter(); (void)lc_kernel_open_tree(-1, "", 0x80000000u); }
static void case_lc_kernel_move_mount(void) { enter(); (void)lc_kernel_move_mount(-1, "", -1, "", 0x80000000u); }
static void case_lc_kernel_mount_setattr(void) {
    lc_mount_attr attr = {0};
    enter();
    (void)lc_kernel_mount_setattr(-1, "", 0, &attr, 0);
}
static void case_lc_kernel_get_random(void) { uint8_t buf[16]; enter(); (void)lc_kernel_get_random(buf, sizeof buf, 0); }
/* The affinity calls: the set with an empty mask, which the kernel refuses
 * and which changes nothing. */
static void case_lc_kernel_sched_getaffinity(void) {
    uint64_t mask[128];
    enter();
    (void)lc_kernel_sched_getaffinity(0, sizeof mask, mask);
}
static void case_lc_kernel_sched_setaffinity(void) {
    uint64_t none = 0;
    enter();
    (void)lc_kernel_sched_setaffinity(0, sizeof none, &none);
}
static void case_lc_kernel_getcpu(void) { uint32_t cpu, node; enter(); (void)lc_kernel_getcpu(&cpu, &node, NULL); }
/* No attr and no instructions: the kernel refuses it before it loads
 * anything, with EPERM or E2BIG. */
static void case_lc_kernel_bpf(void) { enter(); (void)lc_kernel_bpf(BPF_PROG_LOAD, NULL, 0); }

/* lightc/io.h */

static lc_writer writer(void) {
    lc_writer w = lc_writer_create(devnull(), 64);
    (void)lc_writer_put_byte(&w, 'x');
    return w;
}
static lc_reader reader(void) { return lc_reader_create(devnull(), 64); }

static void case_lc_writer_create(void) { int32_t fd = devnull(); enter(); lc_writer w = lc_writer_create(fd, 64); (void)w; }
static void case_lc_writer_destroy(void) { lc_writer w = writer(); enter(); (void)lc_writer_destroy(&w); }
static void case_lc_writer_flush(void) { lc_writer w = writer(); enter(); (void)lc_writer_flush(&w); }
static void case_lc_writer_put_byte(void) { lc_writer w = writer(); enter(); (void)lc_writer_put_byte(&w, 'y'); }
static void case_lc_writer_put_char(void) { lc_writer w = writer(); enter(); (void)lc_writer_put_char(&w, 'y'); }
static void case_lc_writer_put_hex(void) { lc_writer w = writer(); enter(); (void)lc_writer_put_hex(&w, 0xabc); }
static void case_lc_writer_put_line(void) { lc_writer w = writer(); enter(); (void)lc_writer_put_line(&w, "line", 4); }
static void case_lc_writer_put_newline(void) { lc_writer w = writer(); enter(); (void)lc_writer_put_newline(&w); }
static void case_lc_writer_put_signed(void) { lc_writer w = writer(); enter(); (void)lc_writer_put_signed(&w, -42); }
static void case_lc_writer_put_string(void) {
    lc_writer w = writer();
    static const char big[200] = "a string longer than the buffer, so the put writes";
    enter();
    (void)lc_writer_put_string(&w, big, sizeof big);
}
static void case_lc_writer_put_unsigned(void) { lc_writer w = writer(); enter(); (void)lc_writer_put_unsigned(&w, 42); }
static void case_lc_reader_create(void) { int32_t fd = devnull(); enter(); lc_reader r = lc_reader_create(fd, 64); (void)r; }
static void case_lc_reader_destroy(void) { lc_reader r = reader(); enter(); lc_reader_destroy(&r); }
static void case_lc_reader_is_end(void) { lc_reader r = reader(); enter(); (void)lc_reader_is_end(&r); }
static void case_lc_reader_read_byte(void) { lc_reader r = reader(); enter(); (void)lc_reader_read_byte(&r); }
static void case_lc_reader_read_bytes(void) { lc_reader r = reader(); char b[8]; enter(); (void)lc_reader_read_bytes(&r, b, sizeof b); }
static void case_lc_reader_read_line(void) { lc_reader r = reader(); char b[8]; enter(); (void)lc_reader_read_line(&r, b, sizeof b); }
static void case_lc_file_read_all(void) {
    uint8_t *data;
    size_t size;
    enter();
    (void)lc_file_read_all("/proc/self/stat", &data, &size);
}
static void case_lc_file_write_all(void) { enter(); (void)lc_file_write_all("/dev/null", "x", 1); }
static void case_lc_file_get_size(void) { enter(); (void)lc_file_get_size("/dev/null"); }
static void case_lc_file_stat(void) { lc_file_info i; enter(); (void)lc_file_stat("/dev/null", &i); }
static void case_lc_file_stat_at(void) {
    lc_file_info i;
    enter();
    (void)lc_file_stat_at(AT_FDCWD, "/dev/null", AT_SYMLINK_NOFOLLOW, &i);
}
static void case_lc_file_stat_fd(void) { int32_t fd = devnull(); lc_file_info i; enter(); (void)lc_file_stat_fd(fd, &i); }
/*
 * Three writes, which together make every call the function can make. In
 * a directory the case makes in the suite's own, before enter(), an atomic
 * write of a new file goes through every step, and one of the directory
 * itself, in the suite's directory, fails at the rename, as a file cannot
 * replace a directory, and removes its temporary file. A plain write to
 * /dev/null opens no new file. The case removes what it made after, with
 * unlinkat, which the function makes too.
 */
static void case_lc_file_write_all_flags(void) {
    static char dir[4096 + 64], file[4096 + 64];
    size_t n = lc_string_length(root) - 3;   /* the suite's directory: root without its "../" */
    lc_bytes_copy(dir, root, n);
    lc_bytes_copy(dir + n, "test_index_write.dir", sizeof "test_index_write.dir");
    lc_bytes_copy(file, dir, n + sizeof "test_index_write.dir" - 1);
    lc_bytes_copy(file + n + sizeof "test_index_write.dir" - 1, "/file", sizeof "/file");
    (void)lc_kernel_mkdirat(AT_FDCWD, dir, 0700);
    enter();
    (void)lc_file_write_all_flags(file, "x", 1, 0600, LC_FILE_WRITE_ATOMIC | LC_FILE_WRITE_NOFOLLOW);
    (void)lc_file_write_all_flags(dir, "x", 1, 0600, LC_FILE_WRITE_ATOMIC);
    (void)lc_file_write_all_flags("/dev/null", "x", 1, 0, LC_FILE_WRITE_EXISTING | LC_FILE_WRITE_NOFOLLOW);
    (void)lc_kernel_unlinkat(AT_FDCWD, file, 0);
    (void)lc_kernel_unlinkat(AT_FDCWD, dir, AT_REMOVEDIR);
}
static void case_lc_file_sync_parent(void) { enter(); (void)lc_file_sync_parent("/dev/null"); }
static void case_lc_directory_open(void) { lc_directory d; enter(); (void)lc_directory_open(&d, "/"); }
static void case_lc_directory_next(void) {
    lc_directory d;
    lc_directory_entry e;
    (void)lc_directory_open(&d, "/");
    enter();
    (void)lc_directory_next(&d, &e);
}
static void case_lc_directory_close(void) { lc_directory d; (void)lc_directory_open(&d, "/"); enter(); lc_directory_close(&d); }
/*
 * The file helpers. "/" is there already, so lc_directory_create_all makes
 * the mkdirat that finds it and the statx that sees a directory, every
 * call it can make, and changes nothing. A removal of a file that is not
 * there still syncs its directory, /dev, as lc_file_sync_parent's case does.
 */
static void case_lc_file_exists(void) { enter(); (void)lc_file_exists("/dev/null"); }
static void case_lc_file_is_directory(void) { enter(); (void)lc_file_is_directory("/dev"); }
static void case_lc_directory_is_empty(void) { enter(); (void)lc_directory_is_empty("/dev"); }
static void case_lc_directory_create_all(void) { enter(); (void)lc_directory_create_all("/", 0755); }
static void case_lc_file_remove_durable(void) { enter(); (void)lc_file_remove_durable("/dev/lightc-test-index-none"); }
/*
 * Opening in a root, a write in one and the walk. In a directory the case
 * makes in the suite's own, before enter(), an atomic write in that root
 * opens its directory with openat2 and goes through every step, and one
 * of a directory there fails at the rename and removes its temporary
 * file; a plain write of /dev/null opens no new file. The case removes
 * what it made after, with unlinkat, which the function makes too. The
 * walk goes through /dev and the directories in it, with
 * LC_WALK_SAME_MOUNT, so that it makes its statx, and its path is asked
 * in a visit, after which the case exits.
 */
static void case_lc_openat_in(void) { enter(); (void)lc_openat_in(-1, "x", O_RDONLY, 0); }
static void case_lc_file_write_all_at(void) {
    static char dir[4096 + 64];
    size_t n = lc_string_length(root) - 3;   /* the suite's directory: root without its "../" */
    lc_bytes_copy(dir, root, n);
    lc_bytes_copy(dir + n, "test_index_write_at.dir", sizeof "test_index_write_at.dir");
    (void)lc_kernel_mkdirat(AT_FDCWD, dir, 0700);
    int32_t at = (int32_t)lc_kernel_open_file(dir, O_PATH | O_DIRECTORY | O_CLOEXEC, 0);
    (void)lc_kernel_mkdirat(at, "sub", 0700);
    const int32_t in_root = LC_FILE_WRITE_ATOMIC | LC_FILE_WRITE_IN_ROOT;
    enter();
    (void)lc_file_write_all_at(at, "/file", "x", 1, 0600, in_root | LC_FILE_WRITE_NOFOLLOW);
    (void)lc_file_write_all_at(at, "../sub", "x", 1, 0600, in_root);
    (void)lc_file_write_all_at(AT_FDCWD, "/dev/null", "x", 1, 0, LC_FILE_WRITE_EXISTING);
    (void)lc_kernel_unlinkat(at, "file", 0);
    (void)lc_kernel_unlinkat(at, "sub", AT_REMOVEDIR);
    (void)lc_kernel_unlinkat(AT_FDCWD, dir, AT_REMOVEDIR);
}
static int32_t index_walk_visit(const lc_directory_walk_entry *entry, void *arg) {
    (void)arg;
    if (entry->visit == LC_WALK_ERROR) return LC_WALK_SKIP;
    return entry->visit == LC_WALK_PRE && entry->depth >= 2 ? LC_WALK_SKIP : 0;
}
static void case_lc_directory_walk(void) {
    enter();
    (void)lc_directory_walk(AT_FDCWD, "/dev", LC_WALK_SAME_MOUNT, index_walk_visit, NULL);
}
static int32_t index_walk_path(const lc_directory_walk_entry *entry, void *arg) {
    (void)arg;
    if (entry->depth == 0) return 0;
    char path[64];
    enter();
    (void)lc_directory_walk_path(entry, path, sizeof path);
    lc_kernel_exit(0);
}
static void case_lc_directory_walk_path(void) { (void)lc_directory_walk(AT_FDCWD, "/", 0, index_walk_path, NULL); }
/*
 * Mapped files. The suite's own program, /proc/self/exe, is a regular file
 * that is not empty, so a map of it with both flags makes every call the
 * function can make: the open, statx, mmap, close and madvise. The unmap's
 * case maps it before enter().
 */
static void case_lc_file_map(void) {
    lc_file_mapping m;
    enter();
    (void)lc_file_map("/proc/self/exe", LC_FILE_MAP_WILLNEED | LC_FILE_MAP_POPULATE, &m);
}
static void case_lc_file_unmap(void) {
    lc_file_mapping m;
    (void)lc_file_map("/proc/self/exe", 0, &m);
    enter();
    lc_file_unmap(&m);
}

/* lightc/socket.h */

static int32_t tcp(void) { return (int32_t)lc_socket_open(LC_AF_INET, LC_SOCK_STREAM, 0).value; }
static const uint8_t loopback6[16] = { [15] = 1 };

static void case_lc_host_to_network_16(void) { enter(); (void)lc_host_to_network_16(1); }
static void case_lc_host_to_network_32(void) { enter(); (void)lc_host_to_network_32(1); }
static void case_lc_network_to_host_16(void) { enter(); (void)lc_network_to_host_16(1); }
static void case_lc_network_to_host_32(void) { enter(); (void)lc_network_to_host_32(1); }
static void case_lc_socket_address_create(void) { enter(); (void)lc_socket_address_create(127, 0, 0, 1, 80); }
static void case_lc_socket_address_any(void) { enter(); (void)lc_socket_address_any(80); }
static void case_lc_socket_address6_create(void) { enter(); (void)lc_socket_address6_create(loopback6, 80); }
static void case_lc_socket_address6_loopback(void) { enter(); (void)lc_socket_address6_loopback(80); }
static void case_lc_socket_address6_any(void) { enter(); (void)lc_socket_address6_any(80); }
/* The deprecated forms still get a case, as every function of the header does. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
static void case_lc_socket_create(void) { enter(); (void)lc_socket_create(LC_SOCK_STREAM); }
static void case_lc_socket_accept(void) { lc_socket_address a; enter(); (void)lc_socket_accept(-1, &a); }
#pragma GCC diagnostic pop
static void case_lc_socket_open(void) { enter(); (void)lc_socket_open(LC_AF_INET, LC_SOCK_DGRAM, 0); }
static void case_lc_socket_accept_flags(void) { lc_socket_address a; uint32_t n = sizeof a; enter(); (void)lc_socket_accept_flags(-1, &a, &n, LC_SOCK_NONBLOCK); }
static void case_lc_socket_get_option(void) { int32_t v; uint32_t n = sizeof v; enter(); (void)lc_socket_get_option(-1, LC_SOL_SOCKET, LC_SO_ERROR, &v, &n); }
static void case_lc_socket_set_option(void) { int32_t v = 1; enter(); (void)lc_socket_set_option(-1, LC_SOL_SOCKET, LC_SO_REUSEADDR, &v, sizeof v); }
static void case_lc_socket_send_to_sockaddr(void) { lc_socket_address a = lc_socket_address_any(1); enter(); (void)lc_socket_send_to_sockaddr(-1, "x", 1, 0, &a, sizeof a); }
static void case_lc_socket_receive_from_sockaddr(void) { char b[8]; lc_socket_address a; uint32_t n = sizeof a; enter(); (void)lc_socket_receive_from_sockaddr(-1, b, sizeof b, 0, &a, &n); }
static void case_lc_socket_close(void) { enter(); lc_socket_close(-1); }
static void case_lc_socket_set_reuse_address(void) { int32_t fd = tcp(); enter(); (void)lc_socket_set_reuse_address(fd); }
static void case_lc_socket_bind(void) {
    int32_t fd = tcp();
    lc_socket_address a = lc_socket_address_create(127, 0, 0, 1, 0);
    enter();
    (void)lc_socket_bind(fd, &a);
}
static void case_lc_socket_listen(void) { int32_t fd = tcp(); enter(); (void)lc_socket_listen(fd, 1); }
static void case_lc_socket_connect(void) { lc_socket_address a = lc_socket_address_any(1); enter(); (void)lc_socket_connect(-1, &a); }
static void case_lc_socket_send(void) { enter(); (void)lc_socket_send(-1, "x", 1); }
static void case_lc_socket_receive(void) { char b[8]; enter(); (void)lc_socket_receive(-1, b, sizeof b); }
static void case_lc_socket_send_to(void) { lc_socket_address a = lc_socket_address_any(1); enter(); (void)lc_socket_send_to(-1, "x", 1, &a); }
static void case_lc_socket_receive_from(void) { char b[8]; lc_socket_address a; enter(); (void)lc_socket_receive_from(-1, b, sizeof b, &a); }
static void case_lc_socket_shutdown(void) { enter(); (void)lc_socket_shutdown(-1, 0); }
static void case_lc_socket_listen_on(void) { lc_socket_address a = lc_socket_address_any(0); enter(); (void)lc_socket_listen_on(&a, 1); }
static void case_lc_socket_connect_to(void) { enter(); (void)lc_socket_connect_to(127, 0, 0, 1, 1); }
static void case_lc_socket_tcp6(void) { enter(); (void)lc_socket_tcp6(); }
static void case_lc_socket_udp6(void) { enter(); (void)lc_socket_udp6(); }
static void case_lc_socket_bind6(void) { lc_socket_address6 a = lc_socket_address6_loopback(0); enter(); (void)lc_socket_bind6(-1, &a); }
static void case_lc_socket_listen6(void) { enter(); (void)lc_socket_listen6(-1, 1); }
static void case_lc_socket_accept6(void) { lc_socket_address6 a; enter(); (void)lc_socket_accept6(-1, &a); }
static void case_lc_socket_connect6(void) { lc_socket_address6 a = lc_socket_address6_loopback(1); enter(); (void)lc_socket_connect6(-1, &a); }

/* lightc/netlink.h: the buffers are on the stack, which enter() leaves
 * writable. */

#define NETLINK_BEGUN(b, buf) \
    lc_netlink_builder b; uint32_t buf[64]; (void)lc_netlink_begin(&b, buf, sizeof buf, RTM_GETLINK, 0, 1)

static void case_lc_netlink_begin(void) { lc_netlink_builder b; uint32_t buf[16]; enter(); (void)lc_netlink_begin(&b, buf, sizeof buf, RTM_GETLINK, 0, 1); }
static void case_lc_netlink_add_data(void) { NETLINK_BEGUN(b, buf); lc_ifinfomsg ifi = { 0 }; enter(); (void)lc_netlink_add_data(&b, &ifi, sizeof ifi); }
static void case_lc_netlink_add_attr(void) { NETLINK_BEGUN(b, buf); enter(); (void)lc_netlink_add_attr(&b, IFLA_IFALIAS, "x", 1); }
static void case_lc_netlink_add_attr_u8(void) { NETLINK_BEGUN(b, buf); enter(); (void)lc_netlink_add_attr_u8(&b, IFLA_CARRIER, 1); }
static void case_lc_netlink_add_attr_u16(void) { NETLINK_BEGUN(b, buf); enter(); (void)lc_netlink_add_attr_u16(&b, 1, 1); }
static void case_lc_netlink_add_attr_u32(void) { NETLINK_BEGUN(b, buf); enter(); (void)lc_netlink_add_attr_u32(&b, IFLA_MTU, 1500); }
static void case_lc_netlink_add_attr_string(void) { NETLINK_BEGUN(b, buf); enter(); (void)lc_netlink_add_attr_string(&b, IFLA_IFNAME, "lo"); }
static void case_lc_netlink_nest_begin(void) { NETLINK_BEGUN(b, buf); enter(); (void)lc_netlink_nest_begin(&b, IFLA_LINKINFO); }
static void case_lc_netlink_nest_end(void) { NETLINK_BEGUN(b, buf); (void)lc_netlink_nest_begin(&b, IFLA_LINKINFO); enter(); (void)lc_netlink_nest_end(&b); }
static void case_lc_netlink_finish(void) { NETLINK_BEGUN(b, buf); enter(); (void)lc_netlink_finish(&b); }
static void case_lc_netlink_messages(void) { uint32_t buf[4] = { 16 }; enter(); (void)lc_netlink_messages(buf, sizeof buf); }
static void case_lc_netlink_next_message(void) {
    NETLINK_BEGUN(b, buf);
    lc_netlink_cursor c = lc_netlink_messages(buf, b.length);
    lc_netlink_message m;
    enter();
    (void)lc_netlink_next_message(&c, &m);
}
static void case_lc_netlink_read_header(void) {
    uint32_t buf[8] = { 0 };
    lc_netlink_message m = { .payload = (const uint8_t *)buf, .payload_length = sizeof buf };
    lc_ifinfomsg ifi;
    lc_netlink_cursor c;
    enter();
    (void)lc_netlink_read_header(&m, &ifi, sizeof ifi, &c);
}
static void case_lc_netlink_next_attr(void) { uint8_t v[8] = { 8, 0, 4 }; lc_netlink_cursor c = { v, sizeof v }; lc_netlink_attr a; enter(); (void)lc_netlink_next_attr(&c, &a); }
static void case_lc_netlink_find_attr(void) { uint8_t v[8] = { 8, 0, 4 }; lc_netlink_cursor c = { v, sizeof v }; lc_netlink_attr a; enter(); (void)lc_netlink_find_attr(&c, IFLA_MTU, &a); }
static void case_lc_netlink_nested(void) { uint8_t v[4] = { 0 }; lc_netlink_attr a = { .value = v, .length = sizeof v }; enter(); (void)lc_netlink_nested(&a); }
static void case_lc_netlink_attr_u8(void) { uint8_t v[1] = { 1 }; lc_netlink_attr a = { .value = v, .length = sizeof v }; enter(); (void)lc_netlink_attr_u8(&a); }
static void case_lc_netlink_attr_u16(void) { uint8_t v[2] = { 1 }; lc_netlink_attr a = { .value = v, .length = sizeof v }; enter(); (void)lc_netlink_attr_u16(&a); }
static void case_lc_netlink_attr_u32(void) { uint8_t v[4] = { 1 }; lc_netlink_attr a = { .value = v, .length = sizeof v }; enter(); (void)lc_netlink_attr_u32(&a); }
static void case_lc_netlink_attr_string(void) { uint8_t v[3] = "lo"; lc_netlink_attr a = { .value = v, .length = sizeof v }; char t[4]; enter(); (void)lc_netlink_attr_string(&a, t, sizeof t); }
static void case_lc_netlink_request(void) { NETLINK_BEGUN(b, buf); uint32_t r[16]; enter(); (void)lc_netlink_request(-1, &b, r, sizeof r, NULL, NULL); }

/* lightc/time.h */

static void case_lc_time_now(void) { enter(); (void)lc_time_now(); }
static void case_lc_time_now_unix(void) { enter(); (void)lc_time_now_unix(); }
static void case_lc_time_now_monotonic(void) { enter(); (void)lc_time_now_monotonic(); }
static void case_lc_time_now_ns(void) { enter(); (void)lc_time_now_ns(LC_CLOCK_REALTIME); }
static void case_lc_time_from_unix(void) { enter(); (void)lc_time_from_unix(0); }
static void case_lc_time_to_unix(void) { lc_date_time dt = lc_time_from_unix(0); enter(); (void)lc_time_to_unix(&dt); }
static void case_lc_time_start_timer(void) { enter(); (void)lc_time_start_timer(); }
static void case_lc_time_elapsed_nanoseconds(void) { int64_t t = lc_time_start_timer(); enter(); (void)lc_time_elapsed_nanoseconds(t); }
static void case_lc_time_elapsed_microseconds(void) { int64_t t = lc_time_start_timer(); enter(); (void)lc_time_elapsed_microseconds(t); }
static void case_lc_time_elapsed_milliseconds(void) { int64_t t = lc_time_start_timer(); enter(); (void)lc_time_elapsed_milliseconds(t); }
static void case_lc_time_format(void) { lc_date_time dt = lc_time_from_unix(0); char b[64]; enter(); (void)lc_time_format(&dt, b, sizeof b); }
static void case_lc_time_format_date(void) { lc_date_time dt = lc_time_from_unix(0); char b[64]; enter(); (void)lc_time_format_date(&dt, b, sizeof b); }
static void case_lc_time_format_time(void) { lc_date_time dt = lc_time_from_unix(0); char b[64]; enter(); (void)lc_time_format_time(&dt, b, sizeof b); }
static void case_lc_time_format_iso8601(void) { lc_date_time dt = lc_time_from_unix(0); char b[64]; enter(); (void)lc_time_format_iso8601(&dt, b, sizeof b); }
static void case_lc_time_sleep_milliseconds(void) { enter(); lc_time_sleep_milliseconds(1); }
static void case_lc_time_sleep_microseconds(void) { enter(); lc_time_sleep_microseconds(1); }
static void case_lc_time_sleep_until(void) { enter(); lc_time_sleep_until(1); }
static void case_lc_time_monotonic_ms(void) { enter(); (void)lc_time_monotonic_ms(); }
static void case_lc_time_boottime_ms(void) { enter(); (void)lc_time_boottime_ms(); }
static int32_t timer_fd(void) { return (int32_t)lc_timer_fd_create(LC_CLOCK_MONOTONIC, LC_TIMER_FD_NONBLOCK).value; }
static void case_lc_timer_fd_create(void) { enter(); (void)lc_timer_fd_create(LC_CLOCK_MONOTONIC, LC_TIMER_FD_NONBLOCK); }
static void case_lc_timer_fd_set(void) { int32_t fd = timer_fd(); enter(); (void)lc_timer_fd_set(fd, 1000000000, 0, 0); }
static void case_lc_timer_fd_read(void) { int32_t fd = timer_fd(); enter(); (void)lc_timer_fd_read(fd); }

/* lightc/signal.h */

static void case_lc_signal_handle(void) { enter(); (void)lc_signal_handle(LC_SIGQUIT, any_handler); }
static void case_lc_signal_block(void) { enter(); (void)lc_signal_block(LC_SIGQUIT); }
static void case_lc_signal_unblock(void) { enter(); (void)lc_signal_unblock(LC_SIGQUIT); }
static void case_lc_on_crash(void) { enter(); (void)lc_on_crash(any_handler); }
static void case_lc_on_shutdown(void) { enter(); lc_on_shutdown(any_handler); }
static void case_lc_signal_ignore(void) { enter(); (void)lc_signal_ignore(LC_SIGQUIT); }
static void case_lc_signal_reset(void) { enter(); (void)lc_signal_reset(LC_SIGQUIT); }
static void any_action(int signo, const lc_signal_info *info, void *context) {
    (void)signo;
    (void)info;
    (void)context;
}
static void case_lc_signal_action(void) {
    lc_signal_set mask = { 0 };
    enter();
    (void)lc_signal_action(LC_SIGQUIT, any_action, mask, LC_SIGNAL_RESTART);
}
static void case_lc_signal_set_empty(void) { enter(); (void)lc_signal_set_empty(); }
static void case_lc_signal_set_full(void) { enter(); (void)lc_signal_set_full(); }
static void case_lc_signal_set_add(void) { lc_signal_set set = { 0 }; enter(); (void)lc_signal_set_add(&set, LC_SIGQUIT); }
static void case_lc_signal_set_remove(void) { lc_signal_set set = { 0 }; enter(); (void)lc_signal_set_remove(&set, LC_SIGQUIT); }
static void case_lc_signal_set_has(void) { lc_signal_set set = { 0 }; enter(); (void)lc_signal_set_has(set, LC_SIGQUIT); }
static void case_lc_signal_fd_create(void) { lc_signal_set set = { 0 }; enter(); (void)lc_signal_fd_create(set, LC_SIGNAL_FD_NONBLOCK); }
static void case_lc_signal_fd_read(void) {
    lc_signal_set set = { 0 };
    int32_t fd = (int32_t)lc_signal_fd_create(set, LC_SIGNAL_FD_NONBLOCK).value;
    lc_signal_info info;
    enter();
    (void)lc_signal_fd_read(fd, &info, 1);
}
static void case_lc_on_crash_info(void) { enter(); (void)lc_on_crash_info(any_action); }

/* lightc/assert.h */

/* lc_panic_at ends the process by SIGABRT: a handler of it ends the case
 * with status 0 once lc_panic_at has sent it, and stderr goes to
 * /dev/null, so its line does not mix with the suite's. */
static void abort_exits(int signo, void *info, void *context) {
    (void)signo;
    (void)info;
    (void)context;
    lc_kernel_exit(0);
}
static void case_lc_panic_at(void) {
    (void)lc_kernel_duplicate_fd(devnull(), 2, 0);
    lc_kernel_sigaction sa = {0};
    sa.handler = (void *)(uintptr_t)abort_exits;
    sa.flags = SA_SIGINFO;
#if defined(__x86_64__)
    sa.flags |= SA_RESTORER;
    sa.restorer = (void *)(uintptr_t)abort_exits;
#endif
    (void)lc_syscall4(SYS_rt_sigaction, LC_SIGABRT, (int64_t)&sa, 0, 8);
    enter();
    lc_panic_at("test_index.c", 1, "lc_panic_at's case");
}

/* lightc/print.h */

static void case_lc_print_char(void) { int32_t fd = devnull(); enter(); lc_print_char(fd, 'x'); }
static void case_lc_print_string(void) { int32_t fd = devnull(); enter(); lc_print_string(fd, "x", 1); }
static void case_lc_print_line(void) { int32_t fd = devnull(); enter(); lc_print_line(fd, "x", 1); }
static void case_lc_print_newline(void) { int32_t fd = devnull(); enter(); lc_print_newline(fd); }
static void case_lc_print_signed(void) { int32_t fd = devnull(); enter(); lc_print_signed(fd, -42); }
static void case_lc_print_unsigned(void) { int32_t fd = devnull(); enter(); lc_print_unsigned(fd, 42); }
static void case_lc_print_hex(void) { int32_t fd = devnull(); enter(); lc_print_hex(fd, 0xabc); }
static void case_lc_print_byte_hex(void) { int32_t fd = devnull(); enter(); lc_print_byte_hex(fd, 0xab); }
static void case_lc_print_double(void) { int32_t fd = devnull(); enter(); lc_print_double(fd, 1.5); }

/* lightc/log.h: each case sends the log to /dev/null first. */

static void quiet(void) { lc_log_set_output(devnull()); }
static void case_lc_log_set_level(void) { enter(); lc_log_set_level(LC_LOG_INFO); }
static void case_lc_log_set_output(void) { enter(); lc_log_set_output(2); }
static void case_lc_log_set_format(void) { enter(); lc_log_set_format(LC_LOG_FORMAT_TEXT); }
static void case_lc_log(void) { quiet(); enter(); lc_log(LC_LOG_INFO, "x"); }
static void case_lc_log_string(void) { quiet(); enter(); lc_log_string(LC_LOG_INFO, "x", 1); }
static void case_lc_log_begin(void) { lc_log_entry e; quiet(); enter(); lc_log_begin(&e, LC_LOG_INFO); }
static void case_lc_log_commit(void) { lc_log_entry e; quiet(); lc_log_begin(&e, LC_LOG_INFO); enter(); lc_log_commit(&e); }
static void case_lc_log_is_enabled(void) { enter(); (void)lc_log_is_enabled(LC_LOG_INFO); }
/* A reopen of /dev/null over the /dev/null of quiet(): every call it can
 * make, and nothing changes. */
static void case_lc_log_reopen(void) { quiet(); enter(); (void)lc_log_reopen("/dev/null"); }

/* lightc/probe.h: the child has no answer kept yet, as the suite never
 * probes, so each probe makes its calls. */

static void case_lc_probe_kernel(void) {
    enter();
    for (int32_t f = LC_KFEAT_FCHMODAT2; f <= (int32_t)LC_KFEAT_IO_URING; f++)
        (void)lc_probe_kernel((lc_kernel_feature)f);
}

/* lightc/event.h */

static int32_t event_fd(uint32_t initial) { return (int32_t)lc_event_fd_create(initial, LC_EVENT_FD_NONBLOCK).value; }
static void case_lc_event_fd_create(void) { enter(); (void)lc_event_fd_create(0, 0); }
static void case_lc_event_fd_write(void) { int32_t fd = event_fd(0); enter(); (void)lc_event_fd_write(fd, 1); }
static void case_lc_event_fd_read(void) { int32_t fd = event_fd(1); uint64_t n; enter(); (void)lc_event_fd_read(fd, &n); }
/* A deadline of 1 has passed, so each reads the clock and polls once:
 * /dev/null is ready to read. */
static void case_lc_poll(void) {
    lc_pollfd one = { .fd = devnull(), .events = LC_POLLIN, .revents = 0 };
    enter();
    (void)lc_poll(&one, 1, 1);
}
static void case_lc_wait_fd(void) { int32_t fd = devnull(); enter(); (void)lc_wait_fd(fd, LC_POLLIN, 1); }
/* lightc/process.h: the case's child has no child of its own, so each
 * wait gives LC_ERR_CHILD at once, and fd -1 is no pidfd. */

static void case_lc_pidfd_open(void) { enter(); (void)lc_pidfd_open(-1, 0); }
static void case_lc_pidfd_send_signal(void) { enter(); (void)lc_pidfd_send_signal(-1, 0); }
static void case_lc_process_wait(void) { lc_wait_status s; enter(); (void)lc_process_wait(-1, LC_WAIT_NOHANG, &s); }
static void case_lc_process_wait_pid(void) { lc_wait_status s; enter(); (void)lc_process_wait_pid(-1, LC_WAIT_NOHANG, &s); }
static void case_lc_wait_status_exit_code(void) {
    lc_wait_status s = { LC_CHILD_KILLED, 0, LC_SIGTERM, false };
    enter();
    (void)lc_wait_status_exit_code(&s);
}
/* lc_process_start_time reads the case's own /proc/self/stat. */
static void case_lc_proc_path(void) { char b[64]; enter(); (void)lc_proc_path(b, sizeof b, 0, "stat"); }
static void case_lc_process_start_time(void) { enter(); (void)lc_process_start_time(0); }

/* lc_close_range closes fds far above any the case has; lc_close_all_except
 * every one but the standard three, none of which the case needs after
 * enter(). lc_process_spawn starts a program that is not there: its
 * child, under the same filter and in the same memory, makes the calls of
 * an exec that fails, and the spawn reaps it. A call the filter refused
 * would kill that child by SIGSYS, whose handler it has reset, so that
 * the spawn would report a start: the case exits 97 then. */
static void case_lc_close_range(void) { enter(); (void)lc_close_range(100000, 100001, 0); }
static void case_lc_close_all_except(void) {
    static const int32_t keep[] = { 0, 1, 2 };
    enter();
    (void)lc_close_all_except(keep, 3, 0);
}
static void case_lc_process_spawn(void) {
    char *none[] = { NULL };
    lc_spawn_options options = { .path = "/nonexistent-lightc", .argv = none, .envp = none,
                                 .flags = LC_SPAWN_PIDFD };
    lc_spawn_result result;
    enter();
    if (lc_process_spawn(&options, NULL, 0, &result).error != LC_ERR_NOENT) lc_kernel_exit(97);
}

/* lightc/userns.h: the maps of the suite's own process, which the kernel
 * never lets anyone write, so the call opens both files, writes the gid
 * map, which fails, and closes them. */

static void case_lc_userns_set_maps(void) {
    lc_id_range one[1] = { { 0, 100000, 1 } };
    enter();
    (void)lc_userns_set_maps(0, one, 1, one, 1, 0);
}

/* lightc/path.h: lexical, so each case only calls its function, with any
 * buffer on its own stack: the filter allows it no system call, and the
 * index calls it clone-safe, so it runs with the program's data read-only
 * and no thread pointer. */

static void case_lc_path_join(void) {
    char buf[32];
    enter();
    (void)lc_path_join(buf, sizeof buf, "/srv/root/", "/etc/passwd");
}

static void case_lc_path_normalize(void) {
    char buf[32];
    enter();
    (void)lc_path_normalize(buf, sizeof buf, "//srv/./root//");
}

static void case_lc_path_parent(void) {
    char buf[32];
    enter();
    (void)lc_path_parent(buf, sizeof buf, "/srv/root/etc/");
}

static void case_lc_path_is_under(void) {
    enter();
    (void)lc_path_is_under("/srv/root/etc", "/srv/root");
}
/* lightc/random.h: each fills a buffer on its own stack, which enter()
 * leaves writable, from getrandom. */

static void case_lc_random_bytes(void) { uint8_t buf[16]; enter(); (void)lc_random_bytes(buf, sizeof buf); }
static void case_lc_random_hex(void) { char buf[16]; enter(); (void)lc_random_hex(buf, sizeof buf); }

/* lightc/sort.h: lc_sort makes no system call and touches no state of the
 * library, and the index calls it clone-safe, so the case sorts an array
 * on its own stack with a comparison that counts its calls in a context
 * there too, under a filter that allows it no system call, with the
 * program's data read-only and no thread pointer. A sort that went wrong
 * ends the child with status 1. */
static int32_t case_sort_compare(const void *a, const void *b, void *context) {
    ++*(uint32_t *)context;
    int32_t x = *(const int32_t *)a, y = *(const int32_t *)b;
    return (x > y) - (x < y);
}

static void case_lc_sort(void) {
    int32_t values[9] = { 5, -1, 7, 3, 3, 0, 9, -4, 2 };
    uint32_t calls = 0;
    enter();
    lc_sort(values, 9, sizeof values[0], case_sort_compare, &calls);
    for (size_t i = 1; i < 9; i++)
        if (values[i - 1] > values[i]) lc_kernel_exit(1);
    if (calls == 0) lc_kernel_exit(1);
}

/* lightc/digest.h: SHA-256 and CRC-32 make no system call and touch no
 * state of the library, and the index calls each clone-safe, so each case
 * hashes bytes of the program's read-only data or of its own stack, into a
 * context and a digest on its stack, under a filter that allows it no
 * system call, with the program's data read-only and no thread pointer.
 * The bytes are more than a block, so a block is hashed from them where
 * they lie and the rest waits in the context. A digest that went wrong
 * ends the child with status 1. */
static const char case_digest_text[] =
    "SHA-256 and CRC-32 make no system call, so a seccomp filter may allow none";

static void case_lc_sha256_start(void) {
    lc_sha256_context context;
    enter();
    lc_sha256_start(&context);
    if (context.length != 0) lc_kernel_exit(1);
}
static void case_lc_sha256_add(void) {
    lc_sha256_context context;
    lc_sha256_start(&context);
    enter();
    lc_sha256_add(&context, case_digest_text, sizeof case_digest_text - 1);
    if (context.length != sizeof case_digest_text - 1) lc_kernel_exit(1);
}
static void case_lc_sha256_finish(void) {
    lc_sha256_context context;
    uint8_t digest[LC_SHA256_BYTES];
    lc_sha256_start(&context);
    lc_sha256_add(&context, case_digest_text, sizeof case_digest_text - 1);
    enter();
    lc_sha256_finish(&context, digest);
}
static void case_lc_sha256(void) {
    uint8_t digest[LC_SHA256_BYTES];
    enter();
    lc_sha256("abc", 3, digest);
    if (digest[0] != 0xba || digest[31] != 0xad) lc_kernel_exit(1);
}
static void case_lc_sha256_hex(void) {
    uint8_t digest[LC_SHA256_BYTES];
    char hex[LC_SHA256_HEX + 1];
    lc_bytes_fill(digest, 0xa5, sizeof digest);
    enter();
    lc_sha256_hex(digest, hex);
    if (hex[0] != 'a' || hex[63] != '5' || hex[64] != '\0') lc_kernel_exit(1);
}
static void case_lc_sha256_hex_valid(void) {
    volatile bool b;
    enter();
    b = lc_sha256_hex_valid("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", 64);
    if (!b) lc_kernel_exit(1);
}
static void case_lc_crc32_add(void) {
    volatile uint32_t crc;
    enter();
    crc = lc_crc32_add(0, case_digest_text, sizeof case_digest_text - 1);
    crc = lc_crc32_add(0, "123456789", 9);
    if (crc != 0xcbf43926u) lc_kernel_exit(1);
}

/* lightc/deflate.h: decoding makes no system call and touches no state of
 * the library, and the index calls both functions clone-safe, so each
 * case decodes a gzip member of the program's read-only data, one dynamic
 * block, with the decoder's state and its output on its own stack, under
 * a filter that allows it no system call, with the program's data
 * read-only and no thread pointer. A decoding that went wrong ends the
 * child with status 1. */
static const char case_inflate_text[] =
    "DEFLATE and gzip decoding make no system call, so a seccomp filter may allow none; none at all.";
static const uint8_t case_inflate_gzip[] = {   /* zlib's level 9 of case_inflate_text, as gzip */
    0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x03, 0x1d, 0x8a, 0xc1, 0x0d, 0x80, 0x20,
    0x10, 0x04, 0x5b, 0xd9, 0x02, 0x8c, 0x0d, 0xf8, 0x32, 0x11, 0x5f, 0x3e, 0x6d, 0xe0, 0x02, 0x27,
    0x21, 0xc2, 0x1d, 0x11, 0x12, 0x83, 0xd5, 0x8b, 0x7e, 0xe6, 0x31, 0x33, 0x8b, 0x59, 0xb7, 0x79,
    0x37, 0x20, 0x71, 0xf0, 0x4f, 0xc8, 0x70, 0x6c, 0xd5, 0x05, 0xf1, 0x48, 0x74, 0x32, 0x44, 0x51,
    0x5a, 0xa9, 0x9c, 0x60, 0x29, 0xc6, 0x01, 0x45, 0x41, 0x28, 0x6c, 0xad, 0xa6, 0x8c, 0x23, 0xc4,
    0xca, 0x57, 0x1f, 0x1b, 0x7a, 0xd4, 0xbb, 0xdf, 0xc2, 0xd3, 0x4f, 0x50, 0xfd, 0xdc, 0xf8, 0x02,
    0x3e, 0x3b, 0x84, 0xed, 0x5f, 0x00, 0x00, 0x00,
};

static void case_lc_inflate_start(void) {
    lc_inflate_state state;
    enter();
    lc_inflate_start(&state, LC_INFLATE_GZIP);
    if (state.input_total != 0 || state.output_total != 0) lc_kernel_exit(1);
}
static void case_lc_inflate_step(void) {
    lc_inflate_state state;
    char out[sizeof case_inflate_text];
    size_t consumed, produced;
    lc_inflate_start(&state, LC_INFLATE_GZIP);
    enter();
    lc_result r = lc_inflate_step(&state, case_inflate_gzip, sizeof case_inflate_gzip, true, out, sizeof out,
                                  &consumed, &produced);
    if (r.error != 0 || r.value != LC_INFLATE_DONE || consumed != sizeof case_inflate_gzip ||
        produced != sizeof case_inflate_text - 1 ||
        lc_bytes_compare(out, case_inflate_text, sizeof case_inflate_text - 1) != 0)
        lc_kernel_exit(1);
}

/* lightc/memory.h: the startup data is the child's copy of the suite's,
 * which _start initialized. Each case of an arena function makes its own
 * arena first. lc_runtime_init gets a stack of its own, which it keeps a
 * pointer to: the child ends when the case returns. */

static void case_lc_runtime_page_size(void) { enter(); (void)lc_runtime_page_size(); }
static void case_lc_runtime_init(void) {
    uint64_t stack[] = { 0, 0, 0, LC_AT_PAGESZ, lc_runtime_page_size(), LC_AT_NULL, 0 };
    enter();
    lc_runtime_init(stack);
}
static void case_lc_runtime_argc(void) { enter(); (void)lc_runtime_argc(); }
static void case_lc_runtime_argv(void) { enter(); (void)lc_runtime_argv(); }
static void case_lc_runtime_envp(void) { enter(); (void)lc_runtime_envp(); }
static void case_lc_auxv_get(void) { enter(); (void)lc_auxv_get(LC_AT_PAGESZ); (void)lc_auxv_get(1000); }
static void case_lc_env_get(void) { enter(); (void)lc_env_get("PATH", 4); (void)lc_env_get("LIGHTC_UNSET", 12); }
static void case_lc_allocate_pages(void) { enter(); (void)lc_allocate_pages(1); }
static void case_lc_free_pages(void) {
    lc_result_ptr pages = lc_allocate_pages(1);
    enter();
    if (pages.error == 0) lc_free_pages(pages.value, 1);
}
static void case_lc_arena_create(void) { enter(); (void)lc_arena_create(4096); }
static void case_lc_arena_destroy(void) { lc_arena a = lc_arena_create(4096); enter(); lc_arena_destroy(&a); }
static void case_lc_arena_allocate(void) { lc_arena a = lc_arena_create(4096); enter(); (void)lc_arena_allocate(&a, 16); }
static void case_lc_arena_allocate_aligned(void) {
    lc_arena a = lc_arena_create(4096);
    enter();
    (void)lc_arena_allocate_aligned(&a, 16, 64);
}
static void case_lc_arena_reset(void) { lc_arena a = lc_arena_create(4096); enter(); lc_arena_reset(&a); }
static void case_lc_arena_get_used(void) { lc_arena a = lc_arena_create(4096); enter(); (void)lc_arena_get_used(&a); }
static void case_lc_arena_get_remaining(void) {
    lc_arena a = lc_arena_create(4096);
    enter();
    (void)lc_arena_get_remaining(&a);
}
static void case_lc_arena_get_stats(void) {
    lc_arena a = lc_arena_create(4096);
    lc_arena_stats stats;
    enter();
    lc_arena_get_stats(&a, &stats);
}

/* lightc/string.h and lightc/parse.h: text in and a value out, with no
 * system call and no state. Each case calls its function on text of the
 * program's read-only data, or on buffers of its own stack, and keeps the
 * result in a volatile of its stack, so the call is made though its
 * result is not used: the index calls each clone-safe, so it runs with the
 * program's data read-only and no thread pointer. */

static void case_lc_string_length(void) { volatile size_t n; enter(); n = lc_string_length("lightc"); (void)n; }
static void case_lc_string_equal(void) { volatile bool b; enter(); b = lc_string_equal("ab", 2, "ac", 2); (void)b; }
static void case_lc_string_compare(void) {
    volatile int32_t c;
    enter();
    c = lc_string_compare("ab", 2, "abc", 3);
    (void)c;
}
static void case_lc_string_starts_with(void) {
    volatile bool b;
    enter();
    b = lc_string_starts_with("lightc", 6, "light", 5);
    (void)b;
}
static void case_lc_string_ends_with(void) {
    volatile bool b;
    enter();
    b = lc_string_ends_with("lightc", 6, "c", 1);
    (void)b;
}
static void case_lc_string_find_byte(void) {
    volatile int64_t i;
    enter();
    i = lc_string_find_byte("lightc", 6, 't');
    (void)i;
}
static void case_lc_string_find_substring(void) {
    volatile int64_t i;
    enter();
    i = lc_string_find_substring("lightc", 6, "htc", 3);
    (void)i;
}
static void case_lc_string_contains(void) {
    volatile bool b;
    enter();
    b = lc_string_contains("lightc", 6, "ght", 3);
    (void)b;
}
static void case_lc_string_has_control(void) {
    volatile bool b;
    enter();
    b = lc_string_has_control("web\n", 4);
    (void)b;
}
static void case_lc_string_copy(void) {
    char dst[4];
    volatile int64_t v;
    enter();
    v = lc_string_copy(dst, sizeof dst, "lightc", 6).value;
    (void)v;
}
static void case_lc_bytes_copy(void) { char a[8] = "lightc", b[8]; enter(); (void)lc_bytes_copy(b, a, sizeof a); }
static void case_lc_bytes_move(void) { char a[8] = "lightc"; enter(); (void)lc_bytes_move(a + 1, a, 6); }
static void case_lc_bytes_fill(void) { char a[8]; enter(); (void)lc_bytes_fill(a, 0x5a, sizeof a); }
static void case_lc_bytes_compare(void) {
    char a[4] = "abc", b[4] = "abd";
    volatile int32_t c;
    enter();
    c = lc_bytes_compare(a, b, sizeof a);
    (void)c;
}

static void case_lc_parse_int64(void) {
    volatile int64_t v;
    enter();
    v = lc_parse_int64("-9223372036854775808", 20, INT64_MIN, INT64_MAX).value;
    (void)v;
}
static void case_lc_parse_uint64(void) {
    volatile int64_t v;
    enter();
    v = lc_parse_uint64("18446744073709551615", 20, 0, UINT64_MAX).value;
    (void)v;
}
static void case_lc_parse_duration_ms(void) {
    volatile int64_t v;
    enter();
    v = lc_parse_duration_ms("1.5m", 4, 1, INT64_MAX).value;
    (void)v;
}
/* Each just above a halfway point, by a digit past the 19th, so that the
 * call takes the slow path, which compares big integers on its stack. */
static void case_lc_parse_f64(void) {
    static const char text[] = "9007199254740993.000000000000000000001";
    double d;
    volatile double v;
    enter();
    v = lc_parse_f64(text, sizeof text - 1, &d).error == 0 ? d : 0;
    (void)v;
}
static void case_lc_parse_f32(void) {
    static const char text[] = "1.000000059604644775390625000000000001";
    float f;
    volatile float v;
    enter();
    v = lc_parse_f32(text, sizeof text - 1, &f).error == 0 ? f : 0;
    (void)v;
}

/* lightc/cpu.h: the suite never reads the set, so the child of each case
 * fixes it itself: from cpuid and xgetbv on x86_64, and from the auxv that
 * lightc keeps from startup on aarch64, with no system call. */

static void case_lc_cpu_features(void) { enter(); (void)lc_cpu_features(); }
static void case_lc_cpu_x86_64_level(void) { enter(); (void)lc_cpu_x86_64_level(); }
static void case_lc_cpu_features_disable(void) {
    enter();
    (void)lc_cpu_features_disable(LC_CPU_X86_AVX2 | LC_CPU_AARCH64_ASIMDDP);
    (void)lc_cpu_features();
    (void)lc_cpu_features_disable(0);
}
/* The count makes sched_getaffinity, with the mask on its stack: the case
 * of a kernel that refuses it, and of the mmap and munmap of a larger one,
 * is test_cpu's, under a filter of its own. */
static void case_lc_cpu_count_available(void) { enter(); (void)lc_cpu_count_available(); }

/* lightc/async.h: only lc_async_ring_fd has a case, so the header is not in
 * covered below. The ring is made before enter(), as making it takes
 * io_uring_setup and the heap; without io_uring the case calls nothing. */
static void case_lc_async_ring_fd(void) {
    lc_result_ptr ring = lc_async_ring_create(4);
    volatile int32_t fd;
    enter();
    if (lc_ptr_is_err(ring)) return;
    fd = lc_async_ring_fd(ring.value);
    (void)fd;
}

/* lightc/heap.h: only lc_heap_collect and lc_heap_trim have cases, so the
 * header is not in covered below. Each case gives its call something to
 * give back first, with the heap calls that make it: an empty page for
 * lc_heap_collect, which it madvises; for lc_heap_trim, two reserve pages,
 * which four pages of a class freed in order leave, and a large block in
 * the large-block cache, which it madvises and unmaps. */
static void case_lc_heap_collect(void) {
    lc_heap_free(lc_heap_allocate(2000).value);
    enter();
    (void)lc_heap_collect();
}
static void case_lc_heap_trim(void) {
    void *blocks[4 * 18];   /* 3500 bytes take the 3584-byte class, 18 a page */
    for (size_t i = 0; i < 4 * 18; i++) blocks[i] = lc_heap_allocate(3500).value;
    for (size_t i = 0; i < 4 * 18; i++) lc_heap_free(blocks[i]);
    lc_heap_free(lc_heap_allocate(20000).value);
    enter();
    (void)lc_heap_trim(0);
}

/* lightc/coroutine.h: only the context functions have cases, so the header
 * is not in covered below either. The switch's case enters a context on a
 * stack mapped before enter(), whose entry switches straight back, through
 * the contexts it finds in coroutine_from and coroutine_to, set before
 * enter() too: the contexts themselves are on the case's stack. */
static lc_coroutine_context *coroutine_from, *coroutine_to;

static void coroutine_entry(void) {
    for (;;) lc_coroutine_switch(coroutine_to, coroutine_from);
}

static void case_lc_coroutine_stack_map(void) {
    size_t total;
    enter();
    (void)lc_coroutine_stack_map(LC_COROUTINE_STACK_SIZE, &total);
}
static void case_lc_coroutine_stack_unmap(void) {
    size_t total = 0;
    void *base = lc_coroutine_stack_map(LC_COROUTINE_STACK_SIZE, &total).value;
    enter();
    lc_coroutine_stack_unmap(base, total);
}
static void case_lc_coroutine_context_init(void) {
    size_t total = 0;
    void *base = lc_coroutine_stack_map(LC_COROUTINE_STACK_SIZE, &total).value;
    lc_coroutine_context context;
    enter();
    lc_coroutine_context_init(&context, base, total, coroutine_entry);
}
static void case_lc_coroutine_switch(void) {
    size_t total = 0;
    void *base = lc_coroutine_stack_map(LC_COROUTINE_STACK_SIZE, &total).value;
    lc_coroutine_context from, to;
    lc_coroutine_context_init(&to, base, total, coroutine_entry);
    coroutine_from = &from;
    coroutine_to = &to;
    enter();
    lc_coroutine_switch(&from, &to);
}

/* --- The table --- */

typedef struct {
    const char *name;
    void      (*run)(void);
    const char *also;   /* a system call the case itself names, for lc_syscallN */
} index_case;

#define CASE(f) { #f, case_##f, NULL }
/* lc_syscallN by its N, so that ci/abilint.sh, which checks the arity of
 * each lc_syscallN written out, sees only the calls. */
#define CASE_SYSCALL(n, s) { "lc_syscall" #n, case_lc_syscall##n, s }

static const index_case cases[] = {
    CASE_SYSCALL(0, "getpid"), CASE_SYSCALL(1, "close"), CASE_SYSCALL(2, "munmap"), CASE_SYSCALL(3, "write"),
    CASE_SYSCALL(4, "rt_sigprocmask"), CASE_SYSCALL(5, "prctl"), CASE_SYSCALL(6, "futex"),
    CASE(lc_kernel_exit), CASE(lc_kernel_get_process_id), CASE(lc_kernel_fork), CASE(lc_kernel_clone),
    CASE(lc_kernel_execute), CASE(lc_kernel_wait_for_child), CASE(lc_kernel_create_pipe),
    CASE(lc_kernel_duplicate_fd), CASE(lc_kernel_create_session), CASE(lc_kernel_open_file),
    CASE(lc_kernel_open_file_at), CASE(lc_kernel_close_file), CASE(lc_kernel_read_bytes),
    CASE(lc_kernel_write_bytes), CASE(lc_kernel_write_all), CASE(lc_kernel_read_retry), CASE(lc_kernel_read_all),
    CASE(lc_kernel_seek_position), CASE(lc_kernel_device_control), CASE(lc_kernel_read_directory),
    CASE(lc_kernel_getsockname), CASE(lc_kernel_map_memory), CASE(lc_kernel_unmap_memory),
    CASE(lc_kernel_protect_memory), CASE(lc_kernel_set_heap_end), CASE(lc_kernel_advise_memory),
    CASE(lc_kernel_get_thread_id), CASE(lc_kernel_futex_wait), CASE(lc_kernel_futex_wake),
    CASE(lc_kernel_get_clock), CASE(lc_kernel_sleep), CASE(lc_kernel_clock_sleep), CASE(lc_kernel_reset_signal),
    CASE(lc_kernel_set_signal_mask), CASE(lc_kernel_create_signal_fd), CASE(lc_kernel_send_signal),
    CASE(lc_kernel_mount), CASE(lc_kernel_umount), CASE(lc_kernel_pivot_root), CASE(lc_kernel_chdir),
    CASE(lc_kernel_mkdirat), CASE(lc_kernel_mknodat), CASE(lc_kernel_symlinkat), CASE(lc_kernel_unlinkat),
    CASE(lc_kernel_readlinkat), CASE(lc_kernel_fchownat), CASE(lc_kernel_fchmodat), CASE(lc_kernel_faccessat2),
    CASE(lc_kernel_unshare), CASE(lc_kernel_setns), CASE(lc_kernel_sethostname), CASE(lc_kernel_prctl),
    CASE(lc_kernel_seccomp), CASE(lc_kernel_getuid), CASE(lc_kernel_setuid), CASE(lc_kernel_setgid),
    CASE(lc_kernel_setgroups), CASE(lc_kernel_io_ring_setup), CASE(lc_kernel_io_ring_enter),
    CASE(lc_kernel_setresuid), CASE(lc_kernel_setresgid),
    CASE(lc_kernel_geteuid), CASE(lc_kernel_getgid), CASE(lc_kernel_getegid),
    CASE(lc_kernel_capget), CASE(lc_kernel_capset),
    CASE(lc_kernel_create_timer_fd), CASE(lc_kernel_set_timer_fd), CASE(lc_kernel_send_thread_signal),
    CASE(lc_kernel_set_signal_stack), CASE(lc_kernel_create_event_fd),
    CASE(lc_kernel_sync_file), CASE(lc_kernel_renameat2),
    CASE(lc_kernel_pidfd_open), CASE(lc_kernel_pidfd_send_signal), CASE(lc_kernel_waitid),
    CASE(lc_kernel_fchmod), CASE(lc_kernel_fchdir), CASE(lc_kernel_chroot), CASE(lc_kernel_linkat),
    CASE(lc_kernel_utimensat), CASE(lc_kernel_umask), CASE(lc_kernel_flock), CASE(lc_kernel_fcntl),
    CASE(lc_kernel_fcntl_pointer), CASE(lc_kernel_statfs), CASE(lc_kernel_fstatfs),
    CASE(lc_kernel_memfd_create), CASE(lc_kernel_execveat),
    CASE(lc_kernel_fsetxattr), CASE(lc_kernel_fgetxattr), CASE(lc_kernel_flistxattr),
    CASE(lc_kernel_fremovexattr),
    CASE(lc_kernel_ppoll),
    CASE(lc_kernel_wait_for_signal),
    CASE(lc_kernel_openat2),
    CASE(lc_kernel_open_tree), CASE(lc_kernel_move_mount), CASE(lc_kernel_mount_setattr),
    CASE(lc_kernel_close_range),
    CASE(lc_kernel_get_random),
    CASE(lc_kernel_sched_getaffinity), CASE(lc_kernel_sched_setaffinity), CASE(lc_kernel_getcpu),
    CASE(lc_kernel_bpf),

    CASE(lc_writer_create), CASE(lc_writer_destroy), CASE(lc_writer_flush), CASE(lc_writer_put_byte),
    CASE(lc_writer_put_char), CASE(lc_writer_put_hex), CASE(lc_writer_put_line), CASE(lc_writer_put_newline),
    CASE(lc_writer_put_signed), CASE(lc_writer_put_string), CASE(lc_writer_put_unsigned),
    CASE(lc_reader_create), CASE(lc_reader_destroy), CASE(lc_reader_is_end), CASE(lc_reader_read_byte),
    CASE(lc_reader_read_bytes), CASE(lc_reader_read_line), CASE(lc_file_read_all), CASE(lc_file_write_all),
    CASE(lc_file_get_size), CASE(lc_directory_open), CASE(lc_directory_next), CASE(lc_directory_close),
    CASE(lc_file_stat), CASE(lc_file_stat_at), CASE(lc_file_stat_fd),
    CASE(lc_file_write_all_flags), CASE(lc_file_sync_parent),
    CASE(lc_file_exists), CASE(lc_file_is_directory), CASE(lc_directory_is_empty),
    CASE(lc_directory_create_all), CASE(lc_file_remove_durable),
    CASE(lc_openat_in), CASE(lc_file_write_all_at), CASE(lc_directory_walk), CASE(lc_directory_walk_path),
    CASE(lc_file_map), CASE(lc_file_unmap),

    CASE(lc_host_to_network_16), CASE(lc_host_to_network_32), CASE(lc_network_to_host_16),
    CASE(lc_network_to_host_32), CASE(lc_socket_address_create), CASE(lc_socket_address_any),
    CASE(lc_socket_address6_create), CASE(lc_socket_address6_loopback), CASE(lc_socket_address6_any),
    CASE(lc_socket_create), CASE(lc_socket_close), CASE(lc_socket_set_reuse_address), CASE(lc_socket_bind),
    CASE(lc_socket_listen), CASE(lc_socket_accept), CASE(lc_socket_connect), CASE(lc_socket_send),
    CASE(lc_socket_receive), CASE(lc_socket_send_to), CASE(lc_socket_receive_from), CASE(lc_socket_shutdown),
    CASE(lc_socket_listen_on), CASE(lc_socket_connect_to), CASE(lc_socket_tcp6), CASE(lc_socket_udp6),
    CASE(lc_socket_bind6), CASE(lc_socket_listen6), CASE(lc_socket_accept6), CASE(lc_socket_connect6),
    CASE(lc_socket_open), CASE(lc_socket_accept_flags), CASE(lc_socket_get_option),
    CASE(lc_socket_set_option), CASE(lc_socket_send_to_sockaddr), CASE(lc_socket_receive_from_sockaddr),

    CASE(lc_time_now), CASE(lc_time_now_unix), CASE(lc_time_now_monotonic), CASE(lc_time_from_unix),
    CASE(lc_time_to_unix), CASE(lc_time_start_timer), CASE(lc_time_elapsed_nanoseconds),
    CASE(lc_time_elapsed_microseconds), CASE(lc_time_elapsed_milliseconds), CASE(lc_time_format),
    CASE(lc_time_format_date), CASE(lc_time_format_time), CASE(lc_time_format_iso8601),
    CASE(lc_time_sleep_milliseconds), CASE(lc_time_sleep_microseconds), CASE(lc_time_now_ns),
    CASE(lc_time_sleep_until),
    CASE(lc_time_monotonic_ms), CASE(lc_time_boottime_ms),
    CASE(lc_timer_fd_create), CASE(lc_timer_fd_set), CASE(lc_timer_fd_read),

    CASE(lc_signal_handle), CASE(lc_signal_block), CASE(lc_signal_unblock), CASE(lc_on_crash),
    CASE(lc_on_shutdown), CASE(lc_signal_ignore), CASE(lc_signal_reset),
    CASE(lc_signal_action), CASE(lc_signal_set_empty), CASE(lc_signal_set_full),
    CASE(lc_signal_set_add), CASE(lc_signal_set_remove), CASE(lc_signal_set_has),
    CASE(lc_signal_fd_create), CASE(lc_signal_fd_read),

    CASE(lc_print_char), CASE(lc_print_string), CASE(lc_print_line), CASE(lc_print_newline),
    CASE(lc_print_signed), CASE(lc_print_unsigned), CASE(lc_print_hex), CASE(lc_print_byte_hex),
    CASE(lc_print_double),

    CASE(lc_log_set_level), CASE(lc_log_set_output), CASE(lc_log_set_format), CASE(lc_log),
    CASE(lc_log_string), CASE(lc_log_begin), CASE(lc_log_commit), CASE(lc_log_is_enabled),
    CASE(lc_log_reopen),

    CASE(lc_probe_kernel),

    CASE(lc_event_fd_create), CASE(lc_event_fd_write), CASE(lc_event_fd_read),
    CASE(lc_poll), CASE(lc_wait_fd),
    CASE(lc_pidfd_open), CASE(lc_pidfd_send_signal), CASE(lc_process_wait), CASE(lc_process_wait_pid),
    CASE(lc_wait_status_exit_code),
    CASE(lc_proc_path), CASE(lc_process_start_time),
    CASE(lc_close_range), CASE(lc_close_all_except), CASE(lc_process_spawn),

    CASE(lc_userns_set_maps),
    CASE(lc_netlink_begin), CASE(lc_netlink_add_data), CASE(lc_netlink_add_attr), CASE(lc_netlink_add_attr_u8),
    CASE(lc_netlink_add_attr_u16), CASE(lc_netlink_add_attr_u32), CASE(lc_netlink_add_attr_string),
    CASE(lc_netlink_nest_begin), CASE(lc_netlink_nest_end), CASE(lc_netlink_finish), CASE(lc_netlink_messages),
    CASE(lc_netlink_next_message), CASE(lc_netlink_read_header), CASE(lc_netlink_next_attr),
    CASE(lc_netlink_find_attr), CASE(lc_netlink_nested), CASE(lc_netlink_attr_u8), CASE(lc_netlink_attr_u16),
    CASE(lc_netlink_attr_u32), CASE(lc_netlink_attr_string), CASE(lc_netlink_request),

    CASE(lc_path_join), CASE(lc_path_normalize), CASE(lc_path_parent), CASE(lc_path_is_under),
    CASE(lc_random_bytes), CASE(lc_random_hex),
    CASE(lc_sort),
    CASE(lc_sha256_start), CASE(lc_sha256_add), CASE(lc_sha256_finish), CASE(lc_sha256),
    CASE(lc_sha256_hex), CASE(lc_sha256_hex_valid), CASE(lc_crc32_add),
    CASE(lc_inflate_start), CASE(lc_inflate_step),

    CASE(lc_on_crash_info), CASE(lc_panic_at),

    CASE(lc_runtime_page_size), CASE(lc_runtime_init), CASE(lc_runtime_argc), CASE(lc_runtime_argv),
    CASE(lc_runtime_envp), CASE(lc_auxv_get), CASE(lc_env_get), CASE(lc_allocate_pages),
    CASE(lc_free_pages), CASE(lc_arena_create), CASE(lc_arena_destroy), CASE(lc_arena_allocate),
    CASE(lc_arena_allocate_aligned), CASE(lc_arena_reset), CASE(lc_arena_get_used),
    CASE(lc_arena_get_remaining), CASE(lc_arena_get_stats),

    CASE(lc_string_length), CASE(lc_string_equal), CASE(lc_string_compare), CASE(lc_string_starts_with),
    CASE(lc_string_ends_with), CASE(lc_string_find_byte), CASE(lc_string_find_substring),
    CASE(lc_string_contains), CASE(lc_string_has_control),
    CASE(lc_string_copy),
    CASE(lc_bytes_copy), CASE(lc_bytes_move), CASE(lc_bytes_fill), CASE(lc_bytes_compare),
    CASE(lc_parse_int64), CASE(lc_parse_uint64), CASE(lc_parse_duration_ms),
    CASE(lc_parse_f64), CASE(lc_parse_f32),
    CASE(lc_cpu_features), CASE(lc_cpu_x86_64_level), CASE(lc_cpu_features_disable),
    CASE(lc_cpu_count_available),

    CASE(lc_async_ring_fd),

    CASE(lc_heap_collect), CASE(lc_heap_trim),

    CASE(lc_coroutine_stack_map), CASE(lc_coroutine_stack_unmap),
    CASE(lc_coroutine_context_init), CASE(lc_coroutine_switch),
};

#define CASE_COUNT (sizeof cases / sizeof cases[0])

/* The headers whose every function has a case. */
static const char *const covered[] = {
    "lightc/syscall.h", "lightc/io.h", "lightc/socket.h", "lightc/time.h",
    "lightc/signal.h", "lightc/print.h", "lightc/log.h",
    "lightc/probe.h",
    "lightc/event.h",
    "lightc/memory.h",
    "lightc/process.h",
    "lightc/userns.h",
    "lightc/netlink.h",
    "lightc/path.h",
    "lightc/random.h",
    "lightc/string.h",
    "lightc/parse.h",
    "lightc/assert.h",
    "lightc/cpu.h",
    "lightc/sort.h",
    "lightc/digest.h",
    "lightc/deflate.h",
};

/* --- Running a case --- */

static void print_name(const index_case *c) {
    _test_print_text("  ");
    _test_print_text(c->name);
    _test_print_text(": ");
}

/* Runs one case in a child, and prints what went wrong; true if nothing did. */
static bool run_case(const index_case *c) {
    const char *row;
    size_t row_length;
    if (!index_row(c->name, &row, &row_length)) {
        print_name(c);
        _test_print_text("not in api/index.md\n");
        return false;
    }
    clone_safe = row_clone_safe(row, row_length);

    int32_t allowed[MAX_ALLOWED];
    size_t count = 0;
    allowed[count++] = SYS_exit_group;
    if (c->also) allowed[count++] = syscall_number(c->also, lc_string_length(c->also));
    size_t at = 0, n = lc_string_length(c->name);
    const char *line;
    size_t ln;
    while (next_line(&tsv, &at, &line, &ln)) {
        const char *f, *s, *a;
        size_t fn, sn, an;
        if (!field(line, ln, '\t', 0, &f, &fn) || fn != n || lc_bytes_compare(f, c->name, n) != 0) continue;
        if (!field(line, ln, '\t', 1, &s, &sn) || !field(line, ln, '\t', 2, &a, &an)) continue;
        if (!has_word(a, an, THIS_ARCH)) continue;
        int32_t nr = syscall_number(s, sn);
        if (nr < 0 || count == MAX_ALLOWED) {
            print_name(c);
            _test_print_text("api/syscalls.tsv lists a system call syscalls.def does not number: ");
            lc_print_string(TEST_FD, s, sn);
            _test_print_text("\n");
            return false;
        }
        allowed[count++] = nr;
    }
    build_filter(allowed, count);

    report->entered = 0;
    report->syscall = -1;
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        int64_t watchdog[4] = { 0, 0, 10, 0 };   /* struct itimerval: 10 s, once */
        (void)lc_syscall3(SYS_setitimer, ITIMER_REAL, (int64_t)watchdog, 0);
        c->run();
        lc_kernel_exit(0);
    }
    if (pid < 0) {
        print_name(c);
        _test_print_text("fork failed\n");
        return false;
    }
    int32_t status = 0;
    (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
    int32_t signal = status & 0x7f, code = (status >> 8) & 0xff;
    if (!report->entered) {
        print_name(c);
        _test_print_text("the case never called enter()\n");
        return false;
    }
    if (signal == 0 && code == 0) return true;
    print_name(c);
    if (signal == 0 && code == 99) {
        _test_print_text("made ");
        print_syscall(report->syscall);
        _test_print_text(", which api/syscalls.tsv does not list for it on " THIS_ARCH "\n");
    } else if (signal == 0 && code == 98) {
        _test_print_text("the seccomp filter could not be installed\n");
    } else if (signal == LC_SIGSEGV && clone_safe) {
        _test_print_text("died of SIGSEGV with the program's data read-only and no thread pointer,"
                         " though api/index.md calls it clone-safe\n");
    } else if (signal == LC_SIGALRM) {
        _test_print_text("still running after 10 s\n");
    } else if (signal != 0) {
        _test_print_text("died of signal ");
        lc_print_signed(TEST_FD, signal);
        _test_print_text("\n");
    } else {
        _test_print_text("exited with status ");
        lc_print_signed(TEST_FD, code);
        _test_print_text("\n");
    }
    return false;
}

/* Does a seccomp filter work here? A child installs one that allows every
 * call of this arch, as the filters of the cases check the arch too: an
 * emulator that handed the filter to its host process instead of refusing
 * it would see the child killed, and the suite skips. */
static bool seccomp_works(void) {
    static int answer = -1;
    if (answer >= 0) return answer;
    static bpf_insn allow_all[4] = {
        { BPF_LD_W_ABS, 0, 0, 4 },
        { BPF_JEQ_K, 1, 0, AUDIT_ARCH_THIS },
        { BPF_RET_K, 0, 0, SECCOMP_RET_KILL_PROCESS },
        { BPF_RET_K, 0, 0, SECCOMP_RET_ALLOW },
    };
    static bpf_program all = { 4, allow_all };
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        (void)lc_kernel_prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
        lc_kernel_exit(lc_kernel_seccomp(SECCOMP_SET_MODE_FILTER, 0, &all) == 0 ? 0 : 1);
    }
    int32_t status = 1;
    if (pid > 0) (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
    answer = status == 0;
    return answer;
}

static bool setup(void) {
    if (!load_all()) return false;
    if (!report) {
        report = lc_kernel_map_memory(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
        tls_guard = thread_pointer_guard();
        if (report == MAP_FAILED || tls_guard == NULL) {
            _test_print_text("  cannot map the report and guard pages\n");
            report = NULL;
            return false;
        }
        if (!find_data_segment()) {
            _test_print_text("  cannot find the program's writable segment in /proc/self/exe\n");
            report = NULL;
            return false;
        }
    }
    return true;
}

/* Runs the case of every function of `header`. */
static void check_header(const char *header) {
    TEST_REQUIRE(setup());
    if (!seccomp_works()) TEST_SKIP("seccomp filters do not work here: qemu-user does not implement them");
    size_t ran = 0, failed = 0, hn = lc_string_length(header);
    for (size_t i = 0; i < CASE_COUNT; i++) {
        const char *row, *h;
        size_t rn, n;
        if (!index_row(cases[i].name, &row, &rn) || !row_header(row, rn, &h, &n)) continue;
        if (n != hn || lc_bytes_compare(h, header, hn) != 0) continue;
        ran++;
        if (!run_case(&cases[i])) failed++;
    }
    _test_print_text("  ");
    lc_print_unsigned(TEST_FD, ran);
    _test_print_text(" functions run under what the index says of them\n");
    TEST_ASSERT(ran > 0);
    TEST_ASSERT_EQ(failed, (size_t)0);
}

static void test_syscall_h(void)  { check_header("lightc/syscall.h"); }
static void test_io_h(void)       { check_header("lightc/io.h"); }
static void test_socket_h(void)   { check_header("lightc/socket.h"); }
static void test_time_h(void)     { check_header("lightc/time.h"); }
static void test_signal_h(void)   { check_header("lightc/signal.h"); }
static void test_print_h(void)    { check_header("lightc/print.h"); }
static void test_log_h(void)      { check_header("lightc/log.h"); }
static void test_probe_h(void)    { check_header("lightc/probe.h"); }
static void test_event_h(void)    { check_header("lightc/event.h"); }
static void test_memory_h(void)   { check_header("lightc/memory.h"); }
static void test_process_h(void)  { check_header("lightc/process.h"); }
static void test_userns_h(void)   { check_header("lightc/userns.h"); }
static void test_netlink_h(void)  { check_header("lightc/netlink.h"); }
static void test_path_h(void)     { check_header("lightc/path.h"); }
static void test_random_h(void)   { check_header("lightc/random.h"); }
static void test_string_h(void)   { check_header("lightc/string.h"); }
static void test_parse_h(void)    { check_header("lightc/parse.h"); }
static void test_assert_h(void)   { check_header("lightc/assert.h"); }
static void test_cpu_h(void)      { check_header("lightc/cpu.h"); }
static void test_sort_h(void)     { check_header("lightc/sort.h"); }
static void test_digest_h(void)   { check_header("lightc/digest.h"); }
static void test_deflate_h(void)  { check_header("lightc/deflate.h"); }
/* async.h, which is not in covered, has one case: lc_async_ring_fd's. */
static void test_async_h(void)    { check_header("lightc/async.h"); }
/* heap.h, which is not in covered either, has two: lc_heap_collect's and
 * lc_heap_trim's. */
static void test_heap_h(void)     { check_header("lightc/heap.h"); }
/* coroutine.h, which is not in covered either, has four: the context
 * functions'. */
static void test_coroutine_h(void) { check_header("lightc/coroutine.h"); }

static void test_every_function_has_a_case(void) {
    TEST_REQUIRE(load_all());
    size_t missing = 0, unknown = 0, at = 0;
    const char *line;
    size_t ln;
    while (next_line(&index_md, &at, &line, &ln)) {
        const char *h;
        size_t hn;
        if (ln < 4 || lc_bytes_compare(line, "| `", 3) != 0 || !row_header(line, ln, &h, &hn)) continue;
        bool is_covered = false;
        for (size_t i = 0; i < sizeof covered / sizeof covered[0]; i++)
            if (same(h, hn, covered[i])) is_covered = true;
        if (!is_covered) continue;
        size_t nn = 0;
        while (3 + nn < ln && line[3 + nn] != '`') nn++;
        bool found = false;
        for (size_t i = 0; i < CASE_COUNT; i++)
            if (same(line + 3, nn, cases[i].name)) found = true;
        if (!found) {
            _test_print_text("  no case for ");
            lc_print_string(TEST_FD, line + 3, nn);
            _test_print_text(", of ");
            lc_print_string(TEST_FD, h, hn);
            _test_print_text("\n");
            missing++;
        }
    }
    for (size_t i = 0; i < CASE_COUNT; i++) {
        const char *row;
        size_t rn;
        if (!index_row(cases[i].name, &row, &rn)) {
            _test_print_text("  a case for ");
            _test_print_text(cases[i].name);
            _test_print_text(", which api/index.md does not list\n");
            unknown++;
        }
    }
    TEST_ASSERT_EQ(missing, (size_t)0);
    TEST_ASSERT_EQ(unknown, (size_t)0);
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    find_root(argv[0]);
    TEST_RUN(test_every_function_has_a_case);
    TEST_RUN(test_syscall_h);
    TEST_RUN(test_io_h);
    TEST_RUN(test_socket_h);
    TEST_RUN(test_time_h);
    TEST_RUN(test_signal_h);
    TEST_RUN(test_print_h);
    TEST_RUN(test_log_h);
    TEST_RUN(test_probe_h);
    TEST_RUN(test_event_h);
    TEST_RUN(test_memory_h);
    TEST_RUN(test_process_h);
    TEST_RUN(test_userns_h);
    TEST_RUN(test_netlink_h);
    TEST_RUN(test_path_h);
    TEST_RUN(test_random_h);
    TEST_RUN(test_string_h);
    TEST_RUN(test_parse_h);
    TEST_RUN(test_assert_h);
    TEST_RUN(test_cpu_h);
    TEST_RUN(test_sort_h);
    TEST_RUN(test_digest_h);
    TEST_RUN(test_deflate_h);
    TEST_RUN(test_async_h);
    TEST_RUN(test_heap_h);
    TEST_RUN(test_coroutine_h);
    return test_main();
}
