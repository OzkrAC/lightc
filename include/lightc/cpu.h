#ifndef LIGHTC_CPU_H
#define LIGHTC_CPU_H

#include "types.h"

/*
 * CPU features: the instruction-set extensions this process may use, for a
 * program that compiles a kernel several times, each with
 * __attribute__((target(...))), and calls the one the CPU runs through a
 * function pointer it picks once. lightc builds for baseline x86-64 and
 * armv8-a, and applies no IRELATIVE relocation, so ifunc and target_clones
 * are not there to pick for it.
 *
 * lc_cpu_features gives a set of the LC_CPU_* bits below, as an
 * lc_cpu_feature_set:
 *
 *   - On x86_64, from the cpuid instruction, leaves 1, 7 (subleaves 0 and
 *     1), 0xD and 0x80000001, and from XCR0, which xgetbv reads when cpuid
 *     says the kernel turned it on (OSXSAVE). A feature whose registers the
 *     kernel must save at each switch counts only when the CPU can save
 *     them, by cpuid leaf 0xD, and XCR0 shows the kernel does: AVX and what
 *     builds on it, the SSE and AVX state of bits 1 and 2; AVX-512, also
 *     the opmask and ZMM state of bits 5 to 7; AMX, the tile state of bits
 *     17 and 18. Without that a VM or a kernel that hides the state, as
 *     some do for AVX-512, would hand out SIGILL.
 *   - On aarch64, from AT_HWCAP and AT_HWCAP2, which lc_auxv_get gives:
 *     the kernel sets them to what every CPU of the machine has and it
 *     supports, its own state included.
 *
 * Each feature also counts only when every feature it needs counts, by the
 * table at the end of this comment, so a set never holds AVX2 without AVX.
 * Every bit of one arch is 0 on the other, so portable code can test them
 * all. A bit no LC_CPU_* names is 0.
 *
 * The set is fixed once, for the life of the process. The first call of
 * lc_cpu_features or lc_cpu_x86_64_level, in any thread, works it out and
 * publishes it with one compare-and-swap of a word of the library's; every
 * later call reads that word. Threads that make the first call at once may
 * each work it out, but only one publishes, and every caller gets what it
 * published. So the answer never changes for the process: a dispatch made
 * at any time agrees with one made at any other. None of the three
 * functions below makes a system call, takes a lock, allocates or reads
 * the thread pointer, on either arch: cpuid and xgetbv are instructions,
 * and the auxiliary vector is the copy lightc keeps from startup. So a
 * signal handler can call them, and so can the child of a raw clone: a
 * thread, or a child of CLONE_VM, shares the word, and gets the set the
 * process has or fixes it for the process. A child of fork, or of a clone
 * without CLONE_VM, gets a copy of the word: the set if it was fixed, or
 * else the features taken out so far, from which it works out the same
 * set for itself. A program that execs starts again. api/index.md calls
 * none of them clone-safe, as each may write that word.
 *
 * The override: lc_cpu_features_disable takes features out of the set
 * before it is fixed, so that CI can run each tier of a program's kernels
 * on one machine. It only ever takes features out: a feature the CPU lacks
 * stays out, and a feature that needs one taken out goes with it, so
 * taking out LC_CPU_X86_AVX takes out AVX2, FMA, F16C, AVX-VNNI and every
 * AVX-512 feature too. The level follows the features that are left. Once
 * the set is fixed, lc_cpu_features_disable fails with LC_ERR_BUSY and
 * changes nothing. lightc reads no environment variable for it: a program
 * that wants one reads its own, as lc_env_get can, and calls
 * lc_cpu_features_disable first thing in main, before it picks a kernel.
 * Nothing in lightc reads the set before main.
 *
 * What the bits do not say:
 *
 *   - AMX: XCR0 says the kernel can save the tiles, but Linux gives a
 *     process the tile data only after it asks, with
 *     arch_prctl(ARCH_REQ_XCOMP_PERM, XFEATURE_XTILEDATA): before that, an
 *     AMX instruction ends it with SIGILL. lightc does not ask.
 *   - SVE and SME: the vector lengths, which prctl's PR_SVE_GET_VL and
 *     PR_SME_GET_VL give.
 *   - Speed: a feature can be there and slow, as AVX-512 can lower the
 *     clock of some CPUs.
 *
 * What each feature needs, beside the CPU's bit:
 *
 *   x86_64:  AVX                     XCR0 bits 1 and 2
 *            AVX2, FMA, F16C         AVX
 *            AVX_VNNI                AVX2
 *            AVX512F                 AVX, and XCR0 bits 5, 6 and 7
 *            AVX512BW, DQ, VL        AVX512F
 *            AVX512_VNNI, _BF16      AVX512VL
 *            AVX512_FP16             AVX512BW
 *            AMX_TILE                XCR0 bits 17 and 18
 *            AMX_INT8, AMX_BF16      AMX_TILE
 *   aarch64: ASIMD, FPHP             FP
 *            ASIMDHP                 ASIMD and FPHP
 *            ASIMDFHM                ASIMDHP
 *            ASIMDDP, I8MM, BF16,    ASIMD
 *            SVE, SME
 *            SVE2                    SVE
 *
 * The others, SSE3, SSSE3, SSE4_1, SSE4_2, POPCNT, BMI2, ERMS and FSRM on
 * x86_64 and FP on aarch64, need nothing more: their registers are those
 * of the baseline. On x86_64 this follows the Intel SDM's detection
 * procedure of each, which asks the AVX checks of FMA and F16C too, and
 * Linux's arch/x86/kernel/cpu/cpuid-deps.c for the AVX-512 extensions;
 * AVX_VNNI, whose VEX form works on ymm as AVX2's integer instructions do,
 * is taken to need AVX2. On aarch64, where the kernel already leaves out a
 * HWCAP whose registers it does not handle, it matters for the override.
 */

