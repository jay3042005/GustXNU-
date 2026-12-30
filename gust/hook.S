// Runs before a Linux arm64 Image and then enters it exactly as the bootloader would have.
// pack.py puts this behind the Image and points the Image's first branch here.
// MMU and caches are off, x0 is the bootloader's device tree.
.section .entry, "ax"
.global hook
hook:
    adr     x9, saved
    stp     x0, x1, [x9]
    stp     x2, x3, [x9, #16]
    mov     x10, sp
    stp     x10, x30, [x9, #32]
    mrs     x11, CurrentEL
    cmp     x11, #(2 << 2)
    b.eq    1f
    mrs     x12, vbar_el1
    adrp    x13, vectors
    add     x13, x13, :lo12:vectors
    msr     vbar_el1, x13
    b       2f
1:  mrs     x12, vbar_el2
    adrp    x13, vectors
    add     x13, x13, :lo12:vectors
    msr     vbar_el2, x13
2:  str     x12, [x9, #48]
    isb
    adrp    x13, stack_top
    add     sp, x13, :lo12:stack_top
    bl      hook_main

leave:
    adr     x9, saved
    ldr     x12, [x9, #48]
    mrs     x11, CurrentEL
    cmp     x11, #(2 << 2)
    b.eq    3f
    msr     vbar_el1, x12
    b       4f
3:  msr     vbar_el2, x12
4:  isb
    ldp     x10, x30, [x9, #32]
    mov     sp, x10
    // Image start = here - its distance, both filled in by pack.py
    adr     x16, hook
    ldr     x17, distance
    sub     x16, x16, x17
    ldr     x17, kernel_entry
    add     x16, x16, x17
    ldp     x2, x3, [x9, #16]
    ldp     x0, x1, [x9]
    br      x16

// Any exception: note it once, then start Linux anyway.
fault:
    adrp    x13, stack_top
    add     sp, x13, :lo12:stack_top
    adr     x9, saved
    ldr     x10, [x9, #56]
    cbnz    x10, leave
    mov     x10, #1
    str     x10, [x9, #56]
    mrs     x11, CurrentEL
    cmp     x11, #(2 << 2)
    b.eq    5f
    mrs     x0, esr_el1
    mrs     x1, elr_el1
    mrs     x2, far_el1
    b       6f
5:  mrs     x0, esr_el2
    mrs     x1, elr_el2
    mrs     x2, far_el2
6:  bl      hook_fault
    b       leave

    .balign 8
.global distance, kernel_entry
    .ascii  "GUSTHOOK"
distance:       .quad 0
kernel_entry:   .quad 0
saved:          .fill 8, 8, 0

    .balign 2048
vectors:
    .rept 16
    .balign 128
    b       fault
    .endr
    .balign 128

    .balign 4096
    .fill 16384, 1, 0
stack_top:
