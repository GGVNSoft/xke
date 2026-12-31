/* INVOKER.C - the Xeno package manager (format documented in INVOKER.H).
 *
 * Everything here runs in the kernel on purpose: the packages are ring 3
 * ELF programs with no socket syscall, so the download has to be done by
 * the side that already owns the TCP stack.  The work is the same as a
 * userspace manager would do - fetch the index, check the SHA-256 of the
 * archive, unpack it onto the volume, remember what was written - and
 * every long step repaints a progress bar so a slow link is visible.
 *
 * Memory: the index, the archive and each unpacked member are malloc'ed
 * and released as soon as they are on disk.  Nothing is kept in .bss
 * beyond the 40 byte password scratch, because the image has to stay
 * under 256 KB. */
#include "INVOKER.H"
#include "CONSOLE.H"
#include "FAT32.H"
#include "HTTP.H"
#include "NET.H"
#include "SHA256.H"
#include "STDIO.H"
#include "STDLIB.H"
#include "STRING.H"
#include "ZIP.H"

#define REPO_DEFAULT "https://pak.gvnsoftware.netcraze.pro"
#define PKG_DIR      "/SYSX/PKGS"
#define INI_PATH     "/SYSX/SETTINGS.INI"
#define INDEX_MAX    (16 * 1024)
#define MAN_MAX      4096
#define BAR_WIDTH    32
#define LIST_ROWS    12

/* ---------------------------------------------------------------- small */

static void scopy(char *dst, u32 cap, const char *src) {
    u32 i = 0;
    if (!cap) return;
    for (; src && src[i] && i + 1 < cap; i++) dst[i] = src[i];
    dst[i] = 0;
}

/* case insensitive compare, ASCII only (package names are lower case) */
static int ieq(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
        if (x != y) return 0;
    }
    return *a == *b;
}

/* next space separated token, NUL terminated in place */
static char *next_tok(char **cur) {
    char *p = *cur;
    while (*p == ' ' || *p == '\t' || *p == '\r') p++;
    if (!*p) { *cur = p; return 0; }
    char *s = p;
    while (*p && *p != ' ' && *p != '\t' && *p != '\r') p++;
    if (*p) { *p++ = 0; }
    *cur = p;
    return s;
}

/* ------------------------------------------------------------ progress */

typedef struct {
    u32 total;
    int pct;                    /* last drawn value, -1 before the first */
} prog_t;

static void prog_init(prog_t *p, u32 total) {
    p->total = total;
    p->pct = -1;
}

static void prog_draw(prog_t *p, u32 done) {
    u32 pct = 100;
    if (p->total) {
        pct = (u32)(((u64)done * 100u) / p->total);
        if (pct > 100) pct = 100;
    }
    if ((int)pct == p->pct) return;                 /* nothing changed */
    p->pct = (int)pct;

    int fill = (int)((pct * (u32)BAR_WIDTH) / 100u);
    char line[BAR_WIDTH + 24];
    int k = 0;
    line[k++] = '\r';
    line[k++] = '[';
    for (int i = 0; i < BAR_WIDTH; i++) line[k++] = (i < fill) ? '#' : '-';
    line[k++] = ']';
    line[k++] = ' ';
    line[k++] = (char)('0' + (pct / 100) % 10);
    line[k++] = (char)('0' + (pct / 10) % 10);
    line[k++] = (char)('0' + (pct % 10));
    line[k++] = '%';
    line[k++] = ' ';                               /* erase leftovers     */
    line[k++] = ' ';
    line[k] = 0;
    console_puts(line);
}

static void prog_done(prog_t *p) {
    prog_draw(p, p->total);                        /* force the last tick */
    console_putc('\n');
}

/* http_get_url_cb() reports raw bytes, which is what a bar wants */
static void dl_progress(u32 got, u32 cap, void *ctx) {
    (void)cap;
    prog_draw((prog_t *)ctx, got);
}

/* ------------------------------------------------------------- settings */

