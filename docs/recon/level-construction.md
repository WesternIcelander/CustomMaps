# Recon: building a custom `BeatmapLevel` + `IBeatmapLevelData` on PS4 (CUSA12878 2.04)

Sources: PC 1.40.6 decompile (`Analysis/PC-1.40.6/DataModels/...`), PS4 dump `il2cpp/redux/cs/il2cpp.cs`,
PS4 disassembly via `tools/disasm.js`. Caller lists come from a full-text `call`/`jmp` xref scan of
`Il2cppUserAssemblies.prx` (direct calls only; virtual/interface calls and inlined sites are not seen).

Legend: **body** = method has real code on PS4 (VA given). **stripped** = not in dump at all.
**stub** = present but compiled to `xor eax,eax; ret`. *(inferred)* = not verified by disassembly/run.

---

## 0. TL;DR

* `CustomLevelLoader` on PS4 is a shell: only the ctor (0x961C60) and the two `AssetReferenceT<EnvironmentInfoSO>`
  fields (`_defaultEnvironmentInfo` @0x20, `_defaultAllDirectionsEnvironmentInfo` @0x28) survive. `Awake`, all
  `[Inject]` fields, both dictionaries, `LoadBeatmapLevelAsync`, `CreateBeatmapLevelFromV3/V4`,
  `CreateBeatmapLevelDataFromV3/V4`, `CreateEnvironmentName`, `CheckIfAudioExists` and `LoadedSaveData` are **stripped**.
  `ICustomLevelLoader` is an empty interface; `CustomLevelFolderInfo`, `CustomPackFolderInfo`, `ICustomLevelProvider`,
  `FileSystemCustomLevelProvider` do not exist on PS4.
* **Every building block the PC loader calls still has a body on PS4** (table in section 1). The plugin only has to
  re-implement the glue (≈ the PC `CustomLevelLoader` code above) in C.
* The data ctors (`BeatmapLevel`, `BeatmapBasicData`, `FileSystemBeatmapLevelData`, `FileDifficultyBeatmap`,
  `EnvironmentName`) are pure field stores with no write barriers. They can be called, or the plugin can
  `il2cpp_object_new` + write the fields at the offsets below.
* Info.dat v2 (2.0.0/2.1.0): `StandardLevelInfoSaveData.DeserializeFromJSONString` **has a body** (0x9D1830, Newtonsoft
  + `JsonSettings.readableWithDefault`). It is never called on PS4, but its dependencies are live.
* Info.dat v4: no `DeserializeObject<BeatmapLevelSaveData>` instance exists on PS4. Use the non-generic
  `JsonConvert.DeserializeObject(string, Type, JsonSerializerSettings)` @0x20B4C60 with `typeof(BeatmapLevelSaveData)`.
  `BeatmapLevelSaveDataUtils.MigrateBeatmapLevelSaveData` has a body (0x9E79C0).
* Difficulty files: `BeatmapDataLoader.LoadBeatmapDataAsync` (MoveNext 0x96E240) and `LoadBeatmapData` (0x96D350) keep the
  PC dispatch, `GetVersion` < 3 → v2 loader, < 4 → v3 loader, else v4 loader (only if the audioData string is
  non-empty). A v2 file with no `_version` gives `noVersion` (0.0.0), takes the v2 loader, and is converted by the
  pre-2.5.0 path. All three loaders use `UnityEngine.JsonUtility`.
* **Integration blocker (outside pure construction):** PS4 `BeatmapLevelLoader` and `BeatmapLevelsModel` lost every reference
  to the custom loader (section 4). The plugin must hook `BeatmapLevelLoader.LoadBeatmapLevelDataFromAssetBundle`
  (0x97A790) or the MoveNext to return its `FileSystemBeatmapLevelData` for `custom_level_*` ids.
  `CheckBeatmapLevelDataFromCustomLevels` (0x97A640) and `LoadBeatmapLevelDataFromCustomLevels` (0x97A780) are 2-instruction
  stubs that have no callers, so patching them does nothing.

---

## 1. PC flow and PS4 status of every call

### 1.1 PC flow (`DataModels/CustomLevelLoader.cs`)

```
LoadBeatmapLevelCollectionAsync
  -> providers.GetCustomPackFolderInfosAsync  (CustomPackFolderInfo{folderPath, packName, levels[]})
  -> LoadBeatmapLevelPackAsync -> LoadBeatmapLevelsInPackAsync -> LoadBeatmapLevelAsync (Task.Run)
       if BeatmapSaveDataHelpers.GetVersion(info) < version4:
           sd = StandardLevelInfoSaveData.DeserializeFromJSONString(info)      // null -> skip
           CheckIfAudioExists(folder, sd.songFilename)                          // File.Exists(Path.Join)
           level = CreateBeatmapLevelFromV3(folder, sd)
       else:
           sd = JsonConvert.DeserializeObject<BeatmapLevelSaveData>(info, JsonSettings.readableWithDefault)
           CheckIfAudioExists(folder, sd.audio.songFilename)
           BeatmapLevelSaveDataUtils.MigrateBeatmapLevelSaveData(sd)
           level = CreateBeatmapLevelFromV4(folder, sd)
       _loadedBeatmapSaveData[levelID] = (folder, sd)
  -> new BeatmapLevelPack("custom_levelpack_"+packName, packName, packName, null, null, PackBuyOption.Default, levels, PlayerSensitivityFlag.Safe)
  -> new BeatmapLevelsRepository(packs)

LoadBeatmapLevelData(level)   // lazily, on play
  -> CreateBeatmapLevelDataFromV3 / V4  -> FileSystemBeatmapLevelData
```

