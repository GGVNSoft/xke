#include "AES.H"

static u8 sbox[256];
static u8 inv_sbox[256];
static u8 rcon[11];
static int tables_ready;

static u8 gmul(u8 a, u8 b) {
    u8 p = 0;
    while (b) {
        if (b & 1) p ^= a;
        u8 hi = (u8)(a & 0x80);
        a = (u8)(a << 1);
        if (hi) a = (u8)(a ^ 0x1b);
        b = (u8)(b >> 1);
    }
    return p;
}

static void aes_init_tables(void) {
    if (tables_ready) return;

    for (int i = 0; i < 256; i++) {
        u8 inv = 0;
        if (i != 0) {
            for (int j = 1; j < 256; j++) {
                if (gmul((u8)i, (u8)j) == 1) { inv = (u8)j; break; }
            }
        }
        u8 s = inv;
        u8 r = (u8)(s ^ ((u8)(s << 1) | (u8)(s >> 7)) ^
                         ((u8)(s << 2) | (u8)(s >> 6)) ^
                         ((u8)(s << 3) | (u8)(s >> 5)) ^
                         ((u8)(s << 4) | (u8)(s >> 4)) ^ 0x63);
        sbox[i] = r;
        inv_sbox[r] = (u8)i;
    }

    u8 rc = 1;
    rcon[0] = 0;
    for (int i = 1; i < 11; i++) { rcon[i] = rc; rc = gmul(rc, 2); }

    tables_ready = 1;
}

static u32 sub_word(u32 w) {
    return (u32)sbox[w & 0xff] |
           ((u32)sbox[(w >> 8) & 0xff] << 8) |
           ((u32)sbox[(w >> 16) & 0xff] << 16) |
           ((u32)sbox[(w >> 24) & 0xff] << 24);
}

void aes_setkey(aes_ctx_t *c, const u8 *key, u32 key_bits) {
    aes_init_tables();

    u32 nk = key_bits / 32;
    u32 nr = nk + 6;
    u32 nw = 4 * (nr + 1);
    c->rounds = (int)nr;

    for (u32 i = 0; i < nk; i++)
        c->rk[i] = (u32)key[4 * i] | ((u32)key[4 * i + 1] << 8) |
                   ((u32)key[4 * i + 2] << 16) | ((u32)key[4 * i + 3] << 24);

    for (u32 i = nk; i < nw; i++) {
        u32 t = c->rk[i - 1];
        if (i % nk == 0) {
            t = sub_word((t >> 8) | (t << 24)) ^ rcon[i / nk];
        } else if (nk > 6 && i % nk == 4) {
            t = sub_word(t);
        }
        c->rk[i] = c->rk[i - nk] ^ t;
    }
}

static void add_round_key(u8 s[16], const u32 *rk) {
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++)
            s[r + 4 * c] ^= (u8)(rk[c] >> (8 * r));
}

static void sub_bytes(u8 s[16]) {
    for (int i = 0; i < 16; i++) s[i] = sbox[s[i]];
}

static void inv_sub_bytes(u8 s[16]) {
    for (int i = 0; i < 16; i++) s[i] = inv_sbox[s[i]];
}

static void shift_rows(u8 s[16]) {
    u8 t;
    t = s[1];  s[1] = s[5];  s[5] = s[9];  s[9] = s[13]; s[13] = t;
    t = s[2];  s[2] = s[10]; s[10] = t;
    t = s[6];  s[6] = s[14]; s[14] = t;
    t = s[15]; s[15] = s[11]; s[11] = s[7]; s[7] = s[3]; s[3] = t;
}

static void inv_shift_rows(u8 s[16]) {
    u8 t;
    t = s[13]; s[13] = s[9]; s[9] = s[5]; s[5] = s[1]; s[1] = t;
    t = s[2];  s[2] = s[10]; s[10] = t;
    t = s[6];  s[6] = s[14]; s[14] = t;
    t = s[3];  s[3] = s[7];  s[7] = s[11]; s[11] = s[15]; s[15] = t;
}

