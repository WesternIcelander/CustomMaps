#pragma once
// Game methods CustomMaps uses, for CUSA12878 patch 2.04. They are resolved by name at runtime; the dump
// addresses (VAs in Il2cppUserAssemblies.prx, docs/ps4-custom-levels.md) are a cross-check only.

#include <stdint.h>

typedef struct GameMethod {
    const char *ns;
    const char *klass;
    const char *method;
    int argc;
    uint32_t rva_204; // dump address in patch 2.04
} GameMethod;

// Hook set (H1-H6) and the game methods the loader will call.
static const GameMethod k_game_methods[] = {
    {"", "CustomLevelsSettingsAsyncInstaller", "InstallBindings", 0, 0x009F1270},        // H1
    {"", "BeatmapLevelsModel", "LoadAllBeatmapLevelPacks", 0, 0x00986E00},                // H2
    {"", "BeatmapLevelsModel", "ReloadAllBeatmapLevelPacks", 0, 0x00987B10},
    {"", "LevelFilteringNavigationController", "SetupBeatmapLevelPacks", 0, 0x01C2FB30}, // H3
    {"", "BeatmapLevelLoader", "LoadBeatmapLevelDataAsync", 3, 0x0097A3E0},               // H4
    {"", "BeatmapLevelLoader", "CheckBeatmapLevelDataExistsAsync", 3, 0x0097A510},        // H5
    {"", "PlatformLeaderboardsModel", "UploadScore", 11, 0x009DCBA0},                     // H6
    {"", "BeatmapSaveDataHelpers", "GetVersion", 1, 0x009D22C0},
    {"", "StandardLevelInfoSaveData", "DeserializeFromJSONString", 1, 0x009D1830},
    {"BeatmapDataLoaderVersion4", "BeatmapLevelSaveDataUtils", "MigrateBeatmapLevelSaveData", 1, 0x009E79C0},
    {"Newtonsoft.Json", "JsonConvert", "DeserializeObject", 3, 0x020B4C60},
    {"", "BeatmapCharacteristicCollection", "GetBeatmapCharacteristicBySerializedName", 1, 0x0096B140},
    {"", "EnvironmentsListModel", "GetEnvironmentInfoBySerializedName", 1, 0x00963990},
    {"", "EnvironmentsListModel", "GetEnvironmentInfoBySerializedNameSafe", 1, 0x00963A20},
    {"", "BeatmapLevel", ".ctor", 17, 0x0097DA20},
    {"", "BeatmapBasicData", ".ctor", 10, 0x0097CD90},
    {"", "BeatmapLevelPack", ".ctor", 8, 0x00985280},
    {"", "BeatmapLevelsRepository", ".ctor", 1, 0x00985770},
    {"", "FileSystemBeatmapLevelData", ".ctor", 4, 0x00989B70},
    {"", "FileDifficultyBeatmap", ".ctor", 2, 0x009898D0},
    {"", "FileSystemPreviewMediaData", ".ctor", 5, 0x0098A3B0},
    {"", "EnvironmentName", ".ctor", 1, 0x00962B50},
    {"", "MediaAsyncLoader", "LoadAudioClipFromFilePathAsync", 1, 0x01D70180},
    {"", "MediaAsyncLoader", "LoadSpriteAsync", 2, 0x01D703B0},
};

// Step 2 probe hooks (log only).
#define RVA_CHARACTERISTIC_COLLECTION_CTOR 0x0096AB50u // BeatmapCharacteristicCollection(collectionSO, appStaticSettings)
#define RVA_ENVIRONMENTS_LIST_MODEL_CTOR   0x00963010u // EnvironmentsListModel(IEnumerable<EnvironmentInfoSO>)
#define RVA_SELECT_LEVEL_CATEGORY_SETUP    0x01C2FF20u // SelectLevelCategoryViewController.Setup(LevelCategory, LevelCategory[])
// SongPreviewPlayer.CrossfadeTo(AudioClip, float musicVolume, float startTime, float duration, bool isDefault, Action)
#define RVA_SONG_PREVIEW_CROSSFADE_TO      0x01B487A0u
#define RVA_PSVR_DEVICE_MANAGER_TICK       0x0197B940u // PSVRDeviceManager.Tick(), every frame
