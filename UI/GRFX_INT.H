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
    int anchor;                     /* first row of a drag selection */
    u8 mark[32];                    /* selected rows, one bit each */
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
void app_click(win_t *w, rect_t body, int mx, int my, int dbl);
void app_drag(win_t *w, rect_t body, int mx, int my);
void app_context(win_t *w, rect_t body, int mx, int my);
void app_key(win_t *w, rect_t body, int key);
void app_opened(win_t *w);

int  gx_bar_h(void);
extern int gx_noio;                 /* 1: draw from caches, no disk access */

/* GRFXDESK.C */
void desk_reload(void);
void desk_draw(void);
void desk_click(int x, int y, int dbl);
void desk_drag(int x, int y);
void desk_release(void);
void desk_context(int x, int y);
void desk_key(int key);
int  overlay_active(void);
void overlay_draw(int mx, int my);
void overlay_click(int x, int y);
void overlay_move(void);
void overlay_key(int key);
void overlay_close(void);
void gx_notice(const char *title, const char *msg);
void ctx_begin(const char *dir);
void ctx_add(const char *path, int is_dir);
void ctx_popup(int x, int y);
void overlay_delete(void);          /* confirm, then delete the picked files */
void g_image_opaque(int x, int y, int w, int h, const u32 *src);
int  gx_ends_with(const char *s, const char *ext);
int  gx_is_text(const char *name);
const char *gx_file_icon(const char *name, int dir);
void gx_join(char *out, u32 cap, const char *dir, const char *name);
void gx_open_path(const char *path, int is_dir);

/* programs: started from the main loop, inside the terminal window */
void gx_run_program(const char *elf, const char *arg);
void gx_files_changed(void);

/* terminal (GRFXAPP.C) and what it needs from the screen side */
int  term_busy(void);
void term_queue(const char *elf, const char *arg);
void term_pending(void);            /* runs a queued command, if any */
void term_reset(void);
void grfx_yield(int may_handle);    /* keep the desktop alive meanwhile */
