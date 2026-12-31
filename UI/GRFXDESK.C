/* GRFX desktop surface: icons (built in + /DESKTOP), selection, the context
 * menu, the small dialogs and the file operations behind them. */
#include "GRFX_INT.H"
#include "FAT32.H"
#include "XHCI_HID.H"
#include "STRING.H"
#include "STDIO.H"

#define DESK_DIR "/DESKTOP"
#define MAX_ITEMS 64

typedef struct {
    char label[40], path[256];
    const char *icon;
    int app, file, dir, sel;        /* file = 1: something in /DESKTOP */
} item_t;

static item_t items[MAX_ITEMS];
static int nitems;
static int band, bx0, by0, bx1, by1;    /* rubber band */

/* ---------- names and paths ------------------------------------------ */
int gx_ends_with(const char *s, const char *ext) {
    u32 a = (u32)strlen(s), b = (u32)strlen(ext);
    if (a < b) return 0;
    for (u32 i = 0; i < b; i++)
        if ((s[a - b + i] | 32) != (ext[i] | 32)) return 0;
    return 1;
}

int gx_is_text(const char *n) {
    static const char *const ext[] = { ".txt", ".ini", ".c", ".h", ".asm", ".md", ".inc", ".log", ".cfg", ".s" };
    for (int i = 0; i < 10; i++)
        if (gx_ends_with(n, ext[i])) return 1;
    return 0;
}

const char *gx_file_icon(const char *name, int dir) {
    if (dir) return "FOLDER";
    if (gx_ends_with(name, ".qoi") || gx_ends_with(name, ".bmp")) return "IMAGE";
    if (gx_ends_with(name, ".zip")) return "ZIP";
    if (gx_ends_with(name, ".elf")) return "EXCTBL";
    if (gx_ends_with(name, ".bin")) return "PACKAGE";
    if (gx_ends_with(name, ".c") || gx_ends_with(name, ".h") || gx_ends_with(name, ".asm"))
        return "SOURCE";
    return gx_is_text(name) ? "TEXT" : "FILE";
}

void gx_join(char *out, u32 cap, const char *dir, const char *name) {
    snprintf(out, cap, "%s%s%s", dir, dir[1] ? "/" : "", name);
}

/* what a double click does, wherever the file is */
void gx_open_path(const char *path, int is_dir) {
    if (is_dir) { grfx_open(APP_FILES, path); return; }
    u8 magic[4] = { 0 };
    u32 got = 0;
    fat32_read_file_at(path, 0, magic, 4, &got);
    if (got == 4 && magic[0] == 0x7F && magic[1] == 'E' && magic[2] == 'L' && magic[3] == 'F')
        gx_run_program(path, 0);
    else if (gx_ends_with(path, ".qoi")) grfx_open(APP_IMAGE, path);
    else if (gx_is_text(path)) gx_run_program("/SYSX/BIN/XEDIT.ELF", path);
    else grfx_open(APP_TEXT, path);
}

/* ---------- icons on the desktop -------------------------------------- */
static void add_item(const char *label, const char *icon, int app, const char *path,
                     int file, int dir) {
    if (nitems == MAX_ITEMS) return;
    item_t *it = &items[nitems++];
    memset(it, 0, sizeof(*it));
    strncpy(it->label, label, sizeof(it->label) - 1);
    strncpy(it->path, path, sizeof(it->path) - 1);
    it->icon = icon;
    it->app = app;
    it->file = file;
    it->dir = dir;
}

static void desk_cb(const FAT32_DIRENT *e, void *ctx) {
    (void)ctx;
    if (!strcmp(e->name, ".") || !strcmp(e->name, "..")) return;
    char full[256];
    gx_join(full, sizeof(full), DESK_DIR, e->name);
    add_item(e->name, gx_file_icon(e->name, e->is_dir), APP_FILES, full, 1, e->is_dir);
}

static rect_t item_rect(int i) {
    int cell_h = 64 + g_fh + 20;
    int per = (g_sh - gx_bar_h() - 16) / cell_h;
    if (per < 1) per = 1;
    return (rect_t){ 12 + (i / per) * 100, 12 + (i % per) * cell_h, 90, cell_h - 8 };
}

