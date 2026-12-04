/*
 * test_cpu — lc_cpu_features, lc_cpu_x86_64_level and the override,
 * lc_cpu_features_disable, of <lightc/cpu.h>; and lc_cpu_count_available,
 * with the affinity system calls of <lightc/syscall.h> it is built on.
 *
 * The set is fixed by the first call that reads it, for the life of the
 * process, and a fork copies it, so main never reads it: each test runs in
 * a child of its own, which fixes it there, and a test that needs a set
 * fixed several ways forks a child for each, which reports through a page
 * they share (probe()). What a child that takes nothing out finds is the
 * baseline the other tests compare with.
 *
 * The reference is /proc/cpuinfo, which the kernel writes from its own
 * reading of the CPU: the flags line on x86_64, the Features line on
 * aarch64, name by name, as <lightc/cpu.h> gives each feature's name.
 * cpuinfo shows every feature of the set under that name, SSE3 as "pni",
 * on Linux 5.18 and later (5.18 named avx512_fp16; CI has 6.8), but not
 * what the levels need of XCR0, nor OSXSAVE, which the kernel sets when it
 * uses XSAVE and shows as "xsave". So test_set_has_the_state_it_needs reads
 * XCR0 itself, test_level_agrees_with_features takes OSXSAVE from "xsave",
 * and test_each_feature_runs runs an instruction of each feature the set
 * has, which a feature the CPU or the kernel lacks would end with SIGILL.
 * qemu-user 8.2 and 11.1 write a /proc/cpuinfo of their own for an aarch64
 * guest, whose Features line names the bits of the AT_HWCAP they give it,
 * so the comparison runs there too, against qemu's emulated CPU; a qemu
 * that passed the host's, of another arch, would leave no line of this
 * arch, and the test skips then. qemu-x86_64, which no CI lane runs,
 * passes the host's, so there the comparison fails unless -cpu names the
 * host's CPU.
 *
 * LIGHTC_TEST_CPU_DISABLE, read by this suite and not by lightc, takes
 * features out in main, before any test, through lc_cpu_features_disable,
 * so the whole suite runs as a program that forces a lower tier does: a
 * list of names, as cpuinfo spells them, or x86-64-v2, x86-64-v3 and
 * x86-64-v4 for the features each level adds, or all, separated by commas
 * or spaces. Each test then expects the set without them and without what
 * needs them. A name the suite does not know ends it with status 2.
 *
 * The count's reference is the Cpus_allowed line of /proc/self/status,
 * which the kernel writes from the thread's affinity mask, less the CPUs
 * that /sys/devices/system/cpu/online leaves out, as sched_getaffinity
 * gives only those online. Run under taskset -c 0,2, the suite counts 2.
 * Each test that changes the mask does so in its own process, which
 * TEST_RUN forked, and picks the CPUs it sets from those the mask holds,
 * so a run under taskset stays on the CPUs it was given. A seccomp filter
 * stands in for a kernel that refuses a mask of 8192 CPUs as too small,
 * and for a sandbox that refuses sched_getaffinity.
 *
 * Under qemu-user, CLONE_VFORK is a fork, whose child shares no memory, so
 * test_clone_vm_child_fixes_the_set_for_its_parent skips there, and
 * qemu-user runs no guest's seccomp filter, so the two tests of the count
 * under one skip too, as ci/qemu-skips.txt counts. qemu-user passes the
 * affinity calls and getcpu to the host's kernel, so the others run.
 */

#include "test.h"
#include <lightc/cpu.h>
#include <lightc/heap.h>
#include <lightc/io.h>
#include <lightc/memory.h>
#include <lightc/signal.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <stdatomic.h>
#include "../src/kernel.h"   /* CLONE_VM, CLONE_VFORK, ARCH_SET_FS */
#include "thread_pointer_guard.h"

/* --- The features of this arch, by cpuinfo's names --- */

typedef struct {
    const char        *name;
    lc_cpu_feature_set bit;
} named;

#if defined(__x86_64__)
static const named features[] = {
    { "pni", LC_CPU_X86_SSE3 },          { "ssse3", LC_CPU_X86_SSSE3 },
    { "sse4_1", LC_CPU_X86_SSE4_1 },     { "sse4_2", LC_CPU_X86_SSE4_2 },
    { "popcnt", LC_CPU_X86_POPCNT },     { "avx", LC_CPU_X86_AVX },
    { "avx2", LC_CPU_X86_AVX2 },         { "fma", LC_CPU_X86_FMA },
    { "f16c", LC_CPU_X86_F16C },         { "bmi2", LC_CPU_X86_BMI2 },
    { "avx512f", LC_CPU_X86_AVX512F },   { "avx512bw", LC_CPU_X86_AVX512BW },
    { "avx512dq", LC_CPU_X86_AVX512DQ }, { "avx512vl", LC_CPU_X86_AVX512VL },
    { "avx512_vnni", LC_CPU_X86_AVX512_VNNI }, { "avx512_bf16", LC_CPU_X86_AVX512_BF16 },
    { "avx512_fp16", LC_CPU_X86_AVX512_FP16 }, { "avx_vnni", LC_CPU_X86_AVX_VNNI },
    { "amx_tile", LC_CPU_X86_AMX_TILE }, { "amx_int8", LC_CPU_X86_AMX_INT8 },
    { "amx_bf16", LC_CPU_X86_AMX_BF16 }, { "erms", LC_CPU_X86_ERMS },
    { "fsrm", LC_CPU_X86_FSRM },
};
static const char cpuinfo_key[] = "flags";
#elif defined(__aarch64__)
static const named features[] = {
    { "fp", LC_CPU_AARCH64_FP },             { "asimd", LC_CPU_AARCH64_ASIMD },
    { "fphp", LC_CPU_AARCH64_FPHP },         { "asimdhp", LC_CPU_AARCH64_ASIMDHP },
    { "asimddp", LC_CPU_AARCH64_ASIMDDP },   { "asimdfhm", LC_CPU_AARCH64_ASIMDFHM },
    { "i8mm", LC_CPU_AARCH64_I8MM },         { "bf16", LC_CPU_AARCH64_BF16 },
    { "sve", LC_CPU_AARCH64_SVE },           { "sve2", LC_CPU_AARCH64_SVE2 },
    { "sme", LC_CPU_AARCH64_SME },
};
static const char cpuinfo_key[] = "Features";
#endif
#define FEATURE_COUNT (sizeof features / sizeof features[0])

/* Every feature of this arch. */
static lc_cpu_feature_set this_arch(void) {
    lc_cpu_feature_set all = 0;
    for (size_t i = 0; i < FEATURE_COUNT; i++) all |= features[i].bit;
    return all;
}

/* What the x86-64 levels need beyond the set, by cpuinfo's names, as bits
 * of a word of the suite's own. "xsave" stands for OSXSAVE, which cpuinfo
 * does not show: Linux sets CR4.OSXSAVE when it uses XSAVE, and shows
 * "xsave" then. */
enum {
    EXTRA_CX16 = 1, EXTRA_LAHF = 2, EXTRA_BMI1 = 4, EXTRA_LZCNT = 8, EXTRA_MOVBE = 16,
    EXTRA_OSXSAVE = 32, EXTRA_AVX512CD = 64,
};
static const struct {
    const char *name;
    uint32_t    bit;
} extras[] = {
    { "cx16", EXTRA_CX16 }, { "lahf_lm", EXTRA_LAHF }, { "bmi1", EXTRA_BMI1 },
    { "abm", EXTRA_LZCNT }, { "movbe", EXTRA_MOVBE }, { "xsave", EXTRA_OSXSAVE },
    { "avx512cd", EXTRA_AVX512CD },
};

/* --- The table of what each feature needs, as <lightc/cpu.h> gives it --- */

static const struct {
    lc_cpu_feature_set feature;
    lc_cpu_feature_set needs;
} needs[] = {
    { LC_CPU_X86_AVX2, LC_CPU_X86_AVX },
    { LC_CPU_X86_FMA, LC_CPU_X86_AVX },
    { LC_CPU_X86_F16C, LC_CPU_X86_AVX },
    { LC_CPU_X86_AVX_VNNI, LC_CPU_X86_AVX2 },
    { LC_CPU_X86_AVX512F, LC_CPU_X86_AVX },
    { LC_CPU_X86_AVX512BW, LC_CPU_X86_AVX512F },
    { LC_CPU_X86_AVX512DQ, LC_CPU_X86_AVX512F },
    { LC_CPU_X86_AVX512VL, LC_CPU_X86_AVX512F },
    { LC_CPU_X86_AVX512_VNNI, LC_CPU_X86_AVX512VL },
    { LC_CPU_X86_AVX512_BF16, LC_CPU_X86_AVX512VL },
    { LC_CPU_X86_AVX512_FP16, LC_CPU_X86_AVX512BW },
    { LC_CPU_X86_AMX_INT8, LC_CPU_X86_AMX_TILE },
    { LC_CPU_X86_AMX_BF16, LC_CPU_X86_AMX_TILE },
    { LC_CPU_AARCH64_ASIMD, LC_CPU_AARCH64_FP },
    { LC_CPU_AARCH64_FPHP, LC_CPU_AARCH64_FP },
    { LC_CPU_AARCH64_ASIMDHP, LC_CPU_AARCH64_ASIMD },
    { LC_CPU_AARCH64_ASIMDHP, LC_CPU_AARCH64_FPHP },
    { LC_CPU_AARCH64_ASIMDFHM, LC_CPU_AARCH64_ASIMDHP },
    { LC_CPU_AARCH64_ASIMDDP, LC_CPU_AARCH64_ASIMD },
    { LC_CPU_AARCH64_I8MM, LC_CPU_AARCH64_ASIMD },
    { LC_CPU_AARCH64_BF16, LC_CPU_AARCH64_ASIMD },
    { LC_CPU_AARCH64_SVE, LC_CPU_AARCH64_ASIMD },
    { LC_CPU_AARCH64_SME, LC_CPU_AARCH64_ASIMD },
    { LC_CPU_AARCH64_SVE2, LC_CPU_AARCH64_SVE },
};

