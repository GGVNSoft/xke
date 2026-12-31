#pragma once
#include "TYPES.H"

void hmac_sha256(const void *key, u64 key_len,
                 const void *data, u64 data_len,
                 u8 out[32]);
