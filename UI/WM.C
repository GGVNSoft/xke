#include "WM.H"
#include "VIDEO.H"
#include "GFX.H"
#include "CONSOLE.H"
#include "PIT.H"
#include "PS2.H"
#include "XHCI_HID.H"
#include "AUTH.H"
#include "PRINTF.H"
#include "STRING.H"

#define WM_WALL_CACHE 0x00C00000ULL
#define WM_FRAME_MS   16
#define WM_ICON_SLOT  0x40000UL
#define WM_ICON_BASE  0x01000000ULL

enum { ICON_FOLDER = 0, ICON_COMPUTER, ICON_HOME, ICON_TERMINAL,
       ICON_LOCK, ICON_OK, ICON_COUNT };
static const char *icon_paths[ICON_COUNT] = {
    "/MEDIA/ICONS/FOLDER.qoi", "/MEDIA/ICONS/COMPUTER.qoi",
    "/MEDIA/ICONS/HOME.qoi", "/MEDIA/ICONS/TERMINAL.qoi",
    "/MEDIA/ICONS/LOCK.qoi", "/MEDIA/ICONS/OK.qoi"
};
static u32 icon_w[ICON_COUNT], icon_h[ICON_COUNT];
static int icon_ok[ICON_COUNT];
static u8 *icon_data(int i) { return (u8 *)(u64)(WM_ICON_BASE + (u64)i * WM_ICON_SLOT); }

typedef struct {
    int x, y, w, h;
    const char *title;
    u32 accent;
    int kind;
} wm_win_t;

enum { WIN_LOGIN = 0, WIN_MONITOR, WIN_FILES, WIN_COUNT };

static wm_win_t wins[WIN_COUNT];
static int focus_win = WIN_LOGIN;
static int dragging = -1;
static int mouse_down = 0;
static u32 frames_total;
static int fps_current;
static int wall_ready;
static u8 *wall_cache = (u8 *)(u64)WM_WALL_CACHE;

static u8 cursor[16 * 16 * 4];
static u32 cursor_w = 16, cursor_h = 16;
static int cursor_ok;

#define C_SHADOW  0x05080Cu
#define C_PANEL   0x0A1830u
#define C_FIELD   0x10243Au
#define C_TEXT    0xFFFFFFu
#define C_DIM     0xA8B8CCu

static void rect(int x, int y, int w, int h, u32 color) {
    video_fill_rect((u32)(x < 0 ? 0 : x), (u32)(y < 0 ? 0 : y),
                    (u32)((x < 0 ? 0 : x) + w),
                    (u32)((y < 0 ? 0 : y) + h), color);
}

static void frame_rect(int x, int y, int w, int h, u32 color) {
    rect(x, y, w, 1, color);
    rect(x, y + h - 1, w, 1, color);
    rect(x, y, 1, h, color);
    rect(x + w - 1, y, 1, h, color);
}

static void text(int x, int y, const char *s, u32 fg, u32 bg) {
    u32 fw = video_font_width();
    while (s && *s) {
        video_draw_glyph(psf_ascii_glyph((u8)*s++), (u32)x, (u32)y, fg, bg);
        x += (int)fw;
    }
}

static int draw_dec(int x, int y, int v, u32 fg, u32 bg) {
    char buf[16];
    int n = 0;
    if (v == 0) buf[n++] = '0';
    while (v > 0 && n < 15) { buf[n++] = (char)('0' + v % 10); v /= 10; }
    for (int i = n - 1; i >= 0; i--) {
        char one[2] = { buf[i], 0 };
        text(x, y, one, fg, bg);
        x += (int)video_font_width();
    }
    return x;
}

