/* GRFX: desktop on the UEFI GOP framebuffer (no GPU driver is needed, the
 * same code runs on any adapter).
 *
 *   input ring   keyboard and mouse events are queued, also while a big
 *                file is loading, and consumed by the main loop
 *   double buf   everything is composed in BACK and only then copied
 *   dirty rects  only changed areas are recomposed and copied
 */
#include "GRFX.H"
#include "GRFX_INT.H"
#include "QOI.H"
#include "VIDEO.H"
#include "PS2.H"
#include "SERIAL.H"
#include "XHCI_HID.H"
#include "PIT.H"
#include "RTC.H"
#include "FAT32.H"
#include "STRING.H"
#include "STDIO.H"
#include "PRINTF.H"
#include "CONSOLE.H"
#include "NET.H"
#include "IO.H"

extern void syscall_set_mmap_end(u64 end);

/* Fixed regions in free RAM, used only while the desktop runs. The console
 * back buffer (0x800000) and user programs (0x400000) stay untouched. */
#define BACK_ADDR   0x08000000ULL   /* 33 MB: composed screen      */
#define WALL_ADDR   0x0A200000ULL   /* 33 MB: scaled wallpaper     */
#define FILE_ADDR   0x0C400000ULL   /* 16 MB: file being decoded   */
#define FILE_CAP    (16u << 20)
#define ICON_ADDR   0x0D400000ULL   /*  4 MB: scaled icons         */
#define ICON_CAP    (4u << 20)
#define ROW_ADDR    0x0D800000ULL   /* scratch rows                */
#define MAX_PIXELS  (3840u * 2160u)

#define MAX_WINS 8
#define MENU_ITEMS 8

grfx_cfg_t gcfg = { 1, 1 };
int gx_noio;
static int icon_missed;                 /* repaint once disk access is allowed */
static int desk_focus = 1;
static int app_dragging = -1;
static u64 click_at;
static int click_x = -99, click_y = -99;
int g_sw, g_sh, g_fw, g_fh;

static u32 *const back = (u32 *)BACK_ADDR;
static u32 *const wall = (u32 *)WALL_ADDR;
static volatile u32 *front;
static u32 pitch_px;

static win_t wins[MAX_WINS];
static int order[MAX_WINS], norder;         /* bottom -> top */
static int menu_open, quit;
static int mx, my, mbtn;
static int drag = -1, drag_ox, drag_oy;
static rect_t clip;

/* ---------- dirty rectangles ----------------------------------------- */
#define MAX_DIRTY 24
static rect_t dirty[MAX_DIRTY];
static int ndirty;

static int overlap(const rect_t *a, const rect_t *b) {
    return a->x <= b->x + b->w && b->x <= a->x + a->w &&
           a->y <= b->y + b->h && b->y <= a->y + a->h;
}

static rect_t join(rect_t a, rect_t b) {
    int x1 = a.x + a.w > b.x + b.w ? a.x + a.w : b.x + b.w;
    int y1 = a.y + a.h > b.y + b.h ? a.y + a.h : b.y + b.h;
    if (b.x < a.x) a.x = b.x;
    if (b.y < a.y) a.y = b.y;
    a.w = x1 - a.x;
    a.h = y1 - a.y;
    return a;
}

void g_dirty(int x, int y, int w, int h) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > g_sw) w = g_sw - x;
    if (y + h > g_sh) h = g_sh - y;
    if (w <= 0 || h <= 0) return;
    rect_t r = { x, y, w, h };
    for (int i = 0; i < ndirty; i++)
        if (overlap(&dirty[i], &r)) { dirty[i] = join(dirty[i], r); return; }
    if (ndirty == MAX_DIRTY) { dirty[0] = join(dirty[0], r); return; }
    dirty[ndirty++] = r;
}

void g_dirty_all(void) { ndirty = 0; g_dirty(0, 0, g_sw, g_sh); }

/* ---------- drawing --------------------------------------------------- */
static int clipped(int *x, int *y, int *w, int *h) {
    int x1 = *x + *w, y1 = *y + *h;
    if (*x < clip.x) *x = clip.x;
    if (*y < clip.y) *y = clip.y;
    if (x1 > clip.x + clip.w) x1 = clip.x + clip.w;
    if (y1 > clip.y + clip.h) y1 = clip.y + clip.h;
    *w = x1 - *x;
    *h = y1 - *y;
    return *w > 0 && *h > 0;
}

int g_clip_push(int x, int y, int w, int h, rect_t *old) {
    *old = clip;
    int ok = clipped(&x, &y, &w, &h);
    clip = (rect_t){ x, y, ok ? w : 0, ok ? h : 0 };
    return ok;
}

void g_clip_pop(const rect_t *old) { clip = *old; }

void g_fill(int x, int y, int w, int h, u32 c) {
    if (!clipped(&x, &y, &w, &h)) return;
    for (int j = y; j < y + h; j++) {
        u32 *p = back + (u64)j * g_sw + x;
        for (int i = 0; i < w; i++) p[i] = c;
    }
}

static u32 mix(u32 dst, u32 src, u32 a) {
    u32 ia = 255 - a;
    u32 rb = ((src & 0xFF00FF) * a + (dst & 0xFF00FF) * ia) >> 8;
    u32 g = ((src & 0x00FF00) * a + (dst & 0x00FF00) * ia) >> 8;
    return (rb & 0xFF00FF) | (g & 0x00FF00);
}

void g_blend(int x, int y, int w, int h, u32 c, int alpha) {
    if (!clipped(&x, &y, &w, &h)) return;
    for (int j = y; j < y + h; j++) {
        u32 *p = back + (u64)j * g_sw + x;
        for (int i = 0; i < w; i++) p[i] = mix(p[i], c, (u32)alpha);
    }
}

void g_grad(int x, int y, int w, int h, u32 top, u32 bottom) {
    for (int j = 0; j < h; j++)
        g_fill(x, y + j, w, 1, mix(top, bottom, (u32)(j * 255 / (h > 1 ? h - 1 : 1))));
}

