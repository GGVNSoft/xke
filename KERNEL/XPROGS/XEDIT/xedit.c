/* XEDIT - Xeno EDITor (KERNEL/XPROGS/NEEDED: "аналог nano")
 *
 * Single-buffer editor on the local console:
 *   arrows / Home / End / PgUp / PgDn   move the cursor
 *   printable keys, Enter, Tab          insert
 *   Backspace, Del                      delete
 *   Ctrl+S                              save
 *   Ctrl+X / Ctrl+C                     exit (twice when modified)
 *
 * stdout (fd 1) is the console, stdin (fd 0) is the local keyboard.
 * Only the rows that actually changed are repainted: a full redraw on
 * every keystroke would crawl at serial line speed. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include "../XKEYS.H"

#define XED_MAX (512 * 1024)

static char *g_buf;
static long  g_len, g_cap;
static long  g_pos;           /* cursor offset in the buffer          */
static int   g_top;           /* first visible line                   */
static long  g_hoff;          /* first visible column (long lines)    */
static int   g_dirty;
static int   g_want_exit;     /* 1 = ^X pressed once, 2 = leave       */
static const char *g_flash;   /* one-shot status word ("saved", ...)  */
static char  g_path[192];
static int   g_rows, g_cols, g_view;

/* ---- line bookkeeping ------------------------------------------------ */

static int line_count(void) {
    int n = 1;
    for (long i = 0; i < g_len; i++) if (g_buf[i] == '\n') n++;
    return n;
}

static int line_of(long pos) {
    int l = 0;
    for (long i = 0; i < pos && i < g_len; i++) if (g_buf[i] == '\n') l++;
    return l;
}

static long line_start(int line) {
    long i = 0;
    int l = 0;
    while (i < g_len && l < line) { if (g_buf[i] == '\n') l++; i++; }
    return i;
}

static long line_end(int line) {
    long i = line_start(line);
    while (i < g_len && g_buf[i] != '\n') i++;
    return i;
}

/* ---- buffer editing -------------------------------------------------- */

static int grow(void) {
    long ncap = g_cap ? g_cap * 2 : 8192;
    char *nb = realloc(g_buf, (size_t)ncap);
    if (!nb) return -1;
    g_buf = nb;
    g_cap = ncap;
    return 0;
}

static void insert_byte(char c) {
    if (g_len + 1 >= g_cap && grow() != 0) return;
    memmove(g_buf + g_pos + 1, g_buf + g_pos, (size_t)(g_len - g_pos));
    g_buf[g_pos] = c;
    g_len++;
    g_pos++;
    g_dirty = 1;
}

static void delete_at(long p) {
    if (p < 0 || p >= g_len) return;
    memmove(g_buf + p, g_buf + p + 1, (size_t)(g_len - p - 1));
    g_len--;
    g_dirty = 1;
}

