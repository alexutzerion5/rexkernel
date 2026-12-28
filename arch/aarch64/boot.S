.section .text.boot, "ax"
.global _start
.extern kmain
.extern aarch64_vectors
.extern _bss_start
.extern _bss_end
.extern boot_stack_top

_start:
    /* Mask DAIF interrupts during early boot */
    msr daifset, #0xf

    /* Check CurrentEL (bits [3:2]): EL2 = 8, EL1 = 4 */
    mrs x0, CurrentEL
    and x0, x0, #0xC
    cmp x0, #8
    b.ne el1_entry

    /* Drop from EL2 to EL1h (AArch64) */
    mov x0, #(1 << 31)            /* HCR_EL2.RW = 1 (EL1 is AArch64) */
    msr hcr_el2, x0
    mov x0, #0x3C5                /* DAIF masked, EL1h */
    msr spsr_el2, x0
    adr x0, el1_entry
    msr elr_el2, x0
    eret

el1_entry:
    /* Enable FP/SIMD (CPACR_EL1.FPEN = 0b11) */
    mov x0, #(3 << 20)
    msr cpacr_el1, x0
    isb

    /* Zero .bss */
    ldr x0, =_bss_start
    ldr x1, =_bss_end
1:
    cmp x0, x1
    b.hs 2f
    str xzr, [x0], #8
    b 1b
2:
    /* Set up 16-byte aligned kernel stack */
    ldr x0, =boot_stack_top
    mov sp, x0

    /* Install EL1 exception vector table */
    ldr x0, =aarch64_vectors
    msr vbar_el1, x0
    isb

    /* Jump to C kernel */
    bl kmain

3:
    wfe
    b 3b
