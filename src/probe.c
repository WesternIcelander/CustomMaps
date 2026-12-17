// Step 2 runtime checks (docs/ps4-custom-levels.md, "Verified on the console"). Log only: every hook calls the
// original and changes nothing in the game. Always on: settings, characteristics, environments, category control.
// With PROBES=1 (make): System.IO, Info.dat parsing and media loading on the test maps.

#include "probe.h"

#include <stdio.h>
#include <string.h>

#include <orbis/libkernel.h>

#include "bridge/hook.h"
#include "bridge/il2cpp_bridge.h"
#include "game.h"
#include "log.h"
#include "library.h"

// Test maps (PLAN.md decision 1) the probes read. Folder names with spaces, parentheses and non-ASCII.
#define PROBE_V2_DIR "340c2 (Accelerate - Phøenix)"   // Info.dat 2.1.0
#define PROBE_V2B_DIR "1021b (Art Of The Devil - nitronik.exe)" // Info.dat 2.0.0, ASCII name
#define PROBE_V4_DIR "443f3 (15 Minutes - Lekrkoekj)" // Info.dat 4.0.1

static char g_err[1024];

static const MethodInfo *find_m(const char *ns, const char *klass, const char *method, int argc)
{
    return bridge_find_method(NULL, ns, klass, method, argc);
}

static const MethodInfo *obj_method(void *obj, const char *name, int argc)
{
    Il2CppClass *k = bridge_object_class(obj);
    const MethodInfo *m = k ? il2cpp.class_get_method_from_name(k, name, argc) : NULL;
    if (!m)
        LOG("probe: %s has no %s/%d", k ? il2cpp.class_get_name(k) : "(null)", name, argc);
    return m;
}

// Calls and logs an exception, if any. `what` names the call in the log.
static Il2CppObject *call(const char *what, const MethodInfo *m, void *obj, void **params)
{
    Il2CppObject *r = bridge_invoke(m, obj, params, g_err, sizeof(g_err));
    if (g_err[0])
        LOG("probe: %s threw: %.400s", what, g_err);
    return r;
}

static char *obj_to_string(void *obj, char *out, size_t cap)
{
    out[0] = 0;
    if (!obj) {
        snprintf(out, cap, "null");
        return out;
    }
    Il2CppString *s = (Il2CppString *)call("ToString", obj_method(obj, "ToString", 0), obj, NULL);
    return bridge_string_utf8(s, out, cap);
}

static Il2CppString *str(const char *utf8) { return il2cpp.string_new(utf8); }

static char *field_str(void *obj, int off, char *out, size_t cap)
{
    return bridge_string_utf8(obj ? *(Il2CppString **)((uint8_t *)obj + off) : NULL, out, cap);
}

// IReadOnlyList<T> / List<T> / T[]: count and item.
static int list_count(void *list)
{
    if (!list)
        return -1;
    const char *cn = il2cpp.class_get_name(bridge_object_class(list));
    if (cn && strchr(cn, '['))
        return (int)il2cpp.array_length((Il2CppArray *)list);
    Il2CppObject *r = call("get_Count", obj_method(list, "get_Count", 0), list, NULL);
    return r ? *(int32_t *)il2cpp.object_unbox(r) : -1;
}

static void *list_item(void *list, int i)
{
    const char *cn = il2cpp.class_get_name(bridge_object_class(list));
    if (cn && strchr(cn, '['))
        return bridge_array_data((Il2CppArray *)list)[i];
    int32_t idx = i;
    void *args[1] = {&idx};
    return call("get_Item", obj_method(list, "get_Item", 1), list, args);
}

// --- Settings flags and characteristics: BeatmapCharacteristicCollection(collectionSO, appStaticSettings) ----

typedef void (*ctor2_fn)(void *self, void *a, void *b, const MethodInfo *mi);
static ctor2_fn orig_char_ctor;

static void log_characteristics(const char *title, void *list)
{
    int n = list_count(list);
    LOG("probe: %s: %d", title, n);
    for (int i = 0; i < n; i++) {
        void *c = list_item(list, i);
        char name[64];
        if (!c)
            continue;
        LOG("probe:   %s (containsRotationEvents=%d, requires360Movement=%d)", field_str(c, 0x30, name, sizeof(name)),
            *((uint8_t *)c + 0x44), *((uint8_t *)c + 0x45));
    }
}

