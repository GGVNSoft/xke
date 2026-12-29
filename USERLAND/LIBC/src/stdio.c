#include "stdio.h"
#include "stdlib.h"
#include "string.h"
#include "unistd.h"
#include "fcntl.h"
#include "errno.h"
#include "syscall.h"

struct _FILE { int fd; int eof; };

static FILE _stdin_f  = { 0, 0 };
static FILE _stdout_f = { 1, 0 };
static FILE _stderr_f = { 2, 0 };
FILE *stdin  = &_stdin_f;
FILE *stdout = &_stdout_f;
FILE *stderr = &_stderr_f;

FILE *fopen(const char *path, const char *mode) {
    int flags = 0;
    if (mode[0] == 'r') flags = O_RDONLY;
    else if (mode[0] == 'w') flags = O_WRONLY | O_CREAT | O_TRUNC;
    else if (mode[0] == 'a') flags = O_WRONLY | O_CREAT | O_APPEND;
    if (mode[0] == 'r' && mode[1] == '+') flags = O_RDWR;
    else if (mode[0] == 'w' && mode[1] == '+') flags = O_RDWR | O_CREAT | O_TRUNC;

    int fd = open(path, flags, 0644);
    if (fd < 0) return NULL;
    FILE *f = malloc(sizeof(FILE));
    if (!f) { close(fd); return NULL; }
    f->fd = fd; f->eof = 0;
    return f;
}
int fclose(FILE *f) {
    if (!f) return -1;
    int r = close(f->fd);
    if (f != stdin && f != stdout && f != stderr) free(f);
    return r;
}
size_t fread(void *buf, size_t size, size_t n, FILE *f) {
    if (!f || !size) return 0;
    ssize_t r = read(f->fd, buf, size * n);
    if (r <= 0) { f->eof = 1; return 0; }
    return (size_t)r / size;
}
size_t fwrite(const void *buf, size_t size, size_t n, FILE *f) {
    if (!f || !size) return 0;
    ssize_t r = write(f->fd, buf, size * n);
    if (r < 0) return 0;
    return (size_t)r / size;
}
int fseek(FILE *f, long off, int whence) {
    return lseek(f->fd, off, whence) < 0 ? -1 : 0;
}
long ftell(FILE *f) {
    return (long)lseek(f->fd, 0, SEEK_CUR);
}
int fflush(FILE *f) { (void)f; return 0; }
int feof(FILE *f) { return f->eof; }
int fgetc(FILE *f) {
    unsigned char c;
    if (read(f->fd, &c, 1) != 1) return -1;
    return c;
}

/* mini-vfprintf — использует vsnprintf во внутренний буфер */
int vsnprintf(char *buf, size_t n, const char *fmt, va_list ap);
int snprintf(char *buf, size_t n, const char *fmt, ...);

int fprintf(FILE *f, const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (r < 0) return r;
    /* r — сколько символов было бы записано; в буфер 1024 могло
       не влезть, пишем только то, что реально в нём лежит */
    size_t n = (size_t)r;
    if (n >= sizeof(buf)) n = sizeof(buf) - 1;
    return (int)write(f->fd, buf, n);
}
int printf(const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (r < 0) return r;
    /* r — сколько символов было бы записано; в буфер 1024 могло
       не влезть, пишем только то, что реально в нём лежит */
    size_t n = (size_t)r;
    if (n >= sizeof(buf)) n = sizeof(buf) - 1;
    return (int)write(1, buf, n);
}
int puts(const char *s) {
    size_t n = strlen(s);
    write(1, s, n);
    write(1, "\n", 1);
    return (int)n + 1;
}
int putchar(int c) { char ch = (char)c; return write(1, &ch, 1) == 1 ? c : -1; }
int fputs(const char *s, FILE *f) { size_t n = strlen(s); return (int)write(f->fd, s, n); }
int fputc(int c, FILE *f) { char ch = (char)c; return write(f->fd, &ch, 1) == 1 ? c : -1; }

/* --- extras that need full FILE definition --- */

FILE *fdopen(int fd, const char *mode) {
    FILE *f = malloc(sizeof(FILE));
    if (!f) return NULL;
    f->fd = fd; f->eof = 0;
    (void)mode;
    return f;
}

static int _ungetc_buf = -1;
int getc(FILE *f) {
    if (_ungetc_buf >= 0) { int c = _ungetc_buf; _ungetc_buf = -1; return c; }
    return fgetc(f);
}
int ungetc(int c, FILE *f) { (void)f; _ungetc_buf = c; return c; }

int vfprintf(FILE *f, const char *fmt, va_list ap) {
    char buf[1024];
    int r = vsnprintf(buf, sizeof(buf), fmt, ap);
    if (r < 0) return r;
    /* r — сколько символов было бы записано; в буфер 1024 могло
       не влезть, пишем только то, что реально в нём лежит */
    size_t n = (size_t)r;
    if (n >= sizeof(buf)) n = sizeof(buf) - 1;
    return (int)write(f->fd, buf, n);
}

void perror(const char *s) {
    if (s) fprintf(stderr, "%s: ", s);
    fprintf(stderr, "%s\n", strerror(errno));
}
