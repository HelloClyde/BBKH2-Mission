OUTPUT_ARCH(mips)
ENTRY(h2_entry)
SECTIONS {
    . = 0x81c30040;
    .entry : { KEEP(*(.text.h2_entry)) }
    .text : { *(.text .text.* .gnu.linkonce.t.*) }
    .rodata : { *(.rodata .rodata.* .srodata .srodata.* .gnu.linkonce.r.*) }
    .data : { *(.data .data.* .sdata .sdata.* .gnu.linkonce.d.*) }
    .bss (NOLOAD) : {
        __h2_bss_start = .;
        *(.bss .bss.* .sbss .sbss.* COMMON)
    }
    ASSERT(. <= 0x81d00000, "H2 code overlaps game data")
    /* Only the loader table and offsets 6a2d0..dffff are used in this
       address range. Use the old code gap for the packed game index. */
    .directory 0x81d00040 (NOLOAD) : { *(.directory) }
    ASSERT(. <= 0x81d6a2d0, "index overlaps original constants")
    .pool 0x81de0000 (NOLOAD) : {
        *(.pool)
        . = ALIGN(16);
        __h2_bss_end = .;
        . += 0x18000;
        __stack_top = .;
    }
    ASSERT(h2_entry == 0x81c30040, "H2 entry point moved")
    ASSERT(. <= 0x81f7a000, "H2 image overlaps reserved LCD memory")
    /DISCARD/ : { *(.reginfo .MIPS.abiflags .pdr .comment .gnu.attributes .eh_frame*) }
}
