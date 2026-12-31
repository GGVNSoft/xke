#include "RSA.H"
#include "STRING.H"

/* RSA-4096 with RSASSA-PKCS1-v1_5 (RFC 8017): the private operation runs
 * with the Chinese Remainder Theorem - two 2048-bit exponentiations
 * instead of one 4096-bit one - and every signature is re-verified with
 * the public key before it is returned. The key below is the machine
 * identity, frozen at build time the way the ed25519 seed is: it is the
 * sshd host key and root's authorised user key at the same time. */

/* DigestInfo prefixes of EMSA-PKCS1-v1_5 (RFC 8017 appendix B.1):
 * SEQUENCE { OID sha256/sha512, NULL } followed by the digest slot */
static const u8 di_sha256[19] = {
    0x30, 0x31, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01,
    0x65, 0x03, 0x04, 0x02, 0x01, 0x05, 0x00, 0x04, 0x20 };
static const u8 di_sha512[19] = {
    0x30, 0x51, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01,
    0x65, 0x03, 0x04, 0x02, 0x03, 0x05, 0x00, 0x04, 0x40 };

static const char RSA_N[] =
    "b8695327b02313eadeb7b451b8f8db1bb8fd2015e0b58cc17367b8a8aebcceb3"
    "2d82dfc29087cdafe36302e51c0d944c3599ce13f1e151bc00b02b3e2763df94"
    "c739067872812f551e14e4522008bf9070855419c7680d4efd01d78f40f9aa5d"
    "05787073dc6e1c18a6d000ac5a1988ad4908076c729feaa453b2871e3bdca712"
    "539ccfd8d5037208f5b2495f20cafeb7cb5db21c2b4b1b53affb8d93437c1a88"
    "012f986fd2b19be00e4a2a0232ad0de82cab5b5ac2c64a8a51f2e11ab7fe2d7e"
    "bd8b0e2420df7905a6df4740475fc8500bc5e58e2cc61d7a9d223093f510136f"
    "6492821794eef4357f68074b2ca45ec324479c8dd0e854afd0d2b3b8407e50bb"
    "98f6167071ecbbb5dd80edd4ddfdfc1cfcce3e7f5a4694dba78ce2d27d2e63ae"
    "ed005e0fa03db92897d9be46db4af88c2d6994800baec38f491e4c9ba9b4a409"
    "45152216114ddbfd594e4d705b60aad12024b65c4b3c669c0fb45825bb0bfdb1"
    "5b994af60452d9cdbbc445c2a045b1d386ac2dfa004f81cb6adae0b5fe8c1245"
    "823e04137a04dbf5b2d01b37b59b282d5f248634b1dc5e229c86959ee12d511f"
    "24b1edce130b10678574ad7c31e918912a5653eb63355714ddeca9fffb2a2cb8"
    "915a4f48673aa50e8dfe594c93b0fa160f0c942a672e755dbfbb1792494f6402"
    "bea9008eee730986afbb41ef63ea4005131c67e72971829416a578a34123eb47";

static const char RSA_E[] =
    "010001";

static const char RSA_P[] =
    "f41c6c33707bb70bb0b10ecee68b08da00dad91c4821442cdadd0e9eb318d795"
    "911017d47f472b3404c3affa857e255f09ad6fa51166ace776b03fef1c29a52c"
    "82f434032f747acf08cbc96906eaf956c82419294d292e3098d2526250f8246d"
    "9a102e4baa3ce0fa95c6d52708c99814dd5df8bea8cb2d0bf70a52f4a893dd50"
    "6fe18a55af6d527378ad44d79da6a19c21c20e786539ec8048caa72372c4d0e6"
    "a6db7e4d553834c9456f1f08c90a18d6ef22ddc504aa1bb057d74ac68af460e5"
    "9a33782213c2a5dc76057ea832e8553d76a3038f64d3c417b2f7a5ae283c554d"
    "384e88d38b1c358e117c1e95b06119f1373138516a9324330dcaf7b6a5bf978f";

