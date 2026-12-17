// Host test for src/maphash.c (+ json.c, sha1.c): prints "HASH  folder" (or "ERROR why  folder") for every map
// folder under a CustomLevels directory, in the same format as `node tools/maphash.js`. See run.sh.
#include <stdio.h>

#include "fsys.h"
#include "maphash.h"

static const char *g_root;

static void one(const char *name, void *ctx)
{
    char dir[1024];
    (void)ctx;
    MapInfo m;
    snprintf(dir, sizeof(dir), "%s/%s", g_root, name);
    if (map_read(dir, NULL, &m) == 0)
        printf("%s  %s\n", m.hash, dir);
    else
        printf("ERROR %s  %s\n", m.error, dir);
    map_info_free(&m);
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: maphash_test <CustomLevels dir>\n");
        return 2;
    }
    g_root = argv[1];
    return fs_list_dirs(g_root, one, NULL) < 0;
}
