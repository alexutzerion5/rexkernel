#include <rex/de.h>
#include <rex/gfx.h>
#include <rex/vfs.h>
#include <rex/shell.h>
#include <rex/pmm.h>
#include <rex/slab.h>
#include <rex/sched.h>
#include <rex/test.h>
#include <rex/serial.h>
#include <rex/hal.h>

/* Dark Swiss-grid / NeXTSTEP minimalism palette */
#define COL_BG          0x0E1014U
#define COL_GRID_DOT    0x1B202AU
#define COL_BAR_BG      0x12161EU
#define COL_SURFACE     0x151921U
#define COL_SURFACE_ALT 0x11151CU
#define COL_HEADER_FOC  0x1C212CU
#define COL_HEADER_UNF  0x171B24U
#define COL_BORDER      0x2B3242U
#define COL_BORDER_FOC  0x3D547AU
#define COL_HAIRLINE    0x222836U
#define COL_TEXT        0xE6EAF0U
#define COL_TEXT_DIM    0x8690A2U
#define COL_TEXT_FAINT  0x5A6375U
#define COL_ACCENT      0x4C8DFFU
#define COL_AMBER       0xD99B26U
#define COL_GREEN       0x48B878U

#define TOPBAR_H        28
#define TITLEBAR_H      28
#define DOCK_W          396
#define DOCK_H          38

/* ---------------- RexTerm State ---------------- */
#define TERM_MAX_LINES  64
#define TERM_LINE_CAP   68

typedef struct term_state {
    char          lines[TERM_MAX_LINES][TERM_LINE_CAP];
    size_t        line_count;
    char          input[60];
    size_t        input_len;
    rexsh_state_t sh;
} term_state_t;

static term_state_t g_term;

static void term_push_line(const char *s, size_t len) {
    if (len >= TERM_LINE_CAP) len = TERM_LINE_CAP - 1;
    if (g_term.line_count < TERM_MAX_LINES) {
        kmemcpy(g_term.lines[g_term.line_count], s, len);
        g_term.lines[g_term.line_count][len] = '\0';
        g_term.line_count++;
    } else {
        for (size_t i = 1; i < TERM_MAX_LINES; i++) {
            kmemcpy(g_term.lines[i - 1], g_term.lines[i], TERM_LINE_CAP);
        }
        kmemcpy(g_term.lines[TERM_MAX_LINES - 1], s, len);
        g_term.lines[TERM_MAX_LINES - 1][len] = '\0';
    }
}

static void term_sink_write(void *ctx, const char *str) {
    REX_UNUSED(ctx);
    const char *p = str;
    while (*p) {
        const char *nl = p;
        while (*nl && *nl != '\n' && (size_t)(nl - p) < TERM_LINE_CAP - 1) nl++;
        term_push_line(p, (size_t)(nl - p));
        p = (*nl == '\n') ? (nl + 1) : nl;
    }
}

static void term_sink_clear(void *ctx) {
    REX_UNUSED(ctx);
    g_term.line_count = 0;
}

static void term_run_cmd(const char *cmd) {
    char prompt_line[TERM_LINE_CAP];
    ksnprintf(prompt_line, sizeof(prompt_line), "alex@rexos:%s$ %s", g_term.sh.cwd, cmd);
    term_push_line(prompt_line, kstrlen(prompt_line));
    rexsh_exec(&g_term.sh, cmd);
}

/* ---------------- File Explorer State ---------------- */
typedef struct files_state {
    char selected_dir[VFS_MAX_PATH];
    char selected_file[VFS_MAX_PATH];
} files_state_t;

static files_state_t g_files;

/* ---------------- Telemetry Sparkline History ---------------- */
#define TELEM_SAMPLES 32
static uint32_t g_telem[TELEM_SAMPLES];
static size_t   g_telem_count = 0;
static uint64_t g_de_boot_cycles = 0;

static void telem_sample(void) {
    uint64_t t0 = hal_read_cycles();
    /* Measure a tiny deterministic PMM/Slab/VFS probe cycle delta */
    void *p = slab_alloc(64);
    if (p) slab_free(p);
    uint64_t t1 = hal_read_cycles();
    uint32_t d = (uint32_t)((t1 > t0) ? (t1 - t0) : 1);
    if (g_telem_count < TELEM_SAMPLES) {
        g_telem[g_telem_count++] = d;
    } else {
        for (size_t i = 1; i < TELEM_SAMPLES; i++) g_telem[i - 1] = g_telem[i];
        g_telem[TELEM_SAMPLES - 1] = d;
    }
}