/* `set` without every feature that needs one it lacks, directly or through
 * another. */
static lc_cpu_feature_set closed(lc_cpu_feature_set set) {
    bool changed = true;
    while (changed) {
        changed = false;
        for (size_t i = 0; i < sizeof needs / sizeof needs[0]; i++) {
            if ((set & needs[i].feature) && !(set & needs[i].needs)) {
                set &= ~needs[i].feature;
                changed = true;
            }
        }
    }
    return set;
}

/* The level `set` and the extras give, by the psABI's table. */
static int level_of(lc_cpu_feature_set set, uint32_t have) {
#if defined(__x86_64__)
    if ((set & LC_CPU_X86_64_V2_FEATURES) != LC_CPU_X86_64_V2_FEATURES ||
        (have & (EXTRA_CX16 | EXTRA_LAHF)) != (EXTRA_CX16 | EXTRA_LAHF)) return 1;
    uint32_t v3 = EXTRA_BMI1 | EXTRA_LZCNT | EXTRA_MOVBE | EXTRA_OSXSAVE;
    if ((set & LC_CPU_X86_64_V3_FEATURES) != LC_CPU_X86_64_V3_FEATURES || (have & v3) != v3) return 2;
    if ((set & LC_CPU_X86_64_V4_FEATURES) != LC_CPU_X86_64_V4_FEATURES || !(have & EXTRA_AVX512CD)) return 3;
    return 4;
#else
    (void)set;
    (void)have;
    return 0;
#endif
}

static void print_set(const char *label, lc_cpu_feature_set set) {
    _test_print_text(label);
    bool any = false;
    for (size_t i = 0; i < FEATURE_COUNT; i++) {
        if (set & features[i].bit) {
            _test_print_text(" ");
            _test_print_text(features[i].name);
            any = true;
        }
    }
    if (set & ~this_arch()) {
        _test_print_text(" and bits ");
        lc_print_hex(TEST_FD, set & ~this_arch());
        any = true;
    }
    if (!any) _test_print_text(" none");
    _test_print_text("\n");
}

/* Checks `got` against `want`, and names each feature that differs. */
#define ASSERT_SET(got, want) assert_set(__FILE__, __LINE__, #got, got, want)
static void assert_set(const char *file, int line, const char *what, lc_cpu_feature_set got,
                       lc_cpu_feature_set want) {
    if (got == want) return;
    _test_fail(file, line, what);
    print_set("    has, and should not:", got & ~want);
    print_set("    lacks, and should have:", want & ~got);
}

/* --- What main took out, from LIGHTC_TEST_CPU_DISABLE --- */

static lc_cpu_feature_set taken_out_in_main;

static bool word_is(const char *word, size_t length, const char *name) {
    return lc_string_equal(word, length, name, lc_string_length(name));
}

/* The bits a word of LIGHTC_TEST_CPU_DISABLE names, or false. */
static bool parse_word(const char *word, size_t length, lc_cpu_feature_set *bits) {
    for (size_t i = 0; i < FEATURE_COUNT; i++) {
        if (word_is(word, length, features[i].name)) {
            *bits = features[i].bit;
            return true;
        }
    }
    if (word_is(word, length, "x86-64-v2")) *bits = LC_CPU_X86_64_V2_FEATURES;
    else if (word_is(word, length, "x86-64-v3")) *bits = LC_CPU_X86_64_V3_FEATURES;
    else if (word_is(word, length, "x86-64-v4")) *bits = LC_CPU_X86_64_V4_FEATURES;
    else if (word_is(word, length, "all")) *bits = LC_CPU_ALL;
    else return false;
    return true;
}

static void take_out_what_the_environment_names(void) {
    lc_result_ptr value = lc_env_get("LIGHTC_TEST_CPU_DISABLE", 23);
    if (value.error) return;
    const char *s = value.value;
    lc_cpu_feature_set bits = 0;
    for (size_t i = 0; s[i] != '\0';) {
        if (s[i] == ',' || s[i] == ' ') {
            i++;
            continue;
        }
        size_t start = i;
        while (s[i] != '\0' && s[i] != ',' && s[i] != ' ') i++;
        lc_cpu_feature_set word_bits;
        if (!parse_word(s + start, i - start, &word_bits)) {
            _test_print_text("LIGHTC_TEST_CPU_DISABLE: no feature or level is named ");
            lc_print_string(TEST_FD, s + start, i - start);
            _test_print_text("\n");
            lc_kernel_exit(2);
        }
        bits |= word_bits;
    }
    if (lc_cpu_features_disable(bits).error) {
        _test_print_text("LIGHTC_TEST_CPU_DISABLE: lc_cpu_features_disable failed in main\n");
        lc_kernel_exit(2);
    }
    taken_out_in_main = bits;
    print_set("taken out in main, by LIGHTC_TEST_CPU_DISABLE:", bits & this_arch());
}

/* --- A set fixed in a child --- */

/* What a child reports, in a page it shares with the test's process. */
typedef struct {
    int32_t            disable_error;
    lc_cpu_feature_set set;
    int32_t            level;
} probed;

static probed *shared;

/* Forks a child that takes `out` out, then fixes the set, and gives what
 * it found; false if the child did not get that far. */
static bool probe(lc_cpu_feature_set out, probed *result) {
    shared->disable_error = -1;
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        shared->disable_error = lc_cpu_features_disable(out).error;
        shared->set = lc_cpu_features();
        shared->level = lc_cpu_x86_64_level();
        lc_kernel_exit(0);
    }
    if (pid < 0) return false;
    int32_t status = -1;
    if (lc_kernel_wait_for_child((int32_t)pid, &status, 0) != pid || status != 0) return false;
    *result = *shared;
    return true;
}

/* The set and the level a child finds that takes nothing out. */
static bool baseline(probed *result) {
    return probe(0, result) && result->disable_error == 0;
}

/* --- cpuinfo --- */

typedef struct {
    lc_cpu_feature_set set;    /* the features every processor's line names */
    uint32_t           extras; /* the same, of the levels' extras */
    size_t             lines;  /* the lines of this arch's key */
} cpuinfo;

/* Reads /proc/cpuinfo: false if it cannot be read. */
static bool read_cpuinfo(cpuinfo *info) {
    uint8_t *data = NULL;
    size_t size = 0;
    if (lc_file_read_all("/proc/cpuinfo", &data, &size).error) return false;
    info->set = this_arch();
    info->extras = ~(uint32_t)0;
    info->lines = 0;
    size_t key = lc_string_length(cpuinfo_key);
    for (size_t at = 0; at < size;) {
        size_t end = at;
        while (end < size && data[end] != '\n') end++;
        const char *line = (const char *)data + at;
        size_t length = end - at;
        size_t i = key;
        if (length > key && lc_bytes_compare(line, cpuinfo_key, key) == 0 &&
            (line[key] == ' ' || line[key] == '\t' || line[key] == ':')) {
            while (i < length && (line[i] == ' ' || line[i] == '\t')) i++;
            if (i < length && line[i] == ':') {
                lc_cpu_feature_set set = 0;
                uint32_t have = 0;
                for (i++; i < length;) {
                    while (i < length && line[i] == ' ') i++;
                    size_t start = i;
                    while (i < length && line[i] != ' ') i++;
                    for (size_t f = 0; f < FEATURE_COUNT; f++)
                        if (word_is(line + start, i - start, features[f].name)) set |= features[f].bit;
                    for (size_t e = 0; e < sizeof extras / sizeof extras[0]; e++)
                        if (word_is(line + start, i - start, extras[e].name)) have |= extras[e].bit;
                }
                info->set &= set;
                info->extras &= have;
                info->lines++;
            }
        }
        at = end + 1;
    }
    lc_heap_free(data);
    if (info->lines == 0) {
        info->set = 0;
        info->extras = 0;
    }
    return true;
}

/* --- The set against the kernel's view --- */

static void test_features_match_cpuinfo(void) {
    probed base;
    TEST_REQUIRE(baseline(&base));
    print_set("  the set:", base.set);
    _test_print_text("  x86-64 level: ");
    lc_print_signed(TEST_FD, base.level);
    _test_print_text("\n");

    cpuinfo info;
    TEST_REQUIRE(read_cpuinfo(&info));
    if (info.lines == 0)
        TEST_SKIP("/proc/cpuinfo has no line of this arch's features: an emulator passes the host's");
    print_set("  cpuinfo:", info.set);
    /* What the set holds: what cpuinfo names, less what main took out and
     * what needs what is not there. That last also drops a feature that
     * cpuinfo names without what it needs, as Linux names f16c without
     * avx where XCR0 has no AVX state. */
    ASSERT_SET(base.set, closed(info.set & ~taken_out_in_main));
}

static void test_level_agrees_with_features(void) {
    probed base;
    TEST_REQUIRE(baseline(&base));
#if defined(__x86_64__)
    /* Whatever cpuinfo says, a level needs the set's bits of it and of
     * every level below. */
    TEST_ASSERT(base.level >= 1 && base.level <= 4);
    if (base.level >= 2)
        TEST_ASSERT_EQ(base.set & LC_CPU_X86_64_V2_FEATURES, LC_CPU_X86_64_V2_FEATURES);
    if (base.level >= 3)
        TEST_ASSERT_EQ(base.set & LC_CPU_X86_64_V3_FEATURES, LC_CPU_X86_64_V3_FEATURES);
    if (base.level >= 4)
        TEST_ASSERT_EQ(base.set & LC_CPU_X86_64_V4_FEATURES, LC_CPU_X86_64_V4_FEATURES);
    cpuinfo info;
    TEST_REQUIRE(read_cpuinfo(&info));
    if (info.lines == 0) return;
    /* And it is the highest level whose features the set has, with what
     * cpuinfo shows of the others. */
    TEST_ASSERT_EQ(base.level, level_of(base.set, info.extras));
#else
    TEST_ASSERT_EQ(base.level, 0);
#endif
}

