// Suggested and required mods (SongCore ProcessBeatmapRequirements) and the off-grid check: see playcheck.h.
// A difficulty lists the mods it needs in _customData._requirements (v4: customData.requirements); names match
// exactly, as in SongCore. The off-grid crash was seen with Mope Mope, a Noodle Extensions map (IL2CPP threadpool
// worker, null read). Arc and chain tails off the grid play fine (Accelerate Lawless, Inertia).

#include "playcheck.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <orbis/libkernel.h>

#include "api.h"
#include "custommaps.h"
#include "fsys.h"
#include "json.h"
#include "log.h"

static volatile int g_off_grid_check = 1;

int custommaps_set_off_grid_check(int enabled)
{
    int was = g_off_grid_check;
    g_off_grid_check = enabled ? 1 : 0;
    if (was != g_off_grid_check)
        LOG("levels: off-grid check turned %s by another plugin", enabled ? "on" : "off");
    return was;
}

static const JsonNode *json_at(const JsonNode *array, int i)
{
    const JsonNode *n = array && array->type == JSON_ARRAY ? array->child : NULL;
    while (n && i-- > 0)
        n = n->next;
    return n;
}

static int json_str_is(const JsonNode *obj, const char *key, const char *value)
{
    const char *s = json_get_str(obj, key);
    return s && strcmp(s, value) == 0;
}

static const char *k_difficulty_names[] = {"Easy", "Normal", "Hard", "Expert", "ExpertPlus"};

// The Info.dat entry of a difficulty (v2 _difficultyBeatmaps[] item, v4 difficultyBeatmaps[] item), or NULL.
static const JsonNode *find_difficulty(const JsonNode *root, int v4, const char *characteristic, int difficulty)
{
    if (!root || difficulty < 0 || difficulty > 4)
        return NULL;
    const char *name = k_difficulty_names[difficulty];
    if (v4) {
        for (const JsonNode *d = json_at(json_get(root, "difficultyBeatmaps"), 0); d; d = d->next)
            if (json_str_is(d, "characteristic", characteristic) && json_str_is(d, "difficulty", name))
                return d;
        return NULL;
    }
    for (const JsonNode *s = json_at(json_get(root, "_difficultyBeatmapSets"), 0); s; s = s->next) {
        if (!json_str_is(s, "_beatmapCharacteristicName", characteristic))
            continue;
        for (const JsonNode *d = json_at(json_get(s, "_difficultyBeatmaps"), 0); d; d = d->next)
            if (json_str_is(d, "_difficulty", name))
                return d;
    }
    return NULL;
}

// The required mods in a difficulty entry that nobody registered, as "A, B" into out. Returns how many.
static int missing_requirements(const JsonNode *entry, int v4, char *out, size_t cap)
{
    out[0] = 0;
    const JsonNode *list = json_get(json_get(entry, v4 ? "customData" : "_customData"), v4 ? "requirements" : "_requirements");
    int n = 0;
    for (const JsonNode *r = json_at(list, 0); r; r = r->next) {
        if (r->type != JSON_STRING || api_has_capability(r->str))
            continue;
        size_t len = strlen(out);
        snprintf(out + len, cap - len, "%s%s", n++ ? ", " : "", r->str);
    }
    return n;
}

// Streaming scan of a beatmap file (v2, v3 or v4) for notes and bombs, and arc/chain heads, outside the 4x3 grid.
// A JSON tree of a big Noodle map needs tens of MB, more than the plugin heap has, so this reads the text once and
// only looks at the members of objects directly inside the root's note arrays.
typedef struct {
    const char *p, *end;
} Scan;

static void scan_ws(Scan *s)
{
    while (s->p < s->end && (*s->p == ' ' || *s->p == '\t' || *s->p == '\n' || *s->p == '\r'))
        s->p++;
}