static void hook_char_ctor(void *self, void *collection_so, void *app_static, const MethodInfo *mi)
{
    orig_char_ctor(self, collection_so, app_static, mi);
    if (app_static)
        LOG("probe: AppStaticSettingsSO: requirePrivacyPolicy=%d enable360DegreeLevels=%d enableCustomLevels=%d",
            *((uint8_t *)app_static + 0x18), *((uint8_t *)app_static + 0x19), *((uint8_t *)app_static + 0x1A));
    log_characteristics("characteristics", *(void **)((uint8_t *)self + 0x18));
    log_characteristics("disabled characteristics", *(void **)((uint8_t *)self + 0x20));
}

// --- Environments: EnvironmentsListModel(IEnumerable<EnvironmentInfoSO>) ----------------------------------

typedef void (*ctor1_fn)(void *self, void *a, const MethodInfo *mi);
static ctor1_fn orig_env_ctor;

static void hook_env_ctor(void *self, void *infos, const MethodInfo *mi)
{
    orig_env_ctor(self, infos, mi);
    Il2CppArray *arr = *(Il2CppArray **)((uint8_t *)self + 0x10);
    int n = arr ? (int)il2cpp.array_length(arr) : -1;
    char line[480];
    size_t len = 0;
    line[0] = 0;
    LOG("probe: environments: %d", n);
    for (int i = 0; i < n; i++) {
        char name[64];
        field_str(bridge_array_data(arr)[i], 0x30, name, sizeof(name));
        if (len + strlen(name) + 2 > sizeof(line) - 1) {
            LOG("probe:   %s", line);
            len = 0;
            line[0] = 0;
        }
        len += snprintf(line + len, sizeof(line) - len, "%s%s", len ? ", " : "", name);
    }
    if (len)
        LOG("probe:   %s", line);
}

typedef void (*method0_fn)(void *self, const MethodInfo *mi);

// --- Category control: SelectLevelCategoryViewController.Setup(selected, enabled[]) ------------------------

typedef void (*setup_fn)(void *self, int32_t selected, Il2CppArray *enabled, const MethodInfo *mi);
static setup_fn orig_category_setup;

static const char *category_name(int32_t c)
{
    static const char *names[] = {"None", "MusicPacks", "CustomSongs", "Favorites", "All"};
    return c >= 0 && c < 5 ? names[c] : "?";
}

static void hook_category_setup(void *self, int32_t selected, Il2CppArray *enabled, const MethodInfo *mi)
{
    LOG("probe: SelectLevelCategoryViewController.Setup(selected=%s)", category_name(selected));
    if (enabled)
        for (uintptr_t i = 0; i < il2cpp.array_length(enabled); i++)
            LOG("probe:   enabled: %s", category_name(((int32_t *)bridge_array_data(enabled))[i]));
    Il2CppArray *all = *(Il2CppArray **)((uint8_t *)self + 0x78);
    if (all)
        for (uintptr_t i = 0; i < il2cpp.array_length(all); i++) {
            void *info = bridge_array_data(all)[i];
            char key[64];
            LOG("probe:   _allLevelCategoryInfos[%lu]: %s key=%s icon=%p", (unsigned long)i,
                category_name(info ? *(int32_t *)((uint8_t *)info + 0x10) : -1), field_str(info, 0x18, key, sizeof(key)),
                info ? *(void **)((uint8_t *)info + 0x20) : NULL);
        }
    orig_category_setup(self, selected, enabled, mi);
}

// --- System.IO, Info.dat parsing, media: once, after BeatmapLevelsModel.LoadAllBeatmapLevelPacks ----------

typedef struct {
    const char *what;
    uint32_t task; // GC handle
    int kind;      // 0 = audio clip, 1 = sprite
    uint64_t started_us;
    int done;
} PendingTask;

static PendingTask g_tasks[6];
static int g_task_count;
static volatile int g_tasks_pending;

static void start_task(const char *what, Il2CppObject *task, int kind)
{
    if (!task || g_task_count >= 6)
        return;
    PendingTask *t = &g_tasks[g_task_count++];
    t->what = what;
    t->task = il2cpp.gchandle_new(task, false);
    t->kind = kind;
    t->started_us = sceKernelGetProcessTime();
    t->done = 0;
    g_tasks_pending = 1;
    LOG("probe: %s: started", what);
}

