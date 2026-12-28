#include <rex/shell.h>
#include <rex/vfs.h>
#include <rex/pmm.h>
#include <rex/slab.h>
#include <rex/sched.h>
#include <rex/hal.h>
#include <rex/serial.h>
#include <rex/test.h>

static void sh_puts(rexsh_state_t *sh, const char *s) {
    if (sh && sh->write && s) {
        sh->write(sh->ctx, s);
    }
}

static void sh_printf(rexsh_state_t *sh, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void sh_printf(rexsh_state_t *sh, const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    kvsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    sh_puts(sh, buf);
}

void rexsh_init(rexsh_state_t *sh, rexsh_write_fn write_fn, rexsh_clear_fn clear_fn, void *ctx) {
    kmemset(sh, 0, sizeof(*sh));
    kstrcpy(sh->cwd, "/");
    sh->write = write_fn;
    sh->clear = clear_fn;
    sh->ctx   = ctx;
}

static void resolve_path(const rexsh_state_t *sh, const char *arg, char *out, size_t cap) {
    if (!arg || arg[0] == '\0') {
        kstrncpy(out, sh->cwd, cap - 1);
        out[cap - 1] = '\0';
        return;
    }
    if (arg[0] == '/') {
        kstrncpy(out, arg, cap - 1);
        out[cap - 1] = '\0';
        return;
    }
    if (kstrcmp(sh->cwd, "/") == 0) {
        ksnprintf(out, cap, "/%s", arg);
    } else {
        ksnprintf(out, cap, "%s/%s", sh->cwd, arg);
    }
}

static int tokenize(char *line, char **argv, int max_args) {
    int argc = 0;
    char *p = line;
    while (*p != '\0' && argc < max_args) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p == '\0') break;
        if (*p == '"') {
            p++;
            argv[argc++] = p;
            while (*p != '\0' && *p != '"') p++;
            if (*p == '"') *p++ = '\0';
        } else {
            argv[argc++] = p;
            while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
            if (*p != '\0') *p++ = '\0';
        }
    }
    return argc;
}

