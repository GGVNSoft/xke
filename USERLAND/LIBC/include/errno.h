#pragma once
int *__errno_location(void);
#define errno (*__errno_location())
#define EPERM  1
#define ENOENT 2
#define EIO    5
#define EBADF  9
#define ENOMEM 12
#define EACCES 13
#define EEXIST 17
#define EINVAL 22
#define EMFILE 24
#define ENOSPC 28
#define ENOSYS 38
#define EINTR  4
#define ECHILD 10
#define ESRCH  3
#define ENOEXEC 8
#define ENOTTY 25
#define EPIPE  32