void desk_reload(void) {
    nitems = 0;
    band = 0;
    add_item("Computer", "COMPUTER", APP_FILES, "/", 0, 0);
    add_item("Terminal", "TERMINAL", APP_TERM, "/", 0, 0);
    add_item("Icons", "IMAGE", APP_ICONS, "/", 0, 0);
    add_item("Display", "DISPLAY", APP_DISPLAY, "/", 0, 0);
    add_item("About", "INFO", APP_ABOUT, "/", 0, 0);
    if (fat32_mounted()) {
        FAT32_DIRENT d;
        if (fat32_stat(DESK_DIR, &d) != 0) fat32_mkdir(DESK_DIR);
        fat32_list(DESK_DIR, desk_cb, 0);
    }
    g_dirty_all();
}

static rect_t band_rect(void) {
    rect_t r = { bx0 < bx1 ? bx0 : bx1, by0 < by1 ? by0 : by1, 0, 0 };
    r.w = (bx0 < bx1 ? bx1 - bx0 : bx0 - bx1) + 1;
    r.h = (by0 < by1 ? by1 - by0 : by0 - by1) + 1;
    return r;
}

static int hits(rect_t a, rect_t b) {
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

static void item_dirty(int i) {
    rect_t r = item_rect(i);
    g_dirty(r.x, r.y, r.w, r.h);
}

void desk_draw(void) {
    for (int i = 0; i < nitems; i++) {
        item_t *it = &items[i];
        rect_t r = item_rect(i);
        int size = gcfg.style ? 48 : 64;            /* 32 px art doubled */
        if (it->sel) {
            g_blend(r.x, r.y, r.w, r.h, 0x3A80D0, 110);
            g_blend(r.x, r.y, r.w, 1, 0xFFFFFF, 160);
            g_blend(r.x, r.y + r.h - 1, r.w, 1, 0xFFFFFF, 160);
        }
        g_icon(r.x + (r.w - size) / 2, r.y + (64 - size) / 2, size, it->icon);
        int tw = g_text_w(it->label);
        int tx = r.x + (tw < r.w ? (r.w - tw) / 2 : 1);
        g_text(tx + 1, r.y + 69, it->label, 0x000000, r.w - 1);
        g_text(tx, r.y + 68, it->label, 0xFFFFFF, r.w - 1);
    }
    if (band) {
        rect_t b = band_rect();
        g_blend(b.x, b.y, b.w, b.h, 0x60A0F0, 60);
        g_fill(b.x, b.y, b.w, 1, 0x90C0FF);
        g_fill(b.x, b.y + b.h - 1, b.w, 1, 0x90C0FF);
        g_fill(b.x, b.y, 1, b.h, 0x90C0FF);
        g_fill(b.x + b.w - 1, b.y, 1, b.h, 0x90C0FF);
    }
}

static int item_at(int x, int y) {
    for (int i = 0; i < nitems; i++) {
        rect_t r = item_rect(i);
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return i;
    }
    return -1;
}

static void select_only(int k) {
    for (int i = 0; i < nitems; i++) {
        if (items[i].sel != (i == k)) item_dirty(i);
        items[i].sel = i == k;
    }
}

static void open_item(const item_t *it) {
    if (it->file) gx_open_path(it->path, it->dir);
    else grfx_open(it->app, it->path);
}

void desk_click(int x, int y, int dbl) {
    int i = item_at(x, y);
    if (i < 0) {
        select_only(-1);
        band = 1;
        bx0 = bx1 = x;
        by0 = by1 = y;
        return;
    }
    if (!items[i].sel) select_only(i);
    if (dbl) open_item(&items[i]);
}

void desk_drag(int x, int y) {
    if (!band) return;
    rect_t old = band_rect();
    bx1 = x;
    by1 = y;
    rect_t now = band_rect();
    g_dirty(old.x, old.y, old.w, old.h);
    g_dirty(now.x, now.y, now.w, now.h);
    for (int i = 0; i < nitems; i++) {
        int s = hits(item_rect(i), now);
        if (s != items[i].sel) { items[i].sel = s; item_dirty(i); }
    }
}

void desk_release(void) {
    if (!band) return;
    rect_t r = band_rect();
    band = 0;
    g_dirty(r.x, r.y, r.w, r.h);
}

/* ---------- popup menu and dialogs ------------------------------------ */
enum { A_OPEN, A_EDIT, A_NEWDIR, A_NEWFILE, A_RENAME, A_DELETE, A_REFRESH };
static const char *const act_label[] = {
    "Open", "Edit", "New folder", "New text file", "Rename", "Delete", "Refresh"
};

/* what the menu or dialog refers to */
#define MAX_PICK 64
static char ctx_dir[256];
static char pick[MAX_PICK][256];
static u8 pick_dir[MAX_PICK];
static int npick;

static int popup, popup_n, popup_act[8];
static rect_t popup_r;

enum { D_NONE, D_NAME, D_CONFIRM, D_INFO };
static int dlg, dlg_act, dlg_fresh;
static char dlg_title[64], dlg_text[64];

#define POP_ROW (g_fh + 10)

int overlay_active(void) { return popup || dlg; }

static void popup_dirty(void) { g_dirty(popup_r.x, popup_r.y, popup_r.w, popup_r.h); }

static rect_t dlg_rect(void) {
    return (rect_t){ (g_sw - 360) / 2, (g_sh - 150) / 2, 360, 150 };
}

static void dlg_dirty(void) {
    rect_t r = dlg_rect();
    g_dirty(r.x, r.y, r.w, r.h);
}

void overlay_close(void) {
    if (popup) popup_dirty();
    if (dlg) dlg_dirty();
    popup = dlg = 0;
}

void gx_notice(const char *title, const char *msg) {
    overlay_close();
    dlg = D_INFO;
    strncpy(dlg_title, title, sizeof(dlg_title) - 1);
    strncpy(dlg_text, msg, sizeof(dlg_text) - 1);
    dlg_dirty();
}

/* the files a menu or the Delete key will act on */
void ctx_begin(const char *dir) {
    overlay_close();
    strncpy(ctx_dir, dir, sizeof(ctx_dir) - 1);
    npick = 0;
}

void ctx_add(const char *path, int is_dir) {
    if (npick == MAX_PICK) return;
    strncpy(pick[npick], path, 255);
    pick_dir[npick++] = (u8)is_dir;
}

void ctx_popup(int x, int y) {
    popup_n = 0;
    if (npick) {
        popup_act[popup_n++] = A_OPEN;
        if (npick == 1 && !pick_dir[0]) popup_act[popup_n++] = A_EDIT;
        if (npick == 1) popup_act[popup_n++] = A_RENAME;
        popup_act[popup_n++] = A_DELETE;
    }
    popup_act[popup_n++] = A_NEWDIR;
    popup_act[popup_n++] = A_NEWFILE;
    popup_act[popup_n++] = A_REFRESH;
    popup = 1;
    popup_r = (rect_t){ x, y, 180, popup_n * POP_ROW + 8 };
    if (popup_r.x + popup_r.w > g_sw) popup_r.x = g_sw - popup_r.w;
    if (popup_r.y + popup_r.h > g_sh - gx_bar_h()) popup_r.y = g_sh - gx_bar_h() - popup_r.h;
    popup_dirty();
}

void desk_context(int x, int y) {
    int i = item_at(x, y);
    if (i >= 0 && !items[i].sel) select_only(i);
    if (i < 0) select_only(-1);
    ctx_begin(DESK_DIR);
    for (int k = 0; k < nitems; k++)
        if (items[k].sel && items[k].file) ctx_add(items[k].path, items[k].dir);
    ctx_popup(x, y);
}

/* ---------- file operations ------------------------------------------- */
static int path_exists(const char *p) {
    FAT32_DIRENT d;
    return fat32_stat(p, &d) == 0;
}

/* the FAT driver writes short names only */
static int good_name(const char *n) {
    int base = 0, ext = -1;
    for (; *n; n++) {
        char c = *n;
        if (c == '.') {
            if (ext >= 0 || !base) return 0;
            ext = 0;
            continue;
        }
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '~'))
            return 0;
        if (ext < 0) base++;
        else ext++;
    }
    return base >= 1 && base <= 8 && ext <= 3;
}

