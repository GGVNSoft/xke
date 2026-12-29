#pragma once
#include "TYPES.H"
#include "BIGNUM.H"

/* RSA with RSASSA-PKCS1-v1_5 signatures (RFC 8017), the mathematics behind
 * the ssh-rsa, rsa-sha2-256 and rsa-sha2-512 public key algorithms of
 * RFC 4253 and RFC 8332. The machine ships one frozen RSA-4096 key -
 * generated once and recorded here the way the ed25519 seed is - which
 * serves both as the sshd host key and as root's authorised user key. */

#define RSA_KEY_BYTES  512           /* RSA-4096 modulus */
#define RSA_BLOB_MAX   544           /* string "ssh-rsa" || mpint e || mpint n */

typedef struct {
    bn_t n, e;                       /* public part */
    bn_t p, q, dP, dQ, qInv;         /* private part in CRT form */
    u32  n_bytes;                    /* modulus length in bytes (512) */
} rsa_key_t;

/* the machine identity, decoded from the embedded key on first use */
const rsa_key_t *rsa_os_key(void);

/* the public key in wire format: string "ssh-rsa" || mpint e || mpint n.
 * The same blob is the KEX host key and the userauth public key (RFC 8332
 * section 3 keeps the ssh-rsa format for both rsa-sha2-* algorithms). */
u32 rsa_key_blob(const rsa_key_t *k, u8 *out, u32 cap);

/* modulus / exponent as raw big-endian bytes */
u32 rsa_key_n(const rsa_key_t *k, u8 *out, u32 cap);
u32 rsa_key_e(const rsa_key_t *k, u8 *out, u32 cap);

/* sign a 32 or 64 byte digest (SHA-256 / SHA-512): returns the signature
 * length in bytes, 0 on failure. The result is re-encrypted with the
 * public key and compared before it is handed out, so a faulted CRT
 * result never leaves the kernel. */
u32 rsa_sign(const rsa_key_t *k, int sha512, const u8 *digest, u32 dlen,
             u8 *out, u32 cap);

/* verify a signature over digest against a public key taken from the wire;
 * the expected digest is PKCS#1 encoded first and the encoded bytes are
 * compared with the RSA operation output (RFC 8332 section 5.3 forbids
 * parsing the padding out of the raw operation result). Leading zero bytes
 * of n, e and the signature are tolerated. */
int rsa_verify(const u8 *n, u32 n_len, const u8 *e, u32 e_len,
               int sha512, const u8 *digest, u32 dlen,
               const u8 *sig, u32 sig_len);
