# PLAN: Custom map loader for Beat Saber on PS4

## Goal

A GoldHEN plugin (`custommaps.prx`) that makes Beat Saber on PS4 load community custom maps. Maps are stored
in the PC format under `/data/beatsaber/CustomLevels/<map folder>/`, so a BeatSaver zip can be unzipped, uploaded over FTP
and played, with no conversion step.

Background, decisions and reasoning so far: `HANDOFF.md`. This file replaces its "Plan" section.

## Status (2026-12-16)

| Area | State |
|---|---|
| Versions | ✅ Known from FPFCMode (see Environment) |
| Game dump, IL2CPP dump, build image, console access | ✅ Shared with FPFCMode, nothing to redo |
| Recon | ✅ Step 1 done: `docs/ps4-custom-levels.md` (summary + hook set) and `docs/recon/` (details) |
| Plugin code | ✅ Steps 2–13: skeleton, runtime checks, Custom Songs tab, metadata, covers, preview audio, playing levels, Lawless/Lightshow, local scores, robustness, the full library, reload, required mods and the mod menu. Next: 14 (environments) is EnvironmentPorter's own project |

## Environment

All of this comes from `../FPFCMode/PLAN.md`, so the "ask Siggi" items in HANDOFF are answered:

- **PS4:** firmware 9.00, GoldHEN v2.4b18.10, plugin loader on. `ps4` MCP (FTP on 2121, klog, screenshots,
  app launch/quit, virtual pad) at 172.23.54.11.
- **Game:** CUSA12878, patch 2.04 (the last PS4 update), Unity 2022.3.33f1. Game code is in
  `Media/Modules/Il2cppUserAssemblies.prx` with v31 metadata. Use only `../GameDump/CUSA12878-patch0`.
- **Closest PC builds:** 1.40.5 / 1.40.6, vanilla, in `D:\Software\BSManager\BSInstances\`.
- **Analysis:** PS4 dump at `../Analysis/CUSA12878-2.04/il2cpp/redux/cs/il2cpp.cs`. PC 1.40.6 decompile at
  `../Analysis/PC-1.40.6/` (since step 1 also `DataModels`, `MediaLoader`, `BeatmapCore`, `GameInit`). ilspycmd:
  `../Tools/ilspycmd/.store/.../ilspycmd.exe` with `DOTNET_ROLL_FORWARD=Major` (the `.cmd` wrapper doesn't run from Git Bash).
- **PS4 disassembly:** `node tools/disasm.js "<Class>::<Method>"` (or a VA, or `--find <text>`): GNU objdump in the build
  image, with call targets, MethodInfo/TypeInfo slots and string literals labelled from the dump. Its index is cached as
  `../Analysis/CUSA12878-2.04/il2cpp/redux/addr-index.tsv`.
- **Build:** the `ps4-goldhen-build` Docker image and the shared bridge (`external/goldhen-il2cpp-bridge`, working copy
  `../Shared`). Copy the pattern from `../FPFCMode/Makefile` and `docker/build.sh`.
- **Testing without the headset:** FPFCMode installed with `enabled = on`. The command socket on port 9888 (`ui`, `click`,
  `menu`, `key`) reaches the song list and starts levels; `node ../FPFCMode/tools/fpfccmd.js 172.23.54.11 "<cmd>"`.
- **Test loop:** `docker/build.sh` → `ftp_upload bin/custommaps.prx` to `/data/GoldHEN/plugins/custommaps.prx` (`plugins.ini`
  `[CUSA12878]` lists `fpfc.prx` then `custommaps.prx`) → `pad_start` (`app_launch` needs the NetPad payload; no
  `pad_attach` needed) → `app_launch CUSA12878` → wait ~40 s → `ftp_read_text /data/beatsaber/custommaps.log` (truncated each
  start). Maps: `ftp_upload` a folder from the PC library to `/data/beatsaber/CustomLevels/<same name>` (UTF-8 names survive).
  The ps4 MCP covers deploying and uploading, so there are no deploy scripts. Without FPFC and without a PSVR the game stops
  at the "Connect PlayStation VR" dialog, but the plugin still runs everything up to the menu.
- **The PS4 clock runs ~15 min fast** (it resets on reboot), so FTP timestamps are ahead of the PC. Plugin logs use time since
  process start and aren't affected.

## What the dump tells us

Full write-up: `docs/ps4-custom-levels.md`. In short, the HANDOFF "possible shortcut" is **half there**:

- **The data side survived:** v2 Info.dat parser, version detection, v2/v3/v4 beatmap loaders, `FileSystemBeatmapLevelData`,
  `FileSystemPreviewMediaData`, the level/pack/repository constructors (same signatures as PC 1.40.6), characteristic and
  environment lookups, `MediaAsyncLoader` (UnityWebRequest audio/texture), FMOD's Ogg Vorbis codec. HANDOFF risks 1 and 2
  (stripped Unity APIs, unsupported map versions) mostly go away.
- **The glue is gone:** `CustomLevelLoader`'s methods, the level providers, and the custom branches in `BeatmapLevelsModel`
  and `BeatmapLevelLoader`. The leftover stubs were inlined into their callers, so hooking them does nothing.
- **`custom_level_` doesn't exist in the PS4 build**, so every PC special case for custom ids is gone: custom ids would be
  NotOwned, and their scores would be queued for PSN upload.

## Approach

```
GoldHEN plugin (custommaps.prx, OpenOrbis C)
 ├─ bridge (submodule): il2cpp_init hook, name lookup, detour, icall swap
 ├─ scan:     list /data/beatsaber/CustomLevels, one entry per folder with Info.dat (native)
 ├─ id:       custom_level_<SHA1>, exactly as SongCore on PC (decision 8; reference: tools/maphash.js)
 ├─ info:     GetVersion → v2: StandardLevelInfoSaveData.DeserializeFromJSONString
 │                         v4: JsonConvert.DeserializeObject(string, Type, settings) + MigrateBeatmapLevelSaveData
 ├─ level:    BeatmapBasicData per difficulty, FileSystemPreviewMediaData, BeatmapLevel (hasPrecalculatedData = true),
 │            FileSystemBeatmapLevelData; mirrors PC CustomLevelLoader.CreateBeatmapLevelFromV3/V4. 360Degree skipped
 ├─ pack:     one BeatmapLevelPack "Custom Levels" (custom_levelpack_CustomLevels)
 ├─ hooks:    H1 InstallBindings (settings flag on)   H2 LoadAllBeatmapLevelPacks (repositories + owned ids)
 │            H3 SetupBeatmapLevelPacks (Custom Songs tab)   H4/H5 BeatmapLevelLoader cache seeding
 │            H6 PlatformLeaderboardsModel.UploadScore (no upload for our ids)
 ├─ media:    the game's own MediaAsyncLoader, given file:/// URIs (verified in step 2)
 └─ log:      /data/beatsaber/custommaps.log (truncated per start), one line per map: loaded / skipped + why
