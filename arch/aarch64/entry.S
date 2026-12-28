.section .text
.extern rex_syscall_dispatch
.extern aarch64_exception_handler

/*
 * void hal_context_switch(hal_context_t *old_ctx [x0], const hal_context_t *new_ctx [x1])
 * Saves/restores only callee-saved registers (x19..x30, sp).
 */
.global hal_context_switch
.align 4
hal_context_switch:
    stp x19, x20, [x0, #0]
    stp x21, x22, [x0, #16]
    stp x23, x24, [x0, #32]
    stp x25, x26, [x0, #48]
    stp x27, x28, [x0, #64]
    stp x29, x30, [x0, #80]
    mov x2, sp
    str x2,       [x0, #96]

    ldp x19, x20, [x1, #0]
    ldp x21, x22, [x1, #16]
    ldp x23, x24, [x1, #32]
    ldp x25, x26, [x1, #48]
    ldp x27, x28, [x1, #64]
    ldp x29, x30, [x1, #80]
    ldr x2,       [x1, #96]
    mov sp, x2
    ret

/*
 * EL1 Exception Vector Table (must be 2048-byte aligned; 16 entries x 128 bytes)
 */
.macro VEC_ENTRY label
.align 7
    b \label
.endm

.section .text.vectors, "ax"
.align 11
.global aarch64_vectors
aarch64_vectors:
    /* Current EL with SP0 */
    VEC_ENTRY el1_fault_common
    VEC_ENTRY el1_fault_common
    VEC_ENTRY el1_fault_common
    VEC_ENTRY el1_fault_common

    /* Current EL with SPx */
    VEC_ENTRY el1_sync_handler
    VEC_ENTRY el1_fault_common
    VEC_ENTRY el1_fault_common
    VEC_ENTRY el1_fault_common

    /* Lower EL using AArch64 */
    VEC_ENTRY el1_sync_handler
    VEC_ENTRY el1_fault_common
    VEC_ENTRY el1_fault_common
    VEC_ENTRY el1_fault_common

    /* Lower EL using AArch32 */
    VEC_ENTRY el1_fault_common
    VEC_ENTRY el1_fault_common
    VEC_ENTRY el1_fault_common
    VEC_ENTRY el1_fault_common

/*
 * Synchronous exception handler with ultra-fast SVC (#0) dispatch path.
 * Syscall ABI: x8 = num, x0..x3 = a0..a3, return in x0.
 */
.align 4
el1_sync_handler:
    /* Inspect ESR_EL1.EC (bits [31:26]); 0x15 = SVC from AArch64 */
    mrs x9, esr_el1
    lsr x9, x9, #26
    cmp x9, #0x15
    b.ne el1_fault_common

    /* Fast SVC path: save minimal frame (fp, lr, elr_el1, spsr_el1) */
    sub sp, sp, #32
    stp x29, x30, [sp, #0]
    mrs x9, elr_el1
    mrs x10, spsr_el1
    stp x9, x10, [sp, #16]

    /* Shuffle args for C: rex_syscall_dispatch(x0=num, x1=a0, x2=a1, x3=a2, x4=a3) */
    mov x4, x3
    mov x3, x2
    mov x2, x1
    mov x1, x0
    mov x0, x8

    bl rex_syscall_dispatch

    /* Restore minimal frame & return via eret (return value already in x0) */
    ldp x9, x10, [sp, #16]
    msr elr_el1, x9
    msr spsr_el1, x10
    ldp x29, x30, [sp, #0]
    add sp, sp, #32
    eret

/* Full fault frame save & dump */
.align 4
el1_fault_common:
    sub sp, sp, #272
    stp x0,  x1,  [sp, #0]
    stp x2,  x3,  [sp, #16]
    stp x4,  x5,  [sp, #32]
    stp x6,  x7,  [sp, #48]
    stp x8,  x9,  [sp, #64]
    stp x10, x11, [sp, #80]
    stp x12, x13, [sp, #96]
    stp x14, x15, [sp, #112]
    stp x16, x17, [sp, #128]
    stp x18, x19, [sp, #144]
    stp x20, x21, [sp, #160]
    stp x22, x23, [sp, #176]
    stp x24, x25, [sp, #192]
    stp x26, x27, [sp, #208]
    stp x28, x29, [sp, #224]
    mrs x9,  elr_el1
    stp x30, x9,  [sp, #240]
    mrs x10, esr_el1
    mrs x11, far_el1
    stp x10, x11, [sp, #256]

    mov x0, sp
    bl aarch64_exception_handler
1:
    wfe
    b 1b
