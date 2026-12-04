/*
 * test_pie — a static PIE's relocation of itself (src/reloc.c), which its
 * entry, _start_pie, applies before anything reads a global, and what the
 * program it makes of a PIE holds.
 *
 * The first tests call lc_start_relocate on a program made up in memory: a
 * stack as the kernel leaves it, with an auxiliary vector whose AT_PHDR
 * names program headers of the test's own, and a dynamic section and
 * relocation tables at known offsets from a block of words, whose address
 * is then the base. They check each relocation it applies, DT_RELA's and
 * DT_RELR's bitmaps, and that it stops the program with the trap
 * instruction on what it cannot apply and where there is no PT_DYNAMIC or
 * no AT_PHDR, whatever the build: they do not depend on how the suite was
 * linked.
 *
 * The others check the suite itself, which configure links as the build's
 * programs are, a static PIE in a build configured with --pie
 * (TEST_PIE_EXPECTED), or a static executable: the program's ELF header,
 * entry point and dynamic section, that a const table of function
 * pointers and the pointers of .data hold the addresses of this run, and
 * that two runs of the suite load at different bases, or at the same
 * address where the program is not a PIE. Each run is the suite executed
 * again (/proc/self/exe) with REPORT_MODE as argv[1], which writes what it
 * found to its standard output, a pipe, and exits. Under qemu-user without a
 * binfmt handler for the guest arch, that exec fails with ENOEXEC and the
 * test skips; where nothing in the address space is randomized, as with
 * kernel.randomize_va_space at 0, the stacks of the two runs are at the same
 * address too, and a PIE's test skips.
 *
 * test_pie_relr is the same suite linked with -z pack-relative-relocs, in a
 * PIE build whose linker packs them (TEST_PIE_RELR), and checks that the
 * program has a DT_RELR table, which its pointers then come from.
 */

#include "test.h"
#include <lightc/heap.h>
#include <lightc/io.h>
#include <lightc/memory.h>
#include <lightc/string.h>
#include <lightc/syscall.h>
#include "../src/kernel.h"   /* Elf64_*, PT_*, DT_*, R_* */

#ifndef TEST_PIE_EXPECTED
#define TEST_PIE_EXPECTED 0
#endif
#ifndef TEST_PIE_RELR
#define TEST_PIE_RELR 0
#endif

/* ELF values that src/kernel.h has no use for. */
#define ELF_ET_EXEC     2
#define ELF_PT_INTERP   3
#define ELF_DT_TEXTREL  22
#define ELF_DF_TEXTREL  0x4
#define ELF_DT_FLAGS_1  0x6ffffffb
#define ELF_DF_1_PIE    0x08000000

#if defined(__x86_64__)
#define RELOC_RELATIVE R_X86_64_RELATIVE
#define RELOC_NONE     R_X86_64_NONE
#define RELOC_ABS64    R_X86_64_64
#define TRAP_SIGNAL    LC_SIGILL       /* ud2 */
#else
#define RELOC_RELATIVE R_AARCH64_RELATIVE
#define RELOC_NONE     R_AARCH64_NONE
#define RELOC_ABS64    R_AARCH64_ABS64
#define TRAP_SIGNAL    LC_SIGTRAP      /* brk */
#endif

/* The relocation of src/reloc.c, which _start_pie calls in a static PIE. */
void lc_start_relocate(const uint64_t *stack, const Elf64_Dyn *dynamic);

/* The entry points (arch/<arch>/start.S and start_pie.S). Only a PIE
 * names _start_pie, which takes start_pie.o into the link, and whose
 * reference to _DYNAMIC a link that is not a PIE does not define. */
extern void _start(void);
#if TEST_PIE_EXPECTED
extern void _start_pie(void);
#endif

/* A pointer the compiler cannot see through, so that what it points at is
 * read from memory, not folded from the initializer it knows. */
