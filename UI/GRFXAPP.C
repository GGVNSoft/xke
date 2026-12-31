/* GRFX window contents: files, terminal, icon gallery, display settings,
 * about, text and picture viewers. */
#include "GRFX_INT.H"
#include "QOI.H"
#include "FAT32.H"
#include "CONSOLE.H"
#include "XHCI_HID.H"
#include "PIT.H"
#include "VIDEO.H"
#include "ELF.H"
#include "STRING.H"
#include "STDIO.H"

extern void shell_exec(char *cmd);

#define PAPER   0xFFFFFF
#define INK     0x101010

static int line_h(void) { return g_fh + 4; }

/* ---------- scroll buttons shared by the list-like windows ----------- */
#define SB 18
static void scrollbar(rect_t b) {
    g_fill(b.x + b.w - SB, b.y, SB, b.h, 0xD8D8D8);
    g_button(b.x + b.w - SB, b.y, SB, SB, "^", 0);
    g_button(b.x + b.w - SB, b.y + b.h - SB, SB, SB, "v", 0);
}

/* 1 if the click was on the scroll strip; the middle pages up and down */
static int scroll_click(win_t *w, rect_t b, int mx, int my, int page) {
    if (mx < b.x + b.w - SB) return 0;
    if (my < b.y + SB) w->scroll -= 1;
    else if (my >= b.y + b.h - SB) w->scroll += 1;
    else w->scroll += my < b.y + b.h / 2 ? -page : page;
    if (w->scroll < 0) w->scroll = 0;
    return 1;
}

static int scroll_key(win_t *w, int key, int page) {
    if (key == KEY_UP) w->scroll--;
    else if (key == KEY_DOWN) w->scroll++;
    else if (key == KEY_PGUP) w->scroll -= page;
    else if (key == KEY_PGDN) w->scroll += page;
    else return 0;
    if (w->scroll < 0) w->scroll = 0;
    return 1;
}

/* ---------- files ------------------------------------------------------ */
typedef struct { char name[64]; u32 size; int dir; } entry_t;
#define MAX_ENTRIES 256
/* one listing is cached; windows on other folders reload it when drawn */
static entry_t entries[MAX_ENTRIES];
static int nentries;
static char listed[256];

static void list_cb(const FAT32_DIRENT *e, void *ctx) {
    (void)ctx;
    if (nentries >= MAX_ENTRIES || !strcmp(e->name, ".") || !strcmp(e->name, "..")) return;
    entry_t *n = &entries[nentries];
    strncpy(n->name, e->name, sizeof(n->name) - 1);
    n->name[sizeof(n->name) - 1] = 0;
    n->size = e->size;
    n->dir = e->is_dir;
    /* folders first */
    int i = nentries++;
    entry_t t = *n;
    while (i > 0 && t.dir && !entries[i - 1].dir) { entries[i] = entries[i - 1]; i--; }
    entries[i] = t;
}

static void list_dir(const char *path) {
    if (gx_noio || !strcmp(listed, path)) return;
    nentries = 0;
    if (fat32_mounted()) fat32_list(path, list_cb, 0);
    strncpy(listed, path, sizeof(listed) - 1);
}

#define ROW_H 28

static rect_t files_list(rect_t b) {
    return (rect_t){ b.x, b.y + 30, b.w, b.h - 30 };
}

static int marked(const win_t *w, int i) { return (w->mark[i >> 3] >> (i & 7)) & 1; }

static void mark_range(win_t *w, int a, int b) {
    memset(w->mark, 0, sizeof(w->mark));
    if (a > b) { int t = a; a = b; b = t; }
    for (int i = a < 0 ? 0 : a; i <= b && i < nentries; i++) w->mark[i >> 3] |= (u8)(1 << (i & 7));
}

void gx_files_changed(void) { listed[0] = 0; }

