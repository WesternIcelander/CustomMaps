#pragma once
// CustomMaps' interface for other GoldHEN plugins. All of it is optional: CustomMaps works without any other plugin,
// and a plugin using it should keep working when CustomMaps isn't loaded (custommaps_find returns NULL then).
//
// The functions are exports of custommaps.prx. Another plugin finds them by name with custommaps_find below
// (sceKernelDlsym on the loaded module). Plugins load in plugins.ini order, so call it once the game runs (or retry
// later) rather than in plugin_load if your plugin may load first. All functions are safe to call from any thread.
//
// Reload: after adding, changing or removing maps in /data/beatsaber/CustomLevels, a plugin calls
// custommaps_request_reload (below): CustomMaps rescans the folder and updates the Custom Levels list. Tools outside
// the console (e.g. an upload over FTP) write any content to /data/beatsaber/custommaps/reload instead, which
// CustomMaps checks once a second and deletes. During game start (until the Custom Levels pack is built, ~15 s) a
// request waits; it is handled right after.

#include <stddef.h>
#include <string.h>
#include <orbis/libkernel.h>

// The version of this interface the installed CustomMaps offers (custommaps_api_version). Version 1: everything
// below except what is marked with a later version. Check it before using what a later version adds.
#define CUSTOMMAPS_API_VERSION 4
int custommaps_api_version(void);
typedef int (*custommaps_api_version_fn)(void);

// (Version 2.) Asks CustomMaps to rescan /data/beatsaber/CustomLevels and update the Custom Levels list, on the
// game's main thread within a frame (the rescan itself takes about half a second; unchanged maps come from the hash
// cache). Any thread; requests made before the rescan starts count as one. Returns 0.
int custommaps_request_reload(void);
typedef int (*custommaps_request_reload_fn)(void);

// Deletes a custom level's folder from /data/beatsaber/CustomLevels and reloads the Custom Levels list, as the delete
// button in the level detail view does (like SongCore's Loader.DeleteSong on PC). level_id: the level's id as the game
// has it ("custom_level_<HASH>", or with "_<folder>" for a duplicate). Doesn't ask: a plugin that offers it to the
// player asks first. Any thread (the folder is deleted on the calling thread). Returns 0, or -1 if it isn't a custom
// level in the library or the folder can't be deleted.
int custommaps_delete_map(const char *level_id);
typedef int (*custommaps_delete_map_fn)(const char *level_id);

// (Version 3.) The folder of a custom level, from its level id as the game has it ("custom_level_<HASH>", or with
// "_<folder>" for a duplicate): an absolute path, e.g. /data/beatsaber/CustomLevels/<folder>. For mods that read their
// own files from the map folder (e.g. Cinema's cinema-video.json). Any thread. Returns 0, or -1 if it isn't a custom
// level in the library (built-in levels, maps not loaded yet) or out is too small.
int custommaps_level_folder(const char *level_id, char *out, size_t cap);
typedef int (*custommaps_level_folder_fn)(const char *level_id, char *out, size_t cap);

// Registers a capability: something a map can require in its difficulty's _requirements, named exactly as on PC
// (SongCore Collections.RegisterCapability), e.g. "Chroma". A difficulty that requires a capability nobody
// registered asks before it plays ("Play anyway" / "Cancel"). Any thread; at most 32. Returns 0 on success
// (registering one twice is fine).
int custommaps_register_capability(const char *name);
typedef int (*custommaps_register_capability_fn)(const char *name);

// Takes a capability back (e.g. Chroma's "Disable Chroma Events" setting, as on PC): maps that require it ask again
// before they play. Any thread. Returns 0 if it was registered, -1 if not.
int custommaps_unregister_capability(const char *name);
typedef int (*custommaps_unregister_capability_fn)(const char *name);

// The off-grid check: notes and bombs (and arc/chain heads) outside the 4x3 grid crash the PS4 game while the level
// loads, so CustomMaps refuses to start such a difficulty (Noodle Extensions / Mapping Extensions maps). A plugin that
// handles those maps turns the check off with enabled = 0. Returns the previous setting (1 = on, the default).
int custommaps_set_off_grid_check(int enabled);
typedef int (*custommaps_set_off_grid_check_fn)(int enabled);

// (Version 4.) Can this console play a difficulty of a custom level, for paths that don't go through Solo's Play
// button (which runs the same check and asks or refuses itself), e.g. a multiplayer lobby? level_id as the game has
// it ("custom_level_<HASH>", or with "_<folder>" for a duplicate); characteristic: its serialized name ("Standard",
// "OneSaber", "360Degree", ...); difficulty: BeatmapDifficulty (Easy 0 .. ExpertPlus 4).
// Returns 1 = playable; 0 = not: notes off the grid (only while the off-grid check is on), a required mod nobody
// registered, or a missing beatmap file; -1 = no such level or difficulty in the library. reason (may be NULL) gets a
// short text for a log ("" when playable). Any thread. Reads Info.dat each call (small); the off-grid scan of a
// difficulty's beatmap file (up to ~100 ms for a big file) is cached by the file's path, size and mtime, so call it
// once off the main thread (or on selection) and later calls are cheap.
int custommaps_can_play(const char *level_id, const char *characteristic, int difficulty, char *reason, size_t cap);
typedef int (*custommaps_can_play_fn)(const char *level_id, const char *characteristic, int difficulty, char *reason,
                                      size_t cap);

