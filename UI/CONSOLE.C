#include "PIT.H"
#include "CONSOLE.H"
#include "VIDEO.H"
#include "STRING.H"
#include "SERIAL.H"
#include "STDLIB.H"
#include "PS2.H"
#include "XHCI_HID.H"
#include "NET.H"
#include "IO.H"
#include <stdarg.h>
#include "FONT_REGS.H"
#include "FAT32.H"
#include "FCNTL.H"
#include "UNISTD.H"

#define DEFAULT_FG 0x00FFFFFFu
#define DEFAULT_BG 0x00101010u
#define COLOR_GRAY 0x00A0A0A0u

/* Everything printed is kept in RAM as well: the screen scrolls away and
 * the machine has no serial monitor, so the shell can dump this buffer to
 * a file and the medium carried over to another machine to be read there.
 * The buffer sits on the heap, not in .bss: the kernel image has no room
 * left below the VGA aperture (see the 0xA0000 assert in LINKER.ld).  On
 * overflow the oldest quarter is dropped, so the tail - where crashes end
 * up - survives. */
#define LOGCAP_SIZE   (64u * 1024u)
#define LOGCAP_DROP   (LOGCAP_SIZE / 4u)

static char *logcap;
static u32   logcap_len;
static int   logcap_once;
static int   replay_mode = 0;            /* one allocator attempt only: a
                                      * failed malloc must not be retried
                                      * on every character, and printing
                                      * from inside malloc must not
                                      * recurse back into here */

void console_log_char(char c) {
    if (replay_mode) return;
    if (!logcap) {
        if (logcap_once) return;
        logcap_once = 1;
        logcap = (char *)malloc(LOGCAP_SIZE);
        if (!logcap) return;         /* heap full: no capture */
    }
    if (logcap_len >= LOGCAP_SIZE) {
        memmove(logcap, logcap + LOGCAP_DROP, LOGCAP_SIZE - LOGCAP_DROP);
        logcap_len -= LOGCAP_DROP;
    }
    logcap[logcap_len++] = c;
}

const char *console_log_data(void)  { return logcap; }
u32 console_log_size(void)          { return logcap_len; }

static u32 cx, cy;
static u32 fg_color = DEFAULT_FG;
static u32 bg_color = DEFAULT_BG;
static int ready = 0;
static void (*sink_fn)(char c) = 0;

void console_set_sink(void (*fn)(char c)) { sink_fn = fn; }

/* ---- input for userspace programs (their fd 0) -----------------------
 * The shell owns the keyboard while it runs; a program launched with
 * "run" reads its stdin through here instead.  Keys are queued as bytes
 * and the special keys as ANSI escape sequences, so a program may read
 * one byte at a time and still receive whole sequences.  The NIC keeps
 * polling while we wait (segments have to be answered), but
 * ssh_server_poll deliberately does not run: a program owns the local
 * console until it exits, and a new connection may wait for the prompt. */
#define INQ_SIZE 256
static u8  inq[INQ_SIZE];
static u32 inq_head, inq_tail;

static void inq_push(u8 b) {
    u32 next = (inq_head + 1) % INQ_SIZE;
    if (next == inq_tail) return;          /* full: drop the keystroke */
    inq[inq_head] = b;
    inq_head = next;
}

static void inq_push_str(const char *s) {
    while (*s) inq_push((u8)*s++);
}

static void inq_push_key(int k) {
    switch (k) {
    case KEY_UP:     inq_push_str("\x1b[A"); break;
    case KEY_DOWN:   inq_push_str("\x1b[B"); break;
    case KEY_RIGHT:  inq_push_str("\x1b[C"); break;
    case KEY_LEFT:   inq_push_str("\x1b[D"); break;
    case KEY_HOME:   inq_push_str("\x1b[H"); break;
    case KEY_END:    inq_push_str("\x1b[F"); break;
    case KEY_DEL:    inq_push_str("\x1b[3~"); break;
    case KEY_PGUP:   inq_push_str("\x1b[5~"); break;
    case KEY_PGDN:   inq_push_str("\x1b[6~"); break;
    case KEY_CTRL_C: inq_push(0x03); break;
    case KEY_CTRL_L: inq_push(0x0C); break;
    default:
        if (k > 0 && k < 256) inq_push((u8)k);
        break;
    }
}

/* while a program runs in a GRFX window the desktop owns the devices: it
 * is called here to stay alive and pushes the keys meant for the program */
