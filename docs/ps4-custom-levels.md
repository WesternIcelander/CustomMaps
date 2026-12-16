# PS4 custom levels: findings (CUSA12878 2.04, Unity 2022.3.33f1)

Step 1 of `PLAN.md`. Static analysis only: nothing here has run on the console yet. Details, disassembly quotes and
field offsets are in `docs/recon/`:

- `recon/level-construction.md`: building `BeatmapLevel` / `IBeatmapLevelData` from a folder, JSON, characteristics, environments.
- `recon/load-path.md`: every gate between "a custom pack exists" and "Solo gameplay starts", and the hook set.
- `recon/media-and-scores.md`: covers, audio, `System.IO`, where scores go, online side effects.

Sources: PC 1.40.6 decompile in `../Analysis/PC-1.40.6/` (now incl. `DataModels`, `MediaLoader`, `BeatmapCore`,
`GameInit`) and the PS4 dump. Disassemble PS4 methods with `node tools/disasm.js "<Class>::<Method>"` (see its header).
All addresses are VAs in `Il2cppUserAssemblies.prx`. Resolve by name at runtime; these are cross-checks.

## Summary

The PS4 build keeps the **data side** of custom levels and lost the **glue**:

- **Kept, with bodies:** the v2 Info.dat parser, version detection, the v2/v3/v4 beatmap loaders (same dispatch as PC),
  `FileSystemBeatmapLevelData`, `FileSystemPreviewMediaData`, `BeatmapLevel` / `BeatmapBasicData` / `BeatmapLevelPack` /
  `BeatmapLevelsRepository` constructors (same signatures as PC 1.40.6), characteristic and environment lookups by name,
  `MediaAsyncLoader` (UnityWebRequest audio + texture), `SpriteAsyncLoader` / `AudioClipAsyncLoader` (bound at startup),
  FMOD's Ogg Vorbis codec, libpng and libjpeg.
- **Gone:** `CustomLevelLoader`'s methods, the `ICustomLevelProvider`s, `BeatmapLevelsModel`'s custom-loader field and
  repository, `BeatmapLevelLoader`'s custom branch. The stub methods left behind (`ReloadCustomLevelPackCollectionAsync`
  0x9875A0, `Load/CheckBeatmapLevelDataFromCustomLevels` 0x97A780/0x97A640) were **inlined into their callers**, so
  hooking them does nothing.
- **The string `custom_level_` doesn't exist in the PS4 build.** Every PC special case for custom ids (always owned, skip
  leaderboards, etc.) is gone. Without help, custom ids are "NotOwned" (Sony entitlement lookup) and scores are queued
  for PSN upload.

## Gates and the hook set

| # | Gate | Hook (VA) | What the hook does |
|---|---|---|---|
| H1 | `CustomLevelsSettings.enabled` comes from `AppStaticSettingsSO.enableCustomLevels`, which is 0 in the PS4 asset | `CustomLevelsSettingsAsyncInstaller::InstallBindings` 0x9F1270, pre | Set `this+0x28 = 1`, call the original (it builds `CustomLevelsSettings` inline from that byte; verified). Solo's `enableCustomLevels` getter (0x1C1A250) reads it. Multiplayer's getter is hard `false`: leave it. |
| H2 | `BeatmapLevelsModel.LoadAllBeatmapLevelPacks` builds the lookup repositories (+0x50 loaded, +0x58 existing) without custom packs | `BeatmapLevelsModel::LoadAllBeatmapLevelPacks` 0x986E00, post | Rebuild both repositories with our pack added. Add our level and pack ids to the entitlement model's always-owned sets, so no entitlement hook is needed. |
| H3 | The Custom Songs tab's loader (`UpdateCustomSongs`) has its own inlined `Task.FromResult(null)` | `LevelFilteringNavigationController::SetupBeatmapLevelPacks` 0x1C2FB30, post | Fill the custom-packs (+0x158) and all-packs (+0x168) fields and the search view's packs (+0x150) with ours. |
| H4 | `BeatmapLevelLoader` looks in its LRU cache, then goes to asset bundles | `BeatmapLevelLoader::LoadBeatmapLevelDataAsync` 0x97A3E0, pre | If the id is ours and not cached in `[this+0x18]`, build a `FileSystemBeatmapLevelData` and `LRUCache.Add` it. The original then returns `Success` from the cache, so no Task has to be built in C. |
| H5 | Same, for the Play / Practice buttons | `BeatmapLevelLoader::CheckBeatmapLevelDataExistsAsync` 0x97A510, pre | Same cache seeding. |
| H6 | Scores for custom ids are queued for PSN upload and kept in `ScoresToUpload.dat` | `PlatformLeaderboardsModel::UploadScore` 0x9DCBA0, pre | Return early for our ids. It runs after the local score update, so local scores still save. Optional second guard: `NativePS4LeaderboardsHandler::UploadScore` 0x9AAC20. |

Timing: H1 must be in place before app init (the plugin installs hooks right after `il2cpp_init`, as FPFC does). Our
pack must exist before `LoadAllBeatmapLevelPacks` runs, or the plugin calls `ReloadAllBeatmapLevelPacks` (0x987B10) after
scanning.

## Building a level (mirrors PC `CustomLevelLoader.CreateBeatmapLevelFromV3/V4`)