static const char RSA_Q[] =
    "c164913932feee277109a65daf9c753f5fe4331a5c01beade6c93b74cd385b87"
    "916a84f348bc49e1a9c1d31a1036e8c777897b85b79481995bb9d437bf19f29f"
    "11fb409a23751077e443f43f21e7722433aa3c382d29afa57a60af4d7192ba9d"
    "67284d15ee7fa39cfd17882d205b8fe69d327313faae61cb995088351075a56f"
    "4ad7842f1a32c00c2c2606ef8d09746554220475f34b2ec356bd0fc529456cbd"
    "f4e0de8613b81634530aa1f7998a806aeabb10dc066d45430ec9f1c79714e464"
    "71ccdb4458e3da77aca9778ee551c075163350d351fe12ce2e01311be507a703"
    "c919877f0bacb0413eb621af2b5524ecd581e25499c92c3716ec04fb7ad554c9";

static const char RSA_DP[] =
    "650cb2f9a431823753a027aa1c2327b9deaab93f0cd8c078f4ec9715b8bbaada"
    "5e1f544e0195fb5b60318552661a2eec257c66ffe4b12517f7b8c3ee7e30fb0f"
    "eef199ea4ba5a304baf668dc922188af94cfe49e85336bcc70267835fca08bab"
    "d71fa59a6ad122ac787dc354923da937d1df098e1b1f67f950fd3413d508c88f"
    "7890db8bd6bfa166ed68845be105ce566c5f0150734ec408e2990911127c48a1"
    "8226d024c107304ab4f467db62254cdd0446e198a1f2acdd95af286401b761b9"
    "09d90e7cc4c34997763f960b986f3681e7ef5914edbeffa873cc320862dd7ece"
    "2565d51c04b4dbb280a8699cbb53a6c2847f5a79d16d3189f4c6b53e2564a71f";

static const char RSA_DQ[] =
    "12b56be720abd0d637f53b06ed2a319d83e54b9c4d324e03fcc392e0e5c981f1"
    "477c0a888e8cc888f0273408dd70b26c39802f56ec3f8d9a0c6999c21ad6a3c6"
    "07b34ab89e9d808e58a2ca4a213986ad41e242191d255f3c9eee238756695f6c"
    "42c27f5293d3fd3bfeaffc18817cda1af1322437d694701986276845d9e5c7af"
    "508a30db6da96332ca429381311fad06f070aa05cf1782da9ad58765076d13eb"
    "fc78948e5bf1ff13e8c4aa8e8d67fcac5b30e59ca37286b4ca0577425bb745b1"
    "01e15384f52475ca06060eeedff85ca9f70fd7cdd9acbe9cfb8e59f5dcde34a6"
    "051a57254f37d1853e4fd84a5de2cac3ae93f615411b590fab4401e76226a921";

static const char RSA_QI[] =
    "860a6c123ed5b728b2bf12bada396a699accac5c7d5b477753d30b04ec1752b6"
    "54c1ce385541783fcda0a6e32e8a555f87058c6be16c7ffa95d7893bceff9716"
    "560476ff222b3d5316a63203681830ec3adeec275459791c851b387de96e63d2"
    "4e569b97505ad3c83f56c353944b33b0560097fa7d9bd3dbd6f89654f3a9dea9"
    "4db2cda409fbc1759adf738d13ef9515922c44138495d7753b56d05f4adca3b9"
    "5a3b9ce78bded7700776307aeea87f1b19d37ab35c252e063261777949ea0f41"
    "658f31e1a7a1799e7d7685b4e4e367cef4e8671423fad7d9f98dfe9f51e7f5b5"
    "b7206bd715f6c8d760719bdcbab4168076c9301a7994fce734137f1a26b0dd3b";

static rsa_key_t g_os_key;
static int g_os_ready;

