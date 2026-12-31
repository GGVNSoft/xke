#pragma once
#include "TYPES.H"
#include "PSF.H"

typedef struct {
    u64  fb_addr;
    u32  width;
    u32  height;
    u32  pitch;
    u32  bpp;
} VIDEO_INFO;

int  video_init(const VIDEO_INFO *info, const u8 *font_data, u32 font_len);
int  video_is_ready(void);
int  video_set_font(const u8 *data, u32 len);


void video_put_pixel(u32 x, u32 y, u32 color);
void video_fill(u32 color);
void video_fill_rect(u32 x0, u32 y0, u32 x1, u32 y1, u32 color);
void video_scroll_up(u32 pixels, u32 bg_color);
void video_draw_glyph(u32 glyph_index, u32 x, u32 y, u32 fg, u32 bg);

/* glyph atlas — precomputed bitmaps for fast text */
int  video_glyph_atlas_build(void);
void video_glyph_atlas_invalidate(void);
void video_draw_glyph_fast(u32 glyph_index, u32 x, u32 y, u32 fg, u32 bg);


u64  video_get_fb(void);
u64  video_get_draw_fb(void);
u32  video_get_width(void);
u32  video_get_height(void);
u32  video_get_pitch(void);
u32  video_get_bpp(void);
u32  video_font_width(void);
u32  video_font_height(void);
u8   psf_ascii_glyph(u8 c);

void video_mark_dirty(u32 x0, u32 y0, u32 x1, u32 y1);
void video_set_back_buffer(u8 *back);
void video_flip(void);
/* draw into `surface` (w x h, 32 bpp) until redirect_off; on_flip runs
 * wherever the screen would have been updated */
void video_redirect(u32 *surface, u32 w, u32 h, void (*on_flip)(void));
void video_redirect_off(void);
int  video_is_redirected(void);
void video_redirect_suspend(void);
void video_redirect_resume(void);
void video_set_hold(int hold);   /* 1: draw off screen only */
int  video_is_double_buffered(void);
void video_clear_line(u32 y, u32 h, u32 color);

u32  video_unicode_glyph(u32 codepoint);
/* 1 bit per pixel bitmap of a glyph in the current font, MSB left */
const u8 *video_glyph_rows(u32 glyph_index, u32 *bytes_per_row);
