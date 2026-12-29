#include "types.h"
#include "time.h"
#include "sys/stat.h"
#include "string.h"
#include "math.h"
#include "fcntl.h"
#include "unistd.h"

/* --- time: заглушки (TCC использует для --benchmark) --- */
time_t time(time_t *t) { if (t) *t = 0; return 0; }
clock_t clock(void) { return 0; }
struct tm *localtime(const time_t *t) {
    static struct tm z;
    memset(&z, 0, sizeof(z));
    (void)t;
    return &z;
}
size_t strftime(char *s, size_t n, const char *fmt, const struct tm *tm) {
    (void)tm;
    if (s && n) s[0] = 0;
    (void)fmt;
    return 0;
}

/* --- stat: заглушка через open/close (проверяем существование) --- */
int stat(const char *path, struct stat *buf) {
    int fd = open(path, 0);
    if (fd < 0) return -1;
    close(fd);
    memset(buf, 0, sizeof(*buf));
    buf->st_mode = S_IFREG | 0644;
    buf->st_size = 0;   /* реальный размер не знаем, но TCC не критично */
    return 0;
}
int fstat(int fd, struct stat *buf) {
    memset(buf, 0, sizeof(*buf));
    buf->st_mode = S_IFREG | 0644;
    (void)fd;
    return 0;
}
int lstat(const char *path, struct stat *buf) { return stat(path, buf); }

/* --- math: заглушки (TCC почти не использует) --- */
double fabs(double x) { return x < 0 ? -x : x; }
float fabsf(float x) { return x < 0 ? -x : x; }
double ceil(double x) { s64 i = (s64)x; return (i < x) ? (double)(i + 1) : (double)i; }
double floor(double x) { s64 i = (s64)x; return (i > x) ? (double)(i - 1) : (double)i; }