static void files_draw(win_t *w, rect_t b) {
    list_dir(w->path);
    g_fill(b.x, b.y, b.w, 30, 0xE4E4E4);
    g_button(b.x + 3, b.y + 3, 50, 24, "Up", 0);
    g_text(b.x + 62, b.y + (30 - g_fh) / 2, w->path, INK, b.w - 66);
    rect_t l = files_list(b);
    g_fill(l.x, l.y, l.w, l.h, PAPER);
    int rows = l.h / ROW_H;
    if (w->scroll > nentries - rows) w->scroll = nentries - rows;
    if (w->scroll < 0) w->scroll = 0;
    for (int i = 0; i <= rows && w->scroll + i < nentries; i++) {
        const entry_t *e = &entries[w->scroll + i];
        int y = l.y + i * ROW_H;
        int sel = marked(w, w->scroll + i);
        if (sel) g_fill(l.x, y, l.w - SB, ROW_H, gcfg.style ? 0x3A80D0 : 0x000080);
        g_icon(l.x + 4, y + 2, 24, gx_file_icon(e->name, e->dir));
        g_text(l.x + 36, y + (ROW_H - g_fh) / 2, e->name, sel ? PAPER : INK, l.w - 140);
        if (!e->dir) {
            char s[24];
            if (e->size < 10240) snprintf(s, sizeof(s), "%u B", e->size);
            else snprintf(s, sizeof(s), "%u KB", e->size / 1024);
            g_text(l.x + l.w - SB - g_text_w(s) - 8, y + (ROW_H - g_fh) / 2, s,
                   sel ? PAPER : 0x606060, 100);
        }
    }
    if (!nentries) g_text(l.x + 8, l.y + 8, "(empty)", 0x808080, l.w - 16);
    scrollbar(l);
}

static void go_up(win_t *w) {
    int n = (int)strlen(w->path);
    while (n > 1 && w->path[n - 1] != '/') n--;
    if (n > 1) n--;
    w->path[n > 0 ? n : 1] = 0;
    w->scroll = 0;
    w->sel = -1;
    memset(w->mark, 0, sizeof(w->mark));
}

static void open_entry(win_t *w, const entry_t *e) {
    char full[256];
    gx_join(full, sizeof(full), w->path, e->name);
    if (e->dir) {
        strncpy(w->path, full, sizeof(w->path) - 1);
        w->scroll = 0;
        w->sel = -1;
        memset(w->mark, 0, sizeof(w->mark));
    } else gx_open_path(full, 0);
}

static void ctx_from_window(win_t *w) {
    ctx_begin(w->path);
    for (int i = 0; i < nentries; i++)
        if (marked(w, i)) {
            char full[256];
            gx_join(full, sizeof(full), w->path, entries[i].name);
            ctx_add(full, entries[i].dir);
        }
}

/* ---------- terminal ----------------------------------------------------
 * The window is a real console: output, colours, cursor movement and input
 * are the kernel console's own, only its screen is this buffer. So every
 * command and program runs here, full screen editors included. */
#define TERM_W 736
#define TERM_H 456
static u32 *const surf = (u32 *)0x0DC00000ULL;     /* see GRFX.C */
static int term_w, term_h, term_started, busy;
static u32 t_cx, t_cy, t_fg = 0xD8D8D8, t_bg = 0x0C0C0C;
static u32 c_cx, c_cy, c_fg, c_bg;
static char tinput[160];
static char q_elf[256], q_arg[256];
static int queued;                                  /* 1 command, 2 program */

int term_busy(void) { return busy; }

static void on_output(void) { grfx_yield(0); }

static void surface_on(void)  { video_redirect(surf, (u32)term_w, (u32)term_h, on_output); }

/* switch the console between the real screen and the window */
static void term_enter(void) {
    c_cx = console_get_x(); c_cy = console_get_y();
    c_fg = console_get_fg(); c_bg = console_get_bg();
    surface_on();
    console_set_cursor(t_cx, t_cy);
    console_set_fg(t_fg);
    console_set_bg(t_bg);
}

static void term_leave(void) {
    t_cx = console_get_x(); t_cy = console_get_y();
    t_fg = console_get_fg(); t_bg = console_get_bg();
    video_redirect_off();
    console_set_cursor(c_cx, c_cy);
    console_set_fg(c_fg);
    console_set_bg(c_bg);
}

static void prompt(void) {
    u32 fg = console_get_fg();
    if (console_get_x()) console_putc('\n');
    console_set_fg(0x60E060);
    console_puts("> ");
    console_set_fg(fg);
}

