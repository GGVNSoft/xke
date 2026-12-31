#include "P256.H"
#include "STRING.H"

/* field elements: 4 little-endian 64-bit limbs, Montgomery form */
typedef struct { u64 v[4]; } fp;
typedef struct { fp x, y, z; } pt;          /* Jacobian, z == 0: infinity */
typedef unsigned __int128 u128;

static const fp P = {{ 0xffffffffffffffffULL, 0x00000000ffffffffULL,
                       0x0000000000000000ULL, 0xffffffff00000001ULL }};

static u64 raw_add(fp *r, const fp *a, const fp *b) {
    u128 c = 0;
    for (int i = 0; i < 4; i++) {
        c += (u128)a->v[i] + b->v[i];
        r->v[i] = (u64)c;
        c >>= 64;
    }
    return (u64)c;
}

static u64 raw_sub(fp *r, const fp *a, const fp *b) {
    u64 borrow = 0;
    for (int i = 0; i < 4; i++) {
        u128 d = (u128)a->v[i] - b->v[i] - borrow;
        r->v[i] = (u64)d;
        borrow = (u64)(d >> 64) & 1;
    }
    return borrow;
}

static void fadd(fp *r, const fp *a, const fp *b) {
    fp s, t;
    u64 c = raw_add(&s, a, b);
    u64 br = raw_sub(&t, &s, &P);
    *r = (c || !br) ? t : s;
}

static void fsub(fp *r, const fp *a, const fp *b) {
    fp t;
    if (raw_sub(&t, a, b)) raw_add(&t, &t, &P);
    *r = t;
}

/* Montgomery product a*b/2^256; -p^-1 mod 2^64 is 1 for this prime */
static void fmul(fp *r, const fp *a, const fp *b) {
    u64 t[6] = { 0, 0, 0, 0, 0, 0 };
    for (int i = 0; i < 4; i++) {
        u128 c = 0;
        for (int j = 0; j < 4; j++) {
            c += (u128)a->v[j] * b->v[i] + t[j];
            t[j] = (u64)c;
            c >>= 64;
        }
        c += t[4];
        t[4] = (u64)c;
        t[5] = (u64)(c >> 64);
        u64 m = t[0];
        c = ((u128)m * P.v[0] + t[0]) >> 64;
        for (int j = 1; j < 4; j++) {
            c += (u128)m * P.v[j] + t[j];
            t[j - 1] = (u64)c;
            c >>= 64;
        }
        c += t[4];
        t[3] = (u64)c;
        t[4] = t[5] + (u64)(c >> 64);
    }
    fp s = {{ t[0], t[1], t[2], t[3] }}, u;
    u64 br = raw_sub(&u, &s, &P);
    *r = (t[4] || !br) ? u : s;
}

static int is_zero(const fp *a) { return !(a->v[0] | a->v[1] | a->v[2] | a->v[3]); }

static void load(fp *r, const u8 *p) {
    for (int i = 0; i < 4; i++) {
        u64 v = 0;
        for (int j = 0; j < 8; j++) v = (v << 8) | p[(3 - i) * 8 + j];
        r->v[i] = v;
    }
}

static void store(u8 *p, const fp *a) {
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 8; j++)
            p[(3 - i) * 8 + j] = (u8)(a->v[i] >> (56 - 8 * j));
}

static void dbl(pt *r, const pt *p) {
    fp delta, gamma, beta, alpha, t, u;
    pt o;
    if (is_zero(&p->z)) { *r = *p; return; }
    fmul(&delta, &p->z, &p->z);
    fmul(&gamma, &p->y, &p->y);
    fmul(&beta, &p->x, &gamma);
    fsub(&t, &p->x, &delta);
    fadd(&u, &p->x, &delta);
    fmul(&alpha, &t, &u);
    fadd(&t, &alpha, &alpha);
    fadd(&alpha, &alpha, &t);                       /* 3(x-d)(x+d) */
    fadd(&beta, &beta, &beta);
    fadd(&beta, &beta, &beta);                      /* 4 beta */
    fmul(&o.x, &alpha, &alpha);
    fsub(&o.x, &o.x, &beta);
    fsub(&o.x, &o.x, &beta);
    fadd(&t, &p->y, &p->z);
    fmul(&o.z, &t, &t);
    fsub(&o.z, &o.z, &gamma);
    fsub(&o.z, &o.z, &delta);
    fmul(&u, &gamma, &gamma);
    fadd(&u, &u, &u); fadd(&u, &u, &u); fadd(&u, &u, &u);
    fsub(&t, &beta, &o.x);
    fmul(&o.y, &alpha, &t);
    fsub(&o.y, &o.y, &u);
    *r = o;
}