static void *opaque(const void *pointer) {
    __asm__ volatile("" : "+r"(pointer));
    return (void *)(uintptr_t)pointer;
}

/* ===== lc_start_relocate on a program made up in memory ===== */

#define FAKE_WORDS 160

typedef struct {
    uint64_t   stack[16];
    Elf64_Phdr headers[2];
    uint64_t   words[FAKE_WORDS];   /* at the base: offset 0 is words[0] */
    Elf64_Dyn  dynamic[12];
    Elf64_Rela rela[8];
    uint64_t   relr[8];
} fake_program;

static fake_program fake;
static int32_t      fake_tags;

/* The offset of `field` from the base, as the link gives an address. */
#define FAKE_OFFSET(field) ((uint64_t)(offsetof(fake_program, field) - offsetof(fake_program, words)))
#define FAKE_BASE ((uint64_t)(uintptr_t)fake.words)

/* A stack of argc 0, no argument, no environment and an auxiliary vector
 * that gives the headers; words[i] = i * 8 + 1, which no relocation
 * leaves as it is. With `dynamic`, the second header is the PT_DYNAMIC of
 * the dynamic section. */
static void fake_init(bool dynamic) {
    int32_t i = 0;
    fake.stack[i++] = 0;                  /* argc */
    fake.stack[i++] = 0;                  /* argv's NULL */
    fake.stack[i++] = 0;                  /* envp's NULL */
    fake.stack[i++] = LC_AT_PHENT;
    fake.stack[i++] = sizeof(Elf64_Phdr);
    fake.stack[i++] = LC_AT_PHDR;
    fake.stack[i++] = (uint64_t)(uintptr_t)fake.headers;
    fake.stack[i++] = LC_AT_PHNUM;
    fake.stack[i++] = 2;
    fake.stack[i++] = LC_AT_NULL;
    fake.stack[i++] = 0;
    fake.headers[0].p_type = PT_LOAD;
    fake.headers[1].p_type = dynamic ? PT_DYNAMIC : PT_NULL;
    fake.headers[1].p_vaddr = FAKE_OFFSET(dynamic);
    for (int32_t w = 0; w < FAKE_WORDS; w++) fake.words[w] = (uint64_t)w * 8 + 1;
    fake_tags = 0;
}

static void fake_tag(int64_t tag, uint64_t value) {
    fake.dynamic[fake_tags].d_tag = tag;
    fake.dynamic[fake_tags].d_un.d_val = value;
    fake_tags++;
    fake.dynamic[fake_tags].d_tag = DT_NULL;
}

static void fake_rela(int32_t count) {
    fake_tag(DT_RELA, FAKE_OFFSET(rela));
    fake_tag(DT_RELASZ, (uint64_t)count * sizeof(Elf64_Rela));
    fake_tag(DT_RELAENT, sizeof(Elf64_Rela));
}

static void fake_relr(int32_t count) {
    fake_tag(DT_RELR, FAKE_OFFSET(relr));
    fake_tag(DT_RELRSZ, (uint64_t)count * sizeof(uint64_t));
    fake_tag(DT_RELRENT, sizeof(uint64_t));
}

static void fake_relocate(void) {
    lc_start_relocate(opaque(fake.stack), opaque(fake.dynamic));
}

/* Every word but those of `moved`, sorted, is as fake_init left it. */
static bool fake_untouched_but(const int32_t *moved, int32_t count) {
    int32_t next = 0;
    for (int32_t w = 0; w < FAKE_WORDS; w++) {
        if (next < count && moved[next] == w) {
            next++;
            continue;
        }
        if (fake.words[w] != (uint64_t)w * 8 + 1) return false;
    }
    return true;
}

/* DT_RELA: each R_*_RELATIVE word gets base + addend, whatever it held,
 * and an R_*_NONE entry is passed over. */