static void term_start(void) {
    if (term_started) return;
    term_w = TERM_W / g_fw * g_fw;
    term_h = TERM_H / g_fh * g_fh;
    term_started = 1;
    term_enter();
    console_clear();
    console_puts("Xeno terminal. Programs run here; Ctrl+C is the close button.\n");
    prompt();
    term_leave();
}

void term_reset(void) {
    term_started = busy = queued = 0;
    tinput[0] = 0;
    t_fg = 0xD8D8D8;
    t_bg = 0x0C0C0C;
}

/* a program waits for a key: the desktop gets its full turn */
static void on_input_wait(void) {
    video_redirect_off();
    grfx_yield(1);
    surface_on();
}

void term_queue(const char *elf, const char *arg) {
    term_start();
    strncpy(q_elf, elf, sizeof(q_elf) - 1);
    strncpy(q_arg, arg ? arg : "", sizeof(q_arg) - 1);
    queued = 2;
}

void term_pending(void) {
    if (!queued || busy) return;
    int kind = queued;
    queued = 0;
    busy = 1;
    term_enter();
    console_set_input_hook(on_input_wait);
    if (kind == 2) {
        static char prog[256], arg[256];
        static char *argv[3];
        strncpy(prog, q_elf, sizeof(prog) - 1);
        strncpy(arg, q_arg, sizeof(arg) - 1);
        argv[0] = prog;
        argv[1] = arg[0] ? arg : 0;
        argv[2] = 0;
        console_printf("%s %s\n", prog, arg);
        int rc = elf_load_and_run_args(prog, arg[0] ? 2 : 1, argv);
        console_set_bg(0x0C0C0C);                   /* programs may leave theirs */
        console_set_fg(0xD8D8D8);
        if (rc < 0) console_printf("cannot run it (%d)\n", rc);
        else console_printf("\n[finished, %d]\n", rc);
    } else {
        static char cmd[256];
        strncpy(cmd, q_elf, sizeof(cmd) - 1);
        shell_exec(cmd);
    }
    console_set_input_hook(0);
    prompt();
    term_leave();
    busy = 0;
    gx_files_changed();                             /* it may have changed files */
    desk_reload();
}

static void term_key(int key) {
    if (busy || queued) return;
    int n = (int)strlen(tinput);
    term_enter();
    if (key == '\n' || key == '\r') {
        console_putc('\n');
        if (!strcmp(tinput, "wm"))
            console_puts("wm is a separate desktop: leave GRFX to start it.\n");
        else if (n) {
            strncpy(q_elf, tinput, sizeof(q_elf) - 1);
            queued = 1;
        }
        tinput[0] = 0;
        if (!queued) prompt();
    } else if (key == '\b' || key == 127) {
        if (n) { tinput[n - 1] = 0; console_putc('\b'); }
    } else if (key >= 32 && key < 127 && n < (int)sizeof(tinput) - 1) {
        tinput[n] = (char)key;
        tinput[n + 1] = 0;
        console_putc((char)key);
    }
    term_leave();
}

static void term_draw(rect_t b, int active) {
    term_start();
    g_fill(b.x, b.y, b.w, b.h, 0x0C0C0C);
    rect_t old;
    if (g_clip_push(b.x + 4, b.y + 4, b.w - 8, b.h - 8, &old)) {
        g_image_opaque(b.x + 4, b.y + 4, term_w, term_h, surf);
        /* while redirected the live cursor is in the console, else saved */
        int x = (int)(video_is_redirected() || busy ? console_get_x() : t_cx);
        int y = (int)(video_is_redirected() || busy ? console_get_y() : t_cy);
        if (active) g_fill(b.x + 4 + x, b.y + 4 + y + g_fh - 3, g_fw, 2, 0xFFFFFF);
    }
    g_clip_pop(&old);
}

/* ---------- icon gallery ------------------------------------------------ */
#define MAX_NAMES 160
static char names[MAX_NAMES][16];
static int nnames, names_style = -1;

static void names_cb(const FAT32_DIRENT *e, void *ctx) {
    (void)ctx;
    int n = (int)strlen(e->name) - 4;
    if (e->is_dir || nnames >= MAX_NAMES || n < 1 || n > 15 || !gx_ends_with(e->name, ".qoi")) return;
    memcpy(names[nnames], e->name, (u32)n);
    names[nnames++][n] = 0;
}

