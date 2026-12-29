#pragma once
#include "types.h"

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

ssize_t read(int fd, void *buf, size_t n);
ssize_t write(int fd, const void *buf, size_t n);
off_t lseek(int fd, off_t off, int whence);
int close(int fd);
int open(const char *path, int flags, ...);
void _exit(int code) __attribute__((noreturn));
unsigned int sleep(unsigned int sec);
int usleep(unsigned long usec);
char *getcwd(char *buf, size_t size);
int unlink(const char *path);
int rmdir(const char *path);
pid_t getpid(void);
pid_t fork(void);
int execvp(const char *file, char *const argv[]);
int execve(const char *file, char *const argv[], char *const envp[]);
long sysconf(int name);
int isatty(int fd);

