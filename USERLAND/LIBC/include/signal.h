#pragma once
typedef struct { unsigned long __mask; } sigset_t;
struct sigaction {
    void (*sa_handler)(int);
    sigset_t sa_mask;
    int sa_flags;
    void (*sa_restorer)(void);
};
int sigemptyset(sigset_t *s);
int sigaction(int sig, const struct sigaction *act, struct sigaction *old);
int sigfillset(sigset_t *s);
int sigaddset(sigset_t *s, int sig);