void g_image(int x, int y, int w, int h, const u32 *src) {
    int cx = x, cy = y, cw = w, ch = h;
    if (!src || !clipped(&cx, &cy, &cw, &ch)) return;
    for (int j = 0; j < ch; j++) {
        const u32 *s = src + (u64)(cy - y + j) * w + (cx - x);
        u32 *d = back + (u64)(cy + j) * g_sw + cx;
        for (int i = 0; i < cw; i++) {
            u32 a = s[i] >> 24;
            if (a >= 250) d[i] = s[i] & 0xFFFFFF;
            else if (a > 4) d[i] = mix(d[i], s[i], a);
        }
    }
}

void g_image_opaque(int x, int y, int w, int h, const u32 *src) {
    int cx = x, cy = y, cw = w, ch = h;
    if (!clipped(&cx, &cy, &cw, &ch)) return;
    for (int j = 0; j < ch; j++)
        memcpy(back + (u64)(cy + j) * g_sw + cx, src + (u64)(cy - y + j) * w + (cx - x), (u32)cw * 4);
}

void g_bevel(int x, int y, int w, int h, int sunken) {
    u32 hi = sunken ? 0x404040 : 0xFFFFFF, lo = sunken ? 0xFFFFFF : 0x404040;
    g_fill(x, y, w, 1, hi);
    g_fill(x, y, 1, h, hi);
    g_fill(x, y + h - 1, w, 1, lo);
    g_fill(x + w - 1, y, 1, h, lo);
    g_fill(x + 1, y + h - 2, w - 2, 1, sunken ? 0xC0C0C0 : 0x808080);
    g_fill(x + w - 2, y + 1, 1, h - 2, sunken ? 0xC0C0C0 : 0x808080);
}

/* ---------- text (UTF-8, PSF font) ------------------------------------ */
static u32 utf8_next(const char **s) {
    const u8 *p = (const u8 *)*s;
    u32 c = *p++;
    int n = 0;
    if ((c & 0xE0) == 0xC0) { c &= 0x1F; n = 1; }
    else if ((c & 0xF0) == 0xE0) { c &= 0x0F; n = 2; }
    else if ((c & 0xF8) == 0xF0) { c &= 0x07; n = 3; }
    while (n-- && (*p & 0xC0) == 0x80) c = (c << 6) | (*p++ & 0x3F);
    *s = (const char *)p;
    return c;
}

int g_text_w(const char *s) {
    int n = 0;
    while (*s) { utf8_next(&s); n++; }
    return n * g_fw;
}

int g_text(int x, int y, const char *s, u32 c, int max_w) {
    int x0 = x;
    while (*s && x + g_fw - x0 <= max_w) {
        u32 stride;
        const u8 *bits = video_glyph_rows(video_unicode_glyph(utf8_next(&s)), &stride);
        if (bits && x + g_fw > clip.x && x < clip.x + clip.w)
            for (int j = 0; j < g_fh; j++) {
                if (y + j < clip.y || y + j >= clip.y + clip.h) continue;
                for (int i = 0; i < g_fw; i++)
                    if ((bits[j * stride + i / 8] & (0x80 >> (i & 7))) &&
                        x + i >= clip.x && x + i < clip.x + clip.w)
                        back[(u64)(y + j) * g_sw + x + i] = c;
            }
        x += g_fw;
    }
    return x;
}

void g_button(int x, int y, int w, int h, const char *label, int down) {
    if (gcfg.style == 0) {
        g_fill(x, y, w, h, 0xC0C0C0);
        g_bevel(x, y, w, h, down);
    } else {
        g_grad(x, y, w, h, down ? 0x8FB4E0 : 0xF8FBFF, down ? 0xC0DAF5 : 0xC3D3E8);
        g_fill(x, y, w, 1, 0x7090B8);
        g_fill(x, y + h - 1, w, 1, 0x7090B8);
        g_fill(x, y, 1, h, 0x7090B8);
        g_fill(x + w - 1, y, 1, h, 0x7090B8);
    }
    int tw = g_text_w(label);
    g_text(x + (tw < w ? (w - tw) / 2 : 2), y + (h - g_fh) / 2, label, 0x101010, w - 4);
}

/* ---------- files and icons ------------------------------------------- */
u8 *grfx_filebuf(u32 *cap) { *cap = FILE_CAP; return (u8 *)FILE_ADDR; }
u32 *grfx_rowbuf(void) { return (u32 *)ROW_ADDR; }

typedef struct { char name[24]; u8 style, size, ok; u32 *px; } icon_t;
#define MAX_ICONS 420
static icon_t icons[MAX_ICONS];
static int nicons;
static u32 icon_used;

typedef struct { u32 *dst; u32 w; } grab_t;
static void grab_row(void *ctx, u32 y, const u32 *row) {
    grab_t *g = ctx;
    memcpy(g->dst + (u64)y * g->w, row, g->w * 4);
}

/* area average when shrinking, nearest when enlarging; colour is weighted
 * by alpha so transparent pixels do not darken the edges */
static void scale(const u32 *src, int sw, int sh, u32 *dst, int dw, int dh) {
    for (int y = 0; y < dh; y++) {
        int y0 = y * sh / dh, y1 = (y + 1) * sh / dh;
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < dw; x++) {
            int x0 = x * sw / dw, x1 = (x + 1) * sw / dw;
            if (x1 <= x0) x1 = x0 + 1;
            u32 a = 0, r = 0, g = 0, b = 0, n = 0;
            for (int j = y0; j < y1; j++)
                for (int i = x0; i < x1; i++, n++) {
                    u32 p = src[j * sw + i], pa = p >> 24;
                    a += pa;
                    r += ((p >> 16) & 255) * pa;
                    g += ((p >> 8) & 255) * pa;
                    b += (p & 255) * pa;
                }
            dst[y * dw + x] = a ? ((a / n) << 24) | ((r / a) << 16) | ((g / a) << 8) | (b / a) : 0;
        }
    }
}