static void test_relocate_applies_rela(void) {
    fake_init(true);
    fake_rela(4);
    fake.rela[0] = (Elf64_Rela){ .r_offset = 3 * 8, .r_info = RELOC_RELATIVE, .r_addend = 0x10 };
    fake.rela[1] = (Elf64_Rela){ .r_offset = 5 * 8, .r_info = RELOC_NONE, .r_addend = 0x99 };
    fake.rela[2] = (Elf64_Rela){ .r_offset = 7 * 8, .r_info = RELOC_RELATIVE, .r_addend = 0x1234 };
    fake.rela[3] = (Elf64_Rela){ .r_offset = 0, .r_info = RELOC_RELATIVE, .r_addend = 0 };
    fake_relocate();
    TEST_ASSERT_EQ(fake.words[0], FAKE_BASE);
    TEST_ASSERT_EQ(fake.words[3], FAKE_BASE + 0x10);
    TEST_ASSERT_EQ(fake.words[7], FAKE_BASE + 0x1234);
    static const int32_t moved[] = { 0, 3, 7 };
    TEST_ASSERT(fake_untouched_but(moved, 3));
}

/* DT_RELR: an address entry relocates its word, and each bitmap that
 * follows the next 63 words, bit n naming the (n - 1)th, the top bit too;
 * a second address entry starts again. Each named word gets the base
 * added to what it holds. */
static void test_relocate_applies_relr(void) {
    fake_init(true);
    fake_relr(4);
    fake.relr[0] = 2 * 8;                                          /* word 2 */
    /* words 3, 4, 6 and 65, bits 1, 2, 4 and 63 of the map from word 3 */
    fake.relr[1] = ((1ull << 0 | 1ull << 1 | 1ull << 3 | 1ull << 62) << 1) | 1;
    /* words 66 and 70, from word 66 */
    fake.relr[2] = ((1ull << 0 | 1ull << 4) << 1) | 1;
    fake.relr[3] = 140 * 8;                                        /* word 140 */
    fake_relocate();
    static const int32_t moved[] = { 2, 3, 4, 6, 65, 66, 70, 140 };
    for (int32_t i = 0; i < 8; i++)
        TEST_ASSERT_EQ(fake.words[moved[i]], FAKE_BASE + (uint64_t)moved[i] * 8 + 1);
    TEST_ASSERT(fake_untouched_but(moved, 8));
}

/* Both tables in one program, as lld writes them: DT_RELR's words and
 * DT_RELA's. */
static void test_relocate_applies_both_tables(void) {
    fake_init(true);
    fake_relr(2);
    fake_rela(1);
    fake.relr[0] = 10 * 8;
    fake.relr[1] = (1ull << 1) | 1;                                /* word 11 */
    fake.rela[0] = (Elf64_Rela){ .r_offset = 20 * 8, .r_info = RELOC_RELATIVE, .r_addend = 0x40 };
    fake_relocate();
    TEST_ASSERT_EQ(fake.words[10], FAKE_BASE + 10 * 8 + 1);
    TEST_ASSERT_EQ(fake.words[11], FAKE_BASE + 11 * 8 + 1);
    TEST_ASSERT_EQ(fake.words[20], FAKE_BASE + 0x40);
    static const int32_t moved[] = { 10, 11, 20 };
    TEST_ASSERT(fake_untouched_but(moved, 3));
}

/* Only a static PIE enters at _start_pie, and so calls the function: a
 * program it is given that has no PT_DYNAMIC header, or no AT_PHDR, was
 * linked wrong, as with a script that does not map the headers, and it
 * stops the program with the trap instruction, before it reads
 * `dynamic`, here an address that faults, */
static void test_relocate_traps_on_no_dynamic_header(void) {
    fake_init(false);
    TEST_EXPECT_SIGNAL(TRAP_SIGNAL);
    lc_start_relocate(opaque(fake.stack), opaque((const void *)(uintptr_t)8));
}