/* read one key from /SYSX/SETTINGS.INI ("key = value", '#' comments) */
static int ini_get(const char *key, char *out, u32 cap) {
    FAT32_DIRENT d;
    if (!fat32_mounted() || fat32_stat(INI_PATH, &d) != 0 || d.is_dir)
        return -1;
    if (d.size == 0 || d.size > 32 * 1024) return -1;

    char *buf = (char *)malloc((u64)d.size + 1);
    if (!buf) return -1;
    u32 got = 0;
    if (fat32_read_file(INI_PATH, (u8 *)buf, d.size, &got) != 0) {
        free(buf);
        return -1;
    }
    buf[got] = 0;

    int rc = -1;
    u32 klen = (u32)strlen(key);
    char *line = buf;
    while (*line) {
        char *e = line;
        while (*e && *e != '\n') e++;
        char save = *e;
        *e = 0;

        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p && *p != '#' && *p != ';' && strncmp(p, key, klen) == 0) {
            char *q = p + klen;
            while (*q == ' ' || *q == '\t') q++;
            if (*q == '=') {
                q++;
                while (*q == ' ' || *q == '\t') q++;
                char *end = q + strlen(q);
                while (end > q && (end[-1] == ' ' || end[-1] == '\t' ||
                                   end[-1] == '\r'))
                    end--;
                *end = 0;
                scopy(out, cap, q);
                rc = 0;
                break;
            }
        }
        if (!save) break;
        line = e + 1;
    }
    free(buf);
    return rc;
}

const char *invoker_repo(void) {
    static char repo[160];
    char val[160];
    scopy(repo, sizeof repo, REPO_DEFAULT);
    /* re-read on every call so `settings set repo ...` takes effect at once */
    if (ini_get("repo", val, sizeof val) == 0 && val[0]) {
        /* an URL has no spaces, the first token is the whole value */
        char *cur = val;
        char *tok = next_tok(&cur);
        if (tok) scopy(repo, sizeof repo, tok);
    }
    return repo;
}

/* --------------------------------------------------------------- index */

typedef struct {
    char name[24];
    char version[16];
    u32  size;
    char sha[65];
    char file[96];
    char desc[56];
} pkg_t;

static int index_parse(char *text, pkg_t *out, int max) {
    int n = 0;
    char *line = text;
    while (*line && n < max) {
        char *e = line;
        while (*e && *e != '\n') e++;
        char save = *e;
        *e = 0;

        char *cur = line;
        char *name = next_tok(&cur);
        if (name && *name != '#') {
            char *ver = next_tok(&cur);
            char *sz = next_tok(&cur);
            char *sha = next_tok(&cur);
            char *fil = next_tok(&cur);
            if (ver && sz && sha && fil) {
                pkg_t *p = &out[n];
                scopy(p->name, sizeof p->name, name);
                scopy(p->version, sizeof p->version, ver);
                p->size = (u32)strtoul(sz, 0, 10);
                scopy(p->sha, sizeof p->sha, sha);
                scopy(p->file, sizeof p->file, fil);
                while (*cur == ' ' || *cur == '\t') cur++;
                scopy(p->desc, sizeof p->desc, cur);
                n++;
            }
        }
        if (!save) break;
        line = e + 1;
    }
    return n;
}

/* fetch index.txt; caller frees the array */
static pkg_t *index_fetch(int *count) {
    *count = 0;
    if (!net_present()) {
        console_puts("invoker: no network device\n");
        return 0;
    }
    char url[320];
    snprintf(url, sizeof url, "%s/index.txt", invoker_repo());

    char *buf = (char *)malloc(INDEX_MAX);
    if (!buf) { console_puts("invoker: out of memory\n"); return 0; }

    console_printf("index: %s\n", url);
    int n = http_get_url(url, (u8 *)buf, INDEX_MAX, 1);
    if (n < 0) {
        console_printf("invoker: cannot fetch the index (%d)\n", n);
        free(buf);
        return 0;
    }
    if (n >= INDEX_MAX - 1) console_puts("invoker: index may be truncated\n");
    buf[n] = 0;

    pkg_t *list = (pkg_t *)malloc(sizeof(pkg_t) * INVOKER_MAX_PKGS);
    if (!list) { console_puts("invoker: out of memory\n"); free(buf); return 0; }

    *count = index_parse(buf, list, INVOKER_MAX_PKGS);
    free(buf);
    if (*count == 0) console_puts("invoker: the index has no packages\n");
    return list;
}

