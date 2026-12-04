/*
 * cpu.c — lc_cpu_features: the CPU's instruction-set extensions that this
 * process may use, worked out once and then fixed for the process.
 *
 * One atomic word holds the whole state. Until the set is fixed, its top
 * bit is clear and the rest holds the features lc_cpu_features_disable has
 * taken out. The first lc_cpu_features or lc_cpu_x86_64_level works out
 * the set from those and swaps the word for the set, the x86-64 level and
 * the top bit, in one compare-and-swap; a disable that came first makes
 * that swap fail, and the set is worked out again. After that the word
 * never changes, and a disable that finds the top bit set fails. The word
 * is the whole answer, so relaxed order is enough, as in probe.c.
 *
 * x86_64 reads cpuid and XCR0, aarch64 the AT_HWCAP and AT_HWCAP2 that
 * lc_auxv_get keeps from startup: no system call, no lock, no allocation,
 * and no thread pointer, so a signal handler can call it, and so can the
 * child of a raw clone.
 *
 * And lc_cpu_count_available: the bits of the calling thread's affinity
 * mask, which sched_getaffinity gives, at the end of the file. It keeps no
 * state at all.
 */

#include <lightc/cpu.h>
#include <lightc/memory.h>   /* lc_auxv_get */
#include <lightc/syscall.h>  /* lc_kernel_sched_getaffinity, lc_kernel_map_memory */
#include <stdatomic.h>
#include "kernel.h"          /* HWCAP_*, HWCAP2_* */

/* The word's top bit: the set is fixed. */
#define FIXED       (UINT64_C(1) << 63)
/* Where the word keeps the x86-64 level once the set is fixed, above every
 * feature's bit. */
#define LEVEL_SHIFT 56

_Static_assert(LC_CPU_ALL == (LC_CPU_X86_SSE3 | LC_CPU_X86_SSSE3 | LC_CPU_X86_SSE4_1 |
                              LC_CPU_X86_SSE4_2 | LC_CPU_X86_POPCNT | LC_CPU_X86_AVX |
                              LC_CPU_X86_AVX2 | LC_CPU_X86_FMA | LC_CPU_X86_F16C |
                              LC_CPU_X86_BMI2 | LC_CPU_X86_AVX512F | LC_CPU_X86_AVX512BW |
                              LC_CPU_X86_AVX512DQ | LC_CPU_X86_AVX512VL |
                              LC_CPU_X86_AVX512_VNNI | LC_CPU_X86_AVX512_BF16 |
                              LC_CPU_X86_AVX512_FP16 | LC_CPU_X86_AVX_VNNI |
                              LC_CPU_X86_AMX_TILE | LC_CPU_X86_AMX_INT8 | LC_CPU_X86_AMX_BF16 |
                              LC_CPU_X86_ERMS | LC_CPU_X86_FSRM |
                              LC_CPU_AARCH64_FP | LC_CPU_AARCH64_ASIMD | LC_CPU_AARCH64_FPHP |
                              LC_CPU_AARCH64_ASIMDHP | LC_CPU_AARCH64_ASIMDDP |
                              LC_CPU_AARCH64_ASIMDFHM | LC_CPU_AARCH64_I8MM |
                              LC_CPU_AARCH64_BF16 | LC_CPU_AARCH64_SVE | LC_CPU_AARCH64_SVE2 |
                              LC_CPU_AARCH64_SME),
               "LC_CPU_ALL is every feature");
_Static_assert(LC_CPU_ALL >> LEVEL_SHIFT == 0, "the level goes above every feature");

static _Atomic uint64_t cpu_state;

/* --- What each feature needs: the table of <lightc/cpu.h> --- */

typedef struct {
    lc_cpu_feature_set feature;
    lc_cpu_feature_set needs;
} dependency;

