// The custom level loader's game hooks (H1-H6 in docs/ps4-custom-levels.md), and building the levels: the part of
// PC's CustomLevelLoader (CreateBeatmapLevelFromV3/V4, CreateEnvironmentName) the PS4 build lost, in C.
//
// Managed objects are made with il2cpp_object_new + the game's own constructor through il2cpp_runtime_invoke, which
// takes value-type arguments by pointer, so the long constructors need no hand-written calling convention.
// GC: everything is built on the game's main thread, whose stack and registers the collector scans. The pack, which
// only C holds on to, is rooted with a GC handle; so are a few objects while a level is built.

#include "levels.h"
#include "memlog.h"
#include "covers.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <orbis/libkernel.h>

#include "api.h"
#include "bridge/hook.h"
#include "bridge/il2cpp_bridge.h"
#include "characteristic_icons.h"
#include "fsys.h"
#include "custommaps.h"
#include "json.h"
#include "library.h"
#include "log.h"

#define PACK_ID   "custom_levelpack_CustomLevels" // SongCore's id for the CustomLevels folder
#define PACK_NAME "Custom Levels"

#define DEFAULT_ENVIRONMENT                "DefaultEnvironment"
#define DEFAULT_ALL_DIRECTIONS_ENVIRONMENT "GlassDesertEnvironment"

// How long H2 (game startup) waits for the library scan. A scan that takes longer (the first one over a big library
// hashes every difficulty file; later ones use the hash cache) gets its pack added when Solo opens (H3).
#define LIBRARY_WAIT_MS 3000

typedef void (*method0_fn)(void *self, const MethodInfo *mi);
typedef void (*method1_fn)(void *self, void *a, const MethodInfo *mi);
typedef void (*method2_fn)(void *self, void *a, void *b, const MethodInfo *mi);
typedef void (*method3i_fn)(void *self, void *a, void *b, int32_t c, const MethodInfo *mi);

#define AT(obj, off, type) (*(type *)((uint8_t *)(obj) + (off)))

// --- Managed helpers -----------------------------------------------------------------------------------------

static char g_err[1024];

static Il2CppObject *call(const char *what, const MethodInfo *m, void *obj, void **params)
{
    if (!m) {
        snprintf(g_err, sizeof(g_err), "method not found");
        LOG("levels: %s: method not found", what);
        return NULL;
    }
    Il2CppObject *r = bridge_invoke(m, obj, params, g_err, sizeof(g_err));
    if (g_err[0])
        LOG("levels: %s threw: %.500s", what, g_err);
    return r;
}

static const MethodInfo *method_of(Il2CppClass *k, const char *name, int argc)
{
    const MethodInfo *m = k ? il2cpp.class_get_method_from_name(k, name, argc) : NULL;
    if (!m)
        LOG("levels: %s has no %s/%d", k ? il2cpp.class_get_name(k) : "(null class)", name, argc);
    return m;
}

// new T(args...) through the constructor with `argc` parameters. NULL if it threw.
static void *new_object(Il2CppClass *k, int argc, void **args)
{
    if (!k)
        return NULL;
    void *o = il2cpp.object_new(k);
    char what[96];
    snprintf(what, sizeof(what), "%s..ctor", il2cpp.class_get_name(k));
    call(what, method_of(k, ".ctor", argc), o, args);
    return g_err[0] ? NULL : o;
}

static void set_ref(void *obj, int off, void *value)
{
    void **field = (void **)((uint8_t *)obj + off);
    if (il2cpp.gc_wbarrier_set_field)
        il2cpp.gc_wbarrier_set_field(obj, field, value);
    else
        *field = value;
}

static Il2CppString *str(const char *utf8) { return il2cpp.string_new(utf8); }

static char *utf8(Il2CppString *s, char *out, size_t cap) { return bridge_string_utf8(s, out, cap); }

static int array_len(void *a) { return a ? (int)il2cpp.array_length((Il2CppArray *)a) : 0; }

static void *array_at(void *a, int i) { return bridge_array_data((Il2CppArray *)a)[i]; }

static int same_string(Il2CppString *a, Il2CppString *b)
{
    int n = il2cpp.string_length(a);
    return n == il2cpp.string_length(b) && memcmp(il2cpp.string_chars(a), il2cpp.string_chars(b), (size_t)n * 2) == 0;
}

// GC roots for the level being built.
static uint32_t g_tmp_roots[16];
static int g_tmp_count;

static void *keep(void *obj)
{
    if (obj && g_tmp_count < (int)(sizeof(g_tmp_roots) / sizeof(g_tmp_roots[0])))
        g_tmp_roots[g_tmp_count++] = il2cpp.gchandle_new(obj, false);
    return obj;
}

static void release_kept(void)
{
    while (g_tmp_count)
        il2cpp.gchandle_free(g_tmp_roots[--g_tmp_count]);
}

// --- Game instances, captured from their constructors ---------------------------------------------------------

static void *g_characteristics; // BeatmapCharacteristicCollection
static void *g_environments;    // EnvironmentsListModel
static void *g_sprite_loader;   // SpriteAsyncLoader (cover images)
static void *g_audio_loader;    // AudioClipAsyncLoader (preview audio), from BeatmapLevelsModel's level loader

// --- Lawless and Lightshow (decision 9): characteristics PC's SongCore registers, which the game doesn't have --------

typedef struct {
    const char *serialized_name, *name, *description, *name_key, *description_key;
    const unsigned char *icon_png;
    size_t icon_len;
    int sorting_order;
    void *so; // the BeatmapCharacteristicSO, made once
} ExtraCharacteristic;

static ExtraCharacteristic g_extra[] = {
    {"Lawless", "Lawless", "Lawless - Anything Goes", "CUSTOMMAPS_LAWLESS", "CUSTOMMAPS_LAWLESS_HINT",
     k_lawless_icon_png, sizeof(k_lawless_icon_png), 101, NULL},
    {"Lightshow", "Lightshow", "Lightshow", "CUSTOMMAPS_LIGHTSHOW", "CUSTOMMAPS_LIGHTSHOW_HINT",
     k_lightshow_icon_png, sizeof(k_lightshow_icon_png), 100, NULL},
};
#define N_EXTRA ((int)(sizeof(g_extra) / sizeof(g_extra[0])))

#define HIDE_DONT_UNLOAD_UNUSED_ASSET 32 // HideFlags: Resources.UnloadUnusedAssets must not destroy what only C holds

// Methods with several overloads of the same arity are looked up by RVA (CUSA12878 2.04).
#define RVA_SCRIPTABLE_OBJECT_CREATE_INSTANCE 0x02E66570u // ScriptableObject.CreateInstance(Type)
#define RVA_TEXTURE2D_CTOR                    0x02E3DD20u // Texture2D(int, int)
#define RVA_SPRITE_CREATE                     0x02E7E020u // Sprite.Create(Texture2D, Rect, Vector2)
#define RVA_OBJECT_SET_HIDE_FLAGS             0x02E6B2B0u // Object.hideFlags set

static void dont_unload(void *unity_object)
{
    static const MethodInfo *set_hide_flags;
    if (!set_hide_flags)
        set_hide_flags = bridge_find_method_rva(NULL, "UnityEngine", "Object", RVA_OBJECT_SET_HIDE_FLAGS);
    int32_t flags = HIDE_DONT_UNLOAD_UNUSED_ASSET;
    void *args[1] = {&flags};
    if (unity_object)
        call("Object.hideFlags", set_hide_flags, unity_object, args);
}

// A Sprite from PNG bytes: Texture2D + ImageConversion.LoadImage + Sprite.Create, as PC mods do.
static void *sprite_from_png(const unsigned char *png, size_t len)
{
    Il2CppClass *tex_k = bridge_find_class(NULL, "UnityEngine", "Texture2D");
    void *tex = tex_k ? il2cpp.object_new(tex_k) : NULL;
    int32_t w = 2, h = 2;
    void *ctor_args[2] = {&w, &h};
    if (!tex || (call("Texture2D..ctor", bridge_find_method_rva(NULL, "UnityEngine", "Texture2D", RVA_TEXTURE2D_CTOR),
                      tex, ctor_args), g_err[0]))
        return NULL;
    uint32_t root = il2cpp.gchandle_new(tex, false);
    Il2CppArray *bytes = il2cpp.array_new(bridge_find_class(NULL, "System", "Byte"), (uintptr_t)len);
    memcpy(bridge_array_data(bytes), png, len);
    void *load_args[2] = {tex, bytes};
    Il2CppObject *ok = call("ImageConversion.LoadImage",
                            bridge_find_method(NULL, "UnityEngine", "ImageConversion", "LoadImage", 2), NULL, load_args);
    void *sprite = NULL;
    if (ok && *(uint8_t *)il2cpp.object_unbox(ok)) {
        int32_t tw = 0, th = 0;
        Il2CppObject *bw = call("Texture.width", bridge_find_method(NULL, "UnityEngine", "Texture", "get_width", 0), tex, NULL);
        Il2CppObject *bh = call("Texture.height", bridge_find_method(NULL, "UnityEngine", "Texture", "get_height", 0), tex, NULL);
        if (bw && bh) {
            tw = *(int32_t *)il2cpp.object_unbox(bw);
            th = *(int32_t *)il2cpp.object_unbox(bh);
        }
        struct { float x, y, w, h; } rect = {0, 0, (float)tw, (float)th};
        struct { float x, y; } pivot = {0.5f, 0.5f};
        void *sprite_args[3] = {tex, &rect, &pivot};
        sprite = call("Sprite.Create", bridge_find_method_rva(NULL, "UnityEngine", "Sprite", RVA_SPRITE_CREATE), NULL,
                      sprite_args);
        dont_unload(tex);
        dont_unload(sprite);
    }
    il2cpp.gchandle_free(root);
    return sprite;
}

// The names and hints of our characteristics: LocalizationModel.TryGet (behind Localization.Get and GetOrKey) answers
// our keys itself. The game's string table (LocalizationImporter.languageStrings) is filled after the characteristics
// are made, so it can't simply be added to there.
typedef bool (*try_get_fn)(void *self, Il2CppString *key, int32_t language, Il2CppString **value, const MethodInfo *mi);
static try_get_fn orig_localization_try_get;

static const char *extra_text(Il2CppString *key)
{
    static const char prefix[] = "CUSTOMMAPS_";
    if (!key || il2cpp.string_length(key) < (int)sizeof(prefix) - 1 || il2cpp.string_chars(key)[0] != 'C')
        return NULL;
    char k[64];
    utf8(key, k, sizeof(k));
    for (int i = 0; i < N_EXTRA; i++) {
        if (strcmp(k, g_extra[i].name_key) == 0)
            return g_extra[i].name;
        if (strcmp(k, g_extra[i].description_key) == 0)
            return g_extra[i].description;
    }
    return NULL;
}

static bool hook_localization_try_get(void *self, Il2CppString *key, int32_t language, Il2CppString **value,
                                      const MethodInfo *mi)
{
    const char *text = extra_text(key);
    if (!text)
        return orig_localization_try_get(self, key, language, value, mi);
    if (value)
        *value = str(text);
    return true;
}

static void *make_characteristic(ExtraCharacteristic *e)
{
    Il2CppClass *k = bridge_find_class(NULL, "", "BeatmapCharacteristicSO");
    void *args[1] = {k ? il2cpp.type_get_object(il2cpp.class_get_type(k)) : NULL};
    void *so = args[0] ? call("ScriptableObject.CreateInstance",
                              bridge_find_method_rva(NULL, "UnityEngine", "ScriptableObject",
                                                     RVA_SCRIPTABLE_OBJECT_CREATE_INSTANCE), NULL, args)
                       : NULL;
    if (!so)
        return NULL;
    il2cpp.gchandle_new(so, false); // for good: the game keeps it in its collections
    dont_unload(so);
    set_ref(so, 0x18, sprite_from_png(e->icon_png, e->icon_len)); // _icon
    set_ref(so, 0x20, str(e->description_key));                    // _descriptionLocalizationKey
    set_ref(so, 0x28, str(e->name_key));                           // _characteristicNameLocalizationKey
    set_ref(so, 0x30, str(e->serialized_name));                    // _serializedName
    set_ref(so, 0x38, str(e->serialized_name));                    // _compoundIdPartName
    AT(so, 0x40, int32_t) = e->sorting_order;                     // _sortingOrder
    AT(so, 0x44, uint8_t) = 0;                                     // _containsRotationEvents
    AT(so, 0x45, uint8_t) = 0;                                     // _requires360Movement
    AT(so, 0x48, int32_t) = 2;                                     // _numberOfColors
    LOG("levels: characteristic %s made (icon %s)", e->serialized_name, AT(so, 0x18, void *) ? "ok" : "missing");
    return so;
}

// After the collection is built from BeatmapCharacteristicCollectionSO: add ours to its name dictionary (+0x10) and
// its list (+0x18, a List<BeatmapCharacteristicSO>), so GetBeatmapCharacteristicBySerializedName finds them when
// PlayerData and the levels are loaded.
static void add_extra_characteristics(void *collection)
{
    void *dict = AT(collection, 0x10, void *), *list = AT(collection, 0x18, void *);
    if (!dict || !list)
        return;
    for (int i = 0; i < N_EXTRA; i++) {
        ExtraCharacteristic *e = &g_extra[i];
        if (!e->so)
            e->so = make_characteristic(e);
        if (!e->so)
            continue;
        void *args[2] = {str(e->serialized_name), e->so};
        Il2CppObject *added = call("characteristics TryAdd", method_of(bridge_object_class(dict), "TryAdd", 2), dict, args);
        if (added && *(uint8_t *)il2cpp.object_unbox(added))
            call("characteristics List.Add", method_of(bridge_object_class(list), "Add", 1), list, &args[1]);
    }
}

static method2_fn orig_characteristics_ctor;
static void hook_characteristics_ctor(void *self, void *collection_so, void *app_static, const MethodInfo *mi)
{
    orig_characteristics_ctor(self, collection_so, app_static, mi);
    add_extra_characteristics(self);
    g_characteristics = self;
}

