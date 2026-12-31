#include "VIDEO.H"
#include "STRING.H"
#include "STDLIB.H"

static VIDEO_INFO vid;
static PSF_FONT   font;
static u32        bytes_per_px;
static u8 *fb_target;
static u8 *fb_back = 0;
static int double_buffered = 0;
static VIDEO_INFO screen_vid;
static u8 *screen_target;
static int screen_double, redirected;
static void (*redirect_flip)(void);


#define DIRTY_MAX 32
typedef struct { u16 x0, y0, x1, y1; } DIRTY_RECT;
static DIRTY_RECT dirty_ring[DIRTY_MAX];
static u32        dirty_count = 0;

void video_mark_dirty(u32 x0, u32 y0, u32 x1, u32 y1) {
    if (!double_buffered) return;
    if (x1 > vid.width)  x1 = vid.width;
    if (y1 > vid.height) y1 = vid.height;
    if (x0 >= x1 || y0 >= y1) return;
    if (dirty_count >= DIRTY_MAX) {
        DIRTY_RECT b = dirty_ring[0];
        for (u32 i = 1; i < dirty_count; i++) {
            if (dirty_ring[i].x0 < b.x0) b.x0 = dirty_ring[i].x0;
            if (dirty_ring[i].y0 < b.y0) b.y0 = dirty_ring[i].y0;
            if (dirty_ring[i].x1 > b.x1) b.x1 = dirty_ring[i].x1;
            if (dirty_ring[i].y1 > b.y1) b.y1 = dirty_ring[i].y1;
        }
        dirty_ring[0] = b;
        dirty_count = 1;
    }
    dirty_ring[dirty_count].x0 = (u16)x0;
    dirty_ring[dirty_count].y0 = (u16)y0;
    dirty_ring[dirty_count].x1 = (u16)x1;
    dirty_ring[dirty_count].y1 = (u16)y1;
    dirty_count++;
}


static int video_ready = 0;

int video_init(const VIDEO_INFO *info, const u8 *font_data, u32 font_len) {
    vid = *info;
    bytes_per_px = info->bpp / 8;
    fb_target = (u8 *)(u64)vid.fb_addr;
    fb_back = 0;
    double_buffered = 0;
    dirty_count = 0;
    int rc = psf_init(&font, font_data, font_len);
    video_ready = (rc == 0);
    return rc;
}

int video_is_ready(void) { return video_ready; }


void video_put_pixel(u32 x, u32 y, u32 color) {
    if (x >= vid.width || y >= vid.height) return;
    volatile u8 *p = (volatile u8 *)fb_target + y * vid.pitch + x * bytes_per_px;
    switch (vid.bpp) {
        case 32: *(volatile u32 *)p = color; break;
        case 24:
            p[0] = color & 0xFF;
            p[1] = (color >> 8) & 0xFF;
            p[2] = (color >> 16) & 0xFF;
            break;
        case 16: {
            u16 c = (u16)((((color >> 19) & 0x1F) << 11) |
                          (((color >> 10) & 0x3F) << 5)  |
                          ((color >> 3)  & 0x1F));
            *(volatile u16 *)p = c;
        } break;
    }
    video_mark_dirty(x, y, x + 1, y + 1);
}


void video_fill(u32 color) {
    u32 W = vid.width, H = vid.height, P = vid.pitch;
    video_mark_dirty(0, 0, W, H);
    volatile u8 *fb = (volatile u8 *)fb_target;

    if (vid.bpp == 32) {

        for (u32 y = 0; y < H; y++) {
            volatile u32 *row = (volatile u32 *)(fb + y * P);
            for (u32 x = 0; x < W; x++) row[x] = color;
        }
    } else if (vid.bpp == 24) {
        u8 b = color & 0xFF, g = (color >> 8) & 0xFF, r = (color >> 16) & 0xFF;
        for (u32 y = 0; y < H; y++) {
            volatile u8 *row = fb + y * P;
            for (u32 x = 0; x < W; x++) {
                row[x * 3 + 0] = b;
                row[x * 3 + 1] = g;
                row[x * 3 + 2] = r;
            }
        }
    } else {
        for (u32 y = 0; y < H; y++)
            for (u32 x = 0; x < W; x++)
                video_put_pixel(x, y, color);
    }
}