/* ---------------- Window Manager State ---------------- */
static de_window_t g_wins[DE_MAX_WINDOWS];
static int32_t     g_zorder[DE_MAX_WINDOWS]; /* bottom -> top */
static size_t      g_win_count = 0;
static int32_t     g_focused_id = 0;

static int32_t     g_mouse_x = 546;
static int32_t     g_mouse_y = 389;
static bool        g_mouse_left = false;
static int32_t     g_drag_win = -1;
static int32_t     g_drag_off_x = 0;
static int32_t     g_drag_off_y = 0;

static de_window_t *find_win(int32_t id) {
    for (size_t i = 0; i < g_win_count; i++) {
        if (g_wins[i].id == id) return &g_wins[i];
    }
    return NULL;
}

void de_focus_window(int32_t id) {
    size_t pos = g_win_count;
    for (size_t i = 0; i < g_win_count; i++) {
        if (g_zorder[i] == id) { pos = i; break; }
    }
    if (pos == g_win_count) return;
    for (size_t i = pos; i + 1 < g_win_count; i++) {
        g_zorder[i] = g_zorder[i + 1];
    }
    g_zorder[g_win_count - 1] = id;
    g_focused_id = id;
    de_window_t *w = find_win(id);
    if (w) {
        w->visible   = true;
        w->minimized = false;
    }
}

size_t de_window_count(void) {
    return g_win_count;
}

static void add_window(de_app_id_t app, const char *title, int32_t x, int32_t y, int32_t w, int32_t h) {
    if (g_win_count >= DE_MAX_WINDOWS) return;
    de_window_t *win = &g_wins[g_win_count];
    win->id        = (int32_t)g_win_count;
    win->app       = app;
    win->title     = title;
    win->x         = x;
    win->y         = y;
    win->w         = w;
    win->h         = h;
    win->visible   = true;
    win->minimized = false;
    g_zorder[g_win_count] = win->id;
    g_win_count++;
}

void de_init(void) {
    g_win_count      = 0;
    g_focused_id     = 0;
    g_drag_win       = -1;
    g_telem_count    = 0;
    g_de_boot_cycles = hal_read_cycles();

    /* Clean 2x2 Swiss-grid layout on 1024x768 (zero overlap, 16px margin, 14px gutter) */
    add_window(DE_APP_MONITOR,  "System Monitor",    554,  42, 454, 340);
    add_window(DE_APP_FILES,    "File Explorer",      16, 396, 524, 306);
    add_window(DE_APP_BENCH,    "Kernel Benchmarks", 554, 396, 454, 306);
    add_window(DE_APP_TERMINAL, "RexTerm - rexsh",    16,  42, 524, 340);
    de_focus_window(3); /* Focus RexTerm */

    /* Init RexTerm & execute real kernel commands on boot */
    kmemset(&g_term, 0, sizeof(g_term));
    rexsh_init(&g_term.sh, term_sink_write, term_sink_clear, NULL);
    term_run_cmd("uname");
    term_run_cmd("ls /");
    term_run_cmd("cat /etc/os-release");
    term_run_cmd("ps");

    /* Init File Explorer */
    kstrcpy(g_files.selected_dir,  "/home/alex");
    kstrcpy(g_files.selected_file, "/home/alex/welcome.txt");

    /* Warm cache once, then record 24 live hardware-counter telemetry samples */
    for (int i = 0; i < 4; i++) {
        void *wp = slab_alloc(64);
        if (wp) slab_free(wp);
    }
    for (int i = 0; i < 24; i++) {
        telem_sample();
    }
}

/* ---------------- Desktop Background, Top Bar, Dock ---------------- */

static void draw_desktop_bg(void) {
    gfx_clear(COL_BG);
    uint32_t w = gfx_width();
    uint32_t h = gfx_height();
    for (int32_t y = TOPBAR_H + 16; y < (int32_t)h; y += 24) {
        for (int32_t x = 16; x < (int32_t)w; x += 24) {
            gfx_put_pixel(x, y, COL_GRID_DOT);
        }
    }
}