/* name without extension; "@..." = a xenolith mark, shared by both styles */
static const u32 *icon_get(const char *name, int size) {
    for (int i = 0; i < nicons; i++)
        if (icons[i].size == size && icons[i].style == gcfg.style &&
            !strcmp(icons[i].name, name))
            return icons[i].ok ? icons[i].px : 0;
    if (gx_noio) { icon_missed = 1; return 0; }
    if (nicons == MAX_ICONS || icon_used + (u32)size * size * 4 > ICON_CAP) {
        nicons = 0;
        icon_used = 0;
    }
    icon_t *ic = &icons[nicons++];
    strncpy(ic->name, name, sizeof(ic->name) - 1);
    ic->name[sizeof(ic->name) - 1] = 0;
    ic->style = (u8)gcfg.style;
    ic->size = (u8)size;
    ic->ok = 0;
    ic->px = (u32 *)(ICON_ADDR + icon_used);

    char path[96];
    if (name[0] == '@')
        snprintf(path, sizeof(path), "/SYSX/MEDIA/ICONS/XENO/%s.qoi", name + 1);
    else
        snprintf(path, sizeof(path), "/SYSX/MEDIA/ICONS/%s/%s.qoi",
                  gcfg.style ? "2009" : "1995", name);
    u8 *buf = (u8 *)(ROW_ADDR + 0x10000);           /* 128x128 icons fit */
    u32 len = 0, w = 0, h = 0;
    if (fat32_read_file(path, buf, 0x40000, &len) || qoi_info(buf, len, &w, &h) ||
        w > 256 || h > 256)
        return 0;
    u32 *tmp = (u32 *)(ROW_ADDR + 0x60000);
    grab_t g = { tmp, w };
    if (qoi_decode_rows(buf, len, grfx_rowbuf(), grab_row, &g)) return 0;
    scale(tmp, (int)w, (int)h, ic->px, size, size);
    icon_used += (u32)size * size * 4;
    ic->ok = 1;
    return ic->px;
}

void g_icon(int x, int y, int size, const char *name) {
    const u32 *px = icon_get(name, size);
    if (px) g_image(x, y, size, size, px);
    else g_fill(x + 2, y + 2, size - 4, size - 4, 0x808890);
}

/* ---------- input ring ------------------------------------------------ */
enum { EV_MOVE, EV_DOWN, EV_UP, EV_RDOWN, EV_KEY };
typedef struct { u8 type; short x, y; u16 key; } event_t;
#define RING 256
static event_t ring[RING];
static u32 ring_head, ring_tail;

static void push(int type, int x, int y, int key) {
    u32 next = (ring_head + 1) % RING;
    if (next == ring_tail) return;                  /* full: drop */
    ring[ring_head] = (event_t){ (u8)type, (short)x, (short)y, (u16)key };
    ring_head = next;
}

static void mouse_update(int x, int y, int b) {
    static int px, py, pb;
    if (x != px || y != py) push(EV_MOVE, x, y, 0);
    if ((b & 1) != (pb & 1)) push((b & 1) ? EV_DOWN : EV_UP, x, y, 0);
    if ((b & 2) && !(pb & 2)) push(EV_RDOWN, x, y, 0);
    px = x; py = y; pb = b;
}

static void input_pump(void) {
    for (int i = 0; i < 16; i++) {
        int k = xhci_hid_poll();
        if (!k) k = ps2_poll();
        if (!k) k = serial_poll();
        int dx = 0, dy = 0, bt = 0, got = 0, x = 0, y = 0;
        if (xhci_mouse_ready() && xhci_mouse_poll(&dx, &dy, &bt)) {
            xhci_mouse_position(&x, &y);
            ps2_mouse_set_position(x, y);           /* one shared pointer */
            mouse_update(x, y, bt);
            got = 1;
        } else if (xhci_mouse_ready()) {
            /* a click without movement changes only the buttons */
            static int last;
            if ((bt & 3) != (last & 3)) {
                xhci_mouse_position(&x, &y);
                mouse_update(x, y, bt);
                got = 1;
            }
            last = bt;
        }
        if (ps2_mouse_poll(&dx, &dy, &bt)) {
            ps2_mouse_position(&x, &y);
            if (xhci_mouse_ready()) xhci_mouse_set_position(x, y);
            mouse_update(x, y, bt);
            got = 1;
        }
        if (k) push(EV_KEY, 0, 0, k);
        else if (!got) break;
    }
}

/* ---------- wallpaper ------------------------------------------------- */
static int wall_h;                      /* screen height above the taskbar */

typedef struct {
    int cx, cy, cw, ch;                 /* part of the source shown */
    u32 *line, *acc;                    /* acc: r,g,b,n per column  */
    int acc_row, rows;
} wp_t;

static void wp_flush(wp_t *w) {
    if (w->acc_row < 0) return;
    for (int x = 0; x < g_sw; x++) {
        u32 *a = w->acc + x * 4;
        wall[(u64)w->acc_row * g_sw + x] =
            ((a[0] / a[3]) << 16) | ((a[1] / a[3]) << 8) | (a[2] / a[3]);
    }
    w->acc_row = -1;
}

static void wp_row(void *ctx, u32 sy, const u32 *row) {
    wp_t *w = ctx;
    if ((++w->rows & 63) == 0) input_pump();
    int y = (int)sy - w->cy;
    if (y < 0 || y >= w->ch) return;
    for (int x = 0; x < g_sw; x++) {
        int x0 = w->cx + (int)((long long)x * w->cw / g_sw);
        int x1 = w->cx + (int)((long long)(x + 1) * w->cw / g_sw);
        if (x1 <= x0 + 1) { w->line[x] = row[x0]; continue; }
        u32 r = 0, g = 0, b = 0, n = (u32)(x1 - x0);
        for (int i = x0; i < x1; i++) {
            r += (row[i] >> 16) & 255; g += (row[i] >> 8) & 255; b += row[i] & 255;
        }
        w->line[x] = ((r / n) << 16) | ((g / n) << 8) | (b / n);
    }
    int d0 = (int)((long long)y * wall_h / w->ch), d1 = (int)((long long)(y + 1) * wall_h / w->ch);
    if (d1 - d0 > 1 || (d1 > d0 && w->ch <= wall_h)) {        /* enlarging */
        for (int d = d0; d < d1 && d < wall_h; d++)
            memcpy(wall + (u64)d * g_sw, w->line, (u32)g_sw * 4);
        return;
    }
    if (d0 != w->acc_row) {
        wp_flush(w);
        memset(w->acc, 0, (u32)g_sw * 16);
        w->acc_row = d0;
    }
    for (int x = 0; x < g_sw; x++) {
        u32 *a = w->acc + x * 4, p = w->line[x];
        a[0] += (p >> 16) & 255; a[1] += (p >> 8) & 255; a[2] += p & 255; a[3]++;
    }
}

