/*
 * heap_policy.h — the heap policy guards: the review's repros of the heap
 * defects of Phase 3, each made into a measurement of its symptom.
 *
 * tests/test_heap_policy.c runs every guard; the regress program of each
 * id, tests/regress/<id>.c, runs that id's guards. A guard measures as its
 * repro does, in a unit that does not depend on the machine's speed or
 * caches: minor faults from /proc/self/stat, VmRSS from /proc/self/status,
 * the pages that the heap's list walks visit from the counter of the debug
 * heap (lc_heap_debug_pages_visited, in src/heap.c), which mapping a block
 * came from, and the heap's statistics. It prints each value on a line:
 *
 *   guard ID CASE: VALUE UNIT; bound OP LIMIT (ITEM): within|outside, report only|gating
 *
 * so that `grep '^guard HEAP-fifo-walk'` finds an id's values in the
 * output of ninja test. ITEM is the roadmap item that fixes the id, whose
 * change must bring VALUE within the bound. Lines that start with two
 * spaces, above it, say how the value was measured; times are among them,
 * where the roadmap bounds a time too, but no guard gates on a time.
 *
 * The gates. Each id has one, POLICY_GATE_* below. At 0, while the defect
 * is open, its guards report what they measure and pass. At 1, a guard
 * fails when a value is outside its bound. The item that fixes an id sets
 * its gate's default here to 1, so test_heap_policy gates the id from then
 * on, and marks the id gating in tests/regress/manifest. A regress program
 * sets its id's gate to 1 before it includes this file, so it fails while
 * the defect is there, as ninja regress-pending shows.
 *
 * What a guard cannot measure, its line says instead of a value. Under
 * qemu-user, /proc/self/stat is the emulator's own, with every fault count
 * 0, and VmRSS counts the emulator's memory too, so the fault and VmRSS
 * guards say so and leave out their work: a guard that reports passes
 * then, and a gating test that measured nothing skips, as
 * ci/qemu-skips.txt is to count. The size of the program's mappings,
 * which qemu-user's /proc/self/maps gives as the program's, is measured
 * there too: HEAP-large-shrink's guard gates on it as well, and runs. The page-visit counter is only in a
 * library built with LC_HEAP_DEBUG, which is on without NDEBUG: in release
 * and tiny the guards of HEAP-fifo-walk print times only, and pass, gating
 * or not, as the native arm64 release job fails on any test that skips;
 * the debug, ubsan and faultinject builds gate them, and a gating guard
 * fails there if the counter is missing. The heap's statistics
 * are only kept with LC_STATS, also on without NDEBUG: without them both of
 * HEAP-stats-peak's values read 0, and its bound holds as it is.
 *
 * What the values depend on. Fault counts assume 4 KiB pages, which x86_64
 * and the arm64 runners have: a kernel of 16 or 64 KiB pages faults less
 * often per 64 KiB slab page, and transparent huge pages, when a kernel
 * sets them to always rather than madvise, fault a segment in 2 MiB at a
 * time until a MADV_DONTNEED splits it. Page visits are the same on every
 * machine and arch: they count the heap's 64 KiB slab pages, and the
 * workloads are fixed, RANDOM's sequence too. VmRSS moves by what else the
 * process touches, a few pages, against bounds of megabytes.
 */

#ifndef LIGHTC_TEST_HEAP_POLICY_H
#define LIGHTC_TEST_HEAP_POLICY_H

#include "test.h"
#include <lightc/heap.h>
#include <lightc/memory.h>
#include <lightc/string.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <lightc/time.h>
#include <stdatomic.h>

/* --- The gates --- */

#ifndef POLICY_GATE_RECLAIM_THRASH
#define POLICY_GATE_RECLAIM_THRASH  1   /* HEAP-reclaim-thrash: 3.4 */
#endif
#ifndef POLICY_GATE_FIFO_WALK
#define POLICY_GATE_FIFO_WALK       1   /* HEAP-fifo-walk: 3.5 */
#endif
#ifndef POLICY_GATE_LARGE_BESTFIT
#define POLICY_GATE_LARGE_BESTFIT   1   /* HEAP-large-bestfit: 3.6 */
#endif
#ifndef POLICY_GATE_LARGE_RETENTION
#define POLICY_GATE_LARGE_RETENTION 1   /* HEAP-large-retention: 3.6 */
#endif
#ifndef POLICY_GATE_LARGE_SHRINK
#define POLICY_GATE_LARGE_SHRINK    1   /* HEAP-large-shrink: 3.7 */
#endif
#ifndef POLICY_GATE_STATS_PEAK
#define POLICY_GATE_STATS_PEAK      1   /* HEAP-stats-peak: 3.7 */
#endif

/* --- Printing a guard's line --- */

/* Prints num / den, rounded to `decimals` places (at most 4). */
[[maybe_unused]] static void policy_print_ratio(int64_t num, int64_t den, int decimals) {
    int64_t scale = 1;
    for (int i = 0; i < decimals; i++) scale *= 10;
    if (den <= 0) den = 1;
    int64_t q = (num * scale * 2 + den) / (den * 2);
    lc_print_signed(TEST_FD, q / scale);
    if (decimals == 0) return;
    lc_print_char(TEST_FD, '.');
    for (int64_t digit = scale / 10; digit > 0; digit /= 10)
        lc_print_char(TEST_FD, (char)('0' + q / digit % 10));
}

[[maybe_unused]] static void policy_begin(const char *id, const char *name) {
    _test_print_text("guard ");
    _test_print_text(id);
    _test_print_text(" ");
    _test_print_text(name);
    _test_print_text(": ");
}

/* Ends a guard's line with its bound and verdict. */
[[maybe_unused]] static void policy_end(const char *bound, const char *item, bool within, bool gate) {
    _test_print_text("; bound ");
    _test_print_text(bound);
    _test_print_text(" (");
    _test_print_text(item);
    _test_print_text("): ");
    _test_print_text(within ? "within" : "outside");
    _test_print_text(gate ? ", gating\n" : ", report only\n");
}

/* Ends a guard's line, and fails the test when the guard gates and `within`
 * does not hold. */
#define POLICY_VERDICT(gate, within, bound, item)                   \
    do {                                                            \
        bool _policy_within = (within);                             \
        policy_end((bound), (item), _policy_within, (gate));        \
        if (gate) TEST_ASSERT(within);                              \
    } while (0)

/* A guard's line for a value it could not measure. */
[[maybe_unused]] static void policy_not_measured(const char *id, const char *name, const char *why) {
    policy_begin(id, name);
    _test_print_text("not measured: ");
    _test_print_text(why);
    lc_print_newline(TEST_FD);
}

/* What a gating test that measured nothing does: skip. */
#define POLICY_NOTHING_MEASURED(gate, why)                          \
    do {                                                            \
        if (gate) TEST_SKIP(why);                                   \
        return;                                                     \
    } while (0)

#define POLICY_NO_FAULTS "the minor fault count of /proc/self/stat is not this program's, as under qemu-user"
#define POLICY_NO_RSS    "VmRSS is not this program's alone: VmSize is more than 64 MiB above the mappings of /proc/self/maps, as under qemu-user"
#define POLICY_NO_VISITS "the library has no page-visit counter, which only a build with LC_HEAP_DEBUG has"

/* --- What /proc says of the process --- */

/* Large enough for /proc/self/maps of these programs, and only touched as
 * far as a read fills it. */
[[maybe_unused]] static char policy_proc_text[64 * 1024];

