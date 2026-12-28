.section .text
.code64

/*
 * void hal_context_switch(hal_context_t *old_ctx [%rdi], const hal_context_t *new_ctx [%rsi])
 * Saves/restores only callee-saved registers (64 bytes = 1 cache line).
 */
.global hal_context_switch
.align 16
hal_context_switch:
    mov %rbx,  0(%rdi)
    mov %rbp,  8(%rdi)
    mov %r12, 16(%rdi)
    mov %r13, 24(%rdi)
    mov %r14, 32(%rdi)
    mov %r15, 40(%rdi)
    lea 8(%rsp), %rax
    mov %rax, 48(%rdi)
    mov (%rsp), %rax
    mov %rax, 56(%rdi)

    mov  0(%rsi), %rbx
    mov  8(%rsi), %rbp
    mov 16(%rsi), %r12
    mov 24(%rsi), %r13
    mov 32(%rsi), %r14
    mov 40(%rsi), %r15
    mov 48(%rsi), %rsp
    jmp *56(%rsi)

/*
 * Hardware SYSCALL entry point (loaded into IA32_LSTAR).
 * Supports BOTH Ring 0 fast-path syscalls (g_in_user_mode == 0)
 * AND true Ring 3 (CPL=3) userspace SYSCALL/SYSRET (g_in_user_mode == 1).
 */
.global x86_64_syscall_entry
.extern rex_syscall_dispatch
.extern rex_user_syscall
.extern g_in_user_mode
.extern g_user_saved_rsp
.extern g_user_kstack_top
.align 16
x86_64_syscall_entry:
    cmpq $0, g_in_user_mode(%rip)
    jne  .Lring3_syscall

    /* Ring 0 fast path */
    push %rcx
    push %r11
    sub  $8, %rsp

    mov %r10, %r8
    mov %rdx, %rcx
    mov %rsi, %rdx
    mov %rdi, %rsi
    mov %rax, %rdi

    call rex_syscall_dispatch

    add $8, %rsp
    pop %r11
    pop %rcx

    push %r11
    popfq
    jmp *%rcx

.Lring3_syscall:
    /* Ring 3 SYSCALL path: switch to kernel stack cleanly */
    mov %rsp, g_user_saved_rsp(%rip)
    mov g_user_kstack_top(%rip), %rsp

    push %rcx                      /* user RIP */
    push %r11                      /* user RFLAGS */
    push g_user_saved_rsp(%rip)    /* user RSP */

    /* Shuffle registers into System V C ABI */
    mov %r10, %r8
    mov %rdx, %rcx
    mov %rsi, %rdx
    mov %rdi, %rsi
    mov %rax, %rdi

    call rex_user_syscall

    pop %rdx                       /* user RSP */
    pop %r11                       /* user RFLAGS */
    pop %rcx                       /* user RIP */
    mov %rdx, %rsp
    sysretq

/*
 * void x86_64_enter_ring3(uintptr_t entry_rip [%rdi], uintptr_t user_rsp [%rsi])
 * Saves kernel callee-saved context, marks g_in_user_mode=1, and enters Ring 3 via IRETQ.
 */
.global x86_64_enter_ring3
.global x86_64_user_exit_return
.extern g_user_ret_ctx
.align 16
x86_64_enter_ring3:
    lea g_user_ret_ctx(%rip), %rax
    mov %rbx,  0(%rax)
    mov %rbp,  8(%rax)
    mov %r12, 16(%rax)
    mov %r13, 24(%rax)
    mov %r14, 32(%rax)
    mov %r15, 40(%rax)
    mov %rsp, 48(%rax)

    movq $1, g_in_user_mode(%rip)

    /* Prepare IRETQ frame for Ring 3: SS=0x1B, RSP, RFLAGS=0x202, CS=0x23, RIP */
    cli
    mov $0x1B, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs

    pushq $0x1B          /* User SS (0x18 | 3) */
    pushq %rsi           /* User RSP */
    pushq $0x202         /* RFLAGS: IF=1, reserved bit 1=1 */
    pushq $0x23          /* User CS (0x20 | 3) */
    pushq %rdi           /* User RIP */
    iretq