static int pkg_find(const pkg_t *list, int count, const char *name) {
    for (int i = 0; i < count; i++)
        if (ieq(list[i].name, name)) return i;
    return -1;
}

/* ------------------------------------------------------------- download */

static u8 *pkg_fetch(const pkg_t *p, u32 *out_len) {
    char url[320];
    snprintf(url, sizeof url, "%s/%s", invoker_repo(), p->file);

    u32 cap = p->size + 4096;               /* slack for the HTTP headers */
    u8 *buf = (u8 *)malloc(cap);
    if (!buf) { console_puts("invoker: out of memory\n"); return 0; }

    console_printf("downloading %s (%u B)\n", p->file, p->size);
    prog_t bar;
    prog_init(&bar, cap - 1);
    int n = http_get_url_cb(url, buf, cap, 1, dl_progress, &bar);
    prog_done(&bar);

    if (n < 0) {
        console_printf("invoker: download failed (%d)\n", n);
        free(buf);
        return 0;
    }
    if ((u32)n != p->size) {
        console_printf("invoker: size mismatch (%d != %u)\n", n, p->size);
        free(buf);
        return 0;
    }
    *out_len = (u32)n;
    return buf;
}

static int pkg_verify(const pkg_t *p, const u8 *data, u32 len) {
    if (!p->sha[0] || strcmp(p->sha, "-") == 0) return 0;   /* unchecked */
    u8 dig[32];
    char hex[65];
    sha256(data, len, dig);
    sha256_hex(dig, hex);
    if (!ieq(hex, p->sha)) {
        console_printf("invoker: sha256 mismatch for %s\n", p->name);
        console_printf("  want %s\n  got  %s\n", p->sha, hex);
        return -1;
    }
    console_puts("sha256: ok\n");
    return 0;
}

/* -------------------------------------------------------------- unpack */

/* turn an archive member name into an absolute path under destdir */
static int build_path(const char *destdir, const char *name, char *out,
                      u32 cap) {
    char norm[FAT32_MAX_PATH];
    u32 k = 0;
    for (const char *p = name; *p && k + 1 < sizeof(norm); p++)
        norm[k++] = (*p == '\\') ? '/' : *p;       /* some zips use '\'  */
    norm[k] = 0;
    if (!k) return -1;

    /* never write outside the destination */
    for (u32 i = 0; i + 1 < k; i++) {
        if (norm[i] != '.' || norm[i + 1] != '.') continue;
        if (i != 0 && norm[i - 1] != '/') continue;
        char after = (i + 2 < k) ? norm[i + 2] : 0;
        if (after && after != '/') continue;       /* "..x" is a name    */
        return -1;
    }

    char base[FAT32_MAX_PATH];
    scopy(base, sizeof base, destdir ? destdir : "");
    u32 bl = (u32)strlen(base);
    while (bl && base[bl - 1] == '/') base[--bl] = 0;

    const char *src = (norm[0] == '/') ? norm + 1 : norm;
    u32 need = bl + 1 + (u32)strlen(src);
    if (need + 1 > cap) return -1;

    u32 n = 0;
    for (u32 i = 0; i < bl; i++) out[n++] = base[i];
    out[n++] = '/';
    for (u32 i = 0; src[i]; i++) out[n++] = src[i];
    out[n] = 0;
    return 0;
}

static int man_add(char *buf, u32 cap, u32 *len, const char *path) {
    u32 n = (u32)strlen(path);
    if (*len + n + 2 > cap) return -1;
    memcpy(buf + *len, path, n);
    *len += n;
    buf[(*len)++] = '\n';
    buf[*len] = 0;
    return 0;
}

/* record a directory in the manifest (with the trailing slash that tells
 * `invoker -r` to rmdir it instead of unlinking it)                 */
static int man_add_dir(char *buf, u32 cap, u32 *len, const char *path) {
    char tmp[FAT32_MAX_PATH];
    scopy(tmp, sizeof tmp, path);
    u32 l = (u32)strlen(tmp);
    if (l + 2 > sizeof tmp) return -1;
    tmp[l] = '/';
    tmp[l + 1] = 0;
    return man_add(buf, cap, len, tmp);
}

/* mkdir every directory above the file name (missing ones are fine);
 * each one goes into the manifest so a later remove can empty it    */
