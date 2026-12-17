// POSIX version of src/fsys.h for host tests.
#include "fsys.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

int fs_is_file(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

int fs_remove(const char *path) { return remove(path) == 0 ? 0 : -1; }

int fs_read_file(const char *path, char **data, size_t *len)
{
    FILE *f = fopen(path, "rb");
    *data = NULL;
    *len = 0;
    if (!f)
        return -1;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)size + 1);
    if (!buf || fread(buf, 1, (size_t)size, f) != (size_t)size) {
        free(buf);
        fclose(f);
        return -1;
    }
    fclose(f);
    buf[size] = 0;
    *data = buf;
    *len = (size_t)size;
    return 0;
}

int fs_hash_file(const char *path, Sha1 *s)
{
    char buf[65536];
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
        sha1_update(s, buf, n);
    fclose(f);
    return 0;
}

int fs_read_head(const char *path, void *buf, int n)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    int got = (int)fread(buf, 1, (size_t)n, f);
    fclose(f);
    return got;
}

long fs_file_size(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode) ? (long)st.st_size : -1;
}

int fs_stat(const char *path, long *size, long long *mtime_ns)
{
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))
        return -1;
    *size = (long)st.st_size;
    *mtime_ns = (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
    return 0;
}

int fs_write_file(const char *path, const void *data, size_t len)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return -1;
    size_t n = fwrite(data, 1, len, f);
    fclose(f);
    return n == len ? 0 : -1;
}

int fs_list_dirs(const char *dir, fs_dir_fn fn, void *ctx)
{
    DIR *d = opendir(dir);
    if (!d)
        return -1;
    int found = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        char p[1024];
        struct stat st;
        snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
        if (stat(p, &st) != 0 || !S_ISDIR(st.st_mode))
            continue;
        found++;
        fn(e->d_name, ctx);
    }
    closedir(d);
    return found;
}

int fs_list_entries(const char *dir, fs_entry_fn fn, void *ctx)
{
    DIR *d = opendir(dir);
    if (!d)
        return -1;
    int found = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        char p[1024];
        struct stat st;
        snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
        if (stat(p, &st) != 0)
            continue;
        found++;
        fn(e->d_name, S_ISDIR(st.st_mode), ctx);
    }
    closedir(d);
    return found;
}
