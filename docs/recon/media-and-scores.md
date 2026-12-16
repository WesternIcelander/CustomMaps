# Recon: media loading (covers, audio) and scores for custom levels

PS4 CUSA12878 patch 2.04 (Unity 2022.3.33f1, IL2CPP) compared with PC 1.40.6.
VAs are in `Il2cppUserAssemblies.prx`, as `tools/disasm.js` prints them.
**[V]** = verified in the disassembly, dump or binaries. **[I]** = inferred, needs a runtime test.

---

## A. Media

### A1. `MediaAsyncLoader` on PS4 (TypeDefIndex 17922): bodies present, same logic as PC

| Method | Stub VA | MoveNext VA | What it does |
|---|---|---|---|
| `LoadWebpage(string, CancellationToken)` | 0x01D70070 | 0x01D72120 | `UnityWebRequest.Get`, returns text |
| `LoadAudioClipFromFilePathAsync(string)` (the `IMediaAsyncLoader` method) | 0x01D70180 | n/a | `LoadAudioClipAsync(path, streamAudio: true)` |
| `LoadAudioClipAsync(string filePath, bool streamAudio)` | 0x01D70190 | 0x01D70520 | see below |
| `LoadTextureAsync(string, CancellationToken)` | 0x01D702A0 | 0x01D71960 | `UnityWebRequestTexture.GetTexture(url)` → `DownloadHandlerTexture.GetContent` |
| `LoadSpriteAsync(string, CancellationToken)` | 0x01D703B0 | 0x01D70D90 | same as the texture path, then copies into a new mipmapped `Texture2D` (`SetPixels`, `Apply(true,true)`), then `Sprite.Create(tex, rect, (0.5,0.5), 256, 0, FullRect, 0, false)` |

Audio, from MoveNext 0x01D70520 **[V]**:
1. `AudioTypeHelper.GetAudioTypeFromPath(path)` (0x003F81A0): `.wav` → `AudioType.WAV` (20), anything else → **`AudioType.OGGVORBIS` (14)**. So `.egg` asks for Ogg Vorbis. Same as PC.
2. URL from the inlined `FileHelpers.GetEscapedURLForFilePath` (0x003FC3E0): if the path contains `"://"` it is used **as is**. Otherwise it becomes **`"file://" + UnityWebRequest.EscapeURL(path)`**. PC uses `"file:///"`; PS4 uses two slashes, so an absolute `/data/...` path is expected.
3. A new `DownloadHandlerAudioClip` via the icall `DownloadHandlerAudioClip::Create(DownloadHandlerAudioClip,String,AudioType)`, then `new UnityWebRequest(url, "GET", dh, null)`. This is `UnityWebRequestMultimedia.GetAudioClip`, inlined.
4. `set_streamAudio(streamAudio)` icall. Streaming is **true** on the `LoadAudioClipFromFilePathAsync` path, which `AudioClipAsyncLoader` uses.
5. `BGLib.UnityExtension.UnityWebRequestExtensions.SendWebRequestAsync` (0x00400CA0). If the result is Success, `DownloadHandlerAudioClip::get_audioClip()`. Otherwise it returns null.

Sprites: `UnityWebRequestTexture` + `DownloadHandlerTexture` (icalls `DownloadHandlerTexture::Create(...,Boolean)` and `InternalGetTextureNative()`). This is **not** `File.ReadAllBytes` + `LoadImage`. Same as PC **[V]**.

**Escaping caveat [I]:** `EscapeURL` form-encodes the path: `/` → `%2F`, space → `+`. PS4 would build `file://%2Fdata%2Fbeatsaber%2FCustomLevels%2F1a2b+(Song+-+Mapper)%2Fsong.egg`. Whether Unity's PS4 file transport decodes that back to the right path (including `+` → space) is untested, and the base game may never use this path on PS4. **Workaround that needs no hook:** give the game a path that already contains `://`, e.g. `file:///data/beatsaber/CustomLevels/<percent-encoded folder>/song.egg`, and it goes to UnityWebRequest unchanged. `FileSystemPreviewMediaData` uses `Path.Join(root, file)`, which still works on such a root. Keep plain filesystem paths for the `.dat` files that `FileSystemBeatmapLevelData` reads with `System.IO`.

### A2. Engine pieces on PS4