static method1_fn orig_environments_ctor;
static void hook_environments_ctor(void *self, void *infos, const MethodInfo *mi)
{
    orig_environments_ctor(self, infos, mi);
    g_environments = self;
}

static method3i_fn orig_sprite_loader_ctor;
static void hook_sprite_loader_ctor(void *self, void *load, void *destroy, int32_t cache_size, const MethodInfo *mi)
{
    orig_sprite_loader_ctor(self, load, destroy, cache_size, mi);
    g_sprite_loader = self;
}

// --- Classes and methods the builder uses ----------------------------------------------------------------------

static struct {
    int resolved, ok;
    Il2CppClass *string, *level, *basic_data, *basic_data_dict, *pack, *repository, *preview, *v4_save_data;
    Il2CppClass *level_data, *file_beatmap, *file_beatmap_dict, *color_scheme;
    const MethodInfo *deserialize_v2, *deserialize_object, *migrate_v4, *characteristic_by_name, *environment_by_name,
        *dict_add, *file_beatmap_dict_add, *color_from_html;
    void *json_settings; // JsonSettings.readableWithDefault
} R;

static int resolve(void)
{
    if (R.resolved)
        return R.ok;
    R.resolved = 1;
    R.string = il2cpp.class_from_name(il2cpp.get_corlib(), "System", "String");
    R.level = bridge_find_class(NULL, "", "BeatmapLevel");
    R.basic_data = bridge_find_class(NULL, "", "BeatmapBasicData");
    R.pack = bridge_find_class(NULL, "", "BeatmapLevelPack");
    R.repository = bridge_find_class(NULL, "", "BeatmapLevelsRepository");
    R.preview = bridge_find_class(NULL, "", "FileSystemPreviewMediaData");
    R.v4_save_data = bridge_find_class(NULL, "BeatmapLevelSaveDataVersion4", "BeatmapLevelSaveData");
    // Dictionary<(BeatmapCharacteristicSO, BeatmapDifficulty), BeatmapBasicData>: the type of BeatmapLevel's field.
    FieldInfo *f = R.level ? il2cpp.class_get_field_from_name(R.level, "_beatmapBasicDatas") : NULL;
    R.basic_data_dict = f ? il2cpp.class_from_type(il2cpp.field_get_type(f)) : NULL;
    R.dict_add = R.basic_data_dict ? il2cpp.class_get_method_from_name(R.basic_data_dict, "TryAdd", 2) : NULL;
    if (!R.dict_add)
        R.dict_add = method_of(R.basic_data_dict, "Add", 2);
    R.level_data = bridge_find_class(NULL, "", "FileSystemBeatmapLevelData");
    R.file_beatmap = bridge_find_class(NULL, "", "FileDifficultyBeatmap");
    // Dictionary<(BeatmapCharacteristicSO, BeatmapDifficulty), FileDifficultyBeatmap>
    f = R.level_data ? il2cpp.class_get_field_from_name(R.level_data, "_difficultyBeatmaps") : NULL;
    R.file_beatmap_dict = f ? il2cpp.class_from_type(il2cpp.field_get_type(f)) : NULL;
    R.file_beatmap_dict_add = R.file_beatmap_dict ? il2cpp.class_get_method_from_name(R.file_beatmap_dict, "TryAdd", 2) : NULL;
    if (!R.file_beatmap_dict_add)
        R.file_beatmap_dict_add = method_of(R.file_beatmap_dict, "Add", 2);
    R.color_scheme = bridge_find_class(NULL, "", "ColorScheme");
    static const char *color_ns[] = {"", "BGLib.JsonExtension", "BGLib.UnityExtension", "BGLib.DotnetExtension"};
    for (size_t i = 0; i < sizeof(color_ns) / sizeof(color_ns[0]) && !R.color_from_html; i++)
        R.color_from_html = bridge_find_method(NULL, color_ns[i], "ColorExtensions", "GetColorFromHtmlString", 1);
    R.deserialize_v2 = bridge_find_method(NULL, "", "StandardLevelInfoSaveData", "DeserializeFromJSONString", 1);
    // JsonConvert.DeserializeObject(string, Type, JsonSerializerSettings): the name lookup finds another overload.
    R.deserialize_object = bridge_find_method_rva(NULL, "Newtonsoft.Json", "JsonConvert", 0x020B4C60);
    R.migrate_v4 = bridge_find_method(NULL, "BeatmapDataLoaderVersion4", "BeatmapLevelSaveDataUtils",
                                      "MigrateBeatmapLevelSaveData", 1);
    R.characteristic_by_name =
        bridge_find_method(NULL, "", "BeatmapCharacteristicCollection", "GetBeatmapCharacteristicBySerializedName", 1);
    R.environment_by_name =
        bridge_find_method(NULL, "", "EnvironmentsListModel", "GetEnvironmentInfoBySerializedName", 1);
    Il2CppClass *settings = bridge_find_class(NULL, "BGLib.JsonExtension", "JsonSettings");
    if (settings)
        bridge_static_field(settings, "readableWithDefault", &R.json_settings);

    struct { const char *name; const void *p; } need[] = {
        {"System.String", R.string}, {"BeatmapLevel", R.level}, {"BeatmapBasicData", R.basic_data},
        {"BeatmapLevelPack", R.pack}, {"BeatmapLevelsRepository", R.repository},
        {"FileSystemPreviewMediaData", R.preview}, {"BeatmapLevelSaveData (v4)", R.v4_save_data},
        {"BeatmapLevel._beatmapBasicDatas type", R.basic_data_dict}, {"Dictionary.TryAdd/Add", R.dict_add},
        {"StandardLevelInfoSaveData.DeserializeFromJSONString", R.deserialize_v2},
        {"JsonConvert.DeserializeObject(string, Type, settings)", R.deserialize_object},
        {"MigrateBeatmapLevelSaveData", R.migrate_v4},
        {"GetBeatmapCharacteristicBySerializedName", R.characteristic_by_name},
        {"GetEnvironmentInfoBySerializedName", R.environment_by_name},
        {"JsonSettings.readableWithDefault", R.json_settings},
        {"FileSystemBeatmapLevelData", R.level_data}, {"FileDifficultyBeatmap", R.file_beatmap},
        {"FileSystemBeatmapLevelData._difficultyBeatmaps type", R.file_beatmap_dict},
        {"Dictionary.TryAdd/Add (level data)", R.file_beatmap_dict_add}, {"ColorScheme", R.color_scheme},
        {"ColorExtensions.GetColorFromHtmlString", R.color_from_html},
    };
    R.ok = 1;
    for (size_t i = 0; i < sizeof(need) / sizeof(need[0]); i++) {
        if (!need[i].p) {
            LOG("levels: not found: %s", need[i].name);
            R.ok = 0;
        }
    }
    return R.ok;
}

// --- Building blocks -------------------------------------------------------------------------------------------

static Il2CppArray *string_array(Il2CppString **items, int n)
{
    Il2CppArray *a = il2cpp.array_new(R.string, (uintptr_t)n);
    for (int i = 0; i < n; i++)
        bridge_array_set_ref(a, (uintptr_t)i, items[i]);
    return a;
}

// Path or file name -> %-escaped UTF-8, '/' kept. MediaAsyncLoader takes paths containing "://" as they are,
// while it turns a plain path into an invalid URI on PS4 (docs/ps4-custom-levels.md, "Verified on the console", 6).
static void uri_escape(const char *p, char *out, size_t cap)
{
    size_t n = 0;
    for (const unsigned char *s = (const unsigned char *)p; *s && n + 4 < cap; s++) {
        if ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || strchr("/-_.~", *s))
            out[n++] = (char)*s;
        else
            n += (size_t)snprintf(out + n, cap - n, "%%%02X", *s);
    }
    out[n] = 0;
}

// Absolute path -> its URI path part ("/data/..." escaped); FileSystemPreviewMediaData joins it to rootPath "file://".
static Il2CppString *uri_path(const char *path)
{
    char esc[2048];
    uri_escape(path, esc, sizeof(esc));
    return str(esc);
}

// A cover the game can show: the file exists and starts like a PNG or JPEG. UnityWebRequestTexture decodes by
// content, so the extension doesn't matter.
static int cover_ok(const char *path, const char **why)
{
    unsigned char head[8];
    int n = fs_read_head(path, head, sizeof(head));
    if (n < 0) {
        *why = "missing";
        return 0;
    }
    if (n >= 8 && memcmp(head, "\x89PNG\r\n\x1a\n", 8) == 0)
        return 1;
    if (n >= 3 && head[0] == 0xFF && head[1] == 0xD8 && head[2] == 0xFF)
        return 1;
    *why = "not a PNG or JPEG";
    return 0;
}

// PC CustomLevelLoader.CreateEnvironmentName: the environment's serialized name, or the default's if the game
// doesn't have it. An EnvironmentName is a struct holding just that string.
static Il2CppString *environment_name(Il2CppString *name, const char *fallback)
{
    void *info = NULL;
    if (name && il2cpp.string_length(name) > 0) {
        void *args[1] = {name};
        info = call("GetEnvironmentInfoBySerializedName", R.environment_by_name, g_environments, args);
    }
    if (!info) {
        void *args[1] = {str(fallback)};
        info = call("GetEnvironmentInfoBySerializedName", R.environment_by_name, g_environments, args);
    }
    return info ? AT(info, 0x30, Il2CppString *) : str(fallback); // EnvironmentInfoSO._serializedName
}

static void *characteristic(Il2CppString *name)
{
    void *args[1] = {name};
    return call("GetBeatmapCharacteristicBySerializedName", R.characteristic_by_name, g_characteristics, args);
}

// BeatmapDifficultySerializedMethods.BeatmapDifficultyFromSerializedName (exact names), or -1.
static int difficulty_from_name(Il2CppString *name)
{
    static const char *names[] = {"Easy", "Normal", "Hard", "Expert", "ExpertPlus"};
    char buf[32];
    utf8(name, buf, sizeof(buf));
    for (int i = 0; i < 5; i++)
        if (strcmp(buf, names[i]) == 0)
            return i;
    return -1;
}

// --- Color schemes (PC CreateBeatmapLevelFromV3/V4) ---

typedef struct { float r, g, b, a; } Color;

// All of a ColorScheme's colors, in the order of its fields.
typedef struct {
    uint8_t override_notes, override_lights, supports_boost;
    Color saber_a, saber_b, obstacles, env0, env1, env_w, env0_boost, env1_boost, env_w_boost;
} SchemeColors;

static void *new_scheme(Il2CppString *name, SchemeColors *c)
{
    uint8_t yes = 1, no = 0;
    void *args[17] = {name, name, &yes, name, &no, &c->override_notes, &c->saber_a, &c->saber_b, &c->override_lights,
                      &c->env0, &c->env1, &c->env_w, &c->supports_boost, &c->env0_boost, &c->env1_boost,
                      &c->env_w_boost, &c->obstacles};
    return new_object(R.color_scheme, 17, args);
}

static void *new_color_scheme(Il2CppString *name, uint8_t override_notes, Color saber_a, Color saber_b,
                              uint8_t override_lights, Color env0, Color env1, Color env0_boost, Color env1_boost,
                              Color obstacles)
{
    Color white = {1, 1, 1, 1};
    SchemeColors c = {override_notes, override_lights, 1, saber_a, saber_b, obstacles, env0, env1, white,
                      env0_boost, env1_boost, white};
    return new_scheme(name, &c);
}

// v2: BeatmapLevelColorSchemeSaveData { bool useOverride; PlayerSaveData.ColorScheme colorScheme }, or NULL.
static void *color_scheme_v2(void *save)
{
    void *c = save && AT(save, 0x10, uint8_t) ? AT(save, 0x18, void *) : NULL;
    if (!c)
        return NULL;
    return new_color_scheme(AT(c, 0x10, Il2CppString *), 1, AT(c, 0x18, Color), AT(c, 0x28, Color), 1,
                            AT(c, 0x38, Color), AT(c, 0x48, Color), AT(c, 0x68, Color), AT(c, 0x78, Color),
                            AT(c, 0x58, Color));
}

static Color html_color(Il2CppString *s)
{
    Color c = {0, 0, 0, 1};
    void *args[1] = {s};
    Il2CppObject *r = call("GetColorFromHtmlString", R.color_from_html, NULL, args);
    if (r)
        c = *(Color *)il2cpp.object_unbox(r);
    return c;
}

// v4: BeatmapLevelSaveData.ColorScheme, colors as HTML strings.
static void *color_scheme_v4(void *c)
{
    if (!c)
        return NULL;
    return new_color_scheme(AT(c, 0x10, Il2CppString *), AT(c, 0x18, uint8_t), html_color(AT(c, 0x20, Il2CppString *)),
                            html_color(AT(c, 0x28, Il2CppString *)), AT(c, 0x38, uint8_t),
                            html_color(AT(c, 0x40, Il2CppString *)), html_color(AT(c, 0x48, Il2CppString *)),
                            html_color(AT(c, 0x50, Il2CppString *)), html_color(AT(c, 0x58, Il2CppString *)),
                            html_color(AT(c, 0x30, Il2CppString *)));
}

#define MAX_COLOR_SCHEMES 16

// The level's color schemes into out[] (NULL where a v2 entry doesn't override). Returns the count.
static int read_color_schemes(Il2CppArray *list, int v4, void **out)
{
    int n = array_len(list) < MAX_COLOR_SCHEMES ? array_len(list) : MAX_COLOR_SCHEMES;
    for (int i = 0; i < n; i++)
        out[i] = v4 ? color_scheme_v4(array_at(list, i)) : color_scheme_v2(array_at(list, i));
    return n;
}

// --- SongCore colors: per-difficulty colors in the difficulty's _customData (v2) or customData (v4) ---

static const JsonNode *json_at(const JsonNode *array, int i)
{
    const JsonNode *n = array && array->type == JSON_ARRAY ? array->child : NULL;
    while (n && i-- > 0)
        n = n->next;
    return n;
}

