#include "QOI.H"

static u32 be32(const u8 *p) {
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
}

int qoi_info(const u8 *d, u32 len, u32 *w, u32 *h) {
    if (!d || len < 22 || d[0] != 'q' || d[1] != 'o' || d[2] != 'i' || d[3] != 'f')
        return -1;
    *w = be32(d + 4);
    *h = be32(d + 8);
    if (!*w || !*h || *w > 8192 || *h > 8192 || d[12] < 3 || d[12] > 4) return -1;
    return 0;
}

int qoi_decode_rows(const u8 *d, u32 len, u32 *row, qoi_row_cb cb, void *ctx) {
    u32 w, h, index[64];
    if (qoi_info(d, len, &w, &h)) return -1;
    for (int i = 0; i < 64; i++) index[i] = 0;
    u8 r = 0, g = 0, b = 0, a = 255;
    u32 p = 14, run = 0, end = len - 8;         /* 8 byte end marker */

    for (u32 y = 0; y < h; y++) {
        for (u32 x = 0; x < w; x++) {
            if (run) {
                run--;
            } else {
                if (p >= end) return -2;        /* truncated */
                u8 op = d[p++];
                if (op == 0xFE) {
                    r = d[p]; g = d[p + 1]; b = d[p + 2]; p += 3;
                } else if (op == 0xFF) {
                    r = d[p]; g = d[p + 1]; b = d[p + 2]; a = d[p + 3]; p += 4;
                } else if ((op >> 6) == 0) {
                    u32 c = index[op];
                    a = (u8)(c >> 24); r = (u8)(c >> 16); g = (u8)(c >> 8); b = (u8)c;
                } else if ((op >> 6) == 1) {
                    r = (u8)(r + ((op >> 4) & 3) - 2);
                    g = (u8)(g + ((op >> 2) & 3) - 2);
                    b = (u8)(b + (op & 3) - 2);
                } else if ((op >> 6) == 2) {
                    u8 q = d[p++];
                    int dg = (op & 63) - 32;
                    r = (u8)(r + dg - 8 + (q >> 4));
                    g = (u8)(g + dg);
                    b = (u8)(b + dg - 8 + (q & 15));
                } else {
                    run = op & 63;
                }
                index[(r * 3 + g * 5 + b * 7 + a * 11) & 63] =
                    ((u32)a << 24) | ((u32)r << 16) | ((u32)g << 8) | b;
            }
            row[x] = ((u32)a << 24) | ((u32)r << 16) | ((u32)g << 8) | b;
        }
        cb(ctx, y, row);
    }
    return 0;
}
