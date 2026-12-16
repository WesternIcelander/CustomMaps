# Recon: gates between "a custom BeatmapLevelPack exists" and "Solo gameplay starts"

Build: CUSA12878 patch 2.04 (IL2CPP, Unity 2022.3.33f1). PC reference: 1.40.6 decompiled.
VAs are `Il2cppUserAssemblies.prx` VAs as used by `tools/disasm.js` / the Redux dump.
Tags: **[verified]** = read in PS4 disassembly or data; **[inferred]** = reasoned, not checked on
PS4 code/data; **[PC]** = only seen in PC source.

Key finding up front: the PS4 compiler **inlined the stripped stubs into their callers**, so several
obvious hook targets are dead code:

| Stub | Body | Callers |
|---|---|---|
| `BeatmapLevelsModel::ReloadCustomLevelPackCollectionAsync` 0x009875A0 | `Task.FromResult<BeatmapLevelsRepository>(null)` | none direct; `UpdateCustomSongs` MoveNext inlines the `FromResult(null)` (see §2) |
| `BeatmapLevelLoader::LoadBeatmapLevelDataFromCustomLevels` 0x0097A780 | `xor eax,eax; ret` | none; inlined away in `LoadBeatmapLevelDataAsync` MoveNext |
| `BeatmapLevelLoader::CheckBeatmapLevelDataFromCustomLevels` 0x0097A640 | `xor eax,eax; ret` | none; inlined away |
| `CustomLevelsSettings::.ctor(bool)` 0x00961CB0 | `mov [rdi+0x10],sil; ret` | none; inlined into `InstallBindings` |

(Direct-call xrefs were found with a byte scan for E8/E9 rel32 targets over the prx.)

There is also **no `"custom_level_"` / `"custom_levelpack_"` string literal anywhere in the PS4
binary** (searched the Redux string-literal index): every PC check of these prefixes is gone
(entitlements, BeatmapLevelLoader, leaderboard view, obstacle merging). [verified]

---

## 1. CustomLevelsSettingsAsyncInstaller

PS4 class (dump l.78686): one field `_customLevelsEnabled` @0x28. The PC fields
`_fileSystemCustomLevelProvider` / `_streamingAssetsCustomLevelProvider` are gone.

- `LoadResourcesBeforeInstall` 0x009F10F0 [verified]:
  ```
  9f112b: call 0xb26b20   ; DiContainer::Resolve<AppStaticSettingsSO>
  9f1130: movzx eax,BYTE PTR [rax+0x1a]   ; AppStaticSettingsSO.enableCustomLevels
  9f1134: mov   BYTE PTR [rbx+0x28],al
  ```
- `<LoadResourcesBeforeInstallAsync>d__2::MoveNext` 0x009F1350 [verified]: same thing, no
  awaits, no provider calls (`DiContainer::ResolveId(typeof(AppStaticSettingsSO))`, then
  `9f14dc: movzx eax,[rax+0x1a]; mov [r13+0x28],al`, then `SetResult()`).
- `InstallBindings` 0x009F1270 [verified]: `Bind<CustomLevelsSettings>().FromInstance(new
  CustomLevelsSettings(_customLevelsEnabled)).AsSingle()` with the ctor inlined
  (`9f130b: movzx ebx,[rbx+0x28]` … `9f131f: mov [rax+0x10],bl`). No `ICustomLevelProvider`
  bindings.

So `enabled = AppStaticSettingsSO.enableCustomLevels` (offset 0x1A). Value on PS4: the
`AppStaticSettings` MonoBehaviour in `CUSA12878-patch0/Media/resources.assets` (name at file
offset 953208) is followed by the bytes `01 00 00` = requirePrivacyPolicy=1,
**enable360DegreeLevels=0, enableCustomLevels=0** [verified bytes; field mapping inferred from
the serialized layout, and consistent with PS4 having no 360 maps]. So `enabled` is **false**.

Is the installer used? `SinglePlayerLevelSelectionFlowCoordinator._customLevelsSettings` @0x108 is a
plain `[Inject]` (not `InjectOptional`), so a binding must exist or Zenject would throw when Solo
opens; the only binder is this installer. The MonoScript is in `globalgamemanagers.assets`.
**Used [inferred]**; which scene/prefab carries the MonoInstaller was not determined (would need an
asset tool to resolve the PPtr).

