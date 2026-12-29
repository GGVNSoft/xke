#include "BIGNUM.H"

typedef unsigned __int128 u128;

static u64 ws_prod[2 * BN_LIMBS + 1];
static u64 ws_quo[BN_LIMBS + 1];
static u64 ws_rem[BN_LIMBS + 1];

static u32 norm_len(const u64 *a, u32 n) {
    while (n && a[n - 1] == 0) n--;
    return n;
}

static int raw_cmp(const u64 *a, u32 na, const u64 *b, u32 nb) {
    na = norm_len(a, na);
    nb = norm_len(b, nb);
    if (na != nb) return na < nb ? -1 : 1;
    for (u32 i = na; i-- > 0;)
        if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}

static u32 raw_bits(const u64 *a, u32 na) {
    na = norm_len(a, na);
    if (!na) return 0;
    u64 v = a[na - 1];
    u32 b = 0;
    while (v) { b++; v >>= 1; }
    return (na - 1) * 64 + b;
}

static void raw_mul(u64 *r, const u64 *a, u32 na, const u64 *b, u32 nb) {
    for (u32 i = 0; i < na + nb; i++) r[i] = 0;
    if (!na || !nb) return;
    for (u32 i = 0; i < na; i++) {
        if (a[i] == 0) continue;
        u128 carry = 0;
        for (u32 j = 0; j < nb; j++) {
            u128 t = (u128)a[i] * b[j] + r[i + j] + carry;
            r[i + j] = (u64)t;
            carry = t >> 64;
        }
        r[i + nb] += (u64)carry;
    }
}

static void raw_divmod(u64 *q, u32 nq, u64 *rem, const u64 *a, u32 na,
                       const u64 *d, u32 nd) {
    if (q) for (u32 i = 0; i < nq; i++) q[i] = 0;
    na = norm_len(a, na);
    nd = norm_len(d, nd);
    if (nd == 0) return;
    if (raw_cmp(a, na, d, nd) < 0) {
        for (u32 i = 0; i < nd; i++) rem[i] = i < na ? a[i] : 0;
        return;
    }

    u64 rb[BN_LIMBS + 1];
    for (u32 i = 0; i <= nd; i++) rb[i] = 0;

    u32 top = raw_bits(a, na);
    for (s32 i = (s32)top - 1; i >= 0; i--) {
        u64 carry = (a[i >> 6] >> (i & 63)) & 1;
        for (u32 k = 0; k <= nd; k++) {
            u64 v = rb[k];
            rb[k] = (v << 1) | carry;
            carry = v >> 63;
        }
        if (raw_cmp(rb, nd + 1, d, nd) >= 0) {
            u64 borrow = 0;
            for (u32 k = 0; k < nd; k++) {
                u128 t = (u128)rb[k] - d[k] - borrow;
                rb[k] = (u64)t;
                borrow = (t >> 64) ? 1 : 0;
            }
            rb[nd] -= borrow;
            if (q && (u32)(i >> 6) < nq) q[i >> 6] |= 1ull << (i & 63);
        }
    }
    for (u32 i = 0; i < nd; i++) rem[i] = rb[i];
}

void bn_zero(bn_t *a) {
    a->len = 0;
    for (u32 i = 0; i < BN_LIMBS; i++) a->w[i] = 0;
}

void bn_from_u64(bn_t *a, u64 v) {
    bn_zero(a);
    if (v) { a->w[0] = v; a->len = 1; }
}

void bn_copy(bn_t *d, const bn_t *s) {
    d->len = s->len;
    for (u32 i = 0; i < BN_LIMBS; i++) d->w[i] = s->w[i];
}

int bn_is_zero(const bn_t *a) {
    return norm_len(a->w, a->len) == 0;
}

u32 bn_bits(const bn_t *a) {
    return raw_bits(a->w, a->len);
}

int bn_get_bit(const bn_t *a, u32 i) {
    u32 li = i >> 6;
    if (li >= a->len) return 0;
    return (int)((a->w[li] >> (i & 63)) & 1);
}

int bn_cmp(const bn_t *a, const bn_t *b) {
    return raw_cmp(a->w, a->len, b->w, b->len);
}