static Il2CppString *read_all_text(const char *path)
{
    void *args[1] = {str(path)};
    Il2CppString *s = (Il2CppString *)call("File.ReadAllText", find_m("System.IO", "File", "ReadAllText", 1), NULL, args);
    LOG("probe: File.ReadAllText(%s): %d chars", path, s ? il2cpp.string_length(s) : -1);
    return s;
}

static void probe_io(void)
{
    char path[512], buf[256];
    void *args[3];

    // File.Exists on a non-ASCII path.
    snprintf(path, sizeof(path), "%s/%s/Info.dat", CM_LEVELS_DIR, PROBE_V2_DIR);
    args[0] = str(path);
    Il2CppObject *r = call("File.Exists", find_m("System.IO", "File", "Exists", 1), NULL, args);
    LOG("probe: File.Exists(%s) = %d", path, r ? *(uint8_t *)il2cpp.object_unbox(r) : -1);

    // DirectoryInfo.GetDirectories (Directory.GetDirectories is stripped).
    Il2CppClass *di_class = bridge_find_class(NULL, "System.IO", "DirectoryInfo");
    if (di_class) {
        Il2CppObject *di = il2cpp.object_new(di_class);
        args[0] = str(CM_LEVELS_DIR);
        call("DirectoryInfo..ctor", il2cpp.class_get_method_from_name(di_class, ".ctor", 1), di, args);
        Il2CppArray *dirs = (Il2CppArray *)call("DirectoryInfo.GetDirectories",
                                                il2cpp.class_get_method_from_name(di_class, "GetDirectories", 0), di, NULL);
        int n = dirs ? (int)il2cpp.array_length(dirs) : -1;
        LOG("probe: DirectoryInfo(%s).GetDirectories(): %d", CM_LEVELS_DIR, n);
        for (int i = 0; i < n; i++) {
            void *d = bridge_array_data(dirs)[i];
            Il2CppString *name = (Il2CppString *)call("get_Name", obj_method(d, "get_Name", 0), d, NULL);
            LOG("probe:   %s", bridge_string_utf8(name, buf, sizeof(buf)));
        }
    }
}

static void probe_v2_info(const char *dir, char *song_file, char *cover_file, size_t cap)
{
    char path[512], buf[256], v[32];
    snprintf(path, sizeof(path), "%s/%s/Info.dat", CM_LEVELS_DIR, dir);
    Il2CppString *json = read_all_text(path);
    if (!json)
        return;
    void *args[1] = {json};
    Il2CppObject *ver = call("GetVersion", find_m("", "BeatmapSaveDataHelpers", "GetVersion", 1), NULL, args);
    LOG("probe: GetVersion = %s", obj_to_string(ver, v, sizeof(v)));
    void *sd = call("StandardLevelInfoSaveData.DeserializeFromJSONString",
                    find_m("", "StandardLevelInfoSaveData", "DeserializeFromJSONString", 1), NULL, args);
    if (!sd) {
        LOG("probe: v2 Info.dat: DeserializeFromJSONString returned null");
        return;
    }
    char sub[128], author[128], mapper[128], env[64];
    LOG("probe: v2 Info.dat: version=%s song='%s' sub='%s' author='%s' mapper='%s' bpm=%.2f env=%s",
        field_str(sd, 0x10, v, sizeof(v)), field_str(sd, 0x18, buf, sizeof(buf)), field_str(sd, 0x20, sub, sizeof(sub)),
        field_str(sd, 0x28, author, sizeof(author)), field_str(sd, 0x30, mapper, sizeof(mapper)),
        (double)*(float *)((uint8_t *)sd + 0x38), field_str(sd, 0x60, env, sizeof(env)));
    field_str(sd, 0x50, song_file, cap);
    field_str(sd, 0x58, cover_file, cap);
    Il2CppArray *sets = *(Il2CppArray **)((uint8_t *)sd + 0x80);
    int ns = sets ? (int)il2cpp.array_length(sets) : -1;
    for (int i = 0; i < ns; i++) {
        void *set = bridge_array_data(sets)[i];
        Il2CppArray *diffs = *(Il2CppArray **)((uint8_t *)set + 0x18);
        int nd = diffs ? (int)il2cpp.array_length(diffs) : -1;
        LOG("probe:   set %s: %d difficulties", field_str(set, 0x10, buf, sizeof(buf)), nd);
        for (int j = 0; j < nd; j++) {
            void *d = bridge_array_data(diffs)[j];
            char diff[32];
            LOG("probe:     %s -> %s", field_str(d, 0x10, diff, sizeof(diff)), field_str(d, 0x20, buf, sizeof(buf)));
        }
    }
    LOG("probe:   song=%s cover=%s", song_file, cover_file);
}