static void ensure_parents(char *path, char *man, u32 mansz, u32 *manlen) {
    for (char *q = path + 1; *q; q++) {
        if (*q == '/') {
            char save = *q;
            *q = 0;
            (void)fat32_mkdir(path);
            *q = save;
            if (man && manlen) (void)man_add_dir(man, mansz, manlen, path);
        }
    }
}

/* the password of an encrypted member, asked for the first time it is
 * needed and kept for the rest of the archive                       */
static char g_password[40];
static int  g_have_password;

static const char *ask_password(void) {
    console_puts("password: ");
    int n = 0;
    for (;;) {
        int c = console_getc();
        if (c == '\r' || c == '\n') break;
        if (c == 8 || c == 127) {
            if (n > 0) { n--; console_puts("\b \b"); }
            continue;
        }
        if (c == 27) {                      /* swallow ESC [ x or ESC O x */
            int d = console_getc();
            if (d == '[' || d == 'O') (void)console_getc();
            continue;
        }
        if (c >= 32 && c < 127 && n < (int)sizeof(g_password) - 1) {
            g_password[n++] = (char)c;
            console_putc('*');
        }
    }
    g_password[n] = 0;
    console_putc('\n');
    g_have_password = 1;
    return g_password;
}

/* unpack every member of `data` onto the volume; when `manifest` is set
 * each written path is appended to it so the package can be removed  */
static int unzip_all(const u8 *data, u32 len, const char *destdir,
                     char *manifest, u32 mansz, u32 *manlen,
                     const char *label) {
    zip_t z;
    if (zip_open(&z, data, len) != 0) {
        console_puts("invoker: not a ZIP archive\n");
        return -1;
    }
    int count = zip_count(&z);
    u32 total = 0;
    for (int i = 0; i < count; i++) {
        zip_entry_t e;
        if (zip_get(&z, i, &e) != 0) {
            console_puts("invoker: broken central directory\n");
            return -1;
        }
        total += e.uncomp_size;
    }

    console_printf("unpacking %s (%d entries)\n", label, count);
    prog_t bar;
    prog_init(&bar, total);
    u32 done = 0;
    int files = 0;

    for (int i = 0; i < count; i++) {
        zip_entry_t e;
        if (zip_get(&z, i, &e) != 0) { prog_done(&bar); return -1; }

        char path[FAT32_MAX_PATH];
        if (build_path(destdir, e.name, path, sizeof path) != 0) {
            console_printf("invoker: unsafe path in archive: %s\n", e.name);
            prog_done(&bar);
            return -1;
        }

        u32 nlen = (u32)strlen(e.name);
        if (nlen && e.name[nlen - 1] == '/') {      /* directory member  */
            path[strlen(path) - 1] = 0;
            if (path[0]) {
                (void)fat32_mkdir(path);
                if (manifest && manlen)
                    (void)man_add_dir(manifest, mansz, manlen, path);
            }
            continue;
        }

        ensure_parents(path, manifest, mansz, manlen);

        u8 *dst = (u8 *)malloc((u64)e.uncomp_size + 1);
        if (!dst) {
            console_puts("invoker: out of memory\n");
            prog_done(&bar);
            return -1;
        }
        u32 got = 0;
        const char *pw = 0;
        if (e.flags & ZIP_FLAG_ENCRYPTED) {
            if (!g_have_password) ask_password();
            pw = g_password;
        }
        int rc = zip_extract(&z, i, pw, dst, (u32)e.uncomp_size + 1, &got);
        if (rc != 0 && (e.flags & ZIP_FLAG_ENCRYPTED)) {
            pw = ask_password();                    /* wrong one, retry  */
            rc = zip_extract(&z, i, pw, dst, (u32)e.uncomp_size + 1, &got);
        }
        if (rc != 0) {
            console_printf("invoker: %s: unpack failed (%d)\n", e.name, rc);
            free(dst);
            prog_done(&bar);
            return -1;
        }
        if (fat32_write_file(path, dst, got) != 0) {
            console_printf("invoker: cannot write %s\n", path);
            free(dst);
            prog_done(&bar);
            return -1;
        }
        free(dst);

        if (manifest && manlen) man_add(manifest, mansz, manlen, path);
        files++;
        done += e.uncomp_size;
        prog_draw(&bar, done);
    }
    prog_done(&bar);
    console_printf("%d file(s) unpacked\n", files);
    return 0;
}