`CreateBeatmapLevelFromV3` (v2.x Info.dat; PC calls it "V3"):
* colorSchemes → `new ColorScheme(id,id,true,id,false, true, saberA, saberB, true, env0, env1, Color.white, true, env0Boost, env1Boost, Color.white, obstacles)` when `useOverride`, else `null`.
* env list: if `_environmentNames` is empty → `[CreateEnvironmentName(_environmentName, defaultEnv), CreateEnvironmentName(_allDirectionsEnvironmentName, defaultAllDirEnv)]`; else one per name with `defaultEnv`.
* per set: `ch = _beatmapCharacteristicCollection.GetBeatmapCharacteristicBySerializedName(set._beatmapCharacteristicName)`; skip if null.
* per diff: `diff._difficulty.BeatmapDifficultyFromSerializedName(out d)`; env = flag ? `list[_environmentNameIdx]` : (`ch.containsRotationEvents ? list[1] : list[0]`);
  `dict.TryAdd((ch,d), new BeatmapBasicData(njs, offset, env, colorSchemeOrNull, 0,0,0,0, [], []))`.
* mappers = `_levelAuthorName.Split(',','&').Select(Trim)`.
* `new BeatmapLevel(-1, false, "custom_level_"+levelName, songName, songSubName, songAuthorName, mappers, [], bpm, -6f, songTimeOffset, previewStart, previewDuration, 0f, PlayerSensitivityFlag.Safe, new FileSystemPreviewMediaData(spriteLoader, audioLoader, folderPath, coverImageFilename, songFilename), dict)`.

`CreateBeatmapLevelDataFromV3`: `dict[(ch,d)] = new FileDifficultyBeatmap(Path.Join(folder, _beatmapFilename), string.Empty)`;
`new FileSystemBeatmapLevelData(songName, Path.Join(folder, songFilename), string.Empty, dict)`.

`CreateBeatmapLevelFromV4`: env names via `CreateEnvironmentName(e, defaultEnv)`; color schemes via
`ColorExtensions.GetColorFromHtmlString`; mappers/lighters from `beatmapAuthors`; lufs = `audio.lufs != 0 ? lufs : -6`;
songTimeOffset 0; songDuration = `audio.songDuration`; preview = `FileSystemPreviewMediaData(..., coverImageFilename, songPreviewFilename)`.
`CreateBeatmapLevelDataFromV4`: `FileDifficultyBeatmap(Path.Join(folder, beatmapDataFilename), Path.Join(folder, lightshowDataFilename))`;
`FileSystemBeatmapLevelData(song.title, Path.Join(folder, audio.songFilename), Path.Join(folder, audio.audioDataFilename), dict)`.

`CreateEnvironmentName(name, defaultRef)`: `_environmentsListModel.GetEnvironmentInfoBySerializedName(name) ?? (EnvironmentInfoSO)defaultRef.OperationHandle.Result` → `new EnvironmentName(info.serializedName)`.

### 1.2 PS4 status table

