#pragma once

#include <rex/types.h>

typedef struct user_exec_result {
    bool     supported;
    bool     ran_ring3;
    uint32_t pid;
    int      exit_code;
    uint64_t syscall_count;
    char     stdout_buf[256];
} user_exec_result_t;

/* Execute the built-in Ring 3 (CPL=3) ELF64 userspace binary via IRETQ + SYSCALL */
bool user_run_ring3_elf_demo(user_exec_result_t *out);
void user_get_last_result(user_exec_result_t *out);
