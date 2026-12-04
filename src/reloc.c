/*
 * reloc.c — a static PIE's relocation of itself, at its entry, _start_pie.
 *
 * A program linked with -static-pie (configure's --pie, lightc.pc's
 * libs_pie, the linker scripts lightc-pie.ld and lightc-tiny-pie.ld) is
 * an ET_DYN with no PT_INTERP: the kernel maps it at a random base and
 * enters it with nothing relocated. Every word that holds an address
 * of the program, a pointer in .data, a table of function pointers, a GOT
 * entry such as those of _start's weak hooks, is still the address the
 * link gave it, from 0. The linker lists each such word in the dynamic
 * section's tables: DT_RELA, whose R_*_RELATIVE entries say "base +
 * addend", and DT_RELR, ld -z pack-relative-relocs' bitmaps of the words
 * that get the base added. A static PIE enters at _start_pie
 * (arch/<arch>/start_pie.S), which calls lc_start_relocate to apply them
 * and then goes on as _start, so they are applied before _start reads its
 * first GOT entry, and so before every hook, the thread pointer and
 * anything that reads a global. Only a static PIE links this file, by
 * _start_pie's reference: a program that is not a PIE enters at _start,
 * which names neither.
 *
 * So it reads no global and calls no function: it finds everything from
 * the two arguments _start_pie gives it, the stack the kernel left and the
 * address of the program's own dynamic section, which _start_pie computes
 * PC relative and so needs no relocation. It makes no system call. It is
 * compiled without the stack protector, whose canary is not yet set, and
 * without the sanitizers' checks: the attributes below say so whatever the
 * flags. configure's reloc.check fails the build when the object has a
 * relocation in its code, other than a PC-relative one to its own sections.
 *
 * The load base. The kernel gives the address of the program headers,
 * AT_PHDR, in the auxiliary vector, which follows argv and envp on the
 * stack. The PT_DYNAMIC header's p_vaddr is the link-time address of the
 * dynamic section, and `dynamic` its address now, which _start_pie
 * computes PC relative, so the base is their difference: no word that
 * needs relocating is read to find it. AT_PHDR is the headers' address
 * only where a PT_LOAD maps them, as the FILEHDR PHDRS of the PIE
 * scripts' text segment do: a PIE linked with a script of its own must map
 * them too (lightc-pie.ld lists what such a script holds). A program that
 * enters at _start_pie is a PIE, whose link defined _DYNAMIC, so one with
 * no AT_PHDR or no PT_DYNAMIC header was linked wrong, and it stops, as
 * below, rather than run with its addresses unrelocated.
 *
 * What it applies. R_X86_64_RELATIVE or R_AARCH64_RELATIVE of DT_RELA, and
 * the R_*_NONE entries GNU ld leaves in a table it sized larger than it
 * filled, which have no target. Every word DT_RELR names. A static PIE of
 * lightc needs no other: it imports nothing, has no PLT and no TLS, and
 * an undefined weak reference is 0 with no relocation. Any other type,
 * a DT_JMPREL table, a DT_REL table, which keeps each addend in the word
 * it relocates, as lld -z rel makes, or an entry size that is not the
 * ELF64 one, would leave a word the program later follows to a wrong
 * address, so the program stops there, with the trap instruction of
 * __builtin_trap: ud2 on x86_64 (SIGILL) and brk on aarch64 (SIGTRAP).
 * configure's links and ci/consumer.sh refuse such a program when it
 * links, so this is the last line, for a program linked some other way.
 *
 * It does not make the relocated words read-only afterwards: the PIE
 * linker scripts make no PT_GNU_RELRO, which would take an mprotect before
 * main, and a static executable's lightc.ld leaves the same words, the
 * input sections .data.rel.ro, writable in its .data (see lightc-pie.ld).
 */

#include <lightc/memory.h>   /* LC_AT_* */
#include "kernel.h"          /* Elf64_*, PT_DYNAMIC, DT_*, R_* */

/* The attribute no_stack_protector keeps the stack protector out of
 * lc_start_relocate whatever the flags, and a compiler that did not know
 * it would only warn and build one that reads the canary before it is
 * set, on x86_64 at %fs:0x28 with no thread pointer: so one that does not
 * know it builds nothing. It is spelled __attribute__((no_stack_protector)),
 * which GCC and clang have both known since their version 11. */
#if !defined(__has_attribute)
#error "lightc: this compiler has no __has_attribute, to say it knows __attribute__((no_stack_protector)), which src/reloc.c needs"
#elif !__has_attribute(no_stack_protector)
#error "lightc: this compiler does not know __attribute__((no_stack_protector)), which src/reloc.c needs"
#endif

#if defined(__x86_64__)
#define RELOC_NONE     R_X86_64_NONE
#define RELOC_RELATIVE R_X86_64_RELATIVE
#elif defined(__aarch64__)
#define RELOC_NONE     R_AARCH64_NONE
#define RELOC_RELATIVE R_AARCH64_RELATIVE
#endif