static void wall_plain(void) {
    u32 c = gcfg.style ? 0x1D4E7A : 0x008080;       /* classic teal */
    for (u64 i = 0; i < (u64)g_sw * g_sh; i++) wall[i] = c;
}

static void wall_load(void) {
    wall_plain();
    if (gcfg.wall < 1) return;
    char path[64];
    snprintf(path, sizeof(path), "/SYSX/MEDIA/WALLP/XENOWP%d.qoi", gcfg.wall);
    u32 cap, len = 0, w, h;
    u8 *buf = grfx_filebuf(&cap);
    if (fat32_read_file(path, buf, cap, &len) || qoi_info(buf, len, &w, &h)) return;
    input_pump();
    /* cover the screen: crop whatever does not match its shape */
    wp_t p = { 0, 0, (int)w, (int)h, (u32 *)(ROW_ADDR + 0xA0000),
               (u32 *)(ROW_ADDR + 0xC0000), -1, 0 };
    wall_h = g_sh - (g_fh + 18);                /* bar_h() */
    if ((long long)w * wall_h > (long long)h * g_sw) {
        p.cw = (int)((long long)h * g_sw / wall_h);
        p.cx = 0;                   /* keep the lettering on the left */
    } else {
        p.ch = (int)((long long)w * wall_h / g_sw);
        p.cy = ((int)h - p.ch) / 2;
    }
    if (qoi_decode_rows(buf, len, grfx_rowbuf(), wp_row, &p)) {
        wall_plain();
        return;
    }
    wp_flush(&p);
    for (int y = wall_h; y < g_sh; y++)         /* seen through the glass bar */
        memcpy(wall + (u64)y * g_sw, wall + (u64)(wall_h - 1) * g_sw, (u32)g_sw * 4);
}

/* ---------- settings --------------------------------------------------- */
static int ini_int(const char *path, const char *key, int def) {
    static char text[4096];
    u32 len = 0;
    if (!fat32_mounted() || fat32_read_file(path, (u8 *)text, sizeof(text) - 1, &len))
        return def;
    text[len] = 0;
    u32 kl = (u32)strlen(key);
    for (char *p = text; *p; ) {
        while (*p == ' ' || *p == '\t') p++;
        if (!strncmp(p, key, kl) && (p[kl] == ' ' || p[kl] == '=')) {
            char *v = p + kl;
            while (*v == ' ' || *v == '=') v++;
            if (*v >= '0' && *v <= '9') {
                int n = 0;
                while (*v >= '0' && *v <= '9') n = n * 10 + (*v++ - '0');
                return n;
            }
        }
        while (*p && *p++ != '\n') { }
    }
    return def;
}

int grfx_autostart(void) {
    return ini_int("/SYSX/SETTINGS.INI", "grfx", 0) == 1 ||
           ini_int("/SYSX/SETTINGS.INI", "grafix", 0) == 1;
}

static int vol = 100;              /* GRFX.INI: kept for the audio driver */
static int bat;                    /* GRFX.INI: battery = 1 on laptops */

static void settings_load(void) {
    gcfg.style = ini_int("/SYSX/GRFX.INI", "style", 2009) == 1995 ? 0 : 1;
    gcfg.wall = ini_int("/SYSX/GRFX.INI", "wallpaper", 1);
    if (gcfg.wall > 3) gcfg.wall = 1;
    vol = ini_int("/SYSX/GRFX.INI", "volume", 100);
    if (vol > 100) vol = 100;
    bat = ini_int("/SYSX/GRFX.INI", "battery", 0) != 0;
}

/* one writer for GRFX.INI so a volume click never drops the other keys */
static void settings_save(void) {
    char text[96];
    int n = snprintf(text, sizeof(text),
                     "style = %d\nwallpaper = %d\nvolume = %d\nbattery = %d\n",
                     gcfg.style ? 2009 : 1995, gcfg.wall, vol, bat);
    if (fat32_mounted()) fat32_write_file("/SYSX/GRFX.INI", (const u8 *)text, (u32)n);
}

void grfx_apply_settings(void) {
    settings_save();
    wall_load();
    g_dirty_all();
}

/* ---------- windows ---------------------------------------------------- */
static int title_h(void) { return g_fh + 10; }
static int bar_h(void) { return g_fh + 18; }
int gx_bar_h(void) { return bar_h(); }

static rect_t win_body(const win_t *w) {
    int b = 3;
    return (rect_t){ w->r.x + b, w->r.y + title_h(), w->r.w - 2 * b,
                     w->r.h - title_h() - b };
}

static void win_dirty(const win_t *w) {
    g_dirty(w->r.x, w->r.y, w->r.w + 8, w->r.h + 8);    /* with shadow */
}

static void bar_dirty(void) { g_dirty(0, g_sh - bar_h(), g_sw, bar_h()); }

static int focused(void) {
    for (int i = norder - 1; i >= 0; i--)
        if (!wins[order[i]].minimized) return order[i];
    return -1;
}

static void raise_win(int id) {
    int f = focused();
    if (f >= 0) win_dirty(&wins[f]);
    int n = 0;
    for (int i = 0; i < norder; i++)
        if (order[i] != id) order[n++] = order[i];
    order[n++] = id;
    norder = n;
    wins[id].minimized = 0;
    win_dirty(&wins[id]);
    bar_dirty();
}

