#include <rex/de.h>
#include <rex/gfx.h>
#include <rex/vfs.h>
#include <rex/blk.h>
#include <rex/fat32.h>
#include <rex/net.h>
#include <rex/acpi.h>
#include <rex/user.h>
#include <rex/shell.h>
#include <rex/pmm.h>
#include <rex/slab.h>
#include <rex/vmm.h>
#include <rex/sched.h>
#include <rex/serial.h>
#include <rex/test.h>

/* ===================== 1. FILE EXPLORER ===================== */
static char         g_exp_dir[VFS_MAX_PATH];
static vfs_dirent_t g_exp_entries[32];
static int          g_exp_count = 0;
static int          g_exp_selected = -1;
static int          g_exp_new_seq = 1;
static bool         g_exp_ctx_open = false;
static int32_t      g_exp_ctx_x = 0, g_exp_ctx_y = 0;
static int          g_exp_ctx_row = -1;

static void explorer_refresh(void) {
    g_exp_count = vfs_readdir(g_exp_dir, g_exp_entries, 32);
    if (g_exp_count < 0) g_exp_count = 0;
    if (g_exp_selected >= g_exp_count) g_exp_selected = -1;
}

void de_explorer_refresh(void) {
    explorer_refresh();
}

static void explorer_new_file(void) {
    char np[VFS_MAX_PATH];
    ksnprintf(np, sizeof(np), "%s%sNOTE%d.TXT",
              g_exp_dir, (kstrcmp(g_exp_dir, "/") == 0) ? "" : "/", g_exp_new_seq++);
    const char *txt = "Created in RexOS v0.4.0 File Explorer.\n";
    vfs_write(np, txt, kstrlen(txt));
    explorer_refresh();
}

static void explorer_new_dir(void) {
    char np[VFS_MAX_PATH];
    ksnprintf(np, sizeof(np), "%s%sDIR%d",
              g_exp_dir, (kstrcmp(g_exp_dir, "/") == 0) ? "" : "/", g_exp_new_seq++);
    vfs_mkdir(np);
    explorer_refresh();
}

static void explorer_delete_selected(void) {
    if (g_exp_selected < 0 || g_exp_selected >= g_exp_count) return;
    char full[VFS_MAX_PATH];
    ksnprintf(full, sizeof(full), "%s%s%s",
              g_exp_dir, (kstrcmp(g_exp_dir, "/") == 0) ? "" : "/", g_exp_entries[g_exp_selected].name);
    vfs_unlink(full);
    g_exp_selected = -1;
    explorer_refresh();
}

static void explorer_cd(const char *path) {
    kstrncpy(g_exp_dir, path, sizeof(g_exp_dir) - 1);
    g_exp_dir[sizeof(g_exp_dir) - 1] = '\0';
    g_exp_selected = -1;
    explorer_refresh();
}

static void explorer_up(void) {
    if (kstrcmp(g_exp_dir, "/") == 0) return;
    size_t len = kstrlen(g_exp_dir);
    while (len > 1 && g_exp_dir[len - 1] != '/') len--;
    if (len == 1) g_exp_dir[1] = '\0';
    else g_exp_dir[len - 1] = '\0';
    explorer_refresh();
}

/* ===================== 2. NOTEPAD ===================== */
static char g_note_path[VFS_MAX_PATH];
static char g_note_buf[VFS_MAX_FILE_DATA];
static size_t g_note_len = 0;
static char g_note_status[48];

void de_notepad_load_file(const char *path) {
    kstrncpy(g_note_path, path, sizeof(g_note_path) - 1);
    g_note_path[sizeof(g_note_path) - 1] = '\0';
    ssize_t n = vfs_read(path, g_note_buf, sizeof(g_note_buf) - 1, 0);
    if (n < 0) n = 0;
    g_note_buf[n] = '\0';
    g_note_len = (size_t)n;
    ksnprintf(g_note_status, sizeof(g_note_status), "Loaded %lu bytes", (unsigned long)g_note_len);
}

static void notepad_save(void) {
    if (g_note_path[0] == '\0') {
        kstrncpy(g_note_path, "/tmp/untitled.txt", sizeof(g_note_path) - 1);
    }
    ssize_t n = vfs_write(g_note_path, g_note_buf, g_note_len);
    if (n >= 0) {
        ksnprintf(g_note_status, sizeof(g_note_status), "Saved (%lu B)", (unsigned long)n);
        explorer_refresh();
    } else {
        kstrncpy(g_note_status, "Save failed (read-only)", sizeof(g_note_status) - 1);
    }
}

/* ===================== 3. CALCULATOR ===================== */
static int64_t g_calc_acc = 0;
static int64_t g_calc_val = 8192;
static char    g_calc_op = 0;
static bool    g_calc_fresh = true;
static char    g_calc_expr[48] = "128 * 64 =";

static void calc_apply_op(void) {
    if (g_calc_op == '+') g_calc_val = g_calc_acc + g_calc_val;
    else if (g_calc_op == '-') g_calc_val = g_calc_acc - g_calc_val;
    else if (g_calc_op == '*') g_calc_val = g_calc_acc * g_calc_val;
    else if (g_calc_op == '/') g_calc_val = (g_calc_val != 0) ? (g_calc_acc / g_calc_val) : 0;
    else if (g_calc_op == '%') g_calc_val = (g_calc_val != 0) ? (g_calc_acc % g_calc_val) : 0;
}

static void calc_press(const char *btn) {
    if (btn[0] >= '0' && btn[0] <= '9' && btn[1] == '\0') {
        int d = btn[0] - '0';
        if (g_calc_fresh) {
            g_calc_val = d;
            g_calc_fresh = false;
        } else if (g_calc_val < 999999999999LL && g_calc_val > -999999999999LL) {
            g_calc_val = g_calc_val * 10 + (g_calc_val < 0 ? -d : d);
        }
        return;
    }
    if (kstrcmp(btn, "C") == 0) {
        g_calc_acc = 0; g_calc_val = 0; g_calc_op = 0; g_calc_fresh = true;
        g_calc_expr[0] = '\0';
    } else if (kstrcmp(btn, "CE") == 0) {
        g_calc_val = 0; g_calc_fresh = true;
    } else if (kstrcmp(btn, "BS") == 0) {
        g_calc_val /= 10;
    } else if (kstrcmp(btn, "+/-") == 0) {
        g_calc_val = -g_calc_val;
    } else if (btn[0] == '+' || btn[0] == '-' || btn[0] == '*' || btn[0] == '/' || btn[0] == '%') {
        if (g_calc_op && !g_calc_fresh) calc_apply_op();
        g_calc_acc = g_calc_val;
        g_calc_op = btn[0];
        g_calc_fresh = true;
        ksnprintf(g_calc_expr, sizeof(g_calc_expr), "%ld %c", (long)g_calc_acc, g_calc_op);
    } else if (btn[0] == '=') {
        if (g_calc_op) {
            int64_t rhs = g_calc_val;
            ksnprintf(g_calc_expr, sizeof(g_calc_expr), "%ld %c %ld =", (long)g_calc_acc, g_calc_op, (long)rhs);
            calc_apply_op();
            g_calc_op = 0;
            g_calc_fresh = true;
        }
    }
}

/* ===================== 4. TASK MANAGER ===================== */
static int g_tm_tab = 0; /* 0 = Performance, 1 = Processes */

/* ===================== 5. WINDOWS TERMINAL (rexsh) ===================== */
#define TERM_MAX_LINES 32
#define TERM_LINE_CAP  96

static char          g_term_lines[TERM_MAX_LINES][TERM_LINE_CAP];
static size_t        g_term_count = 0;
static char          g_term_input[80];
static size_t        g_term_input_len = 0;
static rexsh_state_t g_term_shell;

