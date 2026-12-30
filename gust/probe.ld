ENTRY(gust_display)
SECTIONS {
    . = 0;
    .text : { *(.entry) *(.text*) }
    .rodata : { *(.rodata*) }
    .data : { *(.data*) *(.bss*) *(.got*) }
    /DISCARD/ : { *(.note*) *(.comment*) *(.eh_frame*) }
    ASSERT(gust_display == 0, "entry must be the first byte")
    ASSERT(SIZEOF(.data) == 0, "probe must not require writable global data")
}