static void probe_v4_info(const char *dir)
{
    char path[512], buf[256], v[32];
    snprintf(path, sizeof(path), "%s/%s/Info.dat", CM_LEVELS_DIR, dir);
    Il2CppString *json = read_all_text(path);
    if (!json)
        return;
    void *args[3] = {json};
    Il2CppObject *ver = call("GetVersion", find_m("", "BeatmapSaveDataHelpers", "GetVersion", 1), NULL, args);
    LOG("probe: GetVersion = %s", obj_to_string(ver, v, sizeof(v)));

    Il2CppClass *sd_class = bridge_find_class(NULL, "BeatmapLevelSaveDataVersion4", "BeatmapLevelSaveData");
    Il2CppClass *settings_class = bridge_find_class(NULL, "BGLib.JsonExtension", "JsonSettings");
    void *settings = NULL;
    if (!sd_class || !settings_class || !bridge_static_field(settings_class, "readableWithDefault", &settings))
        return;
    args[1] = bridge_type_object(sd_class);
    args[2] = settings;
    void *sd = call("JsonConvert.DeserializeObject(string, Type, settings)",
                    bridge_find_method_rva(NULL, "Newtonsoft.Json", "JsonConvert", 0x020B4C60), NULL, args);
    if (!sd) {
        LOG("probe: v4 Info.dat: DeserializeObject returned null");
        return;
    }
    void *margs[1] = {sd};
    call("MigrateBeatmapLevelSaveData",
         find_m("BeatmapDataLoaderVersion4", "BeatmapLevelSaveDataUtils", "MigrateBeatmapLevelSaveData", 1), NULL, margs);
    char author[128], audio[64], cover[64];
    LOG("probe: v4 Info.dat: version=%s title='%s' author='%s' bpm=%.2f duration=%.1f audioData=%s cover=%s",
        field_str(sd, 0x10, v, sizeof(v)), field_str(sd, 0x18, buf, sizeof(buf)), field_str(sd, 0x28, author, sizeof(author)),
        (double)*(float *)((uint8_t *)sd + 0x48), (double)*(float *)((uint8_t *)sd + 0x38),
        field_str(sd, 0x40, audio, sizeof(audio)), field_str(sd, 0x60, cover, sizeof(cover)));
    Il2CppArray *diffs = *(Il2CppArray **)((uint8_t *)sd + 0x78);
    int nd = diffs ? (int)il2cpp.array_length(diffs) : -1;
    for (int j = 0; j < nd; j++) {
        void *d = bridge_array_data(diffs)[j];
        char ch[32], diff[32], light[64];
        LOG("probe:   %s %s -> %s, lightshow %s", field_str(d, 0x10, ch, sizeof(ch)), field_str(d, 0x18, diff, sizeof(diff)),
            field_str(d, 0x48, buf, sizeof(buf)), field_str(d, 0x40, light, sizeof(light)));
    }
}

// Absolute path -> file:///... with %-escapes (MediaAsyncLoader passes anything containing "://" through).
static void to_file_uri(const char *p, char *u, size_t cap)
{
    int n = snprintf(u, cap, "file://");
    for (const unsigned char *s = (const unsigned char *)p; *s && n < (int)cap - 4; s++) {
        if ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || strchr("/-_.~", *s))
            u[n++] = (char)*s;
        else
            n += snprintf(u + n, cap - n, "%%%02X", *s);
    }
    u[n] = 0;
}