/* one workspace: signing and verifying never overlap in the single
 * threaded kernel, exactly like BIGNUM's own ws_* buffers */
static u8 ws_buf[2][RSA_KEY_BYTES];
static bn_t ws_bn[8];

const rsa_key_t *rsa_os_key(void) {
    if (!g_os_ready) {
        bn_from_hex(&g_os_key.n, RSA_N);
        bn_from_hex(&g_os_key.e, RSA_E);
        bn_from_hex(&g_os_key.p, RSA_P);
        bn_from_hex(&g_os_key.q, RSA_Q);
        bn_from_hex(&g_os_key.dP, RSA_DP);
        bn_from_hex(&g_os_key.dQ, RSA_DQ);
        bn_from_hex(&g_os_key.qInv, RSA_QI);
        g_os_key.n_bytes = (bn_bits(&g_os_key.n) + 7) / 8;
        g_os_ready = 1;
    }
    return &g_os_key;
}

static void put_u32(u8 *o, u32 *p, u32 v) {
    o[(*p)++] = (u8)(v >> 24);
    o[(*p)++] = (u8)(v >> 16);
    o[(*p)++] = (u8)(v >> 8);
    o[(*p)++] = (u8)v;
}

/* mpint on the wire (RFC 4253 section 5): strip leading zeros, prepend a
 * sign byte when the top bit of the first remaining byte is set */
static u32 mpint_put(u8 *o, u32 cap, const u8 *bin, u32 n) {
    u32 p = 0;
    while (n && bin[0] == 0) { bin++; n--; }
    if (n && (bin[0] & 0x80)) {
        if (cap < 5 + n) return 0;
        put_u32(o, &p, n + 1);
        o[p++] = 0;
        memcpy(o + p, bin, n);
        p += n;
    } else {
        if (cap < 4 + n) return 0;
        put_u32(o, &p, n);
        if (n) { memcpy(o + p, bin, n); p += n; }
    }
    return p;
}

u32 rsa_key_blob(const rsa_key_t *k, u8 *out, u32 cap) {
    static u8 nb[RSA_KEY_BYTES + 1], eb[8];
    u32 nl, el, p = 0, w;

    if (!k || !out) return 0;
    nl = bn_to_bin(&k->n, nb, sizeof(nb));
    el = bn_to_bin(&k->e, eb, sizeof(eb));
    if (!nl || !el) return 0;
    if (cap < 11 + 4 + el + 4 + nl + 1) return 0;
    put_u32(out, &p, 7);
    memcpy(out + p, "ssh-rsa", 7);
    p += 7;
    w = mpint_put(out + p, cap - p, eb, el);
    if (!w) return 0;
    p += w;
    w = mpint_put(out + p, cap - p, nb, nl);
    if (!w) return 0;
    return p + w;
}

u32 rsa_key_n(const rsa_key_t *k, u8 *out, u32 cap) {
    if (!k || !out) return 0;
    return bn_to_bin(&k->n, out, cap);
}

u32 rsa_key_e(const rsa_key_t *k, u8 *out, u32 cap) {
    if (!k || !out) return 0;
    return bn_to_bin(&k->e, out, cap);
}

/* EMSA-PKCS1-v1_5: 0x00 0x01 FF...FF 0x00 DigestInfo digest into em[k] */
static int pkcs1_encode(u8 *em, u32 k, int sha512, const u8 *digest,
                        u32 dlen) {
    const u8 *di = sha512 ? di_sha512 : di_sha256;
    u32 t = 19 + dlen;

    if (dlen != (sha512 ? 64u : 32u)) return 0;
    if (k < t + 11) return 0;              /* k - t - 3 >= 8 padding bytes */
    em[0] = 0x00;
    em[1] = 0x01;
    for (u32 i = 2; i + t + 1 < k; i++) em[i] = 0xff;
    em[k - t - 1] = 0x00;
    memcpy(em + k - t, di, 19);
    memcpy(em + k - t + 19, digest, dlen);
    return 1;
}