[[maybe_unused]] static int64_t policy_read_proc(const char *path) {
    lc_sysret fd = lc_kernel_open_file(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return -1;
    lc_sysret n = lc_kernel_read_all((int32_t)fd, policy_proc_text, sizeof(policy_proc_text) - 1);
    lc_kernel_close_file((int32_t)fd);
    if (n < 0 || (size_t)n >= sizeof(policy_proc_text) - 1) return -1;
    policy_proc_text[n] = '\0';
    return n;
}

[[maybe_unused]] static bool policy_is_digit(char c) {
    return c >= '0' && c <= '9';
}

/* The minor faults of the whole process, all its threads: field 10 of
 * /proc/self/stat, after the command name in parentheses. -1 when it
 * cannot be read. */
[[maybe_unused]] static int64_t policy_minor_faults(void) {
    int64_t n = policy_read_proc("/proc/self/stat");
    if (n < 0) return -1;
    const char *end = policy_proc_text + n;
    const char *c = end;
    while (c > policy_proc_text && *c != ')') c--;   /* the name may hold ')' */
    if (*c != ')') return -1;
    for (int field = 2; field < 10; field++) {
        c++;
        while (c < end && *c != ' ') c++;
        if (c >= end) return -1;
    }
    c++;
    if (!policy_is_digit(*c)) return -1;
    int64_t value = 0;
    for (; policy_is_digit(*c); c++) value = value * 10 + (*c - '0');
    return value;
}

/* The number after `name` in policy_proc_text, as "VmRSS:\t  1234 kB". */
[[maybe_unused]] static int64_t policy_status_field(const char *name) {
    size_t name_length = lc_string_length(name);
    for (const char *line = policy_proc_text; *line != '\0'; ) {
        if (lc_bytes_compare(line, name, name_length) == 0 && line[name_length] == ':') {
            const char *c = line + name_length + 1;
            while (*c == ' ' || *c == '\t') c++;
            if (!policy_is_digit(*c)) return -1;
            int64_t value = 0;
            for (; policy_is_digit(*c); c++) value = value * 10 + (*c - '0');
            return value;
        }
        while (*line != '\0' && *line != '\n') line++;
        if (*line == '\n') line++;
    }
    return -1;
}

[[maybe_unused]] static uint64_t policy_hex(const char **text) {
    uint64_t value = 0;
    for (const char *c = *text; ; c++) {
        int digit = *c >= '0' && *c <= '9' ? *c - '0'
                  : *c >= 'a' && *c <= 'f' ? *c - 'a' + 10 : -1;
        if (digit < 0) {
            *text = c;
            return value;
        }
        value = value * 16 + (uint64_t)digit;
    }
}

typedef struct {
    int64_t rss_kb;    /* VmRSS */
    int64_t size_kb;   /* VmSize */
    int64_t maps_kb;   /* the size of the mappings of /proc/self/maps */
} policy_footprint;

/* Fills *f, or returns false when /proc cannot be read. */
[[maybe_unused]] static bool policy_measure(policy_footprint *f) {
    if (policy_read_proc("/proc/self/status") < 0) return false;
    f->rss_kb = policy_status_field("VmRSS");
    f->size_kb = policy_status_field("VmSize");
    if (f->rss_kb < 0 || f->size_kb < 0) return false;
    if (policy_read_proc("/proc/self/maps") < 0) return false;
    uint64_t bytes = 0;
    for (const char *line = policy_proc_text; *line != '\0'; ) {
        const char *c = line;
        uint64_t start = policy_hex(&c);
        if (*c == '-') {
            c++;
            uint64_t end = policy_hex(&c);
            if (end > start) bytes += end - start;
        }
        while (*line != '\0' && *line != '\n') line++;
        if (*line == '\n') line++;
    }
    f->maps_kb = (int64_t)(bytes / 1024);
    return true;
}

/* Whether VmRSS counts the program's memory only: not under an emulator,
 * whose own mappings VmSize counts and /proc/self/maps does not list, as
 * tests/regress/HEAP-thread-exit-leak.c tells. */
[[maybe_unused]] static bool policy_rss_is_the_programs(const policy_footprint *f) {
    return f->size_kb <= f->maps_kb + 64 * 1024;
}

/* Whether the fault count is the program's: it must grow by a fault for
 * each page of a fresh mapping that the program touches. */
[[maybe_unused]] static bool policy_faults_are_the_programs(void) {
    size_t page = lc_runtime_page_size();
    size_t length = 16 * page;
    uint8_t *m = lc_kernel_map_memory(NULL, length, PROT_READ | PROT_WRITE,
                                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (m == MAP_FAILED) return false;
    int64_t before = policy_minor_faults();
    for (size_t at = 0; at < length; at += page) m[at] = 1;
    int64_t after = policy_minor_faults();
    lc_kernel_unmap_memory(m, length);
    return before >= 0 && after - before >= 16;
}

/* How many CPUs the process may run on: the bits of Cpus_allowed, which
 * taskset sets, or 4 when it cannot be read. */
[[maybe_unused]] static int policy_cpus_allowed(void) {
    if (policy_read_proc("/proc/self/status") < 0) return 4;
    const char *line = policy_proc_text;
    while (*line != '\0' && lc_bytes_compare(line, "Cpus_allowed:", 13) != 0) {
        while (*line != '\0' && *line != '\n') line++;
        if (*line == '\n') line++;
    }
    if (*line == '\0') return 4;
    int cpus = 0;
    for (const char *c = line + 13; *c != '\n' && *c != '\0'; c++) {
        int digit = *c >= '0' && *c <= '9' ? *c - '0'
                  : *c >= 'a' && *c <= 'f' ? *c - 'a' + 10 : 0;
        for (; digit != 0; digit &= digit - 1) cpus++;
    }
    return cpus > 0 ? cpus : 4;
}

/* Touches a byte of each page of [p, p + length), which makes it resident,
 * as filling it would, at a fraction of the cost. */
[[maybe_unused]] static void policy_touch(uint8_t *p, size_t length, uint8_t value) {
    size_t page = lc_runtime_page_size();
    for (size_t at = 0; at < length; at += page) p[at] = value;
    if (length > 0) p[length - 1] = value;
}

/* --- The page-visit counter of the debug heap --- */

/* Defined by src/heap.c in a library built with LC_HEAP_DEBUG; weak here,
 * so that without it the address is NULL instead of a link error. */
[[gnu::weak]] extern _Atomic(uint64_t) lc_heap_debug_pages_visited;

[[maybe_unused]] static bool policy_visits_counted(void) {
    return &lc_heap_debug_pages_visited != NULL;
}

[[maybe_unused]] static uint64_t policy_visits(void) {
    return policy_visits_counted()
        ? atomic_load_explicit(&lc_heap_debug_pages_visited, memory_order_relaxed) : 0;
}

/* Whether the library is to have the counter: src/heap.c's LC_HEAP_DEBUG,
 * which follows NDEBUG unless CFLAGS set it, and the tests are built with
 * the library's CFLAGS. */
#if defined(LC_HEAP_DEBUG)
#define POLICY_HEAP_DEBUG LC_HEAP_DEBUG
#elif defined(NDEBUG)
#define POLICY_HEAP_DEBUG 0
#else
#define POLICY_HEAP_DEBUG 1
#endif

/* A guard's line for pages that were not counted. A gating guard fails
 * when the library was to count them: the counter is then missing, as in
 * a library from before it. */
#define POLICY_NO_VISITS_LINE(gate, id, name)                       \
    do {                                                            \
        policy_not_measured((id), (name), POLICY_NO_VISITS);        \
        if ((gate) && POLICY_HEAP_DEBUG)                            \
            TEST_ASSERT(policy_visits_counted());                   \
    } while (0)

/* ====================================================================
 * HEAP-reclaim-thrash (3.4): with any page beside the one a loop works on,
 * every alloc/free pair of its size class costs a MADV_DONTNEED of the
 * page the free empties, and a fault when the next allocation takes it
 * again. Each guard counts the minor faults of its loop, over the pairs.
 *
 * Bound: under 0.01 minor faults per pair (3.4's Done when, for v5 and the
 * two-page batch loop; the e2 and e13 cases hold to it too). 3.2's
 * head-page hunk alone brings e2 to at most 10 faults over 200,000 pairs,
 * but not the batch loop, whose emptied page is not the head.
 * ==================================================================== */

#define THRASH_ID          "HEAP-reclaim-thrash"
#define THRASH_SIZE        48     /* 48 + 16 = 64-byte blocks, 1024 a page */
#define THRASH_PAGE_BLOCKS 1024
#define THRASH_WARMUP      16     /* pairs before the count: page tables, stack */
#define THRASH_BOUND       "< 0.0100 minor faults per pair"

/* Within 0.01 a pair: faults * 100 < pairs. */
#define THRASH_WITHIN(faults, pairs) ((faults) * 100 < (pairs))

[[maybe_unused]] static void *thrash_hold[4 * THRASH_PAGE_BLOCKS];

[[maybe_unused]] static bool thrash_hold_blocks(int count) {
    for (int i = 0; i < count; i++) {
        lc_result_ptr r = lc_heap_allocate(THRASH_SIZE);
        if (lc_ptr_is_err(r)) return false;
        thrash_hold[i] = r.value;
    }
    return true;
}

[[maybe_unused]] static void thrash_free_blocks(int count) {
    for (int i = 0; i < count; i++) lc_heap_free(thrash_hold[i]);
}

/* `count` alloc/free pairs, each block written to, as e2_thrash does. */
[[maybe_unused]] static bool thrash_pairs(int count) {
    for (int i = 0; i < count; i++) {
        lc_result_ptr r = lc_heap_allocate(THRASH_SIZE);
        if (lc_ptr_is_err(r)) return false;
        *(volatile char *)r.value = 1;
        lc_heap_free(r.value);
    }
    return true;
}

/* "  [number ]what: F minor faults in P pairs, N ns a pair"; no number
 * when it is below 0. */
[[maybe_unused]] static void thrash_detail(int64_t number, const char *what, int64_t faults, int64_t pairs, int64_t ns) {
    _test_print_text("  ");
    if (number >= 0) {
        lc_print_signed(TEST_FD, number);
        _test_print_text(" ");
    }
    _test_print_text(what);
    _test_print_text(": ");
    lc_print_signed(TEST_FD, faults);
    _test_print_text(" minor faults in ");
    lc_print_signed(TEST_FD, pairs);
    _test_print_text(" pairs, ");
    lc_print_signed(TEST_FD, ns);
    _test_print_text(" ns a pair\n");
}

[[maybe_unused]] static void thrash_line(const char *name, int64_t faults, int64_t pairs) {
    policy_begin(THRASH_ID, name);
    policy_print_ratio(faults, pairs, 4);
    _test_print_text(" minor faults per alloc/free pair");
    POLICY_VERDICT(POLICY_GATE_RECLAIM_THRASH, THRASH_WITHIN(faults, pairs), THRASH_BOUND, "3.4");
}

/* e2_thrash: one full page of the class held, then pairs. */
#define E2_PAIRS 20000

[[maybe_unused]] static void test_reclaim_thrash_one_full_page(void) {
    if (!policy_faults_are_the_programs()) {
        policy_not_measured(THRASH_ID, "e2-one-full-page", POLICY_NO_FAULTS);
        POLICY_NOTHING_MEASURED(POLICY_GATE_RECLAIM_THRASH, POLICY_NO_FAULTS);
    }
    TEST_REQUIRE(thrash_hold_blocks(THRASH_PAGE_BLOCKS));
    TEST_REQUIRE(thrash_pairs(THRASH_WARMUP));
    int64_t f0 = policy_minor_faults();
    int64_t start = lc_time_start_timer();
    TEST_REQUIRE(thrash_pairs(E2_PAIRS));
    int64_t ns = lc_time_elapsed_nanoseconds(start);
    int64_t f1 = policy_minor_faults();
    TEST_REQUIRE(f0 >= 0 && f1 >= f0);
    thrash_free_blocks(THRASH_PAGE_BLOCKS);

    thrash_detail(-1, "48 B pairs with one full page of 48 B blocks held", f1 - f0, E2_PAIRS, ns / E2_PAIRS);
    thrash_line("e2-one-full-page", f1 - f0, E2_PAIRS);
}

/* v5_thrash_trigger: pairs with 0 to 4096 blocks of the class held. Each
 * whole number of full pages held makes every pair fault. */
#define V5_PAIRS 10000

[[maybe_unused]] static void test_reclaim_thrash_live_counts(void) {
    static const int counts[] = { 0, 1000, 1023, 1024, 1025, 1500, 2047, 2048, 2049, 3072, 4096 };
    if (!policy_faults_are_the_programs()) {
        policy_not_measured(THRASH_ID, "v5-live-counts", POLICY_NO_FAULTS);
        POLICY_NOTHING_MEASURED(POLICY_GATE_RECLAIM_THRASH, POLICY_NO_FAULTS);
    }
    int64_t worst_faults = 0;
    int worst_count = 0;
    for (size_t k = 0; k < sizeof(counts) / sizeof(counts[0]); k++) {
        int count = counts[k];
        TEST_REQUIRE(thrash_hold_blocks(count));
        TEST_REQUIRE(thrash_pairs(THRASH_WARMUP));
        int64_t f0 = policy_minor_faults();
        int64_t start = lc_time_start_timer();
        TEST_REQUIRE(thrash_pairs(V5_PAIRS));
        int64_t ns = lc_time_elapsed_nanoseconds(start);
        int64_t f1 = policy_minor_faults();
        TEST_REQUIRE(f0 >= 0 && f1 >= f0);
        thrash_free_blocks(count);

        thrash_detail(count, "blocks of 48 B held", f1 - f0, V5_PAIRS, ns / V5_PAIRS);
        if (f1 - f0 > worst_faults) {
            worst_faults = f1 - f0;
            worst_count = count;
        }
    }
    _test_print_text("  the most faults were with ");
    lc_print_signed(TEST_FD, worst_count);
    _test_print_text(" blocks held\n");
    thrash_line("v5-live-counts", worst_faults, V5_PAIRS);
}

/* The two-page batch loop: examples/bench_heap.c's batch of 256 blocks of
 * 256 bytes, which fill one 64 KiB page of the 320-byte class (204 blocks)
 * and 52 blocks of a second, the head, freed in the order they were
 * allocated. The free that empties the full page finds it is not the
 * head, and gives it back. So the next batch fills the old head, whose
 * blocks past its 52 were never touched, and spills onto the page given
 * back: 16 faults a batch, a whole 64 KiB page, 0.0625 a pair. */
#define BATCH_SIZE    256
#define BATCH_BLOCKS  256
#define BATCH_WARMUP  2
#define BATCH_ROUNDS  100

[[maybe_unused]] static void *batch_blocks[BATCH_BLOCKS];

[[maybe_unused]] static bool batch_round(void) {
    for (int i = 0; i < BATCH_BLOCKS; i++) {
        lc_result_ptr r = lc_heap_allocate(BATCH_SIZE);
        if (lc_ptr_is_err(r)) return false;
        batch_blocks[i] = r.value;
    }
    for (int i = 0; i < BATCH_BLOCKS; i++) lc_heap_free(batch_blocks[i]);
    return true;
}

[[maybe_unused]] static void test_reclaim_thrash_batch(void) {
    if (!policy_faults_are_the_programs()) {
        policy_not_measured(THRASH_ID, "batch-two-pages", POLICY_NO_FAULTS);
        POLICY_NOTHING_MEASURED(POLICY_GATE_RECLAIM_THRASH, POLICY_NO_FAULTS);
    }
    for (int round = 0; round < BATCH_WARMUP; round++) TEST_REQUIRE(batch_round());
    int64_t f0 = policy_minor_faults();
    int64_t start = lc_time_start_timer();
    for (int round = 0; round < BATCH_ROUNDS; round++) TEST_REQUIRE(batch_round());
    int64_t ns = lc_time_elapsed_nanoseconds(start);
    int64_t f1 = policy_minor_faults();
    TEST_REQUIRE(f0 >= 0 && f1 >= f0);

    int64_t pairs = (int64_t)BATCH_ROUNDS * BATCH_BLOCKS;
    thrash_detail(-1, "batches of 256 blocks of 256 B, two pages each", f1 - f0, pairs, ns / pairs);
    thrash_line("batch-two-pages", f1 - f0, pairs);
}

/* e13_mt's thrash mode: threads that each hold a full page of 48 B blocks
 * of their own, then make pairs at once. Before 3.4, each pair's
 * MADV_DONTNEED ran under heap_global_lock, so the threads also waited on
 * each other: the time per pair at N threads against 1 is printed, and 3.4
 * bounds it at 2x, but the guard is the faults. As many threads as CPUs
 * the process may run on, up to 8. */
#define E13_MAX_THREADS 8
#define E13_PAIRS       5000
#define E13_WAIT_MS     10000

typedef struct {
    void   *hold[THRASH_PAGE_BLOCKS];
    int32_t failures;
    int64_t ns;          /* per pair */
} e13_worker;

[[maybe_unused]] static e13_worker e13_workers[E13_MAX_THREADS];
[[maybe_unused]] static _Atomic(int32_t) e13_ready;   /* workers that hold their page */
[[maybe_unused]] static _Atomic(int32_t) e13_go;      /* 1: make the pairs; -1: stop */

[[maybe_unused]] static int32_t e13_work(void *arg) {
    e13_worker *w = arg;
    int held = 0;
    for (; held < THRASH_PAGE_BLOCKS; held++) {
        lc_result_ptr r = lc_heap_allocate(THRASH_SIZE);
        if (lc_ptr_is_err(r)) break;
        w->hold[held] = r.value;
    }
    if (held < THRASH_PAGE_BLOCKS) w->failures++;
    atomic_fetch_add_explicit(&e13_ready, 1, memory_order_release);

    int64_t waited = lc_time_start_timer();
    int32_t go;
    while ((go = atomic_load_explicit(&e13_go, memory_order_acquire)) == 0) {
        if (lc_time_elapsed_milliseconds(waited) > E13_WAIT_MS) {
            go = -1;
            w->failures++;
            break;
        }
        lc_time_sleep_microseconds(50);
    }
    if (go > 0) {
        int64_t start = lc_time_start_timer();
        if (!thrash_pairs(E13_PAIRS)) w->failures++;
        w->ns = lc_time_elapsed_nanoseconds(start) / E13_PAIRS;
    }
    for (int i = 0; i < held; i++) lc_heap_free(w->hold[i]);
    return 0;
}

/* Runs `threads` workers; sets *faults to the faults of their pairs and
 * *ns to the slowest one's time per pair. */
[[maybe_unused]] static bool e13_run(int threads, int64_t *faults, int64_t *ns) {
    lc_thread t[E13_MAX_THREADS];
    atomic_store(&e13_ready, 0);
    atomic_store(&e13_go, 0);
    lc_bytes_fill(e13_workers, 0, sizeof(e13_workers));
    int started = 0;
    for (; started < threads; started++)
        if (lc_is_err(lc_thread_create(&t[started], e13_work, &e13_workers[started]))) break;
    /* Wait for each started worker to hold its page, which is what it
     * sets e13_ready after. */
    int64_t waited = lc_time_start_timer();
    while (atomic_load_explicit(&e13_ready, memory_order_acquire) < started
           && lc_time_elapsed_milliseconds(waited) < E13_WAIT_MS)
        lc_time_sleep_microseconds(100);
    bool ready = started == threads && atomic_load(&e13_ready) == started;
    int64_t f0 = policy_minor_faults();
    atomic_store_explicit(&e13_go, ready ? 1 : -1, memory_order_release);
    for (int i = 0; i < started; i++) lc_thread_join(&t[i]);
    int64_t f1 = policy_minor_faults();

    *faults = f1 - f0;
    *ns = 0;
    int failures = 0;
    for (int i = 0; i < started; i++) {
        failures += e13_workers[i].failures;
        if (e13_workers[i].ns > *ns) *ns = e13_workers[i].ns;
    }
    return ready && failures == 0 && f0 >= 0 && f1 >= f0;
}

[[maybe_unused]] static void test_reclaim_thrash_threads(void) {
    if (!policy_faults_are_the_programs()) {
        policy_not_measured(THRASH_ID, "e13-threads", POLICY_NO_FAULTS);
        POLICY_NOTHING_MEASURED(POLICY_GATE_RECLAIM_THRASH, POLICY_NO_FAULTS);
    }
    int threads = policy_cpus_allowed();
    if (threads > E13_MAX_THREADS) threads = E13_MAX_THREADS;
    int64_t one_faults, one_ns, many_faults, many_ns;
    TEST_REQUIRE(e13_run(1, &one_faults, &one_ns));
    TEST_REQUIRE(e13_run(threads, &many_faults, &many_ns));

    int64_t pairs = (int64_t)threads * E13_PAIRS;
    thrash_detail(1, "thread", one_faults, E13_PAIRS, one_ns);
    thrash_detail(threads, "threads at once", many_faults, pairs, many_ns);
    _test_print_text("  time: a pair took ");
    policy_print_ratio(many_ns, one_ns > 0 ? one_ns : 1, 2);
    _test_print_text("x as long at ");
    lc_print_signed(TEST_FD, threads);
    _test_print_text(" threads as at 1, which 3.4 bounds at 2x; a time, which no guard gates\n");
    thrash_line("e13-threads", many_faults, pairs);
}

/* ====================================================================
 * HEAP-fifo-walk (3.5): full pages stay on the allocation walk, so when
 * blocks are freed oldest first, each allocation walks every full page of
 * the class to the oldest, whose block was freed: O(pages) a pair. The
 * guard counts the pages that the heap's list walks visit, over the
 * allocations, for e3_fifo's and v4_fifo_lifo's workloads: a live set of
 * n blocks, then pairs that free one (LIFO the newest, FIFO the oldest,
 * RANDOM one of a fixed xorshift sequence) and allocate one.
 *
 * Bound: at most 2 pages visited per allocation for FIFO and RANDOM at 1M
 * live (3.5's Done when). 3.5 also bounds FIFO's time per pair at 100k
 * and 1M live within 2x of 1k: the times are printed, but RANDOM's at 1M
 * is bound by cache misses whatever the walk, so the guard counts pages.
 * ==================================================================== */

#define FIFO_ID    "HEAP-fifo-walk"
#define FIFO_MAX   (1 << 20)
#define FIFO_PAIRS 6000    /* in 3 rounds; the times are the fastest round's */
#define FIFO_BOUND "<= 2.00 pages visited per allocation"
/* The limit of each of the tests below: each takes 0.6 s natively in a
 * debug build, but 3.5 s under qemu-user on a machine of 8 threads, and a
 * CI runner may be slower. */
#define FIFO_LIMIT_MS 30000

enum { FIFO_LIFO, FIFO_FIFO, FIFO_RANDOM };

[[maybe_unused]] static void *fifo_live[FIFO_MAX];
[[maybe_unused]] static uint64_t fifo_random_state;

[[maybe_unused]] static uint64_t fifo_xorshift(void) {
    fifo_random_state ^= fifo_random_state << 13;
    fifo_random_state ^= fifo_random_state >> 7;
    fifo_random_state ^= fifo_random_state << 17;
    return fifo_random_state;
}

typedef struct {
    uint64_t visits;   /* pages visited over the pairs, or 0 without the counter */
    int64_t  ns;       /* per pair, the fastest round's */
} fifo_result;

[[maybe_unused]] static const char *const fifo_names[] = { "LIFO", "FIFO", "RANDOM" };

/* Fills a live set of n blocks of `size`, makes FIFO_PAIRS pairs of
 * `pattern`, prints them, and frees the live set. */
[[maybe_unused]] static bool fifo_run(int pattern, size_t n, size_t size, fifo_result *result) {
    for (size_t i = 0; i < n; i++) {
        lc_result_ptr r = lc_heap_allocate(size);
        if (lc_ptr_is_err(r)) {
            for (size_t j = 0; j < i; j++) lc_heap_free(fifo_live[j]);
            return false;
        }
        fifo_live[i] = r.value;
    }
    fifo_random_state = 88172645463325252ull;   /* v4_fifo_lifo's seed */
    size_t head = 0;
    bool ok = true;
    uint64_t v0 = policy_visits();
    result->ns = INT64_MAX;
    for (int round = 0; round < 3; round++) {
        int64_t start = lc_time_start_timer();
        for (int k = 0; k < FIFO_PAIRS / 3; k++) {
            size_t index;
            if (pattern == FIFO_LIFO) index = n - 1;
            else if (pattern == FIFO_FIFO) { index = head; head = (head + 1) % n; }
            else index = (size_t)(fifo_xorshift() % n);
            lc_heap_free(fifo_live[index]);
            lc_result_ptr r = lc_heap_allocate(size);
            if (lc_ptr_is_err(r)) {
                fifo_live[index] = NULL;
                ok = false;
                break;
            }
            fifo_live[index] = r.value;
        }
        int64_t ns = lc_time_elapsed_nanoseconds(start) / (FIFO_PAIRS / 3);
        if (ns < result->ns) result->ns = ns;
    }
    result->visits = policy_visits() - v0;
    for (size_t i = 0; i < n; i++) lc_heap_free(fifo_live[i]);

    _test_print_text("  ");
    _test_print_text(fifo_names[pattern]);
    _test_print_text(" ");
    lc_print_unsigned(TEST_FD, size);
    _test_print_text(" B, ");
    lc_print_unsigned(TEST_FD, n);
    _test_print_text(" live: ");
    if (policy_visits_counted()) {
        policy_print_ratio((int64_t)result->visits, FIFO_PAIRS, 2);
        _test_print_text(" pages visited per allocation, ");
    }
    lc_print_signed(TEST_FD, result->ns);
    _test_print_text(" ns a pair\n");
    return ok;
}

[[maybe_unused]] static void fifo_visits_line(const char *name, uint64_t visits) {
    policy_begin(FIFO_ID, name);
    policy_print_ratio((int64_t)visits, FIFO_PAIRS, 2);
    _test_print_text(" pages visited per allocation");
    POLICY_VERDICT(POLICY_GATE_FIFO_WALK, visits <= 2 * (uint64_t)FIFO_PAIRS, FIFO_BOUND, "3.5");
}

/* e3_fifo and v4_fifo_lifo's FIFO: 48 B at 1k, 100k and 1M live, and
 * 200 B at 200k. */
[[maybe_unused]] static void test_fifo_walk_fifo(void) {
    fifo_result r1k, r100k, r1m, r200;
    TEST_REQUIRE(fifo_run(FIFO_FIFO, 1000, 48, &r1k));
    TEST_REQUIRE(fifo_run(FIFO_FIFO, 100000, 48, &r100k));
    TEST_REQUIRE(fifo_run(FIFO_FIFO, 1000000, 48, &r1m));
    TEST_REQUIRE(fifo_run(FIFO_FIFO, 200000, 200, &r200));
    int64_t base = r1k.ns > 0 ? r1k.ns : 1;
    _test_print_text("  time: a FIFO pair took ");
    policy_print_ratio(r100k.ns, base, 2);
    _test_print_text("x as long at 100k live as at 1k, and ");
    policy_print_ratio(r1m.ns, base, 2);
    _test_print_text("x at 1M, which 3.5 bounds at 2x; a time, which no guard gates\n");
    if (!policy_visits_counted()) {
        POLICY_NO_VISITS_LINE(POLICY_GATE_FIFO_WALK, FIFO_ID, "FIFO-1M");
        return;
    }
    fifo_visits_line("FIFO-1M", r1m.visits);
}

/* v4_fifo_lifo's RANDOM: one of the live blocks, by a fixed sequence. */
[[maybe_unused]] static void test_fifo_walk_random(void) {
    fifo_result r1k, r100k, r1m, r200;
    TEST_REQUIRE(fifo_run(FIFO_RANDOM, 1000, 48, &r1k));
    TEST_REQUIRE(fifo_run(FIFO_RANDOM, 100000, 48, &r100k));
    TEST_REQUIRE(fifo_run(FIFO_RANDOM, 1000000, 48, &r1m));
    TEST_REQUIRE(fifo_run(FIFO_RANDOM, 200000, 200, &r200));
    if (!policy_visits_counted()) {
        POLICY_NO_VISITS_LINE(POLICY_GATE_FIFO_WALK, FIFO_ID, "RANDOM-1M");
        return;
    }
    fifo_visits_line("RANDOM-1M", r1m.visits);
}

/* v4_fifo_lifo's LIFO: the newest block, on the head page, so a walk of 1
 * page whatever the live set: what FIFO and RANDOM are to come down to. */
[[maybe_unused]] static void test_fifo_walk_lifo(void) {
    fifo_result r1k, r100k, r1m, r200;
    TEST_REQUIRE(fifo_run(FIFO_LIFO, 1000, 48, &r1k));
    TEST_REQUIRE(fifo_run(FIFO_LIFO, 100000, 48, &r100k));
    TEST_REQUIRE(fifo_run(FIFO_LIFO, 1000000, 48, &r1m));
    TEST_REQUIRE(fifo_run(FIFO_LIFO, 200000, 200, &r200));
    if (!policy_visits_counted()) {
        POLICY_NO_VISITS_LINE(POLICY_GATE_FIFO_WALK, FIFO_ID, "LIFO-1M");
        return;
    }
    fifo_visits_line("LIFO-1M", r1m.visits);
}

/* --------------------------------------------------------------------
 * HEAP-fifo-walk's time (3.5): a FIFO pair at 100k and 1M live within 2x
 * of one at 1k, which the lines FIFO-time-100k and FIFO-time-1M give. The
 * rounds above are too short for that: 2000 pairs, under a millisecond,
 * which one preemption or interrupt doubles, and at 1M live they free the
 * oldest blocks of the first two of some thousand pages, so they never
 * reach the queue's steady state. These time each live set over
 * FIFO_TIME_PAIRS pairs, a whole turn of the 1M queue, after a warming
 * quarter of that, by the thread's CPU time (CLOCK_THREAD_CPUTIME_ID),
 * which leaves out the time the thread waits while another job holds its
 * CPU: a window is some 20 to 30 ms in release and 250 ms in debug,
 * natively, many scheduler ticks. Even so they gate nothing, as 3.5
 * found the margin too thin under load: beside a ninja -j4 build on the
 * same 4 CPUs, 20 runs in release reached 1.65x at 1M live (1.14x in
 * debug), and one of 10 runs of the suite while other jobs shared the
 * machine measured 2.29x, 39.8 ns a pair at 1M against 17.3 at 1k: the
 * 1M queue misses the caches at every turn, and its time follows the
 * memory bandwidth that other jobs take. The page-visit counts above
 * gate the walk instead. POLICY_GATE_FIFO_TIME turns the gate on.
 * Before 3.2, the walk of every full page made a FIFO pair at 1M live 59
 * times slower than at 1k in debug.
 * -------------------------------------------------------------------- */

#ifndef POLICY_GATE_FIFO_TIME
#define POLICY_GATE_FIFO_TIME 0
#endif
#define FIFO_TIME_PAIRS (1 << 20)
#define FIFO_TIME_BOUND "<= 2.00x a pair at 1k live"
/* CLOCK_THREAD_CPUTIME_ID, which no header of lightc names. */
#define POLICY_CLOCK_THREAD_CPUTIME 3

/* Fills a live set of n blocks of 48 B, and returns the thread's CPU time
 * of FIFO_TIME_PAIRS FIFO pairs on it, in nanoseconds: 0 when the clock
 * cannot be read, -1 when an allocation failed. */
[[maybe_unused]] static int64_t fifo_time_run(size_t n) {
    for (size_t i = 0; i < n; i++) {
        lc_result_ptr r = lc_heap_allocate(48);
        if (lc_ptr_is_err(r)) {
            for (size_t j = 0; j < i; j++) lc_heap_free(fifo_live[j]);
            return -1;
        }
        fifo_live[i] = r.value;
    }
    size_t head = 0;
    int64_t ns = 0;
    for (int pass = 0; pass < 2 && ns >= 0; pass++) {
        size_t pairs = pass == 0 ? FIFO_TIME_PAIRS / 4 : FIFO_TIME_PAIRS;
        int64_t start = lc_time_now_ns(POLICY_CLOCK_THREAD_CPUTIME);
        for (size_t k = 0; k < pairs; k++) {
            lc_heap_free(fifo_live[head]);
            lc_result_ptr r = lc_heap_allocate(48);
            if (lc_ptr_is_err(r)) {
                fifo_live[head] = NULL;
                ns = -1;
                break;
            }
            fifo_live[head] = r.value;
            head = head + 1 == n ? 0 : head + 1;
        }
        int64_t end = lc_time_now_ns(POLICY_CLOCK_THREAD_CPUTIME);
        if (ns >= 0) ns = start > 0 && end > start ? end - start : 0;
    }
    for (size_t i = 0; i < n; i++) lc_heap_free(fifo_live[i]);
    return ns;
}

[[maybe_unused]] static void fifo_time_detail(size_t n, int64_t ns) {
    _test_print_text("  FIFO 48 B, ");
    lc_print_unsigned(TEST_FD, n);
    _test_print_text(" live, over ");
    lc_print_signed(TEST_FD, FIFO_TIME_PAIRS);
    _test_print_text(" pairs: ");
    policy_print_ratio(ns, FIFO_TIME_PAIRS, 2);
    _test_print_text(" ns a pair of the thread's CPU time\n");
}

[[maybe_unused]] static void fifo_time_line(const char *name, int64_t ns, int64_t base) {
    policy_begin(FIFO_ID, name);
    policy_print_ratio(ns, base, 2);
    _test_print_text("x the time a pair at 1k live");
    POLICY_VERDICT(POLICY_GATE_FIFO_TIME, ns <= 2 * base, FIFO_TIME_BOUND, "3.5");
}

/* e3_fifo's FIFO at 1k, 100k and 1M live, timed over a long window. */
[[maybe_unused]] static void test_fifo_walk_time(void) {
    int64_t t1k = fifo_time_run(1000);
    int64_t t100k = fifo_time_run(100000);
    int64_t t1m = fifo_time_run(1000000);
    TEST_REQUIRE(t1k >= 0 && t100k >= 0 && t1m >= 0);
    if (t1k == 0 || t100k == 0 || t1m == 0) {
        policy_not_measured(FIFO_ID, "FIFO-time", "the thread's CPU time could not be read");
        POLICY_NOTHING_MEASURED(POLICY_GATE_FIFO_TIME, "the thread's CPU time could not be read");
    }
    fifo_time_detail(1000, t1k);
    fifo_time_detail(100000, t100k);
    fifo_time_detail(1000000, t1m);
    fifo_time_line("FIFO-time-100k", t100k, t1k);
    fifo_time_line("FIFO-time-1M", t1m, t1k);
}

/* ====================================================================
 * The large blocks: a request above 4080 bytes gets a mapping of its own,
 * of ceil((size + 32) / 4096) pages, which free keeps in a cache of 16 for
 * a later request instead of unmapping it.
 * ==================================================================== */

#define LARGE_OVERHEAD 32   /* the prefix and header before a large block */
#define MIB            ((size_t)1 << 20)

[[maybe_unused]] static size_t large_pages(size_t size) {
    return (size + LARGE_OVERHEAD + LC_PAGE_SIZE - 1) / LC_PAGE_SIZE;
}

[[maybe_unused]] static void *policy_allocate(size_t size) {
    lc_result_ptr r = lc_heap_allocate(size);
    return lc_ptr_is_ok(r) ? r.value : NULL;
}

[[maybe_unused]] static void rss_line(const char *id, const char *name, int64_t kb, int64_t bound_kb,
                     const char *bound, const char *item, bool gate) {
    policy_begin(id, name);
    lc_print_signed(TEST_FD, kb);
    _test_print_text(" kB of VmRSS above the start");
    POLICY_VERDICT(gate, kb <= bound_kb, bound, item);
}

[[maybe_unused]] static void rss_detail(const char *when, const policy_footprint *start, const policy_footprint *now) {
    _test_print_text("  ");
    _test_print_text(when);
    _test_print_text(": VmRSS ");
    lc_print_signed(TEST_FD, now->rss_kb);
    _test_print_text(" kB, ");
    lc_print_signed(TEST_FD, now->rss_kb - start->rss_kb);
    _test_print_text(" kB above the start\n");
}

/* ====================================================================
 * HEAP-large-bestfit (3.6): the cache hands a request the smallest cached
 * mapping at least as large, however much larger: v1_cache_clean's 5000
 * bytes take a freed 256 MiB mapping, and the next 256 MiB request maps a
 * second one. The guard tells which mapping the 5000-byte request got by
 * its address, for a cache that holds a mapping of 5 pages (a 20,000-byte
 * block's), then for one that holds a 256 MiB mapping, and gives its pages
 * over the 2 that 5000 bytes need. It also prints VmRSS with 256 MiB and
 * 5000 bytes live, which the second mapping doubles.
 *
 * Bound: a 5000-byte request never takes a mapping over 2x its pages
 * (3.6's Done when); VmRSS with 256 MiB and 5000 B live at most 64 MiB, the
 * cache's cap in 3.6, above the 256 MiB.
 * ==================================================================== */

#define BESTFIT_ID    "HEAP-large-bestfit"
#define BESTFIT_SMALL 5000
#define BESTFIT_FIVE  20000          /* 5 pages: just over 2x of 2 */
#define BESTFIT_BIG   (256 * MIB)
#define BESTFIT_BOUND "<= 2.00x"

[[maybe_unused]] static void bestfit_line(const char *name, size_t pages) {
    policy_begin(BESTFIT_ID, name);
    lc_print_unsigned(TEST_FD, pages);
    _test_print_text(" pages for a request of ");
    lc_print_unsigned(TEST_FD, large_pages(BESTFIT_SMALL));
    _test_print_text(", ");
    policy_print_ratio((int64_t)pages, (int64_t)large_pages(BESTFIT_SMALL), 2);
    _test_print_text("x");
    POLICY_VERDICT(POLICY_GATE_LARGE_BESTFIT, pages <= 2 * large_pages(BESTFIT_SMALL),
                   BESTFIT_BOUND " the pages it needs", "3.6");
}

[[maybe_unused]] static void test_large_bestfit(void) {
    policy_footprint start, live;
    TEST_REQUIRE(policy_measure(&start));
    bool rss = policy_rss_is_the_programs(&start);

    /* A cache that holds a mapping of 5 pages. Which mapping a block got
     * is told by its address, kept as a number past the free. */
    uint8_t *five = policy_allocate(BESTFIT_FIVE);
    TEST_REQUIRE_NOT_NULL(five);
    uintptr_t five_at = (uintptr_t)five;
    lc_heap_free(five);
    uint8_t *first = policy_allocate(BESTFIT_SMALL);
    TEST_REQUIRE_NOT_NULL(first);
    bool first_took_five = (uintptr_t)first == five_at;

    /* v1_cache_clean's best fit: one that holds a 256 MiB mapping. The 5
     * pages are taken, by `first`, or else too small for 256 MiB. */
    uint8_t *big = policy_allocate(BESTFIT_BIG);
    TEST_REQUIRE_NOT_NULL(big);
    if (rss) policy_touch(big, BESTFIT_BIG, 1);
    uintptr_t big_at = (uintptr_t)big;
    lc_heap_free(big);
    uint8_t *small = policy_allocate(BESTFIT_SMALL);
    TEST_REQUIRE_NOT_NULL(small);
    bool small_took_big = (uintptr_t)small == big_at;
    bool small_took_five = (uintptr_t)small == five_at;
    uint8_t *second = policy_allocate(BESTFIT_BIG);
    TEST_REQUIRE_NOT_NULL(second);
    if (rss) policy_touch(second, BESTFIT_BIG, 2);
    TEST_REQUIRE(policy_measure(&live));
    lc_heap_free(small);
    lc_heap_free(second);
    lc_heap_free(first);

    _test_print_text("  5000 B after a 20000 B block was freed: ");
    _test_print_text(first_took_five ? "the freed 5-page mapping\n" : "not the freed 5-page mapping\n");
    _test_print_text("  5000 B after a 256 MiB block was freed: ");
    _test_print_text(small_took_big ? "the freed 256 MiB mapping\n" : "not the freed 256 MiB mapping\n");
    bestfit_line("5000B-after-20000B", first_took_five ? large_pages(BESTFIT_FIVE) : large_pages(BESTFIT_SMALL));
    bestfit_line("5000B-after-256MiB", small_took_big ? large_pages(BESTFIT_BIG)
                                       : small_took_five ? large_pages(BESTFIT_FIVE)
                                       : large_pages(BESTFIT_SMALL));
    if (!rss) {
        policy_not_measured(BESTFIT_ID, "rss-256MiB-live", POLICY_NO_RSS);
        return;
    }
    rss_detail("with 256 MiB and 5000 B live", &start, &live);
    rss_line(BESTFIT_ID, "rss-256MiB-live", live.rss_kb - start.rss_kb, (256 + 64) * 1024,
             "<= 327680 kB, 256 MiB + 64 MiB", "3.6", POLICY_GATE_LARGE_BESTFIT);
}

/* ====================================================================
 * HEAP-large-retention (3.6): the cache keeps up to 16 freed mappings of
 * any size, resident, and evicts the smallest, so a spike's memory stays
 * for the life of the process. v1_cache_clean grows a buffer by doubling
 * from 8 KiB to 512 MiB, touching it at each size, and frees it: each
 * size's old mapping went to the cache, about 1 GiB with nothing live. Its
 * spike frees one 256 MiB block. Each in a process of its own.
 *
 * Bound: VmRSS after the free under 64 MiB above the start (3.6's Done
 * when, for the doubling; the spike's mapping, above 32 MiB, is to be
 * unmapped at its free).
 * ==================================================================== */

#define RETENTION_ID       "HEAP-large-retention"
#define RETENTION_TOP      (512 * MIB)
#define RETENTION_SPIKE    (256 * MIB)
#define RETENTION_BOUND_KB (64 * 1024 - 1)
#define RETENTION_BOUND    "< 65536 kB, 64 MiB"

[[maybe_unused]] static void test_large_retention_doubling(void) {
    policy_footprint start, grown, freed;
    TEST_REQUIRE(policy_measure(&start));
    if (!policy_rss_is_the_programs(&start)) {
        policy_not_measured(RETENTION_ID, "doubling-to-512MiB", POLICY_NO_RSS);
        POLICY_NOTHING_MEASURED(POLICY_GATE_LARGE_RETENTION, POLICY_NO_RSS);
    }
    size_t capacity = 8192;
    uint8_t *v = policy_allocate(capacity);
    TEST_REQUIRE_NOT_NULL(v);
    policy_touch(v, capacity, 3);
    while (capacity < RETENTION_TOP) {
        capacity *= 2;
        lc_result_ptr r = lc_heap_reallocate(v, capacity);
        if (lc_ptr_is_err(r)) lc_heap_free(v);
        TEST_REQUIRE_PTR_OK(r);
        v = r.value;
        policy_touch(v, capacity, 3);
    }
    TEST_REQUIRE(policy_measure(&grown));
    lc_heap_free(v);
    TEST_REQUIRE(policy_measure(&freed));

    rss_detail("grown to 512 MiB", &start, &grown);
    rss_detail("freed, nothing live", &start, &freed);
    rss_line(RETENTION_ID, "doubling-to-512MiB", freed.rss_kb - start.rss_kb, RETENTION_BOUND_KB,
             RETENTION_BOUND, "3.6", POLICY_GATE_LARGE_RETENTION);
}

[[maybe_unused]] static void test_large_retention_spike(void) {
    policy_footprint start, live, freed;
    TEST_REQUIRE(policy_measure(&start));
    if (!policy_rss_is_the_programs(&start)) {
        policy_not_measured(RETENTION_ID, "spike-256MiB", POLICY_NO_RSS);
        POLICY_NOTHING_MEASURED(POLICY_GATE_LARGE_RETENTION, POLICY_NO_RSS);
    }
    uint8_t *spike = policy_allocate(RETENTION_SPIKE);
    TEST_REQUIRE_NOT_NULL(spike);
    policy_touch(spike, RETENTION_SPIKE, 1);
    TEST_REQUIRE(policy_measure(&live));
    lc_heap_free(spike);
    TEST_REQUIRE(policy_measure(&freed));

    rss_detail("256 MiB live", &start, &live);
    rss_detail("freed, nothing live", &start, &freed);
    rss_line(RETENTION_ID, "spike-256MiB", freed.rss_kb - start.rss_kb, RETENTION_BOUND_KB,
             RETENTION_BOUND, "3.6", POLICY_GATE_LARGE_RETENTION);
}

/* ====================================================================
 * HEAP-large-shrink (3.7): a large-to-large reallocate that shrinks stays
 * in place and keeps the whole mapping. v3_shrink's 512 MiB block, touched,
 * then shrunk to 8 KiB, keeps its 512 MiB resident. The guard measures
 * VmRSS after the shrink, and also the size of the program's mappings,
 * which /proc/self/maps gives, under qemu-user too: the mapping that keeps
 * its 512 MiB keeps them mapped as well as resident.
 *
 * Bound: VmRSS after the shrink within 1 MiB of the start (3.7's Done
 * when), and the mappings' size too. 3.7 unmaps the tail of the mapping,
 * which leaves 12 KiB of it with 4 KiB pages: the 8 KiB and the block's
 * 32-byte prefix.
 * ==================================================================== */

#define SHRINK_ID   "HEAP-large-shrink"
#define SHRINK_FROM (512 * MIB)
#define SHRINK_TO   8192
#define SHRINK_BOUND_KB 1024
#define SHRINK_BOUND    "<= 1024 kB, 1 MiB"

[[maybe_unused]] static void test_large_shrink(void) {
    policy_footprint start, live, shrunk;
    TEST_REQUIRE(policy_measure(&start));
    bool rss = policy_rss_is_the_programs(&start);
    uint8_t *p = policy_allocate(SHRINK_FROM);
    TEST_REQUIRE_NOT_NULL(p);
    /* Under qemu-user only the mappings are measured, which need no
     * touch: the first and last bytes, and the last of the 8 KiB, do. */
    if (rss) policy_touch(p, SHRINK_FROM, 1);
    else p[0] = p[SHRINK_FROM - 1] = 1;
    p[SHRINK_TO - 1] = 0x5A;
    TEST_REQUIRE(policy_measure(&live));
    uintptr_t p_at = (uintptr_t)p;
    lc_result_ptr r = lc_heap_reallocate(p, SHRINK_TO);
    if (lc_ptr_is_err(r)) lc_heap_free(p);
    TEST_REQUIRE_PTR_OK(r);
    uint8_t *q = r.value;
    bool in_place = (uintptr_t)q == p_at;
    TEST_ASSERT_EQ(q[0], 1);
    TEST_ASSERT_EQ(q[SHRINK_TO - 1], 0x5A);
    TEST_REQUIRE(policy_measure(&shrunk));
    lc_heap_free(q);

    _test_print_text(in_place ? "  the block stayed where it was\n" : "  the block moved\n");
    _test_print_text("  mapped: ");
    lc_print_signed(TEST_FD, live.maps_kb - start.maps_kb);
    _test_print_text(" kB above the start with 512 MiB live, ");
    lc_print_signed(TEST_FD, shrunk.maps_kb - start.maps_kb);
    _test_print_text(" kB shrunk to 8 KiB\n");
    policy_begin(SHRINK_ID, "512MiB-to-8KiB-mapped");
    lc_print_signed(TEST_FD, shrunk.maps_kb - start.maps_kb);
    _test_print_text(" kB of mappings above the start");
    POLICY_VERDICT(POLICY_GATE_LARGE_SHRINK, shrunk.maps_kb - start.maps_kb <= SHRINK_BOUND_KB,
                   SHRINK_BOUND, "3.7");
    if (!rss) {
        policy_not_measured(SHRINK_ID, "512MiB-to-8KiB", POLICY_NO_RSS);
        return;
    }
    rss_detail("512 MiB live", &start, &live);
    rss_detail("shrunk to 8 KiB", &start, &shrunk);
    rss_line(SHRINK_ID, "512MiB-to-8KiB", shrunk.rss_kb - start.rss_kb, SHRINK_BOUND_KB,
             SHRINK_BOUND, "3.7", POLICY_GATE_LARGE_SHRINK);
}

/* ====================================================================
 * HEAP-stats-peak (3.7): a reallocate that grows a block in place raises
 * active_bytes but not peak_active_bytes, so the peak can read below
 * what is active. v4_peak grows a small block in place, 17 bytes to 32 in
 * its 48-byte block, and a large one, 5000 bytes in its mapping, each
 * after lc_heap_reset_stats. The guard gives how far active_bytes then is
 * above peak_active_bytes. Its large block grows to 8000 bytes, where
 * v4_peak's grew to 12,000: with the 32 bytes before a large block, 5000
 * bytes take 2 pages, which hold 8160, so 12,000 now moves the block.
 *
 * Bound: 0 bytes, peak_active_bytes is never below active_bytes (3.7's
 * Done when). Without LC_STATS, as in release and tiny, both read 0, and
 * that holds as it is. 3.7 raises the peak in both branches, as an
 * allocation does (stat_track_grow in src/heap.c).
 * ==================================================================== */

#define PEAK_ID "HEAP-stats-peak"

/* Grows a block of `from` bytes to `to`, which must be in place, and sets
 * *above to how far active_bytes then is above peak_active_bytes. */
[[maybe_unused]] static bool peak_grow(size_t from, size_t to, int64_t *above) {
    lc_heap_reset_stats();
    uint8_t *p = policy_allocate(from);
    if (p == NULL) return false;
    uintptr_t p_at = (uintptr_t)p;
    lc_result_ptr r = lc_heap_reallocate(p, to);
    if (lc_ptr_is_err(r)) {
        lc_heap_free(p);
        return false;
    }
    bool in_place = (uintptr_t)r.value == p_at;
    lc_heap_stats stats;
    lc_heap_get_stats(&stats);
    lc_heap_free(r.value);
    *above = (int64_t)stats.active_bytes - (int64_t)stats.peak_active_bytes;
    _test_print_text("  ");
    lc_print_unsigned(TEST_FD, from);
    _test_print_text(" B grown to ");
    lc_print_unsigned(TEST_FD, to);
    _test_print_text(in_place ? " B in place: active_bytes " : " B, moved: active_bytes ");
    lc_print_unsigned(TEST_FD, stats.active_bytes);
    _test_print_text(", peak_active_bytes ");
    lc_print_unsigned(TEST_FD, stats.peak_active_bytes);
    lc_print_newline(TEST_FD);
    return in_place;
}

[[maybe_unused]] static void peak_line(const char *name, int64_t above) {
    policy_begin(PEAK_ID, name);
    lc_print_signed(TEST_FD, above);
    _test_print_text(" B of active_bytes above peak_active_bytes");
    POLICY_VERDICT(POLICY_GATE_STATS_PEAK, above <= 0, "<= 0 B", "3.7");
}

[[maybe_unused]] static void test_stats_peak(void) {
    int64_t small_above, large_above;
    TEST_REQUIRE(peak_grow(17, 32, &small_above));
    TEST_REQUIRE(peak_grow(5000, 8000, &large_above));
    if (!LC_STATS) _test_print_text("  LC_STATS is 0: the heap keeps no statistics, and both read 0\n");
    peak_line("small-in-place", small_above);
    peak_line("large-in-place", large_above);
}

#endif /* LIGHTC_TEST_HEAP_POLICY_H */
