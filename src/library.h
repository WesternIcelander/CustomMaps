#pragma once
// The map library: every folder under CM_LEVELS_DIR with an Info.dat, read and hashed on a plugin thread at load
// time (native code only, no IL2CPP), so the game's main thread only builds levels from it.

#include <stddef.h>
#include <stdint.h>

#define CM_LEVELS_DIR "/data/beatsaber/CustomLevels"
#define CM_DATA_DIR   "/data/beatsaber/custommaps" // the plugin's own files
#define CM_DEFAULT_COVER CM_DATA_DIR "/default-cover.png" // for maps whose cover is missing or not an image
#define CM_HASH_CACHE    CM_DATA_DIR "/hash-cache.tsv"    // folder hashes, so unchanged maps aren't read again

typedef struct LibraryMap {
    char folder[256];    // folder name (UTF-8)
    char *info;          // Info.dat text, UTF-8 without a BOM; NULL in a rescan while borrowed (below)
    int info_borrowed;   // rescan: the files are unchanged, so the main thread moves the text over from the current
                         // library (library_borrow_info) instead of the rescan keeping a second copy
    int version_major;   // Info.dat version major, -1 if none
    char level_id[320];  // custom_level_<SHA1>, plus _<folder> for a duplicate (as SongCore does)
    char hash[41];       // the SHA1 alone
    unsigned long long stamp; // fingerprint of the hashed files (maphash.h)
} LibraryMap;

#ifndef CM_PLAYLISTS_DIR
#define CM_PLAYLISTS_DIR "/data/beatsaber/Playlists" // .bplist/.json playlists, and one level of subfolders
#endif

// A playlist (PlaylistManager / BeatSaberPlaylistsLib .bplist on PC), read on the scan thread.
typedef struct Playlist {
    char path[256];      // relative to CM_PLAYLISTS_DIR, e.g. "BeatSaver/BeatSaver - Title.bplist"
    char title[128];
    unsigned long long stamp; // file size and mtime: an unchanged file keeps its cover
    unsigned char *image; // decoded cover (PNG/JPEG bytes), or NULL
    size_t image_len;
    char **songs;        // per song: "custom_level_<HASH>" (from hash, upper case) or the levelid as given
    int song_count;
} Playlist;

typedef struct Library {
    LibraryMap *maps;    // sorted by folder name
    int count;
    int folders;         // folders seen, incl. ones without a usable Info.dat
    int hashed;          // maps whose files were read and hashed (the rest came from the cache)
    uint32_t scan_ms;
    Playlist *playlists; // sorted by path
    int playlist_count;
    int borrowed;        // maps with info_borrowed
    int out_of_memory;   // maps or playlists that failed for lack of memory: a rescan with any is discarded
} Library;

// Starts the scan thread. Call once, early.
void library_scan_start(void);
// Waits for the scan. Returns NULL if it isn't done within timeout_ms.
const Library *library_wait(uint32_t timeout_ms);

// Rescans in the background (after the startup scan; one scan at a time). Returns 1 if a rescan started.
// current: the library in use (or NULL), which must stay unchanged until the rescan is taken: the rescan borrows its
// Info.dat texts for unchanged maps and skips the images of unchanged playlists (their covers exist already).
int library_rescan_start(const Library *current);
// Moves the borrowed Info.dat texts from current into lib. Returns 0, or -1 if one is missing (nothing moved then).
int library_borrow_info(Library *lib, Library *current);
// Gives borrowed texts back to current (before freeing a rescan that won't be used).
void library_return_info(Library *lib, Library *current);
// 1 while a rescan runs.
int library_rescan_running(void);
// The finished rescan's library (the caller owns it: library_free), or NULL if none is ready.
Library *library_rescan_take(void);
// Frees a library and its maps' Info.dat texts.
void library_free(Library *lib);