/*
 * __attribute__((noreturn)) void x86_64_user_exit_return(void)
 * Called from rex_user_syscall on SYS_EXIT to return cleanly to x86_64_enter_ring3's caller.
 */
.align 16
x86_64_user_exit_return:
    movq $0, g_in_user_mode(%rip)
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs

    lea g_user_ret_ctx(%rip), %rax
    mov  0(%rax), %rbx
    mov  8(%rax), %rbp
    mov 16(%rax), %r12
    mov 24(%rax), %r13
    mov 32(%rax), %r14
    mov 40(%rax), %r15
    mov 48(%rax), %rsp
    sti
    ret

/*
 * IDT Exception & Hardware IRQ Stubs (0..47)
 */
.extern x86_64_exception_handler

.macro ISR_NOERR vec
.global isr_stub_\vec
isr_stub_\vec:
    pushq $0
    pushq $\vec
    jmp isr_common
.endm

.macro ISR_ERR vec
.global isr_stub_\vec
isr_stub_\vec:
    pushq $\vec
    jmp isr_common
.endm

ISR_NOERR 0
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6
ISR_NOERR 7
ISR_ERR   8
ISR_NOERR 9
ISR_ERR   10
ISR_ERR   11
ISR_ERR   12
ISR_ERR   13
ISR_ERR   14
ISR_NOERR 15
ISR_NOERR 16
ISR_ERR   17
ISR_NOERR 18
ISR_NOERR 19
ISR_NOERR 20
ISR_ERR   21
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_ERR   29
ISR_ERR   30
ISR_NOERR 31

/* Remapped 8259 PIC Hardware IRQs (IRQ0..IRQ15 -> vectors 32..47) */
ISR_NOERR 32
ISR_NOERR 33
ISR_NOERR 34
ISR_NOERR 35
ISR_NOERR 36
ISR_NOERR 37
ISR_NOERR 38
ISR_NOERR 39
ISR_NOERR 40
ISR_NOERR 41
ISR_NOERR 42
ISR_NOERR 43
ISR_NOERR 44
ISR_NOERR 45
ISR_NOERR 46
ISR_NOERR 47

isr_common:
    push %r15
    push %r14
    push %r13
    push %r12
    push %r11
    push %r10
    push %r9
    push %r8
    push %rbp
    push %rdi
    push %rsi
    push %rdx
    push %rcx
    push %rbx
    push %rax

    mov %rsp, %rdi
    call x86_64_exception_handler

    pop %rax
    pop %rbx
    pop %rcx
    pop %rdx
    pop %rsi
    pop %rdi
    pop %rbp
    pop %r8
    pop %r9
    pop %r10
    pop %r11
    pop %r12
    pop %r13
    pop %r14
    pop %r15
    add $16, %rsp
    iretq

.section .rodata
.global isr_stub_table
.align 8
isr_stub_table:
    .quad isr_stub_0,  isr_stub_1,  isr_stub_2,  isr_stub_3
    .quad isr_stub_4,  isr_stub_5,  isr_stub_6,  isr_stub_7
    .quad isr_stub_8,  isr_stub_9,  isr_stub_10, isr_stub_11
    .quad isr_stub_12, isr_stub_13, isr_stub_14, isr_stub_15
    .quad isr_stub_16, isr_stub_17, isr_stub_18, isr_stub_19
    .quad isr_stub_20, isr_stub_21, isr_stub_22, isr_stub_23
    .quad isr_stub_24, isr_stub_25, isr_stub_26, isr_stub_27
    .quad isr_stub_28, isr_stub_29, isr_stub_30, isr_stub_31
    .quad isr_stub_32, isr_stub_33, isr_stub_34, isr_stub_35
    .quad isr_stub_36, isr_stub_37, isr_stub_38, isr_stub_39
    .quad isr_stub_40, isr_stub_41, isr_stub_42, isr_stub_43
    .quad isr_stub_44, isr_stub_45, isr_stub_46, isr_stub_47
