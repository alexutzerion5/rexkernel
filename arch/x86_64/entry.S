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
 * Hardware saves: RIP -> RCX, RFLAGS -> R11.
 * Syscall ABI: RAX = num, RDI = a0, RSI = a1, RDX = a2, R10 = a3.
 * Dispatches to: uint64_t rex_syscall_dispatch(num, a0, a1, a2, a3)
 */
.global x86_64_syscall_entry
.extern rex_syscall_dispatch
.align 16
x86_64_syscall_entry:
    /* Save return RIP (rcx), RFLAGS (r11), and maintain 16-byte stack alignment */
    push %rcx
    push %r11
    sub  $8, %rsp

    /* Shuffle registers into System V C ABI:
       rdi=num(rax), rsi=a0(rdi), rdx=a1(rsi), rcx=a2(rdx), r8=a3(r10) */
    mov %r10, %r8
    mov %rdx, %rcx
    mov %rsi, %rdx
    mov %rdi, %rsi
    mov %rax, %rdi

    call rex_syscall_dispatch

    add $8, %rsp
    pop %r11
    pop %rcx

    /* Restore RFLAGS and return directly to caller RIP (ring-0 fast path) */
    push %r11
    popfq
    jmp *%rcx

/*
 * IDT Exception & Interrupt Stubs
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