static void wm_layout(void) {
    int w = (int)video_get_width(), h = (int)video_get_height();
    int bar = 36;
    wins[WIN_LOGIN].w = w < 800 ? w - 40 : 470;
    wins[WIN_LOGIN].h = h < 560 ? h - bar - 40 : 330;
    wins[WIN_LOGIN].x = (w - wins[WIN_LOGIN].w) / 4;
    wins[WIN_LOGIN].y = (h - bar - wins[WIN_LOGIN].h) / 3;
    wins[WIN_LOGIN].title = "G0VLogon - Xeno";
    wins[WIN_LOGIN].accent = 0x4A90D9u;
    wins[WIN_LOGIN].kind = WIN_LOGIN;

    wins[WIN_MONITOR].w = w < 900 ? 280 : 350;
    wins[WIN_MONITOR].h = 230;
    wins[WIN_MONITOR].x = w - wins[WIN_MONITOR].w - 36;
    wins[WIN_MONITOR].y = 56;
    wins[WIN_MONITOR].title = "System Monitor";
    wins[WIN_MONITOR].accent = 0x2FBF71u;
    wins[WIN_MONITOR].kind = WIN_MONITOR;

    wins[WIN_FILES].w = w < 900 ? 320 : 430;
    wins[WIN_FILES].h = 190;
    wins[WIN_FILES].x = (w - wins[WIN_FILES].w) / 2 + 60;
    wins[WIN_FILES].y = h - bar - wins[WIN_FILES].h - 24;
    wins[WIN_FILES].title = "Xeno Files - MEDIA";
    wins[WIN_FILES].accent = 0xD4A43Cu;
    wins[WIN_FILES].kind = WIN_FILES;
}

void wm_init(void) {
    frames_total = 0;
    fps_current = 0;
    focus_win = WIN_LOGIN;
    dragging = -1;
    mouse_down = 0;
    wm_layout();
    for (int i = 0; i < ICON_COUNT; i++) {
        icon_ok[i] = (gfx_qoi_decode(icon_paths[i], icon_data(i), WM_ICON_SLOT,
                                     &icon_w[i], &icon_h[i]) == 0);
    }

    cursor_ok = (gfx_raw_load("/MEDIA/CURSOR.RAW", cursor, sizeof(cursor),
                              &cursor_w, &cursor_h) == 0);
    ps2_mouse_set_position((int)video_get_width() / 2,
                           (int)video_get_height() / 2);

    u64 bytes = (u64)video_get_height() * video_get_pitch();
    if (bytes <= 0x400000u && gfx_bmp_draw("/MEDIA/WALLPAPER.BMP", 0, 0,
                                           (int)video_get_width(),
                                           (int)video_get_height()) == 0) {
        memcpy(wall_cache, (void *)video_get_draw_fb(), (u64)bytes);
        wall_ready = 1;
    } else {
        wall_ready = 0;
    }
    video_mark_dirty(0, 0, video_get_width(), video_get_height());
    video_flip();
}

int wm_fps(void) { return fps_current; }

static void wm_background(void) {
    u32 w = video_get_width(), h = video_get_height();
    u64 bytes = (u64)h * video_get_pitch();
    if (wall_ready && bytes <= 0x400000u) {
        memcpy((void *)video_get_draw_fb(), wall_cache, bytes);
        video_mark_dirty(0, 0, w, h);
        return;
    }
    for (u32 y = 0; y < h; y++)
        rect(0, (int)y, (int)w, 1, y < h / 2 ? 0x235B92u : 0x091D3Au);
}

static void wm_desktop_icons(void) {
    static const char *labels[] = { "Files", "PC", "Home", "Term" };
    static const int icons[] = { ICON_FOLDER, ICON_COMPUTER, ICON_HOME, ICON_TERMINAL };
    int x = 24;
    for (int i = 0; i < 4; i++) {
        rect(x + 4, 68, 56, 56, 0x071422u);
        if (icon_ok[icons[i]])
            gfx_raw_draw_scaled(icon_data(icons[i]), icon_w[icons[i]], icon_h[icons[i]],
                                x + 8, 72, 48, 48);
        text(x + 2, 128, labels[i], C_TEXT, C_PANEL);
        x += 76;
    }
}