static void (*input_hook)(void);
static u16 rawq[64];
static u32 raw_head, raw_tail;

void console_set_input_hook(void (*hook)(void)) {
    input_hook = hook;
    raw_head = raw_tail = 0;
    inq_head = inq_tail = 0;
}

void console_push_key(int k) {
    u32 next = (raw_head + 1) % 64;
    if (next == raw_tail) return;
    rawq[raw_head] = (u16)k;
    raw_head = next;
}

/* next key code, 0 if none */
int console_poll_key(void) {
    if (input_hook) {
        input_hook();
        if (raw_tail == raw_head) return 0;
        int k = rawq[raw_tail];
        raw_tail = (raw_tail + 1) % 64;
        return k;
    }
    int k = serial_poll();
    if (k == 0) k = ps2_poll();
    if (k == 0) k = xhci_hid_poll();
    return k;
}

int console_getc(void) {
    for (;;) {
        while (inq_tail != inq_head) {
            /* the queue is written at inq_head, so it is read at
             * inq_tail: taking inq_head here would skip the freshly
             * queued keystrokes and hand out stale bytes instead */
            u8 b = inq[inq_tail];
            inq_tail = (inq_tail + 1) % INQ_SIZE;
            return (int)b;
        }
        int k = console_poll_key();
        if (k == 0) { net_poll(); hlt(); continue; }
        inq_push_key(k);
    }
}

/* move whatever the keyboards hold into the program's input queue */
void console_pump(void) {
    for (int i = 0; i < 32; i++) {
        int k = console_poll_key();
        if (k == 0) break;
        inq_push_key(k);
    }
}

/* one input byte, or -1 after timeout_ms */
int console_getc_timeout(u32 timeout_ms) {
    u64 start = pit_ticks();
    for (;;) {
        console_pump();
        if (inq_tail != inq_head) return console_getc();
        if (pit_ticks() - start >= timeout_ms) return -1;
        net_poll();
        hlt();
    }
}

int console_read(char *buf, int n) {
    if (!buf || n <= 0) return 0;
    buf[0] = (char)console_getc();
    int got = 1;
    while (got < n && inq_tail != inq_head) {
        buf[got++] = (char)inq[inq_tail];
        inq_tail = (inq_tail + 1) % INQ_SIZE;
    }
    return got;
}

long console_xeno(long op, long a, long b) {
    u32 fw = video_font_width();
    u32 fh = video_font_height();
    switch (op) {
    case 0:                                        /* clear */
        console_clear();
        return 0;
    case 1:                                        /* cursor at cell */
        if (a < 0 || b < 0 || !fw || !fh) return -1;
        console_set_cursor((u32)a * fw, (u32)b * fh);
        return 0;
    case 2:                                        /* size in cells */
        if (!fw || !fh) return 0;
        return (long)(((video_get_height() / fh) << 16) |
                      ((video_get_width() / fw) & 0xFFFF));
    case 3: console_set_fg((u32)a); return 0;      /* fg colour */
    case 4: console_set_bg((u32)a); return 0;      /* bg colour */
    case 5:                                        /* position in cells */
        if (!fw || !fh) return 0;
        return (long)((((console_get_y() / fh) & 0xFFFF) << 16) |
                      ((console_get_x() / fw) & 0xFFFF));
    default:
        return -1;
    }
}

int console_init(u64 fb_addr, u32 w, u32 h, u32 pitch, u32 bpp,
                 const u8 *font_data, u32 font_len)
{
    VIDEO_INFO v = { fb_addr, w, h, pitch, bpp };
    int rc = video_init(&v, font_data, font_len);
    if (rc != 0) { ready = 0; return rc; }
    ready = 1;
    cx = cy = 0;
    return 0;
}

void console_clear(void) {
    if (!ready) return;
    video_fill(bg_color);
    video_flip();
    cx = cy = 0;
}

void console_set_fg(u32 c) { fg_color = c; }
void console_set_bg(u32 c) { bg_color = c; }
u32  console_get_fg(void)  { return fg_color; }
u32  console_get_bg(void)  { return bg_color; }
u32  console_get_x(void)   { return cx; }
u32  console_get_y(void)   { return cy; }
void console_set_cursor(u32 x, u32 y) { cx = x; cy = y; }

static void scroll_one_line(void) {
    u32 fh = video_font_height();
    video_scroll_up(fh, bg_color);
    if (cy >= fh) cy -= fh; else cy = 0;
}

