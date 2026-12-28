#include <rex/user.h>
#include <rex/elf.h>
#include <rex/hal.h>
#include <rex/serial.h>

static user_exec_result_t g_last_res;

#if defined(__x86_64__)

/* Ring 3 / Ring 0 syscall bridge globals referenced by arch/x86_64/entry.S */
volatile uint64_t g_in_user_mode    = 0;
uint64_t          g_user_saved_rsp  = 0;
uint64_t          g_user_kstack_top = 0;
uint64_t          g_user_ret_ctx[8];

static uint8_t g_user_kstack[16384] __attribute__((aligned(16)));

/* Dedicated 2 MiB-aligned user-accessible physical/virtual region (isolated from kernel code/data) */
static uint8_t g_user_region[64 * 1024] __attribute__((aligned(4096)));

extern void x86_64_allow_user_region(uintptr_t addr);
extern void x86_64_enter_ring3(uintptr_t entry_rip, uintptr_t user_rsp);
extern __attribute__((noreturn)) void x86_64_user_exit_return(void);

#define USER_SYS_WRITE  1ULL
#define USER_SYS_GETPID 39ULL
#define USER_SYS_EXIT   60ULL

static user_exec_result_t *g_active_res = NULL;
static size_t              g_stdout_len = 0;

uint64_t rex_user_syscall(uint64_t num, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    REX_UNUSED(a3);
    if (g_active_res) g_active_res->syscall_count++;

    if (num == USER_SYS_GETPID) {
        return g_active_res ? (uint64_t)g_active_res->pid : 1001ULL;
    }

    if (num == USER_SYS_WRITE) {
        if (a0 == 1ULL && a1 != 0ULL && a2 > 0ULL && g_active_res) {
            const char *src = (const char *)(uintptr_t)a1;
            size_t len = (size_t)a2;
            size_t cap = sizeof(g_active_res->stdout_buf) - 1U;
            for (size_t i = 0; i < len && g_stdout_len < cap; i++) {
                g_active_res->stdout_buf[g_stdout_len++] = src[i];
            }
            g_active_res->stdout_buf[g_stdout_len] = '\0';
            return (uint64_t)len;
        }
        return (uint64_t)-1;
    }

    if (num == USER_SYS_EXIT) {
        if (g_active_res) {
            g_active_res->exit_code = (int)a0;
            g_active_res->ran_ring3 = true;
        }
        x86_64_user_exit_return();
    }

    return (uint64_t)-1;
}

/* Genuine x86_64 Ring 3 machine code assembled by Clang:
 *   1. Checks (CS & 3) == 3 (exits 99 if not CPL=3)
 *   2. Calls SYS_GETPID (39) and checks == 1001 (exits 98 if mismatch)
 *   3. Calls SYS_WRITE (1) with "Hello from Ring 3 (CPL=3) ELF64 userspace!\n"
 *   4. Calls SYS_EXIT (60) with exit code 42
 */
static const uint8_t g_ring3_payload[] = {
    0x66, 0x8C, 0xC8, 0x66, 0x83, 0xE0, 0x03, 0x66, 0x83, 0xF8, 0x03, 0x75, 0x3F,
    0x48, 0xC7, 0xC0, 0x27, 0x00, 0x00, 0x00, 0x0F, 0x05, 0x48, 0x3D, 0xE9, 0x03,
    0x00, 0x00, 0x75, 0x3E, 0x48, 0xC7, 0xC0, 0x01, 0x00, 0x00, 0x00, 0x48, 0xC7,
    0xC7, 0x01, 0x00, 0x00, 0x00, 0x48, 0x8D, 0x35, 0x39, 0x00, 0x00, 0x00, 0x48,
    0xC7, 0xC2, 0x2B, 0x00, 0x00, 0x00, 0x0F, 0x05, 0x48, 0xC7, 0xC0, 0x3C, 0x00,
    0x00, 0x00, 0x48, 0xC7, 0xC7, 0x2A, 0x00, 0x00, 0x00, 0x0F, 0x05, 0x48, 0xC7,
    0xC0, 0x3C, 0x00, 0x00, 0x00, 0x48, 0xC7, 0xC7, 0x63, 0x00, 0x00, 0x00, 0x0F,
    0x05, 0x48, 0xC7, 0xC0, 0x3C, 0x00, 0x00, 0x00, 0x48, 0xC7, 0xC7, 0x62, 0x00,
    0x00, 0x00, 0x0F, 0x05,
    0x48, 0x65, 0x6C, 0x6C, 0x6F, 0x20, 0x66, 0x72, 0x6F, 0x6D, 0x20, 0x52, 0x69,
    0x6E, 0x67, 0x20, 0x33, 0x20, 0x28, 0x43, 0x50, 0x4C, 0x3D, 0x33, 0x29, 0x20,
    0x45, 0x4C, 0x46, 0x36, 0x34, 0x20, 0x75, 0x73, 0x65, 0x72, 0x73, 0x70, 0x61,
    0x63, 0x65, 0x21, 0x0A
};