static void test_relocate_traps_on_no_program_headers(void) {
    fake_init(true);
    fake.stack[5] = LC_AT_FLAGS;                                   /* no AT_PHDR */
    TEST_EXPECT_SIGNAL(TRAP_SIGNAL);
    lc_start_relocate(opaque(fake.stack), opaque((const void *)(uintptr_t)8));
}

/* as does what it cannot apply: a relocation of another type, */
static void test_relocate_traps_on_another_type(void) {
    fake_init(true);
    fake_rela(2);
    fake.rela[0] = (Elf64_Rela){ .r_offset = 0, .r_info = RELOC_RELATIVE, .r_addend = 0 };
    fake.rela[1] = (Elf64_Rela){ .r_offset = 8, .r_info = RELOC_ABS64, .r_addend = 0 };
    TEST_EXPECT_SIGNAL(TRAP_SIGNAL);
    fake_relocate();
}

/* a PLT's table, */
static void test_relocate_traps_on_a_plt(void) {
    fake_init(true);
    fake_tag(DT_PLTRELSZ, sizeof(Elf64_Rela));
    TEST_EXPECT_SIGNAL(TRAP_SIGNAL);
    fake_relocate();
}

/* a DT_RELR bitmap with no address before it, */
static void test_relocate_traps_on_a_bitmap_first(void) {
    fake_init(true);
    fake_relr(1);
    fake.relr[0] = 0x7;
    TEST_EXPECT_SIGNAL(TRAP_SIGNAL);
    fake_relocate();
}

/* an entry size that is not ELF64's, */
static void test_relocate_traps_on_another_entry_size(void) {
    fake_init(true);
    fake_tag(DT_RELAENT, 16);
    TEST_EXPECT_SIGNAL(TRAP_SIGNAL);
    fake_relocate();
}

/* and a DT_REL table, as lld -z rel writes, beside a DT_RELA table that it
 * could apply. */
static void test_relocate_traps_on_a_rel_table(void) {
    fake_init(true);
    fake_rela(1);
    fake.rela[0] = (Elf64_Rela){ .r_offset = 0, .r_info = RELOC_RELATIVE, .r_addend = 0 };
    fake_tag(DT_REL, FAKE_OFFSET(relr));
    fake_tag(DT_RELSZ, 16);
    fake_tag(DT_RELENT, 16);
    fake.relr[0] = 8;
    fake.relr[1] = RELOC_RELATIVE;
    TEST_EXPECT_SIGNAL(TRAP_SIGNAL);
    fake_relocate();
}

/* ===== The suite as the build linked it ===== */

/* The program's file, /proc/self/exe, and its load base: AT_ENTRY less
 * the e_entry of its ELF header, 0 for a static executable. */
static uint8_t  *exe;
static size_t    exe_size;
static Elf64_Ehdr exe_header;
static uintptr_t base;

static bool exe_read(void) {
    if (exe != NULL) return true;
    if (lc_file_read_all("/proc/self/exe", &exe, &exe_size).error) return false;
    if (exe_size < sizeof exe_header) return false;
    lc_bytes_copy(&exe_header, exe, sizeof exe_header);
    lc_result entry = lc_auxv_get(LC_AT_ENTRY);
    if (entry.error) return false;
    base = (uintptr_t)entry.value - (uintptr_t)exe_header.e_entry;
    return true;
}

static bool exe_header_at(uint64_t i, Elf64_Phdr *out) {
    uint64_t at = exe_header.e_phoff + i * sizeof *out;
    if (at > exe_size || exe_size - at < sizeof *out) return false;
    lc_bytes_copy(out, exe + at, sizeof *out);
    return true;
}

/* A PIE: ET_DYN with a PT_DYNAMIC, no PT_INTERP and no interpreter, the
 * DF_1_PIE flag, no text relocation, a base the kernel chose, not 0 and
 * page-aligned, and the entry point _start_pie. A static executable:
 * ET_EXEC with no PT_DYNAMIC, at the addresses of its file, and the entry
 * point _start. */
