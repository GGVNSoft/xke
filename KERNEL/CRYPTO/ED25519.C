#include "ED25519.H"
#include "SHA512.H"
#include "BIGNUM.H"
#include "STRING.H"

/*
 * Ed25519 (RFC 8032): SHA-512 signatures over GF(2^255 - 19).
 *
 * Field elements are four 64-bit limbs. A product is folded with
 * 2^256 = 38 (mod p) and then split at bit 255 with 2^255 = 19 (mod p);
 * one conditional subtraction of p makes the result canonical, so the
 * field never needs a division.
 *
 * Points use extended coordinates (X : Y : Z : T) with x = X/Z,
 * y = Y/Z and T = X*Y/Z: sum and double keep that shape and Z is
 * inverted only when a point is encoded to bytes.
 *
 * Scalars are reduced mod L through LIB/BIGNUM.C.
 */

typedef unsigned __int128 u128;

typedef struct { u64 v[4]; } fe_t;
typedef struct { fe_t X, Y, Z, T; } ge_t;

static const fe_t FE_P = {
    { 0xffffffffffffffedu, 0xffffffffffffffffu,
      0xffffffffffffffffu, 0x7fffffffffffffffu }
};

/* d = -121665/121666 (mod p) */
static const fe_t FE_D = {
    { 0x75eb4dca135978a3u, 0x00700a4d4141d8abu,
      0x8cc740797779e898u, 0x52036cee2b6ffe73u }
};

/* base point (x, y) with y = 4/5, sign bit clear */
static const fe_t FE_BASE_X = {
    { 0xc9562d608f25d51au, 0x692cc7609525a7b2u,
      0xc0a4e231fdd6dc5cu, 0x216936d3cd6e53feu }
};
static const fe_t FE_BASE_Y = {
    { 0x6666666666666658u, 0x6666666666666666u,
      0x6666666666666666u, 0x6666666666666666u }
};

/* sqrt(-1) (mod p), second root used by point decompression */
static const fe_t FE_SQRTM1 = {
    { 0xc4ee1b274a0ea0b0u, 0x2f431806ad2fe478u,
      0x2b4d00993dfbd7a7u, 0x2b8324804fc1df0bu }
};

static const fe_t FE_ZERO = { { 0, 0, 0, 0 } };
static const fe_t FE_ONE  = { { 1, 0, 0, 0 } };

/* L = 2^252 + 27742317777372353535851937790883648493 (group order) */
static const bn_t SC_L = {
    4,
    { 0x5812631a5cf5d3edu, 0x14def9dea2f79cd6u,
      0x0000000000000000u, 0x1000000000000000u }
};

/* (p - 2) and (p - 5)/8, exponents for inversion and root extraction */
static const u64 EXP_P_MINUS_2[4] = {
    0xffffffffffffffebu, 0xffffffffffffffffu,
    0xffffffffffffffffu, 0x7fffffffffffffffu
};
static const u64 EXP_P_MINUS_5_DIV_8[4] = {
    0xfffffffffffffffdu, 0xffffffffffffffffu,
    0xffffffffffffffffu, 0x0fffffffffffffffu
};

/* ------------------------------------------------------------------ */
/* field arithmetic                                                     */
/* ------------------------------------------------------------------ */

static u64 fe_load64(const u8 *p) {
    return (u64)p[0] | ((u64)p[1] << 8) | ((u64)p[2] << 16) | ((u64)p[3] << 24) |
           ((u64)p[4] << 32) | ((u64)p[5] << 40) | ((u64)p[6] << 48) | ((u64)p[7] << 56);
}

static void fe_set_u64(fe_t *r, u64 v) {
    r->v[0] = v;
    r->v[1] = r->v[2] = r->v[3] = 0;
}

static int fe_is_zero(const fe_t *a) {
    return (a->v[0] | a->v[1] | a->v[2] | a->v[3]) == 0;
}

static int fe_eq(const fe_t *a, const fe_t *b) {
    return a->v[0] == b->v[0] && a->v[1] == b->v[1] &&
           a->v[2] == b->v[2] && a->v[3] == b->v[3];
}