static const dependency dependencies[] = {
    { LC_CPU_X86_AVX2,         LC_CPU_X86_AVX },
    { LC_CPU_X86_FMA,          LC_CPU_X86_AVX },
    { LC_CPU_X86_F16C,         LC_CPU_X86_AVX },
    { LC_CPU_X86_AVX_VNNI,     LC_CPU_X86_AVX2 },
    { LC_CPU_X86_AVX512F,      LC_CPU_X86_AVX },
    { LC_CPU_X86_AVX512BW,     LC_CPU_X86_AVX512F },
    { LC_CPU_X86_AVX512DQ,     LC_CPU_X86_AVX512F },
    { LC_CPU_X86_AVX512VL,     LC_CPU_X86_AVX512F },
    { LC_CPU_X86_AVX512_VNNI,  LC_CPU_X86_AVX512VL },
    { LC_CPU_X86_AVX512_BF16,  LC_CPU_X86_AVX512VL },
    { LC_CPU_X86_AVX512_FP16,  LC_CPU_X86_AVX512BW },
    { LC_CPU_X86_AMX_INT8,     LC_CPU_X86_AMX_TILE },
    { LC_CPU_X86_AMX_BF16,     LC_CPU_X86_AMX_TILE },
    { LC_CPU_AARCH64_ASIMD,    LC_CPU_AARCH64_FP },
    { LC_CPU_AARCH64_FPHP,     LC_CPU_AARCH64_FP },
    { LC_CPU_AARCH64_ASIMDHP,  LC_CPU_AARCH64_ASIMD | LC_CPU_AARCH64_FPHP },
    { LC_CPU_AARCH64_ASIMDFHM, LC_CPU_AARCH64_ASIMDHP },
    { LC_CPU_AARCH64_ASIMDDP,  LC_CPU_AARCH64_ASIMD },
    { LC_CPU_AARCH64_I8MM,     LC_CPU_AARCH64_ASIMD },
    { LC_CPU_AARCH64_BF16,     LC_CPU_AARCH64_ASIMD },
    { LC_CPU_AARCH64_SVE,      LC_CPU_AARCH64_ASIMD },
    { LC_CPU_AARCH64_SME,      LC_CPU_AARCH64_ASIMD },
    { LC_CPU_AARCH64_SVE2,     LC_CPU_AARCH64_SVE },
};

/* `set` without each feature that needs one it lacks, and so on, until
 * every feature left has what it needs. */
static lc_cpu_feature_set with_what_each_needs(lc_cpu_feature_set set) {
    lc_cpu_feature_set before;
    do {
        before = set;
        for (size_t i = 0; i < sizeof dependencies / sizeof dependencies[0]; i++)
            if ((set & dependencies[i].needs) != dependencies[i].needs)
                set &= ~dependencies[i].feature;
    } while (set != before);
    return set;
}

/* --- x86_64: cpuid and XCR0 --- */

#if defined(__x86_64__)

typedef struct {
    uint32_t eax, ebx, ecx, edx;
} cpuid_regs;

static cpuid_regs cpuid(uint32_t leaf, uint32_t subleaf) {
    cpuid_regs r;
    __asm__ volatile("cpuid"
                     : "=a"(r.eax), "=b"(r.ebx), "=c"(r.ecx), "=d"(r.edx)
                     : "a"(leaf), "c"(subleaf));
    return r;
}

/* XCR0: the state components the kernel turned on, so saves. Only when
 * CPUID.1:ECX.OSXSAVE is set, or xgetbv is an invalid opcode. */
static uint64_t xcr0(void) {
    uint32_t low, high;
    __asm__ volatile("xgetbv" : "=a"(low), "=d"(high) : "c"(0));
    return (uint64_t)high << 32 | low;
}

/* The state components of XCR0 that the wider registers need. */
#define XSTATE_SSE_AVX   (UINT64_C(1) << 1 | UINT64_C(1) << 2)            /* XMM, upper YMM */
#define XSTATE_AVX512    (UINT64_C(1) << 5 | UINT64_C(1) << 6 | UINT64_C(1) << 7)  /* opmask, ZMM */
#define XSTATE_AMX       (UINT64_C(1) << 17 | UINT64_C(1) << 18)          /* tile config, tile data */

/* The registers cpuid gives the features in. */
enum { LEAF1_ECX, LEAF7_EBX, LEAF7_ECX, LEAF7_EDX, LEAF7_1_EAX, LEAF8_1_ECX, CPUID_WORDS };

