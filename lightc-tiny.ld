/*
 * lightc — tiny linker script
 * Two segments, minimal alignment waste, plus a non-executable stack, and
 * a note segment for the build ID inside the text one.
 */

ENTRY(_start)

/* A static PIE links with lightc-tiny-pie.ld, whose entry, _start_pie,
 * relocates it. Linked with this script, it would enter at _start and run
 * with nothing relocated, so the link of a PIE, which defines _DYNAMIC,
 * fails. */
ASSERT(!DEFINED(_DYNAMIC),
       "lightc: lightc-tiny.ld links a static executable; a static PIE links with lightc-tiny-pie.ld, which enters at _start_pie")

PHDRS
{
    text  PT_LOAD FLAGS(5);          /* R+X */
    data  PT_LOAD FLAGS(6);          /* R+W */
    note  PT_NOTE FLAGS(4);          /* R: the build ID */
    stack PT_GNU_STACK FLAGS(6);     /* non-executable stack */
}

SECTIONS
{
    . = 0x400000 + SIZEOF_HEADERS;

    /* --gc-sections, which lightc's link flags pass, drops each input
     * section that nothing reachable from _start refers to: KEEP holds the
     * build ID, the TLS, constructor and destructor sections the ASSERTs
     * look at, and .lightc_abi. lightc.ld says more. */

    /* The build ID that --build-id writes, which lightc's link flags ask
     * for: first in the text segment, so it lies in the file's first page,
     * which a core dump keeps of each mapping of an ELF file, and a crash
     * report or a debug file can be matched to the build. Every other note
     * is discarded below; this rule comes first, so it wins. */
    .note.gnu.build-id : { KEEP(*(.note.gnu.build-id)) } :text :note

    .text   : { *(.text) *(.text.*) } :text
    .rodata : { *(.rodata) *(.rodata.*) } :text

    /* Next max-page in the address space, same offset within the page: the RW
     * segment never shares a (up to 64 KiB) page with R+X text, yet needs no
     * file padding. */
    . = ALIGN(CONSTANT(MAXPAGESIZE)) + (. & (CONSTANT(MAXPAGESIZE) - 1));

    .data : { *(.data) *(.data.*) } :data
    /* At least one byte, so that the RW PT_LOAD has an address even in a
     * program with no data (see lightc.ld). */
    .bss  : { *(.bss) *(.bss.*) *(COMMON) . = MAX(., 1); } :data

    /* No PT_TLS, constructors or destructors: these must stay empty. */
    .tdata         : { KEEP(*(.tdata)) KEEP(*(.tdata.*)) } :data
    .tbss          : { KEEP(*(.tbss)) KEEP(*(.tbss.*)) KEEP(*(.tcommon)) } :data
    .preinit_array : { KEEP(*(.preinit_array)) } :data
    .init_array    : { KEEP(*(.init_array)) KEEP(*(.init_array.*))
                       KEEP(*(.ctors)) KEEP(*(.ctors.*)) } :data
    .fini_array    : { KEEP(*(.fini_array)) KEEP(*(.fini_array.*))
                       KEEP(*(.dtors)) KEEP(*(.dtors.*)) } :data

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
        *(.gnu.hash)
        *(.gnu.property)
    }
}