static void draw_topbar(void) {
    uint32_t w = gfx_width();
    gfx_fill_rect(0, 0, (int32_t)w, TOPBAR_H, COL_BAR_BG);
    gfx_draw_hline(0, TOPBAR_H - 1, (int32_t)w, COL_HAIRLINE);

    /* Left: crisp geometric RexOS mark + label + arch */
    gfx_fill_rect(14, 9, 10, 10, COL_ACCENT);
    gfx_draw_rect(14, 9, 10, 10, 0x7AB0FFU);
    gfx_draw_text(32, 6, "RexOS", COL_TEXT);
    gfx_draw_text(82, 6, "0.2.0", COL_TEXT_DIM);
    gfx_draw_vline(132, 7, 14, COL_BORDER);

    char arch_lbl[32];
    ksnprintf(arch_lbl, sizeof(arch_lbl), "rexkernel [%s]", hal_arch_name());
    gfx_draw_text(142, 6, arch_lbl, COL_TEXT_DIM);

    /* Right: live PMM, Thread count, and Uptime */
    pmm_stats_t ps;
    pmm_get_stats(&ps);
    size_t thr = sched_active_count();

    uint64_t now   = hal_read_cycles();
    uint64_t delta = (now >= g_de_boot_cycles) ? (now - g_de_boot_cycles) : 0;
    uint64_t freq  = hal_counter_freq_hz();
    uint64_t ms    = (freq >= 1000) ? (delta / (freq / 1000)) : 0;

    char right_str[128];
    ksnprintf(right_str, sizeof(right_str),
        "PMM %lu/%lu KiB   THR %lu   UP %lu.%02lus",
        (unsigned long)(ps.used_frames * 4UL),
        (unsigned long)(ps.total_frames * 4UL),
        (unsigned long)thr,
        (unsigned long)(ms / 1000),
        (unsigned long)((ms % 1000) / 10));

    int32_t rw = (int32_t)kstrlen(right_str) * GFX_FONT_W;
    gfx_draw_text((int32_t)w - rw - 16, 6, right_str, COL_TEXT_DIM);
}

static void draw_dock(void) {
    static const char *labels[4] = { "Terminal", "Monitor", "Files", "Bench" };
    static const de_app_id_t apps[4] = { DE_APP_TERMINAL, DE_APP_MONITOR, DE_APP_FILES, DE_APP_BENCH };

    int32_t dx = ((int32_t)gfx_width() - DOCK_W) / 2;
    int32_t dy = (int32_t)gfx_height() - DOCK_H - 12;

    gfx_draw_shadow(dx, dy, DOCK_W, DOCK_H, 5);
    gfx_fill_rounded_rect(dx, dy, DOCK_W, DOCK_H, 5, COL_SURFACE);
    gfx_draw_rounded_rect(dx, dy, DOCK_W, DOCK_H, 5, COL_BORDER);

    int32_t slot_w = (DOCK_W - 16) / 4;
    for (int i = 0; i < 4; i++) {
        int32_t bx = dx + 8 + i * slot_w;
        int32_t by = dy + 5;
        int32_t bw = slot_w - 6;
        int32_t bh = DOCK_H - 10;

        bool is_focused = false;
        bool is_open    = false;
        for (size_t k = 0; k < g_win_count; k++) {
            if (g_wins[k].app == apps[i]) {
                is_open    = g_wins[k].visible && !g_wins[k].minimized;
                is_focused = (g_wins[k].id == g_focused_id) && is_open;
                break;
            }
        }

        uint32_t bg = is_focused ? COL_HEADER_FOC : COL_SURFACE_ALT;
        uint32_t bd = is_focused ? COL_ACCENT : COL_HAIRLINE;
        gfx_fill_rounded_rect(bx, by, bw, bh, 3, bg);
        gfx_draw_rounded_rect(bx, by, bw, bh, 3, bd);

        int32_t tw = (int32_t)kstrlen(labels[i]) * GFX_FONT_W;
        gfx_draw_text(bx + (bw - tw) / 2, by + 6, labels[i], is_focused ? COL_TEXT : COL_TEXT_DIM);

        if (is_open) {
            gfx_fill_rect(bx + bw / 2 - 10, dy + DOCK_H - 3, 20, 2, is_focused ? COL_ACCENT : COL_TEXT_FAINT);
        }
    }
}