void bn_add(bn_t *r, const bn_t *a, const bn_t *b) {
    u32 na = norm_len(a->w, a->len);
    u32 nb = norm_len(b->w, b->len);
    u32 n = na > nb ? na : nb;
    u64 carry = 0;
    for (u32 i = 0; i < n; i++) {
        u64 av = i < na ? a->w[i] : 0;
        u64 bv = i < nb ? b->w[i] : 0;
        u128 t = (u128)av + bv + carry;
        r->w[i] = (u64)t;
        carry = (u64)(t >> 64);
    }
    if (carry && n < BN_LIMBS) { r->w[n] = carry; n++; }
    for (u32 i = n; i < BN_LIMBS; i++) r->w[i] = 0;
    r->len = n;
}

void bn_sub(bn_t *r, const bn_t *a, const bn_t *b) {
    u32 na = norm_len(a->w, a->len);
    u32 nb = norm_len(b->w, b->len);
    u64 borrow = 0;
    for (u32 i = 0; i < na; i++) {
        u64 av = a->w[i];
        u64 bv = i < nb ? b->w[i] : 0;
        u128 t = (u128)av - bv - borrow;
        r->w[i] = (u64)t;
        borrow = (t >> 64) ? 1 : 0;
    }
    for (u32 i = na; i < BN_LIMBS; i++) r->w[i] = 0;
    r->len = norm_len(r->w, na);
}

void bn_shl(bn_t *r, const bn_t *a, u32 n) {
    u64 src[BN_LIMBS];
    u32 na = norm_len(a->w, a->len);
    u32 ls = n >> 6;
    u32 bs = n & 63;
    if (na == 0 || ls >= BN_LIMBS) { bn_zero(r); return; }
    for (u32 i = 0; i < BN_LIMBS; i++) src[i] = a->w[i];
    u32 nout = na + ls + (bs ? 1 : 0);
    if (nout > BN_LIMBS) nout = BN_LIMBS;
    for (u32 d = 0; d < nout; d++) {
        u64 v = 0;
        if (d >= ls && d - ls < na) v = src[d - ls] << bs;
        if (bs && d > ls && d - ls - 1 < na) v |= src[d - ls - 1] >> (64 - bs);
        r->w[d] = v;
    }
    for (u32 i = nout; i < BN_LIMBS; i++) r->w[i] = 0;
    r->len = norm_len(r->w, nout);
}

void bn_shr(bn_t *r, const bn_t *a, u32 n) {
    u64 src[BN_LIMBS];
    u32 na = norm_len(a->w, a->len);
    u32 ls = n >> 6;
    u32 bs = n & 63;
    if (ls >= na) { bn_zero(r); return; }
    for (u32 i = 0; i < BN_LIMBS; i++) src[i] = a->w[i];
    u32 nout = na - ls;
    for (u32 d = 0; d < nout; d++) {
        u64 v = src[d + ls] >> bs;
        if (bs && d + ls + 1 < na) v |= src[d + ls + 1] << (64 - bs);
        r->w[d] = v;
    }
    for (u32 i = nout; i < BN_LIMBS; i++) r->w[i] = 0;
    r->len = norm_len(r->w, nout);
}

void bn_mul(bn_t *r, const bn_t *a, const bn_t *b) {
    u32 na = norm_len(a->w, a->len);
    u32 nb = norm_len(b->w, b->len);
    if (na + nb > BN_LIMBS) { bn_zero(r); return; }
    raw_mul(ws_prod, a->w, na, b->w, nb);
    u32 n = norm_len(ws_prod, na + nb);
    bn_zero(r);
    for (u32 i = 0; i < n; i++) r->w[i] = ws_prod[i];
    r->len = n;
}

void bn_divmod(bn_t *q, bn_t *r, const bn_t *a, const bn_t *b) {
    u32 na = norm_len(a->w, a->len);
    u32 nb = norm_len(b->w, b->len);
    if (nb == 0) {
        if (q) bn_zero(q);
        if (r) bn_zero(r);
        return;
    }
    u32 nq = na >= nb ? na - nb + 1 : 0;
    if (nq > BN_LIMBS + 1) nq = BN_LIMBS + 1;
    raw_divmod(q ? ws_quo : 0, nq, ws_rem, a->w, na, b->w, nb);
    if (q) {
        u32 n = norm_len(ws_quo, nq);
        bn_zero(q);
        for (u32 i = 0; i < n; i++) q->w[i] = ws_quo[i];
        q->len = n;
    }
    if (r) {
        bn_zero(r);
        for (u32 i = 0; i < nb; i++) r->w[i] = ws_rem[i];
        r->len = norm_len(r->w, nb);
    }
}