static void probe_media(const char *dir, const char *song_file, const char *cover_file, int with_uri)
{
    Il2CppClass *k = bridge_find_class(NULL, "", "MediaAsyncLoader");
    if (!k)
        return;
    Il2CppObject *loader = il2cpp.object_new(k);
    call("MediaAsyncLoader..ctor", il2cpp.class_get_method_from_name(k, ".ctor", 0), loader, NULL);
    static char paths[8][600];
    static int next;
    void *args[2];
    uint64_t no_token = 0; // CancellationToken.None

    if (song_file[0]) {
        char *p = paths[next++ & 7];
        snprintf(p, 600, "%s/%s/%s", CM_LEVELS_DIR, dir, song_file);
        args[0] = str(p);
        start_task(p, call("LoadAudioClipFromFilePathAsync", il2cpp.class_get_method_from_name(k, "LoadAudioClipFromFilePathAsync", 1),
                           loader, args), 0);
        if (with_uri) {
            // Same file as a ready file:/// URI with %-escapes (MediaAsyncLoader passes paths with "://" through).
            char *u = paths[next++ & 7];
            to_file_uri(p, u, 600);
            args[0] = str(u);
            start_task(u, call("LoadAudioClipFromFilePathAsync(uri)",
                               il2cpp.class_get_method_from_name(k, "LoadAudioClipFromFilePathAsync", 1), loader, args), 0);
        }
    }
    if (cover_file[0]) {
        char *p = paths[next++ & 7];
        snprintf(p, 600, "%s/%s/%s", CM_LEVELS_DIR, dir, cover_file);
        args[0] = str(p);
        args[1] = &no_token;
        start_task(p, call("LoadSpriteAsync", il2cpp.class_get_method_from_name(k, "LoadSpriteAsync", 2), loader, args), 1);
        if (with_uri) {
            char *u = paths[next++ & 7];
            to_file_uri(p, u, 600);
            args[0] = str(u);
            start_task(u, call("LoadSpriteAsync(uri)", il2cpp.class_get_method_from_name(k, "LoadSpriteAsync", 2), loader, args), 1);
        }
    }
}

static method0_fn orig_load_all_packs;
static int g_probed;

__attribute__((unused)) static void hook_load_all_packs(void *self, const MethodInfo *mi)
{
    orig_load_all_packs(self, mi);
    if (g_probed++)
        return;
    LOG("probe: BeatmapLevelsModel.LoadAllBeatmapLevelPacks done, running I/O probes");
    probe_io();
    char song[128] = "", cover[128] = "";
    probe_v2_info(PROBE_V2B_DIR, song, cover, sizeof(song));
    probe_media(PROBE_V2B_DIR, song, cover, 0);
    song[0] = cover[0] = 0;
    probe_v2_info(PROBE_V2_DIR, song, cover, sizeof(song));
    probe_media(PROBE_V2_DIR, song, cover, 1);
    probe_v4_info(PROBE_V4_DIR);
}

// --- Per frame: PSVRDeviceManager.Tick, to collect the media tasks ------------------------------------------

static method0_fn orig_tick;

static void poll_task(PendingTask *t)
{
    Il2CppObject *task = il2cpp.gchandle_get_target(t->task);
    Il2CppObject *done = call("get_IsCompleted", obj_method(task, "get_IsCompleted", 0), task, NULL);
    uint64_t ms = (sceKernelGetProcessTime() - t->started_us) / 1000;
    if (!done || !*(uint8_t *)il2cpp.object_unbox(done)) {
        if (ms > 30000) {
            LOG("probe: %s: still not done after 30 s, giving up", t->what);
            t->done = 1;
        }
        return;
    }
    t->done = 1;
    char buf[400];
    Il2CppObject *exc = call("get_Exception", obj_method(task, "get_Exception", 0), task, NULL);
    if (exc) {
        LOG("probe: %s: faulted after %lu ms: %.300s", t->what, (unsigned long)ms, obj_to_string(exc, buf, sizeof(buf)));
        return;
    }
    Il2CppObject *res = call("get_Result", obj_method(task, "get_Result", 0), task, NULL);
    if (!res) {
        LOG("probe: %s: done after %lu ms, result null", t->what, (unsigned long)ms);
    } else if (t->kind == 0) {
        Il2CppObject *len = call("get_length", obj_method(res, "get_length", 0), res, NULL);
        Il2CppObject *freq = call("get_frequency", obj_method(res, "get_frequency", 0), res, NULL);
        Il2CppObject *ch = call("get_channels", obj_method(res, "get_channels", 0), res, NULL);
        Il2CppObject *st = call("get_loadState", obj_method(res, "get_loadState", 0), res, NULL);
        LOG("probe: %s: AudioClip after %lu ms: length=%.2f s, %d Hz, %d ch, loadState=%d", t->what, (unsigned long)ms,
            len ? (double)*(float *)il2cpp.object_unbox(len) : -1.0, freq ? *(int32_t *)il2cpp.object_unbox(freq) : -1,
            ch ? *(int32_t *)il2cpp.object_unbox(ch) : -1, st ? *(int32_t *)il2cpp.object_unbox(st) : -1);
    } else {
        Il2CppObject *tex = call("get_texture", obj_method(res, "get_texture", 0), res, NULL);
        Il2CppObject *w = tex ? call("get_width", obj_method(tex, "get_width", 0), tex, NULL) : NULL;
        Il2CppObject *h = tex ? call("get_height", obj_method(tex, "get_height", 0), tex, NULL) : NULL;
        LOG("probe: %s: Sprite after %lu ms: texture %dx%d", t->what, (unsigned long)ms,
            w ? *(int32_t *)il2cpp.object_unbox(w) : -1, h ? *(int32_t *)il2cpp.object_unbox(h) : -1);
    }
}