/* ---------------- App Renderers ---------------- */

static void render_app_terminal(const de_window_t *win, int32_t cx, int32_t cy, int32_t cw, int32_t ch) {
    REX_UNUSED(win);
    gfx_fill_rect(cx, cy, cw, ch, 0x0F131AU);

    int32_t pad_x = cx + 10;
    int32_t pad_y = cy + 8;
    int32_t line_h = 16;
    int32_t max_vis = (ch - 34) / line_h;
    if (max_vis < 1) max_vis = 1;

    size_t start = (g_term.line_count > (size_t)max_vis) ? (g_term.line_count - (size_t)max_vis) : 0;
    int32_t y = pad_y;
    for (size_t i = start; i < g_term.line_count; i++) {
        const char *ln = g_term.lines[i];
        uint32_t col = COL_TEXT;
        if (kstrncmp(ln, "alex@rexos:", 11) == 0) {
            col = COL_ACCENT;
        } else if (kstrncmp(ln, "  [DIR ", 7) == 0) {
            col = COL_AMBER;
        } else if (kstrncmp(ln, "TID ", 4) == 0) {
            col = COL_TEXT_DIM;
        }
        gfx_draw_text_clipped(pad_x, y, cw - 20, ln, col);
        y += line_h;
    }

    /* Live interactive prompt line at bottom */
    char prompt[80];
    ksnprintf(prompt, sizeof(prompt), "alex@rexos:%s$ %s", g_term.sh.cwd, g_term.input);
    gfx_draw_text_clipped(pad_x, y, cw - 28, prompt, COL_GREEN);
    int32_t cursor_x = pad_x + (int32_t)kstrlen(prompt) * GFX_FONT_W;
    if (cursor_x + 8 < cx + cw - 8) {
        gfx_fill_rect(cursor_x + 1, y + 2, 7, 13, COL_ACCENT);
    }
}

static const char *state_short(thread_state_t st) {
    switch (st) {
    case THREAD_RUNNING: return "RUN";
    case THREAD_READY:   return "RDY";
    case THREAD_EXITED:  return "EXT";
    default:             return "---";
    }
}

