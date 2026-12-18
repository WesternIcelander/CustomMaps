// Gameplay differences from PC for custom levels.
//
// Wall merging: PC 1.40.6 merges obstacles (BeatmapDataObstaclesMergingTransform: a wall that follows one with the
// same line, layer, size and rotation within 0.5 s is removed, and the first one grows) only for built-in levels
// when screen displacement effects are off:
//     IsObstaclesMergingNeeded = !screenDisplacementEffectsEnabled && !levelID.StartsWith("custom_level_")
// The PS4 2.04 build dropped the level check (0x960E30: mov eax,esi; xor al,1; ret), so custom levels got merged
// walls too (reported by the Chroma session: merged walls also lose their own colors). The merging transform's only
// caller is BeatmapDataTransformHelper.CreateTransformedBeatmapData (call at 0x960CAC), which gets the level: a hook
// there notes whether the level is custom, and a hook on the merging transform returns its input for custom levels.

#include "gameplay.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bridge/hook.h"
#include "bridge/il2cpp_bridge.h"
#include "log.h"

#define BEATMAP_LEVEL_ID 0x18 // BeatmapLevel.levelID
#define CUSTOM_PREFIX    "custom_level_"

typedef void *(*transform_helper_fn)(void *beatmap_data, void *level, void *modifiers, uint8_t left_handed,
                                     int32_t filter_preset, void *intensity_options, const void *settings,
                                     const MethodInfo *mi);
typedef void *(*merge_fn)(void *beatmap_data, const MethodInfo *mi);

static transform_helper_fn orig_transform_helper;
static merge_fn orig_merge;
static int g_custom_level; // set while CreateTransformedBeatmapData runs for a custom level (main thread)
static int g_level_running; // from a level's start until the game returns to the menu (main thread)

typedef void (*scene_finish_fn)(void *self, void *setup_data, void *results, const MethodInfo *mi);
static scene_finish_fn orig_scene_finish;

int gameplay_level_running(void) { return g_level_running; }
void gameplay_note_menu(void) { g_level_running = 0; }

// MenuTransitionsHelper.HandleMainGameSceneDidFinish: a Solo/Party level ended (finished, failed or left).
static void hook_scene_finish(void *self, void *setup_data, void *results, const MethodInfo *mi)
{
    g_level_running = 0;
    orig_scene_finish(self, setup_data, results, mi);
}

static int is_custom_level(void *level)
{
    Il2CppString *id = level ? *(Il2CppString **)((uint8_t *)level + BEATMAP_LEVEL_ID) : NULL;
    char text[32];
    return id && strncmp(bridge_string_utf8(id, text, sizeof(text)), CUSTOM_PREFIX, strlen(CUSTOM_PREFIX)) == 0;
}

static void *hook_transform_helper(void *beatmap_data, void *level, void *modifiers, uint8_t left_handed,
                                   int32_t filter_preset, void *intensity_options, const void *settings,
                                   const MethodInfo *mi)
{
    int was = g_custom_level;
    g_custom_level = is_custom_level(level);
    g_level_running = 1;
    void *result = orig_transform_helper(beatmap_data, level, modifiers, left_handed, filter_preset,
                                         intensity_options, settings, mi);
    g_custom_level = was;
    return result;
}

static void *hook_merge(void *beatmap_data, const MethodInfo *mi)
{
    if (g_custom_level) {
        LOG("gameplay: custom level: walls not merged (as on PC)");
        return beatmap_data;
    }
    return orig_merge(beatmap_data, mi);
}

static int hook(const char *klass, const char *method, int argc, void *replacement, void **orig)
{
    uintptr_t addr = bridge_method_addr(NULL, "", klass, method, argc);
    char name[128];
    snprintf(name, sizeof(name), "%s::%s", klass, method);
    return addr && hook_install(name, addr, replacement, orig) ? 0 : 1;
}

int gameplay_install_hooks(void)
{
    return hook("BeatmapDataTransformHelper", "CreateTransformedBeatmapData", 7, (void *)hook_transform_helper,
                (void **)&orig_transform_helper) +
           hook("BeatmapDataObstaclesMergingTransform", "CreateTransformedData", 1, (void *)hook_merge,
                (void **)&orig_merge) +
           hook("MenuTransitionsHelper", "HandleMainGameSceneDidFinish", 2, (void *)hook_scene_finish,
                (void **)&orig_scene_finish);
}