/* A set of CPU features: an OR of LC_CPU_* bits. */
typedef uint64_t lc_cpu_feature_set;

/* x86_64, by Linux's name for each in the flags of /proc/cpuinfo. */
#define LC_CPU_X86_SSE3         (UINT64_C(1) << 0)   /* pni */
#define LC_CPU_X86_SSSE3        (UINT64_C(1) << 1)   /* ssse3 */
#define LC_CPU_X86_SSE4_1       (UINT64_C(1) << 2)   /* sse4_1 */
#define LC_CPU_X86_SSE4_2       (UINT64_C(1) << 3)   /* sse4_2 */
#define LC_CPU_X86_POPCNT       (UINT64_C(1) << 4)   /* popcnt */
#define LC_CPU_X86_AVX          (UINT64_C(1) << 5)   /* avx */
#define LC_CPU_X86_AVX2         (UINT64_C(1) << 6)   /* avx2 */
#define LC_CPU_X86_FMA          (UINT64_C(1) << 7)   /* fma */
#define LC_CPU_X86_F16C         (UINT64_C(1) << 8)   /* f16c */
#define LC_CPU_X86_BMI2         (UINT64_C(1) << 9)   /* bmi2 */
#define LC_CPU_X86_AVX512F      (UINT64_C(1) << 10)  /* avx512f */
#define LC_CPU_X86_AVX512BW     (UINT64_C(1) << 11)  /* avx512bw */
#define LC_CPU_X86_AVX512DQ     (UINT64_C(1) << 12)  /* avx512dq */
#define LC_CPU_X86_AVX512VL     (UINT64_C(1) << 13)  /* avx512vl */
#define LC_CPU_X86_AVX512_VNNI  (UINT64_C(1) << 14)  /* avx512_vnni */
#define LC_CPU_X86_AVX512_BF16  (UINT64_C(1) << 15)  /* avx512_bf16 */
#define LC_CPU_X86_AVX512_FP16  (UINT64_C(1) << 16)  /* avx512_fp16 */
#define LC_CPU_X86_AVX_VNNI     (UINT64_C(1) << 17)  /* avx_vnni: VNNI in VEX form, on ymm */
#define LC_CPU_X86_AMX_TILE     (UINT64_C(1) << 18)  /* amx_tile */
#define LC_CPU_X86_AMX_INT8     (UINT64_C(1) << 19)  /* amx_int8 */
#define LC_CPU_X86_AMX_BF16     (UINT64_C(1) << 20)  /* amx_bf16 */
#define LC_CPU_X86_ERMS         (UINT64_C(1) << 21)  /* erms: fast rep movsb and stosb */
#define LC_CPU_X86_FSRM         (UINT64_C(1) << 22)  /* fsrm: fast short rep movsb */

