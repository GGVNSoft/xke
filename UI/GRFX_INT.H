/* shared between GRFX.C (screen, input, desktop) and GRFXAPP.C (windows) */
#pragma once
#include "TYPES.H"

typedef struct { int x, y, w, h; } rect_t;

enum { APP_FILES, APP_TERM, APP_ICONS, APP_DISPLAY, APP_ABOUT, APP_TEXT, APP_IMAGE };

typedef struct {
    int used, app, minimized;
    rect_t r;                       /* whole window, title bar included */
    char title[64];
    char path[256];                 /* directory or opened file */
    int scroll, sel;
} win_t;

typedef struct {
    int style;                      /* 0 = 1995, 1 = 2009 */
    int wall;                       /* 1..3, 0 = plain colour */
} grfx_cfg_t;

extern grfx_cfg_t gcfg;
extern int g_sw, g_sh, g_fw, g_fh;  /* screen and font cell */

/* drawing: always into the back buffer, clipped to the current rect */
void g_fill(int x, int y, int w, int h, u32 rgb);
void g_blend(int x, int y, int w, int h, u32 rgb, int alpha);
void g_grad(int x, int y, int w, int h, u32 top, u32 bottom);
void g_bevel(int x, int y, int w, int h, int sunken);
void g_image(int x, int y, int w, int h, const u32 *argb);
int  g_text(int x, int y, const char *utf8, u32 rgb, int max_w);
int  g_text_w(const char *utf8);
void g_icon(int x, int y, int size, const char *name);
int  g_clip_push(int x, int y, int w, int h, rect_t *old);
void g_clip_pop(const rect_t *old);
void g_button(int x, int y, int w, int h, const char *label, int down);

void g_dirty(int x, int y, int w, int h);
void g_dirty_all(void);

void grfx_open(int app, const char *path);
void grfx_apply_settings(void);     /* reload wallpaper, save GRFX.INI */
void grfx_present(void);            /* push dirty rects to the screen */
u8  *grfx_filebuf(u32 *cap);        /* scratch for whole files */
u32 *grfx_rowbuf(void);

void app_draw(win_t *w, rect_t body, int focused);
void app_click(win_t *w, rect_t body, int mx, int my);
void app_key(win_t *w, rect_t body, int key);
void app_opened(win_t *w);
