#pragma once
#include "TYPES.H"

/* the fixed OS identity seed (RFC 8032 test vector 0): it signs the SSH
 * host key exchange hash and authorises logins in the sshd demo */
#define ED25519_SEED_HEX \
    "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60"

void ed25519_public_key(const u8 seed[32], u8 pub[32]);
void ed25519_sign(const u8 seed[32], const void *msg, u64 len, u8 sig[64]);
int  ed25519_verify(const u8 pub[32], const void *msg, u64 len, const u8 sig[64]);
