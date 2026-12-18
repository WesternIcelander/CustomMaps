#pragma once

#include <stddef.h>

// Big map covers. Maps on PC often have covers of 1000-4096 px; decoded, the game keeps each at full size (a 4096x4096
// cover is 64 MB), and opening a list of such maps closes the game. So the game only gets covers of at most
// COVER_CACHE_MAX px: a bigger one is scaled down once, in the menu, into CM_COVER_CACHE_DIR, and used from there.
// The game's own song covers are 160x160 (BC7, in one atlas); 256 leaves room for the bigger detail view. The memory
// budget is ~5.5 GB on a PS4 Pro and ~5 GB on a base PS4 (Siggi, 2026-12-18): keep covers small.

#define CM_COVER_ROOT_DIR  "/data/beatsaber/custommaps/covers"
#define COVER_CACHE_MAX    256
#define CM_COVER_CACHE_DIR CM_COVER_ROOT_DIR "/256" // one folder per size: a new size doesn't reuse old copies

// Picks the cover file the game should load for a map's cover at path (hash: the map's hash, names the copy).
// Returns 0 with out = path (small enough) or its scaled copy; or 1 with out = the copy's path that is still to be
// made: the caller shows another cover for now and passes the level's preview data to covers_queue.
int covers_choose(const char *path, const char *hash, char *out, size_t cap);
// Queues making the scaled copy at copy from path; when it exists, preview_data (FileSystemPreviewMediaData) is
// pointed at it. Main thread.
void covers_queue(void *preview_data, const char *path, const char *copy);
// Makes queued copies, one at a time, while no level runs. Call every frame (main thread).
void covers_tick(void);