/* assembles UTF-8 for the screen; returns -1 while a sequence is open */
static int utf8_feed(u8 b) {
    static u32 cp;
    static int left;
    if (b < 0x80) { left = 0; return b; }
    if ((b & 0xC0) == 0x80) {
        if (!left) return '?';
        cp = (cp << 6) | (b & 0x3F);
        return --left ? -1 : (int)cp;
    }
    if ((b & 0xE0) == 0xC0) { cp = b & 0x1F; left = 1; }
    else if ((b & 0xF0) == 0xE0) { cp = b & 0x0F; left = 2; }
    else if ((b & 0xF8) == 0xF0) { cp = b & 0x07; left = 3; }
    else { left = 0; return '?'; }
    return -1;
}

void console_putc(char c) {
    /* tabs are expanded into spaces further down, so only their
     * expansion is worth recording */
    if (!replay_mode && c != '\t') console_log_char(c);
    if (!replay_mode && sink_fn) sink_fn(c);
    if (!replay_mode && !serial_in_mirror() && c != '\t') {
        if (c == '\n') serial_putc_raw('\r');
        serial_putc_raw(c);
    }
    if (!ready) return;
    u32 fw = video_font_width();
    u32 fh = video_font_height();

    if (c == '\n') { cx = 0; cy += fh; goto wrap; }
    if (c == '\r') { cx = 0; video_flip(); return; }
    if (c == '\t') { for (int i = 0; i < 4; i++) console_putc(' '); return; }
    if (c == '\b') {
        if (cx >= fw) {
            cx -= fw;
            video_draw_glyph(psf_ascii_glyph(' '), cx, cy, fg_color, bg_color);
        }
        video_flip();
        return;
    }

    {
        int cp = utf8_feed((u8)c);
        if (cp < 0) return;
        video_draw_glyph(video_unicode_glyph((u32)cp), cx, cy, fg_color, bg_color);
    }
    cx += fw;
    if (cx + fw > video_get_width()) { cx = 0; cy += fh; }

wrap:
    if (cy + fh > video_get_height()) scroll_one_line();
    video_flip();
}

void console_puts(const char *s) {
    while (*s) console_putc(*s++);
}


void console_printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);

    while (*fmt) {
        if (*fmt != '%') { console_putc(*fmt++); continue; }
        fmt++;

        int width = 0, left = 0;
        char pad = ' ';
        if (*fmt == '-') { left = 1; fmt++; }
        if (*fmt == '0') { pad = '0'; fmt++; }
        while (*fmt >= '0' && *fmt <= '9') { if (width < 1000000) width = width * 10 + (*fmt - '0'); fmt++; }
        while (*fmt == 'l' || *fmt == 'h') fmt++;

        switch (*fmt) {
            case 'c': console_putc((char)va_arg(ap, int)); fmt++; break;
            case 's': {
                const char *s = va_arg(ap, const char *);
                u64 n = 0;
                while (s && s[n]) n++;
                u32 padn = (width > 0 && (u64)width > n) ? (u32)width - (u32)n : 0;
                if (!left) while (padn--) console_putc(pad);
                if (s) console_puts(s);
                if (left) {
                    padn = (width > 0 && (u64)width > n) ? (u32)width - (u32)n : 0;
                    while (padn--) console_putc(pad);
                }
                fmt++; break;
            }
            case 'd': {
                int v = va_arg(ap, int);
                char buf[16]; int n = 0;
                unsigned int u;
                if (v < 0) { console_putc('-'); u = 0u - (unsigned int)v; if (width) width--; }
                else u = (unsigned int)v;
                if (u == 0) buf[n++] = '0';
                while (u) { buf[n++] = '0' + (int)(u % 10u); u /= 10u; }
                while (n < width && n < (int)sizeof(buf) - 1) buf[n++] = pad;
                while (n--) console_putc(buf[n]);
                fmt++;
            } break;
            case 'u': {
                u64 v = va_arg(ap, unsigned);
                char buf[24]; int n = 0;
                if (v == 0) buf[n++] = '0';
                while (v) { buf[n++] = '0' + (v % 10); v /= 10; }
                while (n < width && n < (int)sizeof(buf) - 1) buf[n++] = pad;
                while (n--) console_putc(buf[n]);
                fmt++;
            } break;
            case 'x': case 'X': {
                u64 v = va_arg(ap, unsigned);
                const char *D = (*fmt == 'X') ? "0123456789ABCDEF" : "0123456789abcdef";
                char buf[20]; int n = 0;
                if (v == 0) buf[n++] = '0';
                while (v) { buf[n++] = D[v & 0xF]; v >>= 4; }
                while (n < width && n < (int)sizeof(buf) - 1) buf[n++] = pad;
                while (n--) console_putc(buf[n]);
                fmt++;
            } break;
            case 'p': {
                console_puts("0x");
                u64 v = (u64)(uintptr_t)va_arg(ap, void *);
                const char *D = "0123456789abcdef";
                char buf[16]; int n = 0;
                if (v == 0) buf[n++] = '0';
                while (v) { buf[n++] = D[v & 0xF]; v >>= 4; }
                while (n < 16) buf[n++] = '0';
                while (n--) console_putc(buf[n]);
                fmt++;
            } break;
            case '%': console_putc('%'); fmt++; break;
            case 0:   goto done;
            default:  console_putc('%'); console_putc(*fmt++); break;
        }
    }