```

The hook table with VAs and details is in `docs/ps4-custom-levels.md`.

Rules carried over from FPFCMode (see its PLAN "Lessons" and step 5):

- **Resolve by name**, keep dump addresses only as cross-checks, in one header tagged `2.04`.
- **Log to a file**, not klog (klog doesn't get plugin output on this console).
- **Hook signatures:** value-type args over 16 bytes go on the stack, and every method takes a trailing `MethodInfo*`.
  Inlined engine calls must be swapped as icalls, not hooked through their managed wrapper.
- **Avoid building Tasks in C.** The hook set is chosen so the game's own async code finds our data in caches and
  repositories; keep it that way.
- **GC handles** (`il2cpp_gchandle_new`) for every managed object only C references.
- **Don't `app_quit` a crashed game.** Empty `plugins.ini` and ask Siggi.

## Steps

1. ✅ **Recon.** Done 2026-12-16. Decompiled `DataModels`, `MediaLoader`, `BeatmapCore` and `GameInit` (1.40.6), wrote
   `tools/disasm.js`, and traced the custom-level path through the PS4 build (three parallel subagents for level
   construction, load path, media + scores; key claims re-checked by hand). Result: `docs/ps4-custom-levels.md`,
   details in `docs/recon/`.
2. ✅ **Skeleton plugin + runtime checks.** Done 2026-12-17. `src/main.c` (entry, title check, lookups), `src/game.h`
   (hook set + 2.04 addresses), `src/scan.c` (native folder listing), `src/probe.c` (log-only probes), `src/log.c`.
   Results in `docs/ps4-custom-levels.md`, "Verified on the console". In short: every hook-set method resolves by name
   and matches the dump; 90Degree survives and Lawless / Lightshow don't exist; the Custom Songs entry is in the prefab;
   `System.IO`, v2 and v4 Info.dat parsing work on `/data` incl. non-ASCII names; audio and covers load through the
   game's `MediaAsyncLoader` when given `file:///` URIs (plain paths fail).
   - **Shared bridge fixes found on the way** (`../Shared`, both plugins' submodules moved to `498ec20`, FPFC rebuilt):
     every plugin hooks `il2cpp_init`, and a second detour over the first used to build a self-looping trampoline. The
     detour now chains onto an existing hook and claims a fresh target atomically (`f010a57`, host test with a
     two-thread race). Verified on the console: FPFC chained in front of CustomMaps on `il2cpp_init`, `il2cpp_init_utf16`
     and `PSVRDeviceManager.Tick`. The bridge also gained `bridge_invoke` (runtime_invoke, exceptions as text),
     `object_new`, static fields and UTF-8 strings (`498ec20`). **Not pushed to GitHub yet.**
   - Loads and runs with and without `fpfc.prx` in `plugins.ini`.
3. ✅ **Custom Songs tab.** Done 2026-12-17. H1 in `src/levels.c` (`_customLevelsEnabled` 0 → 1 before
   `InstallBindings`). Solo's category row now has four icons. Clicking the second (Custom Levels) shows "You don't have any
   custom songs." and switching between categories works. H3 wasn't needed for the empty tab: the inlined null result is
   handled. Multiplayer keeps its hard `false`. The heavy step 2 probes (I/O, media) now need `docker/build.sh PROBES=1`
   (run `make clean` when switching); the settings, characteristics and category logs stay on.
   - With FPFC, the category cells have no labels in the command socket's `ui` list. In order, `click` ids are Music Packs,
     Custom Levels, Favorites, All (11–14 on the Solo screen in this run; re-check with `ui`).
4. ✅ **Metadata.** Done 2026-12-17. On the console all 10 test maps show in Custom Levels (and in All) with name,
   author, BPM, cover and their difficulties; selecting one works.
   - `src/library.c`: a plugin thread started at load lists `CustomLevels`, reads each Info.dat and computes the SongCore
     id natively (`maphash.c`, `json.c`, `sha1.c`, `fsys.c`): 10 maps in ~2 s, long before the game needs them.
     `tests/host/run.sh` runs the same C code on the PC over the whole library and compares with `tools/maphash.js`:
     identical ids for all 1,387 maps.
   - `src/levels.c`: H2 waits for the scan (up to 30 s), then builds each level with the game's own parsers and
     constructors through `il2cpp_runtime_invoke` (10 levels in 40 ms), adds the pack to both repositories and the
     ids to the always-owned sets. The game builds two `BeatmapLevelsModel`s (two app contexts); both get the pack.
     H3 fills the Custom Songs list, All and search. Constructor hooks capture the characteristic collection, the
     environment list and `SpriteAsyncLoader`.
   - Lawless (2 difficulties) and 360Degree (5) are skipped with a log line; a map with nothing left is skipped.
   - Covers and preview audio go to `FileSystemPreviewMediaData` as `file:///` URIs, and **covers already show**
     in the list and the detail view.
   - The detail view says "Error loading data." under the difficulties: with `hasPrecalculatedData = false` (as PC)
     it loads the level data for duration and counts, which needs H4/H5 (step 7).
   - Color schemes from Info.dat are not mapped yet (`null`, the environment's colors): step 7.
5. ✅ **Cover images.** Done 2026-12-17. Covers (JPEG and PNG) show in the list and the detail view since step 4.
   A cover that is not set, missing, or doesn't start like a PNG/JPEG gets the plugin's default cover
   (`assets/default-cover.png`, drawn by `tools/make-default-cover.js`, embedded as `src/default_cover.h` and written to
   `/data/beatsaber/custommaps/default-cover.png` at startup). On PC a failed cover is null, which the list handles
   but `BlurredCoverImageView` doesn't (`sprite.texture`), so the plugin avoids handing the game one. Checked with two
   test maps on the console, `zz-test (missing cover)` and `zz-test (broken cover)` (copies of 1021b; kept for step 10).
   The pack shows the game's own Custom Levels icon, as vanilla PC does for custom packs (cover `null`).
   A cover that starts right but is truncated still fails in the game (null, as on PC).
6. ✅ **Audio (preview).** Done 2026-12-17. Selecting a custom level plays its preview through the game's own
   `AudioClipAsyncLoader` / `MediaAsyncLoader` (`file:///` URIs from step 4). Checked with a log-only hook on
   `SongPreviewPlayer.CrossfadeTo` (`src/probe.c`): Art Of The Devil (v2, 120.75 s, from 53 s for 10 s), Accelerate
   (non-ASCII folder, 252 s, from 73.6 s for 17 s) and 15 Minutes (v4, 48 kHz, 193.4 s, from 36.4 s), each with the
   start and length from its Info.dat. The full song is part of step 7.
7. ✅ **Play a level.** Done 2026-12-17. H4 + H5 (pre-hooks on `BeatmapLevelLoader.LoadBeatmapLevelDataAsync` /
   `CheckBeatmapLevelDataExistsAsync`) put a `FileSystemBeatmapLevelData` (as PC builds it from v2/v4 Info.dat: beatmap
   and lightshow paths per difficulty, song as `file:///` URI, v4 audio data path) into the loader's LRU cache under the
   level id, so the game takes it from there. The detail view shows NPS, notes, walls and lights instead of "Error loading
   data.". Played to the end with No Fail through FPFC, notes, walls, lights and song running to the level's length:
   Art Of The Devil (v2 Info, 2.0.0 beatmap), I Know You Want Me (v3.2 beatmaps, v2 color scheme), Spiderwebs (v4 Info
   and beatmaps, v4 color scheme) and Working for the Weekend on 90 Degree. Info.dat color schemes are mapped per
   difficulty (v2 `_colorSchemes` / v4 `colorSchemes` with HTML colors); I Know You Want Me plays in its purple and
   yellow scheme.
    - **Walls are not merged** (2026-12-17, reported by the Chroma session; `src/gameplay.c`). PC merges obstacles
      only for built-in levels with screen displacement effects off; PS4 2.04's `IsObstaclesMergingNeeded` dropped
      the custom_level_ check (0x960E30), and on PS4 the merge runs by default, so every custom map was affected.
      A hook on `BeatmapDataTransformHelper.CreateTransformedBeatmapData` (the merge's only caller) notes custom
      levels, and `BeatmapDataObstaclesMergingTransform.CreateTransformedData` returns its input for them.
8. ✅ **Lawless and Lightshow** (decision 9). Done 2026-12-17. The `BeatmapCharacteristicCollection` constructor hook
   adds two `BeatmapCharacteristicSO`s made with `ScriptableObject.CreateInstance` (serialized names `Lawless` /
   `Lightshow`, sorting order 101 / 100 as in SongCore, no rotation, `HideFlags.DontUnloadUnusedAsset`) to its name
   dictionary and list, before `PlayerData` and the levels load. Icons are SongCore's (MIT, `assets/songcore/`, embedded
   by `tools/make-characteristic-icons.js`), loaded with `Texture2D` + `ImageConversion.LoadImage` + `Sprite.Create`.
   Names and hints ("Lawless - Anything Goes", "Lightshow", as on PC) come from a hook on `LocalizationModel.TryGet`
   that answers our `CUSTOMMAPS_*` keys: the game's string table is filled only after the characteristics exist. On the
   console: Exosphere shows Standard, Lightshow and Lawless with their icons and hints; Lightshow plays lights only, Lawless
   plays notes and walls; Accelerate now has its 2 Lawless difficulties. That scores on them survive a restart is checked
   with step 9, which is where custom-level scores are saved at all.
9. ✅ **Local scores.** Done 2026-12-17. The game already saves custom-level scores in `PlayerData` like built-in ones
   (`ProcessScore` → `UpdateScoreData`); nothing was needed for that. Checked with log-only probes in `src/probe.c` on
   `PlayerData.GetOrCreatePlayerLevelStatsData` and `PlayerLevelStatsData.UpdateScoreData`: Art Of The Devil, cleared in
   step 7, still has `playCount=1, valid=1` several game restarts later, and Exosphere's Lightshow difficulty, cleared
   now, keeps its stats across a restart (so risk 5 doesn't happen: Lawless / Lightshow exist before `PlayerData` loads).
   H6 (Siggi, 2026-12-17: custom scores must never reach PSN, a signed-in jailbroken console could be banned): a pre-hook
   on `PlatformLeaderboardsModel.UploadScore` returns for `custom_level_` ids before the score is queued (logged as "kept
   local"), and `NativePS4LeaderboardsHandler.UploadScore` answers "Ok" for any custom score queued before, which drops it
   from `ScoresToUpload.dat` without a network call. Not seen: a score above 0 (FPFC can't cut notes; same code path) and
   the stats panel itself (`PlatformLeaderboardViewController`'s `LevelStatsView`, outside FPFC's view).
10. ✅ **Robustness.** Done 2026-12-17. The whole library (1,387 maps, 13 GB without Cinema/Theater videos) is on the
   console and loads: every folder becomes a level; the only log lines are 3 covers that are missing on the PC too.
   - **Hash cache** `/data/beatsaber/custommaps/hash-cache.tsv` (folder, fingerprint of the hashed files' names, sizes and
     modification times, hash). First scan of the library: 85 s; with the cache: 0.9–1.4 s, done long before the game
     needs it. Changed or new maps are hashed again; the host test still matches `tools/maphash.js` for all maps.
   - **Startup no longer waits for a slow scan:** H2 waits at most 3 s (once). If the scan is still running, the models are
     kept and H3 adds the pack when Solo opens after the scan. Building 1,387 levels takes 2.4–2.8 s on the main thread
     (during the startup load, or at that first Solo open). RAM on the overlay: 34–35 %, as with 15 maps.
   - **Broken maps:** a bad Info.dat or a missing song skips the map (logged). A difficulty whose beatmap (or named v4
     lightshow) file is missing is left out: playing one crashed the game. A map with no playable difficulty left is
     skipped. A beatmap file with bad JSON shows its level, but Play does nothing and the game stays fine (the game's
     own behaviour).
   - **Played on the console:** One Saber (Elixia), Legacy (World's Smallest Violin), No Arrows with mixed beatmap
     versions 2.6 / 3.3 (Never Gonna Die), an environment the PS4 doesn't have (Paradise, ColdplayEnvironment → the
     default, as on PC), beatmaps without a version field (I'm Born to Run). 360Degree difficulties are skipped (11 maps).
     Environments the PS4 lacks, in the library: ColdplayEnvironment, GridEnvironment, HipHopMixtape2Environment (step 14: EnvironmentPorter).
11. ✅ **Reload without restarting the game.** Done 2026-12-17. The library rescans in the background
    (`library_rescan_start`, ~0.4 s with the hash cache) and the tick applies it on the main thread.
    - **Triggers:** opening Solo (H3; not within 5 s of the last scan), so maps uploaded over FTP show up without a
      button or restart; and the file `/data/beatsaber/custommaps/reload` (`CM_RELOAD_REQUEST`), which CustomMaps
      checks once a second and deletes: the interface for other plugins (the BeatSaver downloader) and scripts.
    - **Rebuild:** a map with the same folder, file stamp and id keeps its level object; new and changed maps (and maps
      that had no level, e.g. a song still uploading) are built. If anything changed, a new pack with the same id
      replaces the old one in both BeatmapLevelsModels' repositories, the Solo controllers get the new pack arrays, and
      a Solo list on screen is shown again with `UpdateSecondChildControllerContent` (PC `UpdateCustomSongs`). With no
      change nothing is touched, so the list keeps its scroll position.
    - **Tick:** `Zenject.MonoKernel.Update` (post). `TickableManager.Update` has no callers in this build: it's inlined
      into `MonoKernel.Update`.
    - **Checked on the console:** opening Solo with no change: rescan, no reload. Moving a map out and writing the
      request: "reload: 1384 levels (0 maps built, 1 removed) in 31 ms" and it vanished from the list on screen; moving
      it back: "1 maps built" in 33 ms, back in the list with the same id, and it plays.
    - The first version crashed the game on the first rescan: `load_cache` didn't reset `g_cache_count`, so the second
      load wrote past its buffer. Fixed.

12. ✅ **Suggested and required mods** (Siggi, 2026-12-17: a step). Done 2026-12-17. A pre-hook on
    `SinglePlayerLevelSelectionFlowCoordinator.StartLevelOrShow360Prompt` (Play and Practice) checks the selected
    difficulty's `_requirements` (v4 `requirements`) against the registered capabilities. Play stays enabled: a
    missing mod brings up the game's own `SimpleDialogPromptViewController` ("Missing mod … might not play correctly
    without it", **Play anyway** / Cancel). Play anyway calls `StartLevel` directly (calling the game's lambda from
    our hook crashed). On the console: Flares (Chroma) and levitating (Cinema) play after Play anyway; Cancel returns
    to the level or practice screen; maps without requirements start as before.
    - **Off-grid check.** Notes, bombs or arc/chain heads outside the 4x3 grid crash the PS4 game while the level
      loads (Mope Mope, Noodle Extensions: SIGSEGV on an IL2CPP threadpool worker). Before starting, CustomMaps
      streams the beatmap file (a JSON tree doesn't fit the plugin heap: 31 MB for Mope Mope) and counts them
      (Mope Mope: 3,543 in 27 ms). If there are any, a one-button dialog says the difficulty can't be played. In
      the library: 36 of 4,434 difficulties, all requiring Noodle Extensions or Mapping Extensions. Arc/chain
      *tails* off the grid play fine and aren't counted. The C scanner matches a Node count on every beatmap file.
    - **Interface for other plugins** (`src/custommaps.h`): `custommaps_register_capability(name)` and
      `custommaps_set_off_grid_check(enabled)` (Siggi, 2026-12-17: a Noodle/Mapping Extensions port must be able to
      turn the check off). They are prx exports; `custommaps_find(symbol)` finds them through the kernel's full
      module list (`dynlib_get_list`, syscall 592; `sceKernelGetModuleList` lists only the game's modules) and
      `sceKernelDlsym`. At startup CustomMaps looks itself up that way and logs "exports: found by name".
    - `custommaps_unregister_capability` (Chroma's request, for its "Disable Chroma Events" setting as on PC). The
      capability list lives in `src/api.c` behind a mutex (registering wasn't thread-safe before).
    - **API version 4:** `custommaps_can_play(level_id, characteristic, difficulty, reason, cap)` (BeatTogether's
      request, 2026-12-25: a multiplayer lobby doesn't go through Solo's Play button, so it answers "not owned" for
      a difficulty that would crash). The checks moved to `src/playcheck.c`, shared by the Solo dialog and the
      export; any thread; the off-grid scan is cached per beatmap file (path, size, mtime). Host test:
      `tests/host/playcheck.sh` (every difficulty of the PC library).
    - Not built: a panel listing a difficulty's requirements and suggestions (`_suggestions` never block).
    - In the library: Noodle Extensions 80 maps, Chroma 28 (350 more only suggest it), Mapping Extensions 13, Vivify
      10, Cinema 2.

13. ✅ **Mod menu** (Siggi, 2026-12-17: a step). Done 2026-12-17. A panel on the main menu's left screen with one
    button per mod, as BSML's menu buttons on PC (`src/modmenu.c`). CustomMaps owns it; mods that want a button depend
    on CustomMaps (anyone modding Beat Saber on PS4 has it). CustomMaps still works with no other mod loaded, and a
    mod loaded without CustomMaps does nothing harmful. CustomMaps' own button: **Reload songs** (step 11's reload).
    - **Interface** (`custommaps.h`): `custommaps_add_menu_button(label, fn, context)`, any time from any thread, at
      most 16; fn(context) runs on the main thread when pressed. `custommaps_menu_flow_coordinator()` returns the
      MainFlowCoordinator for presenting a mod's own screens.
    - **How:** the panel is an `Object.Instantiate` copy of the game's OptionsViewController with its three tiles
      hidden and its Wrapper's HorizontalLayoutGroup replaced by a VerticalLayoutGroup; the buttons are copies of the
      level detail view's "PracticeButton" (found with `Resources.FindObjectsOfTypeAll`, as BSML does), with the
      Polyglot localization and hover hints removed. Copies lose what Zenject injected: the VRGraphicRaycaster's
      `_physicsRaycaster` is copied over. A button calls C through `bridge_new_delegate` (Shared): IL2CPP compiles
      `Delegate.Invoke` to `invoke_impl(method_code, args..., method)`, so a UnityAction object with those two fields
      set calls a C function; no constructor, no hook.
    - **Showing it:** `MainFlowCoordinator.TopViewControllerWillChange` (back from Options, Help) sets the left
      screen. On the flow's activation (`DidActivate` with addedToHierarchy: game start) the caller presents the
      views that ProvideInitialViewControllers recorded right after DidActivate returns, so the panel is written into
      `_providedLeftScreenViewController` instead. Back from Solo, the flow restores its own left view.
    - On the console: the panel shows at game start, hides under Solo and Options and comes back from them and after a
      level; Reload songs rescans the library each time. The panel is rebuilt when buttons were added since or the
      menu scene was reloaded.
    - **API version 1** (`custommaps_api_version`), for BeatSaverDownloader: `custommaps_map_hash` (SongCore hash
      of a folder), `custommaps_has_hash` (in the library at the last scan), `custommaps_sha1_hex`, and JSON
      (`custommaps_json_parse/free/root/get` over json.c, read-only `CmJsonNode` tree). Checked at startup through
      `custommaps_find`, as another plugin would (`src/api.c`).
    - **API version 2** (Siggi, 2026-12-17: plugins request a reload by calling, not by writing a file):
      `custommaps_request_reload()` sets a flag the per-frame tick picks up, with no disk access. The reload file
      stays for tools outside the console (an upload over FTP). Reload songs uses the call.
    - **Delete button** (Siggi, 2026-12-17, via the BeatSaverDownloader session: as BetterSongList 0.4.2 on modded PC;
      `src/deletebutton.c`). A trash icon left of Practice in the level detail view (a Practice button copy with the
      game's own "DeleteIcon" sprite), enabled for custom levels only. It asks in the Solo flow's dialog ("Do you
      really want to delete …?" Cancel/Delete), deletes the map's folder and reloads the Custom Levels list. Checked
      on the console with a test copy of a map: Cancel, Delete (folder gone, list reloaded), greyed out for built-in
      levels. Deleting is the export `custommaps_delete_map(level_id)` (Siggi: for other plugins too).
    - The buttons keep the Practice button's style (small text, underlined): fine (Siggi, 2026-12-17). Settings
      pages per mod, if wanted later.
    - ✅ **Playlists** (BeatSaverDownloader's request, Siggi's go, 2026-12-17; `src/playlists.c`, levels.c). Every
      .bplist/.json in `/data/beatsaber/Playlists` and its subfolders (one level) is a pack in the Custom Levels tab
      after "Custom Levels", as PlaylistManager on PC: the playlist's title, its image as the cover (else the game's
      icon), the installed songs in the file's order (custom by hash or levelid, built-in by levelid), without
      duplicates. Pack id `custom_levelpack_Playlist_<path under Playlists>`. Reloads rescan the playlists too.
      Checked on the console with Siggi's 28 PC playlists (2289 of 2300 songs installed, covers shown, a removed
      file's pack gone after a reload). Host check: `tests/host/playlists.sh`.
    - **Memory:** the plugin shares the game's small libc heap. With playlists, a rescan (two libraries at once) ran
      out of it and dropped ~130 maps. Now: JSON parsing counts the values it needs instead of reserving 24 bytes per
      byte of text; a rescan borrows the Info.dat texts of unchanged maps from the library in use (moved over on the
      main thread) and skips the images of unchanged playlists; decoded images are freed once the cover exists; covers are scaled down to 256x256 at most, without
      mipmaps or a CPU copy (full size, 29 covers took ~64 MB and the game closed by itself); a scan
      that runs short of memory is discarded and doesn't overwrite the hash cache.
    - ✅ **Big map covers** (`src/covers.c`, 2026-12-18). Covers on PC go up to 4096x4096 (674 of Siggi's 1395 over
      512 px); decoded at full size (64 MB each) they closed the game in the menu (Chroma's and BeatSaverDownloader's
      crashes; a pack of the 23 biggest closed it within seconds). Now the game gets a 256 px JPEG copy from
      `256.jpg` beside the cover in the map folder (so deleting a map deletes its copy; remade when older than the cover) (the game's own song covers are 160x160; memory budget ~5.5 GB on a PS4 Pro,
      ~5 GB on a base PS4), made once, in the menu, one at a time (decoded off the main thread, scaled
      on the GPU); the default cover shows until it exists. All 1178 made in 71 s (5-20 frames over 50 ms per
      20 s meanwhile); afterwards the same pack browses fine and scrolling it has no frame over 50 ms (longest 44 ms). A
      memory log (`src/memlog.c`) writes Unity's memory, live texture/sprite/clip counts and the longest frame every 20 s.

14. **Environments the PS4 lacks** (Siggi, 2026-12-17: a step) → **its own project since 2026-12-17:**
    `../EnvironmentPorter` (WesternIcelander/PS4-EnvironmentPorter): a PC tool that converts the environments from a PC
    install the user owns, and a plugin that loads them. The feasibility check was done here (8 environments missing,
    conversion feasible) and moved there with its scripts: `docs/recon/environments.md`, `tools/analysis/`. For
    CustomMaps: ported environments must be in `EnvironmentsListModel` before the Custom Levels pack is built, or their
    maps get the default environment.
15. **Later / possibly separate projects.** Siggi may give 2–3 below (batch upload tool, scoreboard) their own
    project and git repository (not decided, 2026-12-17). 4 and 5 have their own repositories since 2026-12-17:
    `../BeatSaverDownloader` and `../Chroma`, each with the bridge and CustomMaps as submodules.
    1. **Sort and search** in Custom Levels. Search already works in Solo → All Songs (custom and built-in songs
       together, checked 2026-12-17).
    2. **PC-side batch upload tool** (Node: BeatSaver zip → unzip → FTP).
    3. **Online scoreboard** — never PSN (custom scores must not reach PSN).
    4. **BeatSaver downloader** (Siggi, 2026-12-17): a separate plugin, as on PC (BeatSaverDownloader next to SongCore),
       that searches BeatSaver and downloads maps into `/data/beatsaber/CustomLevels/`. Kept apart so its network code,
       unzip and UI can't break map loading, and CustomMaps never touches the network. CustomMaps provides "reload without
       restarting the game" (step 11), which the downloader triggers after a download with
       `custommaps_request_reload`; CustomMaps keeps working without the downloader. HTTPS to BeatSaver works with the
       console's own certificates (checked by the downloader session, 2026-12-17).
    5. **Chroma** (Siggi, 2026-12-17): a separate plugin, as on PC. Colors per note, light event and wall from the
       beatmaps' `customData.color` first (370 maps use Chroma, e.g. Respectless); environment changes (moving,
       duplicating, hiding objects) later if at all. Registers the "Chroma" capability with CustomMaps.

## Risks

1. **Rebuilding `CustomLevelLoader` in C is the bulk of the work.** `BeatmapLevel` has a long constructor (preview
   media, environment names, color schemes, per-difficulty basic data), and some types (`FileSystemBeatmapLevelData`, the
   per-difficulty generic dictionary) have no static TypeInfo. Mitigation: mirror the PC source line by line, and build
   small IL2CPP helpers (new object, string, array, list, dictionary, value tuple, GC handle) in the shared bridge.
2. ~~**v4 Info.dat**~~ Resolved in step 2: `JsonConvert.DeserializeObject(string, Type, settings)` parses it.
3. ~~**90Degree may be filtered out.**~~ Resolved in step 2: 90Degree has `requires360Movement = 0` and is enabled.
4. ~~**Custom Songs tab prefab.**~~ Resolved in step 2: the entry is in the prefab; only the settings flag is off.
5. **Unknown characteristics in the save.** Scores keyed by a characteristic the game doesn't know are dropped when the
   save reloads. Fine for 360Degree (skipped anyway). Lawless / Lightshow get registered (step 8) before `PlayerData` loads.
6. **Missing environments** crash scene setup (inferred from PC). Map unknown names to `DefaultEnvironment`.
7. ~~**Audio and covers from `/data`.**~~ Resolved in step 2: they load through the game's own loader as `file:///` URIs
   with %-escaped UTF-8 paths. Plain paths fail (the PS4 escapes the slashes).
8. **Hook timing.** H1 must beat app init, and the pack must exist before `LoadAllBeatmapLevelPacks`, or the plugin calls
   `ReloadAllBeatmapLevelPacks` after scanning.

## Decisions (Siggi, 2026-12-16)

1. **Test maps** come from Siggi's PC library, `D:\Software\BSManager\SharedContent\SharedMaps\CustomLevels` (1,387 maps,
   one flat folder). BeatSaver only if something is missing there. `node tools/mapversions.js <dir>` summarises a folder.
   The library has (Info.dat / beatmap version, map count):

   | Info.dat | Beatmaps | Maps |
   |---|---|---|
   | 2.0.0 | 2.0.0 – 2.6.0, or no version field (15) | ~630 |
   | 2.0.0 / 2.1.0 | 3.0.0 – 3.3.0 | ~735 |
   | 4.0.0 / 4.0.1 | 4.1.0 (one map has 3.3.0) | 28 |

   Some maps mix beatmap versions across difficulties. Characteristics: Standard, Lawless, OneSaber, Lightshow, Legacy,
   NoArrows, 90Degree (8 difficulties), 360Degree (21). About 40 environments, plus odd names such as `Origins`.

   **Starter test set** (folder names start with these BeatSaver keys):

   | Key | Map | Why |
   |---|---|---|
   | 1021b | Art Of The Devil | Info 2.0.0, beatmap 2.0.0 |
   | 1b815 | INFERNO | Info 2.0.0, beatmaps with no version field |
   | 11a7e | Escape | Info 2.0.0, beatmap 2.2.0 |
   | 257c4 | Out My Head | Info 2.0.0, beatmap 3.0.0 |
   | 274ae | Never Gonna Die | Info 2.1.0, mixes 2.6.0 and 3.3.0 |
   | 340c2 | Accelerate - Phøenix | Info 2.1.0, beatmap 3.2.0, non-ASCII folder name |
   | 443f3 | 15 Minutes | Info 4.0.1, beatmap 4.1.0 |
   | 4f5ad | Brighter | Info 4.0.1 with a 3.3.0 beatmap |
   | 26d52 | Working for the Weekend | 90Degree |
   | 23571 | A Thousand Miles | 360Degree: must be skipped cleanly |

2. **One pack.** The base game's loader thinks in packs: each `ICustomLevelProvider` returns pack folders, and each becomes a
   `BeatmapLevelPack` (`custom_levelpack_<folder name>`). Vanilla PC has just the one `CustomLevels` folder, so it shows a single
   pack. The plugin does the same: one pack, "Custom Levels", from `/data/beatsaber/CustomLevels`. Subfolder packs are dropped.
3. **Scores are saved locally**, the same as for built-in levels (`PlayerLevelStatsData` by level id). No leaderboard upload.
   An online scoreboard may come later.
4. **Two independent plugins.** `custommaps.prx` must load and work with or without `fpfc.prx`. FPFC is only how agents test
   without the headset. Nothing in this repo may call into FPFC or assume its hooks.
5. **CLAUDE.md** holds FPFCMode's rules, adapted (commit per finished step, Node for helper scripts, shared bridge workflow).
6. **The PS4 can't play 360° levels, only 90°.** Skip `360Degree` difficulties (logged), and drop a map only if nothing else
   is left. Load `90Degree`.

7. **Trophies: leave the game's behaviour as it is.** Whatever the game grants for custom levels, it grants. No hook.
8. **Level ids: the same as Siggi's (modded) PC game.** That's SongCore's id, not vanilla's (vanilla 1.40.6 uses
   `"custom_level_" + folder name`, `CustomLevelLoader.cs:240`/`:315`). SongCore: `"custom_level_" + SHA1` in upper-case hex
   over the raw bytes of Info.dat, then for v2/v3 each `_beatmapFilename` in set and difficulty order, for v4
   `audio.audioDataFilename` then each difficulty's `beatmapDataFilename` and `lightshowDataFilename` (no dedupe). Missing
   files are skipped. If two folders share a hash, SongCore appends `_<folder name>` to the later one.
   `tools/maphash.js` is the reference implementation: it matches SongCore's own cache
   (`BSInstances/1.40.8/UserData/SongCore/SongHashData.dat`) for all 1,380 maps in both, v4 included. The library has
   no duplicate hashes. An updated map gets a new id and starts with no scores, as on PC.
9. **Lawless and Lightshow are supported** (Siggi, 2026-12-17), as on modded PC: the plugin registers both
   characteristics (step 8). On PS4 neither exists (PC gets them from SongCore too).
10. **Push after commits** (Siggi, 2026-12-17). Push `../Shared` before a plugin commit that moves the submodule.

## Open questions

None right now.