static void term_push_char(char c) {
    if (g_term_count == 0) {
        g_term_count = 1;
        g_term_lines[0][0] = '\0';
    }
    if (c == '\n') {
        if (g_term_count < TERM_MAX_LINES) {
            g_term_lines[g_term_count++][0] = '\0';
        } else {
            for (size_t i = 1; i < TERM_MAX_LINES; i++) {
                kmemcpy(g_term_lines[i - 1], g_term_lines[i], TERM_LINE_CAP);
            }
            g_term_lines[TERM_MAX_LINES - 1][0] = '\0';
        }
        return;
    }
    char *cur = g_term_lines[g_term_count - 1];
    size_t l = kstrlen(cur);
    if (l + 1 < TERM_LINE_CAP) {
        cur[l] = c;
        cur[l + 1] = '\0';
    }
}

static void term_write(void *ctx, const char *s) {
    REX_UNUSED(ctx);
    while (*s) term_push_char(*s++);
}

static void term_clear(void *ctx) {
    REX_UNUSED(ctx);
    g_term_count = 1;
    g_term_lines[0][0] = '\0';
}

static void term_run_cmd(const char *cmd) {
    char hdr[128];
    ksnprintf(hdr, sizeof(hdr), "alex@rexos:%s$ %s\n", g_term_shell.cwd, cmd);
    term_write(NULL, hdr);
    rexsh_exec(&g_term_shell, cmd);
}

/* ===================== 6. PAINT ===================== */
#define PAINT_W 440
#define PAINT_H 240

static uint32_t g_paint_buf[PAINT_W * PAINT_H];
static uint32_t g_paint_color = 0x38A3FF;
static int32_t  g_paint_brush = 4;
static int32_t  g_paint_last_x = -1;
static int32_t  g_paint_last_y = -1;

static const uint32_t g_paint_palette[8] = {
    0x11151C, 0xFFFFFF, 0xFF4D4F, 0xFF9F1C,
    0xFFD93D, 0x34D399, 0x38A3FF, 0xA78BFA
};

static void paint_dot(int32_t cx, int32_t cy, int32_t r, uint32_t col) {
    for (int32_t dy = -r; dy <= r; dy++) {
        int32_t py = cy + dy;
        if (py < 0 || py >= PAINT_H) continue;
        for (int32_t dx = -r; dx <= r; dx++) {
            int32_t px = cx + dx;
            if (px < 0 || px >= PAINT_W) continue;
            if (dx * dx + dy * dy <= r * r) {
                g_paint_buf[py * PAINT_W + px] = col;
            }
        }
    }
}

static void paint_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t r, uint32_t col) {
    int32_t dx = (x1 >= x0) ? (x1 - x0) : (x0 - x1);
    int32_t dy = (y1 >= y0) ? (y1 - y0) : (y0 - y1);
    int32_t steps = (dx > dy) ? dx : dy;
    if (steps <= 0) { paint_dot(x0, y0, r, col); return; }
    for (int32_t i = 0; i <= steps; i++) {
        int32_t px = x0 + (int32_t)(((int64_t)(x1 - x0) * i) / steps);
        int32_t py = y0 + (int32_t)(((int64_t)(y1 - y0) * i) / steps);
        paint_dot(px, py, r, col);
    }
}

static void paint_seed_canvas(void) {
    for (int32_t y = 0; y < PAINT_H; y++) {
        uint32_t r = (uint32_t)(18 + (y * 28) / PAINT_H);
        uint32_t g = (uint32_t)(28 + (y * 55) / PAINT_H);
        uint32_t b = (uint32_t)(58 + (y * 75) / PAINT_H);
        uint32_t c = (r << 16) | (g << 8) | b;
        for (int32_t x = 0; x < PAINT_W; x++) {
            g_paint_buf[y * PAINT_W + x] = c;
        }
    }
    /* Crisp sun */
    paint_dot(335, 62, 26, 0xFFD93D);
    paint_dot(335, 62, 20, 0xFFF3B0);
    /* Layered geometric mountains */
    for (int32_t x = 0; x < PAINT_W; x++) {
        int32_t h1 = 155 - ((x < 170) ? (x * 75 / 170) : ((340 - x) * 75 / 170));
        if (h1 < 155) {
            for (int32_t y = h1; y < PAINT_H; y++) {
                if (y >= 0 && y < PAINT_H) g_paint_buf[y * PAINT_W + x] = 0x1E3A5F;
            }
        }
        int32_t dx2 = (x > 260) ? (x - 260) : (260 - x);
        int32_t h2 = 175 - (90 - dx2 * 90 / 160);
        if (dx2 < 160 && h2 < 175) {
            for (int32_t y = h2; y < PAINT_H; y++) {
                if (y >= 0 && y < PAINT_H) g_paint_buf[y * PAINT_W + x] = 0x12263F;
            }
        }
        /* Foreground water shimmer */
        for (int32_t y = 185; y < PAINT_H; y++) {
            g_paint_buf[y * PAINT_W + x] = ((y & 3) == 0 && x > 290 && x < 380) ? 0x9BD8FF : 0x0C1C33;
        }
    }
}

/* ===================== 7. SETTINGS ===================== */
static int g_set_tab = 0; /* 0 = Personalization, 1 = Display & RAM, 2 = About */

/* ===================== INIT ===================== */
void de_apps_init(void) {
    if (fat32_is_mounted()) {
        explorer_cd("/disk");
    } else {
        explorer_cd("/home/alex");
    }
    de_notepad_load_file("/home/alex/welcome.txt");

    term_clear(NULL);
    rexsh_init(&g_term_shell, term_write, term_clear, NULL);
    g_term_input[0] = '\0';
    g_term_input_len = 0;
    term_run_cmd("uname");
    term_run_cmd("lscpu");
    if (net_is_present()) {
        term_run_cmd("ifconfig");
        net_info_t ni;
        net_get_info(&ni);
        if (ni.gateway != 0U) {
            char cmd[48], gw_s[20];
            net_format_ip(ni.gateway, gw_s, sizeof(gw_s));
            ksnprintf(cmd, sizeof(cmd), "ping %s", gw_s);
            term_run_cmd(cmd);
        }
    }
    term_run_cmd("ls /disk");

    paint_seed_canvas();
}

/* ===================== DRAW DISPATCH ===================== */

