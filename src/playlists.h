#pragma once
// Playlists (.bplist / .json, as PlaylistManager on PC) in CM_PLAYLISTS_DIR and its subfolders (one level), read on
// the scan thread. Native code only.

#include "library.h"

// Reads every playlist into lib->playlists.
// current: the library in use, or NULL: a playlist unchanged since then (same path and stamp) isn't given its image
// again, as its cover exists already.
void playlists_scan(Library *lib, const Library *current, const char *what);
// Frees lib's playlists.
void playlists_free(Library *lib);