#if defined(__x86_64__)
static uint32_t cpuid_ecx_of_leaf1(void) {
    uint32_t a = 1, b, c = 0, d;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
    return c;
}

static uint64_t read_xcr0(void) {
    uint32_t low, high;
    __asm__ volatile("xgetbv" : "=a"(low), "=d"(high) : "c"(0));
    return (uint64_t)high << 32 | low;
}
#endif

static void test_set_has_the_state_it_needs(void) {
    probed base;
    TEST_REQUIRE(baseline(&base));
    /* Each feature has what it needs, by the table. */
    ASSERT_SET(base.set, closed(base.set));
    TEST_ASSERT_EQ(base.set & ~this_arch(), (lc_cpu_feature_set)0);
#if defined(__x86_64__)
    /* And the kernel saves the registers of each, by XCR0, read here. */
    uint64_t xcr0 = (cpuid_ecx_of_leaf1() >> 27) & 1 ? read_xcr0() : 0;
    _test_print_text("  XCR0: ");
    lc_print_hex(TEST_FD, xcr0);
    _test_print_text("\n");
    if (base.set & LC_CPU_X86_AVX) TEST_ASSERT_EQ(xcr0 & 0x6, (uint64_t)0x6);
    if (base.set & LC_CPU_X86_AVX512F) TEST_ASSERT_EQ(xcr0 & 0xe6, (uint64_t)0xe6);
    if (base.set & LC_CPU_X86_AMX_TILE) TEST_ASSERT_EQ(xcr0 & 0x60000, (uint64_t)0x60000);
#endif
}

/* --- Each feature the set has runs --- */

#if defined(__x86_64__)
#define ARCH_REQ_XCOMP_PERM 0x1023   /* <asm/prctl.h> */
#define XFEATURE_XTILEDATA  18

/* Runs an instruction of `bit`; false for a feature it has none for. */
static bool run_one(lc_cpu_feature_set bit) {
    switch (bit) {
    case LC_CPU_X86_SSE3:        __asm__ volatile("haddps %%xmm0, %%xmm0" ::: "xmm0"); break;
    case LC_CPU_X86_SSSE3:       __asm__ volatile("pshufb %%xmm0, %%xmm0" ::: "xmm0"); break;
    case LC_CPU_X86_SSE4_1:      __asm__ volatile("ptest %%xmm0, %%xmm0" ::: "xmm0", "cc"); break;
    case LC_CPU_X86_SSE4_2:      __asm__ volatile("pcmpgtq %%xmm0, %%xmm0" ::: "xmm0"); break;
    case LC_CPU_X86_POPCNT:      __asm__ volatile("popcnt %%eax, %%eax" ::: "eax", "cc"); break;
    case LC_CPU_X86_AVX:         __asm__ volatile("vxorps %%ymm0, %%ymm0, %%ymm0\n\tvzeroupper" ::: "xmm0"); break;
    case LC_CPU_X86_AVX2:        __asm__ volatile("vpaddd %%ymm0, %%ymm0, %%ymm0\n\tvzeroupper" ::: "xmm0"); break;
    case LC_CPU_X86_FMA:         __asm__ volatile("vfmadd231ps %%ymm0, %%ymm0, %%ymm0\n\tvzeroupper" ::: "xmm0"); break;
    case LC_CPU_X86_F16C:        __asm__ volatile("vcvtph2ps %%xmm0, %%ymm0\n\tvzeroupper" ::: "xmm0"); break;
    case LC_CPU_X86_BMI2:        __asm__ volatile("shlx %%eax, %%eax, %%eax" ::: "eax"); break;
    case LC_CPU_X86_AVX512F:     __asm__ volatile("vpxord %%zmm0, %%zmm0, %%zmm0\n\tvzeroupper" ::: "xmm0"); break;
    case LC_CPU_X86_AVX512BW:    __asm__ volatile("vpaddb %%zmm0, %%zmm0, %%zmm0\n\tvzeroupper" ::: "xmm0"); break;
    case LC_CPU_X86_AVX512DQ:    __asm__ volatile("vandps %%zmm0, %%zmm0, %%zmm0\n\tvzeroupper" ::: "xmm0"); break;
    case LC_CPU_X86_AVX512VL:    __asm__ volatile("vpxord %%ymm0, %%ymm0, %%ymm0\n\tvzeroupper" ::: "xmm0"); break;
    case LC_CPU_X86_AVX512_VNNI: __asm__ volatile("vpdpbusd %%zmm0, %%zmm0, %%zmm0\n\tvzeroupper" ::: "xmm0"); break;
    case LC_CPU_X86_AVX512_BF16: __asm__ volatile("vdpbf16ps %%zmm0, %%zmm0, %%zmm0\n\tvzeroupper" ::: "xmm0"); break;
    case LC_CPU_X86_AVX512_FP16: __asm__ volatile("vaddph %%zmm0, %%zmm0, %%zmm0\n\tvzeroupper" ::: "xmm0"); break;
    /* {vex} vpdpbusd %ymm0, %ymm0, %ymm0: the VEX form, which GCC's asm
     * braces would take for dialects */
    case LC_CPU_X86_AVX_VNNI:    __asm__ volatile(".byte 0xc4, 0xe2, 0x7d, 0x50, 0xc0\n\tvzeroupper" ::: "xmm0"); break;
    /* The tile data needs the kernel's leave first, as <lightc/cpu.h> says. */
    case LC_CPU_X86_AMX_TILE:
        if (lc_syscall2(SYS_arch_prctl, ARCH_REQ_XCOMP_PERM, XFEATURE_XTILEDATA) != 0) return false;
        __asm__ volatile("tilerelease");
        break;
    default:
        return false;
    }
    return true;
}
/* AMX_INT8 and AMX_BF16 run only on tiles a configuration sets up, and
 * the state they need is AMX_TILE's, which runs. ERMS and FSRM make rep
 * movsb fast, which every x86_64 CPU runs. */
static const lc_cpu_feature_set not_run = LC_CPU_X86_AMX_INT8 | LC_CPU_X86_AMX_BF16 |
                                          LC_CPU_X86_ERMS | LC_CPU_X86_FSRM;
#elif defined(__aarch64__)
static bool run_one(lc_cpu_feature_set bit) {
    switch (bit) {
    case LC_CPU_AARCH64_FP:       __asm__ volatile(".inst 0x1e602800" ::: "v0"); break;  /* fadd d0, d0, d0 */
    case LC_CPU_AARCH64_ASIMD:    __asm__ volatile(".inst 0x4ea08400" ::: "v0"); break;  /* add v0.4s, v0.4s, v0.4s */
    case LC_CPU_AARCH64_FPHP:     __asm__ volatile(".inst 0x1ee02800" ::: "v0"); break;  /* fadd h0, h0, h0 */
    case LC_CPU_AARCH64_ASIMDHP:  __asm__ volatile(".inst 0x4e401400" ::: "v0"); break;  /* fadd v0.8h, v0.8h, v0.8h */
    case LC_CPU_AARCH64_ASIMDDP:  __asm__ volatile(".inst 0x4e809400" ::: "v0"); break;  /* sdot v0.4s, v0.16b, v0.16b */
    case LC_CPU_AARCH64_ASIMDFHM: __asm__ volatile(".inst 0x0e20ec00" ::: "v0"); break;  /* fmlal v0.2s, v0.2h, v0.2h */
    case LC_CPU_AARCH64_I8MM:     __asm__ volatile(".inst 0x4e80a400" ::: "v0"); break;  /* smmla v0.4s, v0.16b, v0.16b */
    case LC_CPU_AARCH64_BF16:     __asm__ volatile(".inst 0x2e40fc00" ::: "v0"); break;  /* bfdot v0.2s, v0.4h, v0.4h */
    case LC_CPU_AARCH64_SVE:      __asm__ volatile(".inst 0x0420e3e0" ::: "x0"); break;  /* cntb x0 */
    case LC_CPU_AARCH64_SVE2:     __asm__ volatile(".inst 0x04e03c00" ::: "v0"); break;  /* nbsl z0.d, z0.d, z0.d, z0.d */
    case LC_CPU_AARCH64_SME:      __asm__ volatile(".inst 0x04bf5820" ::: "x0"); break;  /* rdsvl x0, #1 */
    default:
        return false;
    }
    return true;
}
static const lc_cpu_feature_set not_run = 0;
#endif

static void test_each_feature_runs(void) {
    probed base;
    TEST_REQUIRE(baseline(&base));
    size_t ran = 0;
    for (size_t i = 0; i < FEATURE_COUNT; i++) {
        lc_cpu_feature_set bit = features[i].bit;
        if (!(base.set & bit) || (bit & not_run)) continue;
        lc_sysret pid = lc_kernel_fork();
        if (pid == 0) lc_kernel_exit(run_one(bit) ? 0 : 1);
        TEST_REQUIRE(pid > 0);
        int32_t status = -1;
        TEST_REQUIRE(lc_kernel_wait_for_child((int32_t)pid, &status, 0) == pid);
        if (status != 0) {
            _test_fail(__FILE__, __LINE__, "an instruction of a feature the set has did not run");
            _test_print_text("    ");
            _test_print_text(features[i].name);
            _test_print_text((status & 0x7f) == LC_SIGILL ? ": SIGILL\n" : ": it failed\n");
        }
        ran++;
    }
    _test_print_text("  ");
    lc_print_unsigned(TEST_FD, ran);
    _test_print_text(" features ran an instruction\n");
}

/* --- The override --- */

