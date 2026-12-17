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
// Calls fn for every subdirectory of dir (not . or ..). Returns the number found, or -1 if dir can't be opened.
typedef void (*fs_dir_fn)(const char *name, void *ctx);
int fs_list_dirs(const char *dir, fs_dir_fn fn, void *ctx);
