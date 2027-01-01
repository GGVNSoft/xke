/* GRFX window contents: files, terminal, icon gallery, display settings,
 * about, text and picture viewers. */
#include "GRFX_INT.H"
#include "QOI.H"
#include "FAT32.H"
#include "CONSOLE.H"
#include "XHCI_HID.H"
#include "PIT.H"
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
    if (!strcmp(listed, path)) return;
    nentries = 0;
    if (fat32_mounted()) fat32_list(path, list_cb, 0);
    strncpy(listed, path, sizeof(listed) - 1);
}

static int ends_with(const char *s, const char *ext) {
    u32 a = (u32)strlen(s), b = (u32)strlen(ext);
    if (a < b) return 0;
    for (u32 i = 0; i < b; i++)
        if ((s[a - b + i] | 32) != (ext[i] | 32)) return 0;
    return 1;
}

static int is_text(const char *n) {
    static const char *const ext[] = { ".txt", ".ini", ".c", ".h", ".asm", ".md", ".inc", ".log", ".cfg", ".s" };
    for (int i = 0; i < 10; i++)
        if (ends_with(n, ext[i])) return 1;
    return 0;
}

static const char *file_icon(const entry_t *e) {
    if (e->dir) return "FOLDER";
    if (ends_with(e->name, ".qoi") || ends_with(e->name, ".bmp")) return "IMAGE";
    if (ends_with(e->name, ".zip")) return "ZIP";
    if (ends_with(e->name, ".elf") || ends_with(e->name, ".bin")) return "PACKAGE";
    if (ends_with(e->name, ".c") || ends_with(e->name, ".h") || ends_with(e->name, ".asm"))
        return "SOURCE";
    if (is_text(e->name)) return "TEXT";
    return "FILE";
}

#define ROW_H 28

static rect_t files_list(rect_t b) {
    return (rect_t){ b.x, b.y + 30, b.w, b.h - 30 };
}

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
        int sel = w->scroll + i == w->sel;
        if (sel) g_fill(l.x, y, l.w - SB, ROW_H, gcfg.style ? 0x3A80D0 : 0x000080);
        g_icon(l.x + 4, y + 2, 24, file_icon(e));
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
}

static void open_entry(win_t *w, const entry_t *e) {
    char full[256];
    snprintf(full, sizeof(full), "%s%s%s", w->path, w->path[1] ? "/" : "", e->name);
    if (e->dir) {
        strncpy(w->path, full, sizeof(w->path) - 1);
        w->scroll = 0;
        w->sel = -1;
    } else if (ends_with(e->name, ".qoi")) grfx_open(APP_IMAGE, full);
    else if (is_text(e->name)) grfx_open(APP_TEXT, full);
}

/* ---------- terminal --------------------------------------------------- */
#define T_LINES 300
#define T_COLS  200
static char tlines[T_LINES][T_COLS];
static int tcount = 1, tpos;            /* tpos: bytes in the last line */
static char tinput[128];
static int tesc;

static char *tline(int i) { return tlines[i % T_LINES]; }

static void term_newline(void) {
    tcount++;
    tpos = 0;
    tline(tcount - 1)[0] = 0;
}

static void term_putc(char c) {
    if (tesc) {                                 /* drop ANSI sequences */
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) tesc = 0;
        return;
    }
    if (c == 0x1B) { tesc = 1; return; }
    if (c == '\n') { term_newline(); return; }
    if (c == '\r') return;
    if (c == '\b') { if (tpos) tline(tcount - 1)[--tpos] = 0; return; }
    if (c == '\t') c = ' ';
    if (tpos >= T_COLS - 1) term_newline();
    char *l = tline(tcount - 1);
    l[tpos++] = c;
    l[tpos] = 0;
}

static void term_print(const char *s) { while (*s) term_putc(*s++); }

static void term_run(void) {
    char cmd[128], word[16];
    int n = 0;
    strncpy(cmd, tinput, sizeof(cmd) - 1);
    cmd[sizeof(cmd) - 1] = 0;
    term_print("> ");
    term_print(tinput);
    term_print("\n");
    tinput[0] = 0;
    while (cmd[n] && cmd[n] != ' ' && n < 15) { word[n] = cmd[n]; n++; }
    word[n] = 0;
    if (!n) return;
    if (!strcmp(word, "clear")) { tcount = 1; tpos = 0; tline(0)[0] = 0; return; }
    /* these take over the whole screen or wait for keys on the console */
    static const char *const full[] = { "grfx", "grafix", "wm", "xedit", "edit", "xfw", "xcp", "run", "ssh" };
    for (int i = 0; i < 9; i++)
        if (!strcmp(word, full[i])) {
            term_print("This needs the full screen: use Start -> Exit to console.\n");
            return;
        }
    console_set_sink(term_putc);
    shell_exec(cmd);
    console_set_sink(0);
    listed[0] = 0;                      /* the command may change files */
    if (tpos) term_newline();
}

