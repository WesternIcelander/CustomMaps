#include "fsys.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <orbis/libkernel.h>

#define O_RDONLY_    0x0000
#define O_WRONLY_    0x0001
#define O_CREAT_     0x0200
#define O_TRUNC_     0x0400
#define O_DIRECTORY_ 0x20000
#define DT_DIR_      4
#define S_IFMT_      0170000
#define S_IFREG_     0100000

// FreeBSD dirent, as sceKernelGetdents returns it.
typedef struct {
    uint32_t d_fileno;
    uint16_t d_reclen;
    uint8_t d_type;
    uint8_t d_namlen;
    char d_name[256];
} KDirent;

int fs_is_file(const char *path)
{
    OrbisKernelStat st;
    return sceKernelStat(path, &st) == 0 && (st.st_mode & S_IFMT_) == S_IFREG_;
}

int fs_remove(const char *path) { return sceKernelUnlink(path) == 0 ? 0 : -1; }

int fs_read_file(const char *path, char **data, size_t *len)
{
    OrbisKernelStat st;
    *data = NULL;
    *len = 0;
    int fd = sceKernelOpen(path, O_RDONLY_, 0);
    if (fd < 0)
        return -1;
    if (sceKernelFstat(fd, &st) != 0 || st.st_size < 0 || st.st_size > 64 * 1024 * 1024) {
        sceKernelClose(fd);
        return -1;
    }
    size_t size = (size_t)st.st_size, got = 0;
    char *buf = malloc(size + 1);
    if (!buf) {
        sceKernelClose(fd);
        return -1;
    }
    while (got < size) {
        int64_t n = sceKernelRead(fd, buf + got, size - got);
        if (n <= 0)
            break;
        got += (size_t)n;
    }
    sceKernelClose(fd);
    if (got != size) {
        free(buf);
        return -1;
    }
    buf[size] = 0;
    *data = buf;
    *len = size;
    return 0;
}

int fs_hash_file(const char *path, Sha1 *s)
{
    // A buffer per call: the library scan and custommaps_map_hash (another plugin's thread) can hash at once.
    enum { BUF_SIZE = 64 * 1024 };
    char *buf = malloc(BUF_SIZE);
    if (!buf)
        return -1;
    int fd = sceKernelOpen(path, O_RDONLY_, 0);
    if (fd < 0) {
        free(buf);
        return -1;
    }
    int64_t n;
    while ((n = sceKernelRead(fd, buf, BUF_SIZE)) > 0)
        sha1_update(s, buf, (size_t)n);
    sceKernelClose(fd);
    free(buf);
    return n < 0 ? -1 : 0;
}

int fs_read_head(const char *path, void *buf, int n)
{
    int fd = sceKernelOpen(path, O_RDONLY_, 0);
    if (fd < 0)
        return -1;
    int64_t got = sceKernelRead(fd, buf, (size_t)n);
    sceKernelClose(fd);
    return (int)got;
}

long fs_file_size(const char *path)
{
    OrbisKernelStat st;
    if (sceKernelStat(path, &st) != 0 || (st.st_mode & S_IFMT_) != S_IFREG_)
        return -1;
    return (long)st.st_size;
}

int fs_stat(const char *path, long *size, long long *mtime_ns)
{
    OrbisKernelStat st;
    if (sceKernelStat(path, &st) != 0 || (st.st_mode & S_IFMT_) != S_IFREG_)
        return -1;
    *size = (long)st.st_size;
    *mtime_ns = (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
    return 0;
}

int fs_write_file(const char *path, const void *data, size_t len)
{
    char dir[512];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash && slash != dir) {
        *slash = 0;
        sceKernelMkdir(dir, 0777); // fails harmlessly if it exists
    }
    int fd = sceKernelOpen(path, O_WRONLY_ | O_CREAT_ | O_TRUNC_, 0666);
    if (fd < 0)
        return -1;
    int64_t n = sceKernelWrite(fd, data, len);
    sceKernelClose(fd);
    return n == (int64_t)len ? 0 : -1;
}

int fs_list_dirs(const char *dir, fs_dir_fn fn, void *ctx)
{
    int fd = sceKernelOpen(dir, O_RDONLY_ | O_DIRECTORY_, 0);
    if (fd < 0)
        return -1;
    char buf[4096];
    int found = 0, n;
    while ((n = sceKernelGetdents(fd, buf, sizeof(buf))) > 0) {
        for (int off = 0; off < n;) {
            KDirent *d = (KDirent *)(buf + off);
            if (d->d_reclen == 0)
                break;
            off += d->d_reclen;
            if (d->d_fileno == 0 || d->d_type != DT_DIR_ || strcmp(d->d_name, ".") == 0 || strcmp(d->d_name, "..") == 0)
                continue;
            found++;
            fn(d->d_name, ctx);
        }
    }
    sceKernelClose(fd);
    return found;
}

int fs_remove_tree(const char *path)
{
    int fd = sceKernelOpen(path, O_RDONLY_ | O_DIRECTORY_, 0);
    if (fd < 0)
        return fs_is_file(path) ? fs_remove(path) : -1;
    char buf[4096];
    int n;
    while ((n = sceKernelGetdents(fd, buf, sizeof(buf))) > 0) {
        for (int off = 0; off < n;) {
            KDirent *d = (KDirent *)(buf + off);
            if (d->d_reclen == 0)
                break;
            off += d->d_reclen;
            if (d->d_fileno == 0 || strcmp(d->d_name, ".") == 0 || strcmp(d->d_name, "..") == 0)
                continue;
            char child[1024];
            snprintf(child, sizeof(child), "%s/%s", path, d->d_name);
            if (d->d_type == DT_DIR_)
                fs_remove_tree(child);
            else
                sceKernelUnlink(child);
        }
    }
    sceKernelClose(fd);
    return sceKernelRmdir(path) == 0 ? 0 : -1;
}

int fs_list_entries(const char *dir, fs_entry_fn fn, void *ctx)
{
    int fd = sceKernelOpen(dir, O_RDONLY_ | O_DIRECTORY_, 0);
    if (fd < 0)
        return -1;
    char buf[4096];
    int found = 0, n;
    while ((n = sceKernelGetdents(fd, buf, sizeof(buf))) > 0) {
        for (int off = 0; off < n;) {
            KDirent *d = (KDirent *)(buf + off);
            if (d->d_reclen == 0)
                break;
            off += d->d_reclen;
            if (d->d_fileno == 0 || strcmp(d->d_name, ".") == 0 || strcmp(d->d_name, "..") == 0)
                continue;
            found++;
            fn(d->d_name, d->d_type == DT_DIR_, ctx);
        }
    }
    sceKernelClose(fd);
    return found;
}
