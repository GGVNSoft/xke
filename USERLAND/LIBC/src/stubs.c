#include "types.h"
#include "unistd.h"
#include "stdlib.h"
#include "stdio.h"
#include "string.h"
#include "errno.h"
#include "sys/stat.h"
#include "sys/time.h"
#include "dlfcn.h"
#include "semaphore.h"
#include "signal.h"
#include "sys/mman.h"
#include "math.h"
#include "fcntl.h"
#include "syscall.h"

/* --- syscalls stubs --- */
long sysconf(int name) { (void)name; return 4096; }
pid_t getpid(void)     { return 1; }
int  isatty(int fd)    { return fd == 0 || fd == 1 || fd == 2; }
int  fork(void)        { errno = ENOSYS; return -1; }
int  execvp(const char *f, char *const a[]) { (void)f; (void)a; errno = ENOSYS; return -1; }
int  execve(const char *f, char *const a[], char *const e[]) { (void)f; (void)a; (void)e; errno = ENOSYS; return -1; }
int  unlink(const char *p) { (void)p; errno = ENOSYS; return -1; }
int  rmdir(const char *p)  { (void)p; errno = ENOSYS; return -1; }
int  remove(const char *p) { (void)p; errno = ENOSYS; return -1; }

char *getcwd(char *b, size_t n) {
    if (b && n) { b[0] = '/'; if (n > 1) b[1] = 0; }
    return b;
}

char *realpath(const char *path, char *resolved) {
    if (!path) { errno = EINVAL; return NULL; }
    if (!resolved) {
        resolved = malloc(strlen(path) + 1);
        if (!resolved) return NULL;
    }
    strcpy(resolved, path);
    return resolved;
}

int gettimeofday(struct timeval *tv, struct timezone *tz) {
    if (tv) { tv->tv_sec = 0; tv->tv_usec = 0; }
    if (tz) { tz->tz_minuteswest = 0; tz->tz_dsttime = 0; }
    return 0;
}

/* --- mmap: через syscall 9 --- */
void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off) {
    (void)addr; (void)prot; (void)flags; (void)fd; (void)off;
    long r = _syscall2(9, 0, (long)len);
    return (void *)r;
}
int munmap(void *a, size_t l) { (void)a; (void)l; return 0; }
int mprotect(void *a, size_t l, int p) { (void)a; (void)l; (void)p; return 0; }

/* --- dlfcn — no-op --- */
void *dlopen(const char *f, int flag) { (void)f; (void)flag; return NULL; }
int   dlclose(void *h) { (void)h; return 0; }
void *dlsym(void *h, const char *s) { (void)h; (void)s; return NULL; }
char *dlerror(void) { return NULL; }

/* --- semaphore — no-op --- */
int sem_init(sem_t *s, int p, unsigned v) { (void)p; if (s) s->v = (int)v; return 0; }
int sem_wait(sem_t *s) { (void)s; return 0; }
int sem_post(sem_t *s) { (void)s; return 0; }
int sem_destroy(sem_t *s) { (void)s; return 0; }

/* --- signal — no-op --- */
int sigemptyset(sigset_t *s) { if (s) s->__mask = 0; return 0; }
int sigfillset(sigset_t *s)  { if (s) s->__mask = ~0UL; return 0; }
int sigaddset(sigset_t *s, int sig) { (void)s; (void)sig; return 0; }
int sigaction(int sig, const struct sigaction *act, struct sigaction *old) {
    (void)sig; (void)act; if (old) { old->sa_handler = NULL; } return 0;
}

/* --- stdio: fdopen / getc / ungetc / vfprintf / perror --- */
/* fdopen moved to stdio.c */

/* getc/ungetc moved to stdio.c */

/* vfprintf moved to stdio.c */

/* perror moved to stdio.c */

/* --- stdlib: strtod, strtold, strtoull --- */
double strtod(const char *s, char **end) {
    while (*s == ' ' || *s == '\t') s++;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; } else if (*s == '+') s++;
    double v = 0;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; }
    if (*s == '.') { s++; double frac = 0.1; while (*s >= '0' && *s <= '9') { v += (*s - '0') * frac; frac *= 0.1; s++; } }
    if (*s == 'e' || *s == 'E') {
        s++; int exp_neg = 0; if (*s == '-') { exp_neg = 1; s++; } else if (*s == '+') s++;
        int exp_v = 0; while (*s >= '0' && *s <= '9') { exp_v = exp_v * 10 + (*s - '0'); s++; }
        while (exp_v--) v = exp_neg ? v / 10.0 : v * 10.0;
    }
    if (end) *end = (char *)s;
    return neg ? -v : v;
}

long double strtold(const char *s, char **end) {
    return (long double)strtod(s, end);
}

unsigned long long strtoull(const char *s, char **end, int base) {
    return (unsigned long long)strtoul(s, end, base);
}

long double ldexpl(long double x, int exp) {
    while (exp > 0) { x *= 2.0L; exp--; }
    while (exp < 0) { x /= 2.0L; exp++; }
    return x;
}
double ldexp(double x, int exp) { return (double)ldexpl(x, exp); }

/* --- string: strpbrk --- */
char *strpbrk(const char *s, const char *accept) {
    while (*s) {
        for (const char *a = accept; *a; a++)
            if (*s == *a) return (char *)s;
        s++;
    }
    return NULL;
}

float strtof(const char *s, char **end) {
    return (float)strtod(s, end);
}
