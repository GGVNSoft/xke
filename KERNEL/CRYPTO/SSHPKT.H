#pragma once
#include "TYPES.H"

#define SSH_PACKET_MAX 1408        /* largest sealed payload: the RSA-4096
                                    * KEXDH_REPLY is 1336 bytes, the client's
                                    * rsa-sha2 publickey request 1143 */
#define SSH_MAC_LEN    32

typedef struct {
    u8 ctr_c2s[16];
    u8 ctr_s2c[16];
    u8 key_c2s[32];
    u8 key_s2c[32];
    u8 mac_c2s[32];
    u8 mac_s2c[32];
} ssh_keys_t;

void ssh_derive(const u8 *k, u64 klen, const u8 *h, u64 hlen,
                const u8 *sid, u64 sidlen, ssh_keys_t *out);

u32 ssh_packet_seal(ssh_keys_t *keys, int c2s, u32 seq,
                    const u8 *payload, u32 plen, u8 *out, u32 cap);

int ssh_packet_open(ssh_keys_t *keys, int c2s, u32 seq,
                    const u8 *pkt, u32 len, u8 *payload, u32 cap,
                    u32 *out_plen);

/* unencrypted packets of the pre-NEWKEYS phase (RFC 4253 section 6):
 * same length/padding layout, block size 8, no MAC */
u32 ssh_packet_seal_plain(u32 seq, const u8 *payload, u32 plen,
                          u8 *out, u32 cap);
int ssh_packet_open_plain(const u8 *pkt, u32 len, u8 *payload, u32 cap,
                          u32 *out_plen);

/* total wire length of a sealed packet from its first four encrypted bytes;
 * call it before ssh_packet_open with the same keys and sequence number */
u32 ssh_packet_wire_len(const ssh_keys_t *keys, int c2s, const u8 *enc4);