static void close_win(int id) {
    if (wins[id].app == APP_TERM && term_busy()) {
        console_push_key(KEY_CTRL_C);       /* ask the program to stop */
        return;
    }
    win_dirty(&wins[id]);
    wins[id].used = 0;
    int n = 0;
    for (int i = 0; i < norder; i++)
        if (order[i] != id) order[n++] = order[i];
    norder = n;
    if (focused() >= 0) win_dirty(&wins[focused()]);
    bar_dirty();
}

static const struct { const char *title, *icon; int w, h; } apps[] = {
    [APP_FILES]   = { "Files", "FOLDER", 560, 420 },
    [APP_TERM]    = { "Terminal", "TERMINAL", 750, 492 },
    [APP_ICONS]   = { "Icons", "IMAGE", 640, 460 },
    [APP_DISPLAY] = { "Display", "DISPLAY", 420, 300 },
    [APP_ABOUT]   = { "About Xenolith", "@MARK48", 440, 320 },
    [APP_TEXT]    = { "Viewer", "TEXT", 600, 440 },
    [APP_IMAGE]   = { "Image", "IMAGE", 560, 460 },
};

void grfx_open(int app, const char *path) {
    /* one terminal and one of each dialog; viewers and folders may repeat */
    if (app != APP_FILES && app != APP_TEXT && app != APP_IMAGE)
        for (int i = 0; i < MAX_WINS; i++)
            if (wins[i].used && wins[i].app == app) {
                raise_win(i);
                desk_focus = 0;
                return;
            }
    int id = 0;
    while (id < MAX_WINS && wins[id].used) id++;
    if (id == MAX_WINS) return;
    win_t *w = &wins[id];
    memset(w, 0, sizeof(*w));
    w->used = 1;
    w->app = app;
    w->r.w = apps[app].w < g_sw - 20 ? apps[app].w : g_sw - 20;
    w->r.h = apps[app].h < g_sh - bar_h() - 20 ? apps[app].h : g_sh - bar_h() - 20;
    w->r.x = 140 + id * 32;
    w->r.y = 40 + id * 28;
    if (w->r.x + w->r.w > g_sw) w->r.x = g_sw - w->r.w;
    if (w->r.y + w->r.h > g_sh - bar_h()) w->r.y = g_sh - bar_h() - w->r.h;
    strncpy(w->title, apps[app].title, sizeof(w->title) - 1);
    strncpy(w->path, path ? path : "/", sizeof(w->path) - 1);
    app_opened(w);
    order[norder++] = id;
    raise_win(id);
    desk_focus = 0;
}

static void draw_window(win_t *w, int active) {
    int x = w->r.x, y = w->r.y, ww = w->r.w, wh = w->r.h, th = title_h();
    int by = y + 4, bs = th - 8;
    if (gcfg.style == 0) {
        g_fill(x, y, ww, wh, 0xC0C0C0);
        g_bevel(x, y, ww, wh, 0);
        if (active) g_grad(x + 3, y + 3, ww - 6, th - 4, 0x000080, 0x000080);
        else g_fill(x + 3, y + 3, ww - 6, th - 4, 0x808080);
    } else {
        g_blend(x + 6, y + 6, ww, wh, 0x000000, 70);                /* shadow */
        g_blend(x, y, ww, th, active ? 0x5A9BE8 : 0x9AAEC4, 215);   /* glass  */
        g_blend(x, y, ww, th / 2, 0xFFFFFF, 60);
        g_fill(x, y + th, ww, wh - th, active ? 0x6FA0D8 : 0x9AAEC4);
        g_fill(x, y, ww, 1, 0x1C3F6E);
    }
    g_icon(x + 6, y + (th - 16) / 2 + 1, 16, apps[w->app].icon);
    g_text(x + 28, y + 6, w->title, 0xFFFFFF, ww - 28 - 2 * bs - 18);
    g_button(x + ww - 2 * bs - 10, by, bs, bs, "_", 0);
    if (gcfg.style == 0) g_button(x + ww - bs - 6, by, bs, bs, "x", 0);
    else {
        g_grad(x + ww - bs - 6, by, bs, bs, 0xF08070, 0xB02818);
        g_text(x + ww - bs - 6 + (bs - g_fw) / 2, by + (bs - g_fh) / 2, "x", 0xFFFFFF, g_fw);
    }
    rect_t body = win_body(w), old;
    if (g_clip_push(body.x, body.y, body.w, body.h, &old)) app_draw(w, body, active);
    g_clip_pop(&old);
}

/* ---------- desktop, taskbar, start menu -------------------------------- */
static const char *const menu_labels[MENU_ITEMS] = {
    "Files", "Programs", "Terminal", "Icons", "Display", "About", "Restart", "Exit to console"
};
static const char *const menu_icons[MENU_ITEMS] = {
    "FOLDER", "EXCTBL", "TERMINAL", "IMAGE", "DISPLAY", "INFO", "REBOOT", "LOGOUT"
};

static rect_t menu_rect(void) {
    int h = MENU_ITEMS * (g_fh + 16) + 8;
    return (rect_t){ 2, g_sh - bar_h() - h, 240, h };
}

static void draw_menu(void) {
    rect_t m = menu_rect();
    int ih = g_fh + 16;
    if (gcfg.style == 0) {
        g_fill(m.x, m.y, m.w, m.h, 0xC0C0C0);
        g_bevel(m.x, m.y, m.w, m.h, 0);
        g_grad(m.x + 3, m.y + 3, 26, m.h - 6, 0x000080, 0x000000);
    } else {
        g_blend(m.x, m.y, m.w, m.h, 0xEAF2FC, 232);
        g_grad(m.x, m.y, 26, m.h, 0x2F6FB8, 0x0C2444);
        g_fill(m.x, m.y, m.w, 1, 0x1C3F6E);
    }
    for (int i = 0; i < MENU_ITEMS; i++) {
        int y = m.y + 4 + i * ih;
        int hot = mx >= m.x + 30 && mx < m.x + m.w && my >= y && my < y + ih;
        if (hot) g_fill(m.x + 30, y, m.w - 34, ih, gcfg.style ? 0x3A80D0 : 0x000080);
        g_icon(m.x + 36, y + (ih - 24) / 2, 24, menu_icons[i]);
        g_text(m.x + 68, y + 8, menu_labels[i], hot ? 0xFFFFFF : 0x101010, m.w - 74);
    }
}