// Skips a string at s->p (on its opening quote), copying up to cap-1 bytes of it (escapes kept raw) into out.
static int scan_string(Scan *s, char *out, size_t cap)
{
    size_t n = 0;
    s->p++;
    while (s->p < s->end && *s->p != '"') {
        if (*s->p == '\\' && s->p + 1 < s->end)
            s->p++;
        if (n + 1 < cap)
            out[n++] = *s->p;
        s->p++;
    }
    if (cap)
        out[n] = 0;
    if (s->p >= s->end)
        return -1;
    s->p++;
    return 0;
}

static int is_note_array(const char *key)
{
    static const char *keys[] = {"_notes", "colorNotes", "bombNotes", "sliders", "burstSliders",
                                 "colorNotesData", "bombNotesData", "arcsData", "chainsData"};
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
        if (strcmp(key, keys[i]) == 0)
            return 1;
    return 0;
}

static int scan_off_grid(const char *text, size_t len)
{
    Scan s = {text, text + len};
    if (len >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF)
        s.p += 3;
    char stack[64];      // '{' or '[' per open container
    int depth = 0, in_notes = 0, count = 0, has_x = 0, has_y = 0;
    double x = 0, y = 0;
    char key[32] = "", root_key[32] = "";
    while (1) {
        scan_ws(&s);
        if (s.p >= s.end)
            return depth == 0 ? count : -1;
        char c = *s.p;
        if (c == '{' || c == '[') {
            if (depth >= (int)sizeof(stack))
                return -1;
            if (depth == 1 && c == '[')
                in_notes = is_note_array(root_key);
            if (depth == 2 && c == '{')
                has_x = has_y = 0;
            stack[depth++] = c;
            key[0] = 0;
            s.p++;
        } else if (c == '}' || c == ']') {
            if (depth == 0)
                return -1;
            depth--;
            if (depth == 2 && c == '}' && in_notes && has_x && has_y && (x < 0 || x > 3 || y < 0 || y > 2))
                count++;
            if (depth == 1)
                in_notes = 0;
            s.p++;
        } else if (c == ',' || c == ':') {
            s.p++;
        } else if (c == '"') {
            char str[32];
            if (scan_string(&s, str, sizeof(str)) != 0)
                return -1;
            scan_ws(&s);
            if (s.p < s.end && *s.p == ':' && depth > 0 && stack[depth - 1] == '{') {
                snprintf(key, sizeof(key), "%s", str);
                if (depth == 1)
                    snprintf(root_key, sizeof(root_key), "%s", str);
            }
        } else {
            char *after;
            double v = strtod(s.p, &after);
            if (after == s.p) {               // true, false, null
                while (s.p < s.end && *s.p >= 'a' && *s.p <= 'z')
                    s.p++;
                if (after == s.p)
                    return -1;
                continue;
            }
            if (after > s.end)
                return -1;
            s.p = after;
            if (depth == 3 && in_notes) {
                if (!strcmp(key, "_lineIndex") || !strcmp(key, "x"))
                    x = v, has_x = 1;
                else if (!strcmp(key, "_lineLayer") || !strcmp(key, "y"))
                    y = v, has_y = 1;
            }
        }
    }
}

// --- Cache of scan results, by path, size and mtime -----------------------------------------------------------

#define SCAN_CACHE 64

typedef struct {
    char path[600];
    long size;
    long long mtime;
    int count;
} ScanEntry;

static OrbisPthreadMutex g_scan_lock;
static ScanEntry g_scans[SCAN_CACHE];
static int g_scan_next;

void playcheck_init(void) { scePthreadMutexInit(&g_scan_lock, NULL, "custommaps_playcheck"); }