/* Where cpuid has each feature of the set: Intel SDM, volume 2A, CPUID. */
static const struct {
    lc_cpu_feature_set feature;
    uint8_t word;
    uint8_t bit;
} x86_features[] = {
    { LC_CPU_X86_SSE3,        LEAF1_ECX,   0 },
    { LC_CPU_X86_SSSE3,       LEAF1_ECX,   9 },
    { LC_CPU_X86_FMA,         LEAF1_ECX,   12 },
    { LC_CPU_X86_SSE4_1,      LEAF1_ECX,   19 },
    { LC_CPU_X86_SSE4_2,      LEAF1_ECX,   20 },
    { LC_CPU_X86_POPCNT,      LEAF1_ECX,   23 },
    { LC_CPU_X86_AVX,         LEAF1_ECX,   28 },
    { LC_CPU_X86_F16C,        LEAF1_ECX,   29 },
    { LC_CPU_X86_AVX2,        LEAF7_EBX,   5 },
    { LC_CPU_X86_BMI2,        LEAF7_EBX,   8 },
    { LC_CPU_X86_ERMS,        LEAF7_EBX,   9 },
    { LC_CPU_X86_AVX512F,     LEAF7_EBX,   16 },
    { LC_CPU_X86_AVX512DQ,    LEAF7_EBX,   17 },
    { LC_CPU_X86_AVX512BW,    LEAF7_EBX,   30 },
    { LC_CPU_X86_AVX512VL,    LEAF7_EBX,   31 },
    { LC_CPU_X86_AVX512_VNNI, LEAF7_ECX,   11 },
    { LC_CPU_X86_FSRM,        LEAF7_EDX,   4 },
    { LC_CPU_X86_AMX_BF16,    LEAF7_EDX,   22 },
    { LC_CPU_X86_AVX512_FP16, LEAF7_EDX,   23 },
    { LC_CPU_X86_AMX_TILE,    LEAF7_EDX,   24 },
    { LC_CPU_X86_AMX_INT8,    LEAF7_EDX,   25 },
    { LC_CPU_X86_AVX_VNNI,    LEAF7_1_EAX, 4 },
    { LC_CPU_X86_AVX512_BF16, LEAF7_1_EAX, 5 },
};

/* What the levels need beyond the set, by the psABI's table in
 * <lightc/cpu.h>: CMPXCHG16B, LAHF-SAHF, MOVBE, OSXSAVE, BMI1, LZCNT and
 * AVX512CD. */
typedef struct {
    bool v2;   /* CMPXCHG16B and LAHF-SAHF */
    bool v3;   /* BMI1, LZCNT, MOVBE and OSXSAVE */
    bool v4;   /* AVX512CD */
} level_extras;

static bool bit(uint32_t word, unsigned n) {
    return (word >> n) & 1;
}

/* The features the CPU has and the kernel saves the state of, before any
 * is taken out or a feature that needs another is dropped; and in
 * `extras`, what the levels need beyond them. */
static lc_cpu_feature_set detect(level_extras *extras) {
    uint32_t words[CPUID_WORDS] = {0};
    uint32_t max_leaf = cpuid(0, 0).eax;
    cpuid_regs leaf1 = cpuid(1, 0);
    words[LEAF1_ECX] = leaf1.ecx;
    if (max_leaf >= 7) {
        cpuid_regs leaf7 = cpuid(7, 0);
        words[LEAF7_EBX] = leaf7.ebx;
        words[LEAF7_ECX] = leaf7.ecx;
        words[LEAF7_EDX] = leaf7.edx;
        if (leaf7.eax >= 1) words[LEAF7_1_EAX] = cpuid(7, 1).eax;
    }
    if (cpuid(0x80000000u, 0).eax >= 0x80000001u)
        words[LEAF8_1_ECX] = cpuid(0x80000001u, 0).ecx;

    lc_cpu_feature_set set = 0;
    for (size_t i = 0; i < sizeof x86_features / sizeof x86_features[0]; i++)
        if (bit(words[x86_features[i].word], x86_features[i].bit)) set |= x86_features[i].feature;

    /* The state the CPU can save (leaf 0xD, subleaf 0: EDX:EAX) and the
     * kernel saves (XCR0). XCR0 is there to read when OSXSAVE says the
     * kernel set CR4.OSXSAVE. */
    bool osxsave = bit(leaf1.ecx, 27);
    uint64_t saved = 0;
    if (osxsave && max_leaf >= 0xD) {
        cpuid_regs leaf_d = cpuid(0xD, 0);
        saved = xcr0() & ((uint64_t)leaf_d.edx << 32 | leaf_d.eax);
    }
    if ((saved & XSTATE_SSE_AVX) != XSTATE_SSE_AVX) set &= ~LC_CPU_X86_AVX;
    if ((saved & XSTATE_AVX512) != XSTATE_AVX512) set &= ~LC_CPU_X86_AVX512F;
    if ((saved & XSTATE_AMX) != XSTATE_AMX) set &= ~LC_CPU_X86_AMX_TILE;

    extras->v2 = bit(leaf1.ecx, 13) && bit(words[LEAF8_1_ECX], 0);
    extras->v3 = bit(words[LEAF7_EBX], 3) && bit(words[LEAF8_1_ECX], 5) &&
                 bit(leaf1.ecx, 22) && osxsave;
    extras->v4 = bit(words[LEAF7_EBX], 28);
    return set;
}