static int task_w(void) {
    int n = norder ? norder : 1;
    /* 120 for Start, 90 for the clock, 80 for the status tray */
    int w = (g_sw - 120 - 90 - 80) / n;
    return w > 170 ? 170 : w;
}

/* ---------- status tray -------------------------------------------------- */
/* Right-hand corner of the bar: what the machine is connected to, how loud
 * it is and - only when GRFX.INI carries battery = 1 - the battery.  A
 * click on any icon pops a one-line note above the bar.  There is no audio
 * or ACPI driver yet, so the volume level is a saved setting and the
 * battery is a flag; both exist so the drivers have somewhere to hook in. */
#define TRAY_MAX 3
static rect_t tray_r[TRAY_MAX];
static int tray_n;
static int net_shown = -1;         /* state the bar was last drawn with */
static int note_on;
static rect_t note_r;
static char note_text[96];

static int net_state(void) {       /* 0 no nic, 1 nic, 2 nic + address */
    if (!net_present()) return 0;
    return net_my_ip() ? 2 : 1;
}

static const char *net_state_icon(void) {
    int s = net_state();
    return s == 2 ? "ETHERNET" : s == 1 ? "LAN" : "NOCNCT";
}

static void draw_tray(int y, int h) {
    const char *icons[TRAY_MAX];
    int n = 2 + (bat ? 1 : 0);
    icons[0] = net_state_icon();
    icons[1] = vol ? "VOLUME" : "MUTE";
    if (bat) icons[2] = "BATTERY";
    int x = g_sw - 5 * g_fw - 16 - n * 20, iy = y + (h - 16) / 2;
    tray_n = n;
    net_shown = net_state();
    for (int i = 0; i < n; i++, x += 20) {
        g_icon(x, iy, 16, icons[i]);
        tray_r[i] = (rect_t){ x, y, 16, h };
    }
}

static void draw_note(void) {
    rect_t r = note_r;
    if (gcfg.style == 0) {
        g_fill(r.x, r.y, r.w, r.h, 0xFFFFCC);
        g_bevel(r.x, r.y, r.w, r.h, 0);
    } else {
        g_fill(r.x, r.y, r.w, r.h, 0x10294C);
        g_bevel(r.x, r.y, r.w, r.h, 1);
    }
    g_text(r.x + 8, r.y + (r.h - g_fh) / 2, note_text,
           gcfg.style ? 0xFFFFFF : 0x101010, r.w - 12);
}

static void note_hide(void) {
    if (!note_on) return;
    note_on = 0;
    g_dirty(note_r.x, note_r.y, note_r.w, note_r.h);
}

/* icon 0 reports the link, 1 steps the volume down and wraps, 2 the cell */
static void tray_note(int i) {
    if (i == 0) {
        int s = net_state();
        if (s == 0) snprintf(note_text, sizeof note_text, "no network hardware");
        else if (s == 1) snprintf(note_text, sizeof note_text, "%s: no address",
                                  net_name());
        else snprintf(note_text, sizeof note_text, "%s %u.%u.%u.%u", net_name(),
                      NET_IP_STR(net_my_ip()));
    } else if (i == 1) {
        vol = vol <= 0 ? 100 : vol - 25;
        settings_save();
        bar_dirty();
        snprintf(note_text, sizeof note_text, "volume %d%%", vol);
    } else {
        snprintf(note_text, sizeof note_text, "battery full");
    }
    int w = g_text_w(note_text) + 16, h = g_fh + 12;
    int x = tray_r[i].x + 8 - w / 2;
    if (x < 2) x = 2;
    if (x + w > g_sw - 2) x = g_sw - 2 - w;
    note_r = (rect_t){ x, g_sh - bar_h() - h - 4, w, h };
    note_on = 1;
    g_dirty(note_r.x, note_r.y, note_r.w, note_r.h);
}

static void draw_taskbar(void) {
    int h = bar_h(), y = g_sh - h;
    if (gcfg.style == 0) {
        g_fill(0, y, g_sw, h, 0xC0C0C0);
        g_fill(0, y, g_sw, 1, 0xFFFFFF);
    } else {
        g_blend(0, y, g_sw, h, 0x10294C, 200);
        g_blend(0, y, g_sw, h / 2, 0xFFFFFF, 35);
    }
    g_button(4, y + 4, 96, h - 8, "", menu_open);
    g_icon(10, y + (h - 24) / 2, 24, "@MARK24");
    g_text(40, y + (h - g_fh) / 2, "Start", 0x101010, 56);

    /* buttons keep the order in which windows were created */
    int bx = 110, f = focused(), bw = task_w();
    for (int i = 0; i < MAX_WINS; i++) {
        if (!wins[i].used) continue;
        g_button(bx, y + 4, bw - 4, h - 8, "", i == f);
        g_icon(bx + 6, y + (h - 16) / 2, 16, apps[wins[i].app].icon);
        g_text(bx + 28, y + (h - g_fh) / 2, wins[i].title, 0x101010, bw - 38);
        bx += bw;
    }

    draw_tray(y, h);

    rtc_time_t t;
    char clk[8] = "--:--";
    if (rtc_read(&t) == 0) snprintf(clk, sizeof(clk), "%02u:%02u", t.hour, t.minute);
    g_text(g_sw - 5 * g_fw - 10, y + (h - g_fh) / 2, clk,
           gcfg.style ? 0xFFFFFF : 0x101010, 6 * g_fw);
}

/* ---------- cursor ------------------------------------------------------ */
static const char *const arrow[] = {
    "X           ", "XX          ", "X.X         ", "X..X        ",
    "X...X       ", "X....X      ", "X.....X     ", "X......X    ",
    "X.......X   ", "X........X  ", "X.........X ", "X......XXXXX",
    "X...X..X    ", "X..XX..X    ", "X.X  X..X   ", "XX   X..X   ",
    "X     X..X  ", "      X..X  ", "       XX   ",
};
#define CUR_W 14
#define CUR_H 21