static void icons_load(void) {
    if (gx_noio || names_style == gcfg.style) return;
    nnames = 0;
    fat32_list(gcfg.style ? "/SYSX/MEDIA/ICONS/2009" : "/SYSX/MEDIA/ICONS/1995", names_cb, 0);
    names_style = gcfg.style;
}

#define CELL_W 92
#define CELL_H 72

static void icons_draw(win_t *w, rect_t b) {
    icons_load();
    g_fill(b.x, b.y, b.w, b.h, PAPER);
    int cols = (b.w - SB) / CELL_W, rows = b.h / CELL_H;
    if (cols < 1) return;
    int total = (nnames + cols - 1) / cols;
    if (w->scroll > total - rows) w->scroll = total - rows;
    if (w->scroll < 0) w->scroll = 0;
    for (int i = w->scroll * cols; i < nnames && i < (w->scroll + rows + 1) * cols; i++) {
        int k = i - w->scroll * cols;
        int x = b.x + (k % cols) * CELL_W, y = b.y + (k / cols) * CELL_H;
        g_icon(x + (CELL_W - 48) / 2, y + 4, 48, names[i]);
        int tw = g_text_w(names[i]);
        g_text(x + (tw < CELL_W ? (CELL_W - tw) / 2 : 0), y + 54, names[i], INK, CELL_W);
    }
    scrollbar(b);
}

/* ---------- display settings -------------------------------------------- */
static void display_draw(rect_t b) {
    g_fill(b.x, b.y, b.w, b.h, gcfg.style ? 0xF0F4FA : 0xC0C0C0);
    int x = b.x + 16, y = b.y + 12;
    g_text(x, y, "Style", INK, b.w);
    g_button(x, y + 24, 110, 30, "1995", gcfg.style == 0);
    g_button(x + 120, y + 24, 110, 30, "2009", gcfg.style == 1);
    g_text(x, y + 72, "Wallpaper", INK, b.w);
    static const char *const wl[4] = { "None", "1", "2", "3" };
    for (int i = 0; i < 4; i++)
        g_button(x + i * 92, y + 96, 84, 30, wl[i], gcfg.wall == i);
    char s[64];
    snprintf(s, sizeof(s), "Screen: %d x %d", g_sw, g_sh);
    g_text(x, y + 144, s, INK, b.w - 32);
    g_text(x, y + 168, "Saved to /SYSX/GRFX.INI", 0x505050, b.w - 32);
}

static void display_click(rect_t b, int mx, int my) {
    int x = b.x + 16, y = b.y + 12;
    int style = gcfg.style, wall = gcfg.wall;
    if (my >= y + 24 && my < y + 54) {
        if (mx >= x && mx < x + 110) style = 0;
        else if (mx >= x + 120 && mx < x + 230) style = 1;
    }
    if (my >= y + 96 && my < y + 126 && mx >= x && (mx - x) / 92 < 4) wall = (mx - x) / 92;
    if (style == gcfg.style && wall == gcfg.wall) return;
    gcfg.style = style;
    gcfg.wall = wall;
    grfx_apply_settings();
}

/* ---------- about ------------------------------------------------------- */
static void about_draw(rect_t b) {
    g_fill(b.x, b.y, b.w, b.h, 0x000000);
    g_icon(b.x + (b.w - 128) / 2, b.y + 14, 128, "@MARK128");
    static const char *const text[] = {
        "Xenolith x86-64", "GRFX desktop",
        "UEFI framebuffer, software rendering", "Esc closes a window",
    };
    for (int i = 0; i < 4; i++)
        g_text(b.x + (b.w - g_text_w(text[i])) / 2, b.y + 160 + i * line_h(), text[i],
               i ? 0xB0B0B0 : PAPER, b.w);
}

/* ---------- viewers ------------------------------------------------------ */
#define TEXT_CAP 65536
static char text[TEXT_CAP];
static char text_path[256];
static u32 text_len;

