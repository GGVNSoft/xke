#include "X25519.H"

/* Montgomery ladder over 2^255-19, 16 limbs of 16 bits (TweetNaCl layout).
 * Constant time: no secret-dependent branches or table indexes. */
typedef long long gf[16];

static void car(gf o) {
    for (int i = 0; i < 16; i++) {
        o[i] += 1LL << 16;
        long long c = o[i] >> 16;
        o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        o[i] -= c * 65536;
    }
}

static void cswap(gf p, gf q, int b) {
    long long c = ~(long long)(b - 1);
    for (int i = 0; i < 16; i++) {
        long long t = c & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

static void add(gf o, const gf a, const gf b) { for (int i = 0; i < 16; i++) o[i] = a[i] + b[i]; }
static void sub(gf o, const gf a, const gf b) { for (int i = 0; i < 16; i++) o[i] = a[i] - b[i]; }

static void mul(gf o, const gf a, const gf b) {
    long long t[31];
    for (int i = 0; i < 31; i++) t[i] = 0;
    for (int i = 0; i < 16; i++)
        for (int j = 0; j < 16; j++) t[i + j] += a[i] * b[j];
    for (int i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
    for (int i = 0; i < 16; i++) o[i] = t[i];
    car(o);
    car(o);
}

static void pack(u8 o[32], const gf n) {
    gf m, t;
    for (int i = 0; i < 16; i++) t[i] = n[i];
    car(t); car(t); car(t);
    for (int j = 0; j < 2; j++) {
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; i++) {
            m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        int b = (int)((m[15] >> 16) & 1);
        m[14] &= 0xffff;
        cswap(t, m, 1 - b);
    }
    for (int i = 0; i < 16; i++) {
        o[2 * i] = (u8)(t[i] & 0xff);
        o[2 * i + 1] = (u8)(t[i] >> 8);
    }
}

void x25519(u8 out[32], const u8 scalar[32], const u8 point[32]) {
    static const gf k121665 = { 0xDB41, 1 };
    u8 z[32];
    gf x, a, b, c, d, e, f;
    for (int i = 0; i < 32; i++) z[i] = scalar[i];
    z[0] &= 248;
    z[31] = (u8)((z[31] & 127) | 64);
    for (int i = 0; i < 16; i++) {
        x[i] = point[2 * i] + ((long long)point[2 * i + 1] << 8);
        b[i] = 0; a[i] = c[i] = d[i] = 0;
    }
    x[15] &= 0x7fff;
    for (int i = 0; i < 16; i++) b[i] = x[i];
    a[0] = d[0] = 1;
    for (int i = 254; i >= 0; --i) {
        int r = (z[i >> 3] >> (i & 7)) & 1;
        cswap(a, b, r); cswap(c, d, r);
        add(e, a, c); sub(a, a, c);
        add(c, b, d); sub(b, b, d);
        mul(d, e, e); mul(f, a, a);
        mul(a, c, a); mul(c, b, e);
        add(e, a, c); sub(a, a, c);
        mul(b, a, a); sub(c, d, f);
        mul(a, c, k121665); add(a, a, d);
        mul(c, c, a); mul(a, d, f);
        mul(d, b, x); mul(b, e, e);
        cswap(a, b, r); cswap(c, d, r);
    }
    /* invert c: c^(p-2) */
    for (int i = 0; i < 16; i++) e[i] = c[i];
    for (int i = 253; i >= 0; i--) {
        mul(e, e, e);
        if (i != 2 && i != 4) mul(e, e, c);
    }
    mul(a, a, e);
    pack(out, a);
}