static void draw_cursor(void) {
    for (int pass = gcfg.style ? 0 : 1; pass < 2; pass++)
        for (int j = 0; j < 19; j++)
            for (int i = 0; i < 12; i++) {
                char c = arrow[j][i];
                if (c == ' ') continue;
                if (pass == 0) g_blend(mx + i + 2, my + j + 2, 1, 1, 0, 80);
                else g_fill(mx + i, my + j, 1, 1, c == 'X' ? 0x000000 : 0xFFFFFF);
            }
}

/* ---------- compositor -------------------------------------------------- */
static void compose(rect_t r) {
    clip = r;
    for (int y = r.y; y < r.y + r.h; y++)
        memcpy(back + (u64)y * g_sw + r.x, wall + (u64)y * g_sw + r.x, (u32)r.w * 4);
    desk_draw();
    int f = focused();
    for (int i = 0; i < norder; i++) {
        win_t *w = &wins[order[i]];
        rect_t box = { w->r.x, w->r.y, w->r.w + 8, w->r.h + 8 };
        if (!w->minimized && overlap(&box, &r)) draw_window(w, order[i] == f);
    }
    draw_taskbar();
    if (note_on) draw_note();
    if (menu_open) draw_menu();
    overlay_draw(mx, my);
    draw_cursor();
}

void grfx_present(void) {
    int n = ndirty;
    ndirty = 0;
    for (int i = 0; i < n; i++) {
        rect_t r = dirty[i];
        compose(r);
        for (int y = r.y; y < r.y + r.h; y++) {
            const u32 *s = back + (u64)y * g_sw + r.x;
            volatile u32 *d = front + (u64)y * pitch_px + r.x;
            for (int x = 0; x < r.w; x++) d[x] = s[x];
        }
    }
    clip = (rect_t){ 0, 0, g_sw, g_sh };
}

static void cursor_dirty(void) { g_dirty(mx, my, CUR_W, CUR_H); }

/* ---------- events ------------------------------------------------------- */
static void menu_pick(int i) {
    static const int app[6] = { APP_FILES, APP_FILES, APP_TERM, APP_ICONS, APP_DISPLAY, APP_ABOUT };
    extern void shell_exec(char *cmd);
    if (i < 6) grfx_open(app[i], i == 1 ? "/SYSX/BIN" : "/");
    else if (term_busy()) gx_notice("GRFX", "Finish the program in the terminal first.");
    else if (i == 6) { char c[] = "reboot"; shell_exec(c); }
    else quit = 1;
}

void gx_run_program(const char *elf, const char *arg) {
    if (term_busy()) {
        gx_notice("Terminal", "Another program is still running.");
        return;
    }
    grfx_open(APP_TERM, "/");
    desk_focus = 0;                         /* the keys are the program's */
    term_queue(elf, arg);
}

static void set_menu(int open) {
    rect_t m = menu_rect();
    menu_open = open;
    g_dirty(m.x, m.y, m.w, m.h);
    bar_dirty();
}

static int inside(rect_t r) {
    return mx >= r.x && mx < r.x + r.w && my >= r.y && my < r.y + r.h;
}

static void click(void) {
    int h = bar_h();
    int dbl = pit_ticks() - click_at < 450 && mx - click_x < 6 && click_x - mx < 6 &&
              my - click_y < 6 && click_y - my < 6;
    click_at = dbl ? 0 : pit_ticks();
    click_x = mx;
    click_y = my;
    if (overlay_active()) { overlay_click(mx, my); return; }
    note_hide();
    if (menu_open) {
        rect_t m = menu_rect();
        set_menu(0);
        if (inside(m)) {
            int i = (my - m.y - 4) / (g_fh + 16);
            if (i >= 0 && i < MENU_ITEMS && mx >= m.x + 30) menu_pick(i);
            return;
        }
        if (my >= g_sh - h && mx < 100) return;
    }
    if (my >= g_sh - h) {
        if (mx < 100) { set_menu(1); return; }
        int bx = 110, bw = task_w();
        for (int i = 0; i < MAX_WINS; i++) {
            if (!wins[i].used) continue;
            if (mx >= bx && mx < bx + bw) {
                if (i == focused()) { win_dirty(&wins[i]); wins[i].minimized = 1; bar_dirty(); }
                else raise_win(i);
                return;
            }
            bx += bw;
        }
        for (int i = 0; i < tray_n; i++)
            if (inside(tray_r[i])) { tray_note(i); return; }
        return;
    }
    for (int i = norder - 1; i >= 0; i--) {
        int id = order[i];
        win_t *w = &wins[id];
        if (w->minimized || !inside(w->r)) continue;
        desk_focus = 0;
        if (id != focused()) raise_win(id);
        int th = title_h(), bs = th - 8;
        if (my < w->r.y + th) {
            if (mx >= w->r.x + w->r.w - bs - 6) close_win(id);
            else if (mx >= w->r.x + w->r.w - 2 * bs - 10) {
                win_dirty(w);
                w->minimized = 1;
                bar_dirty();
            } else {
                drag = id;
                drag_ox = mx - w->r.x;
                drag_oy = my - w->r.y;
            }
            return;
        }
        rect_t body = win_body(w);
        if (inside(body)) {
            win_dirty(w);
            app_dragging = id;
            app_click(w, body, mx, my, dbl);
        }
        return;
    }
    desk_focus = 1;
    desk_click(mx, my, dbl);
}

static void right_click(void) {
    if (menu_open) set_menu(0);
    note_hide();
    overlay_close();
    if (my >= g_sh - bar_h()) return;
    for (int i = norder - 1; i >= 0; i--) {
        win_t *w = &wins[order[i]];
        if (w->minimized || !inside(w->r)) continue;
        desk_focus = 0;
        if (order[i] != focused()) raise_win(order[i]);
        rect_t body = win_body(w);
        if (inside(body)) { win_dirty(w); app_context(w, body, mx, my); }
        return;
    }
    desk_focus = 1;
    desk_context(mx, my);
}