// SongCore GetMapColorFromJObject: {r, g, b[, a]}; r, g and b are required.
static int map_color(const JsonNode *custom, const char *key, int v4, Color *out)
{
    char name[32];
    snprintf(name, sizeof(name), "%s%s", v4 ? "" : "_", key);
    const JsonNode *o = json_get(custom, name);
    if (!o || o->type != JSON_OBJECT)
        return 0;
    const JsonNode *r = json_get(o, "r"), *g = json_get(o, "g"), *b = json_get(o, "b"), *a = json_get(o, "a");
    if (!r || !g || !b || r->type != JSON_NUMBER || g->type != JSON_NUMBER || b->type != JSON_NUMBER)
        return 0;
    *out = (Color){(float)r->num, (float)g->num, (float)b->num, a && a->type == JSON_NUMBER ? (float)a->num : 1.0f};
    return 1;
}

// The environment's own color scheme (EnvironmentInfoSO._colorScheme._colorScheme), or NULL.
static void *environment_scheme(Il2CppString *env)
{
    void *args[1] = {env};
    void *info = call("GetEnvironmentInfoBySerializedName", R.environment_by_name, g_environments, args);
    void *so = info ? AT(info, 0x20, void *) : NULL;
    return so ? AT(so, 0x18, void *) : NULL;
}

// A ColorScheme from a difficulty's SongCore colors, or NULL if it has none. As SongCore GetOverrideColorScheme:
// a color the map doesn't set keeps the scheme it would otherwise get (here the environment's), and the
// environment's left/right colors fall back to the note colors.
static void *songcore_scheme(const JsonNode *custom, int v4, Il2CppString *env)
{
    Color left, right, env_left, env_right, env_w, left_boost, right_boost, w_boost, obstacles;
    int has_left = map_color(custom, "colorLeft", v4, &left), has_right = map_color(custom, "colorRight", v4, &right);
    int has_env_left = map_color(custom, "envColorLeft", v4, &env_left);
    int has_env_right = map_color(custom, "envColorRight", v4, &env_right);
    int has_env_w = map_color(custom, "envColorWhite", v4, &env_w);
    int has_left_boost = map_color(custom, "envColorLeftBoost", v4, &left_boost);
    int has_right_boost = map_color(custom, "envColorRightBoost", v4, &right_boost);
    int has_w_boost = map_color(custom, "envColorWhiteBoost", v4, &w_boost);
    int has_obstacles = map_color(custom, "obstacleColor", v4, &obstacles);
    if (!(has_left | has_right | has_env_left | has_env_right | has_env_w | has_left_boost | has_right_boost |
          has_w_boost | has_obstacles))
        return NULL;
    void *base = environment_scheme(env);
    if (!base)
        return NULL;
    SchemeColors c;
    c.override_notes = c.override_lights = 1;
    c.saber_a = has_left ? left : AT(base, 0x34, Color);
    c.saber_b = has_right ? right : AT(base, 0x44, Color);
    c.obstacles = has_obstacles ? obstacles : AT(base, 0x54, Color);
    c.env0 = has_env_left ? env_left : has_left ? left : AT(base, 0x68, Color);
    c.env1 = has_env_right ? env_right : has_right ? right : AT(base, 0x78, Color);
    c.env_w = has_env_w ? env_w : AT(base, 0x88, Color);
    c.env0_boost = has_left_boost ? left_boost : AT(base, 0x9C, Color);
    c.env1_boost = has_right_boost ? right_boost : AT(base, 0xAC, Color);
    c.env_w_boost = has_w_boost ? w_boost : AT(base, 0xBC, Color);
    Color none = {0, 0, 0, 0};
    c.supports_boost = memcmp(&c.env0_boost, &none, sizeof(Color)) && memcmp(&c.env1_boost, &none, sizeof(Color));
    return new_scheme(str("SongCoreMapColorScheme"), &c);
}

// What one level is built from, read from either Info.dat version.
typedef struct LevelParts {
    Il2CppString *song_name, *song_sub_name, *song_author, *cover_file, *preview_file;
    Il2CppArray *mappers, *lighters;
    float bpm, lufs, song_time_offset, preview_start, preview_duration, song_duration;
    void *dict; // Dictionary<(BeatmapCharacteristicSO, BeatmapDifficulty), BeatmapBasicData>
    void *color_schemes[MAX_COLOR_SCHEMES];
    int n_color_schemes, color_scheme_uses;
    int difficulties;
    char skipped[256]; // difficulties left out: characteristics the game doesn't have, missing files
    const char *folder; // the map's folder (full path)
    const JsonNode *info; // Info.dat parsed by json.c (for _customData, which the game's reader drops), or NULL
    int songcore_colors;  // difficulties using SongCore colors
} LevelParts;

static void note_skipped(LevelParts *p, Il2CppString *characteristic_name, int count)
{
    char name[64], item[96];
    utf8(characteristic_name, name, sizeof(name));
    snprintf(item, sizeof(item), "%s%s x%d", p->skipped[0] ? ", " : "", name[0] ? name : "(no name)", count);
    strncat(p->skipped, item, sizeof(p->skipped) - strlen(p->skipped) - 1);
}

// A difficulty whose beatmap (or named v4 lightshow) file is missing is left out: playing it crashes the game.
static int files_present(LevelParts *p, Il2CppString *beatmap, Il2CppString *lightshow)
{
    Il2CppString *names[2] = {beatmap, lightshow};
    for (int i = 0; i < 2; i++) {
        char name[256], path[1024], item[300];
        utf8(names[i], name, sizeof(name));
        if (!name[0] && i == 1)
            continue; // no lightshow file named
        snprintf(path, sizeof(path), "%s/%s", p->folder, name);
        if (name[0] && fs_is_file(path))
            continue;
        snprintf(item, sizeof(item), "%sa difficulty (file '%s' missing)", p->skipped[0] ? ", " : "", name);
        strncat(p->skipped, item, sizeof(p->skipped) - strlen(p->skipped) - 1);
        return 0;
    }
    return 1;
}

static void add_basic_data(LevelParts *p, void *ch, int difficulty, float njs, float offset, Il2CppString *env,
                           int color_scheme_idx, Il2CppArray *mappers, Il2CppArray *lighters, const JsonNode *custom,
                           int v4)
{
    int32_t zero = 0;
    void *color_scheme = color_scheme_idx >= 0 && color_scheme_idx < p->n_color_schemes ? p->color_schemes[color_scheme_idx]
                                                                                          : NULL;
    if (color_scheme)
        p->color_scheme_uses++;
    else if (custom && (color_scheme = songcore_scheme(custom, v4, env)) != NULL) // a level scheme wins, as SongCore
        p->songcore_colors++;
    void *args[10] = {&njs, &offset, &env, color_scheme, &zero, &zero, &zero, &zero, mappers, lighters};
    void *data = new_object(R.basic_data, 10, args);
    if (!data)
        return;
    struct { void *characteristic; int32_t difficulty; int32_t pad; } key = {ch, difficulty, 0};
    void *add_args[2] = {&key, data};
    Il2CppObject *added = call("Dictionary.TryAdd", R.dict_add, p->dict, add_args);
    if (!g_err[0] && (!added || *(uint8_t *)il2cpp.object_unbox(added)))
        p->difficulties++;
}

// Info.dat 2.x (StandardLevelInfoSaveData), as PC CreateBeatmapLevelFromV3.
static void read_v2(LevelParts *p, void *sd)
{
    p->song_name = AT(sd, 0x18, Il2CppString *);
    p->song_sub_name = AT(sd, 0x20, Il2CppString *);
    p->song_author = AT(sd, 0x28, Il2CppString *);
    p->bpm = AT(sd, 0x38, float);
    p->song_time_offset = AT(sd, 0x3C, float);
    p->preview_start = AT(sd, 0x48, float);
    p->preview_duration = AT(sd, 0x4C, float);
    p->preview_file = AT(sd, 0x50, Il2CppString *); // _songFilename
    p->cover_file = AT(sd, 0x58, Il2CppString *);
    p->lufs = -6.0f;

    // Mappers: _levelAuthorName split at ',' and '&', trimmed.
    Il2CppString *mappers[32];
    int n = 0;
    char authors[512];
    utf8(AT(sd, 0x30, Il2CppString *), authors, sizeof(authors));
    if (authors[0]) {
        for (char *s = authors; n < 32;) {
            char *end = s + strcspn(s, ",&"), sep = *end;
            *end = 0;
            while (*s == ' ' || *s == '\t')
                s++;
            for (char *e = s + strlen(s); e > s && (e[-1] == ' ' || e[-1] == '\t');)
                *--e = 0;
            mappers[n++] = str(s);
            if (!sep)
                break;
            s = end + 1;
        }
    }
    p->mappers = string_array(mappers, n);
    p->lighters = string_array(NULL, 0);
    Il2CppArray *none = p->lighters;

    // Environments: _environmentNames if present, else [_environmentName, _allDirectionsEnvironmentName].
    Il2CppArray *names = AT(sd, 0x70, Il2CppArray *);
    int use_list = array_len(names) > 0;
    Il2CppString *envs[32];
    int n_envs = 0;
    if (use_list) {
        for (int i = 0; i < array_len(names) && n_envs < 32; i++)
            envs[n_envs++] = environment_name(array_at(names, i), DEFAULT_ENVIRONMENT);
    } else {
        envs[n_envs++] = environment_name(AT(sd, 0x60, Il2CppString *), DEFAULT_ENVIRONMENT);
        envs[n_envs++] = environment_name(AT(sd, 0x68, Il2CppString *), DEFAULT_ALL_DIRECTIONS_ENVIRONMENT);
    }

    Il2CppArray *sets = AT(sd, 0x80, Il2CppArray *);
    for (int i = 0; i < array_len(sets); i++) {
        void *set = array_at(sets, i);
        Il2CppString *ch_name = AT(set, 0x10, Il2CppString *);
        Il2CppArray *diffs = AT(set, 0x18, Il2CppArray *);
        void *ch = characteristic(ch_name);
        if (!ch) {
            note_skipped(p, ch_name, array_len(diffs));
            continue;
        }
        for (int j = 0; j < array_len(diffs); j++) {
            void *d = array_at(diffs, j);
            int difficulty = difficulty_from_name(AT(d, 0x10, Il2CppString *));
            if (difficulty < 0 || !files_present(p, AT(d, 0x20, Il2CppString *), NULL)) // _beatmapFilename
                continue;
            int env_idx = use_list ? AT(d, 0x34, int32_t) : AT(ch, 0x44, uint8_t) ? 1 : 0; // containsRotationEvents
            Il2CppString *env = env_idx >= 0 && env_idx < n_envs ? envs[env_idx]
                                                                  : environment_name(NULL, DEFAULT_ENVIRONMENT);
            const JsonNode *jd = json_at(json_get(json_at(json_get(p->info, "_difficultyBeatmapSets"), i),
                                                  "_difficultyBeatmaps"), j);
            add_basic_data(p, ch, difficulty, AT(d, 0x28, float), AT(d, 0x2C, float), env, AT(d, 0x30, int32_t), none,
                           none, json_get(jd, "_customData"), 0);
        }
    }
}

// Distinct non-empty strings of `from`, appended to `list` (PC uses a HashSet<string>).
static int add_distinct(Il2CppString **list, int n, int cap, Il2CppArray *from)
{
    for (int i = 0; i < array_len(from) && n < cap; i++) {
        Il2CppString *s = array_at(from, i);
        if (!s || il2cpp.string_length(s) == 0)
            continue;
        int dup = 0;
        for (int k = 0; k < n && !dup; k++)
            dup = same_string(list[k], s);
        if (!dup)
            list[n++] = s;
    }
    return n;
}

// Info.dat 4.x (BeatmapLevelSaveData), as PC CreateBeatmapLevelFromV4.
static void read_v4(LevelParts *p, void *sd)
{
    p->song_name = AT(sd, 0x18, Il2CppString *);     // song.title
    p->song_sub_name = AT(sd, 0x20, Il2CppString *); // song.subTitle
    p->song_author = AT(sd, 0x28, Il2CppString *);   // song.author
    p->song_duration = AT(sd, 0x38, float);          // audio.songDuration
    p->bpm = AT(sd, 0x48, float);
    float lufs = AT(sd, 0x4C, float);
    p->lufs = lufs != 0.0f ? lufs : -6.0f;
    p->preview_start = AT(sd, 0x50, float);
    p->preview_duration = AT(sd, 0x54, float);
    p->preview_file = AT(sd, 0x58, Il2CppString *); // songPreviewFilename
    p->cover_file = AT(sd, 0x60, Il2CppString *);

    Il2CppArray *names = AT(sd, 0x68, Il2CppArray *);
    Il2CppString *envs[32];
    int n_envs = 0;
    for (int i = 0; i < array_len(names) && n_envs < 32; i++)
        envs[n_envs++] = environment_name(array_at(names, i), DEFAULT_ENVIRONMENT);

    Il2CppString *all_mappers[64], *all_lighters[64];
    int n_mappers = 0, n_lighters = 0;
    Il2CppArray *diffs = AT(sd, 0x78, Il2CppArray *);
    for (int i = 0; i < array_len(diffs); i++) {
        void *d = array_at(diffs, i);
        Il2CppString *ch_name = AT(d, 0x10, Il2CppString *);
        void *ch = characteristic(ch_name);
        if (!ch) {
            note_skipped(p, ch_name, 1);
            continue;
        }
        int difficulty = difficulty_from_name(AT(d, 0x18, Il2CppString *));
        if (difficulty < 0 || !files_present(p, AT(d, 0x48, Il2CppString *), AT(d, 0x40, Il2CppString *)))
            continue; // beatmapDataFilename, lightshowDataFilename
        Il2CppArray *d_mappers = AT(d, 0x20, Il2CppArray *), *d_lighters = AT(d, 0x28, Il2CppArray *); // beatmapAuthors
        Il2CppString *mappers[32], *lighters[32];
        int nm = add_distinct(mappers, 0, 32, d_mappers), nl = add_distinct(lighters, 0, 32, d_lighters);
        n_mappers = add_distinct(all_mappers, n_mappers, 64, d_mappers);
        n_lighters = add_distinct(all_lighters, n_lighters, 64, d_lighters);
        int env_idx = AT(d, 0x30, int32_t);
        Il2CppString *env = env_idx >= 0 && env_idx < n_envs ? envs[env_idx]
                                                              : environment_name(NULL, DEFAULT_ENVIRONMENT);
        add_basic_data(p, ch, difficulty, AT(d, 0x38, float), AT(d, 0x3C, float), env, AT(d, 0x34, int32_t),
                       string_array(mappers, nm), string_array(lighters, nl),
                       json_get(json_at(json_get(p->info, "difficultyBeatmaps"), i), "customData"), 1);
    }
    p->mappers = string_array(all_mappers, n_mappers);
    p->lighters = string_array(all_lighters, n_lighters);
}

