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
    adr     x1, hook
    ldr     x2, payload
    cbz     x2, 0f
    add     x2, x1, x2
0:  mov     x1, x2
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

// cached_crc(at, end, tables): CRC-32 as zlib has it. With the MMU off every read goes to the memory by itself, too slow
// for a gigabyte. So the MMU and the data cache are on for this loop; it only reads, and touches no stack.
.arch_extension crc
.global cached_crc
cached_crc:
    mrs     x9, sctlr_el1
    mrs     x10, mair_el1
    mrs     x11, tcr_el1
    mrs     x12, ttbr0_el1
    ldr     x13, =0x44ff            // 0: normal memory, cached. 1: not cached
    msr     mair_el1, x13
    ldr     x13, =0x200990019       // 39 bits, 4 KB pages, only TTBR0, 40-bit addresses
    msr     tcr_el1, x13
    msr     ttbr0_el1, x2
    dsb     sy
    isb
    tlbi    vmalle1
    ic      iallu
    dsb     sy
    isb
    mov     x13, #0x1005            // MMU, data cache, instruction cache
    orr     x13, x9, x13
    bic     x13, x13, #(1 << 19)
    msr     sctlr_el1, x13
    isb
    mov     w3, #-1
1:  ldp     x4, x5, [x0]
    ldp     x6, x7, [x0, #16]
    ldp     x14, x15, [x0, #32]
    ldp     x16, x17, [x0, #48]
    prfm    pldl1strm, [x0, #512]
    add     x0, x0, #64
    crc32x  w3, w3, x4
    crc32x  w3, w3, x5
    crc32x  w3, w3, x6
    crc32x  w3, w3, x7
    crc32x  w3, w3, x14
    crc32x  w3, w3, x15
    crc32x  w3, w3, x16
    crc32x  w3, w3, x17
    cmp     x0, x1
    b.lo    1b
    dsb     sy
    msr     sctlr_el1, x9
    isb
    msr     ttbr0_el1, x12
    msr     tcr_el1, x11
    msr     mair_el1, x10
    isb
    tlbi    vmalle1
    ic      iallu
    dsb     sy
    isb
    mvn     w0, w3
    ret
    .ltorg

// start_xnu(entry, boot_args): EL1h, MMU and caches off, as the bootloader left them.
.global start_xnu
start_xnu:
    msr     daifset, #0xf
    mov     x16, x0
    mov     x0, x1
    ic      iallu
    dsb     sy
    isb
    br      x16

// XNU comes here when it panics or its time is up (osfmk/arm64/loader_return.c): this 2 MB block mapped 1:1, or
// the MMU off. x0 = its log, x1 = length, x2 = reason, x3 = code or ESR, x4 = ELR, x5 = FAR.
xnu_return:
    msr     daifset, #0xf
    mrs     x9, sctlr_el1
    bic     x9, x9, #0x1
    bic     x9, x9, #0x4
    bic     x9, x9, #0x1000
    msr     sctlr_el1, x9
    isb
    ic      iallu
    tlbi    vmalle1
    dsb     sy
    isb
    adrp    x9, vectors
    add     x9, x9, :lo12:vectors
    msr     vbar_el1, x9
    isb
    adrp    x9, stack_top
    add     sp, x9, :lo12:stack_top
    b       xnu_returned

    .balign 8
    .ascii  "GUSTHOOK"
distance:       .quad 0
kernel_entry:   .quad 0
payload:        .quad 0                     // from hook, 0: none
                .quad xnu_return - hook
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