done:
    va_end(ap);
}


void console_print_markup(const char *s) {
    int gray = 0;
    u32 base_fg = fg_color;
    while (*s) {
        if (s[0] == '*' && s[1] == '*') {
            gray = !gray;
            console_set_fg(gray ? COLOR_GRAY : base_fg);
            s += 2;
        } else {
            console_putc(*s++);
        }
    }
    console_set_fg(base_fg);
}

void console_rule(u32 color) {
    if (!ready) return;
    u32 w = video_get_width();
    u32 fw = video_font_width();
    u32 cols = w / fw;
    u32 y = cy + video_font_height() / 2;
    for (u32 x = 0; x < cols * fw; x++)
        video_put_pixel(x, y, color);
    console_putc('\n');
}

void console_banner(const char *title, u32 color) {
    u32 saved = fg_color;
    console_rule(color);
    console_set_fg(color);
    console_puts("  ");
    console_puts(title);
    console_putc('\n');
    console_set_fg(saved);
    console_rule(color);
}

/* ---- runtime font switching ---------------------------------------- */

int console_set_font(const char *name) {
    if (!ready || !name || !name[0]) return -1;
    const FONT_ENTRY *e = font_reg_find(name);
    if (!e) return -1;
    if (video_set_font(e->data, e->len) != 0) return -2;

    /* Replay the RAM log with the new glyph size: video metrics change
     * width/height, so saved pixel cursor coordinates are stale and the
     * screen must be repainted from the very first recorded character. */
    u32 saved_len = logcap_len;

    video_fill(bg_color);
    cx = cy = 0;
    replay_mode = 1;
    if (logcap) {
        for (u32 i = 0; i < saved_len; i++) console_putc(logcap[i]);
    }
    replay_mode = 0;
    logcap_len = saved_len;
    video_flip();
    return 0;
}

int console_font_list(void) {
    if (!ready) return -1;
    console_printf("font: current %ux%u, %d available:\n",
                   video_font_width(), video_font_height(), g_font_count);
    for (int i = 0; i < g_font_count; i++)
        console_printf("  %s\n", g_font_table[i].name);
    return 0;
}

int console_reload_font_from_ini(const char *path) {
    if (!ready || !path) return 0;
    char buf[1024];
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    long n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return 0;
    buf[n] = 0;

    const char *p = buf;
    while (*p) {
        if (*p == '#') { while (*p && *p != '\n') p++; if (*p) p++; continue; }
        if (strncmp(p, "font", 4) == 0) {
            const char *q = p + 4;
            while (*q == ' ' || *q == '\t') q++;
            if (*q == '=') {
                q++;
                while (*q == ' ' || *q == '\t') q++;
                char val[64]; int k = 0;
                while (*q && *q != '\n' && *q != '\r'
                       && *q != ' ' && *q != '\t'
                       && k < (int)sizeof(val) - 1)
                    val[k++] = *q++;
                val[k] = 0;
                if (k > 0) {
                    int rc = console_set_font(val);
                    if (rc == 0) {
                        console_printf("font: %s (from settings.ini)\n", val);
                        return 1;
                    }
                    console_printf("font: settings.ini wants '%s', but %s\n",
                                   val, rc == -1 ? "unknown name" : "load failed");
                    return -1;
                }
            }
        }
        while (*p && *p != '\n') p++;
        if (*p) p++;
    }
    return 0;
}