static int fe_ge_p(const fe_t *a) {
    for (int i = 3; i >= 0; i--)
        if (a->v[i] != FE_P.v[i]) return a->v[i] > FE_P.v[i];
    return 1;
}

/* value < 2^256 -> canonical representative mod p */
static void fe_reduce(fe_t *r) {
    u64 hi = r->v[3] >> 63;                 /* 2^255 = 19 (mod p) */
    r->v[3] &= 0x7fffffffffffffffu;

    u128 t = (u128)r->v[0] + 19 * (u128)hi;
    r->v[0] = (u64)t;
    u64 c = (u64)(t >> 64);
    for (int i = 1; i < 4; i++) {
        t = (u128)r->v[i] + c;
        r->v[i] = (u64)t;
        c = (u64)(t >> 64);
    }
    /* lo < 2^255 so lo + 19 cannot overflow: c is always 0 here */
    (void)c;

    /* the folded value is below 2^255 + 19, one subtraction suffices */
    u64 bi = 0;
    u64 d[4];
    for (int i = 0; i < 4; i++) {
        u64 x = r->v[i], y = FE_P.v[i];
        u64 lo = x - y;
        u64 bo = (x < y);
        u64 hi2 = lo - bi;
        bo |= (lo < bi);
        d[i] = hi2;
        bi = bo;
    }
    if (!bi)
        for (int i = 0; i < 4; i++) r->v[i] = d[i];
}

static void fe_add(fe_t *r, const fe_t *a, const fe_t *b) {
    u64 t[4];
    u64 c = 0;
    for (int i = 0; i < 4; i++) {
        u128 s = (u128)a->v[i] + b->v[i] + c;
        t[i] = (u64)s;
        c = (u64)(s >> 64);
    }
    /* a, b < p < 2^255, so the sum always fits in 256 bits */
    for (int i = 0; i < 4; i++) r->v[i] = t[i];
    fe_reduce(r);
}

static void fe_sub(fe_t *r, const fe_t *a, const fe_t *b) {
    u64 d[4];
    u64 bi = 0;
    for (int i = 0; i < 4; i++) {
        u64 x = a->v[i], y = b->v[i];
        u64 lo = x - y;
        u64 bo = (x < y);
        u64 hi = lo - bi;
        bo |= (lo < bi);
        d[i] = hi;
        bi = bo;
    }
    if (bi) {
        /* a < b: the wrapped difference plus p is the canonical result */
        u64 c = 0;
        for (int i = 0; i < 4; i++) {
            u128 s = (u128)d[i] + FE_P.v[i] + c;
            d[i] = (u64)s;
            c = (u64)(s >> 64);
        }
    }
    for (int i = 0; i < 4; i++) r->v[i] = d[i];
}

static void fe_mul(fe_t *r, const fe_t *a, const fe_t *b) {
    u64 t[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    for (int i = 0; i < 4; i++) {
        u128 c = 0;
        for (int j = 0; j < 4; j++) {
            u128 s = (u128)a->v[i] * b->v[j] + t[i + j] + c;
            t[i + j] = (u64)s;
            c = s >> 64;
        }
        t[i + 4] = (u64)c;
    }

    /* fold the high half: 2^256 = 38 (mod p) */
    u128 s = (u128)t[0] + 38 * (u128)t[4];
    t[0] = (u64)s;
    u64 c = (u64)(s >> 64);
    s = (u128)t[1] + 38 * (u128)t[5] + c;
    t[1] = (u64)s;
    c = (u64)(s >> 64);
    s = (u128)t[2] + 38 * (u128)t[6] + c;
    t[2] = (u64)s;
    c = (u64)(s >> 64);
    s = (u128)t[3] + 38 * (u128)t[7] + c;
    t[3] = (u64)s;
    c = (u64)(s >> 64);

    /* a carry past 2^256 is again 38 (mod p); at most a hair overflows */
    for (int pass = 0; c && pass < 3; pass++) {
        s = (u128)t[0] + 38 * (u128)c;
        t[0] = (u64)s;
        c = (u64)(s >> 64);
        for (int i = 1; i < 4 && c; i++) {
            s = (u128)t[i] + c;
            t[i] = (u64)s;
            c = (u64)(s >> 64);
        }
    }

    for (int i = 0; i < 4; i++) r->v[i] = t[i];
    fe_reduce(r);
}

static void fe_sq(fe_t *r, const fe_t *a) {
    fe_mul(r, a, a);
}

/* r = a^e by square and multiply, top bit down */
static void fe_pow(fe_t *r, const fe_t *a, const u64 e[4]) {
    fe_t acc;
    fe_set_u64(&acc, 1);
    for (int i = 255; i >= 0; i--) {
        fe_sq(&acc, &acc);
        if ((e[i >> 6] >> (i & 63)) & 1) fe_mul(&acc, &acc, a);
    }
    *r = acc;
}

/* r = a^(p-2) = 1/a (mod p) */
static void fe_inv(fe_t *r, const fe_t *a) {
    fe_pow(r, a, EXP_P_MINUS_2);
}

/* little-endian 32-byte decode; 0 when the value is not canonical */
static int fe_frombytes(fe_t *r, const u8 s[32]) {
    r->v[0] = fe_load64(s);
    r->v[1] = fe_load64(s + 8);
    r->v[2] = fe_load64(s + 16);
    r->v[3] = fe_load64(s + 24) & 0x7fffffffffffffffu;
    return !fe_ge_p(r);
}

static void fe_tobytes(u8 s[32], const fe_t *a) {
    fe_t t = *a;
    fe_reduce(&t);
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 8; j++)
            s[8 * i + j] = (u8)(t.v[i] >> (8 * j));
    s[31] &= 0x7fu;
}