static void text_load(const char *path) {
    if (gx_noio || !strcmp(text_path, path)) return;
    text_len = 0;
    fat32_read_file(path, (u8 *)text, TEXT_CAP - 1, &text_len);
    if (text_len >= TEXT_CAP) text_len = TEXT_CAP - 1;
    text[text_len] = 0;
    strncpy(text_path, path, sizeof(text_path) - 1);
}

static void text_draw(win_t *w, rect_t b) {
    text_load(w->path);
    g_fill(b.x, b.y, b.w, b.h, PAPER);
    int rows = (b.h - 8) / g_fh, cols = (b.w - SB - 8) / g_fw, line = 0;
    if (cols < 1) return;
    if (cols > 250) cols = 250;
    for (u32 p = 0; p < text_len && line < w->scroll + rows; line++) {
        char part[1024];
        int n = 0, cells = 0;
        while (p < text_len && text[p] != '\n' && cells < cols && n < 1000) {
            char c = text[p++];
            if (c == '\r') continue;
            part[n++] = c == '\t' ? ' ' : c;
            if (((u8)c & 0xC0) != 0x80) cells++;
        }
        while (p < text_len && ((u8)text[p] & 0xC0) == 0x80 && n < 1020) part[n++] = text[p++];
        if (p < text_len && text[p] == '\n') p++;
        part[n] = 0;
        if (line >= w->scroll)
            g_text(b.x + 4, b.y + 4 + (line - w->scroll) * g_fh, part, INK, b.w - SB - 8);
    }
    scrollbar(b);
}

/* the picture is decoded straight into a window-sized buffer (nearest) */
#define PIC_MAX (1024 * 768)
static u32 *const pic = (u32 *)0x0D900000ULL;      /* 3 MB, see GRFX.C */
static char pic_path[256];
static int pic_w, pic_h, pic_bw, pic_bh;
static u32 pic_sw, pic_sh;

static void pic_row(void *ctx, u32 y, const u32 *row) {
    (void)ctx;
    int d0 = (int)((u64)y * pic_h / pic_sh), d1 = (int)((u64)(y + 1) * pic_h / pic_sh);
    for (int d = d0; d < d1 && d < pic_h; d++)
        for (int x = 0; x < pic_w; x++)
            pic[d * pic_w + x] = row[(u64)x * pic_sw / pic_w];
}

static void pic_load(const char *path, int bw, int bh) {
    if (gx_noio || (!strcmp(pic_path, path) && bw == pic_bw && bh == pic_bh)) return;
    strncpy(pic_path, path, sizeof(pic_path) - 1);
    pic_bw = bw;
    pic_bh = bh;
    pic_w = pic_h = 0;
    u32 cap, len = 0;
    u8 *buf = grfx_filebuf(&cap);
    if (fat32_read_file(path, buf, cap, &len) || qoi_info(buf, len, &pic_sw, &pic_sh)) return;
    int w = (int)pic_sw, h = (int)pic_sh;
    if (w > bw || h > bh) {                     /* fit, keep the shape */
        if ((u64)w * bh > (u64)h * bw) { h = (int)((u64)h * bw / w); w = bw; }
        else { w = (int)((u64)w * bh / h); h = bh; }
    } else {
        while (w * 2 <= bw && h * 2 <= bh && w < 128) { w *= 2; h *= 2; }
    }
    if (w < 1 || h < 1 || (u64)w * h > PIC_MAX) return;
    pic_w = w;
    pic_h = h;
    if (qoi_decode_rows(buf, len, grfx_rowbuf(), pic_row, 0)) pic_w = 0;
}

static void image_draw(win_t *w, rect_t b) {
    g_fill(b.x, b.y, b.w, b.h, 0x303030);
    pic_load(w->path, b.w - 8, b.h - 8);
    if (pic_w) g_image(b.x + (b.w - pic_w) / 2, b.y + (b.h - pic_h) / 2, pic_w, pic_h, pic);
    else g_text(b.x + 8, b.y + 8, "Cannot show this picture", PAPER, b.w - 16);
}