| Call (PC) | PS4 VA | Status / notes |
|---|---|---|
| `BeatmapSaveDataHelpers.GetVersion(string)` | 0x9D22C0-0x9D2510 | body. Newtonsoft `DeserializeObject<VersionSerializedData>` (shared impl 0xBA86F0, MI slot 0x45006A8), then `Version.Parse` (0x2013F60). Live: called by BeatmapDataLoader. |
| `BeatmapSaveDataHelpers.GetVersionAsync` | 0x9D2760 | body |
| `BeatmapSaveDataHelpers` statics `noVersion/version2/version3/version4` | static fields 0x00/0x08/0x10/0x18, cctor 0x9D2890 | body |
| `VersionSerializedData.v` | 0x9D2740 | body (`_version` @0x10 else `version` @0x18) |
| `StandardLevelInfoSaveData.DeserializeFromJSONString` | 0x9D1830-0x9D22C0 | body, full PC logic (V100 branch + `DeserializeObject<StandardLevelInfoSaveData>` MI 0x4500698). **No callers on PS4.** |
| `StandardLevelInfoSaveData` ctor (17 args) | 0x9D16A0 | body |
| `StandardLevelInfoSaveData` getters | 0x9D1580-0x9D16A0 | body (trivial field loads, offsets in section 2.2) |
| `JsonConvert.DeserializeObject<BeatmapLevelSaveData>` | none | **no generic instance / MethodInfo on PS4.** Use `JsonConvert.DeserializeObject(String, Type, JsonSerializerSettings)` @0x20B4C60 (body; used by the shared generic 0xBA86F0). |
| `JsonSettings.readableWithDefault` | static field +0x18 of `BGLib.JsonExtension.JsonSettings` (TypeInfo slot 0x44CFD68), cctor 0x3EE5A0 | body. Settings use `DefaultContractResolver` + Color/Vector2/Vector2Int/Vector3 converters. |
| `BeatmapLevelSaveDataUtils.MigrateBeatmapLevelSaveData` | 0x9E79C0-0x9E7AC0 | body, no callers |
| `BeatmapLevelSaveData` (v4) ctor / cctor | 0x9E25F0 / 0x9E2630 | body |
| `CheckIfAudioExists` (`File.Exists(Path.Join)`) | stripped | re-implement (plain `stat` in C is fine) |
| `FileHelpers.PathIsUrl` | 0x3FC380 | body |
| `BeatmapCharacteristicCollection.GetBeatmapCharacteristicBySerializedName` | 0x96B140-0x96B240 | body (IsNullOrWhiteSpace → `GetValueOrDefault`) |
| `string.BeatmapDifficultyFromSerializedName(out BeatmapDifficulty)` (`BeatmapDifficultySerializedMethods`) | 0x350E60-0x3512A0 | body |
| `EnvironmentsListModel.GetEnvironmentInfoBySerializedName` | 0x963990-0x963A20 | body (null/empty → null, else `_envInfoMap.GetValueOrDefault`) |
| `EnvironmentsListModel.GetEnvironmentInfoBySerializedNameSafe` | 0x963A20-0x963C90 | body (falls back to `_envInfos[0]` + warning) |
| `EnvironmentInfoSO.serializedName` | (getter) | present (not separately checked) |
| `EnvironmentName(string)` ctor | 0x962B50 | body: `mov [rdi],rsi; ret` |
| `EnvironmentName` implicit from string | 0x962D30 | body |
| `ColorScheme` 17-arg ctor | 0x953380-0x953420 | body (field stores; ABI in 2.6) |
| `ColorExtensions.GetColorFromHtmlString(string)` | 0x3F9C20-0x3F9C80 | body, no callers |
| `BeatmapBasicData` ctor | 0x97CD90-0x97CDC0 | body (field stores) |
| `BeatmapLevel` ctor | 0x97DA20-0x97DA80 | body (field stores) |
| `BeatmapLevel.AddBeatmapBasicData(ch, diff, data)` | 0x97E580 | body (an alternative to pre-building the dictionary) |
| `FileSystemPreviewMediaData` ctor | 0x98A3B0-0x98A550 | body (2x `Path.Join(ReadOnlySpan,ReadOnlySpan)` 0x1F55E90) |
| `FileSystemPreviewMediaData.GetCoverSpriteAsync / GetPreviewAudioClip / Unload*` | 0x98A550 / 0x98A570 / 0x98A590 / 0x98A5B0 | body |
| `FileDifficultyBeatmap` ctor | 0x9898D0 | body: two stores |
| `FileDifficultyBeatmap.GetBeatmapString[Async] / GetLightshowString[Async]` | 0x989A60 / 0x9898E0 / 0x989AD0 / 0x9899A0 | body |
| `FileSystemBeatmapLevelData` ctor | 0x989B70 | body: four stores |
| `FileSystemBeatmapLevelData` methods (`GetBeatmapString[Async]`, `GetAudioDataString[Async]`, `GetDifficultyBeatmap`, `ContainsBeatmapData`, interface thunks) | 0x989B90-0x98A2B0 | body |
| `BeatmapLevelPack` ctor | 0x985280-0x9853F0 | body (live: `BeatmapLevelsModel.CreateBeatmapLevelPack` 0x987B20) |
| `BeatmapLevelsRepository(IEnumerable<BeatmapLevelPack>)` | 0x985770-0x985B40 | body (live) |
| `BeatmapLevelsRepository.AddBeatmapLevel` | 0x985D00 | body |
| `Dictionary<(BeatmapCharacteristicSO,BeatmapDifficulty),BeatmapBasicData>` | TypeInfo slot 0x44C38D0; MI `.ctor()` 0x44DE720, `Add` 0x44DE728, `Remove` 0x44DE730 | shared code `Dictionary<ValueTuple<Object,Int32Enum>,Object>`: `.ctor()` 0x1291FD0, `Add` 0x12928B0, `TryAdd` 0x12944F0, `TryGetValue` 0x12944A0, `set_Item` 0x1292890 |
| `Dictionary<(BeatmapCharacteristicSO,BeatmapDifficulty),FileDifficultyBeatmap>` | only MI `TryGetValue` 0x44DE738 (used by `GetDifficultyBeatmap`) | same shared code as above. No TypeInfo slot: get the class from `((MethodInfo*)*0x44DE738)->klass` (MethodInfo+0x20) after init, or inflate at runtime. *(inferred: il2cpp can inflate `.ctor`/`TryAdd` for it via `il2cpp_class_get_method_from_name`)* |
| `SpriteAsyncLoader` | ctor 0x1D727C0, `LoadSpriteAsync(string)` 0x1D72980 | body. Bound in `MainSystemInit.InstallBindings` (0x9F43C0) as on PC: `new SpriteAsyncLoader(MediaAsyncLoader.LoadSpriteAsync, SpriteAsyncLoader.DestroySprite, 20)` |
| `AudioClipAsyncLoader` | `Load(string)` 0x1D6EA40, `Load(IFilePathSongAudioClipProvider)` 0x1D6EB40 | body; bound in MainSystemInit (`Bind<AudioClipAsyncLoader>`) |
| `MediaAsyncLoader.LoadAudioClipAsync / LoadSpriteAsync / LoadTextureAsync` | 0x1D70190 / 0x1D703B0 / 0x1D702A0 | body (UnityWebRequest `file://`; `.wav` → WAV, anything else → OGGVORBIS, so `.egg` works as on PC) |
| `AudioClipAsyncLoaderExtensions.LoadSong` | 0x97C9E0 | body; handles `IFilePathSongAudioClipProvider`, which `FileSystemBeatmapLevelData` implements |
| `CustomLevelLoader._defaultEnvironmentInfo.OperationHandle.Result` | n/a | `Awake` is stripped, so the AssetReferences are never loaded. See 3.2. |

### 1.3 PS4 constructor signatures, ABI and field layouts