/* system folders are only for the console's rm */
static int is_protected(const char *p) {
    static const char *const sys[] = { "/SYSX", "/EFI", "/INBV", "/XKE" };
    if (!p[1] || !strcmp(p, DESK_DIR)) return 1;
    for (int i = 0; i < 4; i++) {
        u32 n = (u32)strlen(sys[i]), k = 0;
        while (k < n && (p[k] >= 'a' && p[k] <= 'z' ? p[k] - 32 : p[k]) == sys[i][k]) k++;
        if (k == n && (p[n] == 0 || p[n] == '/')) return 1;
    }
    return 0;
}

#define DEPTH 6
static char kids[DEPTH][32][64];
static int nkids[DEPTH];

static void kid_cb(const FAT32_DIRENT *e, void *ctx) {
    int d = *(int *)ctx;
    if (!strcmp(e->name, ".") || !strcmp(e->name, "..") || nkids[d] >= 32) return;
    strncpy(kids[d][nkids[d]], e->name, 63);
    kids[d][nkids[d]++][63] = 0;
}

static int remove_tree(const char *path, int depth) {
    FAT32_DIRENT d;
    if (fat32_stat(path, &d) != 0) return -1;
    if (!d.is_dir) return fat32_remove(path);
    if (depth >= DEPTH) return -1;
    for (;;) {
        nkids[depth] = 0;
        fat32_list(path, kid_cb, &depth);
        if (!nkids[depth]) break;
        for (int i = 0; i < nkids[depth]; i++) {
            char sub[256];
            gx_join(sub, sizeof(sub), path, kids[depth][i]);
            if (remove_tree(sub, depth + 1) != 0) return -1;
        }
    }
    return fat32_rmdir(path);
}