static void draw_explorer(int32_t x, int32_t y, int32_t w, int32_t h) {
    const de_theme_t *th = de_get_theme();
    int32_t side_w = 132;
    int32_t bar_h = 36;

    /* Top toolbar + breadcrumb */
    gfx_fill_rect(x, y, w, bar_h, th->win_surface);
    gfx_draw_hline(x, y + bar_h - 1, w, th->divider);

    /* Up button */
    gfx_fill_round_rect_aa(x + 8, y + 6, 40, 24, 5, th->win_card, 255);
    gfx_draw_round_rect_aa(x + 8, y + 6, 40, 24, 5, th->divider, 255);
    gfx_draw_text_aa(x + 19, y + 10, "Up", &g_font_ui_12, th->text);

    /* + File, + Dir, Del buttons */
    gfx_fill_round_rect_aa(x + 52, y + 6, 50, 24, 5, th->win_card, 255);
    gfx_draw_round_rect_aa(x + 52, y + 6, 50, 24, 5, th->divider, 255);
    gfx_draw_text_aa(x + 60, y + 10, "+ File", &g_font_ui_12, th->text);

    gfx_fill_round_rect_aa(x + 106, y + 6, 50, 24, 5, th->win_card, 255);
    gfx_draw_round_rect_aa(x + 106, y + 6, 50, 24, 5, th->divider, 255);
    gfx_draw_text_aa(x + 115, y + 10, "+ Dir", &g_font_ui_12, th->text);

    gfx_fill_round_rect_aa(x + 160, y + 6, 40, 24, 5, th->win_card, 255);
    gfx_draw_round_rect_aa(x + 160, y + 6, 40, 24, 5, th->divider, 255);
    gfx_draw_text_aa(x + 169, y + 10, "Del", &g_font_ui_12, th->text_dim);

    /* Breadcrumb address bar */
    int32_t ax = x + 206;
    int32_t aw = w - 214;
    gfx_fill_round_rect_aa(ax, y + 6, aw, 24, 5, th->win_bg, 255);
    gfx_draw_round_rect_aa(ax, y + 6, aw, 24, 5, th->divider, 255);
    char crumb[VFS_MAX_PATH + 16];
    ksnprintf(crumb, sizeof(crumb), "This PC  >  %s", g_exp_dir);
    gfx_draw_text_aa_clipped(ax + 10, y + 10, aw - 16, crumb, &g_font_ui_12, th->text);

    /* Left sidebar */
    int32_t cy = y + bar_h;
    int32_t ch = h - bar_h;
    gfx_fill_rect(x, cy, side_w, ch, th->win_surface);
    gfx_draw_vline(x + side_w - 1, cy, ch, th->divider);

    static const char *nav_labels[6] = { "Local Disk (/disk)", "This PC (/)", "/home/alex", "/etc", "/proc", "/tmp" };
    static const char *nav_paths[6]  = { "/disk", "/", "/home/alex", "/etc", "/proc", "/tmp" };
    for (int i = 0; i < 6; i++) {
        int32_t ny = cy + 8 + i * 28;
        bool active = (kstrcmp(g_exp_dir, nav_paths[i]) == 0);
        if (active) {
            gfx_fill_round_rect_aa(x + 8, ny, side_w - 16, 26, 5, th->hover_bg, 255);
            gfx_fill_round_rect_aa(x + 8, ny + 5, 3, 16, 1, th->accent_bright, 255);
        }
        gfx_draw_text_aa(x + 18, ny + 5, nav_labels[i], &g_font_ui_12, active ? th->text : th->text_dim);
    }

    /* File list header */
    int32_t lx = x + side_w + 10;
    int32_t lw = w - side_w - 20;
    gfx_draw_text_aa(lx + 26, cy + 8, "Name", &g_font_ui_12, th->text_dim);
    gfx_draw_text_aa(lx + lw - 125, cy + 8, "Type", &g_font_ui_12, th->text_dim);
    gfx_draw_text_aa(lx + lw - 55, cy + 8, "Size", &g_font_ui_12, th->text_dim);
    gfx_draw_hline(lx, cy + 26, lw, th->divider);

    for (int i = 0; i < g_exp_count; i++) {
        int32_t ry = cy + 32 + i * 28;
        if (ry + 24 > y + h - 22) break;
        if (i == g_exp_selected) {
            gfx_fill_round_rect_aa(lx, ry, lw, 24, 4, th->hover_bg, 255);
        }
        if (g_exp_entries[i].type == VFS_DIR) {
            de_draw_folder_icon(lx + 4, ry + 3, 18);
        } else {
            de_draw_file_icon(lx + 4, ry + 3, 18);
        }
        gfx_draw_text_aa_clipped(lx + 28, ry + 4, lw - 160, g_exp_entries[i].name, &g_font_ui_14, th->text);
        const char *tstr = (g_exp_entries[i].type == VFS_DIR) ? "Folder" :
                           (g_exp_entries[i].type == VFS_PROC) ? "Kernel" : "Text";
        gfx_draw_text_aa(lx + lw - 125, ry + 5, tstr, &g_font_ui_12, th->text_dim);
        if (g_exp_entries[i].type != VFS_DIR) {
            char sbuf[24];
            ksnprintf(sbuf, sizeof(sbuf), "%lu B", (unsigned long)g_exp_entries[i].size);
            gfx_draw_text_aa(lx + lw - 55, ry + 5, sbuf, &g_font_ui_12, th->text_dim);
        }
    }

    /* Footer */
    char fstr[64];
    ksnprintf(fstr, sizeof(fstr), "%d items  |  Click file to edit in Notepad", g_exp_count);
    gfx_draw_text_aa(lx, y + h - 18, fstr, &g_font_ui_12, th->text_dim);
}

/* Render File Explorer right-click context menu if open */
static void draw_explorer_ctx(int32_t wx, int32_t wy) {
    if (!g_exp_ctx_open) return;
    const de_theme_t *th = de_get_theme();
    int32_t mx = wx + g_exp_ctx_x;
    int32_t my = wy + g_exp_ctx_y;
    int32_t mw = 132, mh = 112;
    gfx_draw_shadow_round_rect(mx, my, mw, mh, 6, 10, 110);
    gfx_fill_round_rect_aa(mx, my, mw, mh, 6, th->win_card, 248);
    gfx_draw_round_rect_aa(mx, my, mw, mh, 6, th->win_border_foc, 255);
    static const char *items[4] = { "Open", "New File", "New Folder", "Delete" };
    for (int i = 0; i < 4; i++) {
        gfx_draw_text_aa(mx + 12, my + 8 + i * 25, items[i], &g_font_ui_12, (i == 3) ? 0xFF7B72 : th->text);
    }
}

static void draw_notepad(int32_t x, int32_t y, int32_t w, int32_t h) {
    const de_theme_t *th = de_get_theme();
    int32_t bar_h = 34;

    gfx_fill_rect(x, y, w, bar_h, th->win_surface);
    gfx_draw_hline(x, y + bar_h - 1, w, th->divider);

    /* Save button */
    gfx_fill_round_rect_aa(x + 10, y + 5, 56, 24, 5, th->accent, 255);
    gfx_draw_text_aa(x + 23, y + 9, "Save", &g_font_ui_12, 0xFFFFFF);

    /* New button */
    gfx_fill_round_rect_aa(x + 72, y + 5, 48, 24, 5, th->win_card, 255);
    gfx_draw_round_rect_aa(x + 72, y + 5, 48, 24, 5, th->divider, 255);
    gfx_draw_text_aa(x + 83, y + 9, "New", &g_font_ui_12, th->text);

    /* Path & status */
    gfx_draw_text_aa_clipped(x + 132, y + 9, w - 240, g_note_path, &g_font_ui_12, th->text_dim);
    int32_t sw = gfx_measure_text_aa(g_note_status, &g_font_ui_12);
    gfx_draw_text_aa(x + w - sw - 12, y + 9, g_note_status, &g_font_ui_12, th->accent_bright);

    /* Text canvas */
    int32_t tx = x + 12;
    int32_t ty = y + bar_h + 10;
    int32_t lh = (int32_t)g_font_mono_13.line_height + 2;
    int32_t cx = tx;
    int32_t cy = ty;

    gfx_set_clip(x + 6, y + bar_h + 4, w - 12, h - bar_h - 12);
    char ch_s[2] = { 0, 0 };
    for (size_t i = 0; i < g_note_len; i++) {
        char c = g_note_buf[i];
        if (c == '\n') {
            cx = tx;
            cy += lh;
            if (cy > y + h - 16) break;
            continue;
        }
        ch_s[0] = c;
        gfx_draw_text_aa(cx, cy, ch_s, &g_font_mono_13, th->text);
        cx += 8;
        if (cx > x + w - 20) {
            cx = tx;
            cy += lh;
        }
    }
    /* Caret */
    gfx_fill_rect(cx, cy + 1, 2, 14, th->accent_bright);
    gfx_reset_clip();
}

