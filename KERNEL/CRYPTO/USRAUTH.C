#include "USRAUTH.H"
#include "ED25519.H"
#include "SHA256.H"
#include "SHA512.H"
#include "RSA.H"
#include "STRING.H"

/* RFC 4252 wire codec: service and userauth messages ride inside the sealed
 * binary packets of SSHPKT, so everything here works on plain payloads */

static const char svc_userauth[] = "ssh-userauth";
static const char svc_connection[] = "ssh-connection";
static const char alg_ed25519[]  = "ssh-ed25519";
static const char alg_rsa256[]   = "rsa-sha2-256";
static const char alg_rsa512[]   = "rsa-sha2-512";
static const char alg_ssh_rsa[]  = "ssh-rsa";   /* RSA blob format, RFC 8332 */
static const char method_pass[]  = "password";
static const char method_key[]   = "publickey";
static const char fail_names[]   = "password,publickey";

#define SVC_LEN     ((u32)sizeof(svc_userauth) - 1)      /* 12 */
#define CONN_LEN    ((u32)sizeof(svc_connection) - 1)    /* 14 */
#define ALG_LEN     ((u32)sizeof(alg_ed25519) - 1)       /* 11 */
#define RSA_ALG_LEN ((u32)sizeof(alg_rsa512) - 1)        /* 12 */
#define BLOB_LEN    (4 + ALG_LEN + 4 + 32)   /* public key blob on the wire */
#define SIG_LEN     (4 + ALG_LEN + 4 + 64)   /* signature blob on the wire  */

/* the message a publickey signature covers: string(session id) || prefix */
static u8 g_signed[4 + 64 + SSH_AUTH_MAX];

static void put_u32(u8 *o, u32 *p, u32 v) {
    o[(*p)++] = (u8)(v >> 24);
    o[(*p)++] = (u8)(v >> 16);
    o[(*p)++] = (u8)(v >> 8);
    o[(*p)++] = (u8)v;
}

static void put_bytes(u8 *o, u32 *p, const void *b, u32 n) {
    put_u32(o, p, n);
    memcpy(o + *p, b, n);
    *p += n;
}

static void put_str(u8 *o, u32 *p, const char *s) {
    put_bytes(o, p, s, (u32)strlen(s));
}

static int get_u32(const u8 *i, u32 len, u32 *p, u32 *v) {
    if (*p > len || len - *p < 4) return 0;
    *v = ((u32)i[*p] << 24) | ((u32)i[*p + 1] << 16) |
         ((u32)i[*p + 2] << 8) | (u32)i[*p + 3];
    *p += 4;
    return 1;
}

static int get_bytes(const u8 *i, u32 len, u32 *p, const u8 **b, u32 *n) {
    if (!get_u32(i, len, p, n)) return 0;
    if (*p > len || len - *p < *n) return 0;
    *b = i + *p;
    *p += *n;
    return 1;
}

/* copy a wire string into a NUL-terminated buffer for the callbacks */
static int get_cstr(const u8 *i, u32 len, u32 *p, char *out, u32 cap) {
    const u8 *b;
    u32 n;
    if (!get_bytes(i, len, p, &b, &n)) return 0;
    if (n >= cap) return 0;
    memcpy(out, b, n);
    out[n] = 0;
    return 1;
}

static u32 reply_failure(u8 *out, u32 cap) {
    if (cap < 1 + 4 + (u32)strlen(fail_names) + 1) return 0;
    out[0] = SSH_MSG_USERAUTH_FAILURE;
    u32 p = 1;
    put_str(out, &p, fail_names);
    out[p++] = 0;                   /* partial success = false */
    return p;
}

static u32 reply_success(u8 *out, u32 cap) {
    if (cap < 1) return 0;
    out[0] = SSH_MSG_USERAUTH_SUCCESS;
    return 1;
}

