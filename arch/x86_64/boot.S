/* Multiboot 1 header + 32-bit -> 64-bit long mode trampoline for x86_64 */
.section .multiboot, "a"
.align 4
multiboot_header:
    .long 0x1BADB002              /* magic */
    .long 0x00000000              /* flags */
    .long -(0x1BADB002 + 0x0)     /* checksum */

.section .bss
.align 4096
.global boot_pml4
boot_pml4:
    .skip 4096
.global boot_pdpt
boot_pdpt:
    .skip 4096
.global boot_pd
boot_pd:
    .skip 16384                   /* 4 x 4 KiB page directories = 4 GiB identity map */

.align 16
boot_stack_bottom:
    .skip 32768
boot_stack_top:

.section .rodata
.align 8
gdt64:
    .quad 0x0000000000000000      /* 0x00: null */
    .quad 0x00AF9A000000FFFF      /* 0x08: kernel 64-bit code */
    .quad 0x00AF92000000FFFF      /* 0x10: kernel 64-bit data */
gdt64_end:

gdt64_ptr:
    .word gdt64_end - gdt64 - 1
    .long gdt64

.section .text
.code32
.global _start
.extern _bss_start
.extern _bss_end
_start:
    cli

    /* Zero entire .bss (including boot page tables & C globals) before using stack */
    mov $_bss_start, %edi
    mov $_bss_end, %ecx
    sub %edi, %ecx
    shr $2, %ecx
    xor %eax, %eax
    rep stosl

    mov $boot_stack_top, %esp

    /* PML4[0] -> PDPT | Present | Write */
    mov $boot_pdpt, %eax
    or  $0x03, %eax
    mov %eax, boot_pml4

    /* PDPT[0..3] -> boot_pd[0..3] | Present | Write (4 GiB total) */
    mov $boot_pd, %eax
    or  $0x03, %eax
    mov %eax, boot_pdpt
    add $4096, %eax
    mov %eax, boot_pdpt + 8
    add $4096, %eax
    mov %eax, boot_pdpt + 16
    add $4096, %eax
    mov %eax, boot_pdpt + 24

    /* Identity-map first 4 GiB using 2048 x 2 MiB huge pages */
    mov $boot_pd, %edi
    mov $0x00000083, %eax         /* Present | Write | PageSize(2MiB) */
    mov $2048, %ecx
1:
    mov %eax, (%edi)
    movl $0, 4(%edi)
    add $0x200000, %eax
    add $8, %edi
    dec %ecx
    jnz 1b

    /* Load CR3 with PML4 */
    mov $boot_pml4, %eax
    mov %eax, %cr3

    /* Enable PAE (CR4.PAE = bit 5) */
    mov %cr4, %eax
    or  $(1 << 5), %eax
    mov %eax, %cr4

    /* Enable Long Mode (LME = bit 8) and SYSCALL (SCE = bit 0) in IA32_EFER */
    mov $0xC0000080, %ecx
    rdmsr
    or  $((1 << 8) | (1 << 0)), %eax
    wrmsr

    /* Enable Paging (CR0.PG = bit 31) and Protection (CR0.PE = bit 0) */
    mov %cr0, %eax
    or  $((1 << 31) | (1 << 0)), %eax
    mov %eax, %cr0

    /* Load 64-bit GDT and far-jump to 64-bit long mode */
    lgdt gdt64_ptr
    ljmp $0x08, $long_mode_start

.code64
long_mode_start:
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs
    mov %ax, %ss

    mov $boot_stack_top, %rsp

    /* Enable SSE/FXSR so compiler optimizations never fault */
    mov %cr0, %rax
    and $~(1 << 2), %rax          /* clear EM */
    or  $(1 << 1), %rax           /* set MP */
    mov %rax, %cr0

    mov %cr4, %rax
    or  $((1 << 9) | (1 << 10)), %rax /* OSFXSR | OSXMMEXCPT */
    mov %rax, %cr4

    /* Call C kernel entry point */
    call kmain

2:
    cli
    hlt
    jmp 2b
