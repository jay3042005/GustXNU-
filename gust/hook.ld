ENTRY(hook)
SECTIONS {
    . = 0;
    .text : { *(.entry) *(.text*) }
    .rodata : { *(.rodata*) }
    .data : { *(.data*) *(.bss*) *(.got*) }
    /DISCARD/ : { *(.note*) *(.comment*) *(.eh_frame*) }
    ASSERT(hook == 0, "entry must be the first byte")
    ASSERT(SIZEOF(.data) == 0, "no writable data outside the entry file")
}
