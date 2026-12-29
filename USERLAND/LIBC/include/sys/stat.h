#pragma once
#include "types.h"
typedef unsigned int mode_t;
typedef u64 ino_t;
typedef u64 dev_t;
typedef u64 nlink_t;
typedef s64 off_t;
typedef s64 blksize_t;
typedef s64 blkcnt_t;

struct stat {
    dev_t   st_dev;
    ino_t   st_ino;
    mode_t  st_mode;
    nlink_t st_nlink;
    u32     st_uid;
    u32     st_gid;
    dev_t   st_rdev;
    off_t   st_size;
    s64     st_atime;
    s64     st_mtime;
    s64     st_ctime;
    blksize_t st_blksize;
    blkcnt_t  st_blocks;
};

#define S_IFMT   0170000
#define S_IFREG  0100000
#define S_IFDIR  0040000
#define S_IFCHR  0020000
#define S_IFBLK  0060000
#define S_IFIFO  0010000
#define S_IFLNK  0120000
#define S_ISREG(m) (((m) & S_IFMT) == S_IFREG)
#define S_ISDIR(m) (((m) & S_IFMT) == S_IFDIR)

int stat(const char *path, struct stat *buf);
int fstat(int fd, struct stat *buf);
int lstat(const char *path, struct stat *buf);
