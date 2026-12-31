#include "GFX.H"
#include "VIDEO.H"
#include "VFS.H"
#include "STRING.H"

static u32 le16(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8); }
static u32 le32(const u8 *p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
static u32 be32(const u8 *p) {
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
}

static void put_rgba(int x, int y, u32 r, u32 g, u32 b, u32 a) {
    if (x < 0 || y < 0 || (u32)x >= video_get_width() || (u32)y >= video_get_height()) return;
    if (a == 0) return;
    if (a >= 255) {
        video_put_pixel((u32)x, (u32)y, (r << 16) | (g << 8) | b);
        return;
    }
    u8 *fb = (u8 *)video_get_draw_fb();
    u32 off = (u32)y * video_get_pitch() + (u32)x * 4;
    u32 dst = *(volatile u32 *)(fb + off);
    u32 dr = (dst >> 16) & 0xFF, dg = (dst >> 8) & 0xFF, db = dst & 0xFF;
    dr = (dr * (255 - a) + r * a) / 255;
    dg = (dg * (255 - a) + g * a) / 255;
    db = (db * (255 - a) + b * a) / 255;
    *(volatile u32 *)(fb + off) = (dr << 16) | (dg << 8) | db;
    video_mark_dirty((u32)x, (u32)y, (u32)x + 1, (u32)y + 1);
}

static int read_at(const char *path, u32 off, u8 *buf, u32 len) {
    u32 got = 0;
    if (vfs_read_file_at(path, off, buf, len, &got) != 0) return -1;
    return (int)got;
}

#define GFX_BMP_SCRATCH 0x01500000ULL

int gfx_bmp_draw(const char *path, int x, int y, int w, int h) {
    if (!path || w <= 0 || h <= 0) return -1;
    u8 *bmp = (u8 *)(u64)GFX_BMP_SCRATCH;
    u32 size = 0;
    if (vfs_read_file_at(path, 0, bmp, 0x300000u, &size) != 0 || size < 54) return -1;
    if (bmp[0] != 'B' || bmp[1] != 'M') return -1;
    u32 data_off = le32(bmp + 10);
    int src_w = (int)le32(bmp + 18);
    int raw_h = (int)le32(bmp + 22);
    int top_down = raw_h < 0;
    int src_h = top_down ? -raw_h : raw_h;
    u32 bpp = le16(bmp + 28);
    u32 compression = le32(bmp + 30);
    if (src_w <= 0 || src_h <= 0 || compression != 0 || (bpp != 24 && bpp != 32)) return -1;
    u32 stride = (((u32)src_w * (bpp / 8u) + 3u) & ~3u);
    if (data_off + stride * (u32)src_h > size) return -1;

    for (int dy = 0; dy < h; dy++) {
        int sy = (dy * src_h) / h;
        if (sy >= src_h) sy = src_h - 1;
        int file_y = top_down ? sy : (src_h - 1 - sy);
        const u8 *row = bmp + data_off + (u32)file_y * stride;
        for (int dx = 0; dx < w; dx++) {
            int sx = (dx * src_w) / w;
            if (sx >= src_w) sx = src_w - 1;
            const u8 *p = row + (u32)sx * (bpp / 8u);
            put_rgba(x + dx, y + dy, p[2], p[1], p[0], 255);
        }
    }
    return 0;
}

typedef struct { u8 r, g, b, a; } qoi_px;

int gfx_qoi_decode(const char *path, u8 *out, u32 max, u32 *w, u32 *h) {
    if (!path || !out || !w || !h) return -1;
    u8 buf[65536];
    int len = read_at(path, 0, buf, sizeof(buf));
    if (len < 22 || memcmp(buf, "qoif", 4) != 0) return -1;
    int src_w = (int)be32(buf + 4);
    int src_h = (int)be32(buf + 8);
    int channels = buf[12];
    if (src_w <= 0 || src_h <= 0 || (channels != 3 && channels != 4)) return -1;
    u64 total = (u64)src_w * (u64)src_h;
    if (total * 4u > max) return -1;

    qoi_px index[64];
    memset(index, 0, sizeof(index));
    qoi_px px = { 0, 0, 0, 255 };
    int run = 0, p = 14;
    int chunks_len = len - 8;
    u8 *dst = out;

    for (u64 i = 0; i < total; i++) {
        if (run > 0) {
            run--;
        } else if (p < chunks_len) {
            u8 b = buf[p++];
            if (b == 0xFE) {
                px.r = buf[p++]; px.g = buf[p++]; px.b = buf[p++];
            } else if (b == 0xFF) {
                px.r = buf[p++]; px.g = buf[p++]; px.b = buf[p++]; px.a = buf[p++];
            } else if ((b & 0xC0) == 0x00) {
                px = index[b & 0x3F];
            } else if ((b & 0xC0) == 0x40) {
                px.r = (u8)(px.r + (int)((b >> 4) & 3) - 2);
                px.g = (u8)(px.g + (int)((b >> 2) & 3) - 2);
                px.b = (u8)(px.b + (int)(b & 3) - 2);
            } else if ((b & 0xC0) == 0x80) {
                u8 b2 = buf[p++];
                int dg = (int)(b & 0x3F) - 32;
                px.r = (u8)(px.r + dg + (int)((b2 >> 4) & 0x0F) - 8);
                px.g = (u8)(px.g + dg);
                px.b = (u8)(px.b + dg + (int)(b2 & 0x0F) - 8);
            } else if ((b & 0xC0) == 0xC0) {
                run = b & 0x3F;
            }
            u32 idx = (u32)((px.r * 3 + px.g * 5 + px.b * 7 + px.a * 11) & 63u);
            index[idx] = px;
        }
        *dst++ = px.r; *dst++ = px.g; *dst++ = px.b;
        *dst++ = (channels == 4) ? px.a : 255;
    }
    *w = (u32)src_w;
    *h = (u32)src_h;
    return 0;
}

#define GFX_QOI_SCRATCH 0x01800000ULL

int gfx_qoi_draw(const char *path, int x, int y, int w, int h) {
    u8 *scratch = (u8 *)(u64)GFX_QOI_SCRATCH;
    u32 sw = 0, sh = 0;
    if (gfx_qoi_decode(path, scratch, 0x40000u, &sw, &sh) != 0) return -1;
    gfx_raw_draw_scaled(scratch, sw, sh, x, y, w, h);
    return 0;
}

int gfx_ico_draw(const char *path, int x, int y, int w, int h) {
    if (!path || w <= 0 || h <= 0) return -1;
    u8 buf[16384];
    int len = read_at(path, 0, buf, sizeof(buf));
    if (len < 22 || le16(buf) != 0 || le16(buf + 2) != 1) return -1;
    int count = (int)le16(buf + 4);
    int best = -1, best_diff = 1 << 30;
    for (int i = 0; i < count && 6 + i * 16 + 16 <= len; i++) {
        const u8 *e = buf + 6 + i * 16;
        int iw = e[0] ? e[0] : 256;
        int diff = iw - w;
        if (diff < 0) diff = -diff;
        if (diff < best_diff) { best_diff = diff; best = i; }
    }
    if (best < 0) return -1;
    const u8 *e = buf + 6 + best * 16;
    u32 bytes = le32(e + 8);
    u32 off = le32(e + 12);
    if (off + bytes > (u32)len || bytes < 40) return -1;
    const u8 *img = buf + off;
    int full_w = (int)le32(img + 4);
    int full_h = (int)le32(img + 8);
    u32 bpp = le16(img + 14);
    if (bpp != 32 || full_w < 16 || full_h < 32) return -1;
    int iw = full_w / 2;
    int ih = full_h / 2;
    u32 xor_stride = (u32)iw * 4;
    u32 mask_stride = (((u32)iw + 31u) / 32u) * 4u;
    const u8 *xor = img + 40;
    const u8 *mask = xor + xor_stride * (u32)ih;
    if (40 + xor_stride * ih + mask_stride * ih > bytes) return -1;

    for (int dy = 0; dy < h; dy++) {
        int sy = (dy * ih) / h;
        if (sy >= ih) sy = ih - 1;
        int fsy = ih - 1 - sy;
        for (int dx = 0; dx < w; dx++) {
            int sx = (dx * iw) / w;
            if (sx >= iw) sx = iw - 1;
            const u8 *px = xor + (u32)fsy * xor_stride + (u32)sx * 4;
            u8 bit = mask[(u32)fsy * mask_stride + (u32)(sx / 8)];
            if (bit & (0x80u >> (sx & 7))) continue;
            put_rgba(x + dx, y + dy, px[2], px[1], px[0], px[3] ? px[3] : 255);
        }
    }
    return 0;
}

int gfx_raw_load(const char *path, u8 *out, u32 max, u32 *w, u32 *h) {
    if (!path || !out || !w || !h) return -1;
    u8 hdr[8];
    if (read_at(path, 0, hdr, sizeof(hdr)) < 8) return -1;
    u32 rw = le16(hdr), rh = le16(hdr + 2), bpp = le16(hdr + 4);
    u32 need = rw * rh * 4;
    if (rw == 0 || rh == 0 || bpp != 32 || need + 8 > max) return -1;
    if (read_at(path, 8, out, need) < (int)need) return -1;
    *w = rw;
    *h = rh;
    return 0;
}

void gfx_raw_draw(const u8 *rgba, u32 w, u32 h, int x, int y) {
    gfx_raw_draw_scaled(rgba, w, h, x, y, (int)w, (int)h);
}

void gfx_raw_draw_scaled(const u8 *rgba, u32 w, u32 h, int x, int y, int dw, int dh) {
    if (!rgba || dw <= 0 || dh <= 0) return;
    for (int dy = 0; dy < dh; dy++) {
        int sy = (dy * (int)h) / dh;
        if (sy >= (int)h) sy = (int)h - 1;
        for (int dx = 0; dx < dw; dx++) {
            int sx = (dx * (int)w) / dw;
            if (sx >= (int)w) sx = (int)w - 1;
            const u8 *p = rgba + ((u32)sy * w + (u32)sx) * 4;
            put_rgba(x + dx, y + dy, p[0], p[1], p[2], p[3]);
        }
    }
}