/* aarch64, by Linux's name for each in the Features of /proc/cpuinfo. */
#define LC_CPU_AARCH64_FP       (UINT64_C(1) << 32)  /* fp: HWCAP_FP */
#define LC_CPU_AARCH64_ASIMD    (UINT64_C(1) << 33)  /* asimd: HWCAP_ASIMD, NEON */
#define LC_CPU_AARCH64_FPHP     (UINT64_C(1) << 34)  /* fphp: HWCAP_FPHP, scalar fp16 */
#define LC_CPU_AARCH64_ASIMDHP  (UINT64_C(1) << 35)  /* asimdhp: HWCAP_ASIMDHP, NEON fp16 */
#define LC_CPU_AARCH64_ASIMDDP  (UINT64_C(1) << 36)  /* asimddp: HWCAP_ASIMDDP, dotprod */
#define LC_CPU_AARCH64_ASIMDFHM (UINT64_C(1) << 37)  /* asimdfhm: HWCAP_ASIMDFHM, fp16 fmlal */
#define LC_CPU_AARCH64_I8MM     (UINT64_C(1) << 38)  /* i8mm: HWCAP2_I8MM */
#define LC_CPU_AARCH64_BF16     (UINT64_C(1) << 39)  /* bf16: HWCAP2_BF16 */
#define LC_CPU_AARCH64_SVE      (UINT64_C(1) << 40)  /* sve: HWCAP_SVE */
#define LC_CPU_AARCH64_SVE2     (UINT64_C(1) << 41)  /* sve2: HWCAP2_SVE2 */
#define LC_CPU_AARCH64_SME      (UINT64_C(1) << 42)  /* sme: HWCAP2_SME */

/* Every feature of both arches: what lc_cpu_features_disable takes. */
#define LC_CPU_ALL              (UINT64_C(0x7ff007fffff))

/*
 * The x86-64 micro-architecture levels of the x86-64 psABI, which
 * lc_cpu_x86_64_level gives, and GCC's -march=x86-64-v2 to v4 compile for.
 * Each needs the CPU features of the one before and these:
 *
 *   1  x86-64     CMOV, CX8, FPU, FXSR, MMX, OSFXSR, SCE, SSE, SSE2: every
 *                 x86_64 CPU
 *   2  x86-64-v2  CMPXCHG16B, LAHF-SAHF, POPCNT, SSE3, SSE4_1, SSE4_2,
 *                 SSSE3
 *   3  x86-64-v3  AVX, AVX2, BMI1, BMI2, F16C, FMA, LZCNT, MOVBE, OSXSAVE
 *   4  x86-64-v4  AVX512F, AVX512BW, AVX512CD, AVX512DQ, AVX512VL
 *
 * Those the set has no bit for, CMPXCHG16B, LAHF-SAHF, BMI1, LZCNT, MOVBE,
 * OSXSAVE and AVX512CD, come from cpuid too, and no override takes them
 * out; AVX512CD counts only with AVX512F. The macros below are the bits of
 * the set each level adds, so taking out those of every level above n
 * leaves level n at most:
 * lc_cpu_features_disable(LC_CPU_X86_64_V3_FEATURES | LC_CPU_X86_64_V4_FEATURES)
 * leaves x86-64-v2, or less on a CPU without it.
 */
#define LC_CPU_X86_64_V2_FEATURES                                           \
    (LC_CPU_X86_SSE3 | LC_CPU_X86_SSSE3 | LC_CPU_X86_SSE4_1 |               \
     LC_CPU_X86_SSE4_2 | LC_CPU_X86_POPCNT)
#define LC_CPU_X86_64_V3_FEATURES                                           \
    (LC_CPU_X86_AVX | LC_CPU_X86_AVX2 | LC_CPU_X86_BMI2 | LC_CPU_X86_F16C | \
     LC_CPU_X86_FMA)
#define LC_CPU_X86_64_V4_FEATURES                                           \
    (LC_CPU_X86_AVX512F | LC_CPU_X86_AVX512BW | LC_CPU_X86_AVX512DQ |       \
     LC_CPU_X86_AVX512VL)