static void test_override_drops_each_tier(void) {
    probed base;
    TEST_REQUIRE(baseline(&base));
#if defined(__x86_64__)
    const lc_cpu_feature_set above[5] = {
        0, LC_CPU_X86_64_V2_FEATURES | LC_CPU_X86_64_V3_FEATURES | LC_CPU_X86_64_V4_FEATURES,
        LC_CPU_X86_64_V3_FEATURES | LC_CPU_X86_64_V4_FEATURES, LC_CPU_X86_64_V4_FEATURES, 0,
    };
    if (base.level <= 1) TEST_SKIP("this CPU has no level above x86-64 to take out");
    for (int level = base.level - 1; level >= 1; level--) {
        probed p;
        TEST_REQUIRE(probe(above[level], &p));
        TEST_ASSERT_EQ(p.disable_error, 0);
        TEST_ASSERT_EQ(p.level, level);
        ASSERT_SET(p.set, closed(base.set & ~above[level]));
        _test_print_text("  x86-64-v");
        lc_print_signed(TEST_FD, base.level);
        _test_print_text(" taken to v");
        lc_print_signed(TEST_FD, p.level);
        print_set(", without:", base.set & ~p.set);
    }
#else
    /* No levels: the tiers a program dispatches on, from the top down,
     * each taken out with those above it. */
    const lc_cpu_feature_set tiers[] = {
        LC_CPU_AARCH64_SME | LC_CPU_AARCH64_SVE2 | LC_CPU_AARCH64_SVE,
        LC_CPU_AARCH64_I8MM | LC_CPU_AARCH64_BF16,
        LC_CPU_AARCH64_ASIMDDP,
        LC_CPU_AARCH64_ASIMDFHM | LC_CPU_AARCH64_ASIMDHP | LC_CPU_AARCH64_FPHP,
        LC_CPU_AARCH64_ASIMD,
    };
    lc_cpu_feature_set out = 0, left = base.set;
    size_t dropped = 0;
    for (size_t t = 0; t < sizeof tiers / sizeof tiers[0]; t++) {
        out |= tiers[t];
        probed p;
        TEST_REQUIRE(probe(out, &p));
        TEST_ASSERT_EQ(p.disable_error, 0);
        TEST_ASSERT_EQ(p.level, 0);
        ASSERT_SET(p.set, closed(base.set & ~out));
        if (p.set != left) {
            dropped++;
            print_set("  a tier down, without:", base.set & ~p.set);
        }
        left = p.set;
    }
    TEST_ASSERT(dropped > 0 || (base.set & ~LC_CPU_AARCH64_FP) == 0);
#endif
}

static void test_override_takes_out_what_needs_it(void) {
    probed base;
    TEST_REQUIRE(baseline(&base));
    for (size_t i = 0; i < FEATURE_COUNT; i++) {
        lc_cpu_feature_set bit = features[i].bit;
        if (!(base.set & bit)) continue;
        probed p;
        TEST_REQUIRE(probe(bit, &p));
        TEST_ASSERT_EQ(p.disable_error, 0);
        lc_cpu_feature_set want = closed(base.set & ~bit);
        if (p.set != want) {
            _test_print_text("  taking out ");
            _test_print_text(features[i].name);
            _test_print_text(":\n");
        }
        ASSERT_SET(p.set, want);
        /* The level follows: the highest whose features are left, as no
         * override takes out what else a level needs. */
        int level = level_of(p.set, ~(uint32_t)0);
        TEST_ASSERT_EQ(p.level, level < base.level ? level : base.level);
    }
}

static void test_override_never_adds(void) {
    probed base;
    TEST_REQUIRE(baseline(&base));
    probed p;
    /* What the CPU lacks, the other arch's features among it. */
    TEST_REQUIRE(probe(LC_CPU_ALL & ~base.set, &p));
    TEST_ASSERT_EQ(p.disable_error, 0);
    ASSERT_SET(p.set, base.set);
    TEST_ASSERT_EQ(p.level, base.level);
    TEST_REQUIRE(probe(0, &p));
    ASSERT_SET(p.set, base.set);
    TEST_REQUIRE(probe(LC_CPU_ALL, &p));
    TEST_ASSERT_EQ(p.disable_error, 0);
    ASSERT_SET(p.set, (lc_cpu_feature_set)0);
#if defined(__x86_64__)
    TEST_ASSERT_EQ(p.level, 1);
#else
    TEST_ASSERT_EQ(p.level, 0);
#endif
}

/* Two calls before the first read: both count, the second takes nothing
 * back. */
static void test_override_calls_add_up(void) {
    probed base;
    TEST_REQUIRE(baseline(&base));
    lc_cpu_feature_set first = 0, second = 0;
    for (size_t i = 0; i < FEATURE_COUNT; i++) {
        if (!(base.set & features[i].bit)) continue;
        if (!first) first = features[i].bit;
        else if (!second) second = features[i].bit;
    }
    if (!second) TEST_SKIP("the set has fewer than two features to take out");
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        int32_t a = lc_cpu_features_disable(first).error;
        int32_t b = lc_cpu_features_disable(second).error;
        int32_t c = lc_cpu_features_disable(0).error;
        shared->set = lc_cpu_features();
        lc_kernel_exit(a == 0 && b == 0 && c == 0 ? 0 : 1);
    }
    TEST_REQUIRE(pid > 0);
    int32_t status = -1;
    TEST_REQUIRE(lc_kernel_wait_for_child((int32_t)pid, &status, 0) == pid);
    TEST_ASSERT_EQ(status, 0);
    ASSERT_SET(shared->set, closed(base.set & ~(first | second)));
}

/* Once read, the set is fixed: the override is refused and changes
 * nothing, and the level is fixed with it, whichever call came first. */
static void test_override_after_the_set_is_fixed_is_refused(void) {
    probed base;
    TEST_REQUIRE(baseline(&base));

    /* A child whose first read is of the level. */
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        shared->level = lc_cpu_x86_64_level();
        shared->disable_error = lc_cpu_features_disable(LC_CPU_ALL).error;
        shared->set = lc_cpu_features();
        lc_kernel_exit(0);
    }
    TEST_REQUIRE(pid > 0);
    int32_t status = -1;
    TEST_REQUIRE(lc_kernel_wait_for_child((int32_t)pid, &status, 0) == pid);
    TEST_ASSERT_EQ(status, 0);
    TEST_ASSERT_EQ(shared->level, base.level);
    TEST_ASSERT_EQ(shared->disable_error, LC_ERR_BUSY);
    ASSERT_SET(shared->set, base.set);

    /* And this process, whose first read is of the set. */
    lc_cpu_feature_set set = lc_cpu_features();
    ASSERT_SET(set, base.set);
    TEST_ASSERT_EQ(lc_cpu_features_disable(set).error, LC_ERR_BUSY);
    TEST_ASSERT_EQ(lc_cpu_features_disable(0).error, LC_ERR_BUSY);
    ASSERT_SET(lc_cpu_features(), base.set);
    TEST_ASSERT_EQ(lc_cpu_x86_64_level(), base.level);
}

static void test_override_refuses_bits_outside_all(void) {
    probed base;
    TEST_REQUIRE(baseline(&base));
    TEST_ASSERT_EQ(lc_cpu_features_disable(UINT64_C(1) << 63).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_cpu_features_disable(LC_CPU_ALL | UINT64_C(1) << 31).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_cpu_features_disable(~LC_CPU_ALL).error, LC_ERR_INVAL);
    /* None of them took anything out. */
    ASSERT_SET(lc_cpu_features(), base.set);
    TEST_ASSERT_EQ(lc_cpu_x86_64_level(), base.level);
}

/* --- Every reader gets the same set --- */

#define READERS    4
#define RACE_ROUNDS 40

typedef struct {
    _Atomic(int32_t)   go;
    _Atomic(int32_t)   ready;
    lc_cpu_feature_set out;
    int32_t            disable_error;
    lc_cpu_feature_set read[READERS];
    int32_t            level[READERS];
} race;

typedef struct {
    race *race;
    int   index;
} racer;

/* Says the thread is there, and waits for the others. */
static void wait_for_go(race *r) {
    atomic_fetch_add_explicit(&r->ready, 1, memory_order_acq_rel);
    while (!atomic_load_explicit(&r->go, memory_order_acquire)) {}
}

static int32_t race_reader(void *arg) {
    racer *me = arg;
    wait_for_go(me->race);
    me->race->read[me->index] = lc_cpu_features();
    me->race->level[me->index] = lc_cpu_x86_64_level();
    return 0;
}

static int32_t race_disabler(void *arg) {
    racer *me = arg;
    wait_for_go(me->race);
    me->race->disable_error = lc_cpu_features_disable(me->race->out).error;
    return 0;
}

/* Threads read the set for the first time at once, while another takes a
 * feature out: they agree, and the set is without it exactly when the
 * override was in time. Each round runs in a child of its own, whose set
 * is not fixed yet. */
