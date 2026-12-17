// Playlist files: PlaylistManager / BeatSaberPlaylistsLib's .bplist format on PC, also BeatSaver's playlist download:
//   {"playlistTitle", "playlistAuthor", "image": "<base64>" (sometimes "data:image/png;base64," or "base64," in front),
//    "songs": [{"hash", "levelid", "songName", ...}], "customData": {...}}
// Songs are kept as level ids: "custom_level_<HASH>" from a hash, else the levelid as given (built-in levels).

#include "playlists.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "fsys.h"
#include "json.h"
#include "log.h"

#define MAX_PLAYLIST_BYTES (16 * 1024 * 1024)

typedef struct {
    char **paths;
    int count, cap;
    const char *sub; // subfolder being listed, or NULL
} PathList;

static int is_playlist_name(const char *name)
{
    size_t n = strlen(name);
    return (n > 7 && strcasecmp(name + n - 7, ".bplist") == 0) || (n > 5 && strcasecmp(name + n - 5, ".json") == 0);
}

static void add_path(PathList *l, const char *path)
{
    if (l->count == l->cap) {
        int cap = l->cap ? l->cap * 2 : 32;
        char **p = realloc(l->paths, sizeof(*p) * (size_t)cap);
        if (!p)
            return;
        l->paths = p;
        l->cap = cap;
    }
    l->paths[l->count] = strdup(path);
    if (l->paths[l->count])
        l->count++;
}

static void on_sub_entry(const char *name, int is_dir, void *ctx)
{
    PathList *l = ctx;
    if (is_dir || !is_playlist_name(name))
        return;
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", l->sub, name);
    add_path(l, path);
}

static void on_entry(const char *name, int is_dir, void *ctx)
{
    PathList *l = ctx;
    if (!is_dir) {
        if (is_playlist_name(name))
            add_path(l, name);
        return;
    }
    char dir[512];
    snprintf(dir, sizeof(dir), "%s/%s", CM_PLAYLISTS_DIR, name);
    l->sub = name;
    fs_list_entries(dir, on_sub_entry, l);
    l->sub = NULL;
}

static int cmp_paths(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }

static int b64_value(char c)
{
    if (c >= 'A' && c <= 'Z')
        return c - 'A';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 26;
    if (c >= '0' && c <= '9')
        return c - '0' + 52;
    if (c == '+' || c == '-')
        return 62;
    if (c == '/' || c == '_')
        return 63;
    return -1;
}

// Decodes base64 (anything up to a comma in the first 64 characters is a prefix such as "data:image/png;base64,").
static unsigned char *decode_image(const char *s, size_t *out_len)
{
    *out_len = 0;
    const char *comma = memchr(s, ',', strnlen(s, 64));
    if (comma)
        s = comma + 1;
    size_t n = strlen(s);
    unsigned char *out = malloc(n / 4 * 3 + 3);
    if (!out)
        return NULL;
    size_t o = 0;
    unsigned acc = 0;
    int bits = 0;
    for (size_t i = 0; i < n; i++) {
        int v = b64_value(s[i]);
        if (v < 0)
            continue; // padding, whitespace
        acc = (acc << 6) | (unsigned)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out[o++] = (unsigned char)(acc >> bits);
        }
    }
    // A cover the game can decode starts like a PNG or JPEG.
    if (o < 8 || !((out[0] == 0x89 && out[1] == 'P') || (out[0] == 0xFF && out[1] == 0xD8))) {
        free(out);
        return NULL;
    }
    *out_len = o;
    return out;
}

