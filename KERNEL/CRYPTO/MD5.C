#include "MD5.H"

static const u32 K[64] = {
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee,
    0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
    0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be,
    0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
    0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa,
    0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
    0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed,
    0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
    0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c,
    0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
    0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05,
    0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
    0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039,
    0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
    0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1,
    0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391,
};

static const u8 S[64] = {
    7, 12, 17, 22,  7, 12, 17, 22,  7, 12, 17, 22,  7, 12, 17, 22,
    5,  9, 14, 20,  5,  9, 14, 20,  5,  9, 14, 20,  5,  9, 14, 20,
    4, 11, 16, 23,  4, 11, 16, 23,  4, 11, 16, 23,  4, 11, 16, 23,
    6, 10, 15, 21,  6, 10, 15, 21,  6, 10, 15, 21,  6, 10, 15, 21,
};

static u32 rotl32(u32 x, int n) {
    return (x << n) | (x >> (32 - n));
}

static void md5_block(md5_ctx_t *c, const u8 *p) {
    u32 m[16];
    for (int i = 0; i < 16; i++)
        m[i] = (u32)p[4 * i] | ((u32)p[4 * i + 1] << 8) |
               ((u32)p[4 * i + 2] << 16) | ((u32)p[4 * i + 3] << 24);

    u32 a = c->h[0], b = c->h[1], d = c->h[2], e = c->h[3];

    for (int i = 0; i < 64; i++) {
        u32 f;
        int g;
        if (i < 16)      { f = (b & d) | (~b & e);     g = i; }
        else if (i < 32) { f = (e & b) | (~e & d);     g = (5 * i + 1) % 16; }
        else if (i < 48) { f = b ^ d ^ e;              g = (3 * i + 5) % 16; }
        else             { f = d ^ (b | ~e);           g = (7 * i) % 16; }

        u32 tmp = e;
        e = d;
        d = b;
        b = b + rotl32(a + f + K[i] + m[g], S[i]);
        a = tmp;
    }

    c->h[0] += a;
    c->h[1] += b;
    c->h[2] += d;
    c->h[3] += e;
}

void md5_init(md5_ctx_t *c) {
    c->h[0] = 0x67452301;
    c->h[1] = 0xefcdab89;
    c->h[2] = 0x98badcfe;
    c->h[3] = 0x10325476;
    c->len = 0;
    c->fill = 0;
}

void md5_update(md5_ctx_t *c, const void *data, u64 len) {
    const u8 *p = (const u8 *)data;
    c->len += len;

    if (c->fill) {
        u32 need = 64 - c->fill;
        u32 take = (len < need) ? (u32)len : need;
        for (u32 i = 0; i < take; i++) c->buf[c->fill + i] = p[i];
        c->fill += take;
        p += take;
        len -= take;
        if (c->fill == 64) {
            md5_block(c, c->buf);
            c->fill = 0;
        }
        if (len == 0) return;
    }

    while (len >= 64) {
        md5_block(c, p);
        p += 64;
        len -= 64;
    }

    for (u64 i = 0; i < len; i++) c->buf[i] = p[i];
    c->fill = (u32)len;
}

void md5_final(md5_ctx_t *c, u8 out[16]) {
    u64 bits = c->len * 8;
    u8 pad = 0x80;
    md5_update(c, &pad, 1);
    u8 z = 0;
    while (c->fill != 56) md5_update(c, &z, 1);

    u8 tail[8];
    for (int i = 0; i < 8; i++) tail[i] = (u8)(bits >> (8 * i));
    md5_update(c, tail, 8);

    for (int i = 0; i < 4; i++) {
        out[4 * i]     = (u8)(c->h[i]);
        out[4 * i + 1] = (u8)(c->h[i] >> 8);
        out[4 * i + 2] = (u8)(c->h[i] >> 16);
        out[4 * i + 3] = (u8)(c->h[i] >> 24);
    }
}

void md5(const void *data, u64 len, u8 out[16]) {
    md5_ctx_t c;
    md5_init(&c);
    md5_update(&c, data, len);
    md5_final(&c, out);
}

void md5_hex(const u8 d[16], char out[33]) {
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 16; i++) {
        out[2 * i]     = hex[d[i] >> 4];
        out[2 * i + 1] = hex[d[i] & 15];
    }
    out[32] = 0;
}