// Info.dat -> StandardLevelInfoSaveData (2.x) or BeatmapLevelSaveData (4.x, migrated), kept; NULL if unreadable.
static void *read_save_data(const LibraryMap *map, int *v4_out)
{
    Il2CppString *json = keep(str(map->info));
    int v4 = *v4_out = map->version_major >= 4;
    void *sd;
    if (!v4) {
        void *args[1] = {json};
        sd = keep(call("StandardLevelInfoSaveData.DeserializeFromJSONString", R.deserialize_v2, NULL, args));
    } else {
        void *args[3] = {json, bridge_type_object(R.v4_save_data), R.json_settings};
        sd = keep(call("JsonConvert.DeserializeObject", R.deserialize_object, NULL, args));
    }
    if (!sd) {
        LOG("levels: %s: Info.dat %s can't be read", map->folder,
            map->version_major < 0 ? "(no version)" : v4 ? "4.x" : "2.x");
        return NULL;
    }
    if (v4) {
        void *args[1] = {sd};
        call("MigrateBeatmapLevelSaveData", R.migrate_v4, NULL, args);
    }
    return sd;
}

// One map -> BeatmapLevel, or NULL (logged). PC CustomLevelLoader.LoadBeatmapLevelAsync.
static void *build_level(const LibraryMap *map)
{
    LevelParts p;
    memset(&p, 0, sizeof(p));
    char folder[600];
    snprintf(folder, sizeof(folder), "%s/%s", CM_LEVELS_DIR, map->folder);
    p.folder = folder;
    int v4;
    void *sd = read_save_data(map, &v4);
    if (!sd) {
        LOG("levels: skipped %s", map->folder);
        return NULL;
    }

    // CheckIfAudioExists
    char song[512], path[1024];
    utf8(v4 ? AT(sd, 0x30, Il2CppString *) : AT(sd, 0x50, Il2CppString *), song, sizeof(song));
    snprintf(path, sizeof(path), "%s/%s/%s", CM_LEVELS_DIR, map->folder, song);
    if (!song[0] || !fs_is_file(path)) {
        LOG("levels: skipped %s: song file '%s' missing", map->folder, song);
        return NULL;
    }

    p.dict = keep(new_object(R.basic_data_dict, 0, NULL));
    if (!p.dict)
        return NULL;
    p.n_color_schemes = read_color_schemes(v4 ? AT(sd, 0x70, Il2CppArray *) : AT(sd, 0x78, Il2CppArray *), v4,
                                           p.color_schemes);
    Json json;
    memset(&json, 0, sizeof(json));
    p.info = json_parse(&json, map->info, strlen(map->info));
    if (v4)
        read_v4(&p, sd);
    else
        read_v2(&p, sd);
    json_free(&json);
    p.info = NULL;
    if (p.difficulties == 0) {
        LOG("levels: skipped %s: no difficulty the game can play (%s)", map->folder,
            p.skipped[0] ? p.skipped : "none listed");
        return NULL;
    }

    // Cover and preview audio as file:/// URIs: the constructor joins rootPath "file://" and the absolute paths.
    char cover_name[512], cover[1024], preview[1024];
    const char *why = NULL;
    utf8(p.cover_file, cover_name, sizeof(cover_name));
    snprintf(cover, sizeof(cover), "%s/%s/%s", CM_LEVELS_DIR, map->folder, cover_name);
    if (!cover_name[0] ? (why = "not set", 1) : !cover_ok(cover, &why)) {
        LOG("levels: %s: cover '%s' %s, using the default cover", map->folder, cover_name, why);
        snprintf(cover, sizeof(cover), "%s", CM_DEFAULT_COVER);
    }
    // Big covers: the game gets a scaled copy (covers.h); until it's made, the default cover.
    char chosen[1024], original[1024];
    int copy_pending = 0;
    if (strcmp(cover, CM_DEFAULT_COVER) != 0) {
        copy_pending = covers_choose(cover, map->hash, chosen, sizeof(chosen));
        snprintf(original, sizeof(original), "%s", cover);
        snprintf(cover, sizeof(cover), "%s", copy_pending ? CM_DEFAULT_COVER : chosen);
    }
    utf8(p.preview_file, preview, sizeof(preview));
    snprintf(path, sizeof(path), "%s/%s/%s", CM_LEVELS_DIR, map->folder, preview);
    void *preview_args[5] = {g_sprite_loader, g_audio_loader, str("file://"), uri_path(cover), uri_path(path)};
    void *preview_data = keep(new_object(R.preview, 5, preview_args));
    if (!preview_data)
        return NULL;
    if (copy_pending)
        covers_queue(preview_data, original, chosen);

    int32_t version = -1, content_rating = 1; // PlayerSensitivityFlag.Safe
    uint8_t has_precalculated_data = 0;       // as PC: the detail view works out duration and counts
    void *args[17] = {&version, &has_precalculated_data, str(map->level_id), p.song_name, p.song_sub_name,
                      p.song_author, p.mappers, p.lighters, &p.bpm, &p.lufs, &p.song_time_offset, &p.preview_start,
                      &p.preview_duration, &p.song_duration, &content_rating, preview_data, p.dict};
    void *level = new_object(R.level, 17, args);
    if (level) {
        char name[160], author[160];
        char colors[48] = "";
        if (p.color_scheme_uses || p.songcore_colors)
            snprintf(colors, sizeof(colors), ", %d with a color scheme", p.color_scheme_uses + p.songcore_colors);
        LOG("levels: %s: %s '%s' by '%s', %d difficulties%s, Info.dat %s%s%s", map->folder, map->level_id,
            utf8(p.song_name, name, sizeof(name)), utf8(p.song_author, author, sizeof(author)), p.difficulties, colors,
            v4 ? "4.x" : "2.x", p.skipped[0] ? ", skipped " : "", p.skipped);
    }
    return level;
}

// --- Level data: the map's files, for playing it and for the detail view (PC CreateBeatmapLevelDataFromV3/V4) ---

// .NET Path.Join(folder, name): the folder alone if name is empty.
static Il2CppString *join(const char *folder, Il2CppString *name)
{
    char n[512], path[1024];
    utf8(name, n, sizeof(n));
    snprintf(path, sizeof(path), n[0] ? "%s/%s" : "%s", folder, n);
    return str(path);
}

static void add_file_beatmap(void *dict, void *ch, int difficulty, Il2CppString *beatmap, Il2CppString *lightshow)
{
    void *args[2] = {beatmap, lightshow};
    void *fb = new_object(R.file_beatmap, 2, args);
    if (!fb)
        return;
    struct { void *characteristic; int32_t difficulty; int32_t pad; } key = {ch, difficulty, 0};
    void *add_args[2] = {&key, fb};
    call("Dictionary.TryAdd (level data)", R.file_beatmap_dict_add, dict, add_args);
}

static void *build_level_data(const LibraryMap *map)
{
    int v4;
    void *sd = read_save_data(map, &v4);
    void *dict = sd ? keep(new_object(R.file_beatmap_dict, 0, NULL)) : NULL;
    if (!dict)
        return NULL;
    char folder[600], song[512], song_path[1024];
    snprintf(folder, sizeof(folder), "%s/%s", CM_LEVELS_DIR, map->folder);
    Il2CppString *name, *audio_data;
    int n = 0;
    if (!v4) {
        name = AT(sd, 0x18, Il2CppString *);
        utf8(AT(sd, 0x50, Il2CppString *), song, sizeof(song)); // _songFilename
        audio_data = str("");
        Il2CppArray *sets = AT(sd, 0x80, Il2CppArray *);
        for (int i = 0; i < array_len(sets); i++) {
            void *set = array_at(sets, i), *ch = characteristic(AT(set, 0x10, Il2CppString *));
            Il2CppArray *diffs = AT(set, 0x18, Il2CppArray *);
            for (int j = 0; ch && j < array_len(diffs); j++) {
                void *d = array_at(diffs, j);
                int difficulty = difficulty_from_name(AT(d, 0x10, Il2CppString *));
                if (difficulty >= 0) {
                    add_file_beatmap(dict, ch, difficulty, join(folder, AT(d, 0x20, Il2CppString *)), str(""));
                    n++;
                }
            }
        }
    } else {
        name = AT(sd, 0x18, Il2CppString *);                    // song.title
        utf8(AT(sd, 0x30, Il2CppString *), song, sizeof(song)); // audio.songFilename
        audio_data = join(folder, AT(sd, 0x40, Il2CppString *)); // audio.audioDataFilename
        Il2CppArray *diffs = AT(sd, 0x78, Il2CppArray *);
        for (int i = 0; i < array_len(diffs); i++) {
            void *d = array_at(diffs, i), *ch = characteristic(AT(d, 0x10, Il2CppString *));
            int difficulty = ch ? difficulty_from_name(AT(d, 0x18, Il2CppString *)) : -1;
            if (difficulty >= 0) {
                add_file_beatmap(dict, ch, difficulty, join(folder, AT(d, 0x48, Il2CppString *)),
                                 join(folder, AT(d, 0x40, Il2CppString *)));
                n++;
            }
        }
    }
    // The song goes through AudioClipAsyncLoader -> MediaAsyncLoader, so it needs a file:/// URI.
    snprintf(song_path, sizeof(song_path), "%s/%s", folder, song);
    char uri[2048];
    memcpy(uri, "file://", 7);
    uri_escape(song_path, uri + 7, sizeof(uri) - 7);
    void *args[4] = {name, str(uri), audio_data, dict};
    void *data = new_object(R.level_data, 4, args);
    if (data)
        LOG("levels: level data for %s: %d difficulties", map->folder, n);
    return data;
}

// The library the pack was built from, and for each of its maps the index of its level in the pack (-1: no level).
static Library *g_lib;
static int *g_map_level;

static const LibraryMap *map_for_level_id(Il2CppString *id)
{
    char buf[320];
    utf8(id, buf, sizeof(buf));
    if (!g_lib || strncmp(buf, "custom_level_", 13) != 0)
        return NULL;
    for (int i = 0; i < g_lib->count; i++)
        if (g_map_level[i] >= 0 && strcmp(g_lib->maps[i].level_id, buf) == 0)
            return &g_lib->maps[i];
    return NULL;
}

static void request_reload(const char *why);
void levels_request_reload(const char *why) { request_reload(why); }

int levels_map_folder(Il2CppString *level_id, char *out, size_t cap)
{
    const LibraryMap *map = map_for_level_id(level_id);
    if (!map)
        return -1;
    snprintf(out, cap, "%s", map->folder);
    return 0;
}

// --- H4 / H5: BeatmapLevelLoader.LoadBeatmapLevelDataAsync / CheckBeatmapLevelDataExistsAsync, pre ---------------
// Both look in _loadedBeatmapLevelDataCache (+0x18) first and only then go to asset bundles. For our levels, put a
// FileSystemBeatmapLevelData in the cache first; the original then returns it from there.

typedef void *(*level_task_fn)(void *self, void *level, int32_t version, void *cancellation_token, const MethodInfo *mi);
static level_task_fn orig_load_level_data, orig_check_level_data;

static void seed_cache(void *loader, void *level)
{
    if (!g_lib || !level)
        return;
    Il2CppString *id = AT(level, 0x18, Il2CppString *); // BeatmapLevel.levelID
    const LibraryMap *map = map_for_level_id(id);
    void *cache = map ? AT(loader, 0x18, void *) : NULL;
    if (!cache)
        return;
    static const MethodInfo *is_in_cache, *add;
    if (!is_in_cache) {
        is_in_cache = method_of(bridge_object_class(cache), "IsInCache", 1);
        add = method_of(bridge_object_class(cache), "Add", 2);
    }
    void *args[2] = {id, NULL};
    Il2CppObject *in = call("LRUCache.IsInCache", is_in_cache, cache, args);
    if (!in || *(uint8_t *)il2cpp.object_unbox(in))
        return;
    args[1] = build_level_data(map);
    if (args[1])
        call("LRUCache.Add", add, cache, args);
    release_kept();
}

static void *hook_load_level_data(void *self, void *level, int32_t version, void *ct, const MethodInfo *mi)
{
    seed_cache(self, level);
    return orig_load_level_data(self, level, version, ct, mi);
}

static void *hook_check_level_data(void *self, void *level, int32_t version, void *ct, const MethodInfo *mi)
{
    seed_cache(self, level);
    return orig_check_level_data(self, level, version, ct, mi);
}

// --- H6: no PSN leaderboard upload for custom levels ------------------------------------------------------------
// LevelCompletionResultsHelper.ProcessScore saves the score locally (PlayerData) and then calls
// PlatformLeaderboardsModel.UploadScore, which queues it in LeaderboardScoreUploader. PSN has no board for our ids, so
// the upload fails, and the uploader keeps it in ScoresToUpload.dat and retries every session. Return early for our
// ids. Second guard, for scores queued before this hook existed: NativePS4LeaderboardsHandler.UploadScore reports
// "Ok" for them at once, which takes them out of the queue.

#define CUSTOM_LEVEL_PREFIX "custom_level_"

static int is_custom_level_id(Il2CppString *id)
{
    char buf[sizeof(CUSTOM_LEVEL_PREFIX)];
    return id && strcmp(utf8(id, buf, sizeof(buf)), CUSTOM_LEVEL_PREFIX) == 0;
}

typedef void (*upload_score_fn)(void *self, void *beatmap_key, int32_t multiplied, int32_t modified,
                                int32_t max_possible, bool full_combo, int32_t good_cuts, int32_t bad_cuts,
                                int32_t missed, int32_t max_combo, float energy, void *modifiers, const MethodInfo *mi);
static upload_score_fn orig_upload_score;