/* ------------------------------------------------------------ manifest */

static void manifest_path(char *out, u32 cap, const char *name) {
    u32 n = 0;
    for (const char *p = PKG_DIR; *p && n + 1 < cap; p++) out[n++] = *p;
    out[n++] = '/';
    for (const char *p = name; *p && n + 1 < cap; p++) {
        char c = *p;
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        out[n++] = c;
    }
    for (const char *p = ".LST"; *p && n + 1 < cap; p++) out[n++] = *p;
    out[n] = 0;
}

/* read a manifest and split it into lines in place */
static int manifest_read(const char *path, char **buf_out, char **lines,
                         int max_lines) {
    FAT32_DIRENT d;
    if (fat32_stat(path, &d) != 0 || d.is_dir) return -1;
    char *buf = (char *)malloc((u64)d.size + 1);
    if (!buf) return -1;
    u32 got = 0;
    if (fat32_read_file(path, (u8 *)buf, d.size, &got) != 0) {
        free(buf);
        return -1;
    }
    buf[got] = 0;
    *buf_out = buf;

    int n = 0;
    char *p = buf;
    while (*p && n < max_lines) {
        char *e = p;
        while (*e && *e != '\n') e++;
        char save = *e;
        *e = 0;
        if (*p && *p != '#') lines[n++] = p;
        if (!save) break;
        p = e + 1;
    }
    return n;
}

/* ----------------------------------------------------------- operations */

static int install_pkg(const pkg_t *p) {
    u32 len = 0;
    u8 *data = pkg_fetch(p, &len);
    if (!data) return -1;

    int rc = pkg_verify(p, data, len);
    if (rc == 0) {
        char *man = (char *)malloc(MAN_MAX);
        if (!man) {
            console_puts("invoker: out of memory\n");
            rc = -1;
        } else {
            u32 manlen = 0;
            int hdr = snprintf(man, MAN_MAX, "# invoker %s %s\n",
                               p->name, p->version);
            if (hdr > 0) manlen = (u32)hdr;

            console_printf("installing %s %s\n", p->name, p->version);
            rc = unzip_all(data, len, 0, man, MAN_MAX, &manlen, p->name);
            if (rc == 0) {
                char mp[96];
                manifest_path(mp, sizeof mp, p->name);
                (void)fat32_mkdir(PKG_DIR);
                if (fat32_write_file(mp, (const u8 *)man, manlen) != 0) {
                    console_puts("invoker: cannot write the manifest\n");
                    rc = -1;
                } else {
                    console_printf("invoker: %s %s installed\n",
                                   p->name, p->version);
                }
            }
            free(man);
        }
    }
    free(data);
    return rc;
}

int invoker_install(const char *name) {
    if (!fat32_mounted()) {
        console_puts("invoker: mount a filesystem first\n");
        return -1;
    }
    int count = 0;
    pkg_t *list = index_fetch(&count);
    if (!list) return -1;

    int idx = pkg_find(list, count, name);
    if (idx < 0) {
        console_printf("invoker: no such package: %s\n", name);
        console_puts("run `invoker` to see what is available\n");
        free(list);
        return -1;
    }
    int rc = install_pkg(&list[idx]);
    free(list);
    return rc;
}

int invoker_remove(const char *name) {
    if (!fat32_mounted()) {
        console_puts("invoker: mount a filesystem first\n");
        return -1;
    }
    char mp[96];
    manifest_path(mp, sizeof mp, name);
    FAT32_DIRENT d;
    if (fat32_stat(mp, &d) != 0 || d.is_dir) {
        console_printf("invoker: %s is not installed\n", name);
        return -1;
    }

    char *lines[64];
    char *buf = 0;
    int n = manifest_read(mp, &buf, lines, 64);
    if (n < 0 || !buf) {
        console_puts("invoker: cannot read the manifest\n");
        return -1;
    }

    /* the manifest lists directories before the files in them, so walk it
     * backwards to empty every directory again                      */
    for (int i = n - 1; i >= 0; i--) {
        char *path = lines[i];
        u32 l = (u32)strlen(path);
        while (l && (path[l - 1] == '\r' || path[l - 1] == ' ' ||
                     path[l - 1] == '\t'))
            path[--l] = 0;
        if (!l) continue;
        if (path[l - 1] == '/') {
            path[l - 1] = 0;
            if (path[0]) (void)fat32_rmdir(path);
        } else {
            (void)fat32_remove(path);
        }
    }
    (void)fat32_remove(mp);
    free(buf);
    console_printf("invoker: %s removed\n", name);
    return 0;
}