void bn_mod(bn_t *r, const bn_t *a, const bn_t *m) {
    bn_divmod(0, r, a, m);
}

void bn_modmul(bn_t *r, const bn_t *a, const bn_t *b, const bn_t *m) {
    u32 na = norm_len(a->w, a->len);
    u32 nb = norm_len(b->w, b->len);
    u32 nm = norm_len(m->w, m->len);
    if (nm == 0) { bn_zero(r); return; }
    raw_mul(ws_prod, a->w, na, b->w, nb);
    u32 np = norm_len(ws_prod, na + nb);
    raw_divmod(0, 0, ws_rem, ws_prod, np, m->w, nm);
    bn_zero(r);
    for (u32 i = 0; i < nm; i++) r->w[i] = ws_rem[i];
    r->len = norm_len(r->w, nm);
}

void bn_modexp(bn_t *r, const bn_t *base, const bn_t *exp, const bn_t *m) {
    if (bn_is_zero(m)) { bn_zero(r); return; }

    bn_t acc;
    bn_from_u64(&acc, 1);
    bn_mod(&acc, &acc, m);

    u32 top = bn_bits(exp);
    for (u32 i = top; i-- > 0;) {
        bn_modmul(&acc, &acc, &acc, m);
        if (bn_get_bit(exp, i)) bn_modmul(&acc, &acc, base, m);
    }
    bn_copy(r, &acc);
}

/* big-endian bytes to bignum, the inverse of bn_to_bin: leading zeros are
 * skipped so the value, not the encoding, is imported (mpint input for SSH) */
int bn_from_bin(bn_t *r, const u8 *in, u32 len) {
    if (!r || !in) return 0;
    u32 count = 0;
    bn_zero(r);
    for (u32 i = 0; i < len; i++) {
        if (count == 0 && in[i] == 0) continue;
        if (++count > BN_LIMBS * 8) return 0;
        bn_shl(r, r, 8);
        r->w[0] |= in[i];
        if (r->len == 0) r->len = 1;
    }
    return 1;
}

int bn_from_hex(bn_t *r, const char *s) {
    if (!s) return 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    bn_zero(r);
    u32 count = 0;
    for (; *s; s++) {
        u32 d;
        if (*s >= '0' && *s <= '9') d = (u32)(*s - '0');
        else if (*s >= 'a' && *s <= 'f') d = (u32)(*s - 'a' + 10);
        else if (*s >= 'A' && *s <= 'F') d = (u32)(*s - 'A' + 10);
        else break;
        if (++count > BN_LIMBS * 16) return 0;
        bn_shl(r, r, 4);
        if (d) {
            r->w[0] |= d;
            if (r->len == 0) r->len = 1;
        }
    }
    return count > 0;
}

void bn_to_hex(const bn_t *a, char *out, u64 cap) {
    if (!out || cap == 0) return;
    u32 n = norm_len(a->w, a->len);
    if (n == 0) {
        out[0] = '0';
        if (cap > 1) out[1] = 0;
        else out[0] = 0;
        return;
    }
    static const char HEX[] = "0123456789abcdef";
    u64 pos = 0;
    int skip = 1;
    for (u32 i = n; i-- > 0;) {
        u64 v = a->w[i];
        for (int sh = 60; sh >= 0; sh -= 4) {
            u32 nib = (u32)((v >> sh) & 0xF);
            if (skip && nib == 0 && sh > 0) continue;
            skip = 0;
            if (pos + 1 >= cap) { out[pos] = 0; return; }
            out[pos++] = HEX[nib];
        }
    }
    out[pos] = 0;
}

u32 bn_to_bin(const bn_t *a, u8 *out, u32 cap) {
    u32 bits = bn_bits(a);
    u32 nb = (bits + 7) / 8;
    if (nb == 0 || nb > cap) return 0;
    for (u32 i = 0; i < nb; i++) {
        u32 bitpos = (nb - 1 - i) * 8;
        u32 li = bitpos >> 6;
        u32 sh = bitpos & 63;
        u64 v = (li < a->len) ? (a->w[li] >> sh) : 0;
        out[i] = (u8)v;
    }
    return nb;
}