static void hook_upload_score(void *self, void *beatmap_key, int32_t multiplied, int32_t modified, int32_t max_possible,
                              bool full_combo, int32_t good_cuts, int32_t bad_cuts, int32_t missed, int32_t max_combo,
                              float energy, void *modifiers, const MethodInfo *mi)
{
    if (beatmap_key && is_custom_level_id(AT(beatmap_key, 0x10, Il2CppString *))) { // BeatmapKey.levelId
        LOG("levels: score %d for a custom level kept local (no leaderboard upload)", modified);
        return;
    }
    orig_upload_score(self, beatmap_key, multiplied, modified, max_possible, full_combo, good_cuts, bad_cuts, missed,
                      max_combo, energy, modifiers, mi);
}

typedef void *(*handler_upload_fn)(void *self, void *score_data, void *completion, const MethodInfo *mi);
static handler_upload_fn orig_handler_upload;

static void *hook_handler_upload(void *self, void *score_data, void *completion, const MethodInfo *mi)
{
    // ScoreData.beatmapKey (+0x18) .levelId (+0x10)
    if (!score_data || !completion || !is_custom_level_id(AT(score_data, 0x28, Il2CppString *)))
        return orig_handler_upload(self, score_data, completion, mi);
    int32_t ok = 0; // UploadScoreResult.Ok
    void *args[1] = {&ok};
    call("UploadScoreCompletionHandler.Invoke", method_of(bridge_object_class(completion), "Invoke", 1), completion,
         args);
    LOG("levels: dropped a queued leaderboard upload for a custom level");
    return NULL; // LeaderboardScoreUploader ignores the request
}

// --- The pack ----------------------------------------------------------------------------------------------------

static void *g_pack;          // BeatmapLevelPack, rooted by g_pack_root
static uint32_t g_pack_root;
static int g_pack_tried;

static int cmp_folder(const void *key, const void *map) { return strcmp(key, ((const LibraryMap *)map)->folder); }

// Index of the map in folder `folder` of lib (maps are sorted by folder), or -1.
static int find_map(const Library *lib, const char *folder)
{
    const LibraryMap *m = lib && lib->count
                              ? bsearch(folder, lib->maps, (size_t)lib->count, sizeof(LibraryMap), cmp_folder)
                              : NULL;
    return m ? (int)(m - lib->maps) : -1;
}

// The levels of lib's maps, in lib's order; map_level[i] gets map i's index in them (-1: no level). A map whose
// folder, files (MapInfo stamp) and id are the same as in the pack's library keeps its level; the others are built
// (also maps that had no level: a missing song or cover may have arrived since). *built counts the maps built.
static Il2CppArray *build_levels(const Library *lib, int *map_level, int *built)
{
    Il2CppArray *old_levels = g_pack ? AT(g_pack, 0x40, Il2CppArray *) : NULL; // BeatmapLevelPack._beatmapLevels
    Il2CppArray *all = il2cpp.array_new(R.level, (uintptr_t)(lib->count ? lib->count : 1));
    uint32_t all_root = il2cpp.gchandle_new((Il2CppObject *)all, false);
    int n = 0;
    *built = 0;
    for (int i = 0; i < lib->count; i++) {
        const LibraryMap *m = &lib->maps[i];
        int old = find_map(g_lib, m->folder);
        void *level = NULL;
        if (old >= 0 && g_map_level[old] >= 0 && g_lib->maps[old].stamp == m->stamp &&
            strcmp(g_lib->maps[old].level_id, m->level_id) == 0)
            level = array_at(old_levels, g_map_level[old]);
        if (!level) {
            level = build_level(m);
            release_kept();
            (*built)++;
        }
        map_level[i] = level ? n : -1;
        if (level)
            bridge_array_set_ref(all, (uintptr_t)n++, level);
    }
    Il2CppArray *levels = il2cpp.array_new(R.level, (uintptr_t)n);
    for (int i = 0; i < n; i++)
        bridge_array_set_ref(levels, (uintptr_t)i, array_at(all, i));
    il2cpp.gchandle_free(all_root);
    return levels;
}

// A BeatmapLevelPack with our id holding `levels`, rooted in place of the old one.
static void *make_pack(Il2CppArray *levels)
{
    int32_t buy_option = 0, content_rating = 1; // PackBuyOption.Default, PlayerSensitivityFlag.Safe
    void *args[8] = {str(PACK_ID), str(PACK_NAME), str(PACK_NAME), NULL, NULL, &buy_option, levels, &content_rating};
    void *pack = new_object(R.pack, 8, args);
    if (!pack)
        return NULL;
    uint32_t old_root = g_pack_root;
    g_pack_root = il2cpp.gchandle_new(pack, false);
    if (old_root)
        il2cpp.gchandle_free(old_root);
    g_pack = pack;
    return pack;
}

static int can_build(void)
{
    if (!resolve())
        return 0;
    if (!g_characteristics || !g_environments) {
        LOG("levels: no %s yet, can't build levels",
            !g_characteristics ? "BeatmapCharacteristicCollection" : "EnvironmentsListModel");
        return 0;
    }
    return 1;
}

static void build_playlist_packs(void *model);

static void *build_pack(void *levels_model, Library *lib)
{
    if (lib->count == 0 || !can_build())
        return NULL;
    void *loader = AT(levels_model, 0x28, void *); // BeatmapLevelsModel.levelLoader (BeatmapLevelLoader)
    g_audio_loader = loader ? AT(loader, 0x30, void *) : NULL; // BeatmapLevelLoader._audioClipAsyncLoader
    if (!g_audio_loader || !g_sprite_loader)
        LOG("levels: warning: no %s, previews won't load", !g_audio_loader ? "AudioClipAsyncLoader" : "SpriteAsyncLoader");

    uint64_t t0 = sceKernelGetProcessTime();
    int *map_level = calloc((size_t)lib->count, sizeof(int)), built;
    if (!map_level)
        return NULL;
    Il2CppArray *levels = build_levels(lib, map_level, &built);
    int n = array_len(levels);
    if (n == 0) {
        LOG("levels: no level could be built from %d maps", lib->count);
        free(map_level);
        return NULL;
    }
    if (!make_pack(levels)) {
        free(map_level);
        return NULL;
    }
    g_lib = lib;
    g_map_level = map_level;
    api_set_library(lib);
    build_playlist_packs(levels_model);
    LOG("levels: pack %s: %d levels from %d maps, built in %u ms", PACK_ID, n, lib->count,
        (unsigned)((sceKernelGetProcessTime() - t0) / 1000));
    return g_pack;
}

// --- Playlist packs ----------------------------------------------------------------------------------------------
// One pack per playlist (library.h Playlist), after the Custom Levels pack in the Custom Levels tab, as PlaylistManager
// shows them on PC. Its levels: the playlist's songs that are installed (custom levels from our pack by id, built-in
// levels from the game's repository), in the file's order, without duplicates. Its cover: the playlist's image as a
// Sprite, made once per file version and destroyed when the file goes or changes. A playlist without an image gets
// no cover (the game's Custom Levels icon). Main thread.

#define PLAYLIST_PACK_PREFIX "custom_levelpack_Playlist_" // + the file's path under CM_PLAYLISTS_DIR

#define RVA_LOAD_IMAGE         0x02EA1310 // ImageConversion.LoadImage(Texture2D, byte[], bool markNonReadable)
#define RVA_TEXTURE2D_CTOR4    0x02E3DC80 // Texture2D(int, int, TextureFormat, bool mipChain)
#define RVA_TEXTURE2D_APPLY2   0x02E3EA10 // Texture2D.Apply(bool updateMipmaps, bool makeNoLongerReadable)
#define RVA_READ_PIXELS4       0x02E3EF70 // Texture2D.ReadPixels(Rect, int, int, bool recalculateMipMaps)
#define RVA_RT_GET_TEMPORARY   0x02E47B90 // RenderTexture.GetTemporary(int, int, int)
#define RVA_RT_RELEASE_TEMP    0x02E45050 // RenderTexture.ReleaseTemporary(RenderTexture)
#define RVA_RT_GET_ACTIVE      0x02E44770
#define RVA_RT_SET_ACTIVE      0x02E447C0
#define RVA_GRAPHICS_BLIT      0x02E0C110 // Graphics.Blit(Texture, RenderTexture)
#define COVER_MAX              256        // covers are scaled down to this: a 1024x1024 PNG would take 11 MB
#define TEXTURE_FORMAT_RGBA32  4
#define RVA_OBJECT_DESTROY     0x02E6AE20

static Il2CppArray *g_playlist_packs; // BeatmapLevelPack[], rooted by g_playlist_root
static uint32_t g_playlist_root;

typedef struct {
    char path[256];
    unsigned long long stamp;
    uint32_t sprite, texture; // gchandles, 0 if none
    int used;
} PlaylistCover;

static PlaylistCover *g_covers;
static int g_cover_count;

static struct {
    int tried, ok;
    const MethodInfo *texture_ctor, *load_image, *sprite_create, *destroy, *get_width, *get_height, *level_by_id;
    const MethodInfo *texture_ctor4, *apply2, *read_pixels, *get_temporary, *release_temporary, *get_active,
        *set_active, *blit;
    Il2CppClass *texture, *byte;
} P;

static int resolve_playlists(void)
{
    if (P.tried)
        return P.ok;
    P.tried = 1;
    P.texture = bridge_find_class(NULL, "UnityEngine", "Texture2D");
    P.byte = bridge_find_class(NULL, "System", "Byte");
    P.texture_ctor = bridge_find_method_rva(NULL, "UnityEngine", "Texture2D", RVA_TEXTURE2D_CTOR);
    P.texture_ctor4 = bridge_find_method_rva(NULL, "UnityEngine", "Texture2D", RVA_TEXTURE2D_CTOR4);
    P.apply2 = bridge_find_method_rva(NULL, "UnityEngine", "Texture2D", RVA_TEXTURE2D_APPLY2);
    P.read_pixels = bridge_find_method_rva(NULL, "UnityEngine", "Texture2D", RVA_READ_PIXELS4);
    P.get_temporary = bridge_find_method_rva(NULL, "UnityEngine", "RenderTexture", RVA_RT_GET_TEMPORARY);
    P.release_temporary = bridge_find_method_rva(NULL, "UnityEngine", "RenderTexture", RVA_RT_RELEASE_TEMP);
    P.get_active = bridge_find_method_rva(NULL, "UnityEngine", "RenderTexture", RVA_RT_GET_ACTIVE);
    P.set_active = bridge_find_method_rva(NULL, "UnityEngine", "RenderTexture", RVA_RT_SET_ACTIVE);
    P.blit = bridge_find_method_rva(NULL, "UnityEngine", "Graphics", RVA_GRAPHICS_BLIT);
    P.load_image = bridge_find_method_rva(NULL, "UnityEngine", "ImageConversion", RVA_LOAD_IMAGE);
    P.sprite_create = bridge_find_method_rva(NULL, "UnityEngine", "Sprite", RVA_SPRITE_CREATE);
    P.destroy = bridge_find_method_rva(NULL, "UnityEngine", "Object", RVA_OBJECT_DESTROY);
    P.get_width = bridge_find_method(NULL, "UnityEngine", "Texture", "get_width", 0);
    P.get_height = bridge_find_method(NULL, "UnityEngine", "Texture", "get_height", 0);
    P.level_by_id = bridge_find_method(NULL, "", "BeatmapLevelsRepository", "GetBeatmapLevelById", 1);
    P.ok = P.texture && P.byte && P.texture_ctor && P.load_image && P.sprite_create && P.destroy && P.get_width &&
           P.get_height && P.level_by_id && P.texture_ctor4 && P.apply2 && P.read_pixels && P.get_temporary &&
           P.release_temporary && P.get_active && P.set_active && P.blit;
    LOG("levels: playlist methods %s", P.ok ? "found" : "missing: playlists without covers or built-in levels");
    return P.ok;
}

static void destroy_handle(uint32_t *handle)
{
    if (!*handle)
        return;
    void *obj = il2cpp.gchandle_get_target(*handle);
    if (obj && P.destroy) {
        void *args[1] = {obj};
        call("Object.Destroy", P.destroy, NULL, args);
    }
    il2cpp.gchandle_free(*handle);
    *handle = 0;
}

static int texture_size(void *texture, int *w, int *h)
{
    Il2CppObject *bw = call("Texture.get_width", P.get_width, texture, NULL);
    Il2CppObject *bh = call("Texture.get_height", P.get_height, texture, NULL);
    *w = bw ? *(int32_t *)il2cpp.object_unbox(bw) : 0;
    *h = bh ? *(int32_t *)il2cpp.object_unbox(bh) : 0;
    return *w > 0 && *h > 0;
}

// A texture without mipmaps (and so without their memory).
static void *new_texture(int w, int h)
{
    void *texture = il2cpp.object_new(P.texture);
    int32_t width = w, height = h, format = TEXTURE_FORMAT_RGBA32;
    uint8_t mip_chain = 0;
    void *args[4] = {&width, &height, &format, &mip_chain};
    call("Texture2D..ctor", P.texture_ctor4, texture, args);
    return g_err[0] ? NULL : texture;
}

// Scales texture down to fit max on the GPU (Blit into a temporary RenderTexture, read back into a small texture).
// Returns the small texture (readable from the CPU only if readable), or NULL.
static void *scale_down_to(void *texture, int w, int h, int max, int readable)
{
    int big = w > h ? w : h;
    int32_t sw = w * max / big, sh = h * max / big, depth = 0;
    if (sw < 1) sw = 1;
    if (sh < 1) sh = 1;
    void *small = new_texture(sw, sh);
    if (!small)
        return NULL;
    uint32_t small_root = il2cpp.gchandle_new(small, false);
    void *temp_args[3] = {&sw, &sh, &depth};
    void *rt = call("RenderTexture.GetTemporary", P.get_temporary, NULL, temp_args);
    if (!rt) {
        destroy_handle(&small_root);
        return NULL;
    }
    void *blit_args[2] = {texture, rt};
    call("Graphics.Blit", P.blit, NULL, blit_args);
    void *previous = call("RenderTexture.get_active", P.get_active, NULL, NULL);
    void *active_args[1] = {rt};
    call("RenderTexture.set_active", P.set_active, NULL, active_args);
    struct { float x, y, w, h; } rect = {0, 0, (float)sw, (float)sh};
    int32_t zero = 0;
    uint8_t no = 0, yes = 1;
    void *read_args[4] = {&rect, &zero, &zero, &no};
    call("Texture2D.ReadPixels", P.read_pixels, small, read_args);
    void *apply_args[2] = {&no, readable ? &no : &yes}; // no mipmaps; drop the CPU copy unless wanted
    call("Texture2D.Apply", P.apply2, small, apply_args);
    active_args[0] = previous;
    call("RenderTexture.set_active", P.set_active, NULL, active_args);
    void *release_args[1] = {rt};
    call("RenderTexture.ReleaseTemporary", P.release_temporary, NULL, release_args);
    il2cpp.gchandle_free(small_root);
    return small;
}