u32 ssh_auth_sig_input(const u8 *sid, u32 sid_len, const u8 *prefix,
                       u32 prefix_len, u8 *out, u32 cap) {
    u32 p = 0;

    if (!sid || !prefix || !out || sid_len > 64) return 0;
    if (cap < 4 + sid_len || cap - 4 - sid_len < prefix_len) return 0;
    put_u32(out, &p, sid_len);       /* string session identifier */
    memcpy(out + p, sid, sid_len);
    p += sid_len;
    memcpy(out + p, prefix, prefix_len);
    return p + prefix_len;
}

u32 ssh_auth_service(const u8 *req, u32 len, u8 *out, u32 cap) {
    const u8 *svc;
    u32 n, p;

    if (!req || len < 1 || req[0] != SSH_MSG_SERVICE_REQUEST) return 0;
    p = 1;
    if (!get_bytes(req, len, &p, &svc, &n)) return 0;
    if (n != SVC_LEN || memcmp(svc, svc_userauth, SVC_LEN) != 0) return 0;
    if (cap < 1 + 4 + SVC_LEN) return 0;

    out[0] = SSH_MSG_SERVICE_ACCEPT;
    p = 1;
    put_str(out, &p, svc_userauth);
    return p;
}

static int key_authorised(const ssh_auth_t *a, const u8 key[32]) {
    if (!a->auth_keys) return 0;
    for (u32 i = 0; i < a->auth_keys_n; i++)
        if (memcmp(a->auth_keys + 32 * i, key, 32) == 0) return 1;
    return 0;
}

/* strip the mpint sign/zero padding so two encodings of the same value
 * compare equal */
static const u8 *mpint_val(const u8 *b, u32 *n) {
    while (*n && b[0] == 0) { b++; (*n)--; }
    return b;
}

/* is this the authorised RSA public key? Both modulus and exponent must
 * match the stored blob (RFC 8332 section 3: ssh-rsa format) */
static int rsa_blob_authorised(const ssh_auth_t *a, const u8 *n, u32 n_len,
                              const u8 *e, u32 e_len) {
    const u8 *b;
    u32 bl = a->auth_rsa_n, inner_len, rn_len, re_len;
    const u8 *inner, *re, *rn;
    u32 bp = 0;

    if (!a->auth_rsa || !n || !e) return 0;
    n = mpint_val(n, &n_len);
    e = mpint_val(e, &e_len);
    b = a->auth_rsa;
    if (!get_bytes(b, bl, &bp, &inner, &inner_len)) return 0;
    if (inner_len != (u32)sizeof(alg_ssh_rsa) - 1 ||
        memcmp(inner, alg_ssh_rsa, inner_len) != 0)
        return 0;
    if (!get_bytes(b, bl, &bp, &re, &re_len)) return 0;
    if (!get_bytes(b, bl, &bp, &rn, &rn_len)) return 0;
    re = mpint_val(re, &re_len);
    rn = mpint_val(rn, &rn_len);
    return rn_len == n_len && re_len == e_len &&
           memcmp(rn, n, n_len) == 0 && memcmp(re, e, e_len) == 0;
}