__attribute__((unused)) static void hook_tick(void *self, const MethodInfo *mi)
{
    orig_tick(self, mi);
    if (!g_tasks_pending)
        return;
    int left = 0;
    for (int i = 0; i < g_task_count; i++) {
        if (g_tasks[i].done)
            continue;
        poll_task(&g_tasks[i]);
        if (g_tasks[i].done)
            il2cpp.gchandle_free(g_tasks[i].task);
        else
            left++;
    }
    if (!left) {
        g_tasks_pending = 0;
        LOG("probe: all media probes finished");
    }
}

// ------------------------------------------------------------------------------------------------------------

// --- Song previews: SongPreviewPlayer.CrossfadeTo (private overload, every preview goes through it) ----------

typedef void (*crossfade_fn)(void *self, void *clip, float volume, float start, float duration, uint8_t is_default,
                             void *on_fade_out, const MethodInfo *mi);
static crossfade_fn orig_crossfade;

static void hook_crossfade(void *self, void *clip, float volume, float start, float duration, uint8_t is_default,
                           void *on_fade_out, const MethodInfo *mi)
{
    if (clip && !is_default) {
        Il2CppObject *len = call("get_length", obj_method(clip, "get_length", 0), clip, NULL);
        Il2CppObject *freq = call("get_frequency", obj_method(clip, "get_frequency", 0), clip, NULL);
        Il2CppObject *st = call("get_loadState", obj_method(clip, "get_loadState", 0), clip, NULL);
        LOG("probe: song preview: AudioClip length=%.2f s, %d Hz, loadState=%d, start=%.2f s, duration=%.2f s",
            len ? (double)*(float *)il2cpp.object_unbox(len) : -1.0, freq ? *(int32_t *)il2cpp.object_unbox(freq) : -1,
            st ? *(int32_t *)il2cpp.object_unbox(st) : -1, (double)start, (double)duration);
    }
    orig_crossfade(self, clip, volume, start, duration, is_default, on_fade_out, mi);
}

// --- Local scores: PlayerData stats for custom levels (step 9) ----------------------------------------------

#define RVA_PLAYER_DATA_GET_OR_CREATE_STATS 0x009C44B0u // PlayerData.GetOrCreatePlayerLevelStatsData(in BeatmapKey)
#define RVA_LEVEL_STATS_UPDATE_SCORE_DATA   0x009CB680u // PlayerLevelStatsData.UpdateScoreData(int, int, bool, Rank)

static void log_stats(const char *what, void *stats)
{
    char id[160];
    field_str(stats, 0x28, id, sizeof(id)); // _levelID
    if (strncmp(id, "custom_level_", 13) != 0)
        return;
    void *ch = *(void **)((uint8_t *)stats + 0x38);
    char ch_name[32] = "?";
    if (ch)
        field_str(ch, 0x30, ch_name, sizeof(ch_name)); // _serializedName
    LOG("probe: %s: %.53s %s/%d highScore=%d maxCombo=%d rank=%d valid=%d playCount=%d", what, id, ch_name,
        *(int32_t *)((uint8_t *)stats + 0x30), *(int32_t *)((uint8_t *)stats + 0x10), *(int32_t *)((uint8_t *)stats + 0x14),
        *(int32_t *)((uint8_t *)stats + 0x1C), *((uint8_t *)stats + 0x20), *(int32_t *)((uint8_t *)stats + 0x24));
}

