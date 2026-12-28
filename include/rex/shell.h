#pragma once

#include <rex/types.h>
#include <rex/vfs.h>

typedef void (*rexsh_write_fn)(void *ctx, const char *str);
typedef void (*rexsh_clear_fn)(void *ctx);

typedef struct rexsh_state {
    char           cwd[VFS_MAX_PATH];
    rexsh_write_fn write;
    rexsh_clear_fn clear;
    void          *ctx;
} rexsh_state_t;

void rexsh_init(rexsh_state_t *sh, rexsh_write_fn write_fn, rexsh_clear_fn clear_fn, void *ctx);
int  rexsh_exec(rexsh_state_t *sh, const char *cmdline);
