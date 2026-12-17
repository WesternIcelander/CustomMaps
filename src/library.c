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

    g_library.maps = calloc((size_t)(names.count ? names.count : 1), sizeof(LibraryMap));
    g_library.folders = names.count;
    for (int i = 0; g_library.maps && i < names.count; i++) {
        char dir[600];
        MapInfo info;
        snprintf(dir, sizeof(dir), "%s/%s", CM_LEVELS_DIR, names.names[i]);
        if (map_read(dir, &info) != 0) {
            LOG("library: skipped %s: %s", names.names[i], info.error);
            map_info_free(&info);
            continue;
        }
        LibraryMap *m = &g_library.maps[g_library.count];
        snprintf(m->folder, sizeof(m->folder), "%s", names.names[i]);
        m->info = info.info;
        m->version_major = info.version_major;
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
    g_library.scan_ms = (uint32_t)((sceKernelGetProcessTime() - t0) / 1000);
    LOG("library: %d maps in %d folders, read and hashed in %u ms", g_library.count, g_library.folders,
        g_library.scan_ms);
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
