/* SETTINGS - Xeno settings viewer/editor (KERNEL/XPROGS/NEEDED: "SETTINGS")
 *
 * Reads and writes /SYSX/SETTINGS.INI, a flat key=value file:
 *   settings              show system info and every setting
 *   settings get <key>    print one value
 *   settings set <k> <v>  add or replace a key (rewrites the file)
 *   settings del <key>    remove a key
 *
 * The INI is the first place the OS keeps user preferences; the shell
 * itself has no settings infrastructure yet, so this program owns the
 * file and keeps it human readable (one "key = value" per line, '#'
 * lines are comments and survive a rewrite).
 *
 * stdout (fd 1) is the console, stdin (fd 0) is the local keyboard. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include "../XKEYS.H"

#define SET_MAX   (64 * 1024)
#define INI_PATH  "/SYSX/SETTINGS.INI"

static char *g_buf;              /* whole INI file, NUL terminated      */
static long  g_len;

static void load(void) {
    int fd = open(INI_PATH, O_RDONLY);
    if (fd < 0) { g_buf = NULL; g_len = 0; return; }
    long sz = lseek(fd, 0, SEEK_END);
    if (sz < 0) sz = 0;
    lseek(fd, 0, SEEK_SET);
    if (sz > SET_MAX) { close(fd); printf("settings: INI larger than 64 KB\n"); exit(1); }
    g_buf = malloc((size_t)sz + 1);
    if (!g_buf) { close(fd); printf("settings: out of memory\n"); exit(1); }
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

static int save(void) {
    int fd = open(INI_PATH, O_WRONLY | O_CREAT | O_TRUNC);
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

/* find "key" at the start of a line; returns the line start, or NULL */
static char *find_key(const char *key) {
    if (!g_buf) return NULL;
    char *p = g_buf;
    size_t klen = strlen(key);
    while (p && *p) {
        char *nl = strchr(p, '\n');
        char *line = p;
        char *eq = strchr(line, '=');
        if (eq && (nl == NULL || eq < nl)) {
            char *ke = eq;
            while (ke > line && (ke[-1] == ' ' || ke[-1] == '\t')) ke--;
            if ((size_t)(ke - line) == klen && strncmp(line, key, klen) == 0)
                return line;
        }
        p = nl ? nl + 1 : NULL;
    }
    return NULL;
}

static void print_value(const char *key) {
    char *line = find_key(key);
    if (!line) { printf("settings: no key %s\n", key); return; }
    char *eq = strchr(line, '=');
    char *v = eq + 1;
    while (*v == ' ' || *v == '\t') v++;
    char *end = strchr(v, '\n');
    int n = end ? (int)(end - v) : (int)strlen(v);
    while (n > 0 && (v[n-1] == ' ' || v[n-1] == '\r')) n--;
    printf("%.*s\n", n, v);
}

static void list_all(void) {
    if (!g_buf || !g_len) { printf("settings: %s is empty\n", INI_PATH); return; }
    char *p = g_buf;
    while (p && *p) {
        char *nl = strchr(p, '\n');
        int n = nl ? (int)(nl - p) : (int)strlen(p);
        if (n > 0 && p[0] != '#') printf("%.*s\n", n, p);
        p = nl ? nl + 1 : NULL;
    }
}

/* replace the value of key, or append "key = value" when missing */
static int set_key(const char *key, const char *val) {
    char *line = find_key(key);
    if (line) {
        char *nl = strchr(line, '\n');
        int head = (int)(line - g_buf);
        int tail = nl ? (int)(nl - g_buf) : (int)g_len;   /* keep '\n' */
        char repl[512];
        int r = snprintf(repl, sizeof repl, "%s = %s", key, val);
        if (r < 0 || r >= (int)sizeof repl) return -1;
        int old = tail - head;
        long nlen = g_len - old + r;
        if (nlen + 1 > SET_MAX) return -1;
        char *nb = malloc((size_t)nlen + 1);
        if (!nb) return -1;
        memcpy(nb, g_buf, (size_t)head);
        memcpy(nb + head, repl, (size_t)r);
        memcpy(nb + head + r, g_buf + tail, (size_t)(g_len - tail));
        nb[nlen] = 0;
        free(g_buf);
        g_buf = nb;
        g_len = nlen;
        return 0;
    }
    /* append a new line */
    long add = (long)strlen(key) + (long)strlen(val) + 8;
    long nlen = g_len + add;
    if (nlen + 1 > SET_MAX) return -1;
    char *nb = realloc(g_buf, (size_t)nlen + 1);
    if (!nb) return -1;
    g_buf = nb;
    long o = g_len;
    if (o > 0 && g_buf[o - 1] != '\n') g_buf[o++] = '\n';
    o += snprintf(g_buf + o, (size_t)(nlen - o + 1), "%s = %s\n", key, val);
    g_len = o;
    g_buf[g_len] = 0;
    return 0;
}

static int del_key(const char *key) {
    char *line = find_key(key);
    if (!line) return -1;
    char *nl = strchr(line, '\n');
    int head = (int)(line - g_buf);
    int tail = nl ? (int)(nl - g_buf) + 1 : (int)g_len;
    memmove(g_buf + head, g_buf + tail, (size_t)(g_len - tail));
    g_len -= (tail - head);
    g_buf[g_len] = 0;
    return 0;
}

/* system info the kernel exposes to programs: cell grid via syscall 103 */
static void show_info(void) {
    long scr = xcon(XCON_SIZE, 0, 0);
    int rows = (int)((scr >> 16) & 0xFFFF);
    int cols = (int)(scr & 0xFFFF);
    printf("screen    : %d cols x %d rows\n", cols, rows);
    printf("settings  : %s\n", INI_PATH);
}

int main(int argc, char **argv) {
    load();

    const char *cmd = (argc > 1) ? argv[1] : "";

    if (cmd[0] == 0) {
        show_info();
        printf("---- settings ----\n");
        list_all();
        return 0;
    }
    if (strcmp(cmd, "list") == 0) { list_all(); return 0; }
    if (strcmp(cmd, "get") == 0) {
        if (argc < 3) { printf("usage: settings get <key>\n"); return 1; }
        print_value(argv[2]);
        return 0;
    }
    if (strcmp(cmd, "set") == 0) {
        if (argc < 4) { printf("usage: settings set <key> <value>\n"); return 1; }
        if (set_key(argv[2], argv[3]) != 0) { printf("settings: set failed\n"); return 1; }
        if (save() != 0) { printf("settings: save failed\n"); return 1; }
        printf("settings: %s = %s\n", argv[2], argv[3]);
        return 0;
    }
    if (strcmp(cmd, "del") == 0) {
        if (argc < 3) { printf("usage: settings del <key>\n"); return 1; }
        if (del_key(argv[2]) != 0) { printf("settings: no key %s\n", argv[2]); return 1; }
        if (save() != 0) { printf("settings: save failed\n"); return 1; }
        printf("settings: removed %s\n", argv[2]);
        return 0;
    }
    printf("usage: settings [get|set|del|list] [key value]\n");
    return 1;
}