/* ------------------------------------------------------------------ */
/* points                                                               */
/* ------------------------------------------------------------------ */

static void ge_identity(ge_t *r) {
    fe_set_u64(&r->X, 0);
    fe_set_u64(&r->Y, 1);
    fe_set_u64(&r->Z, 1);
    fe_set_u64(&r->T, 0);
}

static void ge_base(ge_t *r) {
    r->X = FE_BASE_X;
    r->Y = FE_BASE_Y;
    fe_set_u64(&r->Z, 1);
    fe_mul(&r->T, &r->X, &r->Y);
}

/* double, a = -1 twisted Edwards */
static void ge_dbl(ge_t *r, const ge_t *p) {
    fe_t A, B, C, D, E, F, G, H;
    fe_t x3, y3, z3, t3;

    fe_sq(&A, &p->X);
    fe_sq(&B, &p->Y);
    fe_sq(&C, &p->Z);
    fe_add(&C, &C, &C);                    /* C = 2 Z^2 */
    fe_sub(&D, &FE_ZERO, &A);              /* D = -X^2 */
    fe_add(&E, &p->X, &p->Y);
    fe_sq(&E, &E);
    fe_sub(&E, &E, &A);
    fe_sub(&E, &E, &B);                    /* E = (X+Y)^2 - A - B = 2 XY */
    fe_add(&G, &D, &B);
    fe_sub(&F, &G, &C);
    fe_sub(&H, &D, &B);

    fe_mul(&x3, &E, &F);
    fe_mul(&y3, &G, &H);
    fe_mul(&z3, &F, &G);
    fe_mul(&t3, &E, &H);

    r->X = x3;
    r->Y = y3;
    r->Z = z3;
    r->T = t3;
}

/* unified sum for a = -1 twisted Edwards, valid for any two inputs */
static void ge_add(ge_t *r, const ge_t *p, const ge_t *q) {
    fe_t A, B, C, D, E, F, G, H, t;
    fe_t x3, y3, z3, t3;

    fe_sub(&A, &p->Y, &p->X);
    fe_sub(&t, &q->Y, &q->X);
    fe_mul(&A, &A, &t);
    fe_add(&B, &p->Y, &p->X);
    fe_add(&t, &q->Y, &q->X);
    fe_mul(&B, &B, &t);
    fe_mul(&C, &p->T, &q->T);
    fe_add(&C, &C, &C);
    fe_mul(&C, &C, &FE_D);                 /* C = 2 d T1 T2 */
    fe_mul(&D, &p->Z, &q->Z);
    fe_add(&D, &D, &D);                    /* D = 2 Z1 Z2 */
    fe_sub(&E, &B, &A);
    fe_sub(&F, &D, &C);
    fe_add(&G, &D, &C);
    fe_add(&H, &B, &A);

    fe_mul(&x3, &E, &F);
    fe_mul(&y3, &G, &H);
    fe_mul(&z3, &F, &G);
    fe_mul(&t3, &E, &H);

    r->X = x3;
    r->Y = y3;
    r->Z = z3;
    r->T = t3;
}