typedef struct {
    char names[INVOKER_MAX_PKGS][48];
    int  n;
} manlist_t;

static void man_collect(const FAT32_DIRENT *e, void *ctx) {
    manlist_t *m = (manlist_t *)ctx;
    if (e->is_dir || m->n >= INVOKER_MAX_PKGS) return;
    u32 l = (u32)strlen(e->name);
    if (l < 5 || l > 47) return;
    if (e->name[l - 4] != '.') return;
    char ext = e->name[l - 3];
    if (ext != 'L' && ext != 'l') return;
    if (e->name[l - 2] != 'S' && e->name[l - 2] != 's') return;
    if (e->name[l - 1] != 'T' && e->name[l - 1] != 't') return;
    scopy(m->names[m->n], 48, e->name);
    m->n++;
}

/* "# invoker <name> <version>" -> installed version */
static int manifest_version(const char *buf, char *name, u32 ncap,
                            char *ver, u32 vcap) {
    if (strncmp(buf, "# invoker ", 10) != 0) return -1;
    char tmp[160];
    scopy(tmp, sizeof tmp, buf + 10);
    char *cur = tmp;
    char *a = next_tok(&cur);
    char *b = next_tok(&cur);
    if (!a || !b) return -1;
    scopy(name, ncap, a);
    scopy(ver, vcap, b);
    return 0;
}

int invoker_update_all(void) {
    if (!fat32_mounted()) {
        console_puts("invoker: mount a filesystem first\n");
        return -1;
    }
    int count = 0;
    pkg_t *list = index_fetch(&count);
    if (!list) return -1;

    manlist_t *ml = (manlist_t *)malloc(sizeof(manlist_t));
    if (!ml) {
        console_puts("invoker: out of memory\n");
        free(list);
        return -1;
    }
    ml->n = 0;
    (void)fat32_list(PKG_DIR, man_collect, ml);

    int updated = 0;
    for (int i = 0; i < ml->n; i++) {
        char mp[96];
        u32 n = 0;
        for (const char *p = PKG_DIR; *p && n + 1 < sizeof(mp); p++) mp[n++] = *p;
        mp[n++] = '/';
        for (const char *p = ml->names[i]; *p && n + 1 < sizeof(mp); p++)
            mp[n++] = *p;
        mp[n] = 0;

        char *buf = 0;
        char *lines[64];
        int nl = manifest_read(mp, &buf, lines, 64);
        if (nl < 0 || !buf) continue;

        char name[24], ver[16];
        if (manifest_version(buf, name, sizeof name, ver, sizeof ver) == 0) {
            int idx = pkg_find(list, count, name);
            if (idx < 0) {
                console_printf("invoker: %s is not in the index any more\n",
                               name);
            } else if (strcmp(ver, list[idx].version) != 0) {
                console_printf("invoker: %s %s -> %s\n", name, ver,
                               list[idx].version);
                if (install_pkg(&list[idx]) == 0) updated++;
            }
        }
        free(buf);
    }
    if (ml->n == 0) console_puts("invoker: nothing is installed\n");
    else console_printf("invoker: %d package(s) updated\n", updated);

    free(ml);
    free(list);
    return updated;
}

/* ----------------------------------------------------------- list view */

static int page_pause(void) {
    console_puts("  -- more: press a key, q to stop --\n");
    int c = console_getc();
    return !(c == 'q' || c == 'Q' || c == 27);
}

void invoker_list(void) {
    int count = 0;
    pkg_t *list = index_fetch(&count);
    if (!list) return;

    console_puts("NAME          VERSION      SIZE  DESCRIPTION\n");
    for (int i = 0; i < count; i++) {
        console_printf("%-14s%-13s%7u  %s\n", list[i].name, list[i].version,
                       list[i].size, list[i].desc);
        if ((i + 1) % LIST_ROWS == 0 && i + 1 < count && !page_pause()) break;
    }
    console_printf("%d package(s) in %s\n", count, invoker_repo());
    free(list);
}

