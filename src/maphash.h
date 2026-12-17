#pragma once
// Reads a map folder's Info.dat and computes its SongCore hash (PLAN.md decision 8, tools/maphash.js):
// one SHA-1 over the raw bytes of, in order,
//   v2/v3 Info.dat: Info.dat, then every _difficultyBeatmapSets[]._difficultyBeatmaps[]._beatmapFilename
//   v4 Info.dat:    Info.dat, audio.audioDataFilename, then per difficultyBeatmaps[]: beatmapDataFilename,
//                   lightshowDataFilename (no dedupe)
// Missing files other than Info.dat are skipped. Pure C over fsys.h, so it runs in host tests too.

#include <stddef.h>

// What the hash cache knows about a folder: its files' fingerprint when it was hashed, and the hash.
typedef struct MapHashHint {
    unsigned long long stamp;
    char hash[41];
} MapHashHint;

typedef struct MapInfo {
    char *info;         // Info.dat text without a BOM, NUL-terminated (malloc'd); NULL on error
    size_t info_len;
    char hash[41];      // 40 upper-case hex digits
    int version_major;  // major of "_version" / "version", -1 if missing or not a string
    unsigned long long stamp; // fingerprint of the hashed files: names, sizes, modification times
    int cached;         // 1 if the hash came from the hint
    char error[160];    // empty if the map was read
} MapInfo;

// Returns 0 on success; on failure, error says why. With a hint whose stamp matches the files, the hash is taken
// from it instead of reading the difficulty files (NULL: always hash).
int map_read(const char *dir, const MapHashHint *hint, MapInfo *out);
void map_info_free(MapInfo *m);