static void test_threads_agree_on_the_first_read(void) {
    probed base;
    TEST_REQUIRE(baseline(&base));
    lc_cpu_feature_set out = 0;
    for (size_t i = 0; i < FEATURE_COUNT && !out; i++)
        if (base.set & features[i].bit) out = features[i].bit;
    lc_cpu_feature_set without = closed(base.set & ~out);
    size_t in_time = 0, late = 0, wrong = 0;
    for (int round = 0; round < RACE_ROUNDS; round++) {
        lc_sysret pid = lc_kernel_fork();
        if (pid == 0) {
            race *r = (race *)shared;
            lc_bytes_fill(r, 0, sizeof *r);
            r->out = out;
            r->disable_error = -1;
            lc_thread threads[READERS + 1];
            racer racers[READERS + 1];
            for (int t = 0; t <= READERS; t++) racers[t] = (racer){ r, t };
            for (int t = 0; t < READERS; t++)
                if (lc_thread_create(&threads[t], race_reader, &racers[t]).error) lc_kernel_exit(3);
            if (lc_thread_create(&threads[READERS], race_disabler, &racers[READERS]).error)
                lc_kernel_exit(3);
            /* Every thread is there before any reads: the first read is
             * one they race for. */
            while (atomic_load_explicit(&r->ready, memory_order_acquire) < READERS + 1) {}
            atomic_store_explicit(&r->go, 1, memory_order_release);
            for (int t = 0; t <= READERS; t++) lc_thread_join(&threads[t]);
            for (int t = 1; t < READERS; t++)
                if (r->read[t] != r->read[0] || r->level[t] != r->level[0]) lc_kernel_exit(4);
            if (r->disable_error == 0 && r->read[0] == without) lc_kernel_exit(0);
            if (r->disable_error == LC_ERR_BUSY && r->read[0] == base.set) lc_kernel_exit(1);
            lc_kernel_exit(5);
        }
        TEST_REQUIRE(pid > 0);
        int32_t status = -1;
        TEST_REQUIRE(lc_kernel_wait_for_child((int32_t)pid, &status, 0) == pid);
        if (status == 0) in_time++;
        else if (status == 1 << 8) late++;
        else {
            wrong++;
            _test_print_text("  a round ended with wait status ");
            lc_print_signed(TEST_FD, status);
            _test_print_text("\n");
        }
    }
    _test_print_text("  override in time in ");
    lc_print_unsigned(TEST_FD, in_time);
    _test_print_text(" rounds, late in ");
    lc_print_unsigned(TEST_FD, late);
    _test_print_text("\n");
    TEST_ASSERT_EQ(wrong, (size_t)0);
}

static void test_fork_child_gets_the_same_set(void) {
    probed base;
    TEST_REQUIRE(baseline(&base));
    lc_cpu_feature_set out = 0;
    for (size_t i = 0; i < FEATURE_COUNT && !out; i++)
        if (base.set & features[i].bit) out = features[i].bit;
    /* Taken out before a fork: the child fixes the set without it. */
    TEST_REQUIRE_OK(lc_cpu_features_disable(out));
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        shared->set = lc_cpu_features();
        lc_kernel_exit(0);
    }
    TEST_REQUIRE(pid > 0);
    int32_t status = -1;
    TEST_REQUIRE(lc_kernel_wait_for_child((int32_t)pid, &status, 0) == pid);
    lc_cpu_feature_set without = closed(base.set & ~out);
    ASSERT_SET(shared->set, without);
    /* Fixed before a fork: the child has it fixed, and its override is
     * refused. */
    ASSERT_SET(lc_cpu_features(), without);
    pid = lc_kernel_fork();
    if (pid == 0) {
        shared->disable_error = lc_cpu_features_disable(LC_CPU_ALL).error;
        shared->set = lc_cpu_features();
        lc_kernel_exit(0);
    }
    TEST_REQUIRE(pid > 0);
    TEST_REQUIRE(lc_kernel_wait_for_child((int32_t)pid, &status, 0) == pid);
    TEST_ASSERT_EQ(shared->disable_error, LC_ERR_BUSY);
    ASSERT_SET(shared->set, without);
}

/* The child of a raw clone has no thread pointer of lightc's: a child
 * whose thread pointer points at a page that holds no control block, but
 * on x86_64 the stack protector's canary (tests/thread_pointer_guard.h),
 * fixes the set, with no system call but its exit. */
static void test_child_without_thread_pointer_fixes_the_set(void) {
    probed base;
    TEST_REQUIRE(baseline(&base));
    void *guard = thread_pointer_guard();
    TEST_REQUIRE(guard != NULL);
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
#if defined(__x86_64__)
        if (lc_syscall2(SYS_arch_prctl, ARCH_SET_FS, (int64_t)(uintptr_t)guard) != 0) lc_kernel_exit(3);
#else
        __asm__ volatile("msr tpidr_el0, %0" :: "r"(guard));
#endif
        shared->set = lc_cpu_features();
        shared->level = lc_cpu_x86_64_level();
        shared->disable_error = lc_cpu_features_disable(0).error;
        lc_kernel_exit(0);
    }
    TEST_REQUIRE(pid > 0);
    int32_t status = -1;
    TEST_REQUIRE(lc_kernel_wait_for_child((int32_t)pid, &status, 0) == pid);
    TEST_ASSERT_EQ(status, 0);
    ASSERT_SET(shared->set, base.set);
    TEST_ASSERT_EQ(shared->level, base.level);
    TEST_ASSERT_EQ(shared->disable_error, LC_ERR_BUSY);
}

static int clone_vm_child(void *arg) {
    volatile lc_cpu_feature_set *set = arg;
    *set = lc_cpu_features();
    return 0;
}

/* A CLONE_VM child shares the word: its first read fixes the set for its
 * parent too. */
static void test_clone_vm_child_fixes_the_set_for_its_parent(void) {
    probed base;
    TEST_REQUIRE(baseline(&base));
    static uint8_t stack[16384];
    volatile lc_cpu_feature_set set = ~(lc_cpu_feature_set)0;
    lc_sysret pid = lc_kernel_clone(CLONE_VM | CLONE_VFORK | SIGCHLD, stack + sizeof stack,
                                    clone_vm_child, (void *)&set);
    TEST_REQUIRE(pid > 0);
    int32_t status = -1;
    TEST_REQUIRE(lc_kernel_wait_for_child((int32_t)pid, &status, 0) == pid);
    TEST_ASSERT_EQ(status, 0);
    if (set == ~(lc_cpu_feature_set)0)
        TEST_SKIP("the CLONE_VM child shares no memory: qemu-user makes CLONE_VFORK a fork");
    ASSERT_SET(set, base.set);
    TEST_ASSERT_EQ(lc_cpu_features_disable(0).error, LC_ERR_BUSY);
    ASSERT_SET(lc_cpu_features(), base.set);
}

static volatile lc_cpu_feature_set handler_set;
static volatile int32_t handler_level = -1;

static void read_in_handler(int signo) {
    (void)signo;
    handler_set = lc_cpu_features();
    handler_level = lc_cpu_x86_64_level();
}

/* A signal handler can make the first read, and the rest of the process
 * then reads what it fixed. */
static void test_signal_handler_fixes_the_set(void) {
    probed base;
    TEST_REQUIRE(baseline(&base));
    TEST_REQUIRE_OK(lc_signal_handle(LC_SIGUSR1, read_in_handler));
    TEST_REQUIRE(lc_kernel_send_signal(lc_kernel_get_process_id(), LC_SIGUSR1) == 0);
    TEST_REQUIRE(handler_level >= 0);
    ASSERT_SET(handler_set, base.set);
    TEST_ASSERT_EQ(handler_level, base.level);
    TEST_ASSERT_EQ(lc_cpu_features_disable(0).error, LC_ERR_BUSY);
    ASSERT_SET(lc_cpu_features(), base.set);
}

/* --- The CPUs a thread may run on: lc_cpu_count_available and the
 * affinity system calls --- */

/* A mask of 8192 CPUs, the size lc_cpu_count_available passes first. */
#define MASK_WORDS 128
#define MASK_CPUS  (MASK_WORDS * 64)

typedef struct {
    uint64_t word[MASK_WORDS];
} cpu_mask;

static void mask_add(cpu_mask *m, uint32_t cpu) {
    m->word[cpu / 64] |= UINT64_C(1) << (cpu % 64);
}

static bool mask_has(const cpu_mask *m, uint32_t cpu) {
    return (m->word[cpu / 64] >> (cpu % 64)) & 1;
}

/* The CPUs of m, counted one bit at a time, not as lightc counts them. */
static int64_t mask_count(const cpu_mask *m) {
    int64_t n = 0;
    for (size_t i = 0; i < MASK_WORDS; i++)
        for (uint64_t w = m->word[i]; w != 0; w &= w - 1) n++;
    return n;
}

static bool mask_equal(const cpu_mask *a, const cpu_mask *b) {
    return lc_bytes_compare(a, b, sizeof *a) == 0;
}

/* CPU n of m, counting from 0 in the order of their numbers, or -1. */
static int32_t mask_nth(const cpu_mask *m, int64_t n) {
    for (uint32_t cpu = 0; cpu < MASK_CPUS; cpu++)
        if (mask_has(m, cpu) && n-- == 0) return (int32_t)cpu;
    return -1;
}

/* Prints the CPUs of m as a list, as "0,2,4-7". */
static void print_mask(const char *label, const cpu_mask *m) {
    _test_print_text(label);
    bool first = true;
    for (uint32_t cpu = 0; cpu < MASK_CPUS; cpu++) {
        if (!mask_has(m, cpu)) continue;
        uint32_t last = cpu;
        while (last + 1 < MASK_CPUS && mask_has(m, last + 1)) last++;
        _test_print_text(first ? " " : ",");
        lc_print_unsigned(TEST_FD, cpu);
        if (last > cpu) {
            _test_print_text("-");
            lc_print_unsigned(TEST_FD, last);
        }
        first = false;
        cpu = last;
    }
    _test_print_text(first ? " none\n" : "\n");
}

