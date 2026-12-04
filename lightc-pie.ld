/*
 * lightc — linker script for a static PIE (-static-pie)
 * lightc.ld's layout, linked at 0 for the kernel to map at a random base:
 * two segments, text (R+X) and data (R+W), a note segment for the build
 * ID inside the text one, a non-executable stack, and the dynamic segment
 * that the program's relocation of itself reads (src/reloc.c).
 *
 * A script of a program's own that links a static PIE of lightc holds
 * what this one does for it:
 *   - the entry _start_pie, by ENTRY(_start_pie), or by the link's
 *     -e _start_pie, which lightc.pc's libs_pie pass whatever script
 *     follows them;
 *   - the ELF and program headers in the first PT_LOAD (FILEHDR PHDRS),
 *     as the relocation reads the headers at AT_PHDR, which is their
 *     address only where a PT_LOAD maps them;
 *   - a PT_DYNAMIC header for .dynamic, in a PT_LOAD;
 *   - .rela.dyn and .relr.dyn in a PT_LOAD, and each word they relocate
 *     in a writable one: -static-pie's -z text fails the link of a
 *     relocation in the text;
 *   - and the ASSERTs below.
 * A link with no -T at all takes the linker's built-in script, which
 * enters at _start: it needs -e _start_pie too. A static PIE that enters
 * at _start runs with nothing relocated, and no check of the link sees it.
 */

ENTRY(_start_pie)

/* _start_pie, in liblightc.a's start_pie.o, relocates the program and goes
 * on as _start. Naming it the entry takes start_pie.o out of the library,
 * and reloc.o and start.o with it. ld only warns of an entry it does not
 * find, and enters at the start of .text, so a link that has no
 * _start_pie, as against a liblightc.a older than the script, fails here
 * instead. */
ASSERT(DEFINED(_start_pie),
       "lightc: a static PIE enters at _start_pie, of liblightc.a's start_pie.o, which the link lacks")

PHDRS
{
    /* From the ELF header on: AT_PHDR, which the relocation reads, is the
     * address of the program headers only where a PT_LOAD maps them. */
    text    PT_LOAD FILEHDR PHDRS FLAGS(5);  /* R+X */
    data    PT_LOAD FLAGS(6);                /* R+W */
    dynamic PT_DYNAMIC FLAGS(6);             /* RW: the dynamic section */
    note    PT_NOTE FLAGS(4);                /* R: the build ID */
    stack   PT_GNU_STACK FLAGS(6);           /* non-executable stack */
}

SECTIONS
{
    . = SIZEOF_HEADERS;

    /* --gc-sections, KEEP and the build ID as in lightc.ld, which says
     * more. The build ID comes first after the headers, so it lies in the
     * file's first page. */
    .note.gnu.build-id : { KEEP(*(.note.gnu.build-id)) } :text :note

    /* What -static-pie makes for the dynamic section: a symbol table with
     * no symbol but the null one, its string table and hash table, which
     * nothing reads, and the relocations, which _start_pie applies. A static
     * PIE of lightc has only relative relocations, in DT_RELA, or packed in
     * DT_RELR where the link passes -z pack-relative-relocs. */
    .gnu.hash : { *(.gnu.hash) } :text
    .hash     : { *(.hash) } :text
    .dynsym   : { *(.dynsym) } :text
    .dynstr   : { *(.dynstr) } :text
    .rela.dyn : { *(.rela.*) } :text
    .relr.dyn : { *(.relr.dyn) } :text

    .text : {
        *(.text)
        *(.text.*)
    } :text

    .rodata : {
        *(.rodata)
        *(.rodata.*)
    } :text

    /* Next max-page in the address space, same offset within the page, as
     * in lightc.ld. */
    . = ALIGN(CONSTANT(MAXPAGESIZE)) + (. & (CONSTANT(MAXPAGESIZE) - 1));

    /* The words the relocation writes and the program then only reads:
     * the constant data that holds addresses, such as a const table of
     * function pointers, which a PIE cannot keep in .rodata, the dynamic
     * section and the GOT. They stay writable, as the same input sections
     * do in lightc.ld's .data: there is no PT_GNU_RELRO, which would take
     * an mprotect before main, that a program that needs nothing does not
     * make, and up to a page of padding in the file. */
    .data.rel.ro : {
        *(.data.rel.ro.local .data.rel.ro.local.*)
        *(.data.rel.ro .data.rel.ro.*)
    } :data
    .dynamic  : { *(.dynamic) } :data :dynamic
    .got      : { *(.got) *(.igot) } :data
    .got.plt  : { *(.got.plt) *(.igot.plt) } :data

    .data : {
        *(.data)
        *(.data.*)
    } :data

    /* At least one byte, as in lightc.ld. */
    .bss : {
        *(.bss)
        *(.bss.*)
        *(COMMON)
        . = MAX(., 1);
    } :data

    /* No PT_TLS, constructors or destructors, as in lightc.ld. */
    .tdata : {
        KEEP(*(.tdata))
        KEEP(*(.tdata.*))
    } :data

    .tbss : {
        KEEP(*(.tbss))
        KEEP(*(.tbss.*))
        KEEP(*(.tcommon))
    } :data

    .preinit_array : {
        KEEP(*(.preinit_array))
    } :data

    .init_array : {
        KEEP(*(.init_array))
        KEEP(*(.init_array.*))
        KEEP(*(.ctors))
        KEEP(*(.ctors.*))
    } :data

    .fini_array : {
        KEEP(*(.fini_array))
        KEEP(*(.fini_array.*))
        KEEP(*(.dtors))
        KEEP(*(.dtors.*))
    } :data

    ASSERT(SIZEOF(.tdata) + SIZEOF(.tbss) == 0,
           "lightc: thread_local is not supported (no PT_TLS); use lc_tls_* instead")
    ASSERT(SIZEOF(.preinit_array) + SIZEOF(.init_array) == 0,
           "lightc: constructors are not supported (_start never runs .preinit_array or .init_array)")
    ASSERT(SIZEOF(.fini_array) == 0,
           "lightc: destructors are not supported (nothing runs .fini_array)")

    /* The ABI tag's references, which only KEEP holds through
     * --gc-sections, so that the link checks them (see lightc.ld). */
    .lightc_abi 0 : { KEEP(*(.lightc_abi)) }

    /DISCARD/ : {
        *(.note.*)
        *(.comment)
        *(.eh_frame)
        *(.eh_frame_hdr)
        *(.gnu.property)
        *(.interp)
    }
}
