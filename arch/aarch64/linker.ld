ENTRY(_start)

SECTIONS {
    . = 0x40080000;

    .text ALIGN(4K) : {
        KEEP(*(.text.boot))
        *(.text .text.*)
    }

    .rodata ALIGN(4K) : {
        *(.rodata .rodata.*)
    }

    .data ALIGN(4K) : {
        *(.data .data.*)
    }

    .bss ALIGN(4K) : {
        _bss_start = .;
        *(COMMON)
        *(.bss .bss.*)
        _bss_end = .;
    }

    . = ALIGN(16);
    boot_stack_bottom = .;
    . += 32K;
    boot_stack_top = .;

    . = ALIGN(4K);
    _pmm_pool_start = .;
    . += 16M;
    _pmm_pool_end = .;

    /DISCARD/ : {
        *(.comment)
        *(.eh_frame)
        *(.note.*)
    }
}