/* decompress a 32-byte point; 0 when the encoding is not a valid point */
static int ge_frombytes(ge_t *r, const u8 s[32]) {
    fe_t y2, u, v, v3, v7, e, x, chk;
    u8 sign = (u8)(s[31] >> 7);

    if (!fe_frombytes(&r->Y, s)) return 0;  /* y must be < p */
    fe_set_u64(&r->Z, 1);

    fe_sq(&y2, &r->Y);
    fe_sub(&u, &y2, &FE_ONE);               /* u = y^2 - 1 */
    fe_mul(&v, &y2, &FE_D);
    fe_add(&v, &v, &FE_ONE);                /* v = d y^2 + 1 */

    fe_sq(&v3, &v);
    fe_mul(&v3, &v3, &v);                   /* v^3 */
    fe_sq(&v7, &v3);
    fe_mul(&v7, &v7, &v);                   /* v^7 */

    fe_mul(&e, &u, &v7);
    fe_pow(&e, &e, EXP_P_MINUS_5_DIV_8);
    fe_mul(&x, &u, &v3);
    fe_mul(&x, &x, &e);                     /* x = u v^3 (u v^7)^((p-5)/8) */

    fe_sq(&chk, &x);
    fe_mul(&chk, &chk, &v);
    if (!fe_eq(&chk, &u)) {                 /* second root: try sqrt(-1) */
        fe_mul(&x, &x, &FE_SQRTM1);
        fe_sq(&chk, &x);
        fe_mul(&chk, &chk, &v);
        if (!fe_eq(&chk, &u)) return 0;
    }
    if (fe_is_zero(&x) && sign) return 0;   /* x = 0 has no negative form */
    if (((int)(x.v[0] & 1)) != (int)sign)
        fe_sub(&x, &FE_ZERO, &x);           /* pick the signed root */

    r->X = x;
    fe_mul(&r->T, &r->X, &r->Y);
    return 1;
}

static void ge_tobytes(u8 s[32], const ge_t *p) {
    fe_t zi, x, y;
    fe_inv(&zi, &p->Z);
    fe_mul(&x, &p->X, &zi);
    fe_mul(&y, &p->Y, &zi);
    fe_tobytes(s, &y);
    s[31] |= (u8)((x.v[0] & 1) << 7);
}

/* r = [k] p, k is a 32-byte little-endian scalar: add and double,
 * low bit first, so the base is doubled only after it has been used */
static void ge_scalarmult(ge_t *r, const u8 k[32], const ge_t *p) {
    ge_t acc, base;
    int top = -1;

    for (int i = 0; i < 256; i++)
        if ((k[i >> 3] >> (i & 7)) & 1) top = i;

    ge_identity(&acc);
    base = *p;
    for (int i = 0; i <= top; i++) {
        if ((k[i >> 3] >> (i & 7)) & 1) ge_add(&acc, &acc, &base);
        if (i < top) ge_dbl(&base, &base);
    }
    *r = acc;
}

/* ------------------------------------------------------------------ */
/* scalars mod L                                                        */
/* ------------------------------------------------------------------ */

/* sign/verify scratch: bn_t is 516 B and the task stack is 8 KB */
static bn_t ed_sc[3];

/* little-endian byte string of n bytes (a multiple of 8) into a scalar */
static void sc_from_bytes(bn_t *r, const u8 *b, u32 n) {
    bn_zero(r);
    for (u32 i = n; i > 0; i -= 8) {
        bn_shl(r, r, 64);
        u64 w = fe_load64(b + i - 8);
        r->w[0] |= w;
        if (w && r->len == 0) r->len = 1;
    }
}

static void sc_to_bytes(u8 out[32], const bn_t *a) {
    for (int i = 0; i < 32; i++) out[i] = 0;
    u32 n = a->len;
    if (n > 4) n = 4;
    for (u32 i = 0; i < n; i++)
        for (int j = 0; j < 8; j++)
            out[8 * i + j] = (u8)(a->w[i] >> (8 * j));
}