void video_fill_rect(u32 x0, u32 y0, u32 x1, u32 y1, u32 color) {
    if (x1 > vid.width)  x1 = vid.width;
    if (y1 > vid.height) y1 = vid.height;
    if (x0 >= x1 || y0 >= y1) return;
    video_mark_dirty(x0, y0, x1, y1);

    volatile u8 *fb = (volatile u8 *)fb_target;

    if (vid.bpp == 32) {
        for (u32 y = y0; y < y1; y++) {
            volatile u32 *row = (volatile u32 *)(fb + y * vid.pitch);
            for (u32 x = x0; x < x1; x++) row[x] = color;
        }
    } else if (vid.bpp == 24) {
        u8 b = color & 0xFF, g = (color >> 8) & 0xFF, r = (color >> 16) & 0xFF;
        for (u32 y = y0; y < y1; y++) {
            volatile u8 *row = fb + y * vid.pitch;
            for (u32 x = x0; x < x1; x++) {
                row[x * 3 + 0] = b;
                row[x * 3 + 1] = g;
                row[x * 3 + 2] = r;
            }
        }
    } else {
        for (u32 y = y0; y < y1; y++)
            for (u32 x = x0; x < x1; x++)
                video_put_pixel(x, y, color);
    }
}


void video_scroll_up(u32 pixels, u32 bg_color) {
    if (pixels == 0) return;
    if (pixels >= vid.height) { video_fill(bg_color); return; }
    video_mark_dirty(0, 0, vid.width, vid.height - pixels);

    u32 P = vid.pitch;
    u32 H = vid.height;
    u32 W = vid.width;
    u32 row_bytes = W * bytes_per_px;
    u32 rows = H - pixels;
    volatile u8 *fb = (volatile u8 *)fb_target;


    if (bytes_per_px == 4) {
        u32 copy = W * 4;
        for (u32 y = 0; y < rows; y++)
            memcpy((void *)(fb + y * P), (void *)(fb + (y + pixels) * P), copy);
    } else {
        for (u32 y = 0; y < rows; y++)
            memcpy((void *)(fb + y * P), (void *)(fb + (y + pixels) * P), row_bytes);
    }


    video_fill_rect(0, H - pixels, W, H, bg_color);
}


void video_draw_glyph(u32 glyph_index, u32 x, u32 y, u32 fg, u32 bg) {
    if (glyph_index >= font.num_glyphs) return;

    const u8 *g = font.glyph_data + glyph_index * font.glyph_bytes;
    u32 fw = font.width;
    u32 fh = font.height;
    video_mark_dirty(x, y, x + fw, y + fh);

    if (x + fw > vid.width || y + fh > vid.height) {

        for (u32 row = 0; row < fh; row++)
            for (u32 col = 0; col < fw; col++) {
                u8 byte = g[row * font.row_bytes + col / 8];
                video_put_pixel(x + col, y + row,
                                (byte & (0x80u >> (col & 7))) ? fg : bg);
            }
        return;
    }

    volatile u8 *base = (volatile u8 *)fb_target + y * vid.pitch + x * bytes_per_px;

    for (u32 row = 0; row < fh; row++) {
        volatile u8 *line = base + row * vid.pitch;
        for (u32 col = 0; col < fw; col++) {
            u8 byte = g[row * font.row_bytes + col / 8];
            u32 color = (byte & (0x80u >> (col & 7))) ? fg : bg;
            volatile u8 *p = line + col * bytes_per_px;
            switch (vid.bpp) {
                case 32: *(volatile u32 *)p = color; break;
                case 24:
                    p[0] = color & 0xFF;
                    p[1] = (color >> 8) & 0xFF;
                    p[2] = (color >> 16) & 0xFF;
                    break;
                case 16: {
                    u16 c = (u16)((((color >> 19) & 0x1F) << 11) |
                                  (((color >> 10) & 0x3F) << 5)  |
                                  ((color >> 3)  & 0x1F));
                    *(volatile u16 *)p = c;
                } break;
            }
        }
    }
}