typedef void *(*get_stats_fn)(void *self, void *beatmap_key, const MethodInfo *mi);
static get_stats_fn orig_get_stats;
static void *g_last_stats;
static int32_t g_last_plays = -1, g_last_score = -1;

static void *hook_get_stats(void *self, void *beatmap_key, const MethodInfo *mi)
{
    void *stats = orig_get_stats(self, beatmap_key, mi);
    if (stats) {
        int32_t plays = *(int32_t *)((uint8_t *)stats + 0x24), score = *(int32_t *)((uint8_t *)stats + 0x10);
        if (stats != g_last_stats || plays != g_last_plays || score != g_last_score) { // the UI asks often
            g_last_stats = stats, g_last_plays = plays, g_last_score = score;
            log_stats("stats", stats);
        }
    }
    return stats;
}

typedef void (*update_score_fn)(void *self, int32_t score, int32_t max_combo, uint8_t full_combo, int32_t rank,
                                const MethodInfo *mi);
static update_score_fn orig_update_score;

static void hook_update_score(void *self, int32_t score, int32_t max_combo, uint8_t full_combo, int32_t rank,
                              const MethodInfo *mi)
{
    orig_update_score(self, score, max_combo, full_combo, rank, mi);
    if (self) {
        LOG("probe: UpdateScoreData(score=%d, maxCombo=%d, fullCombo=%d, rank=%d)", score, max_combo, full_combo, rank);
        log_stats("stats after UpdateScoreData", self);
    }
}

static int hook_rva(const char *name, uint32_t rva, void *replacement, void **orig)
{
    return hook_install(name, il2cpp_module.base + rva, replacement, orig) ? 0 : 1;
}

__attribute__((unused)) static int hook_named(const char *ns, const char *klass, const char *method, int argc, void *replacement, void **orig)
{
    uintptr_t addr = bridge_method_addr(NULL, ns, klass, method, argc);
    if (!addr)
        return 1;
    char name[128];
    snprintf(name, sizeof(name), "%s::%s", klass, method);
    return hook_install(name, addr, replacement, orig) ? 0 : 1;
}

int probe_install_hooks(void)
{
    int failed = 0;
    // Constructors and the overloaded Setup are hooked by their 2.04 address (name lookup is ambiguous for .ctor
    // only in principle; check_game_methods() verifies the module matches the dump).
    failed += hook_rva("BeatmapCharacteristicCollection..ctor", RVA_CHARACTERISTIC_COLLECTION_CTOR, (void *)hook_char_ctor,
                       (void **)&orig_char_ctor);
    failed += hook_rva("EnvironmentsListModel..ctor", RVA_ENVIRONMENTS_LIST_MODEL_CTOR, (void *)hook_env_ctor,
                       (void **)&orig_env_ctor);
    failed += hook_rva("SelectLevelCategoryViewController.Setup", RVA_SELECT_LEVEL_CATEGORY_SETUP, (void *)hook_category_setup,
                       (void **)&orig_category_setup);
    failed += hook_rva("SongPreviewPlayer.CrossfadeTo", RVA_SONG_PREVIEW_CROSSFADE_TO, (void *)hook_crossfade,
                       (void **)&orig_crossfade);
    failed += hook_rva("PlayerData.GetOrCreatePlayerLevelStatsData", RVA_PLAYER_DATA_GET_OR_CREATE_STATS,
                       (void *)hook_get_stats, (void **)&orig_get_stats);
    failed += hook_rva("PlayerLevelStatsData.UpdateScoreData", RVA_LEVEL_STATS_UPDATE_SCORE_DATA, (void *)hook_update_score,
                       (void **)&orig_update_score);
#if CM_PROBES
    failed += hook_named("", "BeatmapLevelsModel", "LoadAllBeatmapLevelPacks", 0, (void *)hook_load_all_packs,
                         (void **)&orig_load_all_packs);
    failed += hook_rva("PSVRDeviceManager.Tick", RVA_PSVR_DEVICE_MANAGER_TICK, (void *)hook_tick, (void **)&orig_tick);
#endif
    LOG("probe hooks installed, %d failed", failed);
    return failed;
}