static void changed(void) {
    desk_reload();
    gx_files_changed();
    g_dirty_all();
}

static void ask_name(int act, const char *title, const char *initial) {
    dlg = D_NAME;
    dlg_act = act;
    dlg_fresh = 1;                  /* the first key replaces the proposal */
    strncpy(dlg_title, title, sizeof(dlg_title) - 1);
    strncpy(dlg_text, initial, sizeof(dlg_text) - 1);
    dlg_dirty();
}

static void free_name(char *out, u32 cap, const char *stem, const char *ext) {
    char full[256];
    snprintf(out, cap, "%s%s", stem, ext);
    for (int i = 2; i < 100; i++) {
        gx_join(full, sizeof(full), ctx_dir, out);
        if (!path_exists(full)) return;
        snprintf(out, cap, "%s%d%s", stem, i, ext);
    }
}

static void ask_delete(void) {
    if (!npick) return;
    for (int i = 0; i < npick; i++)
        if (is_protected(pick[i])) {
            gx_notice("Delete", "System folders are protected.");
            return;
        }
    dlg = D_CONFIRM;
    strncpy(dlg_title, "Delete", sizeof(dlg_title) - 1);
    if (npick == 1) {
        const char *n = pick[0];
        for (const char *p = pick[0]; *p; p++)
            if (*p == '/') n = p + 1;
        snprintf(dlg_text, sizeof(dlg_text), "Delete %s?", n);
    } else snprintf(dlg_text, sizeof(dlg_text), "Delete %d items?", npick);
    dlg_dirty();
}

void overlay_delete(void) { ask_delete(); }

static void run_action(int act) {
    char name[24];
    popup_dirty();
    popup = 0;
    switch (act) {
    case A_OPEN:
        for (int i = 0; i < npick && i < 8; i++) gx_open_path(pick[i], pick_dir[i]);
        break;
    case A_EDIT: gx_run_program("/SYSX/BIN/XEDIT.ELF", pick[0]); break;
    case A_NEWDIR:
        free_name(name, sizeof(name), "NEWDIR", "");
        ask_name(act, "New folder (8.3 name)", name);
        break;
    case A_NEWFILE:
        free_name(name, sizeof(name), "NEWFILE", ".TXT");
        ask_name(act, "New text file (8.3 name)", name);
        break;
    case A_RENAME: {
        if (is_protected(pick[0])) { gx_notice("Rename", "System folders are protected."); break; }
        const char *n = pick[0];
        for (const char *p = pick[0]; *p; p++)
            if (*p == '/') n = p + 1;
        ask_name(act, "Rename (8.3 name)", n);
        break;
    }
    case A_DELETE: ask_delete(); break;
    default: changed(); break;
    }
}

static void dlg_ok(void) {
    int kind = dlg;
    dlg_dirty();
    dlg = D_NONE;
    if (kind == D_CONFIRM) {
        int failed = 0;
        for (int i = 0; i < npick; i++) failed |= remove_tree(pick[i], 0) != 0;
        changed();
        if (failed) gx_notice("Delete", "Some items could not be deleted.");
        return;
    }
    if (kind != D_NAME) return;
    char full[256];
    gx_join(full, sizeof(full), ctx_dir, dlg_text);
    if (!good_name(dlg_text)) {
        gx_notice("Name", "Use 8.3 names: A-Z 0-9 _ - (no spaces)");
        return;
    }
    if (path_exists(full)) { gx_notice("Name", "That name is already taken."); return; }
    int rc = dlg_act == A_NEWDIR ? fat32_mkdir(full)
           : dlg_act == A_NEWFILE ? fat32_touch(full)
           : fat32_rename(pick[0], dlg_text);
    changed();
    if (rc != 0) gx_notice("Files", "The disk refused the operation.");
    else if (dlg_act == A_NEWFILE) gx_run_program("/SYSX/BIN/XEDIT.ELF", full);
}

static rect_t ok_rect(void) {
    rect_t r = dlg_rect();
    return (rect_t){ r.x + r.w - 196, r.y + r.h - 40, 88, 28 };
}

