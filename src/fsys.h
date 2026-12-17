#pragma once
// File access for the library scan. PS4: fsys.c (sceKernel*). Host tests: tests/host/fsys_host.c (POSIX).

#include <stddef.h>

#include "sha1.h"

// Reads a whole file into a malloc'd, NUL-terminated buffer. Returns 0 on success.
int fs_read_file(const char *path, char **data, size_t *len);
// 1 if path is a regular file.
int fs_is_file(const char *path);
// Feeds the file's bytes to s. Returns 0 on success.
int fs_hash_file(const char *path, Sha1 *s);
// Reads up to n bytes from the start of a file. Returns the count read, or -1.
int fs_read_head(const char *path, void *buf, int n);
// Size of a regular file, or -1.
long fs_file_size(const char *path);
// Size and modification time (ns since the epoch) of a regular file. Returns 0 on success.
int fs_stat(const char *path, long *size, long long *mtime_ns);
// Deletes a file. Returns 0 on success.
int fs_remove(const char *path);
// Removes a folder and everything in it. Returns 0 if the folder is gone.
int fs_remove_tree(const char *path);
// Creates or replaces a file (and its parent directory, one level). Returns 0 on success.
int fs_write_file(const char *path, const void *data, size_t len);
// Calls fn for every subdirectory of dir (not . or ..). Returns the number found, or -1 if dir can't be opened.
typedef void (*fs_dir_fn)(const char *name, void *ctx);
int fs_list_dirs(const char *dir, fs_dir_fn fn, void *ctx);
// Calls fn for every entry of dir (files and folders, without . and ..). Returns the count, or -1.
typedef void (*fs_entry_fn)(const char *name, int is_dir, void *ctx);
int fs_list_entries(const char *dir, fs_entry_fn fn, void *ctx);