/* The highest level whose every feature `set` and `extras` have. */
static uint64_t level_of(lc_cpu_feature_set set, level_extras extras) {
    if ((set & LC_CPU_X86_64_V2_FEATURES) != LC_CPU_X86_64_V2_FEATURES || !extras.v2) return 1;
    if ((set & LC_CPU_X86_64_V3_FEATURES) != LC_CPU_X86_64_V3_FEATURES || !extras.v3) return 2;
    if ((set & LC_CPU_X86_64_V4_FEATURES) != LC_CPU_X86_64_V4_FEATURES || !extras.v4) return 3;
    return 4;
}

/* The word that fixes the set, with the features `disabled` taken out. */
static uint64_t fixed_word(lc_cpu_feature_set disabled) {
    level_extras extras;
    lc_cpu_feature_set set = with_what_each_needs(detect(&extras) & ~disabled);
    return FIXED | level_of(set, extras) << LEVEL_SHIFT | set;
}

/* --- aarch64: AT_HWCAP and AT_HWCAP2 --- */

#elif defined(__aarch64__)

/* Where the auxiliary vector has each feature of the set. */
static const struct {
    lc_cpu_feature_set feature;
    bool second;        /* in AT_HWCAP2, not AT_HWCAP */
    uint64_t hwcap;
} aarch64_features[] = {
    { LC_CPU_AARCH64_FP,       false, HWCAP_FP },
    { LC_CPU_AARCH64_ASIMD,    false, HWCAP_ASIMD },
    { LC_CPU_AARCH64_FPHP,     false, HWCAP_FPHP },
    { LC_CPU_AARCH64_ASIMDHP,  false, HWCAP_ASIMDHP },
    { LC_CPU_AARCH64_ASIMDDP,  false, HWCAP_ASIMDDP },
    { LC_CPU_AARCH64_ASIMDFHM, false, HWCAP_ASIMDFHM },
    { LC_CPU_AARCH64_SVE,      false, HWCAP_SVE },
    { LC_CPU_AARCH64_I8MM,     true,  HWCAP2_I8MM },
    { LC_CPU_AARCH64_BF16,     true,  HWCAP2_BF16 },
    { LC_CPU_AARCH64_SVE2,     true,  HWCAP2_SVE2 },
    { LC_CPU_AARCH64_SME,      true,  HWCAP2_SME },
};

/* The entry's value, or 0 when the vector has none, as before
 * lc_runtime_init: no feature then. */
static uint64_t auxv(uint64_t type) {
    lc_result r = lc_auxv_get(type);
    return r.error == 0 ? (uint64_t)r.value : 0;
}

static uint64_t fixed_word(lc_cpu_feature_set disabled) {
    uint64_t hwcap = auxv(LC_AT_HWCAP), hwcap2 = auxv(LC_AT_HWCAP2);
    lc_cpu_feature_set set = 0;
    for (size_t i = 0; i < sizeof aarch64_features / sizeof aarch64_features[0]; i++)
        if ((aarch64_features[i].second ? hwcap2 : hwcap) & aarch64_features[i].hwcap)
            set |= aarch64_features[i].feature;
    return FIXED | with_what_each_needs(set & ~disabled);   /* level 0 */
}