u64  video_get_fb(void)      { return vid.fb_addr; }
u64  video_get_draw_fb(void) { return (u64)fb_target; }
u32  video_get_width(void)   { return vid.width;   }
u32  video_get_height(void)  { return vid.height;  }
u32  video_get_pitch(void)   { return vid.pitch;   }
u32  video_get_bpp(void)     { return vid.bpp;     }
u32  video_font_width(void)  { return font.width;  }
u32  video_font_height(void) { return font.height; }
u8   psf_ascii_glyph(u8 c)   { return font.ascii_to_glyph[c & 0x7F]; }

u32 video_unicode_glyph(u32 cp) {
    if (cp < 128) return font.ascii_to_glyph[cp];
    u32 g = psf_lookup_unicode(&font, cp);
    return g ? g : font.ascii_to_glyph['?'];
}

void video_set_back_buffer(u8 *back) {
    if (!back) {
        fb_back = 0;
        double_buffered = 0;
        fb_target = (u8 *)(u64)vid.fb_addr;
        dirty_count = 0;
        return;
    }
    fb_back = back;
    u32 bytes = vid.height * vid.pitch;
    memcpy(fb_back, (void *)(u64)vid.fb_addr, bytes);
    double_buffered = 1;
    fb_target = fb_back;
    dirty_count = 0;
}

static int held;

void video_set_hold(int hold) {
    held = hold;
    if (!hold) {
        video_mark_dirty(0, 0, vid.width, vid.height);
        video_flip();
    }
}

void video_flip(void) {
    if (redirected) {
        if (redirect_flip) redirect_flip();
        return;
    }
    if (held || !double_buffered || !fb_back) return;
    u32 P = vid.pitch;
    u32 bpp = bytes_per_px;
    for (u32 i = 0; i < dirty_count; i++) {
        u32 x0 = dirty_ring[i].x0, y0 = dirty_ring[i].y0;
        u32 x1 = dirty_ring[i].x1, y1 = dirty_ring[i].y1;
        u32 row_bytes = (x1 - x0) * bpp;
        for (u32 y = y0; y < y1; y++) {
            memcpy((void *)((u8 *)(u64)vid.fb_addr + y * P + x0 * bpp),
                   (void *)(fb_back + y * P + x0 * bpp), row_bytes);
        }
    }
    dirty_count = 0;
}

int video_is_double_buffered(void) { return double_buffered; }

void video_clear_line(u32 y, u32 h, u32 color) { video_fill_rect(0, y, vid.width, y + h, color); }

/* Re-init the active PSF font without touching the framebuffer state.
 * Returns 0 on success, psf_init error code otherwise. */
int video_set_font(const u8 *data, u32 len) {
    PSF_FONT newf;
    int rc = psf_init(&newf, data, len);
    if (rc != 0) return rc;
    font = newf;
    return 0;
}

/* ---- glyph atlas: fast text rendering -------------------------------- *
 * video_draw_glyph() paints one glyph bit-by-bit (128 iterations for an
 * 8x16 glyph, each with an `if (bit) fg else bg`).  Text in GRAFIX is
 * mostly small labels, and the loop dominated the frame budget.
 *
 * The atlas precomputes an RGBA (well, 32-bit color, bpp=32) bitmap for
 * every glyph in the current font, in the form [fg=white, bg=black] 1-bit
 * mask.  Rendering becomes a memcpy-per-row with a fast blend.
 *
 * Atlas layout: 256 glyphs × glyph_w*4 bytes × glyph_h.  For 8x16 font
 * that is 256 * 32 * 16 = 128 KB.  Allocated once; freed/rebuilt only if
 * the font changes.  */

static u32 *atlas_bitmap = 0;      /* glyphs pre-rendered as 32-bit pixels */
static u32  atlas_glyph_w = 0;
static u32  atlas_glyph_h = 0;
static u32  atlas_glyph_count = 0;