static void render_app_monitor(const de_window_t *win, int32_t cx, int32_t cy, int32_t cw, int32_t ch) {
    REX_UNUSED(win);
    REX_UNUSED(ch);
    int32_t px = cx + 12;
    int32_t pw = cw - 24;
    int32_t y  = cy + 10;

    /* 1. PMM Memory Usage Bar */
    pmm_stats_t ps;
    pmm_get_stats(&ps);
    uint64_t pct = (ps.total_frames > 0) ? ((ps.used_frames * 100ULL) / ps.total_frames) : 0;

    char hdr[64];
    ksnprintf(hdr, sizeof(hdr), "PHYSICAL MEMORY (PMM)   %lu / %lu KiB (%lu%%)",
        (unsigned long)(ps.used_frames * 4UL),
        (unsigned long)(ps.total_frames * 4UL),
        (unsigned long)pct);
    gfx_draw_text_clipped(px, y, pw, hdr, COL_TEXT);
    y += 18;

    gfx_fill_rect(px, y, pw, 10, COL_SURFACE_ALT);
    gfx_draw_rect(px, y, pw, 10, COL_BORDER);
    int32_t fill_w = (int32_t)(((uint64_t)(pw - 2) * ps.used_frames) / (ps.total_frames ? ps.total_frames : 1));
    if (fill_w < 6 && ps.used_frames > 0) fill_w = 6;
    gfx_fill_rect(px + 1, y + 1, fill_w, 8, COL_ACCENT);
    y += 18;

    /* 2. Slab Allocator 8 Size Classes (2x4 compact grid) */
    gfx_draw_text(px, y, "SLAB ALLOCATOR (8 CLASSES, 64B ALIGNED)", COL_TEXT_DIM);
    y += 17;
    for (int i = 0; i < 4; i++) {
        slab_class_stats_t c0, c1;
        slab_get_class_stats(i, &c0);
        slab_get_class_stats(i + 4, &c1);
        char row[80];
        ksnprintf(row, sizeof(row), "%4luB: act=%-3lu pg=%-2lu  |  %4luB: act=%-3lu pg=%-2lu",
            (unsigned long)c0.obj_size, (unsigned long)c0.active_objects, (unsigned long)c0.pages_allocated,
            (unsigned long)c1.obj_size, (unsigned long)c1.active_objects, (unsigned long)c1.pages_allocated);
        gfx_draw_text_clipped(px, y, pw, row, COL_TEXT);
        y += 16;
    }

    y += 6;
    gfx_draw_hline(px, y, pw, COL_HAIRLINE);
    y += 8;

    /* 3. Live Scheduler Thread Table */
    gfx_draw_text(px, y, "SCHEDULER THREADS (O(1) 64-PRIO BITMAP)", COL_TEXT_DIM);
    y += 16;
    sched_thread_info_t list[6];
    size_t n = sched_list_threads(list, 6);
    for (size_t i = 0; i < n && i < 3; i++) {
        char trow[64];
        ksnprintf(trow, sizeof(trow), "TID %-2u  PRIO %-2u  %-3s  %s",
            list[i].tid, (unsigned)list[i].priority, state_short(list[i].state), list[i].name);
        gfx_draw_text_clipped(px, y, pw, trow, (list[i].state == THREAD_RUNNING) ? COL_GREEN : COL_TEXT);
        y += 16;
    }

    y += 6;
    gfx_draw_hline(px, y, pw, COL_HAIRLINE);
    y += 8;

    /* 4. Hardware-Counter Telemetry Sparkline */
    gfx_draw_text(px, y, "HW COUNTER PROBE LATENCY (TICKS)", COL_TEXT_DIM);
    y += 18;
    int32_t chart_h = (cy + ch - 12) - y;
    if (chart_h >= 28) {
        gfx_fill_rect(px, y, pw, chart_h, COL_SURFACE_ALT);
        gfx_draw_rect(px, y, pw, chart_h, COL_HAIRLINE);
        gfx_draw_sparkline(px + 4, y + 4, pw - 8, chart_h - 8, g_telem, g_telem_count, COL_ACCENT, 0x1D2330U);
    }
}

static void render_app_files(const de_window_t *win, int32_t cx, int32_t cy, int32_t cw, int32_t ch) {
    REX_UNUSED(win);
    int32_t side_w = 166;

    /* Left sidebar: RamFS mount points & directory entries */
    gfx_fill_rect(cx, cy, side_w, ch, COL_SURFACE_ALT);
    gfx_draw_vline(cx + side_w, cy, ch, COL_HAIRLINE);

    int32_t y = cy + 10;
    gfx_draw_text(cx + 10, y, "MOUNTS (RAMFS)", COL_TEXT_DIM);
    y += 18;

    static const char *dirs[4] = { "/", "/etc", "/proc", "/home/alex" };
    for (int i = 0; i < 4; i++) {
        bool sel = (kstrcmp(g_files.selected_dir, dirs[i]) == 0);
        if (sel) {
            gfx_fill_rect(cx + 6, y - 1, side_w - 12, 18, 0x1F293BU);
        }
        gfx_draw_text_clipped(cx + 12, y, side_w - 20, dirs[i], sel ? COL_ACCENT : COL_TEXT);
        y += 19;
    }

    y += 6;
    gfx_draw_hline(cx + 10, y, side_w - 20, COL_HAIRLINE);
    y += 8;

    gfx_draw_text_clipped(cx + 10, y, side_w - 16, "ENTRIES", COL_TEXT_DIM);
    y += 18;

    vfs_dirent_t ents[12];
    int n = vfs_readdir(g_files.selected_dir, ents, 12);
    for (int i = 0; i < n && y + 16 < cy + ch - 6; i++) {
        char lbl[48];
        if (ents[i].type == VFS_DIR) {
            ksnprintf(lbl, sizeof(lbl), "d %s/", ents[i].name);
        } else if (ents[i].type == VFS_PROC) {
            ksnprintf(lbl, sizeof(lbl), "p %s", ents[i].name);
        } else {
            ksnprintf(lbl, sizeof(lbl), "- %s", ents[i].name);
        }
        gfx_draw_text_clipped(cx + 10, y, side_w - 16, lbl,
            (ents[i].type == VFS_DIR) ? COL_AMBER : COL_TEXT);
        y += 17;
    }

    /* Right pane: Live file content preview */
    int32_t rx = cx + side_w + 12;
    int32_t rw = cw - side_w - 24;
    int32_t ry = cy + 10;

    gfx_draw_text_clipped(rx, ry, rw, g_files.selected_file, COL_ACCENT);
    ry += 18;
    gfx_draw_hline(rx, ry, rw, COL_HAIRLINE);
    ry += 8;

    char content[768];
    ssize_t rlen = vfs_read(g_files.selected_file, content, sizeof(content) - 1, 0);
    if (rlen >= 0) {
        content[rlen] = '\0';
        const char *p = content;
        while (*p && ry + 16 < cy + ch - 6) {
            const char *nl = p;
            while (*nl && *nl != '\n') nl++;
            char line[64];
            size_t l = (size_t)(nl - p);
            if (l >= sizeof(line)) l = sizeof(line) - 1;
            kmemcpy(line, p, l);
            line[l] = '\0';
            gfx_draw_text_clipped(rx, ry, rw, line, COL_TEXT);
            ry += 16;
            p = (*nl == '\n') ? (nl + 1) : nl;
        }
    } else {
        gfx_draw_text(rx, ry, "(unable to read file)", COL_TEXT_DIM);
    }
}

