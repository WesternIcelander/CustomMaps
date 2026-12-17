#include "library.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <orbis/libkernel.h>

#include "fsys.h"
#include "log.h"
#include "default_cover.h"
#include "maphash.h"

static Library g_library;
static volatile int g_done;

typedef struct {
    char (*names)[256];
    int count, cap;
} NameList;

static void add_name(const char *name, void *ctx)
{
    NameList *l = ctx;
    if (l->count == l->cap) {
        int cap = l->cap ? l->cap * 2 : 256;
        void *p = realloc(l->names, sizeof(*l->names) * (size_t)cap);
        if (!p)
            return;
        l->names = p;
        l->cap = cap;
    }
    snprintf(l->names[l->count++], sizeof(*l->names), "%s", name);
}

static int cmp_names(const void *a, const void *b) { return strcmp((const char *)a, (const char *)b); }

// --- Hash cache: one line per folder, "<stamp hex>\t<hash>\t<folder>", sorted by folder -----------------------

typedef struct {
    char folder[256];
    MapHashHint hint;
} CacheEntry;

static CacheEntry *g_cache;
static int g_cache_count;

static void load_cache(void)
{
    char *text = NULL;
    size_t len = 0;
    if (fs_read_file(CM_HASH_CACHE, &text, &len) != 0)
        return;
    int lines = 0;
    for (size_t i = 0; i < len; i++)
        lines += text[i] == '\n';
    g_cache = calloc((size_t)lines + 1, sizeof(*g_cache));
    for (char *line = text, *next; g_cache && line && *line; line = next) {
        next = strchr(line, '\n');
        if (next)
            *next++ = 0;
        char *tab1 = strchr(line, '\t'), *tab2 = tab1 ? strchr(tab1 + 1, '\t') : NULL;
        if (!tab2 || tab2 - tab1 - 1 != 40 || strlen(tab2 + 1) >= sizeof(g_cache->folder))
            continue;
        CacheEntry *e = &g_cache[g_cache_count++];
        e->hint.stamp = strtoull(line, NULL, 16);
        memcpy(e->hint.hash, tab1 + 1, 40);
        e->hint.hash[40] = 0;
        snprintf(e->folder, sizeof(e->folder), "%s", tab2 + 1);
    }
    free(text);
    if (g_cache_count > 1)
        qsort(g_cache, (size_t)g_cache_count, sizeof(*g_cache), cmp_names); // folder is the first member
}

static const MapHashHint *cache_find(const char *folder)
{
    const CacheEntry *e = g_cache_count ? bsearch(folder, g_cache, (size_t)g_cache_count, sizeof(*g_cache), cmp_names)
                                        : NULL;
    return e ? &e->hint : NULL;
}

static void save_cache(void)
{
    size_t cap = (size_t)g_library.count * 340 + 1, n = 0;
    char *text = malloc(cap);
    if (!text)
        return;
    for (int i = 0; i < g_library.count; i++) {
        const LibraryMap *m = &g_library.maps[i];
        n += (size_t)snprintf(text + n, cap - n, "%016llx\t%s\t%s\n", m->stamp, m->hash, m->folder);
    }
    if (fs_write_file(CM_HASH_CACHE, text, n) != 0)
        LOG("library: can't write %s", CM_HASH_CACHE);
    free(text);
}

static void write_default_cover(void)
{
    if (fs_file_size(CM_DEFAULT_COVER) == (long)sizeof(k_default_cover_png))
        return;
    if (fs_write_file(CM_DEFAULT_COVER, k_default_cover_png, sizeof(k_default_cover_png)) == 0)
        LOG("library: wrote %s", CM_DEFAULT_COVER);
    else
        LOG("library: can't write %s", CM_DEFAULT_COVER);
}

static void *scan_thread(void *arg)
{
    uint64_t t0 = sceKernelGetProcessTime();
    write_default_cover();
    NameList names = {0};
    int found = fs_list_dirs(CM_LEVELS_DIR, add_name, &names);
    if (found < 0)
        LOG("library: can't open %s", CM_LEVELS_DIR);
    if (names.count > 1)
        qsort(names.names, (size_t)names.count, sizeof(*names.names), cmp_names);

    load_cache();
    g_library.maps = calloc((size_t)(names.count ? names.count : 1), sizeof(LibraryMap));
    g_library.folders = names.count;
    for (int i = 0; g_library.maps && i < names.count; i++) {
        char dir[600];
        MapInfo info;
        snprintf(dir, sizeof(dir), "%s/%s", CM_LEVELS_DIR, names.names[i]);
        if (map_read(dir, cache_find(names.names[i]), &info) != 0) {
            LOG("library: skipped %s: %s", names.names[i], info.error);
            map_info_free(&info);
            continue;
        }
        LibraryMap *m = &g_library.maps[g_library.count];
        snprintf(m->folder, sizeof(m->folder), "%s", names.names[i]);
        m->info = info.info;
        m->version_major = info.version_major;
        memcpy(m->hash, info.hash, sizeof(m->hash));
        m->stamp = info.stamp;
        g_library.hashed += !info.cached;
        snprintf(m->level_id, sizeof(m->level_id), "custom_level_%s", info.hash);
        // SongCore: a hash that's already taken gets the folder name appended.
        for (int k = 0; k < g_library.count; k++) {
            if (strcmp(g_library.maps[k].level_id, m->level_id) == 0) {
                snprintf(m->level_id, sizeof(m->level_id), "custom_level_%s_%s", info.hash, m->folder);
                LOG("library: %s has the same hash as %s, id %s", m->folder, g_library.maps[k].folder, m->level_id);
                break;
            }
        }
        g_library.count++;
    }
    free(names.names);
    if (g_library.hashed || g_library.count != g_cache_count)
        save_cache();
    free(g_cache);
    g_cache = NULL;
    g_library.scan_ms = (uint32_t)((sceKernelGetProcessTime() - t0) / 1000);
    LOG("library: %d maps in %d folders (%d hashed, %d from the cache) in %u ms", g_library.count, g_library.folders,
        g_library.hashed, g_library.count - g_library.hashed, g_library.scan_ms);
    __atomic_store_n(&g_done, 1, __ATOMIC_RELEASE);
    scePthreadExit(NULL);
    return NULL;
}

void library_scan_start(void)
{
    OrbisPthread thread;
    int rc = scePthreadCreate(&thread, NULL, scan_thread, NULL, "custommaps_scan");
    if (rc != 0) {
        LOG("library: scePthreadCreate failed: 0x%x", rc);
        __atomic_store_n(&g_done, 1, __ATOMIC_RELEASE);
    }
}

const Library *library_wait(uint32_t timeout_ms)
{
    for (uint32_t waited = 0; !__atomic_load_n(&g_done, __ATOMIC_ACQUIRE); waited += 10) {
        if (waited >= timeout_ms)
            return NULL;
        sceKernelUsleep(10 * 1000);
    }
    return &g_library;
}