/* Build atlas for the *current* PSF font.  Idempotent. */
int video_glyph_atlas_build(void) {
    if (atlas_bitmap && atlas_glyph_w == font.width &&
        atlas_glyph_h == font.height && atlas_glyph_count == font.num_glyphs)
        return 0;                  /* already up-to-date */

    if (atlas_bitmap) { free(atlas_bitmap); atlas_bitmap = 0; }

    u32 gw = font.width, gh = font.height, gn = font.num_glyphs;
    if (gn > 256) gn = 256;         /* cap: we only need printable range */
    u32 total = gn * gw * gh;
    atlas_bitmap = (u32 *)malloc((u64)total * 4);
    if (!atlas_bitmap) return -1;

    /* Render each glyph as 1-bit: 0xFFFFFFFF for fg, 0x00000000 for bg.
     * Actual colours are blended at draw time. */
    for (u32 g = 0; g < gn; g++) {
        const u8 *gdata = font.glyph_data + g * font.glyph_bytes;
        u32 *dst = atlas_bitmap + g * gw * gh;
        for (u32 row = 0; row < gh; row++) {
            for (u32 col = 0; col < gw; col++) {
                u8 byte = gdata[row * font.row_bytes + col / 8];
                *dst++ = (byte & (0x80u >> (col & 7))) ? 0xFFFFFFFFu : 0u;
            }
        }
    }
    atlas_glyph_w = gw;
    atlas_glyph_h = gh;
    atlas_glyph_count = gn;
    return 0;
}

/* Draw one glyph using the atlas.  fg/bg are 0x00RRGGBB. */
void video_draw_glyph_fast(u32 glyph_index, u32 x, u32 y, u32 fg, u32 bg) {
    if (!atlas_bitmap || glyph_index >= atlas_glyph_count) {
        video_draw_glyph(glyph_index, x, y, fg, bg);
        return;
    }
    u32 gw = atlas_glyph_w, gh = atlas_glyph_h;
    const u32 *src = atlas_bitmap + glyph_index * gw * gh;
    video_mark_dirty(x, y, x + gw, y + gh);

    /* blend row by row: each pixel is (bit * fg) | (~bit * bg) */
    for (u32 row = 0; row < gh; row++) {
        if (y + row >= vid.height) break;
        volatile u8 *line = (volatile u8 *)(u64)fb_target + (y + row) * vid.pitch;
        for (u32 col = 0; col < gw; col++) {
            if (x + col >= vid.width) break;
            u32 mask = *src++;
            u32 pix = (mask & fg) | (~mask & bg);
            if (bytes_per_px == 4) {
                *(volatile u32 *)(line + (x + col) * 4) = pix;
            } else {
                /* fallback for non-32bpp — use slow path */
                video_put_pixel(x + col, y + row, pix);
            }
        }
    }
}

/* Invalidate atlas (e.g. when font changed via console_set_font). */
void video_glyph_atlas_invalidate(void) {
    if (atlas_bitmap) { free(atlas_bitmap); atlas_bitmap = 0; }
    atlas_glyph_w = atlas_glyph_h = atlas_glyph_count = 0;
}

const u8 *video_glyph_rows(u32 g, u32 *bytes_per_row) {
    if (!font.glyph_data || g >= font.num_glyphs) return 0;
    *bytes_per_row = font.row_bytes;
    return font.glyph_data + (u64)g * font.glyph_bytes;
}

/* ---- redirection: GRFX gives the console a window as its screen ------- */

void video_redirect(u32 *surface, u32 w, u32 h, void (*on_flip)(void)) {
    if (redirected) return;
    screen_vid = vid;
    screen_target = fb_target;
    screen_double = double_buffered;
    vid.fb_addr = (u64)surface;
    vid.width = w;
    vid.height = h;
    vid.pitch = w * 4;
    fb_target = (u8 *)surface;
    double_buffered = 0;
    redirect_flip = on_flip;
    redirected = 1;
}

void video_redirect_off(void) {
    if (!redirected) return;
    vid = screen_vid;
    fb_target = screen_target;
    double_buffered = screen_double;
    redirected = 0;
}

int video_is_redirected(void) { return redirected; }

/* step out to draw on the real screen and back into the same window */
static VIDEO_INFO parked_vid;
static u8 *parked_target;
static int parked;

void video_redirect_suspend(void) {
    if (!redirected) return;
    parked_vid = vid;
    parked_target = fb_target;
    parked = 1;
    video_redirect_off();
}

void video_redirect_resume(void) {
    if (!parked) return;
    screen_vid = vid;
    screen_target = fb_target;
    screen_double = double_buffered;
    vid = parked_vid;
    fb_target = parked_target;
    double_buffered = 0;
    redirected = 1;
    parked = 0;
}
