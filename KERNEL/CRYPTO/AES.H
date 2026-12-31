#pragma once
#include "TYPES.H"

#define AES_BLOCK 16

typedef struct {
    u32 rk[60];
    int rounds;
} aes_ctx_t;

void aes_setkey(aes_ctx_t *c, const u8 *key, u32 key_bits);
void aes_encrypt_block(const aes_ctx_t *c, const u8 in[16], u8 out[16]);
void aes_decrypt_block(const aes_ctx_t *c, const u8 in[16], u8 out[16]);

void aes_cbc_encrypt(const aes_ctx_t *c, const u8 iv[16],
                     const u8 *in, u8 *out, u64 len);
void aes_cbc_decrypt(const aes_ctx_t *c, const u8 iv[16],
                     const u8 *in, u8 *out, u64 len);

void aes_ctr(const aes_ctx_t *c, const u8 iv[16],
             const u8 *in, u8 *out, u64 len);