All of these are registered by name in `eboot.bin`, which holds UnityPlayer and libil2cpp. The prx resolves them via `il2cpp_resolve_icall` **[V]**:
`UnityWebRequest::Create/BeginWebRequest`, `DownloadHandlerAudioClip::Create/set_streamAudio/get_audioClip`, `DownloadHandlerTexture::Create/InternalGetTextureNative`, `DownloadHandlerBuffer::Create`, `ImageConversion::LoadImage`, `Sprite::CreateSprite`, `AudioClip::Construct_Internal/CreateUserSound/SetData/GetData/LoadAudioData/get_loadState`, `Texture2D::Internal_Create/LoadRawTextureData/ApplyImpl/SetPixelsImpl`.

Managed wrappers with bodies in the prx **[V]**: `ImageConversion.LoadImage(Texture2D, byte[], bool)` 0x02EA1310, `(Texture2D, byte[])` 0x02EA1380. `Sprite.Create(...)` 0x02E7D720 and 0x02E7D730. `AudioClip.Create(name, len, ch, freq, stream)` 0x02DE2EA0, plus the overloads with callbacks 0x02DE2EC0 and 0x02DE3170. `AudioClip.SetData(float[], int)` 0x02DE2BF0. `Texture2D.LoadRawTextureData(byte[])` 0x02E3E8D0, `(IntPtr,int)` 0x02E3E780. `Texture2D.Apply()` 0x02E3EB40. `UnityWebRequestMultimedia.GetAudioClip` 0x031E2410. `UnityWebRequestTexture.GetTexture` 0x031E81A0. `DownloadHandlerAudioClip.GetContent` 0x031E2380. `DownloadHandlerTexture.GetContent` 0x031E8110.

Ogg Vorbis decoding on PS4. Evidence that it is present **[V]**, though it has not been proven at runtime:
- `eboot.bin` contains the strings `FMOD Ogg Vorbis Codec`, `.\src/fmod_codec_oggvorbis.cpp`, `FMOD Vorbis Codec`, `fmod_codec_fsbvorbis.cpp`, `OggS`, `.ogg`, `OGGVORBIS`, and the libvorbis codebook tags (`vorbis`+`BCV`). It also contains `FMOD AT9 Codec`, `orbis/src/fmod_codec_at9.cpp` and `libSceAjm`.
- The game's own audio is Vorbis. FSB5 headers found in `Media/resources.resource` all have codec mode **15 = VORBIS** (23 clips). The song bundles in `StreamingAssets` are LZ4-compressed and were not opened.
- Conclusion: the FMOD Ogg Vorbis codec that `UnityWebRequestMultimedia` uses for `AudioType.OGGVORBIS` is linked in. Whether `file://` streaming works is the remaining unknown.
- Image decoders: libpng and libjpeg-turbo 2.1.2 strings are in eboot, so `LoadImage` and `DownloadHandlerTexture` should handle PNG and JPG **[V for presence]**.

### A3. Preview and full-song plumbing

- `AudioClipAsyncLoader` (17908) has full bodies. `Load(string path)` 0x01D6EA40 → lambda 0x01D6F6C0 → `IMediaAsyncLoader.LoadAudioClipFromFilePathAsync` (streaming). `Load(IFilePathSongAudioClipProvider)` 0x01D6EB40. `Load(IFilePathSongPreviewAudioClipProvider)` 0x01D6E990. Results are cached by path hash and reference-counted. `CreateDefault()` 0x01D6E610 builds `AudioReferenceCountingCache` + `MediaAsyncLoader`.
- `AudioClipAsyncLoaderExtensions` **[V]**:
  - `LoadPreview(loader, BeatmapLevel)` 0x0097C880 → `beatmapLevel.previewMediaData.GetPreviewAudioClip()`.
  - `LoadSong(loader, IBeatmapLevelData)` 0x0097C9E0 checks `IAssetSongAudioClipProvider` first, then `IFilePathSongAudioClipProvider` with a non-empty `songAudioClipPath` → `loader.Load(provider)`. Otherwise it returns `Task.FromResult(null)`.
  - `UnloadPreview` 0x0097C930. `UnloadSong` 0x0097AAC0.
- Present with bodies on PS4 **[V]**:
  - `FileSystemPreviewMediaData : IPreviewMediaData` (11686). ctor `(SpriteAsyncLoader, AudioClipAsyncLoader, rootPath, coverFile, previewAudioFile)` 0x0098A3B0 uses `Path.Join`. `GetCoverSpriteAsync` 0x0098A550 → `SpriteAsyncLoader.LoadSpriteAsync`. `GetPreviewAudioClip` 0x0098A570 → `AudioClipAsyncLoader.Load(string)`. Fields: +0x10 sprite loader, +0x18 audio loader, +0x20 cover path, +0x28 preview path.
  - `StaticPreviewMediaData(Sprite, AudioClip)` ctor 0x00983C60. This is the fallback if we decode media ourselves.
  - `FileSystemBeatmapLevelData : IBeatmapLevelData, IFilePathSongAudioClipProvider` ctor 0x00989B70; `songAudioClipPath` getter returns `_audioClipPath` (+0x10).