All instance methods: `rdi = this`, trailing hidden `const MethodInfo*` (can be NULL for these non-generic ctors).
SysV: ints/pointers go in rdi, rsi, rdx, rcx, r8, r9, then the stack; floats in xmm0-7. `[rsp+8]` = first stack arg at the call site.

**`BeatmapLevel`** (class, TypeInfo slot 0x44CB1D0), ctor 0x97DA20:
```
BeatmapLevel(int version, bool hasPrecalculatedData, string levelID, string songName, string songSubName,
             string songAuthorName, string[] allMappers, string[] allLighters, float beatsPerMinute,
             float integratedLufs, float songTimeOffset, float previewStartTime, float previewDuration,
             float songDuration, PlayerSensitivityFlag contentRating, IPreviewMediaData previewMediaData,
             Dictionary<ValueTuple<BeatmapCharacteristicSO,BeatmapDifficulty>,BeatmapBasicData> beatmapBasicData)
```
ABI (from disasm): esi=version, dl=hasPrecalc, rcx=levelID, r8=songName, r9=songSubName, [rsp+8]=songAuthorName,
[rsp+0x10]=allMappers, [rsp+0x18]=allLighters, [rsp+0x20]=contentRating(int), [rsp+0x28]=previewMediaData,
[rsp+0x30]=dict, [rsp+0x38]=MethodInfo; xmm0..xmm5 = bpm, lufs, songTimeOffset, previewStart, previewDuration, songDuration.
Fields: version 0x10, hasPrecalculatedData 0x14, levelID 0x18, songName 0x20, songSubName 0x28, songAuthorName 0x30,
allMappers 0x38, allLighters 0x40, bpm 0x48, lufs 0x4C, songTimeOffset 0x50, previewStartTime 0x54, previewDuration 0x58,
songDuration 0x5C, contentRating 0x60, previewMediaData 0x68, _beatmapBasicDatas 0x70, _characteristicsCache 0x78, _beatmapKeysCache 0x80.
Same as PC. No value-type parameter over 16 bytes.

**`BeatmapBasicData`** (class, TypeInfo slot 0x44CB140), ctor 0x97CD90:
```
BeatmapBasicData(float noteJumpMovementSpeed, float noteJumpStartBeatOffset, EnvironmentName environmentName,
                 ColorScheme beatmapColorScheme, int notesCount, int cuttableObjectsCount, int obstaclesCount,
                 int bombsCount, string[] mappers, string[] lighters)
```
ABI: xmm0=njs, xmm1=offset, **rsi=EnvironmentName** (8-byte struct holding one string ref, so it travels as the raw string
pointer), rdx=colorScheme, ecx/r8d/r9d = notes/cuttable/obstacles, [rsp+8]=bombs, [rsp+0x10]=mappers, [rsp+0x18]=lighters.
Fields: 0x10 njs, 0x14 offset, 0x18 environmentName(string), 0x20 colorScheme, 0x28/0x2C/0x30/0x34 counts, 0x38 mappers, 0x40 lighters.

**`EnvironmentName`** (struct, 8 bytes, TypeInfo slot 0x44CD428): `{ string _environmentName @0x00 }`, ctor 0x962B50
(`mov [rdi],rsi`, where rdi points to the struct). In practice an `EnvironmentName` is the `serializedName` string pointer.

**`BeatmapLevelPack`** (class, TypeInfo slot 0x44CB1F8), ctor 0x985280:
```
BeatmapLevelPack(string packID, string packName, string shortPackName, Sprite coverImage, Sprite smallCoverImage,
                 PackBuyOption packBuyOption, BeatmapLevel[] beatmapLevels, PlayerSensitivityFlag contentRating)
```
rsi..r9 = packID, packName, shortPackName, coverImage, smallCoverImage; [rsp+8]=packBuyOption, [rsp+0x10]=levels,
[rsp+0x18]=contentRating. It builds `_additionalBeatmapLevels`/`_allBeatmapLevels` (Concat/ToList), so call it rather than
writing the fields. Fields: packID 0x10, packName 0x18, shortPackName 0x20, coverImage 0x28, smallCoverImage 0x30,
packBuyOption 0x38, contentRating 0x3C, _beatmapLevels 0x40, _additional 0x48, _all 0x50.
`PackBuyOption.Default = 0`, `PlayerSensitivityFlag.Safe = 1`.

**`BeatmapLevelsRepository`** (TypeInfo slot 0x44CB210), ctor 0x985770: `(IEnumerable<BeatmapLevelPack>)`. A
`BeatmapLevelPack[]` works (it calls `ToArray`). Fields: _beatmapLevelPacks 0x10, _idToBeatmapLevelPack 0x18,
_idToBeatmapLevel 0x20, _beatmapLevelIdToBeatmapLevelPackId 0x28.

**`FileSystemBeatmapLevelData`** (no TypeInfo slot; use `il2cpp_class_from_name("", "FileSystemBeatmapLevelData")`), ctor 0x989B70:
```
FileSystemBeatmapLevelData(string name, string audioClipPath, string audioDataPath,
                           Dictionary<ValueTuple<BeatmapCharacteristicSO,BeatmapDifficulty>,FileDifficultyBeatmap> difficultyBeatmaps)
```
rsi=name→0x20, rdx=audioClipPath→0x10, rcx=audioDataPath→0x18, r8=dict→0x28. `_audioClip` 0x30. `version` getter returns -1.
Implements `IBeatmapLevelData` and `IFilePathSongAudioClipProvider`.

**`FileDifficultyBeatmap`** (no TypeInfo slot), ctor 0x9898D0: `(string beatmapPath, string lightshowPath)` → 0x10 / 0x18.

