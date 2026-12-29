#pragma once
#include "TYPES.H"

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

long read(int fd, void *buf, unsigned long n);
long write(int fd, const void *buf, unsigned long n);
long lseek(int fd, long offset, int whence);
int  close(int fd);

int sleep(unsigned int sec);
int usleep(unsigned long usec);
