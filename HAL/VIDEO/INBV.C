#include "INBV.H"
#include "VIDEO.H"

#include "INBV_LINE.C"          /* generated from BOOT/INBV/line.bmp */

static volatile int active;
static u8 *fb;
static u32 sw, sh, spitch;
static u32 phase, ms;

static void draw(void) {
    u32 y0 = sh - LINE_H - 16;
    for (u32 y = 0; y < LINE_H; y++) {
        volatile u32 *dst = (volatile u32 *)(fb + (u64)(y0 + y) * spitch);
        const u32 *src = &inbv_line[y * LINE_W];
        /* the image is stretched to the screen width and wraps around */
        for (u32 x = 0; x < sw; x++)
            dst[x] = src[(x * LINE_W / sw + LINE_W - phase) % LINE_W];
    }
}

void inbv_start(u64 fb_addr, u32 width, u32 height, u32 pitch, u32 bpp) {
    if (!fb_addr || bpp != 32 || height < 64 || !width) return;
    fb = (u8 *)fb_addr;
    sw = width;
    sh = height;
    spitch = pitch;
    phase = ms = 0;
    video_set_hold(1);
    active = 1;
}

void inbv_tick(void) {
    if (!active || ++ms < 16) return;       /* about 60 frames a second */
    ms = 0;
    phase = (phase + 5) % LINE_W;           /* one pass in about 2 s */
    draw();
}

void inbv_stop(void) {
    if (!active) return;
    active = 0;
    video_set_hold(0);
}