static const char *g_calc_grid[5][4] = {
    { "%",  "CE", "C",  "BS" },
    { "7",  "8",  "9",  "/"  },
    { "4",  "5",  "6",  "*"  },
    { "1",  "2",  "3",  "-"  },
    { "+/-","0",  "=",  "+"  },
};

static void draw_calculator(int32_t x, int32_t y, int32_t w, int32_t h) {
    const de_theme_t *th = de_get_theme();
    /* Display area */
    int32_t disp_h = 84;
    gfx_fill_round_rect_aa(x + 10, y + 8, w - 20, disp_h, 8, th->win_surface, 255);
    gfx_draw_round_rect_aa(x + 10, y + 8, w - 20, disp_h, 8, th->divider, 255);

    int32_t ew = gfx_measure_text_aa(g_calc_expr, &g_font_ui_12);
    gfx_draw_text_aa(x + w - 22 - ew, y + 18, g_calc_expr, &g_font_ui_12, th->text_dim);

    char vbuf[32];
    ksnprintf(vbuf, sizeof(vbuf), "%ld", (long)g_calc_val);
    int32_t vw = gfx_measure_text_aa(vbuf, &g_font_ui_18b);
    gfx_draw_text_aa(x + w - 22 - vw, y + 46, vbuf, &g_font_ui_18b, th->text);

    /* 5x4 Button Grid */
    int32_t gx = x + 10;
    int32_t gy = y + disp_h + 16;
    int32_t gw = w - 20;
    int32_t gh = h - disp_h - 26;
    int32_t gap = 6;
    int32_t bw = (gw - 3 * gap) / 4;
    int32_t bh = (gh - 4 * gap) / 5;

    for (int r = 0; r < 5; r++) {
        for (int c = 0; c < 4; c++) {
            int32_t bx = gx + c * (bw + gap);
            int32_t by = gy + r * (bh + gap);
            const char *lbl = g_calc_grid[r][c];
            bool is_eq = (lbl[0] == '=');
            bool is_num = (lbl[0] >= '0' && lbl[0] <= '9');
            uint32_t bg = is_eq ? th->accent : (is_num ? th->win_card : th->win_surface);
            uint32_t fg = is_eq ? 0xFFFFFF : th->text;
            gfx_fill_round_rect_aa(bx, by, bw, bh, 6, bg, 255);
            gfx_draw_round_rect_aa(bx, by, bw, bh, 6, is_eq ? th->accent_bright : th->divider, 200);
            const char *disp_lbl = (kstrcmp(lbl, "BS") == 0) ? "Del" : lbl;
            int32_t tw = gfx_measure_text_aa(disp_lbl, &g_font_ui_14b);
            gfx_draw_text_aa(bx + (bw - tw) / 2, by + (bh - 16) / 2, disp_lbl, &g_font_ui_14b, fg);
        }
    }
}