// Adds a button to the mod menu, the panel left of the main menu (as the mod buttons on PC). fn(context) runs on the
// game's main thread when the button is pressed; from there a mod can open its own screen. Buttons appear in the
// order they were added, the next time the main menu shows. At most 16 buttons; the label is cut at 47 bytes.
// Returns 0 on success.
typedef void (*custommaps_menu_fn)(void *context);
int custommaps_add_menu_button(const char *label, custommaps_menu_fn fn, void *context);
typedef int (*custommaps_add_menu_button_fn)(const char *label, custommaps_menu_fn fn, void *context);

// The main menu's flow coordinator (MainFlowCoordinator), for presenting a mod's own screens from a menu button's
// callback (HMUI.FlowCoordinator.PresentFlowCoordinator / PresentViewController). NULL before the main menu first
// showed. Main thread only.
void *custommaps_menu_flow_coordinator(void);
typedef void *(*custommaps_menu_flow_coordinator_fn)(void);

// The SongCore hash of a map folder (absolute path, e.g. /data/beatsaber/CustomLevels/<folder>): 40 upper-case hex
// digits, as BeatSaver's version hash. Returns 0 on success.
int custommaps_map_hash(const char *folder_path, char out_hex[41]);
typedef int (*custommaps_map_hash_fn)(const char *folder_path, char out_hex[41]);

// 1 if a map with this hash (40 hex digits, any case) was in the library at the last scan, else 0. A map copied into
// CustomLevels since then counts once the library has reloaded (see "Reload" above).
int custommaps_has_hash(const char *hex);
typedef int (*custommaps_has_hash_fn)(const char *hex);

// SHA-1 of a buffer: 40 upper-case hex digits.
void custommaps_sha1_hex(const void *data, size_t len, char out_hex[41]);
typedef void (*custommaps_sha1_hex_fn)(const void *data, size_t len, char out_hex[41]);

// JSON: parses a whole document into a read-only tree (about 24 bytes of memory per byte of text). Strings are
// decoded to UTF-8. Walk arrays and objects through child, then next; custommaps_json_get finds an object's member.
typedef enum { CM_JSON_NULL, CM_JSON_BOOL, CM_JSON_NUMBER, CM_JSON_STRING, CM_JSON_ARRAY, CM_JSON_OBJECT } CmJsonType;
typedef struct CmJsonNode {
    CmJsonType type;
    const char *key;                     // member name inside an object, else NULL
    const char *str;                     // CM_JSON_STRING
    double num;                          // CM_JSON_NUMBER, CM_JSON_BOOL (0/1)
    const struct CmJsonNode *child, *next;
} CmJsonNode;
typedef struct CmJson CmJson;
// NULL on error, with the reason in err.
CmJson *custommaps_json_parse(const char *text, size_t len, char *err, size_t errcap);
void custommaps_json_free(CmJson *json);
const CmJsonNode *custommaps_json_root(const CmJson *json);
const CmJsonNode *custommaps_json_get(const CmJsonNode *object, const char *key);
typedef CmJson *(*custommaps_json_parse_fn)(const char *text, size_t len, char *err, size_t errcap);
typedef void (*custommaps_json_free_fn)(CmJson *json);
typedef const CmJsonNode *(*custommaps_json_root_fn)(const CmJson *json);
typedef const CmJsonNode *(*custommaps_json_get_fn)(const CmJsonNode *object, const char *key);

// A raw 3-argument PS4 syscall: the result, or -1 if the kernel reported an error.
static inline long custommaps_syscall3(long number, long a, long b, long c)
{
    long result;
    unsigned char failed;
    __asm__ volatile("syscall; setc %1" : "=a"(result), "=q"(failed) : "a"(number), "D"(a), "S"(b), "d"(c)
                     : "rcx", "r8", "r9", "r10", "r11", "memory", "cc");
    return failed ? -1 : result;
}

// Address of a CustomMaps export (e.g. "custommaps_set_off_grid_check"), or NULL if custommaps.prx isn't loaded.
// sceKernelGetModuleList only lists the game's own modules, so this asks the kernel for all of them
// (dynlib_get_list, syscall 592), which includes the plugins GoldHEN loaded.
static inline void *custommaps_find(const char *symbol)
{
    OrbisKernelModule modules[512];
    size_t count = 0;
    if (custommaps_syscall3(592, (long)modules, (long)(sizeof(modules) / sizeof(modules[0])), (long)&count) != 0)
        return NULL;
    for (size_t i = 0; i < count && i < sizeof(modules) / sizeof(modules[0]); i++) {
        OrbisKernelModuleInfo info;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelGetModuleInfo(modules[i], &info) != 0 || strcmp(info.name, "custommaps.prx") != 0)
            continue;
        void *address = NULL;
        return sceKernelDlsym((int32_t)modules[i], symbol, &address) == 0 ? address : NULL;
    }
    return NULL;
}