static rect_t cancel_rect(void) {
    rect_t r = dlg_rect();
    return (rect_t){ r.x + r.w - 100, r.y + r.h - 40, 88, 28 };
}

void overlay_draw(int mx, int my) {
    if (popup) {
        rect_t r = popup_r;
        g_fill(r.x, r.y, r.w, r.h, gcfg.style ? 0xF4F8FD : 0xC0C0C0);
        g_bevel(r.x, r.y, r.w, r.h, 0);
        for (int i = 0; i < popup_n; i++) {
            int y = r.y + 4 + i * POP_ROW;
            int hot = mx >= r.x && mx < r.x + r.w && my >= y && my < y + POP_ROW;
            if (hot) g_fill(r.x + 3, y, r.w - 6, POP_ROW, gcfg.style ? 0x3A80D0 : 0x000080);
            g_text(r.x + 14, y + 5, act_label[popup_act[i]], hot ? 0xFFFFFF : 0x101010, r.w - 20);
        }
    }
    if (dlg) {
        rect_t r = dlg_rect(), ok = ok_rect(), no = cancel_rect();
        g_fill(r.x, r.y, r.w, r.h, gcfg.style ? 0xF0F4FA : 0xC0C0C0);
        g_bevel(r.x, r.y, r.w, r.h, 0);
        g_fill(r.x + 3, r.y + 3, r.w - 6, g_fh + 8, gcfg.style ? 0x3A78C0 : 0x000080);
        g_text(r.x + 10, r.y + 7, dlg_title, 0xFFFFFF, r.w - 20);
        if (dlg == D_NAME) {
            g_fill(r.x + 14, r.y + 52, r.w - 28, g_fh + 12, 0xFFFFFF);
            g_bevel(r.x + 14, r.y + 52, r.w - 28, g_fh + 12, 1);
            if (dlg_fresh) g_fill(r.x + 20, r.y + 57, g_text_w(dlg_text), g_fh + 2, 0xA8CCF0);
            int x = g_text(r.x + 20, r.y + 58, dlg_text, 0x101010, r.w - 40);
            if (!dlg_fresh) g_fill(x, r.y + 58, 2, g_fh, 0x101010);
        } else g_text(r.x + 14, r.y + 56, dlg_text, 0x101010, r.w - 24);
        g_button(ok.x, ok.y, ok.w, ok.h, "OK", 0);
        if (dlg != D_INFO) g_button(no.x, no.y, no.w, no.h, "Cancel", 0);
    }
}

static int in(rect_t r, int x, int y) {
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

void overlay_click(int x, int y) {
    if (dlg) {                          /* modal */
        if (in(ok_rect(), x, y)) dlg_ok();
        else if (dlg != D_INFO && in(cancel_rect(), x, y)) overlay_close();
        return;
    }
    int i = (y - popup_r.y - 4) / POP_ROW;
    if (in(popup_r, x, y) && i >= 0 && i < popup_n) run_action(popup_act[i]);
    else overlay_close();
}

void overlay_move(void) { if (popup) popup_dirty(); }

void overlay_key(int k) {
    if (k == 0x1B) { overlay_close(); return; }
    if (!dlg) return;
    if (k == '\n' || k == '\r') { dlg_ok(); return; }
    if (dlg != D_NAME) return;
    int n = (int)strlen(dlg_text);
    if (k == '\b' || k == 127) {
        if (n) dlg_text[n - 1] = 0;
        dlg_fresh = 0;
    } else if (k > 32 && k < 127) {
        if (dlg_fresh) { n = 0; dlg_fresh = 0; }
        if (n < 12) {
            dlg_text[n] = (char)(k >= 'a' && k <= 'z' ? k - 32 : k);
            dlg_text[n + 1] = 0;
        }
    }
    dlg_dirty();
}

/* keys while the desktop itself has the focus */
void desk_key(int k) {
    int first = -1;
    for (int i = 0; i < nitems && first < 0; i++)
        if (items[i].sel) first = i;
    if (k == KEY_DEL) {
        ctx_begin(DESK_DIR);
        for (int i = 0; i < nitems; i++)
            if (items[i].sel && items[i].file) ctx_add(items[i].path, items[i].dir);
        ask_delete();
    } else if ((k == '\n' || k == '\r') && first >= 0) {
        open_item(&items[first]);
    } else if (k == KEY_UP || k == KEY_DOWN) {
        int next = first < 0 ? 0 : first + (k == KEY_UP ? -1 : 1);
        if (next >= 0 && next < nitems) select_only(next);
    }
}