static void render_app_bench(const de_window_t *win, int32_t cx, int32_t cy, int32_t cw, int32_t ch) {
    REX_UNUSED(win);
    REX_UNUSED(ch);
    int32_t px = cx + 12;
    int32_t pw = cw - 24;
    int32_t y  = cy + 10;

    const rex_bench_result_t *res = NULL;
    size_t n = rex_get_bench_results(&res);

    char sub[72];
    ksnprintf(sub, sizeof(sub), "HW COUNTER: %s (%lu MHz)",
        hal_arch_name(), (unsigned long)(hal_counter_freq_hz() / 1000000ULL));
    gfx_draw_text_clipped(px, y, pw, sub, COL_TEXT_DIM);
    y += 20;

    gfx_draw_text(px, y, "OPERATION", COL_TEXT_FAINT);
    gfx_draw_text(px + pw - 128, y, "TICKS/OP", COL_TEXT_FAINT);
    gfx_draw_text(px + pw - 48, y, "OPS", COL_TEXT_FAINT);
    y += 16;
    gfx_draw_hline(px, y, pw, COL_HAIRLINE);
    y += 8;

    uint64_t max_t = 1;
    for (size_t i = 0; i < n; i++) {
        if (res[i].ticks_x100 > max_t) max_t = res[i].ticks_x100;
    }

    for (size_t i = 0; i < n && y + 32 < cy + ch; i++) {
        /* Short clean label */
        gfx_draw_text_clipped(px, y, pw - 140, res[i].name, COL_TEXT);

        char val[32];
        ksnprintf(val, sizeof(val), "%4lu.%02lu",
            (unsigned long)(res[i].ticks_x100 / 100),
            (unsigned long)(res[i].ticks_x100 % 100));
        gfx_draw_text(px + pw - 128, y, val, (i == n - 1) ? COL_AMBER : COL_ACCENT);

        char ops[24];
        ksnprintf(ops, sizeof(ops), "%luk", (unsigned long)(res[i].ops / 1000ULL));
        gfx_draw_text(px + pw - 48, y, ops, COL_TEXT_DIM);
        y += 17;

        /* Clean relative horizontal bar */
        gfx_fill_rect(px, y, pw, 6, COL_SURFACE_ALT);
        int32_t bw = (int32_t)((res[i].ticks_x100 * (uint64_t)pw) / max_t);
        if (bw < 8) bw = 8;
        gfx_fill_rect(px, y, bw, 6, (i == n - 1) ? COL_AMBER : COL_ACCENT);
        y += 16;
    }
}

/* ---------------- Window Chrome & Mouse Cursor ---------------- */

