#include "library.h"
#include "playlists.h"

#include "api.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <orbis/libkernel.h>

#include "fsys.h"
#include "log.h"
#include "default_cover.h"
#include "maphash.h"

static Library *g_library;          // the startup scan
static volatile int g_done;
static Library *g_rescan;           // a rescan's result, until library_rescan_take
static const Library *g_current;    // the library in use when the rescan started (read only)
static volatile int g_rescan_state; // RESCAN_*: one scan at a time (the hash cache file is shared)
enum { RESCAN_IDLE, RESCAN_RUNNING, RESCAN_DONE };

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
    g_cache = NULL;
    g_cache_count = 0; // a rescan loads the file again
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

static void save_cache(const Library *lib)
{
    size_t cap = (size_t)lib->count * 340 + 1, n = 0;
    char *text = malloc(cap);
    if (!text)
        return;
    for (int i = 0; i < lib->count; i++) {
        const LibraryMap *m = &lib->maps[i];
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

// Reads every map folder into lib. `what` names the scan in the log ("library" or "library rescan").
static void scan(Library *lib, const char *what)
{
    uint64_t t0 = sceKernelGetProcessTime();
    NameList names = {0};
    int found = fs_list_dirs(CM_LEVELS_DIR, add_name, &names);
    if (found < 0)
        LOG("%s: can't open %s", what, CM_LEVELS_DIR);
    if (names.count > 1)
        qsort(names.names, (size_t)names.count, sizeof(*names.names), cmp_names);

    load_cache();
    lib->maps = calloc((size_t)(names.count ? names.count : 1), sizeof(LibraryMap));
    lib->folders = names.count;
    for (int i = 0; lib->maps && i < names.count; i++) {
        char dir[600];
        MapInfo info;
        snprintf(dir, sizeof(dir), "%s/%s", CM_LEVELS_DIR, names.names[i]);
        if (map_read(dir, cache_find(names.names[i]), &info) != 0) {
            LOG("%s: skipped %s: %s", what, names.names[i], info.error);
            if (strstr(info.error, "out of memory"))
                lib->out_of_memory++;
            map_info_free(&info);
            continue;
        }
        LibraryMap *m = &lib->maps[lib->count];
        snprintf(m->folder, sizeof(m->folder), "%s", names.names[i]);
        m->info = info.info;
        const LibraryMap *same = lib == g_rescan && g_current && g_current->count
                                     ? bsearch(m->folder, g_current->maps, (size_t)g_current->count, sizeof(LibraryMap),
                                               cmp_names)
                                     : NULL;
        if (same && same->info && same->stamp == info.stamp) { // unchanged: borrow the text, don't keep a copy
            free(m->info);
            m->info = NULL;
            m->info_borrowed = 1;
            lib->borrowed++;
        }
        m->version_major = info.version_major;
        memcpy(m->hash, info.hash, sizeof(m->hash));
        m->stamp = info.stamp;
        lib->hashed += !info.cached;
        snprintf(m->level_id, sizeof(m->level_id), "custom_level_%s", info.hash);
        // SongCore: a hash that's already taken gets the folder name appended.
        for (int k = 0; k < lib->count; k++) {
            if (strcmp(lib->maps[k].level_id, m->level_id) == 0) {
                snprintf(m->level_id, sizeof(m->level_id), "custom_level_%s_%s", info.hash, m->folder);
                LOG("%s: %s has the same hash as %s, id %s", what, m->folder, lib->maps[k].folder, m->level_id);
                break;
            }
        }
        lib->count++;
    }
    free(names.names);
    if ((lib->hashed || lib->count != g_cache_count) && !lib->out_of_memory) // a scan short of memory lacks maps
        save_cache(lib);
    free(g_cache);
    g_cache = NULL;
    g_cache_count = 0;
    playlists_scan(lib, lib == g_rescan ? g_current : NULL, what);
    lib->scan_ms = (uint32_t)((sceKernelGetProcessTime() - t0) / 1000);
    LOG("%s: %d maps in %d folders (%d hashed, %d from the cache) in %u ms", what, lib->count, lib->folders,
        lib->hashed, lib->count - lib->hashed, lib->scan_ms);
}

static void *scan_thread(void *arg)
{
    write_default_cover();
    scan(g_library, "library");
    api_set_library(g_library); // custommaps_has_hash answers from the scan, before the pack is built
    __atomic_store_n(&g_done, 1, __ATOMIC_RELEASE);
    scePthreadExit(NULL);
    return NULL;
}

static void *rescan_thread(void *arg)
{
    scan(g_rescan, "library rescan");
    __atomic_store_n(&g_rescan_state, RESCAN_DONE, __ATOMIC_RELEASE);
    scePthreadExit(NULL);
    return NULL;
}

void library_scan_start(void)
{
    g_library = calloc(1, sizeof(*g_library));
    if (!g_library) {
        __atomic_store_n(&g_done, 1, __ATOMIC_RELEASE);
        return;
    }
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
    return g_library;
}

static int find_folder(const Library *lib, const char *folder)
{
    const LibraryMap *m = lib && lib->count
                              ? bsearch(folder, lib->maps, (size_t)lib->count, sizeof(LibraryMap), cmp_names)
                              : NULL;
    return m ? (int)(m - lib->maps) : -1;
}

int library_borrow_info(Library *lib, Library *current)
{
    for (int i = 0; i < lib->count; i++) {
        LibraryMap *m = &lib->maps[i];
        int k = m->info_borrowed && !m->info ? find_folder(current, m->folder) : -1;
        if (m->info_borrowed && !m->info && (k < 0 || !current->maps[k].info)) {
            library_return_info(lib, current);
            return -1;
        }
        if (k >= 0) {
            m->info = current->maps[k].info;
            current->maps[k].info = NULL;
        }
    }
    return 0;
}

void library_return_info(Library *lib, Library *current)
{
    for (int i = 0; i < lib->count; i++) {
        LibraryMap *m = &lib->maps[i];
        int k = m->info_borrowed && m->info ? find_folder(current, m->folder) : -1;
        if (k >= 0 && !current->maps[k].info) {
            current->maps[k].info = m->info;
            m->info = NULL;
        }
    }
}

int library_rescan_start(const Library *current)
{
    if (!__atomic_load_n(&g_done, __ATOMIC_ACQUIRE) || g_rescan_state != RESCAN_IDLE)
        return 0;
    g_current = current;
    g_rescan = calloc(1, sizeof(*g_rescan));
    if (!g_rescan)
        return 0;
    g_rescan_state = RESCAN_RUNNING;
    OrbisPthread thread;
    int rc = scePthreadCreate(&thread, NULL, rescan_thread, NULL, "custommaps_rescan");
    if (rc != 0) {
        LOG("library: scePthreadCreate (rescan) failed: 0x%x", rc);
        free(g_rescan);
        g_rescan = NULL;
        g_rescan_state = RESCAN_IDLE;
        return 0;
    }
    return 1;
}

int library_rescan_running(void) { return __atomic_load_n(&g_rescan_state, __ATOMIC_ACQUIRE) == RESCAN_RUNNING; }

Library *library_rescan_take(void)
{
    if (__atomic_load_n(&g_rescan_state, __ATOMIC_ACQUIRE) != RESCAN_DONE)
        return NULL;
    Library *lib = g_rescan;
    g_rescan = NULL;
    __atomic_store_n(&g_rescan_state, RESCAN_IDLE, __ATOMIC_RELEASE);
    return lib;
}

void library_free(Library *lib)
{
    if (!lib)
        return;
    for (int i = 0; i < lib->count; i++)
        free(lib->maps[i].info);
    free(lib->maps);
    playlists_free(lib);
    free(lib);
}