static void wm_login_content(wm_win_t *win) {
    int x = win->x, y = win->y;
    gfx_bmp_draw("/MEDIA/USERD.BMP", x + 20, y + 54, 72, 72);
    if (icon_ok[ICON_LOCK])
        gfx_raw_draw_scaled(icon_data(ICON_LOCK), icon_w[ICON_LOCK], icon_h[ICON_LOCK],
                            x + win->w - 62, y + 54, 40, 40);
    text(x + 104, y + 60, auth_is_logged_in() ? auth_username() : "guest", C_TEXT, C_PANEL);
    text(x + 104, y + 82, "SYSX / XDRV session", C_DIM, C_PANEL);

    int fy = y + win->h - 126;
    rect(x + 20, fy, win->w - 40, 30, C_FIELD);
    frame_rect(x + 20, fy, win->w - 40, 30, 0x38618Cu);
    text(x + 30, fy + 9, "Password", C_DIM, C_FIELD);
    text(x + 120, fy + 9, "************", C_TEXT, C_FIELD);

    int by = fy + 46;
    rect(x + 20, by, 110, 32, win->accent);
    text(x + 52, by + 10, "Log in", C_TEXT, win->accent);
    rect(x + 140, by, 96, 32, 0x182A40u);
    frame_rect(x + 140, by, 96, 32, 0x38618Cu);
    text(x + 166, by + 10, "Cancel", C_DIM, 0x182A40u);
}

static void wm_monitor_content(wm_win_t *win) {
    int x = win->x, y = win->y;
    text(x + 14, y + 46, "CPU   GRAPHICS   NET", C_DIM, C_PANEL);
    u32 t = (u32)pit_ticks();
    static const char *names[] = { "CPU", "GPU", "NET", "FS" };
    for (int i = 0; i < 4; i++) {
        int by = y + 76 + i * 30;
        int pct = (int)((t / 7u + (u32)i * 23u) % 101u);
        text(x + 14, by, names[i], C_TEXT, C_PANEL);
        rect(x + 64, by, 200, 14, C_FIELD);
        rect(x + 64, by, 2 * pct, 14, win->accent);
    }
    text(x + 14, y + win->h - 30, "GOP framebuffer / software WM", C_DIM, C_PANEL);
}

static void wm_files_content(wm_win_t *win) {
    static const char *names[] = { "FOLDER.qoi", "HOME.qoi", "IMAGE.qoi", "TEXT.qoi" };
    int x = win->x + 14, y = win->y + 50;
    for (int i = 0; i < 4; i++) {
        if (icon_ok[ICON_FOLDER])
            gfx_raw_draw_scaled(icon_data(ICON_FOLDER), icon_w[ICON_FOLDER], icon_h[ICON_FOLDER],
                                x + i * 96, y, 40, 40);
        text(x + i * 96 - 8, y + 46, names[i], C_DIM, C_PANEL);
    }
    text(win->x + 14, win->y + win->h - 28, "/MEDIA/ICONS - Xeno assets", C_DIM, C_PANEL);
}

static void wm_draw_window(int index) {
    wm_win_t *win = &wins[index];
    rect(win->x + 6, win->y + 6, win->w, win->h, C_SHADOW);
    rect(win->x, win->y, win->w, win->h, C_PANEL);
    frame_rect(win->x, win->y, win->w, win->h,
               index == focus_win ? win->accent : 0x35506Fu);

    for (int yy = 1; yy < 32; yy++) {
        int shade = (yy * 40) / 32;
        u32 c = ((win->accent >> 16) & 0xFF) + shade;
        if (c > 255) c = 255;
        rect(win->x + 1, win->y + yy, win->w - 2, 1,
             (c << 16) | (win->accent & 0xFFFFu));
    }
    text(win->x + 12, win->y + 9, win->title, C_TEXT, win->accent);
    text(win->x + win->w - 26, win->y + 9, "x", C_TEXT, win->accent);
    rect(win->x, win->y + 32, win->w, 1, 0x35506Fu);

    if (win->kind == WIN_LOGIN) wm_login_content(win);
    else if (win->kind == WIN_MONITOR) wm_monitor_content(win);
    else wm_files_content(win);
}