/* ---------- dispatch ------------------------------------------------------- */
void app_opened(win_t *w) {
    w->sel = w->anchor = -1;
    if (w->app == APP_FILES) listed[0] = 0;
    if (w->app == APP_TEXT) text_path[0] = 0;
    if (w->app == APP_IMAGE) pic_path[0] = 0;
    if (w->app == APP_TEXT || w->app == APP_IMAGE) {
        const char *n = w->path;
        for (const char *p = w->path; *p; p++)
            if (*p == '/') n = p + 1;
        strncpy(w->title, n, sizeof(w->title) - 1);
    }
    if (w->app == APP_ICONS) names_style = -1;
}

void app_draw(win_t *w, rect_t b, int active) {
    switch (w->app) {
    case APP_FILES:   files_draw(w, b); break;
    case APP_TERM:    term_draw(b, active); break;
    case APP_ICONS:   icons_draw(w, b); break;
    case APP_DISPLAY: display_draw(b); break;
    case APP_ABOUT:   about_draw(b); break;
    case APP_TEXT:    text_draw(w, b); break;
    case APP_IMAGE:   image_draw(w, b); break;
    }
}

void app_click(win_t *w, rect_t b, int mx, int my, int dbl) {
    if (w->app == APP_FILES) {
        list_dir(w->path);
        rect_t l = files_list(b);
        w->anchor = -1;
        if (my < l.y) {
            if (mx < b.x + 56) go_up(w);
        } else if (!scroll_click(w, l, mx, my, l.h / ROW_H)) {
            int i = w->scroll + (my - l.y) / ROW_H;
            if (i >= nentries) { memset(w->mark, 0, sizeof(w->mark)); w->sel = -1; w->anchor = i; return; }
            w->sel = w->anchor = i;
            mark_range(w, i, i);
            if (dbl) { w->anchor = -1; open_entry(w, &entries[i]); }
        }
    } else if (w->app == APP_ICONS) {
        scroll_click(w, b, mx, my, b.h / CELL_H);
    } else if (w->app == APP_TEXT) {
        scroll_click(w, b, mx, my, (b.h - 8) / g_fh);
    } else if (w->app == APP_DISPLAY) {
        display_click(b, mx, my);
    }
}

/* drag over the rows of a folder selects a range */
void app_drag(win_t *w, rect_t b, int mx, int my) {
    (void)mx;
    if (w->app != APP_FILES || w->anchor < 0) return;
    list_dir(w->path);
    rect_t l = files_list(b);
    int i = w->scroll + (my < l.y ? 0 : (my - l.y) / ROW_H);
    if (w->anchor >= nentries && i >= nentries) return;
    mark_range(w, w->anchor, i);
}

void app_context(win_t *w, rect_t b, int mx, int my) {
    if (w->app != APP_FILES) return;
    list_dir(w->path);
    rect_t l = files_list(b);
    int i = my >= l.y ? w->scroll + (my - l.y) / ROW_H : -1;
    if (i >= 0 && i < nentries) {
        if (!marked(w, i)) mark_range(w, i, i);
        w->sel = i;
    } else memset(w->mark, 0, sizeof(w->mark));
    ctx_from_window(w);
    ctx_popup(mx, my);
}

void app_key(win_t *w, rect_t b, int key) {
    if (w->app == APP_TERM) {
        term_key(key);
    } else if (w->app == APP_TEXT) {
        scroll_key(w, key, (b.h - 8) / g_fh);
    } else if (w->app == APP_ICONS) {
        scroll_key(w, key, b.h / CELL_H);
    } else if (w->app == APP_FILES) {
        list_dir(w->path);
        int rows = files_list(b).h / ROW_H;
        if (key == '\b') go_up(w);
        else if (key == KEY_UP && w->sel > 0) mark_range(w, w->sel - 1, w->sel - 1), w->sel--;
        else if (key == KEY_DOWN && w->sel < nentries - 1) mark_range(w, w->sel + 1, w->sel + 1), w->sel++;
        else if (key == KEY_DEL) { ctx_from_window(w); overlay_delete(); }
        else if ((key == '\n' || key == '\r') && w->sel >= 0 && w->sel < nentries)
            open_entry(w, &entries[w->sel]);
        if (w->sel >= 0 && w->sel < w->scroll) w->scroll = w->sel;
        if (w->sel >= w->scroll + rows) w->scroll = w->sel - rows + 1;
    }
}