u32 ssh_auth_request(const ssh_auth_t *a, const u8 *req, u32 len,
                     u8 *out, u32 cap) {
    char user[33], pass[65];
    const u8 *svc, *method;
    u32 p = 0, sl, ml;

    if (!a || !req || len < 1 || req[0] != SSH_MSG_USERAUTH_REQUEST)
        return 0;
    p = 1;
    if (!get_cstr(req, len, &p, user, sizeof(user))) return 0;
    if (!get_bytes(req, len, &p, &svc, &sl)) return 0;
    if (sl != CONN_LEN || memcmp(svc, svc_connection, CONN_LEN) != 0) return 0;
    if (a->user && strcmp(user, a->user) != 0) return reply_failure(out, cap);
    if (!get_bytes(req, len, &p, &method, &ml)) return 0;

    if (ml == (u32)strlen(method_pass) && memcmp(method, method_pass, ml) == 0) {
        u32 change;
        if (p >= len) return 0;
        change = req[p++];          /* TRUE = password change requested */
        if (!get_cstr(req, len, &p, pass, sizeof(pass)))
            return reply_failure(out, cap);
        if (change || !a->password_ok) return reply_failure(out, cap);
        if (!a->password_ok(user, pass)) return reply_failure(out, cap);
        return reply_success(out, cap);
    }

    if (ml == (u32)strlen(method_key) && memcmp(method, method_key, ml) == 0) {
        const u8 *alg, *blob, *inner, *key, *sigb, *sa, *sig;
        u32 algn, blobn, has_sig, prefix_len, sl;
        u32 bp = 0, inner_len, key_len;
        int is_rsa;

        if (p >= len) return 0;
        has_sig = req[p++];
        if (!get_bytes(req, len, &p, &alg, &algn)) return 0;
        if (!get_bytes(req, len, &p, &blob, &blobn)) return 0;
        prefix_len = p;             /* the signature input ends after the blob */
        is_rsa = (algn == RSA_ALG_LEN &&
                  (memcmp(alg, alg_rsa256, RSA_ALG_LEN) == 0 ||
                   memcmp(alg, alg_rsa512, RSA_ALG_LEN) == 0));
        if (!is_rsa && (algn != ALG_LEN || memcmp(alg, alg_ed25519, ALG_LEN) != 0))
            return reply_failure(out, cap);

        if (is_rsa) {
            /* RFC 8332 section 3: the blob stays in ssh-rsa format and the
             * signature algorithm name must equal the request's name */
            const u8 *rn, *re;
            u32 rn_len, re_len, sp = 0, san, sign;
            u8 digest[64];
            int big = memcmp(alg, alg_rsa512, RSA_ALG_LEN) == 0;

            if (!get_bytes(blob, blobn, &bp, &inner, &inner_len))
                return reply_failure(out, cap);
            if (inner_len != (u32)sizeof(alg_ssh_rsa) - 1 ||
                memcmp(inner, alg_ssh_rsa, inner_len) != 0)
                return reply_failure(out, cap);
            if (!get_bytes(blob, blobn, &bp, &re, &re_len))
                return reply_failure(out, cap);
            if (!get_bytes(blob, blobn, &bp, &rn, &rn_len))
                return reply_failure(out, cap);
            if (!rsa_blob_authorised(a, rn, rn_len, re, re_len))
                return reply_failure(out, cap);

            if (!has_sig) {         /* probe: is this key worth trying? */
                if (cap < 1 + 4 + algn + 4 + blobn) return 0;
                out[0] = SSH_MSG_USERAUTH_PK_OK;
                u32 q = 1;
                put_bytes(out, &q, alg, algn);
                put_bytes(out, &q, blob, blobn);
                return q;
            }

            if (!get_bytes(req, len, &p, &sigb, &blobn))
                return reply_failure(out, cap);
            if (!get_bytes(sigb, blobn, &sp, &sa, &san))
                return reply_failure(out, cap);
            if (san != algn || memcmp(sa, alg, algn) != 0)
                return reply_failure(out, cap);
            if (!get_bytes(sigb, blobn, &sp, &sig, &sign) ||
                sign == 0 || sign > RSA_KEY_BYTES)
                return reply_failure(out, cap);

            sl = ssh_auth_sig_input(a->session_id, a->sid_len, req, prefix_len,
                                    g_signed, sizeof(g_signed));
            if (!sl) return reply_failure(out, cap);
            if (big) sha512(g_signed, sl, digest);
            else sha256(g_signed, sl, digest);
            if (!rsa_verify(rn, rn_len, re, re_len, big, digest,
                            big ? 64 : 32, sig, sign))
                return reply_failure(out, cap);
            return reply_success(out, cap);
        }

        /* blob = string(alg) + string(32-byte key) */
        if (!get_bytes(blob, blobn, &bp, &inner, &inner_len))
            return reply_failure(out, cap);
        if (inner_len != ALG_LEN || memcmp(inner, alg_ed25519, ALG_LEN) != 0)
            return reply_failure(out, cap);
        if (!get_bytes(blob, blobn, &bp, &key, &key_len) || key_len != 32)
            return reply_failure(out, cap);

        if (!has_sig) {             /* probe: is this key worth trying? */
            if (!key_authorised(a, key)) return reply_failure(out, cap);
            if (cap < 1 + 4 + algn + 4 + blobn) return 0;
            out[0] = SSH_MSG_USERAUTH_PK_OK;
            u32 q = 1;
            put_bytes(out, &q, alg, algn);
            put_bytes(out, &q, blob, blobn);
            return q;
        }

        /* signature blob = string(alg) + string(64-byte signature) */
        u32 sp = 0, san, sign;
        if (!get_bytes(req, len, &p, &sigb, &blobn))
            return reply_failure(out, cap);
        if (!get_bytes(sigb, blobn, &sp, &sa, &san))
            return reply_failure(out, cap);
        if (san != ALG_LEN || memcmp(sa, alg_ed25519, ALG_LEN) != 0)
            return reply_failure(out, cap);
        if (!get_bytes(sigb, blobn, &sp, &sig, &sign) || sign != 64)
            return reply_failure(out, cap);
        if (!key_authorised(a, key)) return reply_failure(out, cap);

        sl = ssh_auth_sig_input(a->session_id, a->sid_len, req, prefix_len,
                                g_signed, sizeof(g_signed));
        if (!sl || !ed25519_verify(key, g_signed, sl, sig))
            return reply_failure(out, cap);
        return reply_success(out, cap);
    }

    return reply_failure(out, cap);
}