Hook options to make it true:
- **Recommended:** hook `InstallBindings` 0x009F1270: `*(uint8_t*)(this+0x28) = 1;` then call the
  original. Normal prologue (`push rbp; mov rbp,rsp; push r15; push r14; push rbx; push rax; cmp
  BYTE PTR [rip+…],0`), fine for the bridge's relocating detour. Must be installed before app init
  runs the installer (the bridge's post-`il2cpp_init` callback is early enough [inferred]).
- Alternative: hook `SinglePlayerLevelSelectionFlowCoordinator::get_enableCustomLevels` 0x01C1A250
  (`mov rax,[rdi+0x108]; movzx eax,[rax+0x10]; ret` + 4-byte nop = 16 bytes; reached only through the
  vtable slot `[vtable+0x268]`) to `return 1`. Works too but leaves `CustomLevelsSettings` false.
- Not usable: patching the `CustomLevelsSettings` ctor (inlined, never called).

## 2. LevelFilteringNavigationController and the Custom Songs tab

(Investigated by a helper pass; quotes from its notes.)

Fields: `_emptyCustomSongListInfoPrefab` +0xA8, `_levelSearchViewController` +0xC8,
`_beatmapLevelsModel` +0xD0, `_cancellationTokenSource` +0x100, `_enableCustomLevels` +0x119,
`_enabledLevelCategories` +0x140, `_ostBeatmapLevelPacks` +0x148, `_musicPacksBeatmapLevelPacks`
+0x150, `_customLevelPacks` +0x158, `_allOfficialBeatmapLevelPacks` +0x160, `_allBeatmapLevelPacks`
+0x168. `LevelSearchViewController._beatmapLevelPacks` +0x150. `LevelCategory`: None 0,
MusicPacks 1, CustomSongs 2, Favorites 3, All 4.

Flow [verified]:
- `LevelSelectionFlowCoordinator::DidActivate` 0x01BFCA40 passes `get_enableCustomLevels()`
  (`1bfd136: call [rax+0x268]`) into `LevelSelectionNavigationController::Setup` 0x01C3F3C0, which
  inlines `LevelFilteringNavigationController.Setup` (`mov BYTE PTR [r14+0x119],al`) and calls
  `SetupBeatmapLevelPacks` 0x01C2FB30. (Standalone `LFNC::Setup` 0x01C2FAA0 has no direct callers;
  `SetupBeatmapLevelPacks` has two: 0x1c2fadd, 0x1c3f42e.)
- `SetupBeatmapLevelPacks` (same as PC): nulls +0x168/+0x158, builds OST/DLC lists, and adds
  `LevelCategory.CustomSongs` **only if** `[rbx+0x119]` (`cmp BYTE PTR [rbx+0x119],0` /
  `mov DWORD PTR [rax+rcx*4+0x20],0x2`). When custom is disabled it sets +0x168 = ost+music and
  pushes it into the search VC; when enabled, +0x168 stays null until the custom load finishes.
- `SelectLevelCategoryViewController::Setup` 0x01C2FF20 filters its serialized
  `_allLevelCategoryInfos` by the enabled set. Whether the PS4 prefab actually has a CustomSongs
  entry (icon + localization key) is **serialized data, not verified**.
- `UpdateSecondChildControllerContent` 0x01C30DD0: for CustomSongs, if `[+0x158] != null` it goes
  straight to `ShowPacksInSecondChildController` 0x01C31B90; otherwise it shows the loading control
  and starts `<UpdateCustomSongs>d__54` (the `UpdateCustomSongs` stub 0x01C32100 itself has no
  callers; `AsyncVoidMethodBuilder.Start` is inlined).
- `<UpdateCustomSongs>d__54::MoveNext` 0x01C329F0 **does not call** 0x009875A0; the stub's body is
  inlined:
  ```
  1c32bf7: mov rsi,[0x45094a0] ; MethodInfo* Task`1[BeatmapLevelsRepository] FromResult
  1c32bfe: xor edi,edi
  1c32c00: call 0xc3a990       ; Task::FromResult[Object](null)
  ```
  then `repo?.beatmapLevelPacks ?? Empty` → `[+0x158]`, `+0x168 = ost.Concat(music).Concat(custom)
  .ToArray()`, search VC +0x150 = +0x168, `UpdateSecondChildControllerContent(selected)`.
- Result today (if the flag were true): Custom Songs shows a spinner, then an empty list.

**Hooking `ReloadCustomLevelPackCollectionAsync` does nothing for the UI.** Recommended: post-hook
`SetupBeatmapLevelPacks` 0x01C2FB30; after the original, if `[this+0x119]` and we have packs:
`[this+0x158] = BeatmapLevelPack[]` (IL2CPP arrays implement `IReadOnlyList<T>` [inferred]),
`[this+0x168] = ost(+0x148) + music(+0x150) + ours`, and `[[this+0xC8]+0x150] = [this+0x168]`.
The async MoveNext then never runs (the +0x158 null check short-circuits), and the hook runs on every
Solo entry, a natural rescan point. Use the same `BeatmapLevelPack` objects that go into
`BeatmapLevelsModel` (§3). Write the fields with GC write barriers if the GC needs them (Boehm on
PS4 IL2CPP: plain stores are fine [inferred]).

## 3. BeatmapLevelsModel

PS4 fields (dump l.43546): `ostAndExtrasBeatmapLevelsRepository` 0x10, `dlcBeatmapLevelsRepository`
0x18, `allPacksCount` 0x20, `levelLoader` 0x28, `_packDefinitions` 0x30, `_playerDataModel` 0x38,
`_localizationModel` 0x40, `_entitlements` 0x48, `_allLoadedBeatmapLevelsRepository` 0x50,
`_allExistingBeatmapLevelsRepository` 0x58. No `_customLevelLoader`, no `_customLevelsRepository`.
The ctor 0x009869B0 takes no `ICustomLevelLoader`.

`LoadAllBeatmapLevelPacks` 0x00986E00 [verified] = PC minus the custom block. Four lists; for each
`PackDefinitionSO`: `CreateBeatmapLevelPack` (0x00987B20) → full pack added to *list1*; filtered
pack kept if non-empty and not (sensitivity ≤ Safe && `pack.contentRating == Explicit(3)`)
(`987263: cmp [rax+0xb4],1; jg` / `98726c: cmp DWORD PTR [rax+0x44],3`); tags `&3 == 1`→OST list,
`&2`→DLC list, `&3 != 2`→`_entitlements.AddAlwaysOwnedPack` (0x00986200); always → *list2*.
Then:
```
9873b6: new BeatmapLevelsRepository(ostList)  -> [rbx+0x10]
9873d9: new BeatmapLevelsRepository(dlcList)  -> [rbx+0x18]
9873f7: new BeatmapLevelsRepository(list1)    -> [rbx+0x58]  _allExisting
987416: new BeatmapLevelsRepository(list2)    -> [rbx+0x50]  _allLoaded
```
Callers: ctor (`986be1`), `ReloadAllBeatmapLevelPacks` 0x00987B10 (`jmp 0x986e00`), and
`ExplicitContentWarningViewController.<HandleClickedEvent>d__9::MoveNext` (`call` at 0x1d5e4e2).

Lookups [verified]:
| Method | Repo |
|---|---|
| `GetLevelPackForLevelId` 0x00987620 | `[rdi+0x50]` _allLoaded |
| `GetLevelPack` 0x00987700 | `[rdi+0x50]` |
| `GetAllPacks` 0x00987770 | `[rdi+0x50]` |
| `GetBeatmapLevel` 0x00987780 | `[rdi+0x58]` _allExisting |
| `LoadBeatmapLevelDataAsync` MoveNext 0x009884E0 | `[r12+0x50]` TryGetValue |
| `CheckBeatmapLevelDataExistsAsync` MoveNext 0x00987EC0 | `[r12+0x50]` |

**Where to add custom packs:** post-hook `LoadAllBeatmapLevelPacks` 0x00986E00: after the original,
replace `[this+0x50]` and `[this+0x58]` with `new BeatmapLevelsRepository(oldRepo.beatmapLevelPacks
+ customPacks)` (ctor 0x00985770 takes `IEnumerable<BeatmapLevelPack>`; it does `ToArray` and builds
the id dictionaries; a `BeatmapLevelPack[]` works as the argument). This matches PC (custom packs go
to both list1 and list2) and survives the explicit-content reload. If the scan finishes after the
model was built, call `ReloadAllBeatmapLevelPacks` (0x00987B10) on the model instance to rebuild.
Leave `allPacksCount` alone. Don't use `BeatmapLevelsRepository.AddBeatmapLevel` (it doesn't add the
pack to `_idToBeatmapLevelPack`).

`LoadBeatmapLevelDataAsync` MoveNext 0x009884E0 [verified], same as PC:
```
988662: mov r15,[r12+0x50]           ; _allLoaded
9886ab: call Dictionary::FindEntry   ; TryGetValue(levelID) — miss -> LoadBeatmapLevelDataResult.Error
9886d8: call 0x986520                ; _entitlements.GetLevelEntitlementStatusAsync
988758: cmp DWORD PTR [r14+0x50],1   ; != Owned -> Error
98875f: mov r14,[r12+0x28]           ; levelLoader
98886f: call [rax]                   ; IBeatmapLevelLoader.LoadBeatmapLevelDataAsync(level, version, ct)
```
(PC doesn't call `_customLevelLoader` here either; the custom branch is inside `BeatmapLevelLoader`.)

**PS4 `IBeatmapLevelLoader` = `BeatmapLevelLoader`** (only implementer; dump l.42890). Fields:
`_loadedBeatmapLevelDataCache` (LRUCache<string,IBeatmapLevelData>) 0x18, `_beatmapLevelDataLoader`
0x20, `_beatmapDataAssetFileModel` 0x28, `_audioClipAsyncLoader` 0x30.
`<LoadBeatmapLevelDataAsync>d__13::MoveNext` 0x0097B9C0 [verified]:
```
97badb: call LRUCache::TryGetFromCache(levelID)   ; hit -> LoadBeatmapLevelDataResult.Success(value)
97bb45: call 0x97a790   ; LoadBeatmapLevelDataFromAssetBundle(level, version, ct)
97bbe4: call LRUCache::Add                        ; if non-null
```
No custom branch at all. For an unknown id it goes to the asset-bundle path (StreamingAssets
`BeatmapLevelsData/<id>` and then `IBeatmapDataAssetFileModel.GetAssetBundleFileForBeatmapLevelAsync`,
PC logic [PC]); for a `custom_level_…` id this finds nothing → `null` → `FromValue(null)` → error
[inferred from PC; PS4 asset path not traced]. `<CheckBeatmapLevelDataExistsAsync>d__14` 0x0097AF30:
`IsInCache` → else `CheckBeatmapLevelDataFromAssetBundleExistsAsync` 0x0097A650 [verified].

**The cache is the injection point:** both MoveNexts consult `_loadedBeatmapLevelDataCache` first.
Pre-hook `BeatmapLevelLoader::LoadBeatmapLevelDataAsync` 0x0097A3E0 and
`CheckBeatmapLevelDataExistsAsync` 0x0097A510 (stubs, reached only via the interface; no direct
callers): if `level.levelID` (+0x18) is one of ours and not in the cache, build a
`FileSystemBeatmapLevelData` (exists on PS4, ctor 0x00989B70: `(name, audioClipPath, audioDataPath,
Dictionary<(BeatmapCharacteristicSO,BeatmapDifficulty), FileDifficultyBeatmap>)`) and
`LRUCache.Add(levelID, data)` (shared impl 0x016AF990; or `il2cpp_class_get_method_from_name(cache->klass,
"Add", 2)`), then call the original. The original then returns `Success(data)` from the cache without
touching asset bundles. This avoids constructing a `Task<LoadBeatmapLevelDataResult>`. On eviction,
`HandleItemWillBeRemovedFromCache` 0x0097AA20 calls `AudioClipAsyncLoaderExtensions.UnloadSong`
(dispatches on `IFilePathSongAudioClipProvider` → `AudioClipAsyncLoader.Unload(string)`) and
`BeatmapLevelDataLoader.TryUnload(id)` (dictionary `Remove` miss → no-op) [verified]: safe.
`MainFlowCoordinator` calls `ClearLoadedBeatmapLevelsCaches` (→ `levelLoader.ClearCache()`), which
is fine because the hook re-adds on demand.

## 4. Entitlements and other per-level checks

`BeatmapLevelsEntitlementModel` (dump l.43527): `_additionalContentEntitlementModel` 0x10,
`_alwaysOwnedBeatmapLevelIds` 0x18 (HashSet<string>), `_alwaysOwnedPacksIds` 0x20.

`GetLevelEntitlementStatusAsync` 0x00986520 [verified]: `if (_alwaysOwnedBeatmapLevelIds.Contains(id))
return FromResult(Owned)` (`9865c6: mov edi,1; jmp Task::FromResult`), else tail-calls
`IAdditionalContentEntitlementModel.GetLevelEntitlementStatusAsync` (`986644: jmp r8`). **The PC
`StartsWith("custom_level_")` → Owned branch is gone.** `GetPackEntitlementStatusAsync` 0x00986650:
same shape (`_alwaysOwnedPacksIds`, no `custom_levelpack_` branch).

The platform model is `SonyPlatformAdditionalContentModel`. `<GetLevelEntitlementStatusInternalAsync>d__10`
0x009BCF60 [verified]: awaits `EnsureDataValidity`; if false → `Failed (0)`; else
`2 - HasLevelEntitlement(id)` (`9bd11a: call 0x9bbfe0; 9bd122: mov r14d,2; sub r14d,eax`).
`HasLevelEntitlement` 0x009BBFE0 for an id not in `SonyLevelProductCollectionModel` logs
`Debug.LogError("Product data not found for level id: " + id)` and returns false. So a custom id is
**NotOwned (2)** (or Failed if PSN data is invalid). `EntitlementStatus`: Failed 0, Owned 1,
NotOwned 2. Pack path: same pattern [inferred from the identical structure; not disassembled].
`GetLevelDataVersion` 0x009BC260 for an unknown id returns 0 without logging [verified].

Consequences if nothing is done: `BeatmapLevelsModel.LoadBeatmapLevelDataAsync` /
`CheckBeatmapLevelDataExistsAsync` return Error/false; the level list shows lock icons
(`LevelListTableCell.RefreshAvailabilityAsync` 0x01D36C70), the detail view shows a buy button
(PC `StandardLevelDetailViewController` entitlement check), the pack cell shows locked, and the
level filter's "owned only" drops them [PC callers; same methods exist on PS4].

**Fix with no hooks:** when registering packs (the `LoadAllBeatmapLevelPacks` post-hook), add every
custom level id to `[[model+0x48]+0x18]` and every custom pack id to `[[model+0x48]+0x20]` via
`HashSet<string>.Add` (look it up on the set's klass with `il2cpp_class_get_method_from_name(...,
"Add", 1)` and `il2cpp_runtime_invoke`, or call the shared method). Both entitlement methods then
return Owned before reaching the Sony model. Alternative: hook 0x00986520 / 0x00986650 and return
`Task.FromResult(Owned)` for our prefix (reuse the existing `FromResult[Int32Enum]` 0x00C3A760 with
MethodInfo slot 0x045094B8, as the original does).

Other places that, on PC, special-case `custom_level_` and on PS4 no longer do [verified no literal]:
- `BeatmapDataTransformHelper.IsObstaclesMergingNeeded` 0x00960E30 = `return !screenDisplacement`
  (PC also excludes custom). Effect: overlapping walls in custom maps get merged when screen
  displacement is off. Cosmetic; hook to `return 0` for ours if it matters.
- `PlatformLeaderboardViewController.Refresh` 0x01C263D0: no "custom levels not supported" early-out
  → it will try to fetch a PSN leaderboard for a custom id. Leaderboard ids come from a static
  `SonyLeaderboardIdsSO` table (difficultyBeatmapId → uint), so a custom id has no board; expect an
  empty/error leaderboard panel and a skipped or failed score upload [inferred, not traced].
  Candidate for a later hook (show "no leaderboard") once tested.

`BeatmapLevel` fields a custom level must set (PS4 layout, dump `class BeatmapLevel`): version 0x10
(PC custom uses -1), `hasPrecalculatedData` 0x14, levelID 0x18, songName 0x20, songSubName 0x28,
songAuthorName 0x30, allMappers 0x38, allLighters 0x40, bpm 0x48, integratedLufs 0x4C (PC custom
default -6), songTimeOffset 0x50, previewStartTime 0x54, previewDuration 0x58, songDuration 0x5C,
contentRating 0x60, previewMediaData 0x68, beatmapBasicData dictionary (ctor arg). Use the ctor
0x0097DA20. `PlayerSensitivityFlag`: Unknown 0, Safe 1, Themes 2, Explicit 3; use **Safe** (our packs
are added after the explicit filter, but `CreateBeatmapLevelPack`-style censoring isn't applied to
them either). `BeatmapLevelPack` ctor 0x00985280 `(packID, packName, shortPackName, coverImage,
smallCoverImage, PackBuyOption, BeatmapLevel[], PlayerSensitivityFlag)`.

`hasPrecalculatedData`: `StandardLevelDetailView::SetContentForBeatmapData` 0x01C4B380 [verified]
`cmp BYTE PTR [rax+0x14],0` → true: `SetContent()` (reads `BeatmapBasicData` counts +
`songDuration`); false: `CalculateAndSetContent()`, which on PC loads the level data, **loads the
whole song AudioClip just to get its length**, and parses the beatmap for counts. Recommendation:
set `hasPrecalculatedData = true`, compute note/obstacle/bomb counts and `songDuration` (from the
Ogg header) in the plugin, and fill `BeatmapBasicData`. That keeps the detail view from loading audio
and parsing JSON on every selection, and `LevelListTableCell` then shows the duration (PC hides it
when `!hasPrecalculatedData && songDuration≈0`). [design choice; PC behaviour verified, PS4 branch
verified]

## 5. Start-level path

(Investigated by a helper pass; summarised.) Once `BeatmapLevelsModel.LoadBeatmapLevelDataAsync`
returns a `FileSystemBeatmapLevelData`, **nothing downstream needs Addressables, asset bundles or
precomputed data**. Reading files, parsing v2/v3/v4 beatmaps, and loading audio and covers are all
present on PS4.

- `MenuTransitionsHelper::StartStandardLevel` 0x01BF4630 → `StandardLevelScenesTransitionSetupDataSO::Init`
  0x01BF4920 (the overload that takes `BeatmapLevelsModel`; level data is loaded later) [verified].
- `InitEnvironmentInfo` 0x01BF7ED0: `GetDifficultyBeatmapData` → environment name → `_envInfoMap`
  lookup (`GetEnvironmentInfoBySerializedName` inlined, `1bf8012`). If the lookup returns null, PC
  returns early and scene setup later dereferences the null environment. **Every
  `BeatmapBasicData.environmentName` must be a serialized name present in the PS4
  `EnvironmentsListModel`**, so map unknown names to the default environment. [verified branch shape;
  crash inferred from PC]
- `GameplayCoreSceneSetupData` indexes `beatmapLevel.beatmapBasicData[(characteristic, difficulty)]`:
  every offered difficulty needs an entry [PC, inferred for PS4].
- `LevelScenesTransitionSetupDataSO::BeforeScenesWillBeActivatedAsync` 0x01BF3E60 →
  `GameplayCoreSceneSetupData.LoadTransformedBeatmapDataAsync` MoveNext 0x01BF1750:
  `GetLevelDataVersionAsync` (Sony: unknown id → `Original`) → `BeatmapLevelsModel.LoadBeatmapLevelData`
  (the §3 gate) → `AudioClipAsyncLoaderExtensions.LoadSong` → `GetDifficultyBeatmapData` →
  `BeatmapDataLoader.LoadBeatmapDataAsync` → `BeatmapDataTransformHelper.CreateTransformedBeatmapData`
  [verified]. The sync `LoadTransformedBeatmapData` (which requires `IAssetSongAudioClipProvider`) is
  only used by editor-only installers on PC.
- `BeatmapDataLoader.LoadBeatmapDataAsync` MoveNext 0x0096E240: `BeatmapSaveDataHelpers.GetVersion`,
  then the v2 (`96ebdc`), v3 (`96edb0`) or v4 (`96eead`) loader. **All three formats are supported.** If
  there is no lightshow, the default comes from `targetEnvironmentInfo.defaultLightshowAsset` [verified].
- File access: `FileSystemBeatmapLevelData.GetBeatmapStringAsync` 0x00989C50 →
  `FileDifficultyBeatmap.GetBeatmapStringAsync` 0x009898E0 →
  `BeatmapLevelDataUtils.ReadAllTextFromPathAsync` 0x00981930. For paths without `://` it does
  `Task.Run(ReadAllTextFromPath)` (0x00981240), which uses `System.IO.File.ReadAllBytes` and handles gzip.
  Constructors: `FileSystemBeatmapLevelData` 0x00989B70, `FileDifficultyBeatmap` 0x009898D0 [verified].
- Song audio: `LoadSong` 0x0097C9E0 dispatches `IFilePathSongAudioClipProvider` →
  `AudioClipAsyncLoader.Load(string)`. The bound loader is `MediaAsyncLoader` (MainSystemInit
  0x009F43C0). `LoadAudioClipFromFilePathAsync` 0x01D70180 → MoveNext 0x01D70520 builds
  `"file:///" + UnityWebRequest.EscapeURL(path)` and uses an inlined
  `UnityWebRequestMultimedia.GetAudioClip` with `streamAudio = true`. The audio type is WAV for `.wav`,
  otherwise OGGVORBIS. **Not stripped** [verified]. **Untested on hardware:** whether `file:///` plus an
  escaped `/data/...` path works on PS4, and whether streamed Ogg decodes. The fallback is decoding
  natively (stb_vorbis) and using `AudioClip.Create`/`SetData`, or pre-seeding `AudioClipAsyncLoader`'s
  cache.
- Preview and cover: `FileSystemPreviewMediaData` exists (ctor 0x0098A3B0). `GetCoverSpriteAsync`
  0x0098A550 → `SpriteAsyncLoader` → `MediaAsyncLoader.LoadSpriteAsync` (UnityWebRequestTexture,
  `Sprite.Create`). `GetPreviewAudioClip` 0x0098A570 → `AudioClipAsyncLoader.Load(string)`. Pass the DI
  singletons `SpriteAsyncLoader` and `AudioClipAsyncLoader` to its ctor [verified].
- `hasPrecalculatedData = false` takes the slow path: `CalculateAndSetContentAsync` MoveNext 0x01C4BDD0
  loads the whole song (`1c4c24c`) just to read its length, then calls `LoadBasicBeatmapDataAsync`. See
  §4 for the recommendation to precompute [verified].
- Side note: PS4 `MainSystemInit::InstallBindings` still does
  `BindInterfacesAndSelfTo<CustomLevelLoader>().FromComponentInNewPrefab` (`9f51d7`). The type is bound,
  but its loading methods are stripped and nothing on the paths above calls it.

## 6. Recommended minimal hook set

Five detours. Entitlements need no hook.

| # | Target (VA) | Kind | Replacement does |
|---|---|---|---|
| H1 | `CustomLevelsSettingsAsyncInstaller::InstallBindings` 0x009F1270 | pre | `this[0x28] = 1`, then call the original. Enables the Custom Songs category in Solo. (Alternative: `SinglePlayerLevelSelectionFlowCoordinator::get_enableCustomLevels` 0x01C1A250 → `return 1`.) |
| H2 | `BeatmapLevelsModel::LoadAllBeatmapLevelPacks` 0x00986E00 | post | Call the original. If we have packs: `[this+0x50] = new Repo(old50.packs + ours)`, `[this+0x58] = new Repo(old58.packs + ours)` (ctor 0x00985770). Add our level ids to `[[this+0x48]+0x18]` and our pack ids to `[[this+0x48]+0x20]` (`HashSet<string>.Add`). Covers the ctor, `ReloadAllBeatmapLevelPacks` and the explicit-content reload. |
| H3 | `LevelFilteringNavigationController::SetupBeatmapLevelPacks` 0x01C2FB30 | post | If `[this+0x119]`: set `[this+0x158]` to our `BeatmapLevelPack[]`, `[this+0x168]` to OST(+0x148) + music(+0x150) + ours, and `[[this+0xC8]+0x150]` to `[this+0x168]`. Shows our packs in the Custom Songs tab, All and search, and keeps the stubbed async loader from running. |
| H4 | `BeatmapLevelLoader::LoadBeatmapLevelDataAsync` 0x0097A3E0 | pre | If `level.levelID` is ours and not in `[this+0x18]` (the LRU cache), build a `FileSystemBeatmapLevelData` and `LRUCache.Add(id, data)`. Then call the original, which returns `Success(data)` from the cache. |
| H5 | `BeatmapLevelLoader::CheckBeatmapLevelDataExistsAsync` 0x0097A510 | pre | Same cache seeding as H4. Makes the Play and Practice buttons interactable. |

Pack construction (no hook needed):
- Build `BeatmapLevel` (ctor 0x0097DA20) with id prefix `custom_level_`, contentRating Safe, a
  `FileSystemPreviewMediaData` (ctor 0x0098A3B0), and `BeatmapBasicData` per (characteristic,
  difficulty) with a valid PS4 `environmentName`.
- Set `hasPrecalculatedData = true`, with counts and duration computed by the plugin.
- Build `BeatmapLevelPack` with ctor 0x00985280.
- Scan before `BeatmapLevelsModel` is constructed. If the scan finishes later, call
  `ReloadAllBeatmapLevelPacks` (0x00987B10).
- Skip 360/90 characteristics: AppStaticSettings has `enable360DegreeLevels = 0`, and the user says the
  PS4 can't play them.

Optional and later:
- `IsObstaclesMergingNeeded` 0x00960E30: return false for our ids, to match PC.
- `PlatformLeaderboardViewController::Refresh` 0x01C263D0: early-out for our ids.
- If entitlement seeding proves awkward, use hooks on 0x00986520 and 0x00986650 instead.

Not useful as hook targets: `ReloadCustomLevelPackCollectionAsync` 0x009875A0,
`Load/CheckBeatmapLevelDataFromCustomLevels` 0x0097A780/0x0097A640, and the `CustomLevelsSettings`
ctor 0x00961CB0. All of them were inlined, so they are never called.

### Risks and open items
1. **Audio:** the `file:///` UnityWebRequest with a streamed OGGVORBIS clip on PS4 is unverified. Test
   it first. The fallback is native decoding with `AudioClip.Create`/`SetData`, seeded into
   `AudioClipAsyncLoader`. This affects both preview and gameplay.
2. **Category UI data:** the PS4 `SelectLevelCategoryViewController._allLevelCategoryInfos` may have no
   CustomSongs entry (serialized, unverified). If so, the tab won't appear even with H1, and we would
   need to append a `LevelCategoryInfo`. `_emptyCustomSongListInfoPrefab` may also be null on PS4.
3. **Environment names:** an unknown `environmentName` probably gives a null environment and a crash
   during scene setup. Validate names against `EnvironmentsListModel`.
4. **Leaderboards and score upload:** with no custom check on PS4, the game will try a PSN leaderboard
   for custom ids. Ids come from the static `SonyLeaderboardIdsSO` table, so expect an empty panel or an
   error log, and possibly a failed upload attempt (inferred). Local `PlayerData` stats are keyed by
   level id string, so local scores should just work, and our ids get written into the save
   (inferred). The id must be stable across rescans; derive it from the folder name or hash.
5. **Timing:** H1 must be installed before the app-init scene runs installers. H2 needs the packs
   ready at `BeatmapLevelsModel` construction, or a manual reload afterwards. Because the UI hook (H3)
   reads the model's packs, both must use the same objects.
6. **GC:** objects the plugin creates and keeps only in native memory (packs, levels, repos) must be
   rooted with `il2cpp_gchandle_new` or stored in managed fields, or the GC can collect them.
7. **Null cover sprites** on packs and levels (PC custom packs pass null). Some PS4 cells may not handle
   null. Supply a default sprite.
8. The `AppStaticSettings` byte mapping (`enableCustomLevels = 0`) was read from raw serialized bytes.
   It is consistent with the code, but not confirmed with an asset tool.
9. Which prefab or scene holds `CustomLevelsSettingsAsyncInstaller` was not determined. It is inferred
   to be in use because the `[Inject]` is non-optional.