static int hex_value(uint8_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

/* Reads the Cpus_allowed line of a status file of /proc, as
 * "Cpus_allowed:\t00000000,000000ff": the mask in hex, with a comma
 * between groups of 32 CPUs, the highest first. False if there is no such
 * line, or the mask has a CPU past MASK_CPUS. */
static bool read_cpus_allowed(const char *path, cpu_mask *m) {
    uint8_t *data = NULL;
    size_t size = 0;
    if (lc_file_read_all(path, &data, &size).error) return false;
    lc_bytes_fill(m, 0, sizeof *m);
    static const char key[] = "Cpus_allowed:";
    const size_t k = sizeof key - 1;
    bool found = false, fits = true;
    for (size_t at = 0; at < size && !found;) {
        size_t end = at;
        while (end < size && data[end] != '\n') end++;
        if (end - at > k && lc_bytes_compare(data + at, key, k) == 0) {
            found = true;
            /* Digit d from the end holds CPUs 4d to 4d + 3; the commas and
             * the tab are no digits. */
            uint32_t d = 0;
            for (size_t i = end; i > at + k; i--) {
                int v = hex_value(data[i - 1]);
                if (v < 0) continue;
                for (uint32_t b = 0; b < 4; b++) {
                    if (!((v >> b) & 1)) continue;
                    if (4 * d + b < MASK_CPUS) mask_add(m, 4 * d + b);
                    else fits = false;
                }
                d++;
            }
        }
        at = end + 1;
    }
    lc_heap_free(data);
    return found && fits;
}

/* Reads a number of a CPU list at *i: false if there is none. */
static bool list_number(const uint8_t *data, size_t size, size_t *i, uint32_t *n) {
    size_t start = *i;
    *n = 0;
    while (*i < size && data[*i] >= '0' && data[*i] <= '9' && *n < MASK_CPUS)
        *n = *n * 10 + (uint32_t)(data[(*i)++] - '0');
    return *i > start;
}

/* Reads a list of CPUs, as /sys/devices/system/cpu/online and possible
 * give one: "0-3,5". False if it cannot, or a CPU is past MASK_CPUS. */
static bool read_cpu_list(const char *path, cpu_mask *m) {
    uint8_t *data = NULL;
    size_t size = 0;
    if (lc_file_read_all(path, &data, &size).error) return false;
    lc_bytes_fill(m, 0, sizeof *m);
    bool ok = size > 0;
    for (size_t i = 0; ok && i < size && data[i] != '\n';) {
        uint32_t first, last;
        ok = list_number(data, size, &i, &first);
        last = first;
        if (ok && i < size && data[i] == '-') {
            i++;
            ok = list_number(data, size, &i, &last);
        }
        ok = ok && first <= last && last < MASK_CPUS;
        for (uint32_t cpu = first; ok && cpu <= last; cpu++) mask_add(m, cpu);
        if (ok && i < size && data[i] == ',') i++;
    }
    lc_heap_free(data);
    return ok;
}

static const char online_path[] = "/sys/devices/system/cpu/online";

/* What sched_getaffinity gives the thread whose status file this is: the
 * CPUs of its Cpus_allowed that are online. Where /sys cannot be read,
 * every CPU is taken to be online. */
static bool expected_cpus(const char *status, cpu_mask *m) {
    if (!read_cpus_allowed(status, m)) return false;
    cpu_mask online;
    if (read_cpu_list(online_path, &online))
        for (size_t i = 0; i < MASK_WORDS; i++) m->word[i] &= online.word[i];
    return true;
}

/* The calling thread's mask, by the wrapper; the words past those the
 * kernel wrote are 0. */
static bool affinity(cpu_mask *m) {
    lc_bytes_fill(m, 0, sizeof *m);
    return lc_kernel_sched_getaffinity(0, sizeof m->word, m->word) > 0;
}

static lc_sysret pin(const cpu_mask *m) {
    return lc_kernel_sched_setaffinity(0, sizeof m->word, m->word);
}

/* The count is the bits of Cpus_allowed, of the CPUs that are online:
 * under taskset -c 0,2, 2. */
static void test_count_is_the_bits_of_cpus_allowed(void) {
    lc_result count = lc_cpu_count_available();
    TEST_REQUIRE_OK(count);
    _test_print_text("  lc_cpu_count_available: ");
    lc_print_signed(TEST_FD, count.value);
    _test_print_text("\n");
    cpu_mask allowed, online, want;
    TEST_REQUIRE(read_cpus_allowed("/proc/self/status", &allowed));
    print_mask("  Cpus_allowed:", &allowed);
    TEST_REQUIRE(expected_cpus("/proc/self/status", &want));
    if (read_cpu_list(online_path, &online)) print_mask("  online:", &online);
    else _test_print_text("  online: /sys/devices/system/cpu/online cannot be read, so every CPU counts\n");
    TEST_ASSERT_EQ(count.value, mask_count(&want));
    TEST_ASSERT(count.value >= 1);
    /* And it counts what the wrapper gives. */
    cpu_mask got;
    TEST_REQUIRE(affinity(&got));
    TEST_ASSERT(mask_equal(&got, &want));
}

/* lc_kernel_sched_getaffinity writes whole words, as many as the kernel's
 * masks take, and leaves the rest; it refuses a mask with fewer bits than
 * nr_cpu_ids, or of a size that is no multiple of 8, and one it cannot
 * write. */
static void test_getaffinity_writes_the_kernels_words(void) {
    cpu_mask m;
    lc_bytes_fill(&m, 0xa5, sizeof m);
    lc_sysret wrote = lc_kernel_sched_getaffinity(0, sizeof m.word, m.word);
    _test_print_text("  sched_getaffinity wrote ");
    lc_print_signed(TEST_FD, wrote);
    _test_print_text(" of 1024 bytes\n");
    TEST_REQUIRE(wrote > 0);
    TEST_ASSERT_EQ(wrote % 8, (lc_sysret)0);
    TEST_REQUIRE(wrote <= (lc_sysret)sizeof m.word);
    bool untouched = true;
    for (size_t i = (size_t)wrote; i < sizeof m.word; i++)
        untouched = untouched && ((const uint8_t *)m.word)[i] == 0xa5;
    TEST_ASSERT(untouched);
    for (size_t i = (size_t)wrote / 8; i < MASK_WORDS; i++) m.word[i] = 0;
    cpu_mask want;
    TEST_REQUIRE(expected_cpus("/proc/self/status", &want));
    TEST_ASSERT(mask_equal(&m, &want));

    /* nr_cpu_ids is one more than the last CPU of possible. The smallest
     * mask the kernel takes is the words that hold that many bits. */
    cpu_mask possible;
    if (read_cpu_list("/sys/devices/system/cpu/possible", &possible)) {
        uint32_t nr_cpu_ids = 0;
        for (uint32_t cpu = 0; cpu < MASK_CPUS; cpu++)
            if (mask_has(&possible, cpu)) nr_cpu_ids = cpu + 1;
        uint32_t fits = (nr_cpu_ids + 63) / 64 * 8;
        _test_print_text("  nr_cpu_ids ");
        lc_print_unsigned(TEST_FD, nr_cpu_ids);
        _test_print_text(": a mask of ");
        lc_print_unsigned(TEST_FD, fits);
        _test_print_text(" bytes is taken, and one of ");
        lc_print_unsigned(TEST_FD, fits - 8);
        _test_print_text(" refused\n");
        TEST_ASSERT(lc_kernel_sched_getaffinity(0, fits, m.word) > 0);
        TEST_ASSERT_EQ(lc_kernel_sched_getaffinity(0, fits - 8, m.word), -(lc_sysret)LC_ERR_INVAL);
    }
    TEST_ASSERT_EQ(lc_kernel_sched_getaffinity(0, 0, m.word), -(lc_sysret)LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_kernel_sched_getaffinity(0, sizeof m.word - 4, m.word), -(lc_sysret)LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_kernel_sched_getaffinity(0, sizeof m.word, NULL), -(lc_sysret)LC_ERR_FAULT);
}

/* The Done when of N.11, in the test's own process, which TEST_RUN forked:
 * set to two CPUs, as taskset -c 0,2 sets it, the mask counts 2, and the
 * kernel's Cpus_allowed shows those two. A process made after starts with
 * the two. Then one CPU counts 1, and the whole mask again its count. */
static void test_count_follows_the_affinity_mask(void) {
    cpu_mask allowed;
    TEST_REQUIRE(affinity(&allowed));
    int64_t n = mask_count(&allowed);
    TEST_REQUIRE(n >= 1);
    /* The first and the third CPU it may use, or the last when it may use
     * fewer than three: CPUs 0 and 2 when it may use them all. */
    int32_t a = mask_nth(&allowed, 0), b = mask_nth(&allowed, n >= 3 ? 2 : n - 1);
    cpu_mask two;
    lc_bytes_fill(&two, 0, sizeof two);
    mask_add(&two, (uint32_t)a);
    mask_add(&two, (uint32_t)b);
    TEST_REQUIRE_EQ(pin(&two), (lc_sysret)0);
    lc_result count = lc_cpu_count_available();
    TEST_REQUIRE_OK(count);
    _test_print_text("  of");
    print_mask("", &allowed);
    print_mask("  set to", &two);
    _test_print_text("  lc_cpu_count_available: ");
    lc_print_signed(TEST_FD, count.value);
    _test_print_text("\n");
    TEST_ASSERT_EQ(count.value, mask_count(&two));
    if (n >= 3) TEST_ASSERT_EQ(count.value, (int64_t)2);
    else _test_print_text("  fewer than 3 CPUs to choose from: the two are all of them\n");
    cpu_mask got, status;
    TEST_REQUIRE(affinity(&got));
    TEST_ASSERT(mask_equal(&got, &two));
    TEST_REQUIRE(read_cpus_allowed("/proc/self/status", &status));
    TEST_ASSERT(mask_equal(&status, &two));

    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        lc_result inherited = lc_cpu_count_available();
        lc_kernel_exit(inherited.error ? 255 : (int32_t)inherited.value);
    }
    TEST_REQUIRE(pid > 0);
    int32_t status_code = -1;
    TEST_REQUIRE_EQ(lc_kernel_wait_for_child((int32_t)pid, &status_code, 0), pid);
    TEST_ASSERT_EQ(status_code, (int32_t)count.value << 8);

    cpu_mask one;
    lc_bytes_fill(&one, 0, sizeof one);
    mask_add(&one, (uint32_t)b);
    TEST_REQUIRE_EQ(pin(&one), (lc_sysret)0);
    count = lc_cpu_count_available();
    TEST_REQUIRE_OK(count);
    TEST_ASSERT_EQ(count.value, (int64_t)1);

    TEST_REQUIRE_EQ(pin(&allowed), (lc_sysret)0);
    count = lc_cpu_count_available();
    TEST_REQUIRE_OK(count);
    TEST_ASSERT_EQ(count.value, n);
}

/* Pinned to each CPU it may use in turn, the thread runs there, as
 * lc_kernel_getcpu tells, at once: the call returns on a CPU of the new
 * mask. */