static void sc_reduce(bn_t *r) {
    bn_mod(r, r, &SC_L);
}

/* 1 if the 32-byte little-endian value is >= L */
static int sc_ge_l(const u8 b[32]) {
    static const u8 L[32] = {
        0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58,
        0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10
    };
    for (int i = 31; i >= 0; i--) {
        if (b[i] != L[i]) return b[i] > L[i];
    }
    return 1;                               /* equal to L is not allowed */
}

/* ------------------------------------------------------------------ */
/* RFC 8032                                                             */
/* ------------------------------------------------------------------ */

static void ed_clamp(u8 out[32], const u8 h[32]) {
    for (int i = 0; i < 32; i++) out[i] = h[i];
    out[0] &= 248;
    out[31] &= 63;
    out[31] |= 64;
}

void ed25519_public_key(const u8 seed[32], u8 pub[32]) {
    u8 h[64], cl[32];
    ge_t base, p;

    sha512(seed, 32, h);
    ed_clamp(cl, h);
    ge_base(&base);
    ge_scalarmult(&p, cl, &base);
    ge_tobytes(pub, &p);
}

void ed25519_sign(const u8 seed[32], const void *msg, u64 len, u8 sig[64]) {
    u8 h[64], cl[32], nonce[64], kb[64], pub[32];
    sha512_ctx_t c;
    ge_t base, p;
    bn_t *a = &ed_sc[0], *r = &ed_sc[1], *k = &ed_sc[2];

    sha512(seed, 32, h);
    ed_clamp(cl, h);
    ge_base(&base);
    sc_from_bytes(a, cl, 32);               /* a = clamp(SHA-512(seed)) mod L */
    sc_reduce(a);

    ge_scalarmult(&p, cl, &base);
    ge_tobytes(pub, &p);

    /* r = SHA-512(prefix || M) mod L */
    sha512_init(&c);
    sha512_update(&c, h + 32, 32);
    if (len) sha512_update(&c, msg, len);
    sha512_final(&c, nonce);
    sc_from_bytes(r, nonce, 64);
    sc_reduce(r);
    sc_to_bytes(cl, r);                    /* cl is free: 32-byte nonce */
    ge_scalarmult(&p, cl, &base);
    ge_tobytes(sig, &p);                    /* R, first half of the signature */

    /* k = SHA-512(R || A || M) mod L, S = r + k*a mod L */
    sha512_init(&c);
    sha512_update(&c, sig, 32);
    sha512_update(&c, pub, 32);
    if (len) sha512_update(&c, msg, len);
    sha512_final(&c, kb);

    sc_from_bytes(k, kb, 64);
    sc_reduce(k);

    bn_modmul(k, k, a, &SC_L);
    bn_add(r, r, k);
    sc_reduce(r);
    sc_to_bytes(sig + 32, r);               /* S */
}

int ed25519_verify(const u8 pub[32], const void *msg, u64 len, const u8 sig[64]) {
    u8 kb[64], eb[32], rb[32];
    sha512_ctx_t c;
    ge_t base, R, A, lhs, rhs, t;
    bn_t *k = &ed_sc[0];

    if (sc_ge_l(sig + 32)) return 0;        /* S must be < L */
    if (!ge_frombytes(&R, sig)) return 0;   /* R */
    if (!ge_frombytes(&A, pub)) return 0;   /* A */

    sha512_init(&c);
    sha512_update(&c, sig, 32);
    sha512_update(&c, pub, 32);
    if (len) sha512_update(&c, msg, len);
    sha512_final(&c, kb);
    sc_from_bytes(k, kb, 64);
    sc_reduce(k);
    sc_to_bytes(kb, k);

    ge_base(&base);
    ge_scalarmult(&lhs, sig + 32, &base);   /* S*B */
    ge_scalarmult(&t, kb, &A);              /* k*A */
    ge_add(&rhs, &R, &t);                   /* R + k*A */

    ge_tobytes(eb, &lhs);
    ge_tobytes(rb, &rhs);
    return memcmp(eb, rb, 32) == 0;
}
