OUTPUT_FORMAT(elf32-i386)
ENTRY(driver_entry)

SECTIONS {
    .text : {
        *(.text)
        *(.text.*)
        *(.drv_entry)
    }

    .rodata : {
        *(.rodata)
        *(.rodata.*)
    }

    .data : {
        *(.data)
        *(.data.*)
    }

    .drv_meta : {
        KEEP(*(.drv_meta))
    }

    .bss : {
        *(.bss)
        *(.bss.*)
        *(COMMON)
    }

    /DISCARD/ : {
        *(.eh_frame)
        *(.comment)
        *(.note.*)
        *(.got)
        *(.got.plt)
        *(.eh_frame_hdr)
    }
}