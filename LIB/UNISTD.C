#include "UNISTD.H"
#include "FCNTL.H"
#include "VFS.H"
#include "ERRNO.H"
#include "STDLIB.H"
#include "STRING.H"
#include "PIT.H"
#include "PRINTF.H"

#define FD_MAX 16

typedef struct {
    int used;
    int flags;
    u32 off;
    char path[VFS_MAX_PATH];
} fd_ent_t;

static fd_ent_t *fd_table = 0;

static int fd_table_ensure(void) {
    if (!fd_table) {
        fd_table = (fd_ent_t *)malloc(FD_MAX * sizeof(fd_ent_t));
        if (!fd_table) return -1;
        for (int i = 0; i < FD_MAX; i++) fd_table[i].used = 0;
    }
    return 0;
}
static int open_count = 0;
static int close_count = 0;

void reset_fd_table(void) {
    if (fd_table_ensure() != 0) return;
    int cleared = 0;
    for (int i = 0; i < FD_MAX; i++) {
        if (fd_table[i].used) cleared++;
        fd_table[i].used = 0;
    }
    kprintf("[FD] reset: cleared=%d (prev opens=%d closes=%d)\n",
            cleared, open_count, close_count);
    open_count = 0;
    close_count = 0;
}

static fd_ent_t *fd_get(int fd) {
    if (fd_table_ensure() != 0) { errno = ENOMEM; return 0; }
    if (fd < 0 || fd >= FD_MAX || !fd_table[fd].used) {
        errno = EBADF;
        return 0;
    }
    return &fd_table[fd];
}

static void path_copy(char *dst, const char *src, int cap) {
    int i = 0;
    while (src[i] && i < cap - 1) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}

int open(const char *path, int flags, ...) {
    if (!path || path[0] != '/') { errno = ENOENT; return -1; }
    if (strlen(path) >= VFS_MAX_PATH) { errno = ENAMETOOLONG; return -1; }

    VFS_DIRENT d;
    int exists = (vfs_stat(path, &d) == 0);

    if (exists && d.is_dir) { errno = EISDIR; return -1; }
    if (exists && (flags & O_CREAT) && (flags & O_EXCL)) { errno = EEXIST; return -1; }

    if (!exists) {
        if (!(flags & O_CREAT)) { errno = ENOENT; return -1; }
        if (vfs_touch(path) != 0) { errno = EIO; return -1; }
    } else if ((flags & O_TRUNC) && (flags & O_ACCMODE) != O_RDONLY) {
        if (vfs_truncate(path, 0) != 0) { errno = EIO; return -1; }
    }

    open_count++;
    if (fd_table_ensure() != 0) { errno = ENOMEM; return -1; }
    int fd = -1;
    for (int i = 3; i < FD_MAX; i++) {
        if (!fd_table[i].used) { fd = i; break; }
    }
    if (fd < 0) {
        int used = 0;
        for (int i = 0; i < FD_MAX; i++) if (fd_table[i].used) used++;
        kprintf("[open] EMFILE! opens=%d closes=%d used=%d/%d path='%s'\n",
                open_count, close_count, used, FD_MAX, path ? path : "?");
        for (int i = 3; i < FD_MAX; i++) {
            if (fd_table[i].used) {
                kprintf("  [fd %2d] '%s'\n", i, fd_table[i].path);
            }
        }
        errno = EMFILE; return -1;
    }

    fd_ent_t *e = &fd_table[fd];
    e->used = 1;
    e->flags = flags;
    e->off = 0;
    path_copy(e->path, path, VFS_MAX_PATH);
    return fd;
}

long read(int fd, void *buf, unsigned long n) {
    fd_ent_t *e = fd_get(fd);
    if (!e) return -1;
    if ((e->flags & O_ACCMODE) == O_WRONLY) { errno = EBADF; return -1; }
    if (n == 0) return 0;
    if (n > 0x7FFFFFFFul) n = 0x7FFFFFFFul;

    u32 got = 0;
    if (vfs_read_file_at(e->path, e->off, (u8 *)buf, (u32)n, &got) != 0) {
        errno = EIO;
        return -1;
    }
    e->off += got;
    return (long)got;
}

long write(int fd, const void *buf, unsigned long n) {
    fd_ent_t *e = fd_get(fd);
    if (!e) return -1;
    if ((e->flags & O_ACCMODE) == O_RDONLY) { errno = EBADF; return -1; }
    if (n == 0) return 0;
    if (n > 0x7FFFFFFFul) { errno = EINVAL; return -1; }

    if (e->flags & O_APPEND) {
        if (vfs_append_file(e->path, (const u8 *)buf, (u32)n) != 0) {
            errno = EIO;
            return -1;
        }
        e->off += (u32)n;
        return (long)n;
    }

    VFS_DIRENT d;
    if (vfs_stat(e->path, &d) != 0) { errno = ENOENT; return -1; }

    u32 end = e->off + (u32)n;
    u32 new_size = d.size > end ? d.size : end;

    u8 *tmp = malloc(new_size);
    if (!tmp) { errno = ENOMEM; return -1; }

    u32 got = 0;
    if (d.size > 0 && vfs_read_file_at(e->path, 0, tmp, d.size, &got) != 0) {
        free(tmp);
        errno = EIO;
        return -1;
    }
    memcpy(tmp + e->off, buf, n);
    int rc = vfs_write_file(e->path, tmp, new_size);
    free(tmp);
    if (rc != 0) { errno = EIO; return -1; }

    e->off = end;
    return (long)n;
}

long lseek(int fd, long offset, int whence) {
    fd_ent_t *e = fd_get(fd);
    if (!e) return -1;

    long base;
    if (whence == SEEK_SET) {
        base = 0;
    } else if (whence == SEEK_CUR) {
        base = (long)e->off;
    } else if (whence == SEEK_END) {
        VFS_DIRENT d;
        if (vfs_stat(e->path, &d) != 0) { errno = EIO; return -1; }
        base = (long)d.size;
    } else {
        errno = EINVAL;
        return -1;
    }

    long pos = base + offset;
    if (pos < 0) { errno = EINVAL; return -1; }
    e->off = (u32)pos;
    return pos;
}

int close(int fd) {
    fd_ent_t *e = fd_get(fd);
    if (!e) return -1;
    e->used = 0;
    close_count++;
    return 0;
}

int sleep(unsigned int sec) {
    pit_msleep((u32)sec * 1000u);
    return 0;
}

int usleep(unsigned long usec) {
    if (usec >= 1000) pit_msleep((u32)(usec / 1000));
    else if (usec > 0) pit_delay_us((u32)usec);
    return 0;
}