static void draw_window(const de_window_t *win, bool focused) {
    if (!win->visible || win->minimized) return;

    gfx_reset_clip();
    gfx_draw_shadow(win->x, win->y, win->w, win->h, 6);

    /* Window surface */
    gfx_fill_rounded_rect(win->x, win->y, win->w, win->h, 4, COL_SURFACE);

    /* Titlebar */
    uint32_t hdr_col = focused ? COL_HEADER_FOC : COL_HEADER_UNF;
    gfx_fill_rect(win->x + 1, win->y + 1, win->w - 2, TITLEBAR_H - 1, hdr_col);
    if (focused) {
        gfx_fill_rect(win->x + 1, win->y + 1, win->w - 2, 2, COL_ACCENT);
    }
    gfx_draw_hline(win->x + 1, win->y + TITLEBAR_H, win->w - 2, COL_HAIRLINE);

    /* Outer 1px hairline border */
    gfx_draw_rounded_rect(win->x, win->y, win->w, win->h, 4, focused ? COL_BORDER_FOC : COL_BORDER);

    /* Title text */
    gfx_draw_text_clipped(win->x + 12, win->y + 6, win->w - 72, win->title,
                          focused ? COL_TEXT : COL_TEXT_DIM);

    /* Minimal workstation window buttons: minimize (_) and close (x) */
    int32_t bx_close = win->x + win->w - 24;
    int32_t bx_min   = win->x + win->w - 44;
    int32_t by_btn   = win->y + 6;
    gfx_draw_rect(bx_min, by_btn, 16, 16, COL_BORDER);
    gfx_draw_hline(bx_min + 4, by_btn + 11, 8, COL_TEXT_DIM);

    gfx_draw_rect(bx_close, by_btn, 16, 16, COL_BORDER);
    gfx_draw_line(bx_close + 4, by_btn + 4, bx_close + 11, by_btn + 11, COL_TEXT_DIM);
    gfx_draw_line(bx_close + 11, by_btn + 4, bx_close + 4, by_btn + 11, COL_TEXT_DIM);

    /* Client area clipped cleanly */
    int32_t cx = win->x + 1;
    int32_t cy = win->y + TITLEBAR_H + 1;
    int32_t cw = win->w - 2;
    int32_t ch = win->h - TITLEBAR_H - 2;
    gfx_set_clip(cx, cy, cw, ch);

    switch (win->app) {
    case DE_APP_TERMINAL: render_app_terminal(win, cx, cy, cw, ch); break;
    case DE_APP_MONITOR:  render_app_monitor(win, cx, cy, cw, ch);  break;
    case DE_APP_FILES:    render_app_files(win, cx, cy, cw, ch);    break;
    case DE_APP_BENCH:    render_app_bench(win, cx, cy, cw, ch);    break;
    }

    gfx_reset_clip();
}

static void draw_cursor(int32_t x, int32_t y) {
    static const char *shape[14] = {
        "X           ",
        "XX          ",
        "X.X         ",
        "X..X        ",
        "X...X       ",
        "X....X      ",
        "X.....X     ",
        "X......X    ",
        "X.......X   ",
        "X....XXXX   ",
        "X..XX       ",
        "X.X         ",
        "XX          ",
        "X           ",
    };
    for (int row = 0; row < 14; row++) {
        for (int col = 0; shape[row][col] != '\0'; col++) {
            char c = shape[row][col];
            if (c == 'X') gfx_put_pixel(x + col, y + row, 0x0A0C10U);
            else if (c == '.') gfx_put_pixel(x + col, y + row, 0xF0F4FAU);
        }
    }
}

void de_render(void) {
    gfx_reset_clip();
    draw_desktop_bg();
    draw_topbar();

    for (size_t i = 0; i < g_win_count; i++) {
        de_window_t *w = find_win(g_zorder[i]);
        if (w) {
            draw_window(w, w->id == g_focused_id);
        }
    }

    draw_dock();
    draw_cursor(g_mouse_x, g_mouse_y);
    gfx_present();
}

/* ---------------- Interactive Event Handling ---------------- */