static void mix_columns(u8 s[16]) {
    for (int c = 0; c < 4; c++) {
        u8 *p = s + 4 * c;
        u8 a0 = p[0], a1 = p[1], a2 = p[2], a3 = p[3];
        p[0] = (u8)(gmul(a0, 2) ^ gmul(a1, 3) ^ a2 ^ a3);
        p[1] = (u8)(a0 ^ gmul(a1, 2) ^ gmul(a2, 3) ^ a3);
        p[2] = (u8)(a0 ^ a1 ^ gmul(a2, 2) ^ gmul(a3, 3));
        p[3] = (u8)(gmul(a0, 3) ^ a1 ^ a2 ^ gmul(a3, 2));
    }
}

static void inv_mix_columns(u8 s[16]) {
    for (int c = 0; c < 4; c++) {
        u8 *p = s + 4 * c;
        u8 a0 = p[0], a1 = p[1], a2 = p[2], a3 = p[3];
        p[0] = (u8)(gmul(a0, 14) ^ gmul(a1, 11) ^ gmul(a2, 13) ^ gmul(a3, 9));
        p[1] = (u8)(gmul(a0, 9) ^ gmul(a1, 14) ^ gmul(a2, 11) ^ gmul(a3, 13));
        p[2] = (u8)(gmul(a0, 13) ^ gmul(a1, 9) ^ gmul(a2, 14) ^ gmul(a3, 11));
        p[3] = (u8)(gmul(a0, 11) ^ gmul(a1, 13) ^ gmul(a2, 9) ^ gmul(a3, 14));
    }
}

void aes_encrypt_block(const aes_ctx_t *c, const u8 in[16], u8 out[16]) {
    u8 s[16];
    for (int i = 0; i < 16; i++) s[i] = in[i];

    add_round_key(s, c->rk);
    for (int round = 1; round < c->rounds; round++) {
        sub_bytes(s);
        shift_rows(s);
        mix_columns(s);
        add_round_key(s, c->rk + 4 * round);
    }
    sub_bytes(s);
    shift_rows(s);
    add_round_key(s, c->rk + 4 * c->rounds);

    for (int i = 0; i < 16; i++) out[i] = s[i];
}

void aes_decrypt_block(const aes_ctx_t *c, const u8 in[16], u8 out[16]) {
    u8 s[16];
    for (int i = 0; i < 16; i++) s[i] = in[i];

    add_round_key(s, c->rk + 4 * c->rounds);
    for (int round = c->rounds - 1; round > 0; round--) {
        inv_shift_rows(s);
        inv_sub_bytes(s);
        add_round_key(s, c->rk + 4 * round);
        inv_mix_columns(s);
    }
    inv_shift_rows(s);
    inv_sub_bytes(s);
    add_round_key(s, c->rk);

    for (int i = 0; i < 16; i++) out[i] = s[i];
}

void aes_cbc_encrypt(const aes_ctx_t *c, const u8 iv[16],
                     const u8 *in, u8 *out, u64 len) {
    u8 prev[16];
    for (int i = 0; i < 16; i++) prev[i] = iv[i];

    for (u64 off = 0; off + 16 <= len; off += 16) {
        u8 blk[16];
        for (int i = 0; i < 16; i++) blk[i] = in[off + i] ^ prev[i];
        aes_encrypt_block(c, blk, out + off);
        for (int i = 0; i < 16; i++) prev[i] = out[off + i];
    }
}

void aes_cbc_decrypt(const aes_ctx_t *c, const u8 iv[16],
                     const u8 *in, u8 *out, u64 len) {
    u8 prev[16];
    for (int i = 0; i < 16; i++) prev[i] = iv[i];

    for (u64 off = 0; off + 16 <= len; off += 16) {
        u8 blk[16];
        aes_decrypt_block(c, in + off, blk);
        for (int i = 0; i < 16; i++) {
            out[off + i] = blk[i] ^ prev[i];
            prev[i] = in[off + i];
        }
    }
}

void aes_ctr(const aes_ctx_t *c, const u8 iv[16],
             const u8 *in, u8 *out, u64 len) {
    u8 ctr[16], ks[16];

    for (int i = 0; i < 16; i++) ctr[i] = iv[i];

    for (u64 off = 0; off < len; off += 16) {
        aes_encrypt_block(c, ctr, ks);

        u64 n = len - off;
        if (n > 16) n = 16;
        for (u64 i = 0; i < n; i++) out[off + i] = in[off + i] ^ ks[i];

        for (int i = 15; i >= 0; i--) {
            ctr[i]++;
            if (ctr[i] != 0) break;
        }
    }
}