static void test_getcpu_gives_the_cpu_it_is_pinned_to(void) {
    cpu_mask allowed;
    TEST_REQUIRE(affinity(&allowed));
    int64_t n = mask_count(&allowed);
    for (int64_t i = 0; i < n; i++) {
        int32_t want = mask_nth(&allowed, i);
        cpu_mask one;
        lc_bytes_fill(&one, 0, sizeof one);
        mask_add(&one, (uint32_t)want);
        TEST_REQUIRE_EQ(pin(&one), (lc_sysret)0);
        uint32_t cpu = UINT32_MAX, node = UINT32_MAX;
        TEST_REQUIRE_EQ(lc_kernel_getcpu(&cpu, &node, NULL), (lc_sysret)0);
        TEST_ASSERT_EQ(cpu, (uint32_t)want);
        TEST_ASSERT_NEQ(node, UINT32_MAX);
    }
    _test_print_text("  getcpu gave each of the ");
    lc_print_signed(TEST_FD, n);
    _test_print_text(" CPUs the thread was pinned to\n");
    TEST_ASSERT_EQ(lc_kernel_getcpu(NULL, NULL, NULL), (lc_sysret)0);
    void *guard = lc_kernel_map_memory(NULL, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    TEST_REQUIRE(guard != MAP_FAILED);
    TEST_ASSERT_EQ(lc_kernel_getcpu(guard, NULL, NULL), -(lc_sysret)LC_ERR_FAULT);
    TEST_ASSERT_EQ(lc_kernel_getcpu(NULL, guard, NULL), -(lc_sysret)LC_ERR_FAULT);
}

/* lc_kernel_sched_setaffinity refuses a mask with no CPU the thread may
 * use, and one it cannot read, and changes nothing then. It takes a short
 * mask with the bits past it as 0, and ignores the bits of a long one past
 * the kernel's own masks. */
static void test_setaffinity_refusals_and_sizes(void) {
    cpu_mask before, after;
    TEST_REQUIRE(affinity(&before));
    cpu_mask none;
    lc_bytes_fill(&none, 0, sizeof none);
    TEST_ASSERT_EQ(pin(&none), -(lc_sysret)LC_ERR_INVAL);
    cpu_mask past = none;
    mask_add(&past, MASK_CPUS - 1);   /* past every CPU of any kernel of today */
    TEST_ASSERT_EQ(pin(&past), -(lc_sysret)LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_kernel_sched_setaffinity(0, 8, NULL), -(lc_sysret)LC_ERR_FAULT);
    TEST_REQUIRE(affinity(&after));
    TEST_ASSERT(mask_equal(&after, &before));

    /* Only the words up to the first CPU it may use. */
    int32_t first = mask_nth(&before, 0);
    cpu_mask want = none;
    mask_add(&want, (uint32_t)first);
    uint32_t words = (uint32_t)first / 64 + 1;
    TEST_ASSERT_EQ(lc_kernel_sched_setaffinity(0, words * 8, want.word), (lc_sysret)0);
    TEST_REQUIRE(affinity(&after));
    TEST_ASSERT(mask_equal(&after, &want));

    static uint64_t longer[4 * MASK_WORDS];   /* 32768 CPUs */
    longer[first / 64] = UINT64_C(1) << (first % 64);
    longer[4 * MASK_WORDS - 1] = UINT64_C(1) << 63;
    TEST_ASSERT_EQ(pin(&before), (lc_sysret)0);
    TEST_ASSERT_EQ(lc_kernel_sched_setaffinity(0, sizeof longer, longer), (lc_sysret)0);
    TEST_REQUIRE(affinity(&after));
    TEST_ASSERT(mask_equal(&after, &want));
}

/* Another thread's mask, by its id: a child pins itself, then tells the
 * test, which reads the child's mask, sets another and reads it back. */
static void test_affinity_of_another_thread(void) {
    cpu_mask allowed;
    TEST_REQUIRE(affinity(&allowed));
    int64_t n = mask_count(&allowed);
    int32_t a = mask_nth(&allowed, 0), b = mask_nth(&allowed, n - 1);
    int32_t up[2], down[2];
    TEST_REQUIRE_EQ(lc_kernel_create_pipe(up, O_CLOEXEC), (lc_sysret)0);
    TEST_REQUIRE_EQ(lc_kernel_create_pipe(down, O_CLOEXEC), (lc_sysret)0);
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        (void)lc_kernel_close_file(up[0]);
        (void)lc_kernel_close_file(down[1]);
        cpu_mask one;
        lc_bytes_fill(&one, 0, sizeof one);
        mask_add(&one, (uint32_t)a);
        char pinned = pin(&one) == 0 ? 'y' : 'n';
        (void)lc_kernel_write_bytes(up[1], &pinned, 1);
        char end;
        (void)lc_kernel_read_bytes(down[0], &end, 1);   /* until the test closes its end */
        lc_kernel_exit(0);
    }
    TEST_REQUIRE(pid > 0);
    (void)lc_kernel_close_file(up[1]);
    (void)lc_kernel_close_file(down[0]);
    char pinned = 0;
    TEST_ASSERT_EQ(lc_kernel_read_bytes(up[0], &pinned, 1), (lc_sysret)1);
    TEST_ASSERT_EQ(pinned, 'y');

    cpu_mask got, want;
    lc_bytes_fill(&want, 0, sizeof want);
    mask_add(&want, (uint32_t)a);
    lc_bytes_fill(&got, 0, sizeof got);
    TEST_ASSERT(lc_kernel_sched_getaffinity((int32_t)pid, sizeof got.word, got.word) > 0);
    TEST_ASSERT(mask_equal(&got, &want));
    lc_bytes_fill(&want, 0, sizeof want);
    mask_add(&want, (uint32_t)b);
    TEST_ASSERT_EQ(lc_kernel_sched_setaffinity((int32_t)pid, sizeof want.word, want.word), (lc_sysret)0);
    lc_bytes_fill(&got, 0, sizeof got);
    TEST_ASSERT(lc_kernel_sched_getaffinity((int32_t)pid, sizeof got.word, got.word) > 0);
    TEST_ASSERT(mask_equal(&got, &want));
    /* No thread has the id 2^31 - 1: pid_max is at most 2^22. */
    TEST_ASSERT_EQ(lc_kernel_sched_getaffinity(INT32_MAX, sizeof got.word, got.word), -(lc_sysret)LC_ERR_SRCH);
    TEST_ASSERT_EQ(lc_kernel_sched_setaffinity(INT32_MAX, sizeof want.word, want.word), -(lc_sysret)LC_ERR_SRCH);

    (void)lc_kernel_close_file(down[1]);
    int32_t status = -1;
    TEST_REQUIRE_EQ(lc_kernel_wait_for_child((int32_t)pid, &status, 0), pid);
    TEST_ASSERT_EQ(status, 0);
}

typedef struct {
    int32_t   cpu;
    lc_sysret pinned;
    lc_result count;
} pinned_thread;

static int32_t pin_and_count(void *arg) {
    pinned_thread *t = arg;
    cpu_mask one;
    lc_bytes_fill(&one, 0, sizeof one);
    mask_add(&one, (uint32_t)t->cpu);
    t->pinned = pin(&one);
    t->count = lc_cpu_count_available();
    return 0;
}

/* The count is the calling thread's: a thread that pins itself to one CPU
 * counts 1, and the thread that made it still counts what it did. */
static void test_count_is_the_calling_threads(void) {
    lc_result before = lc_cpu_count_available();
    TEST_REQUIRE_OK(before);
    cpu_mask allowed;
    TEST_REQUIRE(affinity(&allowed));
    pinned_thread t = { mask_nth(&allowed, 0), -1, { 0, -1 } };
    lc_thread thread;
    TEST_REQUIRE_OK(lc_thread_create(&thread, pin_and_count, &t));
    lc_thread_join(&thread);
    TEST_ASSERT_EQ(t.pinned, (lc_sysret)0);
    TEST_ASSERT_OK(t.count);
    TEST_ASSERT_EQ(t.count.value, (int64_t)1);
    lc_result after = lc_cpu_count_available();
    TEST_REQUIRE_OK(after);
    TEST_ASSERT_EQ(after.value, before.value);
}

/* --- Under a seccomp filter that refuses sched_getaffinity ---
 *
 * A filter stands in for a kernel that refuses a mask as too small, which
 * one whose nr_cpu_ids is above 8192 does, and for a sandbox that refuses
 * the call: in a child forked for it, it answers sched_getaffinity with an
 * errno when its size is below a threshold, answers mmap as each test
 * asks, allows munmap, exit and exit_group, and kills the process on any
 * other call. qemu-user runs no guest's seccomp filter, so there these
 * tests skip, as ci/qemu-skips.txt counts. */

#define SECCOMP_SET_MODE_FILTER  1
#define SECCOMP_RET_KILL_PROCESS 0x80000000u
#define SECCOMP_RET_ERRNO        0x00050000u
#define SECCOMP_RET_ALLOW        0x7fff0000u
#define BPF_LD_W_ABS             0x20    /* BPF_LD | BPF_W | BPF_ABS */
#define BPF_JEQ_K                0x15    /* BPF_JMP | BPF_JEQ | BPF_K */
#define BPF_JGE_K                0x35    /* BPF_JMP | BPF_JGE | BPF_K */
#define BPF_RET_K                0x06    /* BPF_RET | BPF_K */
#define ITIMER_REAL              0
/* struct seccomp_data: nr at 0, arch at 4, and args[1], the size, at 24,
 * its low 32 bits on both arches, which are little-endian. */
#define SECCOMP_DATA_SIZE_ARG    24

#if defined(__x86_64__)
#define AUDIT_ARCH_THIS 0xc000003eu
#elif defined(__aarch64__)
#define AUDIT_ARCH_THIS 0xc00000b7u
#endif