#endif

/* --- The word --- */

/* The word once the set is fixed: fixes it first if no call has. The set
 * is worked out again only when a disable changed the word in between,
 * not when the weak compare-and-swap merely failed. */
static uint64_t fixed_state(void) {
    uint64_t state = atomic_load_explicit(&cpu_state, memory_order_relaxed);
    uint64_t worked_out_from = FIXED, fixed = 0;   /* FIXED: from no word yet */
    while (!(state & FIXED)) {
        if (state != worked_out_from) {
            worked_out_from = state;
            fixed = fixed_word(state);
        }
        if (atomic_compare_exchange_weak_explicit(&cpu_state, &state, fixed,
                                                  memory_order_relaxed, memory_order_relaxed))
            return fixed;
    }
    return state;
}

lc_cpu_feature_set lc_cpu_features(void) {
    return fixed_state() & LC_CPU_ALL;
}

int lc_cpu_x86_64_level(void) {
    return (int)((fixed_state() & ~FIXED) >> LEVEL_SHIFT);
}

lc_result lc_cpu_features_disable(lc_cpu_feature_set features) {
    if (features & ~LC_CPU_ALL) return lc_err(LC_ERR_INVAL);
    uint64_t state = atomic_load_explicit(&cpu_state, memory_order_relaxed);
    do {
        if (state & FIXED) return lc_err(LC_ERR_BUSY);
    } while (!atomic_compare_exchange_weak_explicit(&cpu_state, &state, state | features,
                                                    memory_order_relaxed, memory_order_relaxed));
    return lc_ok(0);
}

/* --- The CPUs a thread may run on --- */

/* The mask lc_cpu_count_available passes first, on the stack: a bit for
 * each of 8192 CPUs, the most that x86_64's and arm64's CONFIG_NR_CPUS
 * allow, so no kernel of today refuses it. One whose nr_cpu_ids is larger
 * refuses it with EINVAL, and the mask doubles, in pages mapped for it, up
 * to MASK_BYTES_MAX: 524,288 CPUs, far below the 512 MiB at which the
 * kernel's count of a mask's bits, len * 8 in an unsigned int, wraps. */
#define MASK_BYTES      1024u
#define MASK_BYTES_MAX  (64u * 1024u)

/* The count of the CPUs of a mask of `size` bytes, after the kernel's
 * sched_getaffinity returned `wrote`: the bytes it wrote, whole words, as
 * many as its own masks take, or -errno. */
static lc_result count_of(const uint64_t *mask, lc_sysret wrote, uint32_t size) {
    if (wrote < 0) return lc_err((int32_t)-wrote);
    /* No kernel writes no byte, or more than it was given, but a seccomp
     * filter that answers with errno 0 makes the call return 0, and a
     * tracer can make it return anything. */
    if (wrote == 0 || (uint64_t)wrote > size) return lc_err(LC_ERR_IO);
    int64_t bits = 0;
    for (int64_t i = 0; i < wrote / 8; i++) bits += __builtin_popcountll(mask[i]);
    return bits > 0 ? lc_ok(bits) : lc_err(LC_ERR_IO);
}

lc_result lc_cpu_count_available(void) {
    uint64_t mask[MASK_BYTES / 8];
    lc_sysret wrote = lc_kernel_sched_getaffinity(0, MASK_BYTES, mask);
    for (uint32_t size = 2 * MASK_BYTES; wrote == -LC_ERR_INVAL && size <= MASK_BYTES_MAX; size *= 2) {
        uint64_t *larger = lc_kernel_map_memory(NULL, size, PROT_READ | PROT_WRITE,
                                                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (larger == MAP_FAILED) return lc_err(LC_ERR_NOMEM);
        wrote = lc_kernel_sched_getaffinity(0, size, larger);
        lc_result count = count_of(larger, wrote, size);
        (void)lc_kernel_unmap_memory(larger, size);
        if (wrote != -LC_ERR_INVAL) return count;
    }
    return count_of(mask, wrote, MASK_BYTES);
}
