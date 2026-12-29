/* XFW - Xeno File Viewer (KERNEL/XPROGS/NEEDED: "Xeno File Viewer")
 *
 * Pages through a text file on the local console:
 *   space / PgDn / j / Down   next page (j/Down: next line)
 *   b     / PgUp / k / Up     previous page (k/Up: previous line)
 *   g / Home                  top, G / End  bottom
 *   q / Esc / Ctrl+C          quit
 *
 * stdout (fd 1) is the console, stdin (fd 0) is the local keyboard. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include "../XKEYS.H"

#define XFW_MAX (1024 * 1024)

static char  *g_buf;
static long   g_len;
static char **g_lines;
static int    g_nlines;
static int    g_top;
static char   g_name[128];

static void die(const char *msg, const char *arg) {
    printf("xfw: %s%s%s\n", msg, arg ? " " : "", arg ? arg : "");
    exit(1);
}

static void load(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) die("cannot open", path);

    long sz = lseek(fd, 0, SEEK_END);
    if (sz < 0) sz = 0;
    lseek(fd, 0, SEEK_SET);
    if (sz > XFW_MAX) { close(fd); die("larger than 1 MB:", path); }

    g_buf = malloc((size_t)sz + 1);
    if (!g_buf) { close(fd); die("out of memory", NULL); }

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

/* split the buffer in place: every '\n' becomes '\0' and starts the
 * next line, a trailing '\r' is dropped */
static void split_lines(void) {
    int n = 1;
    for (long i = 0; i < g_len; i++) if (g_buf[i] == '\n') n++;
    g_lines = malloc(sizeof(char *) * (size_t)n);
    if (!g_lines) die("out of memory", NULL);

    g_nlines = 0;
    long start = 0;
    for (long i = 0; i <= g_len; i++) {
        if (i == g_len || g_buf[i] == '\n') {
            if (i > start && g_buf[i - 1] == '\r') g_buf[i - 1] = 0;
            g_lines[g_nlines++] = g_buf + start;
            if (i < g_len) g_buf[i] = 0;
            start = i + 1;
        }
    }
    if (g_nlines == 0) g_lines[g_nlines++] = g_buf;
}

static void draw_row(int r, int cols, int line) {
    xcon(XCON_CURSOR, 0, r);
    const char *s = (line >= 0 && line < g_nlines) ? g_lines[line] : "";
    int col = 0;
    while (*s && col < cols - 1) {
        char ch = *s++;
        if (ch == '\r') continue;
        if (ch == '\t') ch = ' ';
        putchar(ch);
        col++;
    }
    xpad(col, cols);
}

static void draw_status(int rows, int cols) {
    xcon(XCON_CURSOR, 0, rows - 1);
    xcon(XCON_FG, 0x0078D4FFu, 0);
    char st[192];
    int from = g_nlines ? g_top + 1 : 0;
    int to = g_top + (rows - 2);
    if (to > g_nlines) to = g_nlines;
    snprintf(st, sizeof st, " XFW %s  %d-%d/%d  [space next  b back  q quit]",
             g_name, from, to, g_nlines);
    int col = 0;
    while (st[col] && col < cols - 1) { putchar(st[col]); col++; }
    xpad(col, cols);
    xcon(XCON_FG, XCON_FG_DEFAULT, 0);
}

int main(int argc, char **argv) {
    if (argc < 2) { printf("usage: xfw <file>\n"); return 1; }

    /* relative names resolve against the root directory: the shell
     * does not pass its cwd to programs */
    const char *path = argv[1];
    char abs[192];
    if (path[0] != '/') {
        int n = 0;
        abs[n++] = '/';
        for (const char *p = path; *p && n < (int)sizeof(abs) - 1; p++)
            abs[n++] = *p;
        abs[n] = 0;
        path = abs;
    }
    for (int i = 0; path[i] && i < (int)sizeof(g_name) - 1; i++)
        g_name[i] = path[i];

    load(path);
    split_lines();

    long scr = xcon(XCON_SIZE, 0, 0);
    int rows = (int)((scr >> 16) & 0xFFFF);
    int cols = (int)(scr & 0xFFFF);
    if (rows < 4 || cols < 8) { printf("xfw: no screen\n"); return 1; }
    int view = rows - 2;               /* text rows, blank, status row */

    xcon(XCON_CLEAR, 0, 0);
    g_top = 0;

    for (;;) {
        for (int r = 0; r < view; r++) draw_row(r, cols, g_top + r);
        draw_status(rows, cols);

        int k = xgetkey();
        if (k < 0) break;              /* input closed */

        int max_top = g_nlines - view;
        if (max_top < 0) max_top = 0;

        switch (k) {
        case 'q': case 'Q': case 0x03: case XK_ESC:
            goto done;
        case ' ': case XK_PGDN: g_top += view;  break;
        case 'j': case 'J': case XK_DOWN: g_top += 1;      break;
        case 'b': case 'B': case XK_PGUP: g_top -= view;   break;
        case 'k': case 'K': case XK_UP:   g_top -= 1;      break;
        case 'g': case XK_HOME: g_top = 0; break;
        case 'G': case XK_END: g_top = max_top; break;
        default: break;
        }
        if (g_top > max_top) g_top = max_top;
        if (g_top < 0) g_top = 0;
    }

done:
    xcon(XCON_CURSOR, 0, rows - 1);
    printf("xfw: %d lines\n", g_nlines);
    return 0;
}