static void test_the_program_is_what_the_build_links(void) {
    TEST_REQUIRE(exe_read());
    bool interp = false;
    Elf64_Phdr dynamic = {0};
    Elf64_Phdr ph;
    for (uint64_t i = 0; i < exe_header.e_phnum && exe_header_at(i, &ph); i++) {
        if (ph.p_type == ELF_PT_INTERP) interp = true;
        if (ph.p_type == PT_DYNAMIC) dynamic = ph;
    }
    TEST_ASSERT(!interp);
    lc_result interpreter = lc_auxv_get(LC_AT_BASE);
    TEST_ASSERT(interpreter.error != 0 || interpreter.value == 0);
    lc_result entry = lc_auxv_get(LC_AT_ENTRY);
    TEST_REQUIRE(entry.error == 0);
#if TEST_PIE_EXPECTED
    TEST_ASSERT_EQ((uintptr_t)entry.value, (uintptr_t)_start_pie);
    TEST_ASSERT_EQ(exe_header.e_type, ET_DYN);
    TEST_ASSERT_NEQ(base, 0);
    TEST_ASSERT_EQ(base & (lc_runtime_page_size() - 1), 0);
    TEST_REQUIRE_EQ(dynamic.p_type, PT_DYNAMIC);
    /* The dynamic section as the run has it: its addresses are not
     * relocated, so they are the link's. */
    uint64_t flags_1 = 0, flags = 0, rela = 0, relr = 0;
    bool textrel = false;
    for (const Elf64_Dyn *d = (const Elf64_Dyn *)(base + dynamic.p_vaddr); d->d_tag != DT_NULL; d++) {
        if (d->d_tag == ELF_DT_FLAGS_1) flags_1 = d->d_un.d_val;
        if (d->d_tag == DT_FLAGS) flags = d->d_un.d_val;
        if (d->d_tag == ELF_DT_TEXTREL) textrel = true;
        if (d->d_tag == DT_RELASZ) rela = d->d_un.d_val;
        if (d->d_tag == DT_RELRSZ) relr = d->d_un.d_val;
    }
    TEST_ASSERT(flags_1 & ELF_DF_1_PIE);
    TEST_ASSERT(!textrel);
    TEST_ASSERT_EQ(flags & ELF_DF_TEXTREL, 0);
    /* The suite's tables of pointers below need relocations. */
    TEST_ASSERT(rela + relr > 0);
#if TEST_PIE_RELR
    TEST_ASSERT(relr > 0);
#endif
#else
    TEST_ASSERT_EQ((uintptr_t)entry.value, (uintptr_t)_start);
    TEST_ASSERT_EQ(exe_header.e_type, ELF_ET_EXEC);
    TEST_ASSERT_EQ(base, 0);
    TEST_ASSERT_EQ(dynamic.p_type, PT_NULL);
#endif
}

/* Pointers that the link wrote: a const table of function pointers, which
 * a PIE keeps in .data.rel.ro, a function pointer and pointers with an
 * offset into .rodata and .bss in .data, and a table of 80 pointers in a
 * row and one of pointers between numbers, which DT_RELR packs in bitmaps
 * with every bit set and every other bit. */
static int32_t one(void) { return 1; }
static int32_t two(void) { return 2; }
static int32_t three(void) { return 3; }
static int32_t four(void) { return 4; }

static int32_t (*const function_table[])(void) = { one, two, three, four };
static int32_t (*function_pointer)(void) = three;
static const char message[] = "relocated at startup";
static const char *message_pointer = message + 10;
static uint64_t counters[8];
static uint64_t *counter_pointer = &counters[5];

#define ROW8(n) &message[(n) % 20], &message[((n) + 1) % 20], &message[((n) + 2) % 20], \
    &message[((n) + 3) % 20], &message[((n) + 4) % 20], &message[((n) + 5) % 20],    \
    &message[((n) + 6) % 20], &message[((n) + 7) % 20]
