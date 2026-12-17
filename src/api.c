// Exports for other plugins (custommaps.h): API version, SongCore map hashes, the installed hashes, JSON, SHA-1.
// All of them are thread-safe.

#include "api.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <orbis/libkernel.h>

#include "custommaps.h"
#include "json.h"
#include "log.h"
#include "maphash.h"
#include "sha1.h"

int custommaps_api_version(void) { return CUSTOMMAPS_API_VERSION; }

int custommaps_map_hash(const char *folder_path, char out_hex[41])
{
    if (!folder_path || !out_hex)
        return -1;
    MapInfo m;
    int rc = map_read(folder_path, NULL, &m);
    if (rc == 0)
        memcpy(out_hex, m.hash, 41);
    else
        out_hex[0] = 0;
    map_info_free(&m);
    return rc == 0 ? 0 : -1;
}

void custommaps_sha1_hex(const void *data, size_t len, char out_hex[41])
{
    Sha1 s;
    sha1_init(&s);
    sha1_update(&s, data, len);
    sha1_final_hex(&s, out_hex);
}

// --- Installed hashes ----------------------------------------------------------------------------------------

static OrbisPthreadMutex g_hash_lock;
static char (*g_hashes)[41]; // sorted, upper case
static int g_hash_count;

void api_init(void) { scePthreadMutexInit(&g_hash_lock, NULL, "custommaps_hashes"); }

static int compare_hash(const void *a, const void *b) { return strcmp((const char *)a, (const char *)b); }

void api_set_library(const Library *lib)
{
    char (*hashes)[41] = lib && lib->count ? malloc(sizeof(*hashes) * (size_t)lib->count) : NULL;
    int n = 0;
    if (hashes) {
        for (int i = 0; i < lib->count; i++)
            memcpy(hashes[n++], lib->maps[i].hash, 41);
        qsort(hashes, (size_t)n, sizeof(*hashes), compare_hash);
    }
    scePthreadMutexLock(&g_hash_lock);
    char (*old)[41] = g_hashes;
    g_hashes = hashes;
    g_hash_count = n;
    scePthreadMutexUnlock(&g_hash_lock);
    free(old);
}

int custommaps_has_hash(const char *hex)
{
    if (!hex || strlen(hex) != 40)
        return 0;
    char key[41];
    for (int i = 0; i < 40; i++)
        key[i] = (hex[i] >= 'a' && hex[i] <= 'f') ? (char)(hex[i] - 32) : hex[i];
    key[40] = 0;
    scePthreadMutexLock(&g_hash_lock);
    int found = g_hashes && bsearch(key, g_hashes, (size_t)g_hash_count, sizeof(*g_hashes), compare_hash) != NULL;
    scePthreadMutexUnlock(&g_hash_lock);
    return found;
}

// --- JSON ----------------------------------------------------------------------------------------------------

// CmJsonNode (custommaps.h) is JsonNode (json.h) under another name.
_Static_assert(sizeof(CmJsonNode) == sizeof(JsonNode), "CmJsonNode layout");
_Static_assert(offsetof(CmJsonNode, key) == offsetof(JsonNode, key), "CmJsonNode.key");
_Static_assert(offsetof(CmJsonNode, str) == offsetof(JsonNode, str), "CmJsonNode.str");
_Static_assert(offsetof(CmJsonNode, num) == offsetof(JsonNode, num), "CmJsonNode.num");
_Static_assert(offsetof(CmJsonNode, child) == offsetof(JsonNode, child), "CmJsonNode.child");
_Static_assert(offsetof(CmJsonNode, next) == offsetof(JsonNode, next), "CmJsonNode.next");
_Static_assert(CM_JSON_OBJECT == (int)JSON_OBJECT && CM_JSON_STRING == (int)JSON_STRING, "CmJsonType");

struct CmJson {
    Json json;
    const JsonNode *root;
};

CmJson *custommaps_json_parse(const char *text, size_t len, char *err, size_t errcap)
{
    CmJson *j = calloc(1, sizeof(*j));
    if (!j) {
        if (err && errcap)
            snprintf(err, errcap, "out of memory");
        return NULL;
    }
    j->root = json_parse(&j->json, text, len);
    if (!j->root) {
        if (err && errcap)
            snprintf(err, errcap, "%s", j->json.error ? j->json.error : "parse error");
        json_free(&j->json);
        free(j);
        return NULL;
    }
    return j;
}

void custommaps_json_free(CmJson *j)
{
    if (!j)
        return;
    json_free(&j->json);
    free(j);
}

const CmJsonNode *custommaps_json_root(const CmJson *j) { return j ? (const CmJsonNode *)j->root : NULL; }

const CmJsonNode *custommaps_json_get(const CmJsonNode *obj, const char *key)
{
    return (const CmJsonNode *)json_get((const JsonNode *)obj, key);
}
