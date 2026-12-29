#pragma once
#include "TYPES.H"

int dns_resolve(const char *hostname, u32 *out_ip, u32 timeout_ticks);
void dns_set_server(u32 ip);
u32 dns_get_server(void);
void dns_init(void);