**`FileSystemPreviewMediaData`** (no TypeInfo slot), ctor 0x98A3B0:
`(SpriteAsyncLoader, AudioClipAsyncLoader, string rootPath, string coverSpritePath, string previewAudioClipPath)`.
rsi, rdx, rcx, r8, r9. It does the `Path.Join`. Fields: _spriteAsyncLoader 0x10, _audioClipAsyncLoader 0x18,
_coverSpritePath 0x20, _previewAudioClipPath 0x28.

**Dictionary key** `ValueTuple<BeatmapCharacteristicSO, BeatmapDifficulty>` is 16 bytes (ptr + int32 enum). It goes in
**two integer registers** (seen in `GetDifficultyBeatmap`: `rsi = key.Item1`, `edx = key.Item2` into `FindEntry`). `BeatmapDifficulty`: Easy 0 … ExpertPlus 4.

**Value types over 16 bytes:** none of the constructors above take one. The only multi-`Color` ctor is `ColorScheme` (2.6);
`UnityEngine.Color` is exactly 16 bytes (4 floats) and travels in two XMM registers while they last, then on the stack.

**Write barriers:** none of these ctors call a GC write barrier (plain `mov` stores). So direct field writes from C
match what the game does *(inferred: non-incremental Boehm, no barrier needed)*.

---

## 2. JSON deserialization

### 2.1 Libraries
* **Info.dat (both v2 and v4)** on PC: **Newtonsoft.Json** `JsonConvert.DeserializeObject<T>(json, BGLib.JsonExtension.JsonSettings.readableWithDefault)`.
  The version sniff (`GetVersion`) is Newtonsoft as well.
* **Difficulty/lightshow/audio files**: **`UnityEngine.JsonUtility.FromJson<T>`** in all three version loaders (PC and PS4).

### 2.2 v2 Info.dat (`StandardLevelInfoSaveData`, versions 2.0.0 and 2.1.0)
PS4 `StandardLevelInfoSaveData.DeserializeFromJSONString` @0x9D1830 is the full PC method:
```
call 0x9d22c0  ; BeatmapSaveDataHelpers::GetVersion(String)
...            ; == noVersion -> return null
...            ; < version2  -> JsonConvert::DeserializeObject(String, Type, JsonSerializerSettings) 0x20b4c60 for _V100, then converts it
mov r15,[0x4500698] ; MethodInfo* StandardLevelInfoSaveData DeserializeObject[StandardLevelInfoSaveData](String, JsonSerializerSettings)
```
The plugin can call it directly: `StandardLevelInfoSaveData* f(String* json, NULL)` at 0x9D1830. It returns null on
missing version or parse failure.
Caveat *(inferred)*: it is dead code on PS4 (no callers), but everything it uses runs live (GetVersion runs for every beatmap
load; Newtonsoft + `readableWithDefault` is the same settings object). The class keeps its `[SerializeField]` private fields in
metadata. `GetVersion` already maps private `[SerializeField] _version` through the same settings on PS4, so Newtonsoft honours
`SerializeField` there. The 17-arg ctor (0x9D16A0) has a body for Newtonsoft's ctor-based creation. **Must be smoke-tested on hardware.**

Field offsets (for reading results from C): `_version` 0x10, `_songName` 0x18, `_songSubName` 0x20, `_songAuthorName` 0x28,
`_levelAuthorName` 0x30, `_beatsPerMinute` 0x38, `_songTimeOffset` 0x3C, `_shuffle` 0x40, `_shufflePeriod` 0x44,
`_previewStartTime` 0x48, `_previewDuration` 0x4C, `_songFilename` 0x50, `_coverImageFilename` 0x58, `_environmentName` 0x60,
`_allDirectionsEnvironmentName` 0x68, `_environmentNames` 0x70, `_colorSchemes` 0x78, `_difficultyBeatmapSets` 0x80.
`DifficultyBeatmapSet`: `_beatmapCharacteristicName` 0x10, `_difficultyBeatmaps` 0x18.
`DifficultyBeatmap`: `_difficulty` 0x10, `_difficultyRank` 0x18, `_beatmapFilename` 0x20, `_noteJumpMovementSpeed` 0x28,
`_noteJumpStartBeatOffset` 0x2C, `_beatmapColorSchemeIdx` 0x30, `_environmentNameIdx` 0x34.
`BeatmapLevelColorSchemeSaveData`: `useOverride` 0x10, `colorScheme` (PlayerSaveData.ColorScheme) 0x18 →
`colorSchemeId` 0x10, `saberAColor` 0x18, `saberBColor` 0x28, `environmentColor0` 0x38, `environmentColor1` 0x48,
`obstaclesColor` 0x58, `environmentColor0Boost` 0x68, `environmentColor1Boost` 0x78.

Fallback if Newtonsoft misbehaves: the plugin's own C JSON parser (the format is small), or `JsonUtility.FromJson(string, Type)`.
JsonUtility handles private `[SerializeField]` fields natively *(inferred; the non-generic icall wrapper address was not looked up)*.

### 2.3 v4 Info.dat (`BeatmapLevelSaveDataVersion4.BeatmapLevelSaveData`)
* PC: `JsonConvert.DeserializeObject<BeatmapLevelSaveData>(json, JsonSettings.readableWithDefault)`. **Not instantiated on PS4**
  (no MethodInfo among the `DeserializeObject[...]` slots 0x4500668-0x45006A8).