static int is_hash(const char *s)
{
    if (!s || strlen(s) != 40)
        return 0;
    for (int i = 0; i < 40; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f') || (s[i] >= 'A' && s[i] <= 'F')))
            return 0;
    return 1;
}

static char *song_id(const JsonNode *song)
{
    const char *hash = json_get_str(song, "hash"), *id = json_get_str(song, "levelid");
    char buf[320];
    if (is_hash(hash)) {
        snprintf(buf, sizeof(buf), "custom_level_%s", hash);
    } else if (id && id[0]) {
        snprintf(buf, sizeof(buf), "%s", id);
    } else {
        return NULL;
    }
    if (strncmp(buf, "custom_level_", 13) == 0) // hashes are upper case in level ids
        for (char *p = buf + 13; *p && p < buf + 13 + 40; p++)
            if (*p >= 'a' && *p <= 'f')
                *p = (char)(*p - 32);
    return strdup(buf);
}

static int read_playlist(const char *rel, Playlist *p, const Library *current, const char **why)
{
    char path[600];
    snprintf(path, sizeof(path), "%s/%s", CM_PLAYLISTS_DIR, rel);
    long size = 0;
    long long mtime = 0;
    if (fs_stat(path, &size, &mtime) != 0 || size <= 0 || size > MAX_PLAYLIST_BYTES)
        return *why = "unreadable or too big", -1;
    char *text = NULL;
    size_t len = 0;
    if (fs_read_file(path, &text, &len) != 0)
        return *why = "unreadable", -1;
    Json json;
    memset(&json, 0, sizeof(json));
    const JsonNode *root = json_parse(&json, text, len);
    free(text);
    if (!root || root->type != JSON_OBJECT) {
        int oom = json.error && strstr(json.error, "out of memory");
        json_free(&json);
        return *why = oom ? "out of memory" : !root ? "not valid JSON" : "not a JSON object", oom ? -2 : -1;
    }
    memset(p, 0, sizeof(*p));
    snprintf(p->path, sizeof(p->path), "%s", rel);
    p->stamp = (unsigned long long)size * 1000003ull ^ (unsigned long long)mtime;
    const char *title = json_get_str(root, "playlistTitle");
    if (!title || !title[0]) { // the file name without its extension
        const char *base = strrchr(rel, '/');
        snprintf(p->title, sizeof(p->title), "%s", base ? base + 1 : rel);
        char *dot = strrchr(p->title, '.');
        if (dot)
            *dot = 0;
    } else {
        snprintf(p->title, sizeof(p->title), "%s", title);
    }
    int unchanged = 0;
    for (int i = 0; current && i < current->playlist_count && !unchanged; i++)
        unchanged = current->playlists[i].stamp == p->stamp && strcmp(current->playlists[i].path, rel) == 0;
    const char *image = unchanged ? NULL : json_get_str(root, "image");
    if (image && image[0])
        p->image = decode_image(image, &p->image_len);
    const JsonNode *songs = json_get(root, "songs");
    int n = 0;
    for (const JsonNode *s = songs && songs->type == JSON_ARRAY ? songs->child : NULL; s; s = s->next)
        n++;
    p->songs = calloc((size_t)(n ? n : 1), sizeof(char *));
    for (const JsonNode *s = songs && songs->type == JSON_ARRAY ? songs->child : NULL; s && p->songs; s = s->next) {
        char *id = s->type == JSON_OBJECT ? song_id(s) : NULL;
        if (id)
            p->songs[p->song_count++] = id;
    }
    json_free(&json);
    return 0;
}

void playlists_scan(Library *lib, const Library *current, const char *what)
{
    PathList list = {0};
    if (fs_list_entries(CM_PLAYLISTS_DIR, on_entry, &list) < 0)
        return; // no playlists folder
    if (list.count > 1)
        qsort(list.paths, (size_t)list.count, sizeof(char *), cmp_paths);
    lib->playlists = calloc((size_t)(list.count ? list.count : 1), sizeof(Playlist));
    int songs = 0;
    for (int i = 0; i < list.count; i++) {
        const char *why = NULL;
        int rc = lib->playlists ? read_playlist(list.paths[i], &lib->playlists[lib->playlist_count], current, &why) : -2;
        if (rc == 0)
            songs += lib->playlists[lib->playlist_count++].song_count;
        else if (why)
            LOG("%s: playlist %s skipped: %s", what, list.paths[i], why);
        if (rc == -2)
            lib->out_of_memory++;
        free(list.paths[i]);
    }
    free(list.paths);
    LOG("%s: %d playlists, %d songs", what, lib->playlist_count, songs);
}

void playlists_free(Library *lib)
{
    for (int i = 0; i < lib->playlist_count; i++) {
        Playlist *p = &lib->playlists[i];
        for (int k = 0; k < p->song_count; k++)
            free(p->songs[k]);
        free(p->songs);
        free(p->image);
    }
    free(lib->playlists);
    lib->playlists = NULL;
    lib->playlist_count = 0;
}