/* CRT private operation (RFC 8017 section 8.1.2): m1 = em^dP mod p,
 * m2 = em^dQ mod q, h = qInv (m1 - m2) mod p, m = m2 + q h. Returns 0
 * when the recombination left the modulus, which a faulted result does. */
static int rsa_crt(const rsa_key_t *k, const bn_t *em, bn_t *out) {
    bn_t *m1 = &ws_bn[0], *m2 = &ws_bn[1], *df = &ws_bn[2];
    bn_t *h = &ws_bn[3], *t = &ws_bn[4];

    bn_modexp(m1, em, &k->dP, &k->p);
    bn_modexp(m2, em, &k->dQ, &k->q);
    if (bn_cmp(m1, m2) >= 0) {
        bn_sub(df, m1, m2);
    } else {
        bn_add(t, m1, &k->p);              /* keep the difference positive */
        bn_sub(df, t, m2);
    }
    bn_modmul(h, &k->qInv, df, &k->p);
    bn_mul(t, &k->q, h);                   /* 32 + 32 limbs, fits bn_t */
    bn_add(out, m2, t);
    return bn_cmp(out, &k->n) < 0;
}

u32 rsa_sign(const rsa_key_t *k, int sha512, const u8 *digest, u32 dlen,
             u8 *out, u32 cap) {
    u8 *em = ws_buf[0], *chk = ws_buf[1];
    bn_t *em_bn = &ws_bn[6], *m = &ws_bn[5], *c = &ws_bn[7];
    u32 cl;

    if (!k || !digest || !out) return 0;
    if (!pkcs1_encode(em, k->n_bytes, sha512, digest, dlen)) return 0;
    if (!bn_from_bin(em_bn, em, k->n_bytes)) return 0;
    if (!rsa_crt(k, em_bn, m)) return 0;

    /* prove the signature before releasing it: m^e mod n must give the
     * padded digest back (this also catches arithmetic faults) */
    bn_modexp(c, m, &k->e, &k->n);
    cl = bn_to_bin(c, chk, RSA_KEY_BYTES);
    if (cl != k->n_bytes - 1 || memcmp(chk, em + 1, k->n_bytes - 1) != 0)
        return 0;
    return bn_to_bin(m, out, cap);
}

int rsa_verify(const u8 *n, u32 n_len, const u8 *e, u32 e_len,
               int sha512, const u8 *digest, u32 dlen,
               const u8 *sig, u32 sig_len) {
    u8 *em = ws_buf[0], *got = ws_buf[1];
    bn_t *nb = &ws_bn[0], *eb = &ws_bn[1], *sb = &ws_bn[2], *rb = &ws_bn[3];
    u32 gl;

    if (!n || !e || !digest || !sig) return 0;
    while (n_len && n[0] == 0) { n++; n_len--; }   /* mpint sign byte */
    while (e_len && e[0] == 0) { e++; e_len--; }
    while (sig_len && sig[0] == 0) { sig++; sig_len--; }
    if (n_len == 0 || n_len > RSA_KEY_BYTES) return 0;
    if (e_len == 0 || e_len > 8) return 0;           /* bound the exponent */
    if (sig_len == 0 || sig_len > RSA_KEY_BYTES) return 0;
    if (!pkcs1_encode(em, n_len, sha512, digest, dlen)) return 0;
    if (!bn_from_bin(nb, n, n_len)) return 0;
    if (!bn_from_bin(eb, e, e_len)) return 0;
    if (!bn_from_bin(sb, sig, sig_len)) return 0;
    if (bn_is_zero(nb) || bn_cmp(sb, nb) >= 0) return 0;

    bn_modexp(rb, sb, eb, nb);
    gl = bn_to_bin(rb, got, RSA_KEY_BYTES);
    return gl == n_len - 1 && memcmp(got, em + 1, n_len - 1) == 0;
}