void de_handle_event(const hal_input_event_t *ev) {
    if (!ev) return;

    if (ev->type == HAL_INPUT_KEY && ev->pressed && ev->ascii != 0) {
        de_window_t *foc = find_win(g_focused_id);
        if (foc && foc->app == DE_APP_TERMINAL) {
            if (ev->ascii == '\n' || ev->ascii == '\r') {
                g_term.input[g_term.input_len] = '\0';
                term_run_cmd(g_term.input);
                g_term.input_len = 0;
                g_term.input[0]  = '\0';
            } else if (ev->ascii == '\b') {
                if (g_term.input_len > 0) {
                    g_term.input[--g_term.input_len] = '\0';
                }
            } else if (ev->ascii >= 0x20 && ev->ascii <= 0x7E) {
                if (g_term.input_len + 1 < sizeof(g_term.input)) {
                    g_term.input[g_term.input_len++] = ev->ascii;
                    g_term.input[g_term.input_len]   = '\0';
                }
            }
        }
        return;
    }

    if (ev->type == HAL_INPUT_MOUSE) {
        g_mouse_x += ev->dx;
        g_mouse_y += ev->dy;
        if (g_mouse_x < 0) g_mouse_x = 0;
        if (g_mouse_y < 0) g_mouse_y = 0;
        if (g_mouse_x >= (int32_t)gfx_width())  g_mouse_x = (int32_t)gfx_width() - 1;
        if (g_mouse_y >= (int32_t)gfx_height()) g_mouse_y = (int32_t)gfx_height() - 1;

        bool left = (ev->buttons & 0x01) != 0;
        if (left && !g_mouse_left) {
            /* Check dock clicks first */
            int32_t dx = ((int32_t)gfx_width() - DOCK_W) / 2;
            int32_t dy = (int32_t)gfx_height() - DOCK_H - 12;
            if (g_mouse_x >= dx && g_mouse_x < dx + DOCK_W &&
                g_mouse_y >= dy && g_mouse_y < dy + DOCK_H) {
                int32_t slot = (g_mouse_x - (dx + 8)) / ((DOCK_W - 16) / 4);
                static const de_app_id_t apps[4] = { DE_APP_TERMINAL, DE_APP_MONITOR, DE_APP_FILES, DE_APP_BENCH };
                if (slot >= 0 && slot < 4) {
                    for (size_t k = 0; k < g_win_count; k++) {
                        if (g_wins[k].app == apps[slot]) {
                            de_focus_window(g_wins[k].id);
                            break;
                        }
                    }
                }
            } else {
                /* Hit-test windows top-down */
                for (int i = (int)g_win_count - 1; i >= 0; i--) {
                    de_window_t *w = find_win(g_zorder[i]);
                    if (!w || !w->visible || w->minimized) continue;
                    if (g_mouse_x >= w->x && g_mouse_x < w->x + w->w &&
                        g_mouse_y >= w->y && g_mouse_y < w->y + w->h) {
                        de_focus_window(w->id);
                        if (g_mouse_y < w->y + TITLEBAR_H) {
                            /* Check minimize/close buttons */
                            if (g_mouse_x >= w->x + w->w - 24) {
                                w->visible = false;
                            } else if (g_mouse_x >= w->x + w->w - 44) {
                                w->minimized = true;
                            } else {
                                g_drag_win   = w->id;
                                g_drag_off_x = g_mouse_x - w->x;
                                g_drag_off_y = g_mouse_y - w->y;
                            }
                        }
                        break;
                    }
                }
            }
        } else if (left && g_drag_win >= 0) {
            de_window_t *w = find_win(g_drag_win);
            if (w) {
                w->x = g_mouse_x - g_drag_off_x;
                w->y = g_mouse_y - g_drag_off_y;
                if (w->y < TOPBAR_H) w->y = TOPBAR_H;
            }
        } else if (!left) {
            g_drag_win = -1;
        }
        g_mouse_left = left;
    }
}

void de_run_loop(void) {
    uint64_t ticks = 0;
    for (;;) {
        bool dirty = false;
        hal_input_event_t ev;
        while (hal_input_poll(&ev)) {
            de_handle_event(&ev);
            dirty = true;
        }
        if ((ticks % 500000ULL) == 0) {
            telem_sample();
            dirty = true;
        }
        if (dirty) {
            de_render();
        }
        ticks++;
        hal_cpu_relax();
    }
}
