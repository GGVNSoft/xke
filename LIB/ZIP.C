/* ZIP.C - PKZIP archives: CRC-32, DEFLATE, ZipCrypto, reader, writer.
 *
 * The DEFLATE decoder follows the classic "puff" structure (one bit at
 * a time through a canonical Huffman table); the encoder emits fixed
 * Huffman blocks with a hash-chained LZ77 matcher and falls back to a
 * stored block when that would not shrink the data.
 *
 * ZipCrypto is the legacy PKWARE stream cipher: three 32-bit key words
 * that advance with every plain-text byte, so encryption and decryption
 * are the same operation.  The whole file is covered by host unit tests
 * that also round trip through Python's zipfile, Info-ZIP and the
 * kernel-side reader, which is what pins down the on-disk layout.
 */
#include "ZIP.H"
#include "STDLIB.H"
#include "STRING.H"

/* ==================================================================== */
/* CRC-32                                                               */
/* ==================================================================== */

static u32 crc_table[256];
static int crc_ready;

static void crc_init(void) {
    for (u32 i = 0; i < 256; i++) {
        u32 c = i;
        for (int k = 0; k < 8; k++)
            c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        crc_table[i] = c;
    }
    crc_ready = 1;
}

u32 crc32_update(u32 crc, const void *data, u32 len) {
    const u8 *p = (const u8 *)data;
    if (!crc_ready) crc_init();
    crc ^= 0xFFFFFFFFu;
    for (u32 i = 0; i < len; i++)
        crc = crc_table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

/* ==================================================================== */
/* Bit reader (LSB first, the way DEFLATE packs bits)                   */
/* ==================================================================== */

typedef struct {
    const u8 *src;
    u32       len;
    u32       pos;
    u32       bitbuf;
    int       bitcnt;
    int       err;        /* sticky: input ran out mid-symbol */
} bitrd;

static int bd_need(bitrd *b, int n) {
    while (b->bitcnt < n) {
        if (b->pos >= b->len) { b->err = 1; return -1; }
        b->bitbuf |= (u32)b->src[b->pos++] << b->bitcnt;
        b->bitcnt += 8;
    }
    return 0;
}

/* Read n bits.  Always buffers first: a symbol decode can leave the
 * buffer empty, and shifting/bit-counting with a negative bitcnt would
 * corrupt every following symbol, so a short stream sets err instead.  */
static u32 bd_bits(bitrd *b, int n) {
    if (n <= 0) return 0;
    if (bd_need(b, n)) return 0;
    u32 v = b->bitbuf & ((1u << n) - 1);
    b->bitbuf >>= n;
    b->bitcnt -= n;
    return v;
}

/* drop the partial byte so the next read starts on a byte boundary */
static void bd_align(bitrd *b) {
    int drop = b->bitcnt & 7;
    b->bitbuf >>= drop;
    b->bitcnt -= drop;
}

/* ==================================================================== */
/* Canonical Huffman (RFC 1951 section 3.2.2)                           */
/* ==================================================================== */

typedef struct {
    u16 count[16];   /* number of codes of each length 1..15  */
    u16 symbol[288]; /* symbols grouped by code length         */
} huff;

static int huff_build(huff *h, const u8 *lens, int n) {
    for (int i = 0; i < 16; i++) h->count[i] = 0;
    for (int i = 0; i < n; i++) {
        if (lens[i] > 15) return -1;
        h->count[lens[i]]++;
    }
    if (h->count[0] == (u16)n) return 0; /* no codes at all */

    int left = 1; /* reject over-subscribed trees */
    for (int len = 1; len < 16; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return -1;
    }

    u16 offs[16];
    offs[1] = 0;
    for (int i = 2; i < 16; i++) offs[i] = (u16)(offs[i - 1] + h->count[i - 1]);
    for (int i = 0; i < n; i++)
        if (lens[i]) h->symbol[offs[lens[i]]++] = (u16)i;
    return 0;
}

static int huff_decode(bitrd *b, const huff *h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; len++) {
        if (bd_need(b, 1)) return -1;
        code |= (int)bd_bits(b, 1);
        int count = h->count[len];
        if (code - first < count) return h->symbol[index + (code - first)];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}

/* ==================================================================== */
/* DEFLATE length/distance tables                                       */
/* ==================================================================== */

static const u16 len_base[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27,
    31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const u8 len_extra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
    2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};

static const u16 dist_base[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129,
    193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097,
    6145, 8193, 12289, 16385, 24577};
static const u8 dist_extra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
    6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

/* a match length maps to symbol 257..285 */
static int len_sym(int len) {
    for (int i = 28; i >= 0; i--)
        if (len >= (int)len_base[i]) return 257 + i;
    return 257;
}

/* ==================================================================== */
/* inflate                                                              */
/* ==================================================================== */

static int inflate_data(bitrd *b, const huff *lit, const huff *dist,
                        u8 *dst, u32 dstcap, u32 *outp) {
    u32 out = *outp;
    for (;;) {
        int sym = huff_decode(b, lit);
        if (sym < 0 || b->err) return -1;
        if (sym < 256) {
            if (out >= dstcap) return -2;
            dst[out++] = (u8)sym;
        } else if (sym == 256) {
            break;                            /* end of block */
        } else {
            sym -= 257;
            if (sym >= 29) return -1;
            int length = len_base[sym] + (int)bd_bits(b, len_extra[sym]);

            int dsym = huff_decode(b, dist);
            if (dsym < 0 || dsym >= 30 || b->err) return -1;
            u32 d = dist_base[dsym] + bd_bits(b, dist_extra[dsym]);
            if (b->err) return -1;
            if (d == 0 || d > out) return -1;
            if (out + (u32)length > dstcap) return -2;

            u32 from = out - d;
            for (int i = 0; i < length; i++) dst[out++] = dst[from++];
        }
    }
    *outp = out;
    return 0;
}

int inflate_raw(const u8 *src, u32 srclen, u8 *dst, u32 dstcap, u32 *outlen) {
    if (!src || !dst) return -1;
    bitrd b;
    b.src = src;
    b.len = srclen;
    b.pos = 0;
    b.bitbuf = 0;
    b.bitcnt = 0;
    b.err = 0;
    u32 out = 0;
    int final, rc;

    do {
        if (bd_need(&b, 1)) return -1;
        final = (int)bd_bits(&b, 1);
        if (bd_need(&b, 2)) return -1;
        u32 type = bd_bits(&b, 2);
        if (b.err) return -1;

        if (type == 0) {                       /* stored */
            bd_align(&b);
            if (b.pos + 4 > b.len) return -1;
            u32 len = (u32)b.src[b.pos] | ((u32)b.src[b.pos + 1] << 8);
            u32 nln = (u32)b.src[b.pos + 2] | ((u32)b.src[b.pos + 3] << 8);
            b.pos += 4;
            if ((len ^ 0xFFFFu) != nln) return -1;
            if (b.pos + len > b.len) return -1;
            if (out + len > dstcap) return -2;
            for (u32 i = 0; i < len; i++) dst[out++] = b.src[b.pos++];
        } else if (type == 1) {                /* fixed Huffman */
            u8 lens[288];
            int i;
            for (i = 0; i < 144; i++) lens[i] = 8;
            for (; i < 256; i++) lens[i] = 9;
            for (; i < 280; i++) lens[i] = 7;
            for (; i < 288; i++) lens[i] = 8;
            huff lit;
            if (huff_build(&lit, lens, 288)) return -1;
            for (i = 0; i < 30; i++) lens[i] = 5;
            huff dist;
            if (huff_build(&dist, lens, 30)) return -1;
            rc = inflate_data(&b, &lit, &dist, dst, dstcap, &out);
            if (rc) return rc;
        } else if (type == 2) {                /* dynamic Huffman */
            int hlit = (int)bd_bits(&b, 5) + 257;
            int hdist = (int)bd_bits(&b, 5) + 1;
            int hclen = (int)bd_bits(&b, 4) + 4;
            if (b.err) return -1;
            if (hlit > 286 || hdist > 30 || hclen > 19) return -1;

            static const u8 ord[19] = {
                16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3,
                13, 2, 14, 1, 15};
            u8 cl_lens[19];
            memset(cl_lens, 0, sizeof cl_lens);
            for (int i = 0; i < hclen; i++) cl_lens[ord[i]] = (u8)bd_bits(&b, 3);
            if (b.err) return -1;
            huff cl;
            if (huff_build(&cl, cl_lens, 19)) return -1;

            u8 lens[320];
            int n = 0;
            while (n < hlit + hdist) {
                int sym = huff_decode(&b, &cl);
                if (sym < 0 || b.err) return -1;
                if (sym < 16) {
                    lens[n++] = (u8)sym;
                } else {
                    int rep, val = 0;
                    if (sym == 16) {
                        if (n == 0) return -1;
                        val = lens[n - 1];
                        rep = 3 + (int)bd_bits(&b, 2);
                    } else if (sym == 17) {
                        rep = 3 + (int)bd_bits(&b, 3);
                    } else {
                        rep = 11 + (int)bd_bits(&b, 7);
                    }
                    if (b.err) return -1;
                    if (n + rep > hlit + hdist) return -1;
                    while (rep--) lens[n++] = (u8)val;
                }
            }
            if (lens[256] == 0) return -1;     /* need an end-of-block code */
            huff lit, dist;
            if (huff_build(&lit, lens, hlit)) return -1;
            if (huff_build(&dist, lens + hlit, hdist)) return -1;
            rc = inflate_data(&b, &lit, &dist, dst, dstcap, &out);
            if (rc) return rc;
        } else {
            return -1;
        }
    } while (!final);

    if (b.err) return -1;
    if (outlen) *outlen = out;
    return 0;
}

/* ==================================================================== */
/* Bit writer                                                           */
/* ==================================================================== */

typedef struct {
    u8 *dst;
    u32 cap;
    u32 pos;
    u32 bitbuf;
    int bitcnt;
} bitwr;

/* append n bits, least significant first (extra bits, stored lengths) */
static int bw_put(bitwr *w, u32 v, int n) {
    if (n <= 0) return 0;
    w->bitbuf |= (v & ((n >= 32) ? 0xFFFFFFFFu : ((1u << n) - 1))) << w->bitcnt;
    w->bitcnt += n;
    while (w->bitcnt >= 8) {
        if (w->pos >= w->cap) return -1;
        w->dst[w->pos++] = (u8)(w->bitbuf & 0xFF);
        w->bitbuf >>= 8;
        w->bitcnt -= 8;
    }
    return 0;
}

static u32 bit_reverse(u32 v, int n) {
    u32 r = 0;
    for (int i = 0; i < n; i++) r = (r << 1) | ((v >> i) & 1);
    return r;
}

/* append a Huffman code, most significant bit first */
static int bw_code(bitwr *w, u32 code, int n) {
    return bw_put(w, bit_reverse(code, n), n);
}

/* pad to the next byte boundary with zeroes */
static int bw_align(bitwr *w) {
    if (w->bitcnt && bw_put(w, 0, 8 - w->bitcnt)) return -1;
    return 0;
}

/* fixed Huffman literal/length code (RFC 1951 section 3.2.6) */
static int bw_fixed_lit(bitwr *w, int sym) {
    if (sym < 144) return bw_code(w, 0x30u + (u32)sym, 8);
    if (sym < 256) return bw_code(w, 0x190u + (u32)(sym - 144), 9);
    if (sym < 280) return bw_code(w, (u32)(sym - 256), 7);
    return bw_code(w, 0xC0u + (u32)(sym - 280), 8);
}

/* ==================================================================== */
/* deflate                                                              */
/* ==================================================================== */

#define DEF_WINDOW 32768u
#define DEF_HASH   4096u

typedef struct {
    u16 head[DEF_HASH];   /* first position for a hash, stored as pos+1 */
    u16 prev[DEF_WINDOW]; /* previous position in the chain             */
} defl_tables;

static u32 hash3(const u8 *p) {
    u32 v = ((u32)p[0] << 16) | ((u32)p[1] << 8) | (u32)p[2];
    /* Knuth multiplicative hash, folded down to the 4096 slots: the raw
     * shift leaves 16 bits, which would run off the end of head[].      */
    return ((v * 2654435761u) >> 16) & (DEF_HASH - 1);
}

/* emit the data as stored (type 0) blocks - the safe fallback */
static int deflate_stored(bitwr *w, const u8 *src, u32 srclen) {
    if (srclen == 0) {
        if (bw_put(w, 1, 1)) return -1;      /* BFINAL */
        if (bw_put(w, 0, 2)) return -1;      /* BTYPE  = stored */
        if (bw_align(w)) return -1;
        if (w->pos + 4 > w->cap) return -1;
        w->dst[w->pos++] = 0;
        w->dst[w->pos++] = 0;
        w->dst[w->pos++] = 0xFF;
        w->dst[w->pos++] = 0xFF;
        return 0;
    }
    u32 off = 0;
    while (off < srclen) {
        u32 chunk = srclen - off;
        int final = 1;
        if (chunk > 65535u) { chunk = 65535u; final = 0; }
        if (bw_put(w, (u32)final, 1)) return -1;
        if (bw_put(w, 0, 2)) return -1;
        if (bw_align(w)) return -1;
        if (w->pos + 4 + chunk > w->cap) return -1;
        w->dst[w->pos++] = (u8)(chunk & 0xFF);
        w->dst[w->pos++] = (u8)((chunk >> 8) & 0xFF);
        u32 nln = chunk ^ 0xFFFFu;
        w->dst[w->pos++] = (u8)(nln & 0xFF);
        w->dst[w->pos++] = (u8)((nln >> 8) & 0xFF);
        memcpy(w->dst + w->pos, src + off, chunk);
        w->pos += chunk;
        off += chunk;
    }
    return 0;
}

static int emit_match(bitwr *w, int length, u32 dist) {
    int sym = len_sym(length);
    if (bw_fixed_lit(w, sym)) return -1;
    int li = sym - 257;
    if (bw_put(w, (u32)(length - len_base[li]), len_extra[li])) return -1;

    int ds = 0;
    while (ds < 29 && dist >= dist_base[ds + 1]) ds++;
    if (bw_code(w, (u32)ds, 5)) return -1;
    if (bw_put(w, dist - dist_base[ds], dist_extra[ds])) return -1;
    return 0;
}

int deflate_raw(const u8 *src, u32 srclen, u8 *dst, u32 dstcap, int level) {
    if (!dst || (!src && srclen)) return -1;
    if (level < 0) level = 0;
    if (level > 9) level = 9;

    bitwr w;
    w.dst = dst;
    w.cap = dstcap;
    w.pos = 0;
    w.bitbuf = 0;
    w.bitcnt = 0;

    if (level == 0) {
        if (deflate_stored(&w, src, srclen)) return -2;
        return (int)w.pos;
    }

    defl_tables *t = (defl_tables *)malloc(sizeof(defl_tables));
    if (!t) {
        if (deflate_stored(&w, src, srclen)) return -1;
        return (int)w.pos;
    }
    memset(t->head, 0, sizeof t->head);
    memset(t->prev, 0, sizeof t->prev);

    int max_chain = level * 4 + 4;
    if (max_chain > 128) max_chain = 128;
    int nice_len = 16 + level * 4;   /* accept a match this long at once */
    if (nice_len > 258) nice_len = 258;

    u32 pos = 0;
    u32 last_lit = 0;                /* start of the not-yet-encoded run */
    int err = 0;

    /* one fixed Huffman block covers the whole stream */
    if (bw_put(&w, 1, 1)) err = 1;        /* BFINAL */
    if (!err && bw_put(&w, 1, 2)) err = 1; /* BTYPE = fixed */

    while (!err && pos < srclen) {
        int best_len = 0;
        u32 best_dist = 0;

        if (pos + 3 <= srclen) {
            u32 h = hash3(src + pos);
            u32 cand = t->head[h];
            int chain = 0;
            u32 limit = (pos > DEF_WINDOW) ? pos - DEF_WINDOW : 0;

            while (cand && cand - 1 >= limit && cand - 1 < pos && chain < max_chain) {
                u32 c = cand - 1;
                int len = 0;
                int max = (int)(srclen - pos);
                if (max > 258) max = 258;
                while (len < max && src[c + (u32)len] == src[pos + (u32)len]) len++;
                if (len > best_len) {
                    best_len = len;
                    best_dist = pos - c;
                    if (len >= nice_len) break;
                }
                cand = (u32)t->prev[c & (DEF_WINDOW - 1)] + 1;
                chain++;
            }
            t->prev[pos & (DEF_WINDOW - 1)] =
                t->head[h] ? (u16)(t->head[h] - 1) : 0;
            t->head[h] = (u16)(pos + 1);
        }

        if (best_len >= 3) {
            /* flush everything queued since the previous match */
            for (u32 i = last_lit; i < pos && !err; i++)
                if (bw_fixed_lit(&w, src[i])) err = 1;
            if (!err && emit_match(&w, best_len, best_dist)) err = 1;

            /* index the skipped positions so later matches can reach them */
            for (u32 i = 1; i < (u32)best_len && !err; i++) {
                u32 p = pos + i;
                if (p + 3 > srclen) break;
                u32 h = hash3(src + p);
                t->prev[p & (DEF_WINDOW - 1)] =
                    t->head[h] ? (u16)(t->head[h] - 1) : 0;
                t->head[h] = (u16)(p + 1);
            }
            pos += (u32)best_len;
            last_lit = pos;
        } else {
            pos++;
        }
    }

    for (u32 i = last_lit; i < srclen && !err; i++)
        if (bw_fixed_lit(&w, src[i])) err = 1;
    if (!err && bw_fixed_lit(&w, 256)) err = 1;   /* end of block */
    if (!err && bw_align(&w)) err = 1;

    free(t);
    if (err) return -2;
    return (int)w.pos;
}

/* ==================================================================== */
/* ZipCrypto - legacy PKWARE stream cipher                              */
/* ==================================================================== */

static u32 crc_byte(u32 crc, u8 b) {
    crc ^= b;
    for (int i = 0; i < 8; i++)
        crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    return crc;
}

static void zipcrypt_step(zipcrypt_t *c, u8 b) {
    c->k0 = crc_byte(c->k0, b);
    c->k1 = (c->k1 + (c->k0 & 0xFF)) * 134775813u + 1u;
    c->k2 = crc_byte(c->k2, (u8)(c->k1 >> 24));
}

void zipcrypt_init(zipcrypt_t *c, const char *password) {
    c->k0 = 0x12345678u;
    c->k1 = 0x23456789u;
    c->k2 = 0x34567890u;
    if (!password) return;
    for (const char *p = password; *p; p++) zipcrypt_step(c, (u8)*p);
}

static u8 zipcrypt_keystream(zipcrypt_t *c) {
    u32 temp = (c->k2 & 0xFFFFu) | 2u;
    return (u8)((temp * (temp ^ 1u)) >> 8);
}

/* XOR the buffer in place.  The keys must always advance with the *plain*
 * byte: during encryption that is the input byte, during decryption the
 * one just recovered - stepping on the ciphertext would produce a stream
 * no other ZIP reader can decode.                                      */
void zipcrypt_crypt(zipcrypt_t *c, void *buf, u32 len, int decrypt) {
    u8 *p = (u8 *)buf;
    for (u32 i = 0; i < len; i++) {
        u8 in  = p[i];
        u8 out = (u8)(in ^ zipcrypt_keystream(c));
        p[i] = out;
        zipcrypt_step(c, decrypt ? out : in);
    }
}

/* ==================================================================== */
/* Little-endian helpers                                                */
/* ==================================================================== */

static u32 rd32(const u8 *p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
static u16 rd16(const u8 *p) { return (u16)((u32)p[0] | ((u32)p[1] << 8)); }

static void wr16(u8 *p, u32 v) {
    p[0] = (u8)(v & 0xFF);
    p[1] = (u8)((v >> 8) & 0xFF);
}
static void wr32(u8 *p, u32 v) {
    p[0] = (u8)(v & 0xFF);
    p[1] = (u8)((v >> 8) & 0xFF);
    p[2] = (u8)((v >> 16) & 0xFF);
    p[3] = (u8)((v >> 24) & 0xFF);
}

#define SIG_LOCAL   0x04034B50u
#define SIG_CENTRAL 0x02014B50u
#define SIG_EOCD    0x06054B50u

/* ==================================================================== */
/* reader                                                               */
/* ==================================================================== */

int zip_open(zip_t *z, const u8 *data, u32 size) {
    if (!z || !data || size < 22) return -1;
    z->data = data;
    z->size = size;
    z->count = 0;
    z->cd_off = 0;

    /* the EOCD sits at the end, possibly followed by a file comment */
    u32 back = size - 22;
    if (back > 65535u) back = 65535u;
    for (u32 i = 0; i <= back; i++) {
        u32 off = size - 22 - i;
        if (rd32(data + off) != SIG_EOCD) continue;
        u16 comment = rd16(data + off + 20);
        if (off + 22u + comment > size) continue;
        z->count = rd16(data + off + 10);
        z->cd_off = rd32(data + off + 16);
        if (z->cd_off > size) return -1;
        return 0;
    }
    return -1;
}

int zip_count(const zip_t *z) { return z ? (int)z->count : 0; }

static int zip_read_central(const zip_t *z, u32 off, zip_entry_t *out) {
    if (off + 46 > z->size) return -1;
    const u8 *p = z->data + off;
    if (rd32(p) != SIG_CENTRAL) return -1;

    u16 nlen  = rd16(p + 28);
    u16 extra = rd16(p + 30);
    u16 cmt   = rd16(p + 32);
    if (off + 46u + nlen + extra + cmt > z->size) return -1;

    out->flags       = rd16(p + 8);
    out->method      = rd16(p + 10);
    out->dos_time    = rd16(p + 12);
    out->dos_date    = rd16(p + 14);
    out->crc         = rd32(p + 16);
    out->comp_size   = rd32(p + 20);
    out->uncomp_size = rd32(p + 24);
    out->local_off   = rd32(p + 42);

    u32 n = nlen;
    if (n >= ZIP_MAX_NAME) n = ZIP_MAX_NAME - 1;
    memcpy(out->name, p + 46, n);
    out->name[n] = 0;
    return 0;
}

int zip_get(const zip_t *z, int idx, zip_entry_t *out) {
    if (!z || !out || idx < 0 || (u32)idx >= z->count) return -1;
    u32 off = z->cd_off;
    for (int i = 0; i <= idx; i++) {
        if (i == idx) return zip_read_central(z, off, out);
        if (off + 46 > z->size) return -1;
        if (rd32(z->data + off) != SIG_CENTRAL) return -1;
        u16 nlen  = rd16(z->data + off + 28);
        u16 extra = rd16(z->data + off + 30);
        u16 cmt   = rd16(z->data + off + 32);
        off += 46u + nlen + extra + cmt;
    }
    return -1;
}

int zip_find(const zip_t *z, const char *name) {
    if (!z || !name) return -1;
    zip_entry_t e;
    for (u32 i = 0; i < z->count; i++) {
        if (zip_get(z, (int)i, &e)) break;
        if (strcmp(e.name, name) == 0) return (int)i;
    }
    return -1;
}

int zip_extract(const zip_t *z, int idx, const char *password,
                u8 *dst, u32 dstcap, u32 *outlen) {
    zip_entry_t e;
    if (zip_get(z, idx, &e)) return -1;
    if (!dst) return -1;

    /* the local header can disagree with the central one, so trust it */
    if (e.local_off + 30 > z->size) return -1;
    const u8 *lh = z->data + e.local_off;
    if (rd32(lh) != SIG_LOCAL) return -1;
    u16 nlen  = rd16(lh + 26);
    u16 extra = rd16(lh + 28);
    u32 data_off = e.local_off + 30u + nlen + extra;
    if (data_off + e.comp_size > z->size) return -1;
    if (e.uncomp_size > dstcap) return -2;

    const u8 *payload = z->data + data_off;
    u32       plen    = e.comp_size;
    u8       *scratch = NULL;

    if (e.flags & ZIP_FLAG_ENCRYPTED) {
        if (!password || plen < 12) return -1;
        scratch = (u8 *)malloc(plen);
        if (!scratch) return -1;
        memcpy(scratch, payload, plen);

        zipcrypt_t c;
        zipcrypt_init(&c, password);
        zipcrypt_crypt(&c, scratch, 12, 1);        /* advances the keys */
        /* last header byte: the high byte of the CRC, or - when the
         * entry carries a data descriptor, which is what Info-ZIP
         * writes for encrypted members - the high byte of the DOS time
         * (APPNOTE 6.1.2.1) */
        u8 want = (e.flags & ZIP_FLAG_DATADESC)
                      ? (u8)((rd16(lh + 10) >> 8) & 0xFF)
                      : (u8)((e.crc >> 24) & 0xFF);
        if (scratch[11] != want) {
            free(scratch);
            return -1;                             /* wrong password */
        }
        zipcrypt_crypt(&c, scratch + 12, plen - 12, 1);
        payload = scratch + 12;                    /* past the 12 byte header */
        plen -= 12;
    }

    int rc;
    u32 produced = 0;
    if (e.method == ZIP_METHOD_STORE) {
        if (plen > dstcap) { rc = -2; goto out; }
        memcpy(dst, payload, plen);
        produced = plen;
        rc = 0;
    } else if (e.method == ZIP_METHOD_DEFLATE) {
        rc = inflate_raw(payload, plen, dst, dstcap, &produced);
        if (rc == 0 && e.uncomp_size && produced != e.uncomp_size) rc = -1;
    } else {
        rc = -1;                                   /* method we do not know */
    }

    if (rc == 0 && crc32_update(0, dst, produced) != e.crc) rc = -1;
    if (rc == 0 && outlen) *outlen = produced;

out:
    if (scratch) free(scratch);
    return rc;
}

/* ==================================================================== */
/* writer                                                               */
/* ==================================================================== */

#define ZIP_MAX_ENTRIES 128

typedef struct {
    char name[ZIP_MAX_NAME];
    u32  local_off;
    u32  crc;
    u32  comp_size;
    u32  uncomp_size;
    u16  method;
    u16  flags;
} zipw_ent;

struct zip_writer {
    u8      *buf;
    u32      cap;
    u32      len;
    u32      count;
    int      finished;
    zipw_ent ent[ZIP_MAX_ENTRIES];
};

/* 2000-01-01 00:00 in MS-DOS form: a fixed stamp keeps archives stable */
#define ZIP_DOS_DATE 0x2821u
#define ZIP_DOS_TIME 0x0000u

zip_writer_t *zip_writer_new(u32 cap) {
    if (cap < 256) return NULL;
    zip_writer_t *w = (zip_writer_t *)malloc(sizeof(zip_writer_t));
    if (!w) return NULL;
    w->buf = (u8 *)malloc(cap);
    if (!w->buf) { free(w); return NULL; }
    w->cap = cap;
    w->len = 0;
    w->count = 0;
    w->finished = 0;
    return w;
}

void zip_writer_free(zip_writer_t *w) {
    if (!w) return;
    free(w->buf);
    free(w);
}

const u8 *zip_writer_data(const zip_writer_t *w) { return w ? w->buf : NULL; }

static int zw_need(zip_writer_t *w, u32 n) {
    return (w->len + n > w->cap) ? -1 : 0;
}

/* append the central directory and the EOCD record; idempotent */
int zip_writer_finish(zip_writer_t *w) {
    if (!w) return -1;
    if (w->finished) return 0;

    u32 cd_off = w->len;
    for (u32 i = 0; i < w->count; i++) {
        zipw_ent *e = &w->ent[i];
        u32 nlen = (u32)strlen(e->name);
        if (zw_need(w, 46 + nlen)) return -1;
        u8 *p = w->buf + w->len;
        wr32(p + 0, SIG_CENTRAL);
        /* version made by: host = Unix, creator = 2.0.  Info-ZIP only
         * honours the UTF-8 name flag when the host byte says Unix and
         * then takes the mode from the external attributes, so publish
         * a plain 0644 there instead of leaving both fields zero       */
        wr16(p + 4, 0x0314);
        wr16(p + 6, 20);              /* version needed   */
        wr16(p + 8, e->flags);
        wr16(p + 10, e->method);
        wr16(p + 12, ZIP_DOS_TIME);
        wr16(p + 14, ZIP_DOS_DATE);
        wr32(p + 16, e->crc);
        wr32(p + 20, e->comp_size);
        wr32(p + 24, e->uncomp_size);
        wr16(p + 28, nlen);
        wr16(p + 30, 0);              /* extra    */
        wr16(p + 32, 0);              /* comment  */
        wr16(p + 34, 0);              /* disk     */
        wr16(p + 36, 0);              /* internal attributes */
        wr32(p + 38, 0x81A40000u);    /* external attributes: 0100644 */
        wr32(p + 42, e->local_off);
        memcpy(p + 46, e->name, nlen);
        w->len += 46 + nlen;
    }
    u32 cd_size = w->len - cd_off;

    if (zw_need(w, 22)) return -1;
    u8 *p = w->buf + w->len;
    wr32(p + 0, SIG_EOCD);
    wr16(p + 4, 0);
    wr16(p + 6, 0);
    wr16(p + 8, w->count);
    wr16(p + 10, w->count);
    wr32(p + 12, cd_size);
    wr32(p + 16, cd_off);
    wr16(p + 20, 0);
    w->len += 22;

    w->finished = 1;
    return 0;
}

u32 zip_writer_size(zip_writer_t *w) {
    if (!w) return 0;
    if (!w->finished && zip_writer_finish(w)) return 0;
    return w->len;
}

int zip_writer_add(zip_writer_t *w, const char *name, const u8 *data, u32 len,
                   const char *password, int level) {
    if (!w || !name || (!data && len)) return -1;
    if (w->finished) return -1;                 /* must finish only at the end */
    u32 nlen = (u32)strlen(name);
    if (nlen == 0 || nlen >= ZIP_MAX_NAME) return -1;
    if (w->count >= ZIP_MAX_ENTRIES) return -1;

    u32 crc = crc32_update(0, data, len);

    /* compress first: the local header needs the final sizes */
    u32 bound = len + len / 2 + 64;
    u8 *comp = (u8 *)malloc(bound);
    if (!comp) return -1;

    int cclen;
    u16 method;
    int dl = deflate_raw(data, len, comp, bound, level);
    if (dl < 0) { free(comp); return -1; }
    if ((u32)dl < len) {
        cclen = dl;
        method = ZIP_METHOD_DEFLATE;
    } else {
        memcpy(comp, data, len);
        cclen = (int)len;
        method = ZIP_METHOD_STORE;
    }

    zipcrypt_t c;
    if (password) zipcrypt_init(&c, password);
    u32 pay = (u32)cclen + (password ? 12u : 0u);

    zipw_ent *e = &w->ent[w->count];
    memcpy(e->name, name, nlen + 1);
    e->local_off   = w->len;
    e->crc         = crc;
    e->comp_size   = pay;
    e->uncomp_size = len;
    e->method      = method;
    /* CP437 is the historic default, so anything outside ASCII has to
     * announce UTF-8 or readers will mangle it                          */
    u16 flags = 0;
    for (u32 i = 0; i < nlen; i++)
        if ((u8)name[i] >= 0x80) { flags |= ZIP_FLAG_UTF8; break; }
    if (password) flags |= ZIP_FLAG_ENCRYPTED;
    e->flags = flags;

    if (zw_need(w, 30 + nlen + pay)) { free(comp); return -2; }
    u8 *p = w->buf + w->len;
    wr32(p + 0, SIG_LOCAL);
    wr16(p + 4, 20);                 /* version needed */
    wr16(p + 6, e->flags);
    wr16(p + 8, method);
    wr16(p + 10, ZIP_DOS_TIME);
    wr16(p + 12, ZIP_DOS_DATE);
    wr32(p + 14, crc);
    wr32(p + 18, pay);
    wr32(p + 22, len);
    wr16(p + 26, nlen);
    wr16(p + 28, 0);
    memcpy(p + 30, name, nlen);
    w->len += 30 + nlen;

    if (password) {
        /* 12 byte header; byte 11 carries the high CRC byte so the
         * reader can tell a wrong password from corrupt data          */
        u8 head[12];
        for (int i = 0; i < 12; i++) head[i] = (u8)(0x5A + i * 7);
        head[11] = (u8)((crc >> 24) & 0xFF);
        zipcrypt_crypt(&c, head, 12, 0);           /* advances the keys */
        memcpy(w->buf + w->len, head, 12);
        w->len += 12;
        zipcrypt_crypt(&c, comp, (u32)cclen, 0);   /* same key stream   */
    }

    memcpy(w->buf + w->len, comp, (u32)cclen);
    w->len += (u32)cclen;
    free(comp);

    w->count++;
    return 0;
}