static int save(void) {
    int fd = open(g_path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return -1;
    long off = 0;
    while (off < g_len) {
        long k = write(fd, g_buf + off, (size_t)(g_len - off));
        if (k <= 0) { close(fd); return -1; }
        off += k;
    }
    close(fd);
    return 0;
}

static void load(void) {
    int fd = open(g_path, O_RDONLY);
    if (fd < 0) {                      /* new file */
        g_cap = 8192;
        g_buf = malloc((size_t)g_cap);
        if (!g_buf) { printf("xedit: out of memory\n"); exit(1); }
        g_len = 0;
        g_buf[0] = 0;
        return;
    }
    long sz = lseek(fd, 0, SEEK_END);
    if (sz < 0) sz = 0;
    lseek(fd, 0, SEEK_SET);
    if (sz > XED_MAX) {
        close(fd);
        printf("xedit: file larger than 512 KB\n");
        exit(1);
    }
    g_cap = sz + 8192;
    g_buf = malloc((size_t)g_cap);
    if (!g_buf) { close(fd); printf("xedit: out of memory\n"); exit(1); }
    long got = 0;
    while (got < sz) {
        long k = read(fd, g_buf + got, (size_t)(sz - got));
        if (k <= 0) break;
        got += k;
    }
    close(fd);
    g_len = got;
    g_buf[g_len] = 0;
}

/* ---- screen ---------------------------------------------------------- */

static void ensure_visible(void) {
    int l = line_of(g_pos);
    if (l < g_top) g_top = l;
    if (l >= g_top + g_view) g_top = l - g_view + 1;
    if (g_top < 0) g_top = 0;

    long col = g_pos - line_start(l);
    if (col < g_hoff) g_hoff = col;
    if (g_cols > 3 && col >= g_hoff + g_cols - 2)
        g_hoff = col - (g_cols - 3);
    if (g_hoff < 0) g_hoff = 0;
}

static void draw_row(int r, int line, int cur_line) {
    xcon(XCON_CURSOR, 0, r);
    int show = (line == cur_line);
    long s0 = line_start(line);
    long e = line_end(line);
    long s = s0 + g_hoff;
    if (s > e) s = e;
    long cs = show ? (g_pos - s0 - g_hoff) : -1;

    int col = 0;
    long i = s;
    int flipped = 0;
    while (i < e && col < g_cols - 1) {
        char ch = g_buf[i];
        if (ch == '\r') { i++; continue; }
        if (ch == '\t') ch = ' ';
        if (col == cs) {                 /* reverse-video cursor cell */
            xcolor(XCON_BG_DEFAULT, XCON_FG_DEFAULT);
            flipped = 1;
        }
        putchar(ch);
        if (flipped) {
            xcolor(XCON_FG_DEFAULT, XCON_BG_DEFAULT);
            flipped = 0;
        }
        col++;
        i++;
    }
    if (show && col == cs && col < g_cols - 1) {   /* cursor past EOL */
        xcolor(XCON_BG_DEFAULT, XCON_FG_DEFAULT);
        putchar(' ');
        xcolor(XCON_FG_DEFAULT, XCON_BG_DEFAULT);
        col++;
    }
    xpad(col, g_cols);
}

static void draw_status(void) {
    xcon(XCON_CURSOR, 0, g_rows - 1);
    char st[240];
    if (g_want_exit) {
        snprintf(st, sizeof st,
                 " XEDIT %s  unsaved changes: ^X again to discard,"
                 " any other key cancels", g_path);
    } else if (g_flash) {
        snprintf(st, sizeof st, " XEDIT %s  %s", g_path, g_flash);
    } else {
        int ln = line_of(g_pos);
        int cl = (int)(g_pos - line_start(ln));
        snprintf(st, sizeof st, " XEDIT %s%s  Ln %d Col %d  ^S save  ^X exit",
                 g_path, g_dirty ? " *" : "", ln + 1, cl + 1);
    }
    xcon(XCON_FG, 0x0078D4FFu, 0);
    int col = 0;
    while (st[col] && col < g_cols - 1) { putchar(st[col]); col++; }
    xpad(col, g_cols);
    xcon(XCON_FG, XCON_FG_DEFAULT, 0);
}

static void render_all(void) {
    int cur = line_of(g_pos);
    for (int r = 0; r < g_view; r++) draw_row(r, g_top + r, cur);
    draw_status();
}

static void render_from(int from) {
    int cur = line_of(g_pos);
    if (from < 0) from = 0;
    for (int r = from; r < g_view; r++) draw_row(r, g_top + r, cur);
    draw_status();
}

/* ---- keys ------------------------------------------------------------ */

static void move_line(int target) {
    int last = line_count() - 1;
    if (target < 0) target = 0;
    if (target > last) target = last;
    long s = line_start(target);
    long e = line_end(target);
    int cl = line_of(g_pos);
    long col = g_pos - line_start(cl);
    long len = e - s;
    g_pos = s + (col < len ? col : len);
}

/* returns: -1 quit, 0 cursor only, 1 line content, 2 line structure */
static int handle_key(int k) {
    if (g_want_exit && k != 0x18 && k != 0x03)
        g_want_exit = 0;                /* the warning was cancelled */

    switch (k) {
    case XK_LEFT:  if (g_pos > 0) g_pos--; return 0;
    case XK_RIGHT: if (g_pos < g_len) g_pos++; return 0;
    case XK_HOME:  g_pos = line_start(line_of(g_pos)); return 0;
    case XK_END:   g_pos = line_end(line_of(g_pos)); return 0;
    case XK_UP:    move_line(line_of(g_pos) - 1); return 0;
    case XK_DOWN:  move_line(line_of(g_pos) + 1); return 0;
    case XK_PGUP:  move_line(line_of(g_pos) - g_view); return 0;
    case XK_PGDN:  move_line(line_of(g_pos) + g_view); return 0;

    case '\n':
        insert_byte('\n');
        return 2;
    case '\b':
        if (g_pos == 0) return 0;
        g_pos--;
        if (g_buf[g_pos] == '\n') { delete_at(g_pos); return 2; }
        delete_at(g_pos);
        return 1;
    case XK_DEL:
        if (g_pos >= g_len) return 0;
        if (g_buf[g_pos] == '\n') { delete_at(g_pos); return 2; }
        delete_at(g_pos);
        return 1;

    case 0x13:                          /* Ctrl+S: save */
        if (save() == 0) { g_dirty = 0; g_flash = "saved"; }
        else g_flash = "save failed";
        return 0;
    case 0x18:                          /* Ctrl+X: exit */
    case 0x03:                          /* Ctrl+C: exit */
        if (g_dirty && !g_want_exit) { g_want_exit = 1; return 0; }
        g_want_exit = 2;
        return -1;

    default:
        if (k == 0x09 || (k >= 32 && k < 127)) {
            insert_byte(k == 0x09 ? '\t' : (char)k);
            return 1;
        }
        return 0;                       /* unknown key: status only */
    }
}

int main(int argc, char **argv) {
    if (argc < 2) { printf("usage: xedit <file>\n"); return 1; }

    /* relative names resolve against the root directory: the shell
     * does not pass its cwd to programs */
    const char *path = argv[1];
    if (path[0] != '/') {
        int n = 0;
        g_path[n++] = '/';
        for (const char *p = path; *p && n < (int)sizeof(g_path) - 1; p++)
            g_path[n++] = *p;
        g_path[n] = 0;
    } else {
        int i = 0;
        for (; path[i] && i < (int)sizeof(g_path) - 1; i++) g_path[i] = path[i];
        g_path[i] = 0;
    }

    load();

    long scr = xcon(XCON_SIZE, 0, 0);
    g_rows = (int)((scr >> 16) & 0xFFFF);
    g_cols = (int)(scr & 0xFFFF);
    if (g_rows < 4 || g_cols < 8) { printf("xedit: no screen\n"); return 1; }
    g_view = g_rows - 1;                /* status occupies the last row */

    xcon(XCON_CLEAR, 0, 0);
    ensure_visible();
    render_all();                     /* the first screen before any key */

    for (;;) {
        int old_line = line_of(g_pos);
        int old_top = g_top;
        long old_hoff = g_hoff;

        int k = xgetkey();
        if (k < 0) break;               /* input closed: leave */
        g_flash = NULL;

        int mode = handle_key(k);
        if (g_want_exit == 2) break;

        ensure_visible();
        int new_line = line_of(g_pos);
        int r_old = old_line - old_top;
        int r_new = new_line - g_top;

        if (g_top != old_top || g_hoff != old_hoff) mode = 3;

        if (mode < 0) break;
        if (mode == 3) {
            render_all();
        } else if (mode == 2) {
            render_from(r_old < r_new ? r_old : r_new);
        } else if (mode == 1) {
            if (r_new >= 0 && r_new < g_view) draw_row(r_new, new_line, new_line);
            draw_status();
        } else {
            if (r_old == r_new) {
                if (r_new >= 0 && r_new < g_view)
                    draw_row(r_new, new_line, new_line);
            } else {
                if (r_old >= 0 && r_old < g_view)
                    draw_row(r_old, old_line, new_line);
                if (r_new >= 0 && r_new < g_view)
                    draw_row(r_new, new_line, new_line);
            }
            draw_status();
        }
    }

    /* hand a clean line to the shell prompt */
    xcon(XCON_CURSOR, 0, g_rows - 1);
    printf("xedit: %d lines%s\n", line_count(),
           g_dirty ? " (unsaved changes)" : "");
    return 0;
}
