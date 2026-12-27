/*
 * The Pit Stop bundle's ld/ps5-pie.ld + ld/ps5-pie-unwind.ld (ps5-native-app-boilerplate, Copyright (C) 2026
 * BlackBearReloaded; PS5 Vulkan compatibility probe, Copyright (C) 2026 Mihawk-99; GPL-3.0-or-later), with:
 * - a PT_TLS header and .tdata/.tbss aligned to 32 before .data, as Longshot Oberon's ps5/tools/ps5-pie-tls.ld
 *   (GPL-3.0-or-later): the shader translator's NativeAOT runtime (build/xlate-ps5/xlate_aot.o) has native thread-locals,
 *   lld refuses STT_TLS symbols without a PT_TLS segment, and the console's loader refuses one aligned past 32;
 * - NativeAOT's sections as output sections of their own names, so lld defines the __start_/__stop_ symbols its
 *   bootstrapper (libbootstrapperdll.o) looks for: __managedcode and __unbox in the code, __modules in the data;
 * - __aot_image_base and __aot_text_end for runtime/platform_ps5/aot_glibc_shim.c's dl_iterate_phdr and dladdr.
 */

OUTPUT_FORMAT("elf64-x86-64")
OUTPUT_ARCH(i386:x86-64)

PHDRS {
    text PT_LOAD FLAGS (0x5);
    ro PT_LOAD FLAGS (0x4);
    relro PT_LOAD FLAGS (0x6);
    data PT_LOAD FLAGS (0x6);
    dynamic PT_DYNAMIC FLAGS (0x6);
    tls PT_TLS FLAGS (0x4);
}

SECTIONS {
    .text 0 : ALIGN(CONSTANT(MAXPAGESIZE)) {
        QUAD(0xcccccccccccccccc)
        QUAD(0xcccccccccccccccc)
        *(.text .text.*)
        *(.plt .plt.*)
    } : text
    __managedcode : { KEEP(*(__managedcode)) } : text
    __unbox : { KEEP(*(__unbox)) } : text
    __aot_text_end = .;
    __aot_image_base = ADDR(.text);

    .eh_frame_hdr : ALIGN(CONSTANT(MAXPAGESIZE)) {
        KEEP(*(.eh_frame_hdr))
    } : ro
    .eh_frame : { KEEP(*(.eh_frame)) } : ro
    .gcc_except_table : { *(.gcc_except_table .gcc_except_table.*) } : ro
    .rodata : { *(.rodata .rodata.*) } : ro
    .dotnet_eh_table : { KEEP(*(.dotnet_eh_table)) } : ro

    . = ALIGN(CONSTANT(MAXPAGESIZE));
    .data.rel.ro : {
        *(.data.rel.ro .data.rel.ro.*)
    } : relro
    .got : { *(.got) } : relro
    .got.plt : { *(.got.plt) } : relro
    .preinit_array : {
        PROVIDE_HIDDEN(__preinit_array_start = .);
        KEEP(*(.preinit_array))
        PROVIDE_HIDDEN(__preinit_array_end = .);
    } : relro
    .init_array : {
        PROVIDE_HIDDEN(__init_array_start = .);
        KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*) SORT_BY_INIT_PRIORITY(.ctors.*)))
        KEEP(*(.init_array .ctors))
        PROVIDE_HIDDEN(__init_array_end = .);
    } : relro
    .fini_array : {
        PROVIDE_HIDDEN(__fini_array_start = .);
        KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*) SORT_BY_INIT_PRIORITY(.dtors.*)))
        KEEP(*(.fini_array .dtors))
        PROVIDE_HIDDEN(__fini_array_end = .);
    } : relro

    /* Kept only long enough for the converter to read and rewrite them. */
    .dynsym : { *(.dynsym) } : relro
    .gnu.hash : { *(.gnu.hash) } : relro
    .dynstr : { *(.dynstr) } : relro
    .rela.dyn : { *(.rela.dyn) } : relro
    .rela.plt : { *(.rela.plt) } : relro

    . = ALIGN(CONSTANT(MAXPAGESIZE));
    .dynamic : {
        *(.dynamic)
    } : data : dynamic
    .tdata : ALIGN(32) { *(.tdata .tdata.* .gnu.linkonce.td.*) } : data : tls
    .tbss : ALIGN(32) { *(.tbss .tbss.* .gnu.linkonce.tb.*) *(.tcommon) } : data : tls
    .data : { *(.data .data.*) } : data
    __modules : { KEEP(*(__modules)) } : data
    .bss : {
        *(.bss .bss.*)
        *(COMMON)
    } : data
    .hydrated (NOLOAD) : { *(.hydrated) } : data
}

PROVIDE(__eh_frame_start = ADDR(.eh_frame));
PROVIDE(__eh_frame_end = ADDR(.eh_frame) + SIZEOF(.eh_frame));
PROVIDE(__eh_frame_hdr_start = ADDR(.eh_frame_hdr));
PROVIDE(__eh_frame_hdr_end = ADDR(.eh_frame_hdr) + SIZEOF(.eh_frame_hdr));