// Off-grid notes in a beatmap file, or -1 if it can't be read or parsed.
static int beatmap_off_grid(const char *path)
{
    long size;
    long long mtime;
    if (fs_stat(path, &size, &mtime) != 0)
        return -1;
    int count = -2;
    scePthreadMutexLock(&g_scan_lock);
    for (int i = 0; i < SCAN_CACHE && count == -2; i++)
        if (g_scans[i].path[0] && g_scans[i].size == size && g_scans[i].mtime == mtime && !strcmp(g_scans[i].path, path))
            count = g_scans[i].count;
    scePthreadMutexUnlock(&g_scan_lock);
    if (count != -2)
        return count;

    char *text = NULL;
    size_t len = 0;
    uint64_t t0 = sceKernelGetProcessTime();
    if (fs_read_file(path, &text, &len) != 0)
        return -1;
    count = scan_off_grid(text, len);
    free(text);
    if (count != 0)
        LOG("levels: %s: %d notes off the grid (%u ms)", path, count, (unsigned)((sceKernelGetProcessTime() - t0) / 1000));
    if (count >= 0 && strlen(path) < sizeof(g_scans[0].path)) {
        scePthreadMutexLock(&g_scan_lock);
        ScanEntry *e = &g_scans[g_scan_next];
        g_scan_next = (g_scan_next + 1) % SCAN_CACHE;
        snprintf(e->path, sizeof(e->path), "%s", path);
        e->size = size;
        e->mtime = mtime;
        e->count = count;
        scePthreadMutexUnlock(&g_scan_lock);
    }
    return count;
}

// --- The check ------------------------------------------------------------------------------------------------

int playcheck_run(const char *folder, const char *info, const char *characteristic, int difficulty, PlayCheck *out)
{
    memset(out, 0, sizeof(*out));
    if (!folder || !info || !characteristic)
        return -1;
    Json json;
    memset(&json, 0, sizeof(json));
    const JsonNode *root = json_parse(&json, info, strlen(info));
    const char *version = root ? json_get_str(root, "_version") : NULL;
    if (!version || !version[0])
        version = root ? json_get_str(root, "version") : NULL;
    int v4 = version && atoi(version) >= 4;
    const JsonNode *entry = find_difficulty(root, v4, characteristic, difficulty);
    if (entry) {
        out->n_missing = missing_requirements(entry, v4, out->missing, sizeof(out->missing));
        const char *name = json_get_str(entry, v4 ? "beatmapDataFilename" : "_beatmapFilename");
        snprintf(out->file, sizeof(out->file), "%s", name ? name : "");
    }
    json_free(&json);
    if (!entry)
        return -1;

    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", folder, out->file);
    out->file_missing = !out->file[0] || !fs_is_file(path);
    if (g_off_grid_check && !out->file_missing)
        out->off_grid = beatmap_off_grid(path);
    return 0;
}

// --- custommaps_can_play (custommaps.h) -----------------------------------------------------------------------

static int read_info(const char *folder, char **text)
{
    char path[1024];
    size_t len;
    snprintf(path, sizeof(path), "%s/Info.dat", folder);
    if (fs_read_file(path, text, &len) == 0)
        return 0;
    snprintf(path, sizeof(path), "%s/info.dat", folder);
    return fs_read_file(path, text, &len);
}

int custommaps_can_play(const char *level_id, const char *characteristic, int difficulty, char *reason, size_t cap)
{
    char folder[1024], why[400] = "";
    char *info = NULL;
    PlayCheck c;
    int rc;
    if (!level_id || !characteristic || custommaps_level_folder(level_id, folder, sizeof(folder)) != 0) {
        snprintf(why, sizeof(why), "not a custom level in the library");
        rc = -1;
    } else if (read_info(folder, &info) != 0) {
        snprintf(why, sizeof(why), "Info.dat can't be read");
        rc = -1;
    } else if (playcheck_run(folder, info, characteristic, difficulty, &c) != 0) {
        snprintf(why, sizeof(why), "no %s %s difficulty", characteristic,
                 difficulty >= 0 && difficulty <= 4 ? k_difficulty_names[difficulty] : "(invalid)");
        rc = -1;
    } else if (c.file_missing) {
        snprintf(why, sizeof(why), "beatmap file %s is missing", c.file);
        rc = 0;
    } else if (c.off_grid > 0) {
        snprintf(why, sizeof(why), "%d notes off the grid", c.off_grid);
        rc = 0;
    } else if (c.n_missing) {
        snprintf(why, sizeof(why), "requires %s", c.missing);
        rc = 0;
    } else {
        rc = 1;
    }
    free(info);
    if (reason && cap)
        snprintf(reason, cap, "%s", why);
    return rc;
}