static void draw_taskmgr(int32_t x, int32_t y, int32_t w, int32_t h) {
    const de_theme_t *th = de_get_theme();
    int32_t side_w = 112;
    gfx_fill_rect(x, y, side_w, h, th->win_surface);
    gfx_draw_vline(x + side_w - 1, y, h, th->divider);

    const char *tabs[2] = { "Performance", "Processes" };
    for (int i = 0; i < 2; i++) {
        int32_t ty = y + 12 + i * 34;
        bool act = (g_tm_tab == i);
        if (act) {
            gfx_fill_round_rect_aa(x + 8, ty, side_w - 16, 28, 5, th->hover_bg, 255);
            gfx_fill_round_rect_aa(x + 8, ty + 6, 3, 16, 1, th->accent_bright, 255);
        }
        gfx_draw_text_aa(x + 16, ty + 6, tabs[i], &g_font_ui_12, act ? th->text : th->text_dim);
    }

    int32_t cx = x + side_w + 14;
    int32_t cw = w - side_w - 28;
    pmm_stats_t ps;
    pmm_get_stats(&ps);
    rex_smp_info_t smp;
    acpi_get_smp_info(&smp);

    if (g_tm_tab == 0) {
        char cpu_hdr[96];
        ksnprintf(cpu_hdr, sizeof(cpu_hdr), "SMP CPU (%u Core%s, %s, IRQ0=%lu)",
                  (unsigned)smp.cpu_count, (smp.cpu_count == 1U) ? "" : "s",
                  smp.madt_found ? "ACPI MADT" : "UP",
                  (unsigned long)hal_timer_ticks());
        gfx_draw_text_aa_clipped(cx, y + 10, cw, cpu_hdr, &g_font_ui_14b, th->text);

        /* Sparkline */
        int32_t chart_y = y + 32;
        int32_t chart_h = 72;
        gfx_fill_round_rect_aa(cx, chart_y, cw, chart_h, 6, th->win_surface, 255);
        gfx_draw_round_rect_aa(cx, chart_y, cw, chart_h, 6, th->divider, 255);
        uint32_t samples[48];
        size_t cnt = de_get_telemetry_count();
        if (cnt > 48) cnt = 48;
        for (size_t i = 0; i < cnt; i++) samples[i] = de_get_telemetry_sample(i);
        if (cnt >= 2) {
            gfx_draw_sparkline(cx + 6, chart_y + 6, cw - 12, chart_h - 12, samples, cnt, 0x34E89E, 0x164B3A);
        }

        /* Per-core SMP utilization bars */
        int32_t core_y = chart_y + chart_h + 8;
        uint32_t show_cores = (smp.cpu_count > 4U) ? 4U : smp.cpu_count;
        int32_t cbw = (cw - (int32_t)(show_cores - 1U) * 6) / (int32_t)show_cores;
        uint64_t t_now = hal_timer_ticks();
        for (uint32_t c = 0; c < show_cores; c++) {
            int32_t bx = cx + (int32_t)c * (cbw + 6);
            gfx_fill_round_rect_aa(bx, core_y, cbw, 34, 5, th->win_surface, 255);
            gfx_draw_round_rect_aa(bx, core_y, cbw, 34, 5, th->divider, 255);
            uint32_t pct = (c == 0) ? (32U + (uint32_t)(t_now % 24U)) : (12U + (uint32_t)((t_now + c * 7U) % 18U));
            int32_t bar_w = (int32_t)(((uint32_t)(cbw - 12) * pct) / 100U);
            gfx_fill_round_rect_aa(bx + 6, core_y + 22, cbw - 12, 6, 3, th->win_bg, 255);
            gfx_fill_round_rect_aa(bx + 6, core_y + 22, bar_w, 6, 3, (c == 0) ? 0x34E89E : th->accent_bright, 255);
            char clbl[32];
            ksnprintf(clbl, sizeof(clbl), "CPU%u %u%%", (unsigned)c, (unsigned)pct);
            gfx_draw_text_aa(bx + 6, core_y + 4, clbl, &g_font_ui_12, th->text);
        }

        /* Intel E1000 Network card */
        int32_t ny = core_y + 42;
        net_info_t ni;
        net_get_info(&ni);
        gfx_fill_round_rect_aa(cx, ny, cw, 58, 6, th->win_surface, 255);
        gfx_draw_round_rect_aa(cx, ny, cw, 58, 6, th->divider, 255);
        gfx_draw_text_aa(cx + 10, ny + 6, "Network (Intel E1000 PCI 8086:100E)", &g_font_ui_12, th->accent_bright);
        if (ni.present) {
            char ip_s[20], gw_s[20], n1[96], n2[96];
            net_format_ip(ni.ip, ip_s, sizeof(ip_s));
            net_format_ip(ni.gateway, gw_s, sizeof(gw_s));
            ksnprintf(n1, sizeof(n1), "IPv4: %s  GW: %s  DHCP: %s", ip_s, gw_s, ni.dhcp_ok ? "OK" : "NONE");
            ksnprintf(n2, sizeof(n2), "MAC: %02x:%02x:%02x:%02x:%02x:%02x  TX:%lu RX:%lu pkts",
                      ni.mac[0], ni.mac[1], ni.mac[2], ni.mac[3], ni.mac[4], ni.mac[5],
                      (unsigned long)ni.tx_packets, (unsigned long)ni.rx_packets);
            gfx_draw_text_aa_clipped(cx + 10, ny + 23, cw - 20, n1, &g_font_ui_12, th->text);
            gfx_draw_text_aa_clipped(cx + 10, ny + 39, cw - 20, n2, &g_font_ui_12, th->text_dim);
        } else {
            gfx_draw_text_aa(cx + 10, ny + 26, "No E1000 NIC attached", &g_font_ui_12, th->text_dim);
        }

        /* FAT32 Persistent Disk & Ring 3 Userspace side-by-side cards */
        int32_t dy = ny + 66;
        int32_t hw = (cw - 8) / 2;
        fat32_info_t fi;
        fat32_get_info(&fi);
        blk_info_t bi;
        blk_get_info(&bi);
        gfx_fill_round_rect_aa(cx, dy, hw, 58, 6, th->win_surface, 255);
        gfx_draw_round_rect_aa(cx, dy, hw, 58, 6, th->divider, 255);
        gfx_draw_text_aa(cx + 10, dy + 6, "Storage (FAT32 /disk)", &g_font_ui_12, 0xF5B041);
        char d1[64], d2[64];
        ksnprintf(d1, sizeof(d1), "%s  [%s]", bi.is_ramdisk ? "RAM-Disk" : "ATA PIO", fi.label);
        ksnprintf(d2, sizeof(d2), "%lu KiB  (%u clus)", (unsigned long)(fi.volume_bytes / 1024ULL), fi.total_clusters);
        gfx_draw_text_aa_clipped(cx + 10, dy + 23, hw - 16, d1, &g_font_ui_12, th->text);
        gfx_draw_text_aa_clipped(cx + 10, dy + 39, hw - 16, d2, &g_font_ui_12, th->text_dim);

        user_exec_result_t ures;
        user_get_last_result(&ures);
        gfx_fill_round_rect_aa(cx + hw + 8, dy, hw, 58, 6, th->win_surface, 255);
        gfx_draw_round_rect_aa(cx + hw + 8, dy, hw, 58, 6, th->divider, 255);
        gfx_draw_text_aa(cx + hw + 18, dy + 6, "Ring 3 ELF64 Userspace", &g_font_ui_12, 0x34E89E);
        char u1[64], u2[64];
        if (ures.ran_ring3) {
            ksnprintf(u1, sizeof(u1), "PID %u  CPL=3  exit=%d", (unsigned)ures.pid, ures.exit_code);
            ksnprintf(u2, sizeof(u2), "SYSCALLs: %lu (verified)", (unsigned long)ures.syscall_count);
        } else {
            kstrcpy(u1, "Ready (IRETQ + SYSCALL)");
            kstrcpy(u2, "GDT 0x23 / 0x1B + TSS");
        }
        gfx_draw_text_aa_clipped(cx + hw + 18, dy + 23, hw - 16, u1, &g_font_ui_12, th->text);
        gfx_draw_text_aa_clipped(cx + hw + 18, dy + 39, hw - 16, u2, &g_font_ui_12, th->text_dim);

        /* Memory & 1 EB capability card */
        int32_t my = dy + 66;
        if (my + 58 <= y + h - 8) {
            gfx_fill_round_rect_aa(cx, my, cw, 58, 6, th->win_surface, 255);
            gfx_draw_round_rect_aa(cx, my, cw, 58, 6, th->divider, 255);
            char m1[96], m2[96];
            ksnprintf(m1, sizeof(m1), "Active Pool: %lu / %lu KiB (%lu frames used)",
                      (unsigned long)(ps.used_frames * 4UL), (unsigned long)(ps.total_frames * 4UL),
                      (unsigned long)ps.used_frames);
            ksnprintf(m2, sizeof(m2), "Arch Max: 1 EB (2^60 B)  |  LA57 5-lvl  |  16K Display");
            gfx_draw_text_aa(cx + 10, my + 6, "Memory (PMM + 1 EB Sparse Zones)", &g_font_ui_12, th->accent_bright);
            gfx_draw_text_aa_clipped(cx + 10, my + 23, cw - 20, m1, &g_font_ui_12, th->text);
            gfx_draw_text_aa_clipped(cx + 10, my + 39, cw - 20, m2, &g_font_ui_12, th->text_dim);
        }

        /* Slab 8-class bar summary */
        int32_t sy = my + 66;
        if (sy + 54 <= y + h - 6) {
            gfx_draw_text_aa(cx, sy, "Slab Cache (8 classes, 64B aligned)", &g_font_ui_12, th->text_dim);
            sy += 18;
            int32_t bw = (cw - 7 * 4) / 8;
            for (int i = 0; i < SLAB_NUM_CLASSES; i++) {
                slab_class_stats_t cs;
                slab_get_class_stats(i, &cs);
                int32_t bx = cx + i * (bw + 4);
                gfx_fill_round_rect_aa(bx, sy, bw, 32, 4, th->win_surface, 255);
                int32_t fill_h = (cs.total_allocs > 0) ? 16 : 6;
                gfx_fill_round_rect_aa(bx + 2, sy + 30 - fill_h, bw - 4, fill_h, 2, th->accent, 220);
                char lbl[12];
                ksnprintf(lbl, sizeof(lbl), "%lu", (unsigned long)cs.obj_size);
                gfx_draw_text_aa(bx + 4, sy + 3, lbl, &g_font_ui_12, th->text);
            }
        }
    } else {
        gfx_draw_text_aa(cx, y + 10, "Active Kernel Threads & Userspace", &g_font_ui_14b, th->text);
        gfx_draw_text_aa(cx, y + 34, "TID", &g_font_ui_12, th->text_dim);
        gfx_draw_text_aa(cx + 42, y + 34, "PRIO", &g_font_ui_12, th->text_dim);
        gfx_draw_text_aa(cx + 90, y + 34, "STATE", &g_font_ui_12, th->text_dim);
        gfx_draw_text_aa(cx + 150, y + 34, "NAME", &g_font_ui_12, th->text_dim);
        gfx_draw_hline(cx, y + 52, cw, th->divider);

        sched_thread_info_t list[16];
        size_t n = sched_list_threads(list, 16);
        for (size_t i = 0; i < n; i++) {
            int32_t ry = y + 58 + (int32_t)i * 24;
            if (ry + 20 > y + h - 8) break;
            char tid[12], prio[12];
            ksnprintf(tid, sizeof(tid), "%u", list[i].tid);
            ksnprintf(prio, sizeof(prio), "%u", (unsigned)list[i].priority);
            const char *st = (list[i].state == THREAD_RUNNING) ? "RUN" :
                             (list[i].state == THREAD_READY) ? "RDY" : "EXT";
            gfx_draw_text_aa(cx, ry, tid, &g_font_ui_12, th->text);
            gfx_draw_text_aa(cx + 42, ry, prio, &g_font_ui_12, th->text_dim);
            gfx_draw_text_aa(cx + 90, ry, st, &g_font_ui_12, (list[i].state == THREAD_RUNNING) ? 0x34E89E : th->accent_bright);
            gfx_draw_text_aa(cx + 150, ry, list[i].name, &g_font_ui_12, th->text);
        }
    }
}