static void key(int k) {
    int f = focused();
    if (overlay_active()) { overlay_key(k); return; }
    /* a running program owns the keys of its window, Esc included */
    if (term_busy() && !desk_focus && f >= 0 && wins[f].app == APP_TERM) {
        console_push_key(k);
        return;
    }
    if (k == 0x1B) {                    /* Esc: note, menu, window, desktop */
        if (note_on) note_hide();
        else if (menu_open) set_menu(0);
        else if (f >= 0) close_win(f);
        else if (!term_busy()) quit = 1;
        return;
    }
    if (desk_focus || f < 0) { desk_key(k); return; }
    win_dirty(&wins[f]);
    app_key(&wins[f], win_body(&wins[f]), k);
}

static void handle(const event_t *e) {
    if (e->type == EV_KEY) { key(e->key); return; }
    cursor_dirty();
    mx = e->x;
    my = e->y;
    cursor_dirty();
    if (e->type == EV_DOWN) { mbtn = 1; click(); }
    else if (e->type == EV_RDOWN) right_click();
    else if (e->type == EV_UP) { mbtn = 0; drag = app_dragging = -1; desk_release(); }
    else {
        if (menu_open) { rect_t m = menu_rect(); g_dirty(m.x, m.y, m.w, m.h); }
        overlay_move();
        if (!mbtn) return;
        desk_drag(mx, my);
        if (drag >= 0 && wins[drag].used) {
            win_t *w = &wins[drag];
            win_dirty(w);
            w->r.x = mx - drag_ox;
            w->r.y = my - drag_oy;
            if (w->r.y < 0) w->r.y = 0;
            if (w->r.y > g_sh - bar_h() - title_h()) w->r.y = g_sh - bar_h() - title_h();
            win_dirty(w);
        } else if (app_dragging >= 0 && wins[app_dragging].used) {
            win_t *w = &wins[app_dragging];
            app_drag(w, win_body(w), mx, my);
            win_dirty(w);
        }
    }
}

static void drain(void) {
    while (ring_tail != ring_head && !quit) {
        event_t e = ring[ring_tail];
        ring_tail = (ring_tail + 1) % RING;
        handle(&e);
    }
}

/* Called while a command in the terminal is running. may_handle = 0: it is
 * printing (possibly from inside the file system), so only move the pointer
 * and repaint from caches. may_handle = 1: it waits for a key. */
void grfx_yield(int may_handle) {
    static u64 last;
    static int inside_yield;
    if (inside_yield) return;
    if (!may_handle && pit_ticks() - last < 40) return;
    inside_yield = 1;
    last = pit_ticks();
    int redirected = video_is_redirected();
    if (redirected) video_redirect_suspend();
    input_pump();
    if (may_handle) drain();
    else
        while (ring_tail != ring_head && ring[ring_tail].type == EV_MOVE) {
            event_t e = ring[ring_tail];
            ring_tail = (ring_tail + 1) % RING;
            handle(&e);
        }
    for (int i = 0; i < MAX_WINS; i++)
        if (wins[i].used && wins[i].app == APP_TERM && !wins[i].minimized) win_dirty(&wins[i]);
    gx_noio = !may_handle;
    if (may_handle && icon_missed) { icon_missed = 0; g_dirty_all(); }
    if (ndirty) grfx_present();
    gx_noio = 0;
    if (redirected) video_redirect_resume();
    inside_yield = 0;
}

int grfx_run(void) {
    static int running;
    if (running) return -1;
    if (!video_is_ready() || video_get_bpp() != 32) return -2;
    g_sw = (int)video_get_width();
    g_sh = (int)video_get_height();
    if ((u64)g_sw * g_sh > MAX_PIXELS || g_sw < 640 || g_sh < 400) return -3;
    g_fw = (int)video_font_width();
    g_fh = (int)video_font_height();
    front = (volatile u32 *)video_get_fb();
    pitch_px = video_get_pitch() / 4;
    running = 1;

    video_set_hold(1);              /* console output stays off screen */
    memset(wins, 0, sizeof(wins));
    norder = menu_open = quit = mbtn = 0;
    drag = -1;
    nicons = 0;
    icon_used = 0;
    ring_head = ring_tail = 0;
    clip = (rect_t){ 0, 0, g_sw, g_sh };
    mx = g_sw / 2;
    my = g_sh / 2;
    ps2_mouse_set_position(mx, my);
    if (xhci_mouse_ready()) xhci_mouse_set_position(mx, my);

    for (int y = 0; y < g_sh; y++)
        for (int x = 0; x < g_sw; x++) front[(u64)y * pitch_px + x] = 0;
    settings_load();
    {   /* "loading" goes straight to the screen */
        g_fill(0, 0, g_sw, g_sh, 0);
        g_text((g_sw - 15 * g_fw) / 2, g_sh / 2, "Starting GRFX...", 0xFFFFFF, g_sw);
        for (int y = g_sh / 2; y < g_sh / 2 + g_fh; y++)
            for (int x = 0; x < g_sw; x++) front[(u64)y * pitch_px + x] = back[(u64)y * g_sw + x];
    }
    wall_load();
    term_reset();
    overlay_close();
    desk_focus = 1;
    app_dragging = -1;
    syscall_set_mmap_end(0x08000000ULL);    /* programs stay below our buffers */
    desk_reload();

    int minute = -1;
    u64 last_clock = 0;
    while (!quit) {
        input_pump();
        drain();
        if (icon_missed) { icon_missed = 0; g_dirty_all(); }
        term_pending();             /* outside handle(): it may block */
        if (pit_ticks() - last_clock > 1000) {
            rtc_time_t t;
            last_clock = pit_ticks();
            if (rtc_read(&t) == 0 && t.minute != minute) { minute = t.minute; bar_dirty(); }
            if (net_state() != net_shown) bar_dirty();   /* cable, dhcp */
        }
        if (!quit && ndirty) grfx_present();
        net_poll();                 /* the network stays alive */
        hlt();                      /* sleep until the next timer tick */
    }
    syscall_set_mmap_end(0x0E000000ULL);
    video_set_hold(0);              /* the console comes back as it was */
    running = 0;
    return 0;
}