- What a custom `BeatmapLevel` needs: PC `CustomLevelLoader.CreateBeatmapLevelFromV3/V4` passes `new FileSystemPreviewMediaData(_spriteAsyncLoader, _audioClipAsyncLoader, folderPath, coverImageFilename, songFilename)` as `previewMediaData`. V4 passes `songPreviewFilename` instead. The level data is a `FileSystemBeatmapLevelData` whose audio path is the song file. Nothing else is needed for the cover and preview.
- Where to get the loader instances **[V]**: PS4 `MainSystemInit.InstallBindings` 0x009F43C0 binds them in the project container like PC does. `BindInterfacesAndSelfTo<SpriteAsyncLoader>().FromInstance(new SpriteAsyncLoader(MediaAsyncLoader.LoadSpriteAsync, SpriteAsyncLoader.DestroySprite, 20))` (ctor call at 0x9F5367). `Bind<IMediaAsyncLoader>().To<MediaAsyncLoader>()`. `Bind<AudioClipAsyncLoader>().AsSingle()`. Resolve them from the project `DiContainer`, or capture them from any object holding them (e.g. `BeatmapLevelLoader._audioClipAsyncLoader` +0x30). `SpriteAsyncLoader.LoadSpriteAsync(string)` is 0x01D72980, with an LRU cache of 20.

### A4. `System.IO` on PS4

- Present with bodies **[V]**: `File.ReadAllText(string)` 0x01F31C10 and `(string, Encoding)` 0x01F31F20. `File.ReadAllBytes` 0x01F32220. `File.Exists` 0x01F31670. `File.WriteAllText` 0x01F31FF0. `Directory.Exists` 0x01F2F4D0. `Directory.GetFiles` (4 overloads, 0x01F2F700 and following). `Directory.EnumerateFileSystemEntries` 0x01F2FEC0. `Directory.CreateDirectory` 0x01F2E7C0. `DirectoryInfo(string)` ctor 0x01F2E6A0. `DirectoryInfo.GetDirectories()` 0x01F30680. FileStream ctors.
- **Stripped**: `Directory.GetDirectories` and `Directory.EnumerateDirectories`. Use `new DirectoryInfo(path).GetDirectories()` or `Directory.EnumerateFileSystemEntries` + `Directory.Exists`, or list the folders natively in the plugin.
- `System.IO` does **not** go through `BGLib.FileStorage.Sony`. That layer (`SonyFileStorage : IFileStorage`, 0x003E85B0 and following) is only the Sony save-data API used by `IFileStorage` consumers. `System.IO` goes to libil2cpp's POSIX layer in `eboot.bin` **[V that libil2cpp lives in eboot: `il2cpp_resolve_icall` impl strings]**.
- Path remapping: eboot has `Remapped /app0/ to %s` and `/app0/...` strings, so only the `/app0/` prefix is remapped. No string suggests `/data` is blocked or rewritten. Access to `/data` depends on the process sandbox, which GoldHEN already escapes for plugins in the same process **[I: test early, PLAN step 2]**.

### A — recommendation

1. **Covers and audio: first try the game's own path, with no new code**: `FileSystemPreviewMediaData` + `FileSystemBeatmapLevelData` with the song path, built with the bound `SpriteAsyncLoader` and `AudioClipAsyncLoader`. On the first hardware test, log what `MediaAsyncLoader.LoadAudioClipAsync` and `LoadSpriteAsync` return for:
   - (a) a plain path `/data/beatsaber/CustomLevels/<folder>/song.egg`, which the game escapes;
   - (b) a pre-built URI `file:///data/beatsaber/CustomLevels/<%20-encoded folder>/song.egg`.

   Use a folder name with spaces and parentheses.