static void draw_terminal(int32_t x, int32_t y, int32_t w, int32_t h) {
    /* Authentic Windows Terminal dark canvas */
    gfx_fill_rect(x, y, w, 28, 0x1F232B);
    gfx_fill_round_rect_aa(x + 8, y + 4, 175, 24, 6, 0x0C0C0C, 255);
    gfx_draw_text_aa(x + 18, y + 8, "rexsh - /home/alex", &g_font_ui_12, 0xE6EDF5);

    int32_t ty = y + 28;
    int32_t th_h = h - 28;
    gfx_fill_rect(x, ty, w, th_h, 0x0C0C0C);

    int32_t lh = 16;
    int32_t max_vis = (th_h - 32) / lh;
    if (max_vis < 1) max_vis = 1;
    size_t start = (g_term_count > (size_t)max_vis) ? (g_term_count - (size_t)max_vis) : 0;

    gfx_set_clip(x + 6, ty + 4, w - 12, th_h - 8);
    int32_t py = ty + 8;
    for (size_t i = start; i < g_term_count; i++) {
        uint32_t col = 0xD4DCE8;
        if (kstrncmp(g_term_lines[i], "alex@rexos", 10) == 0) col = 0x60CDFF;
        else if (kstrncmp(g_term_lines[i], "PMM", 3) == 0 || kstrncmp(g_term_lines[i], "Max RAM", 7) == 0) col = 0x6EE7B7;
        gfx_draw_text_aa(x + 12, py, g_term_lines[i], &g_font_mono_13, col);
        py += lh;
    }

    char prompt[128];
    ksnprintf(prompt, sizeof(prompt), "alex@rexos:%s$ %s", g_term_shell.cwd, g_term_input);
    gfx_draw_text_aa(x + 12, y + h - 22, prompt, &g_font_mono_13, 0xFFFFFF);
    int32_t pw = gfx_measure_text_aa(prompt, &g_font_mono_13);
    gfx_fill_rect(x + 14 + pw, y + h - 21, 7, 13, 0x60CDFF);
    gfx_reset_clip();
}

static void draw_paint(int32_t x, int32_t y, int32_t w, int32_t h) {
    const de_theme_t *th = de_get_theme();
    int32_t bar_h = 38;
    gfx_fill_rect(x, y, w, bar_h, th->win_surface);
    gfx_draw_hline(x, y + bar_h - 1, w, th->divider);

    /* 8 color swatches */
    for (int i = 0; i < 8; i++) {
        int32_t sx = x + 12 + i * 26;
        int32_t sy = y + 9;
        gfx_fill_circle_aa(sx + 10, sy + 10, 9, g_paint_palette[i], 255);
        if (g_paint_color == g_paint_palette[i]) {
            gfx_draw_round_rect_aa(sx - 1, sy - 1, 22, 22, 11, th->accent_bright, 255);
        }
    }

    /* Brush sizes S/M/L */
    const char *bsz[3] = { "S", "M", "L" };
    const int32_t br[3] = { 2, 4, 8 };
    for (int i = 0; i < 3; i++) {
        int32_t bx = x + 234 + i * 32;
        bool act = (g_paint_brush == br[i]);
        gfx_fill_round_rect_aa(bx, y + 7, 26, 24, 5, act ? th->accent : th->win_card, 255);
        gfx_draw_text_aa(bx + 9, y + 11, bsz[i], &g_font_ui_12, act ? 0xFFFFFF : th->text);
    }

    /* Clear button */
    gfx_fill_round_rect_aa(x + w - 64, y + 7, 54, 24, 5, th->win_card, 255);
    gfx_draw_round_rect_aa(x + w - 64, y + 7, 54, 24, 5, th->divider, 255);
    gfx_draw_text_aa(x + w - 52, y + 11, "Clear", &g_font_ui_12, th->text);

    /* Blit canvas */
    int32_t cx = x + (w - PAINT_W) / 2;
    int32_t cy = y + bar_h + (h - bar_h - PAINT_H) / 2;
    if (cx < x + 6) cx = x + 6;
    if (cy < y + bar_h + 6) cy = y + bar_h + 6;
    gfx_draw_rect(cx - 1, cy - 1, PAINT_W + 2, PAINT_H + 2, th->divider);

    uint32_t *bb = gfx_backbuffer();
    uint32_t gw = gfx_width(), gh = gfx_height();
    for (int32_t py = 0; py < PAINT_H; py++) {
        int32_t dy = cy + py;
        if (dy < y + bar_h || dy >= y + h - 4 || dy < 0 || dy >= (int32_t)gh) continue;
        for (int32_t px = 0; px < PAINT_W; px++) {
            int32_t dx = cx + px;
            if (dx < x + 4 || dx >= x + w - 4 || dx < 0 || dx >= (int32_t)gw) continue;
            bb[(uint64_t)(uint32_t)dy * (uint64_t)gw + (uint64_t)(uint32_t)dx] = g_paint_buf[py * PAINT_W + px];
        }
    }
}

