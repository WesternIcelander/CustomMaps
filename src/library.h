#pragma once
// The map library: every folder under CM_LEVELS_DIR with an Info.dat, read and hashed on a plugin thread at load
// time (native code only, no IL2CPP), so the game's main thread only builds levels from it.

#include <stdint.h>

#define CM_LEVELS_DIR "/data/beatsaber/CustomLevels"
#define CM_DATA_DIR   "/data/beatsaber/custommaps" // the plugin's own files
#define CM_DEFAULT_COVER CM_DATA_DIR "/default-cover.png" // for maps whose cover is missing or not an image
#define CM_HASH_CACHE    CM_DATA_DIR "/hash-cache.tsv"    // folder hashes, so unchanged maps aren't read again

typedef struct LibraryMap {
    char folder[256];    // folder name (UTF-8)
    char *info;          // Info.dat text, UTF-8 without a BOM
    int version_major;   // Info.dat version major, -1 if none
    char level_id[320];  // custom_level_<SHA1>, plus _<folder> for a duplicate (as SongCore does)
    char hash[41];       // the SHA1 alone
    unsigned long long stamp; // fingerprint of the hashed files (maphash.h)
} LibraryMap;

typedef struct Library {
    LibraryMap *maps;    // sorted by folder name
    int count;
    int folders;         // folders seen, incl. ones without a usable Info.dat
    int hashed;          // maps whose files were read and hashed (the rest came from the cache)
    uint32_t scan_ms;
} Library;

// Starts the scan thread. Call once, early.
void library_scan_start(void);
// Waits for the scan. Returns NULL if it isn't done within timeout_ms.
const Library *library_wait(uint32_t timeout_ms);

// Rescans in the background (after the startup scan; one scan at a time). Returns 1 if a rescan started.
int library_rescan_start(void);
// 1 while a rescan runs.
int library_rescan_running(void);
// The finished rescan's library (the caller owns it: library_free), or NULL if none is ready.
Library *library_rescan_take(void);
// Frees a library and its maps' Info.dat texts.
void library_free(Library *lib);