/* struct sock_filter and struct sock_fprog */
typedef struct {
    uint16_t code;
    uint8_t  jt;
    uint8_t  jf;
    uint32_t k;
} bpf_insn;

typedef struct {
    uint16_t        length;
    const bpf_insn *filter;
} bpf_program;

/* What the filter does, and what the child under it found, on the page the
 * suite's children share. */
typedef struct {
    uint32_t  below;          /* sched_getaffinity of a size below this... */
    uint32_t  refusal;        /* ...gets this errno */
    uint32_t  mmap_action;    /* the filter's answer to mmap */
    int32_t   filtered;       /* the filter is in place */
    lc_result count;
} filtered_count;

static void count_under_filter(void) {
    filtered_count *f = (filtered_count *)shared;
    const bpf_insn filter[] = {
        { BPF_LD_W_ABS, 0, 0, 4 },
        { BPF_JEQ_K, 1, 0, AUDIT_ARCH_THIS },
        { BPF_RET_K, 0, 0, SECCOMP_RET_KILL_PROCESS },
        { BPF_LD_W_ABS, 0, 0, 0 },
        { BPF_JEQ_K, 0, 4, (uint32_t)SYS_sched_getaffinity },
        { BPF_LD_W_ABS, 0, 0, SECCOMP_DATA_SIZE_ARG },
        { BPF_JGE_K, 1, 0, f->below },
        { BPF_RET_K, 0, 0, SECCOMP_RET_ERRNO | f->refusal },
        { BPF_RET_K, 0, 0, SECCOMP_RET_ALLOW },
        { BPF_JEQ_K, 0, 1, (uint32_t)SYS_mmap },
        { BPF_RET_K, 0, 0, f->mmap_action },
        { BPF_JEQ_K, 0, 1, (uint32_t)SYS_munmap },
        { BPF_RET_K, 0, 0, SECCOMP_RET_ALLOW },
        { BPF_JEQ_K, 0, 1, (uint32_t)SYS_exit_group },
        { BPF_RET_K, 0, 0, SECCOMP_RET_ALLOW },
        { BPF_JEQ_K, 0, 1, (uint32_t)SYS_exit },
        { BPF_RET_K, 0, 0, SECCOMP_RET_ALLOW },
        { BPF_RET_K, 0, 0, SECCOMP_RET_KILL_PROCESS },
    };
    bpf_program program = { (uint16_t)(sizeof filter / sizeof filter[0]), filter };
    if (lc_kernel_prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) lc_kernel_exit(3);
    if (lc_kernel_seccomp(SECCOMP_SET_MODE_FILTER, 0, &program) != 0) lc_kernel_exit(3);
    f->filtered = 1;
    f->count = lc_cpu_count_available();
}

/* Runs body() in a forked child, under a watchdog of 5 s. Returns the
 * child's exit status, or 128 plus the signal that killed it: 159 is
 * SIGSYS, from a filter, and 142 the watchdog's SIGALRM. */
static int32_t in_child(void (*body)(void)) {
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        int64_t watchdog[4] = { 0, 0, 5, 0 };   /* struct itimerval, once */
        (void)lc_syscall3(SYS_setitimer, ITIMER_REAL, (int64_t)watchdog, 0);
        body();
        lc_kernel_exit(0);
    }
    if (pid < 0) return -1;
    int32_t status = 0;
    (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
    return (status & 0x7f) ? 128 + (status & 0x7f) : (status >> 8) & 0xff;
}

/* Exits 0 if it installs a filter that allows every call of this arch. */
static void install_allow_all(void) {
    static const bpf_insn allow_all[4] = {
        { BPF_LD_W_ABS, 0, 0, 4 },
        { BPF_JEQ_K, 1, 0, AUDIT_ARCH_THIS },
        { BPF_RET_K, 0, 0, SECCOMP_RET_KILL_PROCESS },
        { BPF_RET_K, 0, 0, SECCOMP_RET_ALLOW },
    };
    bpf_program all = { 4, allow_all };
    (void)lc_kernel_prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
    lc_kernel_exit(lc_kernel_seccomp(SECCOMP_SET_MODE_FILTER, 0, &all) == 0 ? 0 : 1);
}

/* Does a seccomp filter work here? An emulator that refuses the filter,
 * or hands it to its host process, makes the child exit 1 or die. */
static bool seccomp_works(void) {
    return in_child(install_allow_all) == 0;
}

/* lc_cpu_count_available's result under a filter that answers a
 * sched_getaffinity of fewer than `below` bytes with `refusal`, and mmap
 * with `mmap_action`; false if the child did not get that far. */
static bool count_filtered(uint32_t below, uint32_t refusal, uint32_t mmap_action, lc_result *count) {
    filtered_count *f = (filtered_count *)shared;
    lc_bytes_fill(f, 0, sizeof *f);
    f->below = below;
    f->refusal = refusal;
    f->mmap_action = mmap_action;
    int32_t status = in_child(count_under_filter);
    if (status != 0 || !f->filtered) {
        _test_print_text("  the child under the filter ended with status ");
        lc_print_signed(TEST_FD, status);
        _test_print_text(status == 159 ? ": SIGSYS, a call the filter does not allow\n"
                         : status == 142 ? ": the watchdog's SIGALRM\n" : "\n");
        return false;
    }
    *count = f->count;
    return true;
}

/* A kernel that refuses the 1024 bytes as too few: the mask doubles until
 * one is taken, and the count is the same. */
static void test_count_grows_a_mask_the_kernel_refuses(void) {
    if (!seccomp_works()) TEST_SKIP("seccomp filters do not work here: qemu-user does not implement them");
    lc_result want = lc_cpu_count_available();
    TEST_REQUIRE_OK(want);
    static const uint32_t below[] = { 2048, 8192, 65536 };
    for (size_t i = 0; i < sizeof below / sizeof below[0]; i++) {
        lc_result count;
        TEST_REQUIRE(count_filtered(below[i], LC_ERR_INVAL, SECCOMP_RET_ALLOW, &count));
        TEST_ASSERT_OK(count);
        TEST_ASSERT_EQ(count.value, want.value);
        _test_print_text("  sizes below ");
        lc_print_unsigned(TEST_FD, below[i]);
        _test_print_text(" refused: count ");
        lc_print_signed(TEST_FD, count.value);
        _test_print_text("\n");
    }
    /* Every size refused, up to 64 KiB: the kernel's EINVAL. */
    lc_result count;
    TEST_REQUIRE(count_filtered(UINT32_MAX, LC_ERR_INVAL, SECCOMP_RET_ALLOW, &count));
    TEST_ASSERT_EQ(count.error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(count.value, (int64_t)0);
    /* And a mapping that fails: LC_ERR_NOMEM. */
    TEST_REQUIRE(count_filtered(UINT32_MAX, LC_ERR_INVAL, SECCOMP_RET_ERRNO | LC_ERR_NOMEM, &count));
    TEST_ASSERT_EQ(count.error, LC_ERR_NOMEM);
}

/* A refusal of every size comes back as its errno, and makes no mapping:
 * the filter kills the child on an mmap. errno 0, which makes the call
 * return 0 bytes, is LC_ERR_IO. */
static void test_count_gives_a_refusal_as_its_error(void) {
    if (!seccomp_works()) TEST_SKIP("seccomp filters do not work here: qemu-user does not implement them");
    static const struct {
        uint32_t refusal;
        int32_t  error;
    } refusals[] = {
        { LC_ERR_PERM, LC_ERR_PERM }, { LC_ERR_NOSYS, LC_ERR_NOSYS },
        { LC_ERR_ACCES, LC_ERR_ACCES }, { 0, LC_ERR_IO },
    };
    for (size_t i = 0; i < sizeof refusals / sizeof refusals[0]; i++) {
        lc_result count;
        TEST_REQUIRE(count_filtered(UINT32_MAX, refusals[i].refusal, SECCOMP_RET_KILL_PROCESS, &count));
        TEST_ASSERT_EQ(count.error, refusals[i].error);
        TEST_ASSERT_EQ(count.value, (int64_t)0);
    }
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    shared = lc_kernel_map_memory(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (shared == MAP_FAILED) {
        _test_print_text("cannot map the page the children report in\n");
        return 1;
    }
    _Static_assert(sizeof(race) <= 4096, "a race fits the page");
    _Static_assert(sizeof(filtered_count) <= 4096, "a filtered count fits the page");
    take_out_what_the_environment_names();
    TEST_RUN(test_features_match_cpuinfo);
    TEST_RUN(test_level_agrees_with_features);
    TEST_RUN(test_set_has_the_state_it_needs);
    TEST_RUN(test_each_feature_runs);
    TEST_RUN(test_override_drops_each_tier);
    TEST_RUN(test_override_takes_out_what_needs_it);
    TEST_RUN(test_override_never_adds);
    TEST_RUN(test_override_calls_add_up);
    TEST_RUN(test_override_after_the_set_is_fixed_is_refused);
    TEST_RUN(test_override_refuses_bits_outside_all);
    TEST_RUN(test_threads_agree_on_the_first_read);
    TEST_RUN(test_fork_child_gets_the_same_set);
    TEST_RUN(test_child_without_thread_pointer_fixes_the_set);
    TEST_RUN(test_clone_vm_child_fixes_the_set_for_its_parent);
    TEST_RUN(test_signal_handler_fixes_the_set);
    TEST_RUN(test_count_is_the_bits_of_cpus_allowed);
    TEST_RUN(test_getaffinity_writes_the_kernels_words);
    TEST_RUN(test_count_follows_the_affinity_mask);
    TEST_RUN(test_getcpu_gives_the_cpu_it_is_pinned_to);
    TEST_RUN(test_setaffinity_refusals_and_sizes);
    TEST_RUN(test_affinity_of_another_thread);
    TEST_RUN(test_count_is_the_calling_threads);
    TEST_RUN(test_count_grows_a_mask_the_kernel_refuses);
    TEST_RUN(test_count_gives_a_refusal_as_its_error);
    return test_main();
}