static const char *const row[80] = {
    ROW8(0), ROW8(8), ROW8(16), ROW8(24), ROW8(32), ROW8(40), ROW8(48), ROW8(56), ROW8(64), ROW8(72),
};

static const struct { int32_t (*function)(void); uint64_t number; } pairs[] = {
    { one, 1 }, { two, 2 }, { three, 3 }, { four, 4 }, { one, 5 }, { two, 6 }, { three, 7 }, { four, 8 },
};

static void test_pointers_hold_the_addresses_of_the_run(void) {
    int32_t (*const *table)(void) = opaque(function_table);
    TEST_ASSERT_EQ((uintptr_t)table[0], (uintptr_t)one);
    TEST_ASSERT_EQ((uintptr_t)table[1], (uintptr_t)two);
    TEST_ASSERT_EQ((uintptr_t)table[2], (uintptr_t)three);
    TEST_ASSERT_EQ((uintptr_t)table[3], (uintptr_t)four);
    for (int32_t i = 0; i < 4; i++) TEST_ASSERT_EQ(table[i](), i + 1);

    int32_t (**function)(void) = opaque(&function_pointer);
    TEST_ASSERT_EQ((uintptr_t)*function, (uintptr_t)three);
    TEST_ASSERT_EQ((*function)(), 3);
    const char **text = opaque(&message_pointer);
    TEST_ASSERT_EQ((uintptr_t)*text, (uintptr_t)&message[10]);
    TEST_ASSERT_EQ(**text, 'a');
    uint64_t **counter = opaque(&counter_pointer);
    TEST_ASSERT_EQ((uintptr_t)*counter, (uintptr_t)&counters[5]);
    **counter = 7;
    TEST_ASSERT_EQ(((volatile uint64_t *)counters)[5], 7);

    const char *const *rows = opaque(row);
    for (int32_t i = 0; i < 80; i++) TEST_ASSERT_EQ((uintptr_t)rows[i], (uintptr_t)&message[i % 20]);
    __typeof__(pairs[0]) *pair = opaque(pairs);
    for (int32_t i = 0; i < 8; i++) {
        TEST_ASSERT_EQ(pair[i].function(), i % 4 + 1);
        TEST_ASSERT_EQ(pair[i].number, (uint64_t)i + 1);
    }

    /* In a PIE each is the base and the link's address, which is not
     * what the file holds. */
    TEST_REQUIRE(exe_read());
    TEST_ASSERT((uintptr_t)one > base);
    TEST_ASSERT((uintptr_t)*text > base);
}

/* What a run reports: its entry point, its function pointer and the
 * address of a word of its stack. */
#define REPORT_MODE "--report-addresses"

typedef struct {
    uint64_t entry;
    uint64_t function;
    uint64_t stack;
} run_report;

static int report_addresses(void) {
    lc_result entry = lc_auxv_get(LC_AT_ENTRY);
    if (entry.error) return 2;
    int32_t (**function)(void) = opaque(&function_pointer);
    volatile uint64_t word = 0;
    run_report report = {
        .entry = (uint64_t)entry.value,
        .function = (uint64_t)(uintptr_t)*function,
        .stack = (uint64_t)(uintptr_t)&word,
    };
    return lc_kernel_write_bytes(1, &report, sizeof report) == (lc_sysret)sizeof report ? 0 : 3;
}

#define RUN_SKIPPED 77    /* the exec failed with ENOEXEC */
#define RUN_NO_EXEC 127

/* Run the suite again in REPORT_MODE: 1 with *report filled, 0 where the
 * exec could not run it, -1 on a failure. */