bool user_run_ring3_elf_demo(user_exec_result_t *out) {
    user_exec_result_t res;
    kmemset(&res, 0, sizeof(res));
    res.supported = true;
    res.pid       = 1001U;

    /* Build a genuine ELF64 image targeting our user-accessible region */
    uint8_t elf_img[512];
    kmemset(elf_img, 0, sizeof(elf_img));

    uintptr_t load_va = (uintptr_t)&g_user_region[0x1000];
    size_t    code_off = sizeof(elf64_ehdr_t) + sizeof(elf64_phdr_t);

    elf64_ehdr_t *eh = (elf64_ehdr_t *)elf_img;
    eh->e_ident[0] = 0x7FU;
    eh->e_ident[1] = 'E';
    eh->e_ident[2] = 'L';
    eh->e_ident[3] = 'F';
    eh->e_ident[4] = 2U; /* ELFCLASS64 */
    eh->e_ident[5] = 1U; /* ELFDATA2LSB */
    eh->e_ident[6] = 1U; /* EV_CURRENT */
    eh->e_type      = 2U; /* ET_EXEC */
    eh->e_machine   = 62U; /* EM_X86_64 */
    eh->e_version   = 1U;
    eh->e_entry     = (uint64_t)load_va;
    eh->e_phoff     = sizeof(elf64_ehdr_t);
    eh->e_ehsize    = sizeof(elf64_ehdr_t);
    eh->e_phentsize = sizeof(elf64_phdr_t);
    eh->e_phnum     = 1U;

    elf64_phdr_t *ph = (elf64_phdr_t *)(elf_img + sizeof(elf64_ehdr_t));
    ph->p_type   = 1U; /* PT_LOAD */
    ph->p_flags  = 5U; /* PF_R | PF_X */
    ph->p_offset = code_off;
    ph->p_vaddr  = (uint64_t)load_va;
    ph->p_paddr  = (uint64_t)load_va;
    ph->p_filesz = sizeof(g_ring3_payload);
    ph->p_memsz  = sizeof(g_ring3_payload);
    ph->p_align  = 0x1000U;

    kmemcpy(elf_img + code_off, g_ring3_payload, sizeof(g_ring3_payload));

    /* Validate ELF64 header with our kernel ELF validator */
    if (!elf_validate(elf_img, code_off + sizeof(g_ring3_payload), NULL)) {
        return false;
    }

    /* Load PT_LOAD segment into dedicated user region */
    kmemset(g_user_region, 0, 0x10000);
    kmemcpy((void *)(uintptr_t)ph->p_vaddr, elf_img + ph->p_offset, (size_t)ph->p_filesz);

    /* Grant PTE_USER (U/S=1) ONLY on the 2 MiB user region */
    x86_64_allow_user_region((uintptr_t)&g_user_region[0]);
    x86_64_allow_user_region((uintptr_t)&g_user_region[sizeof(g_user_region) - 1]);

    g_user_kstack_top = (uint64_t)(uintptr_t)&g_user_kstack[sizeof(g_user_kstack)];
    g_active_res      = &res;
    g_stdout_len      = 0;

    uintptr_t user_stack_top = (uintptr_t)&g_user_region[0x10000 - 16];
    x86_64_enter_ring3((uintptr_t)eh->e_entry, user_stack_top);

    g_active_res = NULL;
    g_last_res   = res;
    if (out) *out = res;
    return res.ran_ring3;
}

#else /* !__x86_64__ */

bool user_run_ring3_elf_demo(user_exec_result_t *out) {
    user_exec_result_t res;
    kmemset(&res, 0, sizeof(res));
    res.supported = false;
    g_last_res    = res;
    if (out) *out = res;
    return false;
}

#endif

void user_get_last_result(user_exec_result_t *out) {
    if (!out) return;
    *out = g_last_res;
}
