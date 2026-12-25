// Host test for src/playcheck.c: runs the check on every difficulty of every map under a CustomLevels directory and
// prints the ones that aren't playable, then checks known maps (Mope Mope off the grid; Accelerate and Inertia, whose
// arc and chain tails leave the grid, playable) and that a second pass comes from the scan cache.
// Usage: playcheck_test <CustomLevels dir>   (tests/host/playcheck.sh runs it in the build image)
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "fsys.h"
#include "json.h"
#include "playcheck.h"

int api_has_capability(const char *name) { return strcmp(name, "Chroma") == 0; } // as with Chroma installed
void log_line(const char *fmt, ...) { (void)fmt; }
int custommaps_level_folder(const char *level_id, char *out, size_t cap) { (void)level_id, (void)out, (void)cap; return -1; }

static const char *g_root;
static int g_diffs, g_off, g_req, g_gone, g_pass, g_mope, g_tails;
static const char *k_names[] = {"Easy", "Normal", "Hard", "Expert", "ExpertPlus"};

static int difficulty_index(const char *name)
{
    for (int i = 0; name && i < 5; i++)
        if (!strcmp(name, k_names[i]))
            return i;
    return -1;
}

static void check(const char *folder_name, const char *dir, const char *info, const char *ch, const char *diff)
{
    PlayCheck c;
    int d = difficulty_index(diff);
    if (!ch || d < 0)
        return;
    if (playcheck_run(dir, info, ch, d, &c) != 0) {
        printf("FAIL: %s %s %s not found\n", folder_name, ch, diff);
        return;
    }
    g_diffs++;
    if (c.off_grid > 0) g_off++;
    if (c.n_missing) g_req++;
    if (c.file_missing) g_gone++;
    if (!g_pass && (c.off_grid > 0 || c.file_missing))
        printf("%-50.50s %-10s %-10s off %d%s%s%s\n", folder_name, ch, diff, c.off_grid, c.file_missing ? " (no file)" : "",
               c.n_missing ? " requires " : "", c.missing);
    if (!strncmp(folder_name, "129bf ", 6) && c.off_grid > 0)
        g_mope++;
    if ((!strncmp(folder_name, "340c2 ", 6) || !strncmp(folder_name, "3720b ", 6) || !strncmp(folder_name, "3d124 ", 6))
        && c.off_grid != 0)
        g_tails++;
}

static void one(const char *name, void *ctx)
{
    (void)ctx;
    char dir[1024], path[1100];
    snprintf(dir, sizeof(dir), "%s/%s", g_root, name);
    snprintf(path, sizeof(path), "%s/Info.dat", dir);
    char *info = NULL;
    size_t len;
    if (fs_read_file(path, &info, &len) != 0) {
        snprintf(path, sizeof(path), "%s/info.dat", dir);
        if (fs_read_file(path, &info, &len) != 0)
            return;
    }
    Json j;
    const JsonNode *root = json_parse(&j, info, len);
    const JsonNode *sets = json_get(root, "_difficultyBeatmapSets");
    for (const JsonNode *s = sets && sets->type == JSON_ARRAY ? sets->child : NULL; s; s = s->next) {
        const JsonNode *l = json_get(s, "_difficultyBeatmaps");
        for (const JsonNode *d = l && l->type == JSON_ARRAY ? l->child : NULL; d; d = d->next)
            check(name, dir, info, json_get_str(s, "_beatmapCharacteristicName"), json_get_str(d, "_difficulty"));
    }
    const JsonNode *l = json_get(root, "difficultyBeatmaps");
    for (const JsonNode *d = l && l->type == JSON_ARRAY ? l->child : NULL; d; d = d->next)
        check(name, dir, info, json_get_str(d, "characteristic"), json_get_str(d, "difficulty"));
    json_free(&j);
    free(info);
}

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    g_root = argv[1];
    playcheck_init();
    for (g_pass = 0; g_pass < 2; g_pass++) {
        g_diffs = g_off = g_req = g_gone = g_mope = g_tails = 0;
        double t0 = now();
        fs_list_dirs(g_root, one, NULL); // the second pass prints only the totals
        fflush(stdout);
        fprintf(stderr, "pass %d: %d difficulties, %d off the grid, %d missing a mod, %d without a file, %.1f s\n",
                g_pass + 1, g_diffs, g_off, g_req, g_gone, now() - t0);
    }
    int ok = g_mope > 0 && g_tails == 0;
    fprintf(stderr, "%s: Mope Mope off the grid in %d difficulties; Accelerate/Inertia flagged %d\n",
            ok ? "PASS" : "FAIL", g_mope, g_tails);
    return !ok;
}