static void wm_taskbar(void) {
    int w = (int)video_get_width(), h = (int)video_get_height();
    rect(0, h - 36, w, 36, 0x071422u);
    rect(0, h - 36, w, 2, 0x4A90D9u);
    if (icon_ok[ICON_OK])
        gfx_raw_draw_scaled(icon_data(ICON_OK), icon_w[ICON_OK], icon_h[ICON_OK],
                            10, h - 30, 22, 22);
    text(40, h - 25, "Xeno WM  x86-64", C_TEXT, 0x071422u);
    text(220, h - 25, "FPS", C_DIM, 0x071422u);
    draw_dec(252, h - 25, fps_current, C_TEXT, 0x071422u);
    int mx = 640, my = 400;
    ps2_mouse_position(&mx, &my);
    text(w - 260, h - 25, "XY", C_DIM, 0x071422u);
    int cx = draw_dec(w - 240, h - 25, mx, C_TEXT, 0x071422u);
    draw_dec(cx + 8, h - 25, my, C_TEXT, 0x071422u);
}

static void wm_draw_cursor(void) {
    if (!cursor_ok) return;
    int x = 640, y = 400;
    ps2_mouse_position(&x, &y);
    gfx_raw_draw(cursor, cursor_w, cursor_h, x, y);
}

void wm_login_show(void) {
    wm_layout();
    if (!cursor_ok)
        cursor_ok = (gfx_raw_load("/MEDIA/CURSOR.RAW", cursor, sizeof(cursor),
                                  &cursor_w, &cursor_h) == 0);
    if (wall_ready) {
        wm_background();
    } else if (gfx_bmp_draw("/MEDIA/WALLPAPER.BMP", 0, 0,
                            (int)video_get_width(),
                            (int)video_get_height()) != 0) {
        wm_background();
    }
    wm_draw_window(WIN_LOGIN);
    wm_draw_cursor();
    video_flip();
}

int wm_run(u32 max_frames) {
    wm_init();
    u32 frames = 0;
    u32 fps_start = (u32)pit_ticks();
    u32 last_frame = fps_start;
    int done = 0;

    while (!done) {
        int dx = 0, dy = 0, buttons = 0;
        ps2_mouse_poll(&dx, &dy, &buttons);

        int key = xhci_hid_poll();
        if (!key) key = ps2_poll();
        if (key == 0x1B || key == 0x03) break;
        {
            int mx = 640, my = 400;
            ps2_mouse_position(&mx, &my);
            if (key == KEY_RIGHT) mx += 16;
            if (key == KEY_LEFT) mx -= 16;
            if (key == KEY_DOWN) my += 16;
            if (key == KEY_UP) my -= 16;
            if (mx < 0) mx = 0;
            if (my < 0) my = 0;
            if ((u32)mx >= video_get_width()) mx = (int)video_get_width() - 1;
            if ((u32)my >= video_get_height()) my = (int)video_get_height() - 1;
            ps2_mouse_set_position(mx, my);
        }

        if ((buttons & 1) && !mouse_down) {
            int mx = 0, my = 0;
            ps2_mouse_position(&mx, &my);
            for (int i = 0; i < WIN_COUNT; i++) {
                if (mx >= wins[i].x && mx < wins[i].x + wins[i].w &&
                    my >= wins[i].y && my < wins[i].y + 32) {
                    focus_win = i;
                    dragging = i;
                    break;
                }
            }
        }
        if (!(buttons & 1)) dragging = -1;
        mouse_down = buttons & 1;
        if (dragging >= 0 && (dx || dy)) {
            wins[dragging].x += dx;
            wins[dragging].y += dy;
        }

        u32 now = (u32)pit_ticks();
        if (now - last_frame < WM_FRAME_MS) continue;
        last_frame = now;

        wm_background();
        wm_desktop_icons();
        for (int i = 0; i < WIN_COUNT; i++)
            if (i != focus_win) wm_draw_window(i);
        wm_draw_window(focus_win);
        wm_taskbar();
        wm_draw_cursor();
        video_flip();

        frames++;
        frames_total++;
        if (max_frames && frames_total >= max_frames) done = 1;
        if (now - fps_start >= 1000) {
            fps_current = (int)((frames * 1000u) / (now - fps_start));
            kprintf("[wm] fps=%u frames=%u\n", (unsigned)fps_current, frames);
            fps_start = now;
            frames = 0;
        }
    }

    kprintf("[wm] done frames=%u fps=%u\n", (unsigned)frames_total,
            (unsigned)fps_current);
    console_clear();
    console_printf("wm: %u frames, %u fps\n", (unsigned)frames_total,
                   (unsigned)fps_current);
    return 0;
}