/* -------------------------------------------------------- command line */

static void invoker_usage(void) {
    console_puts("usage:\n");
    console_puts("  invoker                 list available packages\n");
    console_puts("  invoker -i <pkg>        install a package\n");
    console_puts("  invoker -r <pkg>        remove an installed package\n");
    console_puts("  invoker --upall         update every installed package\n");
    console_puts("  invoker -h              this message\n");
}

void invoker_run(const char *args) {
    char buf[256];
    char tok[64];
    scopy(buf, sizeof buf, args ? args : "");

    char *p = buf;
    while (*p == ' ') p++;
    if (!*p) { invoker_list(); return; }

    char *cur = p;
    char *cmd = next_tok(&cur);
    if (!cmd) { invoker_list(); return; }

    scopy(tok, sizeof tok, cmd);
    char *a = next_tok(&cur);

    if (strcmp(tok, "-h") == 0 || strcmp(tok, "--help") == 0) {
        invoker_usage();
    } else if (strcmp(tok, "-i") == 0 || strcmp(tok, "install") == 0) {
        if (!a) { console_puts("invoker: missing package name\n"); return; }
        (void)invoker_install(a);
    } else if (strcmp(tok, "-r") == 0 || strcmp(tok, "remove") == 0) {
        if (!a) { console_puts("invoker: missing package name\n"); return; }
        (void)invoker_remove(a);
    } else if (strcmp(tok, "--upall") == 0 || strcmp(tok, "update") == 0) {
        (void)invoker_update_all();
    } else if (strcmp(tok, "-l") == 0 || strcmp(tok, "list") == 0) {
        invoker_list();
    } else {
        console_printf("invoker: unknown option %s\n", tok);
        invoker_usage();
    }
}

/* ------------------------------------------------------- zip commands */

/* read a whole file from the volume; caller frees it */
static u8 *read_whole_file(const char *path, u32 *out_len) {
    FAT32_DIRENT d;
    if (fat32_stat(path, &d) != 0 || d.is_dir) {
        console_printf("zip: no such file: %s\n", path);
        return 0;
    }
    u8 *buf = (u8 *)malloc((u64)d.size + 1);
    if (!buf) { console_puts("zip: out of memory\n"); return 0; }
    u32 got = 0;
    if (fat32_read_file(path, buf, d.size, &got) != 0) {
        console_puts("zip: read failed\n");
        free(buf);
        return 0;
    }
    buf[got] = 0;
    *out_len = got;
    return buf;
}

void zipcmd_list(const char *archive) {
    if (!fat32_mounted()) {
        console_puts("zip: mount a filesystem first\n");
        return;
    }
    u32 len = 0;
    u8 *data = read_whole_file(archive, &len);
    if (!data) return;

    zip_t z;
    if (zip_open(&z, data, len) != 0) {
        console_puts("zip: not a ZIP archive\n");
        free(data);
        return;
    }
    int count = zip_count(&z);
    console_printf("%s: %d entries\n", archive, count);
    for (int i = 0; i < count; i++) {
        zip_entry_t e;
        if (zip_get(&z, i, &e) != 0) break;
        console_printf("%9u  %c  %s%s\n", e.uncomp_size,
                       (e.method == ZIP_METHOD_DEFLATE) ? 'd' : ' ',
                       e.name, (e.flags & ZIP_FLAG_ENCRYPTED) ? "  [encrypted]" : "");
        if ((i + 1) % LIST_ROWS == 0 && i + 1 < count && !page_pause()) break;
    }
    free(data);
}

void zipcmd_extract(const char *archive, const char *destdir) {
    if (!fat32_mounted()) {
        console_puts("unzip: mount a filesystem first\n");
        return;
    }
    u32 len = 0;
    u8 *data = read_whole_file(archive, &len);
    if (!data) return;

    int rc = unzip_all(data, len, destdir, 0, 0, 0, archive);
    if (rc == 0) console_printf("unzip: done\n");
    free(data);
}