2. **Cover fallback (cheap and safe):** `File.ReadAllBytes` → `new Texture2D(2,2)` → `ImageConversion.LoadImage` → `Sprite.Create`, wrapped in a custom `IPreviewMediaData`, or a `StaticPreviewMediaData` built lazily. Everything it needs exists. No stb_image needed.
3. **Audio fallback:** if UnityWebRequest `file://` fails but Vorbis works, copy the bytes somewhere UnityWebRequest can read. Otherwise decode in the plugin (stb_vorbis) → `AudioClip.Create(name, samples, ch, freq, false)` + `SetData`. Give the result to the game through `StaticPreviewMediaData` for the preview, and an `IAssetSongAudioClipProvider` level data (`songAudioClip`) for the song. A full song as PCM float is ~40 MB per 4-minute stereo track, so decode on demand only.

---

## B. Scores

### B5. Where results are recorded and persisted

- Flow on PS4 matches PC **[V]**: `SoloFreePlayFlowCoordinator.ProcessLevelCompletionResultsAfterLevelDidFinish` 0x01C1BD60 calls:
  - `PlayerData.GetOrCreatePlayerLevelStatsData(in BeatmapKey)` 0x009C44B0;
  - `LevelCompletionResultsHelper.ProcessScore` 0x0096A0A0, which does `IncreaseNumberOfGameplays`, then `UpdateScoreData` if Cleared and not invalidated, then **`PlatformLeaderboardsModel.UploadScore` 0x009DCBA0** (call at 0x96A1A4);
  - `PlayerOverallStatsData.UpdateWithLevelCompletionResults`;
  - `playerDataModel.SaveAsync` (InvokeSafe).
- Key: `PlayerData.levelsStatsData : Dictionary<BeatmapKey, PlayerLevelStatsData>` (PlayerData +0x70). `BeatmapKey` = { `beatmapCharacteristic` +0x00, `difficulty` +0x08, `levelId` +0x10 }. `PlayerLevelStatsData`: `_highScore` +0x10, `_maxCombo` +0x14, `_fullCombo` +0x18, `_maxRank` +0x1C, `_validScore` +0x20, `_playCount` +0x24, `_levelID` +0x28, `_difficulty` +0x30, `_beatmapCharacteristic` +0x38.
- Persistence: `PlayerDataFileModel` (`"PlayerData.dat"`, JSON) → `IFileStorage` → `SonyFileStorage` (PS4 save data, mount point `"Default"`) **[V]**. Each save mounts with `blockSize`. `FileOpsRequestBase/FileRequest.blockSize` = 0x60 (96). `SaveFilesRequest.blockSize` (0x003E6DA0) = `max(96, totalUtf8Bytes / 32768)`. Save data blocks are 32 KiB, so the floor is **96 × 32 KiB = 3 MiB**, and it grows with the payload (whether the system really grows an existing save is **[I]**).
  - One level-stats entry is ~200 bytes of JSON, so 3 MiB holds well over 10,000 entries (difficulty × characteristic). No code limits the entry count. **Not a practical risk.**
- Loading caveat (PC code, same method on PS4 at 0x009C7C00 **[I for PS4 body]**): `LoadFromCurrentVersion` keeps any `levelId`. But it **drops entries whose characteristic serialized name isn't in `BeatmapCharacteristicCollection`**. Standard, OneSaber, NoArrows and 90Degree survive. Custom characteristics (Lawless, Lightshow) would be lost on reload unless the plugin registers them before PlayerData loads, or maps them to a base characteristic.
- Level-id choice (suggestion): PC 1.40 base game uses `"custom_level_" + folderName`. SongCore uses `"custom_level_" + SHA1 hash`. The hash survives folder renames and matches PC mod tools.

### B6. Online and platform side effects after a level

**Important [V]:** the string `custom_level_` does not appear anywhere on PS4: not in the il2cpp string literals, `global-metadata.dat`, or the prx. So **every PC `StartsWith("custom_level_")` check is absent on PS4**: `PlatformLeaderboardViewController.Refresh` (the "not supported" message), `BeatmapLevelLoader`, `BeatmapLevelsEntitlementModel`, and `BeatmapDataTransformHelper.IsObstaclesMergingNeeded`. The last three are for the loader recon, but note them.

