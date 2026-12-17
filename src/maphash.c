#include "maphash.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fsys.h"
#include "json.h"
#include "sha1.h"

// The hash is computed in two passes over the same files: first only their stamp (FNV-1a over name, size and
// modification time), then, unless the cache's stamp matches, their bytes.
typedef struct {
    const char *dir;
    Sha1 *sha;                // NULL: stamp pass
    unsigned long long stamp;
} Pass;

static void stamp_bytes(Pass *p, const void *data, size_t n)
{
    const unsigned char *b = data;
    for (size_t i = 0; i < n; i++)
        p->stamp = (p->stamp ^ b[i]) * 0x100000001b3ULL;
}

static void visit(Pass *p, const char *name)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", p->dir, name);
    if (p->sha) {
        if (fs_is_file(path))
            fs_hash_file(path, p->sha);
        return;
    }
    long size = -1;
    long long mtime = -1;
    fs_stat(path, &size, &mtime);
    stamp_bytes(p, name, strlen(name) + 1);
    stamp_bytes(p, &size, sizeof(size));
    stamp_bytes(p, &mtime, sizeof(mtime));
}

static void hash_member(Pass *p, const JsonNode *obj, const char *key)
{
    const char *name = json_get_str(obj, key);
    if (name && name[0])
        visit(p, name);
}

static void hash_files(Pass *p, const JsonNode *root)
{
    const JsonNode *diffs = json_get(root, "difficultyBeatmaps");
    if (diffs && diffs->type == JSON_ARRAY) { // v4
        hash_member(p, json_get(root, "audio"), "audioDataFilename");
        for (const JsonNode *d = diffs->child; d; d = d->next) {
            hash_member(p, d, "beatmapDataFilename");
            hash_member(p, d, "lightshowDataFilename");
        }
    } else {
        const JsonNode *sets = json_get(root, "_difficultyBeatmapSets");
        for (const JsonNode *set = sets && sets->type == JSON_ARRAY ? sets->child : NULL; set; set = set->next) {
            const JsonNode *list = json_get(set, "_difficultyBeatmaps");
            for (const JsonNode *d = list && list->type == JSON_ARRAY ? list->child : NULL; d; d = d->next)
                hash_member(p, d, "_beatmapFilename");
        }
    }
}

int map_read(const char *dir, const MapHashHint *hint, MapInfo *out)
{
    memset(out, 0, sizeof(*out));
    out->version_major = -1;
    char path[1024];
    char *raw = NULL;
    size_t len = 0;
    const char *info_name = "Info.dat";
    snprintf(path, sizeof(path), "%s/Info.dat", dir);
    if (fs_read_file(path, &raw, &len) != 0) {
        info_name = "info.dat";
        snprintf(path, sizeof(path), "%s/info.dat", dir);
        if (fs_read_file(path, &raw, &len) != 0) {
            snprintf(out->error, sizeof(out->error), "no Info.dat");
            return -1;
        }
    }

    Json j;
    const JsonNode *root = json_parse(&j, raw, len);
    if (!root || root->type != JSON_OBJECT) {
        snprintf(out->error, sizeof(out->error), "Info.dat is not valid JSON (%s)", root ? "not an object" : j.error);
        json_free(&j);
        free(raw);
        return -1;
    }

    const char *version = json_get_str(root, "_version");
    if (!version || !version[0])
        version = json_get_str(root, "version");
    if (version && version[0] >= '0' && version[0] <= '9')
        out->version_major = atoi(version);

    Pass stamp = {dir, NULL, 0xcbf29ce484222325ULL};
    visit(&stamp, info_name);
    hash_files(&stamp, root);
    out->stamp = stamp.stamp;
    if (hint && hint->stamp == out->stamp && strlen(hint->hash) == 40) {
        memcpy(out->hash, hint->hash, sizeof(out->hash));
        out->cached = 1;
    } else {
        Sha1 s;
        sha1_init(&s);
        sha1_update(&s, raw, len);
        Pass bytes = {dir, &s, 0};
        hash_files(&bytes, root);
        sha1_final_hex(&s, out->hash);
    }
    json_free(&j);

    // The text the game parses: without a UTF-8 BOM.
    if (len >= 3 && (unsigned char)raw[0] == 0xEF && (unsigned char)raw[1] == 0xBB && (unsigned char)raw[2] == 0xBF) {
        memmove(raw, raw + 3, len - 3 + 1);
        len -= 3;
    }
    out->info = raw;
    out->info_len = len;
    return 0;
}

void map_info_free(MapInfo *m)
{
    free(m->info);
    m->info = NULL;
}