/* The bits of a DT_RELR bitmap entry that name words: all but the tag. */
#define RELR_BITS (8 * sizeof(uint64_t) - 1)

void lc_start_relocate(const uint64_t *stack, const Elf64_Dyn *dynamic);

/* Applies the program's own relative relocations, with `stack` the stack
 * the kernel left at entry (argc, argv, envp, the auxiliary vector) and
 * `dynamic` the address of the program's dynamic section now: see above. */
[[gnu::no_sanitize("undefined"), gnu::no_instrument_function]] __attribute__((no_stack_protector))
void lc_start_relocate(const uint64_t *stack, const Elf64_Dyn *dynamic) {
    /* argc, then argv's argc pointers and NULL, then envp to its NULL,
     * then the auxiliary vector. */
    const uint64_t *word = stack + 1 + stack[0] + 1;
    while (*word != 0) word++;
    word++;
    uint64_t phdr = 0, phnum = 0, phent = sizeof(Elf64_Phdr);
    for (; word[0] != LC_AT_NULL; word += 2) {
        if (word[0] == LC_AT_PHDR) phdr = word[1];
        else if (word[0] == LC_AT_PHNUM) phnum = word[1];
        else if (word[0] == LC_AT_PHENT) phent = word[1];
    }
    if (phdr == 0) __builtin_trap();

    const Elf64_Phdr *dynamic_header = NULL;
    for (uint64_t i = 0; i < phnum; i++) {
        const Elf64_Phdr *ph = (const Elf64_Phdr *)(uintptr_t)(phdr + i * phent);
        if (ph->p_type == PT_DYNAMIC) {
            dynamic_header = ph;
            break;
        }
    }
    if (dynamic_header == NULL) __builtin_trap();
    uintptr_t base = (uintptr_t)dynamic - (uintptr_t)dynamic_header->p_vaddr;

    uint64_t rela = 0, rela_size = 0, rela_entry = sizeof(Elf64_Rela);
    uint64_t relr = 0, relr_size = 0, relr_entry = sizeof(uint64_t);
    uint64_t plt_size = 0, rel = 0;
    for (const Elf64_Dyn *d = dynamic; d->d_tag != DT_NULL; d++) {
        if (d->d_tag == DT_RELA) rela = d->d_un.d_ptr;
        else if (d->d_tag == DT_RELASZ) rela_size = d->d_un.d_val;
        else if (d->d_tag == DT_RELAENT) rela_entry = d->d_un.d_val;
        else if (d->d_tag == DT_RELR) relr = d->d_un.d_ptr;
        else if (d->d_tag == DT_RELRSZ) relr_size = d->d_un.d_val;
        else if (d->d_tag == DT_RELRENT) relr_entry = d->d_un.d_val;
        else if (d->d_tag == DT_PLTRELSZ) plt_size = d->d_un.d_val;
        else if (d->d_tag == DT_REL || d->d_tag == DT_RELSZ || d->d_tag == DT_RELENT)
            rel = 1;
    }
    if (plt_size != 0 || rel != 0 || rela_entry != sizeof(Elf64_Rela) ||
        relr_entry != sizeof(uint64_t))
        __builtin_trap();

    /* DT_RELR: an even entry is the link-time address of a word to
     * relocate; an odd one is a bitmap of the RELR_BITS words that follow
     * the last word relocated so far, bit n (from 1) naming word n - 1,
     * and a further bitmap goes on RELR_BITS words later. */
    uint64_t *where = NULL;
    const uint64_t *relr_table = (const uint64_t *)(base + relr);
    for (uint64_t i = 0; relr != 0 && i < relr_size / sizeof(uint64_t); i++) {
        uint64_t entry = relr_table[i];
        if ((entry & 1) == 0) {
            where = (uint64_t *)(base + entry);
            *where++ += base;
        } else {
            if (where == NULL) __builtin_trap();    /* a bitmap before any address */
            uint64_t *p = where;
            for (entry >>= 1; entry != 0; entry >>= 1, p++)
                if (entry & 1) *p += base;
            where += RELR_BITS;
        }
    }

    /* DT_RELA: base + addend into each R_*_RELATIVE entry's word. */
    const Elf64_Rela *rela_table = (const Elf64_Rela *)(base + rela);
    for (uint64_t i = 0; rela != 0 && i < rela_size / sizeof(Elf64_Rela); i++) {
        uint32_t type = (uint32_t)ELF64_R_TYPE(rela_table[i].r_info);
        if (type == RELOC_RELATIVE)
            *(uint64_t *)(base + rela_table[i].r_offset) = base + (uint64_t)rela_table[i].r_addend;
        else if (type != RELOC_NONE)
            __builtin_trap();
    }
}