- **Version:** `BeatmapSaveDataHelpers.GetVersion` (0x9D22C0) on the Info.dat text.
- **v2 Info.dat (2.0.0, 2.1.0):** `StandardLevelInfoSaveData.DeserializeFromJSONString` (0x9D1830), the full PC method.
- **v4 Info.dat:** no generic `DeserializeObject<BeatmapLevelSaveData>` survived. Use the non-generic
  `JsonConvert.DeserializeObject(string, Type, JsonSerializerSettings)` (0x20B4C60) with the type from
  `il2cpp_class_from_name`, then `BeatmapLevelSaveDataUtils.MigrateBeatmapLevelSaveData` (0x9E79C0). Fallback: parse in C.
- **Per difficulty:** characteristic via `BeatmapCharacteristicCollection.GetBeatmapCharacteristicBySerializedName`
  (0x96B140), difficulty via `BeatmapDifficultyFromSerializedName` (0x350E60), then `BeatmapBasicData` and
  `FileDifficultyBeatmap`.
- **Level:** `EnvironmentName`, `FileSystemPreviewMediaData` (cover + song path), `BeatmapLevel`; level data is
  `FileSystemBeatmapLevelData(name, songPath, audioDataPath, dict)`. **v4 maps need the audio-data path** (`BPMInfo.dat` /
  `audio.audioDataFilename`), or the v4 loader returns nothing. v2/v3 leave it empty.
- **Set `hasPrecalculatedData = true`** with duration and counts computed by the plugin, or the detail view loads the
  whole song to get its length.
- **Environments:** `EnvironmentsListModel.GetEnvironmentInfoBySerializedName(Safe)` (0x963990 / 0x963A20). Unknown names
  must map to a default: the stub `CustomLevelLoader`'s default-environment references are never loaded (its `Awake` is
  stripped), so look up `DefaultEnvironment` by name.
- **Types without a static TypeInfo pointer** (`FileSystemBeatmapLevelData`, `FileDifficultyBeatmap`,
  `FileSystemPreviewMediaData`, `BeatmapCharacteristicCollection`, the per-difficulty `Dictionary<ValueTuple<…>, …>`) are
  looked up with `il2cpp_class_from_name`; the generic dictionary class may have to be found from an existing instance
  or built with `il2cpp_class_from_type` / `Type.MakeGenericType`.
- **GC:** keep every object the plugin creates and only references from C alive with `il2cpp_gchandle_new`.

## Media

- **Audio:** `MediaAsyncLoader` uses `UnityWebRequestMultimedia.GetAudioClip("file://" + UnityWebRequest.EscapeURL(path),
  OGGVORBIS)` with streaming on (`.wav` → WAV). PS4 uses two slashes and escapes the whole path (`/` → `%2F`, space → `+`)
  where PC uses `file:///` unescaped; paths that already contain `://` pass through. **Untested on hardware**, and folder
  names with spaces are the obvious risk. Fallbacks, in order: pass a ready `file:///` URI as the path; decode with
  stb_vorbis in the plugin and `AudioClip.Create` + `SetData`.
- **Covers:** `UnityWebRequestTexture` → `Sprite.Create`, same URI scheme. Fallback: `File.ReadAllBytes` + `LoadImage`.
- **Files:** `System.IO` goes to libil2cpp in `eboot.bin` (not the Sony save-data layer); only `/app0/` is remapped.
  `Directory.GetDirectories` is stripped, `DirectoryInfo.GetDirectories()` (0x1F30680) survives. The plugin can also scan
  natively and only hand paths to the game.

## Scores and other side effects

- `ProcessScore` (0x96A0A0) updates `PlayerData.levelsStatsData` keyed by `BeatmapKey` (level id + characteristic +
  difficulty). Saved as `PlayerData.dat` in Sony save data, mounted at max(96, size/32 KiB) blocks: size isn't a practical
  limit.
- **Unknown characteristics** (Lawless, Lightshow, …) are dropped from the save when it reloads unless the game knows them.
- Leaderboards: H6. Analytics, rich presence and activities are no-ops on PS4.
- **Trophies** don't look at the level id: custom levels count unless
  `AchievementsEvaluationHandler::HandleSoloFreePlayOverallStatsDataDidUpdate` (0x955C70) is skipped for them.

## Level ids

PS4 has no rules for them, so the plugin chooses. Proposed: SongCore's scheme, `custom_level_<SHA1>` in upper-case hex
over the Info.dat bytes followed by each difficulty file's bytes in Info.dat order. It's stable across rescans and
folder renames (local scores stick), and it's the hash BeatSaver, ScoreSaber and BeatLeader use, which keeps a future
online scoreboard open.

## To verify on the console (step 2)

1. `AppStaticSettingsSO.enableCustomLevels` / `enable360DegreeLevels` at runtime (read raw from `resources.assets` as 0 / 0).
2. Which characteristics `BeatmapCharacteristicCollection` holds. Its constructor drops characteristics flagged as needing
   360° movement when `enable360DegreeLevels` is off; **if 90Degree carries that flag it disappears too**, and the
   plugin has to register it or turn the flag on.
3. Whether the category control has a Custom Songs entry in the PS4 prefab (serialized data, not visible in the dump).
4. The environment list, and `DefaultEnvironment` by name.
5. `/data/beatsaber/CustomLevels` from IL2CPP `System.IO` (`File.Exists`, `File.ReadAllText`, `DirectoryInfo`).
6. `MediaAsyncLoader` on a `.egg` and a cover in a folder whose name has spaces and non-ASCII characters.
7. `JsonConvert.DeserializeObject(string, Type, settings)` on a v4 Info.dat.