static void *make_cover(const Playlist *p)
{
    if (!p->image || !P.ok)
        return NULL;
    void *texture = new_texture(2, 2);
    if (!texture)
        return NULL;
    uint32_t texture_root = il2cpp.gchandle_new(texture, false);
    Il2CppArray *bytes = il2cpp.array_new(P.byte, (uintptr_t)p->image_len);
    memcpy(bridge_array_data(bytes), p->image, p->image_len);
    int w = 0, h = 0;
    // Small images are kept as they are, made non-readable at once; big ones stay readable until scaled down.
    uint8_t small_file = p->image_len < 64 * 1024;
    void *load_args[3] = {texture, bytes, &small_file};
    Il2CppObject *ok = call("ImageConversion.LoadImage", P.load_image, NULL, load_args);
    if (!ok || !*(uint8_t *)il2cpp.object_unbox(ok) || !texture_size(texture, &w, &h)) {
        LOG("levels: playlist %s: its image can't be decoded", p->path);
        destroy_handle(&texture_root);
        return NULL;
    }
    if (w > COVER_MAX || h > COVER_MAX) {
        void *small = scale_down_to(texture, w, h, COVER_MAX, 0);
        destroy_handle(&texture_root); // the full-size texture
        if (!small) {
            LOG("levels: playlist %s: its %dx%d image can't be scaled down", p->path, w, h);
            return NULL;
        }
        texture = small;
        texture_root = il2cpp.gchandle_new(texture, false);
        texture_size(texture, &w, &h);
    } else if (!small_file) {
        uint8_t no = 0, yes = 1;
        void *apply_args[2] = {&no, &yes};
        call("Texture2D.Apply", P.apply2, texture, apply_args);
    }
    struct { float x, y, w, h; } rect = {0, 0, (float)w, (float)h};
    struct { float x, y; } pivot = {0.5f, 0.5f};
    void *create_args[3] = {texture, &rect, &pivot};
    void *sprite = call("Sprite.Create", P.sprite_create, NULL, create_args);
    if (!sprite) {
        destroy_handle(&texture_root);
        return NULL;
    }
    PlaylistCover *c = realloc(g_covers, sizeof(*c) * (size_t)(g_cover_count + 1));
    if (!c) {
        destroy_handle(&texture_root);
        return NULL;
    }
    g_covers = c;
    c = &g_covers[g_cover_count++];
    memset(c, 0, sizeof(*c));
    snprintf(c->path, sizeof(c->path), "%s", p->path);
    c->stamp = p->stamp;
    c->sprite = il2cpp.gchandle_new(sprite, false);
    c->texture = texture_root;
    c->used = 1;
    return sprite;
}

// The cover of p: kept from before if the file is unchanged, else made.
static void *playlist_cover(const Playlist *p)
{
    for (int i = 0; i < g_cover_count; i++)
        if (g_covers[i].stamp == p->stamp && strcmp(g_covers[i].path, p->path) == 0) {
            g_covers[i].used = 1;
            return il2cpp.gchandle_get_target(g_covers[i].sprite);
        }
    return make_cover(p);
}

// Destroys the covers no playlist uses any more.
static void drop_unused_covers(void)
{
    int k = 0;
    for (int i = 0; i < g_cover_count; i++) {
        if (g_covers[i].used) {
            g_covers[i].used = 0;
            g_covers[k++] = g_covers[i];
        } else {
            destroy_handle(&g_covers[i].sprite);
            destroy_handle(&g_covers[i].texture);
        }
    }
    g_cover_count = k;
}

void *levels_scale_texture(void *texture, int max, int readable)
{
    int w = 0, h = 0;
    if (!texture || !resolve_playlists() || !texture_size(texture, &w, &h))
        return NULL;
    return scale_down_to(texture, w, h, max, readable);
}

void levels_destroy_object(void *obj)
{
    if (obj && P.destroy) {
        void *args[1] = {obj};
        call("Object.Destroy", P.destroy, NULL, args);
    }
}

int levels_set_cover(void *preview_data, const char *path)
{
    // The path as the constructor stores it (rootPath "file://" joined with the escaped path): from a throwaway object.
    void *args[5] = {g_sprite_loader, g_audio_loader, str("file://"), uri_path(path), uri_path(path)};
    void *probe = new_object(R.preview, 5, args);
    Il2CppString *joined = probe ? AT(probe, 0x20, Il2CppString *) : NULL; // _coverSpritePath
    if (!joined || !preview_data)
        return -1;
    set_ref(preview_data, 0x20, joined);
    return 0;
}

typedef struct { const char *id; int level; } IdIndex;

static int cmp_id_index(const void *a, const void *b) { return strcmp(((const IdIndex *)a)->id, ((const IdIndex *)b)->id); }

// Builds g_playlist_packs from g_lib's playlists, with g_pack's levels and the model's repository for built-in levels.
static void build_playlist_packs(void *model)
{
    resolve_playlists();
    int count = g_lib ? g_lib->playlist_count : 0;
    Il2CppArray *levels_all = AT(g_pack, 0x40, Il2CppArray *);
    IdIndex *index = calloc((size_t)(g_lib && g_lib->count ? g_lib->count : 1), sizeof(IdIndex));
    int n_index = 0;
    for (int i = 0; index && g_lib && i < g_lib->count; i++)
        if (g_map_level[i] >= 0)
            index[n_index++] = (IdIndex){g_lib->maps[i].level_id, g_map_level[i]};
    if (n_index > 1)
        qsort(index, (size_t)n_index, sizeof(IdIndex), cmp_id_index);
    void *repo = model ? AT(model, 0x58, void *) : NULL; // _allExistingBeatmapLevelsRepository

    Il2CppArray *packs = il2cpp.array_new(R.pack, (uintptr_t)count);
    uint32_t packs_root = il2cpp.gchandle_new((Il2CppObject *)packs, false);
    int songs = 0, found = 0;
    for (int i = 0; i < count; i++) {
        Playlist *p = &g_lib->playlists[i];
        Il2CppArray *levels = il2cpp.array_new(R.level, (uintptr_t)(p->song_count ? p->song_count : 1));
        uint32_t levels_root = il2cpp.gchandle_new((Il2CppObject *)levels, false);
        int n = 0;
        for (int k = 0; k < p->song_count; k++) {
            void *level = NULL;
            if (strncmp(p->songs[k], "custom_level_", 13) == 0) {
                IdIndex key = {p->songs[k], 0};
                IdIndex *hit = index && n_index ? bsearch(&key, index, (size_t)n_index, sizeof(IdIndex), cmp_id_index) : NULL;
                level = hit ? array_at(levels_all, hit->level) : NULL;
            } else if (repo && P.level_by_id) {
                void *args[1] = {str(p->songs[k])};
                level = call("BeatmapLevelsRepository.GetBeatmapLevelById", P.level_by_id, repo, args);
            }
            for (int j = 0; level && j < n; j++)
                if (array_at(levels, j) == level)
                    level = NULL; // already in this playlist
            if (level)
                bridge_array_set_ref(levels, (uintptr_t)n++, level);
        }
        songs += p->song_count;
        found += n;
        Il2CppArray *exact = il2cpp.array_new(R.level, (uintptr_t)n);
        for (int k = 0; k < n; k++)
            bridge_array_set_ref(exact, (uintptr_t)k, array_at(levels, k));
        il2cpp.gchandle_free(levels_root);
        char id[320];
        snprintf(id, sizeof(id), "%s%s", PLAYLIST_PACK_PREFIX, p->path);
        void *cover = playlist_cover(p);
        free(p->image); // the cover is made (or failed): the bytes aren't needed again
        p->image = NULL;
        p->image_len = 0;
        int32_t buy_option = 0, content_rating = 1;
        void *args[8] = {str(id), str(p->title), str(p->title), cover, cover, &buy_option, exact, &content_rating};
        void *pack = new_object(R.pack, 8, args);
        if (pack)
            bridge_array_set_ref(packs, (uintptr_t)i, pack);
    }
    // Packs that failed leave a hole: compact.
    int k = 0;
    for (int i = 0; i < count; i++)
        if (array_at(packs, i))
            k++;
    Il2CppArray *result = il2cpp.array_new(R.pack, (uintptr_t)k);
    for (int i = 0, j = 0; i < count; i++)
        if (array_at(packs, i))
            bridge_array_set_ref(result, (uintptr_t)j++, array_at(packs, i));
    il2cpp.gchandle_free(packs_root);
    free(index);
    uint32_t old_root = g_playlist_root;
    g_playlist_root = il2cpp.gchandle_new((Il2CppObject *)result, false);
    if (old_root)
        il2cpp.gchandle_free(old_root);
    g_playlist_packs = result;
    drop_unused_covers();
    if (count)
        LOG("levels: %d playlist packs, %d of %d songs installed", k, found, songs);
}

// 1 if the two libraries' playlists differ (files added, removed or changed).
static int playlists_differ(const Library *a, const Library *b)
{
    if (!a || !b || a->playlist_count != b->playlist_count)
        return 1;
    for (int i = 0; i < a->playlist_count; i++)
        if (a->playlists[i].stamp != b->playlists[i].stamp || strcmp(a->playlists[i].path, b->playlists[i].path) != 0)
            return 1;
    return 0;
}

static int is_our_pack(void *pack)
{
    char id[64];
    Il2CppString *s = pack ? AT(pack, 0x10, Il2CppString *) : NULL; // packID
    if (!s)
        return 0;
    utf8(s, id, sizeof(id));
    return strcmp(id, PACK_ID) == 0 || strncmp(id, PLAYLIST_PACK_PREFIX, strlen(PLAYLIST_PACK_PREFIX)) == 0;
}

// --- H2: BeatmapLevelsModel.LoadAllBeatmapLevelPacks, post ---------------------------------------------------
// Adds the pack to the loaded (+0x50) and existing (+0x58) repositories, as PC does with its custom repository,
// and makes its levels and the pack always owned (BeatmapLevelsEntitlementModel +0x18 / +0x20), as PC's
// "custom_level_" checks did. A reload puts the new pack in place of the old one.

static void add_to_repository(void *model, int off)
{
    void *repo = AT(model, off, void *);
    Il2CppArray *old = repo ? AT(repo, 0x10, Il2CppArray *) : NULL; // _beatmapLevelPacks
    int n = array_len(old), n_playlists = array_len(g_playlist_packs), k = 0, theirs = 0;
    for (int i = 0; i < n; i++)
        theirs += !is_our_pack(array_at(old, i));
    // The game's packs keep their places; ours (the Custom Levels pack, then the playlists) come after them.
    Il2CppArray *packs = il2cpp.array_new(R.pack, (uintptr_t)(theirs + 1 + n_playlists));
    for (int i = 0; i < n; i++)
        if (!is_our_pack(array_at(old, i)))
            bridge_array_set_ref(packs, (uintptr_t)k++, array_at(old, i));
    bridge_array_set_ref(packs, (uintptr_t)k++, g_pack);
    for (int i = 0; i < n_playlists; i++)
        bridge_array_set_ref(packs, (uintptr_t)k++, array_at(g_playlist_packs, i));
    void *args[1] = {packs};
    void *new_repo = new_object(R.repository, 1, args);
    if (new_repo)
        set_ref(model, off, new_repo);
}

static void hash_set_add(void *set, Il2CppString *s)
{
    static const MethodInfo *add;
    if (!add)
        add = method_of(bridge_object_class(set), "Add", 1);
    void *args[1] = {s};
    call("HashSet<string>.Add", add, set, args);
}

static void make_owned(void *model)
{
    void *entitlements = AT(model, 0x48, void *);
    void *level_ids = entitlements ? AT(entitlements, 0x18, void *) : NULL;
    void *pack_ids = entitlements ? AT(entitlements, 0x20, void *) : NULL;
    if (!level_ids || !pack_ids) {
        LOG("levels: no entitlement sets on BeatmapLevelsModel");
        return;
    }
    Il2CppArray *levels = AT(g_pack, 0x40, Il2CppArray *); // BeatmapLevelPack._beatmapLevels
    for (int i = 0; i < array_len(levels); i++)
        hash_set_add(level_ids, AT(array_at(levels, i), 0x18, Il2CppString *)); // BeatmapLevel.levelID
    hash_set_add(pack_ids, AT(g_pack, 0x10, Il2CppString *));                 // BeatmapLevelPack.packID
    for (int i = 0; i < array_len(g_playlist_packs); i++)
        hash_set_add(pack_ids, AT(array_at(g_playlist_packs, i), 0x10, Il2CppString *));
}

static method0_fn orig_load_all_packs;

static void add_pack_to_model(void *model)
{
    add_to_repository(model, 0x50); // _allLoadedBeatmapLevelsRepository
    add_to_repository(model, 0x58); // _allExistingBeatmapLevelsRepository
    make_owned(model);
    LOG("levels: BeatmapLevelsModel %p: pack added", model);
}

// Objects kept for a reload (rooted, one entry per object): the BeatmapLevelsModels (H2) and the
// LevelFilteringNavigationControllers (H3).
#define MAX_KEPT 4
typedef struct {
    uint32_t handles[MAX_KEPT];
    int count;
} KeptList;

static KeptList g_models, g_navs;