/*
 * Give the set of CPU features this process may use, which is the same at
 * every call for the life of the process. The first call of it or of
 * lc_cpu_x86_64_level fixes it, without what lc_cpu_features_disable took
 * out before.
 */
lc_cpu_feature_set lc_cpu_features(void);

/*
 * Give the x86-64 micro-architecture level of the set lc_cpu_features
 * gives: 1 to 4 for x86-64 to x86-64-v4 on x86_64, by the psABI's table, and
 * 0 on aarch64. The first call of it or of lc_cpu_features fixes the set,
 * and the level with it.
 */
int lc_cpu_x86_64_level(void);

/*
 * Take `features` out of the set lc_cpu_features will give, with every
 * feature that needs one of them, if the set is not fixed yet. Calls add
 * up: each takes out more, and none puts back what another took out. A bit
 * of the other arch's takes out nothing, as the set never holds it. Error
 * 0 when the set will be without them; LC_ERR_BUSY, changing nothing, once
 * a call of lc_cpu_features or lc_cpu_x86_64_level has fixed the set;
 * LC_ERR_INVAL, changing nothing, when `features` has a bit outside
 * LC_CPU_ALL. Threads may call it beside the first call of lc_cpu_features:
 * then either it is in time, and the set is without them, or it fails.
 */
[[nodiscard]] lc_result lc_cpu_features_disable(lc_cpu_feature_set features);

/* --- The CPUs a thread may run on ---
 *
 * How many threads a program starts so that each has a CPU, counted from
 * the calling thread's affinity mask, which <lightc/syscall.h>'s
 * lc_kernel_sched_getaffinity reads. Counting the CPUs of /sys or
 * /proc/cpuinfo counts every CPU of the machine; the mask holds only those
 * the thread may use: taskset narrows it, and so does a cgroup's cpuset,
 * as a container's --cpuset-cpus sets. The kernel gives only the CPUs of
 * the mask that are online.
 *
 * What the count leaves out: a cgroup's CPU quota, cpu.max, as a
 * container's --cpus sets, which limits the CPU time of the whole group
 * and not which CPUs it runs on; and that two CPUs can be the two
 * hardware threads of one core, which count as two.
 *
 * The mask is the calling thread's. A thread or process starts with the
 * mask of the thread that made it, so the count that main gets before it
 * starts its workers is theirs too. The mask can change while the program
 * runs, by taskset -p, a cpuset's change or a CPU going offline, and each
 * call asks the kernel again.
 */

/*
 * Count the CPUs the calling thread may run on, the bits of its affinity
 * mask, which taskset and cpusets narrow.
 *
 * Returns error 0 with the count, at least 1, in .value. Otherwise .error
 * is sched_getaffinity's errno, with value 0:
 *
 *   LC_ERR_PERM, LC_ERR_NOSYS and others
 *                  a seccomp filter or a security module refuses the call.
 *   LC_ERR_NOMEM   the kernel is out of memory, or the mapping of a larger
 *                  mask, below, fails, for whatever reason.
 *   LC_ERR_INVAL   the kernel refused a mask of 524,288 CPUs as too small.
 *   LC_ERR_IO      the call gave no mask, or one without a CPU, or more
 *                  bytes than it was asked for. No kernel does that, but a
 *                  seccomp filter that answers with errno 0 can, and a
 *                  tracer.
 *
 * The mask it passes first is 1024 bytes on the caller's stack, a bit for
 * each of 8192 CPUs, the most CPUs that x86_64 and arm64 let a kernel be
 * built for, CONFIG_NR_CPUS. The kernel refuses with EINVAL a mask with
 * fewer bits than the CPUs it could bring online, its nr_cpu_ids, which
 * only a kernel built for more could have: then it doubles the mask, in
 * memory it maps for the call and unmaps after, up to 64 KiB.
 *
 * It makes no system call but sched_getaffinity, and mmap and munmap only
 * for a mask larger than 1024 bytes; it takes no lock, allocates nothing
 * from the heap, keeps no state and reads no thread pointer, so the child
 * of a raw clone, a signal handler, and threads at the same time can call
 * it.
 */
[[nodiscard]] lc_result lc_cpu_count_available(void);

#endif /* LIGHTC_CPU_H */