static int32_t run_and_report(run_report *report) {
    int32_t fds[2];
    if (lc_kernel_create_pipe(fds, 0) != 0) return -1;
    lc_sysret pid = lc_kernel_fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        if (lc_kernel_duplicate_fd(fds[1], 1, 0) < 0) lc_kernel_exit(RUN_NO_EXEC);
        char *argv[] = { "/proc/self/exe", REPORT_MODE, NULL };
        char *envp[] = { NULL };
        lc_sysret r = lc_kernel_execute("/proc/self/exe", argv, envp);
        lc_kernel_exit(r == -LC_ERR_NOEXEC ? RUN_SKIPPED : RUN_NO_EXEC);
    }
    (void)lc_kernel_close_file(fds[1]);
    lc_sysret got = lc_kernel_read_bytes(fds[0], report, sizeof *report);
    (void)lc_kernel_close_file(fds[0]);
    int32_t status = 0;
    if (lc_kernel_wait_for_child((int32_t)pid, &status, 0) != pid) return -1;
    if (status == RUN_SKIPPED << 8) return 0;
    if (status != 0 || got != (lc_sysret)sizeof *report) {
        _test_print_text("  run of the suite: wait status ");
        lc_print_signed(TEST_FD, status);
        _test_print_text(", report of ");
        lc_print_signed(TEST_FD, got);
        _test_print_text(" bytes\n");
        return -1;
    }
    return 1;
}

/* Two runs of a PIE load at different bases, and each run's pointers move
 * with its base; a static executable loads at the address of its file
 * each time. */
static void test_two_runs_load_at_different_bases(void) {
    TEST_REQUIRE(exe_read());
    run_report first = {0}, second = {0};
    int32_t ran = run_and_report(&first);
    TEST_REQUIRE(ran >= 0);
    if (ran == 0)
        TEST_SKIP("cannot re-execute the suite binary, execve(/proc/self/exe) = -8 "
                  "(ENOEXEC: no binfmt handler for this arch?)");
    TEST_REQUIRE_EQ(run_and_report(&second), 1);

    /* In each run the function pointer of .data is as far from the entry
     * point as in this one. */
    uint64_t offset = (uint64_t)(uintptr_t)three - (uint64_t)lc_auxv_get(LC_AT_ENTRY).value;
    TEST_ASSERT_EQ(first.function - first.entry, offset);
    TEST_ASSERT_EQ(second.function - second.entry, offset);
#if TEST_PIE_EXPECTED
    if (first.entry == second.entry && first.stack == second.stack)
        TEST_SKIP("two runs have their stacks at the same address too: nothing is "
                  "randomized (kernel.randomize_va_space 0, ADDR_NO_RANDOMIZE or qemu-user)");
    TEST_ASSERT_NEQ(first.entry, second.entry);
    TEST_ASSERT_EQ(first.entry & (lc_runtime_page_size() - 1), exe_header.e_entry & (lc_runtime_page_size() - 1));
#else
    TEST_ASSERT_EQ(first.entry, exe_header.e_entry);
    TEST_ASSERT_EQ(second.entry, exe_header.e_entry);
#endif
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    if (argc > 1 && lc_string_equal(argv[1], lc_string_length(argv[1]), REPORT_MODE, sizeof(REPORT_MODE) - 1))
        return report_addresses();

    test_init(argc, argv);
    TEST_RUN(test_relocate_applies_rela);
    TEST_RUN(test_relocate_applies_relr);
    TEST_RUN(test_relocate_applies_both_tables);
    TEST_RUN(test_relocate_traps_on_no_dynamic_header);
    TEST_RUN(test_relocate_traps_on_no_program_headers);
    TEST_RUN(test_relocate_traps_on_another_type);
    TEST_RUN(test_relocate_traps_on_a_plt);
    TEST_RUN(test_relocate_traps_on_a_bitmap_first);
    TEST_RUN(test_relocate_traps_on_another_entry_size);
    TEST_RUN(test_relocate_traps_on_a_rel_table);
    TEST_RUN(test_the_program_is_what_the_build_links);
    TEST_RUN(test_pointers_hold_the_addresses_of_the_run);
    TEST_RUN(test_two_runs_load_at_different_bases);
    return test_main();
}
