#pragma once

#include <rex/types.h>

#define SYS_NOP        0ULL
#define SYS_GET_TICKS  1ULL
#define SYS_GET_TID    2ULL
#define SYS_YIELD      3ULL
#define SYS_IPC_PING   4ULL
#define SYS_MAX        5ULL

void     syscall_init(void);
uint64_t rex_syscall_dispatch(uint64_t num, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);