static void term_draw(rect_t b, int active) {
    g_fill(b.x, b.y, b.w, b.h, 0x0C0C0C);
    int rows = (b.h - 8) / g_fh - 1, cols = (b.w - 8) / g_fw;
    if (rows < 1 || cols < 4) return;
    /* count wrapped screen rows from the bottom */
    int first = tcount - (tpos ? 0 : 1), used = 0;
    while (first > 0 && first > tcount - T_LINES) {
        int len = (int)strlen(tline(first - 1));
        int need = len ? (len + cols - 1) / cols : 1;
        if (used + need > rows) break;
        used += need;
        first--;
    }
    int y = b.y + 4;
    for (int i = first; i < tcount - (tpos ? 0 : 1); i++) {
        const char *s = tline(i);
        do {
            char part[T_COLS];
            int n = 0;
            while (s[n] && n < cols) { part[n] = s[n]; n++; }
            part[n] = 0;
            g_text(b.x + 4, y, part, 0xD0D0D0, b.w - 8);
            y += g_fh;
            s += n;
        } while (*s);
    }
    int len = (int)strlen(tinput);
    const char *tail = len > cols - 3 ? tinput + len - (cols - 3) : tinput;
    int x = g_text(b.x + 4, y, "> ", 0x60E060, b.w - 8);
    x = g_text(x, y, tail, PAPER, b.w - 8);
    if (active) g_fill(x, y + g_fh - 3, g_fw, 2, PAPER);
}

/* ---------- icon gallery ------------------------------------------------ */
#define MAX_NAMES 160
static char names[MAX_NAMES][16];
static int nnames, names_style = -1;

static void names_cb(const FAT32_DIRENT *e, void *ctx) {
    (void)ctx;
    int n = (int)strlen(e->name) - 4;
    if (e->is_dir || nnames >= MAX_NAMES || n < 1 || n > 15 || !ends_with(e->name, ".qoi")) return;
    memcpy(names[nnames], e->name, (u32)n);
    names[nnames++][n] = 0;
}

static void icons_load(void) {
    if (names_style == gcfg.style) return;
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
    if (!strcmp(text_path, path)) return;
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
    if (!strcmp(pic_path, path) && bw == pic_bw && bh == pic_bh) return;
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
    w->sel = -1;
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

void app_click(win_t *w, rect_t b, int mx, int my) {
    if (w->app == APP_FILES) {
        list_dir(w->path);
        rect_t l = files_list(b);
        if (my < l.y) {
            if (mx < b.x + 56) go_up(w);
        } else if (!scroll_click(w, l, mx, my, l.h / ROW_H)) {
            int i = w->scroll + (my - l.y) / ROW_H;
            if (i < nentries) { w->sel = i; open_entry(w, &entries[i]); }
        }
    } else if (w->app == APP_ICONS) {
        scroll_click(w, b, mx, my, b.h / CELL_H);
    } else if (w->app == APP_TEXT) {
        scroll_click(w, b, mx, my, (b.h - 8) / g_fh);
    } else if (w->app == APP_DISPLAY) {
        display_click(b, mx, my);
    }
}

void app_key(win_t *w, rect_t b, int key) {
    if (w->app == APP_TERM) {
        int n = (int)strlen(tinput);
        if (key == '\n' || key == '\r') {
            grfx_present();                     /* show what is running */
            term_run();
        } else if (key == '\b' || key == 127) { if (n) tinput[n - 1] = 0; }
        else if (key >= 32 && key < 127 && n < (int)sizeof(tinput) - 1) {
            tinput[n] = (char)key;
            tinput[n + 1] = 0;
        }
    } else if (w->app == APP_TEXT) {
        scroll_key(w, key, (b.h - 8) / g_fh);
    } else if (w->app == APP_ICONS) {
        scroll_key(w, key, b.h / CELL_H);
    } else if (w->app == APP_FILES) {
        list_dir(w->path);
        int rows = files_list(b).h / ROW_H;
        if (key == '\b') go_up(w);
        else if (key == KEY_UP && w->sel > 0) w->sel--;
        else if (key == KEY_DOWN && w->sel < nentries - 1) w->sel++;
        else if ((key == '\n' || key == '\r') && w->sel >= 0 && w->sel < nentries)
            open_entry(w, &entries[w->sel]);
        if (w->sel >= 0 && w->sel < w->scroll) w->scroll = w->sel;
        if (w->sel >= w->scroll + rows) w->scroll = w->sel - rows + 1;
    }
}