* Nearest surviving path: `Newtonsoft.Json.JsonConvert::DeserializeObject(String value, Type type, JsonSerializerSettings settings)`
  **0x20B4C60** (body; what the generic wrappers call). Pass `il2cpp_type_get_object(il2cpp_class_get_type(BeatmapLevelSaveData))`
  and `JsonSettings.readableWithDefault`. All fields are public with a default ctor, so plain Newtonsoft works *(inferred)*.
* Alternative: `JsonUtility.FromJson(string, Type)`. Nested types are `[Serializable]`; the top-level class is not, which
  JsonUtility tolerates for the root object *(inferred)*.
* Then call `BeatmapLevelSaveDataUtils.MigrateBeatmapLevelSaveData(sd)` @0x9E79C0 (sets overrideNotes/Lights for < 4.0.1 color schemes).
* PS4 layout: `version` 0x10, `song` (struct SongData: title 0x00, subTitle 0x08, author 0x10) **inline at 0x18**,
  `audio` (struct AudioData: songFilename 0x00, songDuration 0x08, audioDataFilename 0x10, bpm 0x18, lufs 0x1C,
  previewStartTime 0x20, previewDuration 0x24) **inline at 0x30**, `songPreviewFilename` 0x58, `coverImageFilename` 0x60,
  `environmentNames` 0x68, `colorSchemes` 0x70, `difficultyBeatmaps` 0x78.
  `ColorScheme` (class): colorSchemeName 0x10, overrideNotes 0x18, saberAColor 0x20, saberBColor 0x28, obstaclesColor 0x30,
  overrideLights 0x38, environmentColor0 0x40, environmentColor1 0x48, environmentColor0Boost 0x50, environmentColor1Boost 0x58 (HTML strings).
  `DifficultyBeatmap`: characteristic 0x10, difficulty 0x18, beatmapAuthors (struct {mappers 0x00, lighters 0x08}) inline 0x20,
  environmentNameIdx 0x30, beatmapColorSchemeIdx 0x34, njs 0x38, njsOffset 0x3C, lightshowDataFilename 0x40, beatmapDataFilename 0x48.

### 2.4 Version detection (`BeatmapSaveDataHelpers.GetVersion`, PS4 0x9D22C0)
```
mov  rsi,[JsonSettings.static+0x18]          ; readableWithDefault
mov  rdx,[0x45006a8]                         ; MI DeserializeObject<VersionSerializedData>
call 0xba86f0                                ; JsonConvert::DeserializeObject[Object](String, JsonSerializerSettings)
test rax,rax / je -> return noVersion
rbx=[rax+0x10] (_version); if null or empty -> rbx=[rax+0x18] (version); null -> noVersion
call 0x2013f60                               ; System.Version::Parse
catch -> Debug.LogWarning("Unable to parse version"); return noVersion
```
Same as PC. v2 Info.dat has `_version`, v4 has `version`, so both are found. The PC loader rule is `GetVersion(info) < version4` → v2 path.

### 2.5 Difficulty-file dispatch on PS4 (`BeatmapDataLoader+<LoadBeatmapDataAsync>d__4::MoveNext` 0x96E240)
After `Task.WhenAll(audioData, beatmap, lightshow, defaultLightshow)`; array elements `[0x20]=audioData`, `[0x28]=beatmapJson`, `[0x30]=lightshow`, `[0x38]=defaultLightshow`:
```
96eb2b: mov r14,[rax+0x28]                ; beatmapJson; null/empty -> SetResult(null)
96eb80: call 0x9d22c0                     ; GetVersion(beatmapJson)
96eb96: mov rsi,[statics+0x10]            ; version3
96eb9f: call 0x2015620                    ; Version::op_LessThan
96ebdc: call 0x9edc80                     ; v2_6_0AndEarlier.GetBeatmapDataFromSaveDataJsonAsync(beatmapJson, defaultLightshow, ...)
96ed6a: mov rsi,[statics+0x18]            ; version4
96ed73: call 0x2015620                    ; op_LessThan
96edb0: call 0x9e7ac0                     ; Version3.GetBeatmapDataFromSaveDataJsonAsync(...)
96ee52: audioData null/empty -> result null   ; v4 needs audioData (BPMInfo.dat / AudioData.dat)
96eead: call 0x9e2770                     ; Version4.GetBeatmapDataFromSaveDataJsonAsync(audioData, beatmap, lightshow, defaultLightshow, ...)
```
The sync `LoadBeatmapData` (0x96D350, used by `GameplayCoreSceneSetupData.LoadTransformedBeatmapData` 0x1BF0B90) and
`LoadBasicBeatmapData(string)` (0x96D060) also call GetVersion with the same pattern.
* **v2 without a version field:** `GetVersion` → `noVersion` (0.0.0) < 3 → v2 loader. In
  `v2_6_0AndEarlier.GetBeatmapDataFromSaveData` (0x9EE220, strings "2.6.0"/"2.5.0" present) an empty version or one below 2.5.0 calls
  `BeatmapSaveData.ConvertBeatmapSaveDataPreV2_5_0Inline` (0x9E1C50), which matches PC.
* v2 parse: `JsonUtility::FromJson[Object]` 0xBAC590 with MI `FromJson[BeatmapSaveData]` 0x4500C40 (seen in 0x9EE120).
* **v4 caveat:** for v4 maps `FileSystemBeatmapLevelData._audioDataPath` must point to the audio data file (`audio.audioDataFilename`,
  e.g. `BPMInfo.dat`). Otherwise the async path returns null. For v2/v3 maps use `string.Empty` as PC does.