static void keep_object(KeptList *list, void *obj)
{
    for (int i = 0; i < list->count; i++)
        if (il2cpp.gchandle_get_target(list->handles[i]) == obj)
            return;
    if (list->count < MAX_KEPT)
        list->handles[list->count++] = il2cpp.gchandle_new(obj, false);
}

// Builds the pack once the startup scan is done (waiting up to wait_ms for it). Returns 1 when the pack exists.
static int ensure_pack(void *model, uint32_t wait_ms)
{
    if (g_pack || g_pack_tried)
        return g_pack != NULL;
    Library *lib = (Library *)library_wait(wait_ms);
    if (!lib)
        return 0;
    g_pack_tried = 1;
    build_pack(model, lib);
    return g_pack != NULL;
}

static void hook_load_all_packs(void *self, const MethodInfo *mi)
{
    orig_load_all_packs(self, mi);
    int waiting = g_models.count > 0 && !g_pack_tried; // a model already waits: don't wait again
    keep_object(&g_models, self);
    if (ensure_pack(self, waiting ? 0 : LIBRARY_WAIT_MS))
        add_pack_to_model(self);
    else if (!g_pack_tried)
        LOG("levels: the library scan is still running; custom levels come when Solo opens");
}

// The scan finished after the game loaded its packs: build ours now and give it to those models.
static void add_late_pack(void)
{
    if (g_pack || g_pack_tried || !g_models.count)
        return;
    if (!ensure_pack(il2cpp.gchandle_get_target(g_models.handles[0]), 0))
        return; // still scanning: try again next time
    for (int i = 0; i < g_models.count; i++) {
        void *model = il2cpp.gchandle_get_target(g_models.handles[i]);
        if (g_pack && model)
            add_pack_to_model(model);
    }
}

// --- H3: LevelFilteringNavigationController.SetupBeatmapLevelPacks, post -----------------------------------------
// What the stubbed UpdateCustomSongs would have done: the Custom Songs list (+0x158), all packs (+0x168) and the
// search view's packs. With +0x158 set, the stub never runs. Opening Solo also starts a rescan (reload below).

static void set_custom_packs(void *nav)
{
    int n_playlists = array_len(g_playlist_packs);
    Il2CppArray *custom = il2cpp.array_new(R.pack, (uintptr_t)(1 + n_playlists));
    bridge_array_set_ref(custom, 0, g_pack);
    for (int i = 0; i < n_playlists; i++)
        bridge_array_set_ref(custom, (uintptr_t)(1 + i), array_at(g_playlist_packs, i));
    set_ref(nav, 0x158, custom); // _customLevelPacks
    Il2CppArray *ost = AT(nav, 0x148, Il2CppArray *), *music = AT(nav, 0x150, Il2CppArray *);
    int n_ost = array_len(ost), n_music = array_len(music), k = 0;
    Il2CppArray *all = il2cpp.array_new(R.pack, (uintptr_t)(n_ost + n_music + 1));
    for (int i = 0; i < n_ost; i++)
        bridge_array_set_ref(all, (uintptr_t)k++, array_at(ost, i));
    for (int i = 0; i < n_music; i++)
        bridge_array_set_ref(all, (uintptr_t)k++, array_at(music, i));
    bridge_array_set_ref(all, (uintptr_t)k, g_pack);
    set_ref(nav, 0x168, all); // _allBeatmapLevelPacks
    void *search = AT(nav, 0xC8, void *); // _levelSearchViewController
    if (search)
        set_ref(search, 0x150, all); // LevelSearchViewController._beatmapLevelPacks
}

static void request_reload(const char *why);

static method0_fn orig_setup_packs;

static void hook_setup_packs(void *self, const MethodInfo *mi)
{
    add_late_pack();
    orig_setup_packs(self, mi);
    if (!g_pack || !AT(self, 0x119, uint8_t)) // _enableCustomLevels
        return;
    keep_object(&g_navs, self);
    set_custom_packs(self);
    request_reload(NULL);
}

// --- Reload: rescan the folder in the background, then rebuild what changed (main thread, from the tick) ----------
// Started when Solo opens (above) and when a file CM_RELOAD_REQUEST appears (other plugins, scripts: write it, and
// CustomMaps deletes it and reloads). New and changed maps get built; the others keep their levels. If anything
// changed, the new pack replaces the old one in the models and the Solo lists, and a Solo list on screen is shown
// again (PC UpdateCustomSongs).

#define CM_RELOAD_REQUEST CM_DATA_DIR "/reload"
#define RELOAD_POLL_US 1000000ull       // how often the tick looks for CM_RELOAD_REQUEST
#define RELOAD_MIN_GAP_US 5000000ull    // a Solo open right after a scan doesn't scan again

static int g_reload_wanted;
static uint64_t g_last_scan_us, g_last_poll_us;

static void request_reload(const char *why)
{
    if (why) {
        LOG("levels: reload requested (%s)", why);
        g_reload_wanted = 2; // explicit: always
    } else if (!g_reload_wanted && sceKernelGetProcessTime() - g_last_scan_us >= RELOAD_MIN_GAP_US) {
        g_reload_wanted = 1;
    }
}

static void refresh_navs(void)
{
    static const MethodInfo *update_content, *get_category;
    if (!update_content) {
        update_content = bridge_find_method(NULL, "", "LevelFilteringNavigationController",
                                            "UpdateSecondChildControllerContent", 1);
        get_category = bridge_find_method(NULL, "", "LevelFilteringNavigationController", "get_selectedLevelCategory", 0);
    }
    for (int i = 0; i < g_navs.count; i++) {
        void *nav = il2cpp.gchandle_get_target(g_navs.handles[i]);
        if (!nav || !AT(nav, 0x158, void *))
            continue;
        set_custom_packs(nav);
        if (!AT(nav, 0x69, uint8_t) || AT(nav, 0x6A, uint8_t) || !update_content || !get_category)
            continue; // ViewController._isActivated, _isInTransition: shown when Solo opens next
        Il2CppObject *category = call("get_selectedLevelCategory", get_category, nav, NULL);
        if (!category)
            continue;
        int32_t c = *(int32_t *)il2cpp.object_unbox(category);
        void *args[1] = {&c};
        call("UpdateSecondChildControllerContent", update_content, nav, args);
    }
}

static void apply_rescan(Library *lib)
{
    g_last_scan_us = sceKernelGetProcessTime();
    if (lib->out_of_memory) {
        // Never drop maps because memory ran short: keep the list as it is (the next reload scans again).
        LOG("levels: reload: %d maps or playlists couldn't be read (out of memory), keeping the current list",
            lib->out_of_memory);
        library_free(lib);
        return;
    }
    if (!g_pack || !can_build()) {
        library_free(lib);
        return;
    }
    uint64_t t0 = sceKernelGetProcessTime();
    int *map_level = calloc((size_t)(lib->count ? lib->count : 1), sizeof(int)), built;
    if (!map_level || library_borrow_info(lib, g_lib) != 0) {
        LOG("levels: reload: %s, keeping the current list", map_level ? "a borrowed Info.dat is missing" : "out of memory");
        free(map_level);
        library_free(lib);
        return;
    }
    Il2CppArray *old_levels = AT(g_pack, 0x40, Il2CppArray *);
    Il2CppArray *levels = build_levels(lib, map_level, &built);
    int n = array_len(levels), changed = n != array_len(old_levels), removed = 0;
    for (int i = 0; i < n && !changed; i++)
        changed = array_at(levels, i) != array_at(old_levels, i);
    for (int i = 0; i < g_lib->count; i++)
        removed += g_map_level[i] >= 0 && find_map(lib, g_lib->maps[i].folder) < 0;
    int playlists_changed = playlists_differ(g_lib, lib);
    if (!changed && !playlists_changed) {
        free(map_level);
        library_return_info(lib, g_lib);
        library_free(lib);
        return;
    }
    if (changed && (n == 0 || !make_pack(levels))) {
        LOG("levels: reload: %s, keeping the old pack", n == 0 ? "no level could be built" : "no pack");
        free(map_level);
        library_return_info(lib, g_lib);
        library_free(lib);
        return;
    }
    Library *old_lib = g_lib;
    int *old_map_level = g_map_level;
    g_lib = lib;
    g_map_level = map_level;
    api_set_library(lib);
    build_playlist_packs(g_models.count ? il2cpp.gchandle_get_target(g_models.handles[0]) : NULL);
    for (int i = 0; i < g_models.count; i++) {
        void *model = il2cpp.gchandle_get_target(g_models.handles[i]);
        if (model)
            add_pack_to_model(model);
    }
    refresh_navs();
    library_free(old_lib);
    free(old_map_level);
    LOG("levels: reload: %d levels (%d maps built, %d removed, %d Info.dat moved over)%s in %u ms", n, built,
        removed, lib->borrowed,
        playlists_changed ? ", playlists changed" : "",
        (unsigned)((sceKernelGetProcessTime() - t0) / 1000));
}

// --- Tick: Zenject MonoKernel.Update, post (every frame, main thread; TickableManager.Update is inlined into it) --

static method0_fn orig_tick;

static volatile int g_api_reload; // custommaps_request_reload was called

int custommaps_request_reload(void)
{
    __atomic_store_n(&g_api_reload, 1, __ATOMIC_RELEASE);
    return 0;
}

static void hook_tick(void *self, const MethodInfo *mi)
{
    orig_tick(self, mi);
    memlog_tick();
    covers_tick();
    if (!g_pack)
        return; // nothing to reload into before the first pack
    if (__atomic_exchange_n(&g_api_reload, 0, __ATOMIC_ACQ_REL))
        request_reload("custommaps_request_reload");
    uint64_t now = sceKernelGetProcessTime();
    if (now - g_last_poll_us >= RELOAD_POLL_US) {
        g_last_poll_us = now;
        if (fs_is_file(CM_RELOAD_REQUEST)) {
            fs_remove(CM_RELOAD_REQUEST);
            request_reload(CM_RELOAD_REQUEST);
        }
    }
    Library *lib = library_rescan_take();
    if (lib)
        apply_rescan(lib);
    else if (g_reload_wanted && !library_rescan_running() && library_rescan_start(g_lib))
        g_reload_wanted = 0;
}

// --- Suggested and required mods (SongCore ProcessBeatmapRequirements) -------------------------------------------
// A difficulty lists the mods it needs in _customData._requirements (v4: customData.requirements). Mods say they're
// there with custommaps_register_capability (custommaps.h; no plugin can reach it yet); names match exactly, as in
// SongCore. When Play (or
// Practice's Play) is pressed on a difficulty whose required mods aren't all registered, the game's own dialog (the
// one it uses for the 360° notice, StartLevelOrShow360Prompt) asks first: Play anyway starts the level, Cancel
// closes the dialog. Suggestions never ask.
//
// Before that, the off-grid check: a difficulty whose notes or bombs (or arc/chain heads) lie outside the 4x3 grid
// crashes the game while the level loads (seen with Mope Mope, a Noodle Extensions map: IL2CPP threadpool worker,
// null read). Such a difficulty gets a one-button dialog instead, unless a plugin turned the check off
// (custommaps_set_off_grid_check). Arc and chain tails off the grid play fine (Accelerate Lawless, Inertia).

static int has_capability(const char *name) { return api_has_capability(name); }

static volatile int g_off_grid_check = 1;

