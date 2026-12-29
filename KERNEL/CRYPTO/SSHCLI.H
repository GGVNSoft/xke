#pragma once
#include "TYPES.H"

/* SSHv2 client for Xeno: RFC 4253 transport (diffie-hellman-group14-sha256,
 * host key verification with trust-on-first-use, aes256-ctr + hmac-sha2-256),
 * RFC 4252 userauth (the machine's ed25519 identity, then a password) and an
 * RFC 4254 session channel with either an exec command or an interactive
 * shell.  Parses "-p port [user@]host [command]" like the real thing. */

int ssh_client_run(const char *args);   /* 0 = session finished cleanly */
