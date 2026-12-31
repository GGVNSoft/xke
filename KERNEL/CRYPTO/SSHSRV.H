#pragma once
#include "TYPES.H"

/* SSH server for Xeno: RFC 4253 transport (diffie-hellman-group14-sha256,
 * ssh-ed25519 host key, aes256-ctr + hmac-sha2-256), RFC 4252 userauth
 * against the OS account database, and a minimal RFC 4254 session channel
 * that executes a few built-in commands. One session per call. */

int ssh_server_run(u16 port);   /* 0 = session completed, <0 = never started */
int ssh_server_open(u16 port);  /* bind the listener once, at boot */
void ssh_server_poll(void);     /* shell idle loop: accept + serve, no wait */