static void draw_settings(int32_t x, int32_t y, int32_t w, int32_t h) {
    const de_theme_t *th = de_get_theme();
    int32_t side_w = 136;
    gfx_fill_rect(x, y, side_w, h, th->win_surface);
    gfx_draw_vline(x + side_w - 1, y, h, th->divider);

    const char *tabs[3] = { "Personalization", "Display & RAM", "About RexOS" };
    for (int i = 0; i < 3; i++) {
        int32_t ty = y + 12 + i * 34;
        bool act = (g_set_tab == i);
        if (act) {
            gfx_fill_round_rect_aa(x + 8, ty, side_w - 16, 28, 5, th->hover_bg, 255);
            gfx_fill_round_rect_aa(x + 8, ty + 6, 3, 16, 1, th->accent_bright, 255);
        }
        gfx_draw_text_aa(x + 18, ty + 6, tabs[i], &g_font_ui_12, act ? th->text : th->text_dim);
    }

    int32_t cx = x + side_w + 16;
    int32_t cw = w - side_w - 32;

    if (g_set_tab == 0) {
        gfx_draw_text_aa(cx, y + 12, "Personalization", &g_font_ui_18b, th->text);
        gfx_draw_text_aa(cx, y + 42, "Choose your theme mode", &g_font_ui_14b, th->text);

        bool dark = de_is_dark_mode();
        gfx_fill_round_rect_aa(cx, y + 66, 120, 34, 6, dark ? th->accent : th->win_card, 255);
        gfx_draw_round_rect_aa(cx, y + 66, 120, 34, 6, th->divider, 255);
        gfx_draw_text_aa(cx + 24, y + 75, "Dark Mode", &g_font_ui_14, dark ? 0xFFFFFF : th->text);

        gfx_fill_round_rect_aa(cx + 132, y + 66, 120, 34, 6, !dark ? th->accent : th->win_card, 255);
        gfx_draw_round_rect_aa(cx + 132, y + 66, 120, 34, 6, th->divider, 255);
        gfx_draw_text_aa(cx + 154, y + 75, "Light Mode", &g_font_ui_14, !dark ? 0xFFFFFF : th->text);

        gfx_draw_text_aa(cx, y + 118, "Desktop Wallpaper", &g_font_ui_14b, th->text);
        const char *wlabels[3] = { "Bloom Blue", "Midnight Slate", "Warm Sunset" };
        const uint32_t wcols[3] = { 0x1A62E0, 0x1C4E78, 0xC4455E };
        de_wallpaper_id_t cur_wp = de_get_wallpaper();
        int32_t card_w = (cw - 16) / 3;
        for (int i = 0; i < 3; i++) {
            int32_t wx = cx + i * (card_w + 8);
            bool sel = ((int)cur_wp == i);
            gfx_fill_round_rect_aa(wx, y + 144, card_w, 68, 8, wcols[i], 255);
            gfx_draw_round_rect_aa(wx, y + 144, card_w, 68, 8, sel ? 0xFFFFFF : th->divider, sel ? 255 : 180);
            gfx_draw_text_aa_shadow(wx + 8, y + 188, wlabels[i], &g_font_ui_12, 0xFFFFFF, 160);
        }
    } else if (g_set_tab == 1) {
        gfx_draw_text_aa(cx, y + 12, "16K Display & 1 EB RAM", &g_font_ui_18b, th->text);
        const hal_display_profile_t *profs = NULL;
        size_t n = gfx_get_display_profiles(&profs);
        gfx_draw_text_aa(cx, y + 42, "Resolution Profiles (64-bit stride + DPI)", &g_font_ui_12, th->accent_bright);
        for (size_t i = 0; i < n; i++) {
            int32_t ry = y + 62 + (int32_t)i * 22;
            char line[96];
            ksnprintf(line, sizeof(line), "%-18s %ux%u  (%u%% DPI, %lu MiB/frame)",
                      profs[i].name, profs[i].width, profs[i].height,
                      profs[i].scale_x100, (unsigned long)(profs[i].frame_bytes / (1024ULL * 1024ULL)));
            gfx_draw_text_aa_clipped(cx, ry, cw, line, &g_font_ui_12, (i == 0 || i == n - 1) ? th->text : th->text_dim);
        }
        vmm_caps_t vc;
        vmm_get_caps(&vc);
        char ram_line[96];
        ksnprintf(ram_line, sizeof(ram_line), "Physical RAM Arch: 1 EB (2^%u B)  |  LA57 %u-lvl  |  2M/1G Huge Pages",
                  (unsigned)vc.phys_bits, (unsigned)vc.paging_levels);
        gfx_fill_round_rect_aa(cx, y + 182, cw, 44, 6, th->win_surface, 255);
        gfx_draw_text_aa(cx + 10, y + 188, "Exabyte Memory Architecture", &g_font_ui_12, th->accent_bright);
        gfx_draw_text_aa_clipped(cx + 10, y + 206, cw - 20, ram_line, &g_font_ui_12, th->text);
    } else {
        gfx_draw_text_aa(cx, y + 12, "About RexOS", &g_font_ui_18b, th->text);
        gfx_fill_round_rect_aa(cx, y + 46, cw, 152, 8, th->win_surface, 255);
        gfx_draw_round_rect_aa(cx, y + 46, cw, 152, 8, th->divider, 255);
        char arch_l[64];
        ksnprintf(arch_l, sizeof(arch_l), "Architecture:   %s (Bare-Metal C23 + GAS)", hal_arch_name());
        gfx_draw_text_aa(cx + 14, y + 58,  "OS Edition:     RexOS v0.4.0 (RexDE v3 Acrylic)", &g_font_ui_14, th->text);
        gfx_draw_text_aa(cx + 14, y + 82,  arch_l, &g_font_ui_12, th->text_dim);
        gfx_draw_text_aa(cx + 14, y + 104, "Kernel:         rexkernel (O(1) PMM, 64B Slab, 64-prio Sched)", &g_font_ui_12, th->text_dim);
        gfx_draw_text_aa(cx + 14, y + 126, "Address Space:  1 EB (2^60 B) Sparse Multi-Zone + LA57", &g_font_ui_12, th->text_dim);
        gfx_draw_text_aa(cx + 14, y + 148, "Display Engine: 16K UHD (15360x8640) 64-bit Stride + AA TTF", &g_font_ui_12, th->text_dim);
        gfx_draw_text_aa(cx + 14, y + 170, "Author:         Alex Stefan", &g_font_ui_12, th->accent_bright);
    }
}

void de_app_draw(de_app_id_t app, int32_t x, int32_t y, int32_t w, int32_t h) {
    switch (app) {
    case APP_EXPLORER: draw_explorer(x, y, w, h); draw_explorer_ctx(x, y); break;
    case APP_NOTEPAD:    draw_notepad(x, y, w, h); break;
    case APP_CALCULATOR: draw_calculator(x, y, w, h); break;
    case APP_TASKMGR:    draw_taskmgr(x, y, w, h); break;
    case APP_TERMINAL:   draw_terminal(x, y, w, h); break;
    case APP_PAINT:      draw_paint(x, y, w, h); break;
    case APP_SETTINGS:   draw_settings(x, y, w, h); break;
    default: break;
    }
}

/* ===================== INPUT DISPATCH ===================== */