static void add(pt *r, const pt *p, const pt *q) {
    fp z1, z2, u1, u2, s1, s2, h, rr, hh, hhh, v, t;
    pt o;
    if (is_zero(&p->z)) { *r = *q; return; }
    if (is_zero(&q->z)) { *r = *p; return; }
    fmul(&z1, &p->z, &p->z);
    fmul(&z2, &q->z, &q->z);
    fmul(&u1, &p->x, &z2);
    fmul(&u2, &q->x, &z1);
    fmul(&t, &q->z, &z2); fmul(&s1, &p->y, &t);
    fmul(&t, &p->z, &z1); fmul(&s2, &q->y, &t);
    fsub(&h, &u2, &u1);
    fsub(&rr, &s2, &s1);
    if (is_zero(&h)) {
        if (is_zero(&rr)) { dbl(r, p); return; }
        memset(r, 0, sizeof(*r));
        return;
    }
    fmul(&hh, &h, &h);
    fmul(&hhh, &h, &hh);
    fmul(&v, &u1, &hh);
    fmul(&o.x, &rr, &rr);
    fsub(&o.x, &o.x, &hhh);
    fsub(&o.x, &o.x, &v);
    fsub(&o.x, &o.x, &v);
    fsub(&t, &v, &o.x);
    fmul(&o.y, &rr, &t);
    fmul(&t, &s1, &hhh);
    fsub(&o.y, &o.y, &t);
    fmul(&t, &p->z, &q->z);
    fmul(&o.z, &t, &h);
    *r = o;
}

int p256_mul(u8 out[65], const u8 scalar[32], const u8 *point) {
    static const u8 G[65] = { 4,
        0x6b,0x17,0xd1,0xf2,0xe1,0x2c,0x42,0x47,0xf8,0xbc,0xe6,0xe5,0x63,0xa4,0x40,0xf2,
        0x77,0x03,0x7d,0x81,0x2d,0xeb,0x33,0xa0,0xf4,0xa1,0x39,0x45,0xd8,0x98,0xc2,0x96,
        0x4f,0xe3,0x42,0xe2,0xfe,0x1a,0x7f,0x9b,0x8e,0xe7,0xeb,0x4a,0x7c,0x0f,0x9e,0x16,
        0x2b,0xce,0x33,0x57,0x6b,0x31,0x5e,0xce,0xcb,0xb6,0x40,0x68,0x37,0xbf,0x51,0xf5 };
    static const u8 B[32] = {
        0x5a,0xc6,0x35,0xd8,0xaa,0x3a,0x93,0xe7,0xb3,0xeb,0xbd,0x55,0x76,0x98,0x86,0xbc,
        0x65,0x1d,0x06,0xb0,0xcc,0x53,0xb0,0xf6,0x3b,0xce,0x3c,0x3e,0x27,0xd2,0x60,0x4b };
    fp r2 = {{ 1, 0, 0, 0 }}, one = {{ 1, 0, 0, 0 }}, b, x, y, t, lhs, rhs;
    pt base, acc;
    if (!point) point = G;
    if (point[0] != 4) return -1;
    for (int i = 0; i < 512; i++) fadd(&r2, &r2, &r2);      /* 2^512 mod p */

    load(&x, point + 1);
    load(&y, point + 33);
    if (!raw_sub(&t, &x, &P) || !raw_sub(&t, &y, &P)) return -1;
    fmul(&base.x, &x, &r2);
    fmul(&base.y, &y, &r2);
    fmul(&base.z, &one, &r2);
    load(&b, B);
    fmul(&b, &b, &r2);
    /* the peer's point must be on the curve: y^2 = x^3 - 3x + b */
    fmul(&lhs, &base.y, &base.y);
    fmul(&rhs, &base.x, &base.x);
    fmul(&rhs, &rhs, &base.x);
    for (int i = 0; i < 3; i++) fsub(&rhs, &rhs, &base.x);
    fadd(&rhs, &rhs, &b);
    if (memcmp(&lhs, &rhs, sizeof(fp)) != 0) return -1;

    memset(&acc, 0, sizeof(acc));
    for (int i = 0; i < 256; i++) {
        dbl(&acc, &acc);
        if ((scalar[i >> 3] >> (7 - (i & 7))) & 1) add(&acc, &acc, &base);
    }
    if (is_zero(&acc.z)) return -1;

    /* affine: z^-1 = z^(p-2) */
    fp e = P, zi = acc.z, zi2;
    e.v[0] -= 2;
    for (int i = 254; i >= 0; i--) {
        fmul(&zi, &zi, &zi);
        if ((e.v[i >> 6] >> (i & 63)) & 1) fmul(&zi, &zi, &acc.z);
    }
    fmul(&zi2, &zi, &zi);
    fmul(&x, &acc.x, &zi2);
    fmul(&zi2, &zi2, &zi);
    fmul(&y, &acc.y, &zi2);
    fmul(&x, &x, &one);
    fmul(&y, &y, &one);
    out[0] = 4;
    store(out + 1, &x);
    store(out + 33, &y);
    return 0;
}