/* ---- keep dpl_w / dpl_h in INI in sync with actual resolution -------- */

static char *ini_append_str(char *p, const char *s) {
    while (*s) *p++ = *s++;
    return p;
}

static char *ini_append_u32(char *p, u32 v) {
    char t[12]; int n = 0;
    if (v == 0) t[n++] = '0';
    while (v > 0) { t[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n > 0) *p++ = t[--n];
    return p;
}

static char *ini_read_whole(const char *path, u32 *out_len) {
    if (!fat32_mounted() || !path) return 0;
    FAT32_DIRENT d;
    if (fat32_stat(path, &d) != 0 || d.is_dir) return 0;
    if (d.size == 0 || d.size > 1024 * 1024) return 0;
    char *buf = (char *)malloc(d.size + 1);
    if (!buf) return 0;
    u32 got = 0;
    if (fat32_read_file(path, (u8 *)buf, d.size, &got) != 0) { free(buf); return 0; }
    buf[got] = 0;
    *out_len = got;
    return buf;
}

int console_sync_screen_to_ini(const char *path, u32 w, u32 h) {
    if (!path || !w || !h || !fat32_mounted()) return -1;

    u32 in_len = 0;
    char *in_buf = ini_read_whole(path, &in_len);
    if (!in_buf) {                          /* file missing -> create empty */
        in_buf = (char *)malloc(1);
        if (!in_buf) return -1;
        in_buf[0] = 0;
        in_len = 0;
    }

    u32 cap = in_len + 128;
    char *out_buf = (char *)malloc(cap);
    if (!out_buf) { free(in_buf); return -1; }

    char *o = out_buf;
    int had_w = 0, had_h = 0;
    u32 old_w = 0, old_h = 0;

    const char *p = in_buf;
    while (*p) {
        const char *nl = p;
        while (*nl && *nl != '\n') nl++;
        const char *q = p;
        while (q < nl && (*q == ' ' || *q == '\t')) q++;
        int is_w = (q + 5 <= nl && strncmp(q, "dpl_w", 5) == 0 &&
                    (q + 5 == nl || q[5] == ' ' || q[5] == '\t' || q[5] == '='));
        int is_h = (q + 5 <= nl && strncmp(q, "dpl_h", 5) == 0 &&
                    (q + 5 == nl || q[5] == ' ' || q[5] == '\t' || q[5] == '='));
        if (is_w) {
            had_w = 1;
            const char *v = q + 5;
            while (v < nl && (*v == ' ' || *v == '\t' || *v == '=')) v++;
            while (v < nl && *v >= '0' && *v <= '9') { old_w = old_w*10 + (u32)(*v - '0'); v++; }
            o = ini_append_str(o, "dpl_w = ");
            o = ini_append_u32(o, w);
            *o++ = '\n';
        } else if (is_h) {
            had_h = 1;
            const char *v = q + 5;
            while (v < nl && (*v == ' ' || *v == '\t' || *v == '=')) v++;
            while (v < nl && *v >= '0' && *v <= '9') { old_h = old_h*10 + (u32)(*v - '0'); v++; }
            o = ini_append_str(o, "dpl_h = ");
            o = ini_append_u32(o, h);
            *o++ = '\n';
        } else {
            u32 ll = (u32)(nl - p);
            memcpy(o, p, ll);
            o += ll;
            if (*nl == '\n') *o++ = '\n';
        }
        p = (*nl == '\n') ? nl + 1 : nl;
    }
    if (!had_w) { o = ini_append_str(o, "dpl_w = "); o = ini_append_u32(o, w); *o++ = '\n'; }
    if (!had_h) { o = ini_append_str(o, "dpl_h = "); o = ini_append_u32(o, h); *o++ = '\n'; }
    *o = 0;
    u32 out_len = (u32)(o - out_buf);

    if (out_len == in_len && memcmp(out_buf, in_buf, in_len) == 0) {
        free(in_buf); free(out_buf);
        return 0;                           /* already synced, no write */
    }

    int rc = fat32_write_file(path, (const u8 *)out_buf, out_len);
    free(in_buf); free(out_buf);
    if (rc != 0) return -1;

    if ((had_w && old_w != w) || (had_h && old_h != h))
        console_printf("screen: requested %ux%u, using %ux%u\n", old_w, old_h, w, h);
    else
        console_printf("screen: %ux%u (ini synced)\n", w, h);
    return 0;
}
