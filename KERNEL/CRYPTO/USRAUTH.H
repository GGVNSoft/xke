#pragma once
#include "TYPES.H"

/* SSH user authentication protocol, RFC 4252 */
#define SSH_MSG_SERVICE_REQUEST   5
#define SSH_MSG_SERVICE_ACCEPT    6
#define SSH_MSG_USERAUTH_REQUEST  50
#define SSH_MSG_USERAUTH_FAILURE  51
#define SSH_MSG_USERAUTH_SUCCESS  52
#define SSH_MSG_USERAUTH_BANNER   53
#define SSH_MSG_USERAUTH_PK_OK    60

#define SSH_AUTH_MAX 1280        /* largest payload handled: an RSA-4096
                                  * publickey request prefix is 607 bytes,
                                  * a PK_OK reply 567 */

typedef struct {
    const u8 *session_id;        /* H from kex: covered by the signature */
    u32 sid_len;
    const char *user;            /* required account, NULL accepts any name */
    /* password policy, returns 1 on match; NULL denies every password */
    int (*password_ok)(const char *user, const char *pass);
    const u8 *auth_keys;         /* 32*n authorised ed25519 public keys */
    u32 auth_keys_n;
    const u8 *auth_rsa;          /* authorised RSA public key blob
                                  * (string "ssh-rsa" || e || n) */
    u32 auth_rsa_n;
} ssh_auth_t;

/* server side: consume a request payload, write the reply payload (0 = bad) */
u32 ssh_auth_service(const u8 *req, u32 len, u8 *out, u32 cap);
u32 ssh_auth_request(const ssh_auth_t *a, const u8 *req, u32 len,
                     u8 *out, u32 cap);

/* RFC 4252 section 7: what a publickey signature covers -
 *   string session identifier || the request bytes up to the signature.
 * Writes at most cap bytes, returns the length (0 = no room / bad input).
 * Both the server verifying and the client signing go through here. */
u32 ssh_auth_sig_input(const u8 *sid, u32 sid_len, const u8 *prefix,
                       u32 prefix_len, u8 *out, u32 cap);

/* client side: build request payloads */
u32 ssh_auth_build_service(u8 *out, u32 cap);
u32 ssh_auth_build_password(u8 *out, u32 cap, const char *user,
                            const char *service, const char *pass);
/* unsigned part of a publickey request; the signature covers
 * ssh_auth_sig_input(sid, prefix), so with_sig=0 builds a key probe */
u32 ssh_auth_pubkey_prefix(u8 *out, u32 cap, const char *user,
                           const char *service, const u8 pub[32], int with_sig);
u32 ssh_auth_build_publickey(u8 *out, u32 cap, const u8 *prefix, u32 plen,
                             const u8 sig[64]);