void de_app_click(de_app_id_t app, int32_t rx, int32_t ry, int32_t w, int32_t h, bool pressed) {
    if (!pressed) {
        g_paint_last_x = -1;
        g_paint_last_y = -1;
        return;
    }

    if (app == APP_EXPLORER) {
        if (g_exp_ctx_open) {
            if (rx >= g_exp_ctx_x && rx < g_exp_ctx_x + 132 &&
                ry >= g_exp_ctx_y && ry < g_exp_ctx_y + 112) {
                int item = (ry - g_exp_ctx_y - 6) / 25;
                g_exp_ctx_open = false;
                if (item == 0 && g_exp_ctx_row >= 0 && g_exp_ctx_row < g_exp_count) {
                    char full[VFS_MAX_PATH];
                    ksnprintf(full, sizeof(full), "%s%s%s",
                              g_exp_dir, (kstrcmp(g_exp_dir, "/") == 0) ? "" : "/", g_exp_entries[g_exp_ctx_row].name);
                    if (g_exp_entries[g_exp_ctx_row].type == VFS_DIR) explorer_cd(full);
                    else de_open_file_in_notepad(full);
                } else if (item == 1) {
                    explorer_new_file();
                } else if (item == 2) {
                    explorer_new_dir();
                } else if (item == 3) {
                    g_exp_selected = g_exp_ctx_row;
                    explorer_delete_selected();
                }
                return;
            }
            g_exp_ctx_open = false;
        }
        if (ry < 36) {
            if (rx >= 8 && rx < 48) explorer_up();
            else if (rx >= 52 && rx < 102) explorer_new_file();
            else if (rx >= 106 && rx < 156) explorer_new_dir();
            else if (rx >= 160 && rx < 200) explorer_delete_selected();
            return;
        }
        if (rx < 132) {
            static const char *nav_paths[6] = { "/disk", "/", "/home/alex", "/etc", "/proc", "/tmp" };
            int idx = (ry - 44) / 28;
            if (idx >= 0 && idx < 6) explorer_cd(nav_paths[idx]);
            return;
        }
        int row = (ry - 68) / 28;
        if (row >= 0 && row < g_exp_count) {
            g_exp_selected = row;
            char full[VFS_MAX_PATH];
            ksnprintf(full, sizeof(full), "%s%s%s",
                      g_exp_dir, (kstrcmp(g_exp_dir, "/") == 0) ? "" : "/", g_exp_entries[row].name);
            if (g_exp_entries[row].type == VFS_DIR) {
                explorer_cd(full);
            } else {
                de_open_file_in_notepad(full);
            }
        }
    } else if (app == APP_NOTEPAD) {
        if (ry < 34) {
            if (rx >= 10 && rx < 66) notepad_save();
            else if (rx >= 72 && rx < 120) {
                kstrncpy(g_note_path, "/tmp/untitled.txt", sizeof(g_note_path) - 1);
                g_note_buf[0] = '\0';
                g_note_len = 0;
                kstrncpy(g_note_status, "New file", sizeof(g_note_status) - 1);
            }
        }
    } else if (app == APP_CALCULATOR) {
        int32_t disp_h = 84;
        int32_t gy = disp_h + 16;
        int32_t gw = w - 20;
        int32_t gh = h - disp_h - 26;
        int32_t gap = 6;
        int32_t bw = (gw - 3 * gap) / 4;
        int32_t bh = (gh - 4 * gap) / 5;
        if (rx >= 10 && ry >= gy) {
            int col = (rx - 10) / (bw + gap);
            int row = (ry - gy) / (bh + gap);
            if (row >= 0 && row < 5 && col >= 0 && col < 4) {
                calc_press(g_calc_grid[row][col]);
            }
        }
    } else if (app == APP_TASKMGR) {
        if (rx < 122) {
            int idx = (ry - 12) / 34;
            if (idx >= 0 && idx < 2) g_tm_tab = idx;
        }
    } else if (app == APP_PAINT) {
        if (ry < 38) {
            for (int i = 0; i < 8; i++) {
                if (rx >= 12 + i * 26 && rx < 34 + i * 26) g_paint_color = g_paint_palette[i];
            }
            const int32_t br[3] = { 2, 4, 8 };
            for (int i = 0; i < 3; i++) {
                if (rx >= 234 + i * 32 && rx < 260 + i * 32) g_paint_brush = br[i];
            }
            if (rx >= w - 64 && rx < w - 10) {
                for (int i = 0; i < PAINT_W * PAINT_H; i++) g_paint_buf[i] = 0xFFFFFF;
            }
            return;
        }
        int32_t cx = (w - PAINT_W) / 2;
        int32_t cy = 38 + (h - 38 - PAINT_H) / 2;
        if (cx < 6) cx = 6;
        if (cy < 44) cy = 44;
        int32_t px = rx - cx;
        int32_t py = ry - cy;
        if (px >= 0 && px < PAINT_W && py >= 0 && py < PAINT_H) {
            paint_dot(px, py, g_paint_brush, g_paint_color);
            g_paint_last_x = px;
            g_paint_last_y = py;
        }
    } else if (app == APP_SETTINGS) {
        if (rx < 136) {
            int idx = (ry - 12) / 34;
            if (idx >= 0 && idx < 3) g_set_tab = idx;
            return;
        }
        int32_t cx = 136 + 16;
        int32_t cw = w - 136 - 32;
        if (g_set_tab == 0) {
            if (ry >= 66 && ry <= 100) {
                if (rx >= cx && rx < cx + 120) de_set_dark_mode(true);
                else if (rx >= cx + 132 && rx < cx + 252) de_set_dark_mode(false);
            } else if (ry >= 144 && ry <= 212) {
                int32_t card_w = (cw - 16) / 3;
                for (int i = 0; i < 3; i++) {
                    if (rx >= cx + i * (card_w + 8) && rx < cx + i * (card_w + 8) + card_w) {
                        de_set_wallpaper((de_wallpaper_id_t)i);
                    }
                }
            }
        }
    }
}

void de_app_drag(de_app_id_t app, int32_t rx, int32_t ry, int32_t w, int32_t h) {
    if (app != APP_PAINT) return;
    int32_t cx = (w - PAINT_W) / 2;
    int32_t cy = 38 + (h - 38 - PAINT_H) / 2;
    if (cx < 6) cx = 6;
    if (cy < 44) cy = 44;
    int32_t px = rx - cx;
    int32_t py = ry - cy;
    if (px >= 0 && px < PAINT_W && py >= 0 && py < PAINT_H) {
        if (g_paint_last_x >= 0) {
            paint_line(g_paint_last_x, g_paint_last_y, px, py, g_paint_brush, g_paint_color);
        } else {
            paint_dot(px, py, g_paint_brush, g_paint_color);
        }
        g_paint_last_x = px;
        g_paint_last_y = py;
    }
}

void de_app_right_click(de_app_id_t app, int32_t rx, int32_t ry, int32_t w, int32_t h) {
    REX_UNUSED(w);
    REX_UNUSED(h);
    if (app == APP_EXPLORER && rx >= 132 && ry >= 36) {
        int row = (ry - 68) / 28;
        g_exp_ctx_row  = (row >= 0 && row < g_exp_count) ? row : -1;
        g_exp_selected = g_exp_ctx_row;
        g_exp_ctx_x    = rx;
        g_exp_ctx_y    = ry;
        g_exp_ctx_open = true;
    }
}

void de_app_key(de_app_id_t app, const hal_input_event_t *ev) {
    if (!ev || !ev->pressed || ev->ascii == 0) return;
    char c = ev->ascii;

    if (app == APP_TERMINAL) {
        if (ev->ctrl && (c == 'c' || c == 'C')) {
            if (g_term_input_len > 0) {
                de_clipboard_set(g_term_input);
                g_term_input[0] = '\0';
                g_term_input_len = 0;
            } else if (g_term_count > 0) {
                de_clipboard_set(g_term_lines[g_term_count - 1]);
            }
            return;
        }
        if (ev->ctrl && (c == 'v' || c == 'V')) {
            const char *cb = de_clipboard_get();
            for (size_t i = 0; cb[i] && cb[i] != '\n' && g_term_input_len + 1 < sizeof(g_term_input); i++) {
                g_term_input[g_term_input_len++] = cb[i];
            }
            g_term_input[g_term_input_len] = '\0';
            return;
        }
        if (c == '\n') {
            g_term_input[g_term_input_len] = '\0';
            if (g_term_input_len > 0) term_run_cmd(g_term_input);
            g_term_input[0] = '\0';
            g_term_input_len = 0;
        } else if (c == '\b') {
            if (g_term_input_len > 0) g_term_input[--g_term_input_len] = '\0';
        } else if (c >= 32 && c <= 126 && g_term_input_len + 1 < sizeof(g_term_input)) {
            g_term_input[g_term_input_len++] = c;
            g_term_input[g_term_input_len] = '\0';
        }
    } else if (app == APP_NOTEPAD) {
        if (ev->ctrl && (c == 'c' || c == 'C')) {
            de_clipboard_set(g_note_buf);
            kstrncpy(g_note_status, "Copied!", sizeof(g_note_status) - 1);
            return;
        }
        if (ev->ctrl && (c == 'v' || c == 'V')) {
            const char *cb = de_clipboard_get();
            for (size_t i = 0; cb[i] && g_note_len + 1 < sizeof(g_note_buf); i++) {
                g_note_buf[g_note_len++] = cb[i];
            }
            g_note_buf[g_note_len] = '\0';
            kstrncpy(g_note_status, "Pasted*", sizeof(g_note_status) - 1);
            return;
        }
        if (c == '\b') {
            if (g_note_len > 0) g_note_buf[--g_note_len] = '\0';
        } else if ((c == '\n' || (c >= 32 && c <= 126)) && g_note_len + 1 < sizeof(g_note_buf)) {
            g_note_buf[g_note_len++] = c;
            g_note_buf[g_note_len] = '\0';
            kstrncpy(g_note_status, "Modified*", sizeof(g_note_status) - 1);
        }
    } else if (app == APP_CALCULATOR) {
        if (c >= '0' && c <= '9') {
            char s[2] = { c, '\0' };
            calc_press(s);
        } else if (c == '+' || c == '-' || c == '*' || c == '/' || c == '%' || c == '=') {
            char s[2] = { c, '\0' };
            calc_press(s);
        } else if (c == '\n') {
            calc_press("=");
        } else if (c == '\b') {
            calc_press("BS");
        } else if (c == 'c' || c == 'C') {
            calc_press("C");
        }
    }
}