u32 ssh_auth_build_service(u8 *out, u32 cap) {
    if (cap < 1 + 4 + SVC_LEN) return 0;
    out[0] = SSH_MSG_SERVICE_REQUEST;
    u32 p = 1;
    put_str(out, &p, svc_userauth);
    return p;
}

u32 ssh_auth_build_password(u8 *out, u32 cap, const char *user,
                            const char *service, const char *pass) {
    u32 need;

    if (!user || !service || !pass) return 0;
    need = 1 + 4 + (u32)strlen(user) + 4 + (u32)strlen(service) +
           4 + (u32)strlen(method_pass) + 1 + 4 + (u32)strlen(pass);
    if (cap < need) return 0;

    out[0] = SSH_MSG_USERAUTH_REQUEST;
    u32 p = 1;
    put_str(out, &p, user);
    put_str(out, &p, service);
    put_str(out, &p, method_pass);
    out[p++] = 0;                   /* FALSE: not a password change */
    put_str(out, &p, pass);
    return p;
}

u32 ssh_auth_pubkey_prefix(u8 *out, u32 cap, const char *user,
                           const char *service, const u8 pub[32], int with_sig) {
    u32 need;

    if (!user || !service || !pub) return 0;
    need = 1 + 4 + (u32)strlen(user) + 4 + (u32)strlen(service) +
           4 + (u32)strlen(method_key) + 1 + 4 + ALG_LEN + 4 + BLOB_LEN;
    if (cap < need) return 0;

    out[0] = SSH_MSG_USERAUTH_REQUEST;
    u32 p = 1;
    put_str(out, &p, user);
    put_str(out, &p, service);
    put_str(out, &p, method_key);
    out[p++] = with_sig ? 1 : 0;
    put_str(out, &p, alg_ed25519);
    put_u32(out, &p, BLOB_LEN);     /* public key blob ... */
    put_str(out, &p, alg_ed25519);  /* ... = string(alg) + string(key) */
    put_bytes(out, &p, pub, 32);
    return p;
}

u32 ssh_auth_build_publickey(u8 *out, u32 cap, const u8 *prefix, u32 plen,
                             const u8 sig[64]) {
    u32 inner = SIG_LEN;

    if (!prefix || !sig || cap < plen + 4 + inner) return 0;
    memcpy(out, prefix, plen);
    u32 p = plen;
    put_u32(out, &p, inner);        /* signature blob ... */
    put_str(out, &p, alg_ed25519);  /* ... = string(alg) + string(sig) */
    put_bytes(out, &p, sig, 64);
    return p;
}