* Per-version loaders on PS4 (all body): v2 `GetBeatmapDataFromSaveDataJson[Async]` 0x9EE120 / 0x9EDC80, BasicInfo 0x9EDF40;
  v3 0x9E7FD0 / 0x9E7AC0, BasicInfo 0x9E7D80; v4 0x9E2A60 / 0x9E2770, BasicInfo 0x9E3D20.

---

## 3. Characteristics and environments

### 3.1 Characteristics
* `BeatmapCharacteristicCollection` (PS4 TypeDefIndex 11573; fields `_beatmapCharacteristicsBySerializedName` 0x10,
  `beatmapCharacteristics` 0x18, `disabledBeatmapCharacteristics` 0x20). Ctor 0x96AB50 has a body and matches PC: a characteristic with
  `requires360Movement` (SO field 0x45) is put in `disabled…` **and left out of the lookup** when
  `AppStaticSettingsSO.enable360DegreeLevels` (0x19) is false (disasm `cmp BYTE PTR [rax+0x45],0` / `cmp BYTE PTR [r14+0x19],0` @0x96AF58).
* Lookup `GetBeatmapCharacteristicBySerializedName(string)` **0x96B140** (body): null/whitespace → null, else `GetValueOrDefault`.
  On PS4, if 360/90 are disabled, `"360Degree"`/`"90Degree"` return null and those sets are skipped, matching the PC
  `continue`. Whether 90Degree is `requires360Movement` and what `enable360DegreeLevels` is on PS4 was not checked *(open; the user
  says PS4 plays 90 but not 360)*.
* `BeatmapCharacteristicSO` fields: `_serializedName` 0x30, `_sortingOrder` 0x40, `_containsRotationEvents` 0x44, `_requires360Movement` 0x45.
* Instance sources (Zenject-bound): `PlayerDataFileModel._beatmapCharacteristicCollection` @0x20, `SongRunningHelper._beatmapCharacteristics` @0x10,
  `MockBeatmapLoader` @0x28, plus several view controllers.

### 3.2 Environments
* `EnvironmentsListModel` (fields `_envInfos` 0x10, `_normalEnvironmentSerializedNames` 0x18, `_normalEnvironmentNames` 0x20,
  `_envInfoMap` 0x28). `GetEnvironmentInfoBySerializedName` **0x963990** and `…Safe` **0x963A20** both have bodies.
  `CreateFromAddressables` 0x963690 also has a body. Instance sources: `PlayerDataFileModel._environmentsListModel` @0x30,
  `MockBeatmapLoader` @0x20, `SongRunningHelper` @0x28, `CampaignFlowCoordinator` @0x100.