int custommaps_set_off_grid_check(int enabled)
{
    int was = g_off_grid_check;
    g_off_grid_check = enabled ? 1 : 0;
    if (was != g_off_grid_check)
        LOG("levels: off-grid check turned %s by another plugin", enabled ? "on" : "off");
    return was;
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
        if (r->type != JSON_STRING || has_capability(r->str))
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

// Off-grid notes in a beatmap file, or -1 if it can't be read or parsed.
static int beatmap_off_grid(const char *path)
{
    char *text = NULL;
    size_t len = 0;
    if (fs_read_file(path, &text, &len) != 0)
        return -1;
    int n = scan_off_grid(text, len);
    free(text);
    return n;
}

typedef void (*start_prompt_fn)(void *self, void *before_scene_switch, uint8_t practice, const MethodInfo *mi);
typedef void (*prompt_answer_fn)(void *closure, int32_t button, const MethodInfo *mi);
static start_prompt_fn orig_start_prompt;
static prompt_answer_fn orig_prompt_answer;

static struct {
    Il2CppClass *closure;  // SinglePlayerLevelSelectionFlowCoordinator.<>c__DisplayClass39_0
    Il2CppClass *action;   // Action<int>
    const MethodInfo *answer, *get_key, *init, *init1, *present, *dismiss, *start_level;
    int tried, ok;
} Q;

static Il2CppClass *find_class_any(const char *name)
{
    static const char *spaces[] = {"", "HMUI"};
    for (int i = 0; i < 2; i++) {
        size_t count = 0;
        const Il2CppAssembly **assemblies = il2cpp.domain_get_assemblies(il2cpp.domain_get(), &count);
        for (size_t a = 0; a < count; a++) {
            Il2CppClass *k = il2cpp.class_from_name(il2cpp.assembly_get_image(assemblies[a]), spaces[i], name);
            if (k)
                return k;
        }
    }
    LOG("levels: class %s not found", name);
    return NULL;
}

static int resolve_prompt(void)
{
    if (Q.tried)
        return Q.ok;
    Q.tried = 1;
    Q.closure = find_class_any("SinglePlayerLevelSelectionFlowCoordinator/<>c__DisplayClass39_0");
    Il2CppClass *dialog = find_class_any("SimpleDialogPromptViewController");
    FieldInfo *f = dialog ? il2cpp.class_get_field_from_name(dialog, "_didFinishAction") : NULL;
    Q.action = f ? il2cpp.class_from_type(il2cpp.field_get_type(f)) : NULL;
    Il2CppClass *flow = find_class_any("FlowCoordinator");
    Q.answer = Q.closure ? method_of(Q.closure, "<StartLevelOrShow360Prompt>b__0", 1) : NULL;
    Q.get_key = method_of(find_class_any("LevelSelectionFlowCoordinator"), "get_selectedBeatmapKey", 0);
    Q.init = method_of(dialog, "Init", 5);
    Q.init1 = method_of(dialog, "Init", 4);
    Q.present = method_of(flow, "PresentViewController", 4);
    Q.dismiss = method_of(flow, "DismissViewController", 4);
    Q.start_level = method_of(find_class_any("SinglePlayerLevelSelectionFlowCoordinator"), "StartLevel", 2);
    Q.ok = Q.closure && Q.action && Q.answer && Q.get_key && Q.init && Q.init1 && Q.present && Q.dismiss && Q.start_level;
    LOG("levels: requirement prompt %s", Q.ok ? "ready" : "unavailable (levels start without asking)");
    return Q.ok;
}

static int g_prompt_answer_hooked; // without it, Cancel would start the level: no dialog then
static void *g_prompt_closure; // the closure our dialog answers to, rooted by g_prompt_root
static int g_prompt_blocks;    // the dialog only informs (off-grid): its one button closes it
static uint32_t g_prompt_root;

// Returns 1 if it showed the dialog (the level starts from its answer), 0 to start the level now.
static int prompt_for_requirements(void *self, void *before_scene_switch, uint8_t practice)
{
    if (!g_lib || !g_prompt_answer_hooked || !resolve_prompt())
        return 0;
    Il2CppObject *boxed = call("get_selectedBeatmapKey", Q.get_key, self, NULL);
    if (!boxed)
        return 0;
    struct { void *characteristic; int32_t difficulty; int32_t pad; Il2CppString *level_id; } key =
        *(typeof(key) *)il2cpp.object_unbox(boxed);
    const LibraryMap *map = key.characteristic ? map_for_level_id(key.level_id) : NULL;
    char characteristic[64], missing[256], file[256] = "";
    if (!map)
        return 0;
    utf8(AT(key.characteristic, 0x30, Il2CppString *), characteristic, sizeof(characteristic)); // _serializedName
    int v4 = map->version_major >= 4, n_missing = 0, off_grid = 0;
    Json json;
    memset(&json, 0, sizeof(json));
    const JsonNode *entry = find_difficulty(json_parse(&json, map->info, strlen(map->info)), v4, characteristic,
                                            key.difficulty);
    if (entry) {
        n_missing = missing_requirements(entry, v4, missing, sizeof(missing));
        const char *name = json_get_str(entry, v4 ? "beatmapDataFilename" : "_beatmapFilename");
        snprintf(file, sizeof(file), "%s", name ? name : "");
    }
    json_free(&json);
    if (g_off_grid_check && file[0]) {
        char path[1024];
        snprintf(path, sizeof(path), "%s/%s/%s", CM_LEVELS_DIR, map->folder, file);
        uint64_t t0 = sceKernelGetProcessTime();
        off_grid = beatmap_off_grid(path);
        if (off_grid != 0)
            LOG("levels: %s %s: %d notes off the grid (%u ms)", map->folder, file, off_grid,
                (unsigned)((sceKernelGetProcessTime() - t0) / 1000));
        if (off_grid < 0)
            off_grid = 0; // unreadable: the game's own loader reports it
    }
    if (!n_missing && !off_grid)
        return 0;
    void *dialog = AT(self, 0x110, void *); // _safeAreaFocusedSimpleDialogPromptViewController
    if (!dialog)
        return 0;

    // The dialog's answer needs a managed Action<int>: we use the game's own closure type for its 360° prompt and
    // a delegate to its answer method, which hook_prompt_answer takes over for our closures (it never runs the
    // game's code for them).
    void *closure = new_object(Q.closure, 0, NULL);
    if (!closure)
        return 0;
    set_ref(closure, 0x10, self);                // <>4__this
    set_ref(closure, 0x18, before_scene_switch); // beforeSceneSwitchCallback
    AT(closure, 0x20, uint8_t) = practice;
    intptr_t method = (intptr_t)Q.answer;
    void *action_args[2] = {closure, &method};
    void *action = new_object(Q.action, 2, action_args);
    if (!action)
        return 0;

    char message[512];
    if (off_grid) {
        if (n_missing)
            snprintf(message, sizeof(message),
                     "This difficulty was made for %s and places notes outside the grid. The PS4 game can't load it "
                     "and would crash.", missing);
        else
            snprintf(message, sizeof(message),
                     "This difficulty places notes outside the grid. The PS4 game can't load it and would crash.");
        void *init_args[4] = {str("Can't play this difficulty"), str(message), str("OK"), action};
        call("SimpleDialogPromptViewController.Init", Q.init1, dialog, init_args);
    } else {
        snprintf(message, sizeof(message),
                 "This difficulty requires %s, which %s not installed. It might not play correctly without it.",
                 missing, strchr(missing, ',') ? "are" : "is");
        void *init_args[5] = {str("Missing mod"), str(message), str("Play anyway"), str("Cancel"), action};
        call("SimpleDialogPromptViewController.Init", Q.init, dialog, init_args);
    }
    if (g_err[0])
        return 0;
    if (g_prompt_root)
        il2cpp.gchandle_free(g_prompt_root);
    g_prompt_root = il2cpp.gchandle_new(closure, false);
    g_prompt_closure = closure;
    g_prompt_blocks = off_grid != 0;
    int32_t horizontal = 0;
    uint8_t immediately = 0;
    void *present_args[4] = {dialog, NULL, &horizontal, &immediately};
    call("FlowCoordinator.PresentViewController", Q.present, self, present_args);
    if (off_grid)
        LOG("levels: %s: not starting (notes off the grid)", map->folder);
    else
        LOG("levels: %s requires %s: asking before %s", map->folder, missing, practice ? "practice" : "play");
    return 1;
}

static void hook_start_prompt(void *self, void *before_scene_switch, uint8_t practice, const MethodInfo *mi)
{
    if (!prompt_for_requirements(self, before_scene_switch, practice))
        orig_start_prompt(self, before_scene_switch, practice, mi);
}

static void hook_prompt_answer(void *closure, int32_t button, const MethodInfo *mi)
{
    if (!closure || closure != g_prompt_closure) {
        orig_prompt_answer(closure, button, mi); // the game's own 360° notice
        return;
    }
    g_prompt_closure = NULL;
    if (g_prompt_blocks)
        button = 1; // OK on the off-grid notice: just close it
    void *flow = AT(closure, 0x10, void *);
    void *before_scene_switch = AT(closure, 0x18, void *);
    uint8_t practice = AT(closure, 0x20, uint8_t);
    int32_t horizontal = 0;
    uint8_t immediately = button == 0; // starting: no animation, as the game's 360° prompt does at the scene switch
    void *dismiss_args[4] = {AT(flow, 0x110, void *), &horizontal, NULL, &immediately};
    LOG("levels: requirement prompt: %s", button == 0 ? "playing anyway" : g_prompt_blocks ? "closed" : "cancelled");
    call("FlowCoordinator.DismissViewController", Q.dismiss, flow, dismiss_args);
    if (button != 0)
        return;
    void *start_args[2] = {before_scene_switch, &practice};
    call("SinglePlayerLevelSelectionFlowCoordinator.StartLevel", Q.start_level, flow, start_args);
    LOG("levels: requirement prompt: level started");
}

// --- H1: Custom Songs setting -------------------------------------------------------------------------------
// CustomLevelsSettingsAsyncInstaller.InstallBindings binds `new CustomLevelsSettings(_customLevelsEnabled)`
// (constructor inlined). On PS4 the flag comes from AppStaticSettingsSO.enableCustomLevels, which is 0. Solo's
// enableCustomLevels getter reads the bound settings, so setting the flag here enables the Custom Songs tab.

#define OFF_INSTALLER_CUSTOM_LEVELS_ENABLED 0x28 // bool CustomLevelsSettingsAsyncInstaller._customLevelsEnabled

static method0_fn orig_install_bindings;

static void hook_install_bindings(void *self, const MethodInfo *mi)
{
    uint8_t *flag = (uint8_t *)self + OFF_INSTALLER_CUSTOM_LEVELS_ENABLED;
    LOG("CustomLevelsSettingsAsyncInstaller.InstallBindings: _customLevelsEnabled %d -> 1", *flag);
    *flag = 1;
    orig_install_bindings(self, mi);
}

// ------------------------------------------------------------------------------------------------------------

static int hook_method(const char *ns, const char *klass, const char *method, int argc, void *replacement, void **orig)
{
    uintptr_t addr = bridge_method_addr(NULL, ns, klass, method, argc);
    if (!addr)
        return 1;
    char name[128];
    snprintf(name, sizeof(name), "%s::%s", klass, method);
    return hook_install(name, addr, replacement, orig) ? 0 : 1;
}

// Looks CustomMaps up the way another plugin would (custommaps.h) and calls the export it finds.
static void check_exports(void)
{
    custommaps_set_off_grid_check_fn set = (custommaps_set_off_grid_check_fn)custommaps_find("custommaps_set_off_grid_check");
    if (set != custommaps_set_off_grid_check) {
        LOG("levels: exports: custommaps_find returned %p, not %p", (void *)set, (void *)custommaps_set_off_grid_check);
        return;
    }
    LOG("levels: exports: found by name, off-grid check %s", set(1) ? "on" : "off");
    custommaps_api_version_fn version = (custommaps_api_version_fn)custommaps_find("custommaps_api_version");
    custommaps_sha1_hex_fn sha1 = (custommaps_sha1_hex_fn)custommaps_find("custommaps_sha1_hex");
    custommaps_json_parse_fn parse = (custommaps_json_parse_fn)custommaps_find("custommaps_json_parse");
    custommaps_json_root_fn root = (custommaps_json_root_fn)custommaps_find("custommaps_json_root");
    custommaps_json_get_fn get = (custommaps_json_get_fn)custommaps_find("custommaps_json_get");
    custommaps_json_free_fn free_json = (custommaps_json_free_fn)custommaps_find("custommaps_json_free");
    if (!version || !sha1 || !parse || !root || !get || !free_json || !custommaps_find("custommaps_request_reload") ||
        !custommaps_find("custommaps_delete_map")) {
        LOG("levels: exports: some of API version 2 not found");
        return;
    }
    char hex[41], err[64] = "";
    sha1("abc", 3, hex);
    static const char doc[] = "{\"docs\":[{\"id\":\"1a2b\",\"score\":0.5}]}";
    CmJson *j = parse(doc, sizeof(doc) - 1, err, sizeof(err));
    const CmJsonNode *docs = j ? get(root(j), "docs") : NULL;
    const CmJsonNode *first = docs ? docs->child : NULL;
    const CmJsonNode *id = first ? get(first, "id") : NULL;
    LOG("levels: exports: API version %d, sha1(abc) %s, json docs[0].id %s%s", version(),
        strcmp(hex, "A9993E364706816ABA3E25717850C26C9CD0D89D") == 0 ? "ok" : hex,
        id && id->type == CM_JSON_STRING ? id->str : "missing", err);
    free_json(j);
    custommaps_register_capability_fn reg = (custommaps_register_capability_fn)custommaps_find("custommaps_register_capability");
    custommaps_unregister_capability_fn unreg =
        (custommaps_unregister_capability_fn)custommaps_find("custommaps_unregister_capability");
    int r1 = reg ? reg("CustomMaps self-test") : -9, had = has_capability("CustomMaps self-test");
    int r2 = unreg ? unreg("CustomMaps self-test") : -9, r3 = unreg ? unreg("CustomMaps self-test") : -9;
    LOG("levels: exports: capability register %d, has %d, unregister %d, again %d, has %d", r1, had, r2, r3,
        has_capability("CustomMaps self-test"));
}

int levels_install_hooks(void)
{
    int failed = 0;
    check_exports();
    failed += hook_method("", "CustomLevelsSettingsAsyncInstaller", "InstallBindings", 0, (void *)hook_install_bindings,
                          (void **)&orig_install_bindings);
    failed += hook_method("", "BeatmapCharacteristicCollection", ".ctor", 2, (void *)hook_characteristics_ctor,
                          (void **)&orig_characteristics_ctor);
    failed += hook_method("", "EnvironmentsListModel", ".ctor", 1, (void *)hook_environments_ctor,
                          (void **)&orig_environments_ctor);
    failed += hook_method("", "SpriteAsyncLoader", ".ctor", 3, (void *)hook_sprite_loader_ctor,
                          (void **)&orig_sprite_loader_ctor);
    failed += hook_method("", "BeatmapLevelsModel", "LoadAllBeatmapLevelPacks", 0, (void *)hook_load_all_packs,
                          (void **)&orig_load_all_packs);
    failed += hook_method("", "LevelFilteringNavigationController", "SetupBeatmapLevelPacks", 0,
                          (void *)hook_setup_packs, (void **)&orig_setup_packs);
    failed += hook_method("", "PlatformLeaderboardsModel", "UploadScore", 11, (void *)hook_upload_score,
                          (void **)&orig_upload_score);
    failed += hook_method("", "NativePS4LeaderboardsHandler", "UploadScore", 2, (void *)hook_handler_upload,
                          (void **)&orig_handler_upload);
    failed += hook_method("Zenject", "MonoKernel", "Update", 0, (void *)hook_tick, (void **)&orig_tick);
    failed += hook_method("BGLib.Polyglot", "LocalizationModel", "TryGet", 3, (void *)hook_localization_try_get,
                          (void **)&orig_localization_try_get);
    failed += hook_method("", "BeatmapLevelLoader", "LoadBeatmapLevelDataAsync", 3, (void *)hook_load_level_data,
                          (void **)&orig_load_level_data);
    failed += hook_method("", "BeatmapLevelLoader", "CheckBeatmapLevelDataExistsAsync", 3, (void *)hook_check_level_data,
                          (void **)&orig_check_level_data);
    // Optional: without these, levels start without asking about missing mods.
    hook_method("", "SinglePlayerLevelSelectionFlowCoordinator", "StartLevelOrShow360Prompt", 2,
                (void *)hook_start_prompt, (void **)&orig_start_prompt);
    if (hook_method("", "SinglePlayerLevelSelectionFlowCoordinator/<>c__DisplayClass39_0",
                    "<StartLevelOrShow360Prompt>b__0", 1, (void *)hook_prompt_answer, (void **)&orig_prompt_answer) == 0)
        g_prompt_answer_hooked = 1;
    LOG("level hooks installed, %d failed", failed);
    return failed;
}