int rexsh_exec(rexsh_state_t *sh, const char *cmdline) {
    if (!sh || !cmdline) return -1;

    char buf[256];
    kstrncpy(buf, cmdline, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    char *argv[16];
    int argc = tokenize(buf, argv, 16);
    if (argc == 0) return 0;

    const char *cmd = argv[0];

    if (kstrcmp(cmd, "help") == 0) {
        sh_puts(sh,
            "rexsh built-ins:\n"
            "  help uname version pwd cd ls cat write mkdir rm\n"
            "  ps mem uptime bench echo hexdump clear\n");
        return 0;
    }

    if (kstrcmp(cmd, "uname") == 0) {
        sh_printf(sh, "RexOS 0.3.0 rexkernel %s bare-metal\n", hal_arch_name());
        return 0;
    }

    if (kstrcmp(cmd, "version") == 0) {
        sh_printf(sh, "RexOS v0.3.0 (rexkernel + RexDE) [%s]\n", hal_arch_name());
        return 0;
    }

    if (kstrcmp(cmd, "pwd") == 0) {
        sh_printf(sh, "%s\n", sh->cwd);
        return 0;
    }

    if (kstrcmp(cmd, "cd") == 0) {
        const char *target = (argc > 1) ? argv[1] : "/";
        char path[VFS_MAX_PATH];
        resolve_path(sh, target, path, sizeof(path));
        vfs_stat_info_t st;
        if (!vfs_stat(path, &st) || st.type != VFS_DIR) {
            sh_printf(sh, "cd: not a directory: %s\n", path);
            return -1;
        }
        kstrncpy(sh->cwd, path, sizeof(sh->cwd) - 1);
        sh->cwd[sizeof(sh->cwd) - 1] = '\0';
        return 0;
    }

    if (kstrcmp(cmd, "ls") == 0) {
        char path[VFS_MAX_PATH];
        resolve_path(sh, (argc > 1) ? argv[1] : sh->cwd, path, sizeof(path));
        vfs_dirent_t ents[32];
        int n = vfs_readdir(path, ents, 32);
        if (n < 0) {
            sh_printf(sh, "ls: cannot access '%s'\n", path);
            return -1;
        }
        for (int i = 0; i < n; i++) {
            const char *tag = (ents[i].type == VFS_DIR) ? "DIR " :
                              (ents[i].type == VFS_PROC) ? "PROC" : "FILE";
            if (ents[i].type == VFS_DIR) {
                sh_printf(sh, "  [%s] %s/\n", tag, ents[i].name);
            } else {
                sh_printf(sh, "  [%s] %-20s %lu B\n", tag, ents[i].name, (unsigned long)ents[i].size);
            }
        }
        return 0;
    }

    if (kstrcmp(cmd, "cat") == 0) {
        if (argc < 2) {
            sh_puts(sh, "usage: cat <path>\n");
            return -1;
        }
        char path[VFS_MAX_PATH];
        resolve_path(sh, argv[1], path, sizeof(path));
        char data[1024];
        ssize_t n = vfs_read(path, data, sizeof(data) - 1, 0);
        if (n < 0) {
            sh_printf(sh, "cat: cannot read '%s'\n", path);
            return -1;
        }
        data[n] = '\0';
        sh_puts(sh, data);
        if (n > 0 && data[n - 1] != '\n') {
            sh_puts(sh, "\n");
        }
        return 0;
    }

    if (kstrcmp(cmd, "write") == 0) {
        if (argc < 3) {
            sh_puts(sh, "usage: write <path> <text...>\n");
            return -1;
        }
        char path[VFS_MAX_PATH];
        resolve_path(sh, argv[1], path, sizeof(path));
        char text[256];
        size_t pos = 0;
        for (int i = 2; i < argc && pos + 2 < sizeof(text); i++) {
            if (i > 2) text[pos++] = ' ';
            size_t l = kstrlen(argv[i]);
            if (pos + l + 2 >= sizeof(text)) l = sizeof(text) - pos - 2;
            kmemcpy(text + pos, argv[i], l);
            pos += l;
        }
        text[pos++] = '\n';
        text[pos] = '\0';
        if (vfs_write(path, text, pos) < 0) {
            sh_printf(sh, "write: failed on '%s'\n", path);
            return -1;
        }
        sh_printf(sh, "wrote %lu bytes to %s\n", (unsigned long)pos, path);
        return 0;
    }

    if (kstrcmp(cmd, "mkdir") == 0) {
        if (argc < 2) {
            sh_puts(sh, "usage: mkdir <path>\n");
            return -1;
        }
        char path[VFS_MAX_PATH];
        resolve_path(sh, argv[1], path, sizeof(path));
        if (!vfs_mkdir(path)) {
            sh_printf(sh, "mkdir: failed '%s'\n", path);
            return -1;
        }
        return 0;
    }

    if (kstrcmp(cmd, "rm") == 0) {
        if (argc < 2) {
            sh_puts(sh, "usage: rm <path>\n");
            return -1;
        }
        char path[VFS_MAX_PATH];
        resolve_path(sh, argv[1], path, sizeof(path));
        if (!vfs_unlink(path)) {
            sh_printf(sh, "rm: failed '%s'\n", path);
            return -1;
        }
        return 0;
    }

    if (kstrcmp(cmd, "ps") == 0) {
        char data[512];
        ssize_t n = vfs_read("/proc/sched", data, sizeof(data) - 1, 0);
        if (n > 0) {
            data[n] = '\0';
            sh_puts(sh, data);
        }
        return 0;
    }

    if (kstrcmp(cmd, "mem") == 0) {
        char data[768];
        ssize_t n = vfs_read("/proc/meminfo", data, sizeof(data) - 1, 0);
        if (n > 0) {
            data[n] = '\0';
            sh_puts(sh, data);
        }
        return 0;
    }

    if (kstrcmp(cmd, "date") == 0) {
        hal_rtc_time_t rt;
        if (hal_rtc_read(&rt)) {
            sh_printf(sh, "%04u-%02u-%02u %02u:%02u:%02u UTC\n",
                (unsigned)rt.year, (unsigned)rt.month, (unsigned)rt.day,
                (unsigned)rt.hour, (unsigned)rt.minute, (unsigned)rt.second);
        } else {
            sh_puts(sh, "date: RTC unavailable\n");
        }
        return 0;
    }

    if (kstrcmp(cmd, "uptime") == 0) {
        char data[256];
        ssize_t n = vfs_read("/proc/uptime", data, sizeof(data) - 1, 0);
        if (n > 0) {
            data[n] = '\0';
            sh_puts(sh, data);
        }
        return 0;
    }

    if (kstrcmp(cmd, "bench") == 0) {
        const rex_bench_result_t *res = NULL;
        size_t n = rex_get_bench_results(&res);
        if (n == 0) {
            rex_run_benchmarks_only();
            n = rex_get_bench_results(&res);
        }
        sh_puts(sh, "BENCHMARK                          TICKS/OP   OPS\n");
        for (size_t i = 0; i < n; i++) {
            sh_printf(sh, "%-34s %4lu.%02lu   %lu\n",
                res[i].name,
                (unsigned long)(res[i].ticks_x100 / 100),
                (unsigned long)(res[i].ticks_x100 % 100),
                (unsigned long)res[i].ops);
        }
        return 0;
    }

    if (kstrcmp(cmd, "echo") == 0) {
        for (int i = 1; i < argc; i++) {
            if (i > 1) sh_puts(sh, " ");
            sh_puts(sh, argv[i]);
        }
        sh_puts(sh, "\n");
        return 0;
    }

    if (kstrcmp(cmd, "hexdump") == 0) {
        if (argc < 2) {
            sh_puts(sh, "usage: hexdump <path>\n");
            return -1;
        }
        char path[VFS_MAX_PATH];
        resolve_path(sh, argv[1], path, sizeof(path));
        uint8_t data[128];
        ssize_t n = vfs_read(path, data, sizeof(data), 0);
        if (n < 0) {
            sh_printf(sh, "hexdump: cannot read '%s'\n", path);
            return -1;
        }
        for (ssize_t off = 0; off < n; off += 16) {
            sh_printf(sh, "%04x: ", (unsigned)off);
            for (int i = 0; i < 16; i++) {
                if (off + i < n) {
                    sh_printf(sh, "%02x ", (unsigned)data[off + i]);
                } else {
                    sh_puts(sh, "   ");
                }
            }
            sh_puts(sh, " ");
            for (int i = 0; i < 16 && off + i < n; i++) {
                char c = (char)data[off + i];
                char s[2] = { (c >= 32 && c <= 126) ? c : '.', '\0' };
                sh_puts(sh, s);
            }
            sh_puts(sh, "\n");
        }
        return 0;
    }

    if (kstrcmp(cmd, "clear") == 0) {
        if (sh->clear) sh->clear(sh->ctx);
        return 0;
    }

    sh_printf(sh, "rexsh: unknown command '%s' (try 'help')\n", cmd);
    return -1;
}