* PC default-env fallback reads `CustomLevelLoader._defaultEnvironmentInfo` / `_defaultAllDirectionsEnvironmentInfo` (Addressables
  AssetReferences loaded in `Awake`). On PS4 the fields and the prefab survive (`MainSystemInit._customLevelLoaderPrefab` @0x60, bound
  with `BindInterfacesAndSelfTo<CustomLevelLoader>` in `InstallBindings` 0x9F43C0). `Awake` is stripped, so the references are
  never loaded. Recommendation: resolve the fallback by name, `GetEnvironmentInfoBySerializedName("DefaultEnvironment")` for normal
  and `"GlassDesertEnvironment"` for all-directions *(inferred: these are the usual PC defaults; the prefab's GUIDs were not resolved)*,
  or use `…Safe` (falls back to `_envInfos[0]`).
* `EnvironmentName` stores the env's `serializedName` string (see 1.3).

---

## 4. PS4-specific differences

* `CustomLevelLoader`: everything except the ctor and the two AssetReference fields is stripped (no `[Inject]` fields, caches or consts).
  `CustomLevelPathHelper.kStandardLevelInfoFilename = "Info.dat"` survives.
* `ICustomLevelLoader`: **empty** interface (no `LoadBeatmapLevelData`, `CheckCustomBeatmapLevelDataExists`, `TryUnload`, `cacheCount`, `LoadBeatmapLevelCollectionAsync`).
* `CustomLevelFolderInfo`, `CustomPackFolderInfo`, `ICustomLevelProvider` and the file-system/streaming-assets providers: **absent**.
  `CustomLevelsSettingsAsyncInstaller` keeps only `_customLevelsEnabled` (0x28). `CustomLevelsSettings(bool enabled)` exists.
* `BeatmapLevelLoader` (PS4): ctor `(BeatmapLevelDataLoader, IBeatmapDataAssetFileModel, AudioClipAsyncLoader, InitData)`, so **no
  `ICustomLevelLoader` parameter or field** (PC has `_customLevelLoader`). `LoadBeatmapLevelDataAsync` MoveNext (0x97B9C0) goes straight
  from the LRU cache miss to `LoadBeatmapLevelDataFromAssetBundle` (0x97A790), with no `custom_level_` branch.
  `CheckBeatmapLevelDataFromCustomLevels` 0x97A640 and `LoadBeatmapLevelDataFromCustomLevels` 0x97A780 are `xor eax,eax; ret`
  stubs with no callers. **Hook point:** `LoadBeatmapLevelDataFromAssetBundle(BeatmapLevel, BeatmapLevelDataVersion, CancellationToken)`
  → for `custom_level_*` return `Task.FromResult<IBeatmapLevelData>(fsData)` (shared `Task.FromResult[Object]` 0xC3A990, needs the right
  MethodInfo). Do the same for `CheckBeatmapLevelDataExistsAsync` (MoveNext 0x97AF30 / `CheckBeatmapLevelDataFromAssetBundleExistsAsync` 0x97A650).
  The result is cached in `_loadedBeatmapLevelDataCache` (LRU, 0x18), and `HandleItemWillBeRemovedFromCache` (0x97AA20) calls `UnloadSong`.
* `BeatmapLevelsModel` (PS4): ctor `(BeatmapLevelsEntitlementModel, IBeatmapLevelLoader, IPlayerDataModel, LocalizationModel, IEnumerable<PackDefinitionSO>)`,
  so **no `ICustomLevelLoader` and no `_customLevelsRepository` field** (fields: ostAndExtras 0x10, dlc 0x18, allPacksCount 0x20,
  levelLoader 0x28, …, `_allLoadedBeatmapLevelsRepository` 0x50, `_allExistingBeatmapLevelsRepository` 0x58). Menu-side injection of the
  custom repository must be done by the plugin (separate recon topic).
* Data classes (`BeatmapLevel`, `BeatmapBasicData`, `BeatmapLevelPack`, `BeatmapLevelsRepository`, `FileSystemBeatmapLevelData`,
  `FileDifficultyBeatmap`, `FileSystemPreviewMediaData`, `EnvironmentName`, `StandardLevelInfoSaveData`, v4 `BeatmapLevelSaveData`):
  **signatures and field order match PC 1.40.6 exactly.** No extra or missing ctor params were found.
* Several of these classes have no TypeInfo slot in the PS4 binary (`FileSystemBeatmapLevelData`, `FileDifficultyBeatmap`,
  `FileSystemPreviewMediaData`, `CustomLevelLoader`, `BeatmapCharacteristicCollection`), so the plugin must look them up by name at runtime.
  Slots that do exist: `BeatmapLevel` 0x44CB1D0, `BeatmapBasicData` 0x44CB140, `BeatmapLevelPack` 0x44CB1F8,
  `BeatmapLevelsRepository` 0x44CB210, `EnvironmentName` 0x44CD428, `EnvironmentsListModel` 0x44CD458, `StandardLevelInfoSaveData` 0x44D3960,
  `BeatmapLevelSaveData` 0x44CB200, `SpriteAsyncLoader` 0x44D3758, `AudioClipAsyncLoader` 0x44CADF8, `BeatmapDataLoader` 0x44CB170,
  `Dictionary<(Char,Diff),BeatmapBasicData>` 0x44C38D0, `JsonSettings` 0x44CFD68, `JsonConvert` 0x44CFC40. These slots are lazily
  filled by `il2cpp_codegen_initialize_runtime_metadata` (0x261FF0), so read them only after the game has touched them.

### 2.6 / ABI note: `ColorScheme` 17-arg ctor (0x953380)
`(string colorSchemeId, string nameLocKey, bool useNonLocalizedName, string nonLocalizedName, bool isEditable, bool overrideNotes,
Color saberA, Color saberB, bool overrideLights, Color env0, Color env1, Color envW, bool supportsBoost, Color env0Boost,
Color env1Boost, Color envWBoost, Color obstacles)`. Disasm: rsi=id, rdx=locKey, cl=useNonLocalized, r8=nonLocalizedName,
r9b=isEditable; saberA=xmm0:xmm1, saberB=xmm2:xmm3, env0=xmm4:xmm5, env1=xmm6:xmm7 (each Color = 2 XMM, low 8 bytes each);
stack: [rsp+8]=overrideNotes, [rsp+0x10]=overrideLights, [rsp+0x18]=envW (16 B), [rsp+0x28]=supportsBoost, [rsp+0x30]=env0Boost,
[rsp+0x40]=env1Boost, [rsp+0x50]=envWBoost, [rsp+0x60]=obstacles, [rsp+0x70]=MethodInfo.
Easier: `il2cpp_object_new(ColorScheme)` and write the fields: colorSchemeId 0x10, nameLocKey 0x18, useNonLocalizedName 0x20,
nonLocalizedName 0x28, isEditable 0x30, overrideNotes 0x31, saberA 0x34, saberB 0x44, obstacles 0x54, overrideLights 0x64,
env0 0x68, env1 0x78, envW 0x88, supportsBoost 0x98, env0Boost 0x9C, env1Boost 0xAC, envWBoost 0xBC.

---

## 5. Open questions / risks

1. Newtonsoft deserialization of `StandardLevelInfoSaveData` (private `[SerializeField]` fields, no default ctor) and of v4
   `BeatmapLevelSaveData` via the non-generic API is **unexercised on PS4**. Needs a hardware smoke test. Fallback: a C JSON parser.
2. Default env AssetReference targets are unknown (prefab not inspected). Using names `DefaultEnvironment`/`GlassDesertEnvironment` is inferred.
3. `Dictionary<(Char,Diff),FileDifficultyBeatmap>` has no TypeInfo slot. The class comes from MI 0x44DE738's `klass` or from runtime
   inflation. Its `.ctor`/`TryAdd` method pointers resolve to shared code 0x1291FD0 / 0x12944F0, but the generic MethodInfo (with rgctx)
   should come from `il2cpp_class_get_method_from_name` on the inflated class *(inferred)*.
4. OGG decoding through `UnityWebRequestMultimedia` with `file://` paths on PS4 is not verified (the code path exists). Cover images go through
   `UnityWebRequestTexture` the same way.
5. Whether `90Degree` survives `BeatmapCharacteristicCollection` filtering on PS4 (depends on `requires360Movement` per SO and
   `enable360DegreeLevels`) is not verified.