| Side effect | PS4 implementation | Unknown level id | PC skips custom? |
|---|---|---|---|
| Leaderboard upload | `PlatformLeaderboardsModel.UploadScore` 0x009DCBA0 → `LeaderboardScoreUploader.AddScore` 0x009D5CC0 (queue) → `NativePS4LeaderboardsHandler.UploadScore` 0x009AAC20 / `UploadScoreAsync` MoveNext 0x009ACC00 | Looks up `levelId+…+difficulty` in `SonyLeaderboardIdsModel` (a dictionary of shipped board ids). **Not found → completion `Failed` (1), with no NP call** **[V: branch 0x9ACD46→0x9ACF63]**. Then the uploader retries 3 times and leaves it in `_scoresToUpload`, saved to **`ScoresToUpload.dat`** in save data. It retries every session and grows with each custom clear (PC uploader logic; PS4 has the same methods **[I]**) | No. PC also queues custom scores (Steam `FindLeaderboard` fails). Only the view is guarded |
| Leaderboard view | `PlatformLeaderboardViewController.Refresh` 0x01C263D0 → `PlatformLeaderboardsModel.GetScores` 0x009DCB00/0x009DC500 → `NativePS4…GetScoresAsync` MoveNext 0x009AC3B0 | Not found → completion `GetScoresResult.Failed` with no NP call **[V: 0x9AC74F→0x9AC803]**. The panel shows its error/empty state | PC shows "CUSTOM_LEVELS_LEADERBOARDS_NOT_SUPPORTED"; PS4 doesn't have this |
| Trophies | `AchievementsEvaluationHandler` (Solo handler 0x00955C70, `ProcessLevelFinishData` 0x00955CB0, `ProcessSoloFreePlayLevelFinishData` 0x00956050) → `AchievementsModelSO.UnlockAchievement` 0x009567F0 → `PS4PlatformAchievementsHandler.UnlockAchievement` 0x009B1790 (real PSN trophies) | Doesn't use the level id: it uses difficulty, modifiers, rank and totals, and counts `levelsStatsData` entries for the "15 Expert/Hard S/FC" trophies. **Custom levels count toward trophies** | No |
| Analytics | `IAnalyticsModel`: PS4 only has `NoAnalyticsModel` and `TestAnalyticsModel` | Nothing is sent | n/a |
| Rich presence | `RichPresenceManager`: the only `IRichPresencePlatformHandler` is `NoRichPresencePlatformHandler` | Nothing is sent | n/a |
| Activities / UDS | Only `PS5ActivityDataSO`/`ProgressActivitySO`/`CompetetiveActivitySO` data classes; no handler on PS4 | Nothing is sent | n/a |
| Local (party) leaderboard | `LocalLeaderboardsModel` (`LocalLeaderboards.dat`), party mode only | Stored locally by id; harmless | No |
| Cloud | `PlayerData.dat` saved with `StoragePreference.Cloud`; PS Plus may auto-upload the save | Custom ids ride along inside the save; harmless | n/a |

**Recommended blocking point:** hook **`PlatformLeaderboardsModel::UploadScore(in BeatmapKey, int, int, int, bool, int, int, int, int, float, GameplayModifiers)` at 0x009DCBA0**. SysV: `rdi` = this, `rsi` = `BeatmapKey*`; read the `levelId` string at `[rsi+0x10]`. If it starts with `custom_level_`, return without calling the original. This sits after the local `UpdateScoreData`, so local scores still save. It stops the score before it reaches the persistent upload queue.

Optional extras:
- `NativePS4LeaderboardsHandler::UploadScore` 0x009AAC20 as a second guard: call the completion handler with `Ok` (0) so a stale queued custom score is dropped.
- `PlatformLeaderboardViewController::Refresh` 0x01C263D0: for custom ids, clear the view and show a text, to get PC's "not supported" behaviour.
- Trophies, if unwanted from custom levels: skip `AchievementsEvaluationHandler::HandleSoloFreePlayOverallStatsDataDidUpdate` 0x00955C70 while the last played level is custom. This is a user decision; it is harmless technically.

---

## Blockers and open questions
1. Untested at runtime: UnityWebRequest `file://` on PS4 with the game's `EscapeURL` form (`%2F`, `+`). The workaround is a pre-built `file:///…` URI. The fallbacks are `LoadImage` for covers and stb_vorbis + `AudioClip.SetData` for audio.
2. Untested at runtime: Ogg decode through FMOD. The codec is linked in and the game's own clips are Vorbis, so it is likely to work.
3. Untested at runtime: `/data` reachability from IL2CPP `System.IO`.
4. `Directory.GetDirectories` is stripped. Use `DirectoryInfo.GetDirectories()` or native listing.
5. Every PC `custom_level_` guard is missing on PS4. The loader recon must check `BeatmapLevelLoader`, `BeatmapLevelsEntitlementModel` and the obstacle-merging guard.
6. Score entries with custom characteristics are dropped on PlayerData reload.
