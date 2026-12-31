#include "unistd.h"
#include "fcntl.h"
#include "syscall.h"
#include "errno.h"

static int _errno_storage;
int *__errno_location(void) { return &_errno_storage; }

int open(const char *path, int flags, ...) {
    long r = _syscall3(2, (long)path, flags, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}
ssize_t read(int fd, void *buf, size_t n) {
    long r = _syscall3(0, fd, (long)buf, (long)n);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (ssize_t)r;
}
ssize_t write(int fd, const void *buf, size_t n) {
    long r = _syscall3(1, fd, (long)buf, (long)n);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (ssize_t)r;
}
off_t lseek(int fd, off_t off, int whence) {
    long r = _syscall3(8, fd, (long)off, whence);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (off_t)r;
}
int close(int fd) {
    long r = _syscall1(3, fd);
    if (r < 0) { errno = (int)(-r); return -1; }
    return 0;
}
void _exit(int code) {
    _syscall1(60, code);
    for (;;) {}
}
void exit(int code) { _exit(code); }
void abort(void)  { _exit(134); }
unsigned int sleep(unsigned int sec) { _syscall1(35, sec * 1000); return 0; }
int usleep(unsigned long usec) { _syscall1(35, usec / 1000); return 0; }
