# HANDOFF: Custom map loader for Beat Saber on PS4

## Goal

Make Beat Saber on Siggi's jailbroken PS4 (PSVR) load community custom maps. They should be stored on the console in the same format as the PC version, so a map downloaded from BeatSaver can be unzipped, uploaded over FTP, and played.

## Decisions made so far

- **Approach: runtime loader, not asset bundle patching.** A GoldHEN plugin (`.prx`, built with the OpenOrbis PS4 toolchain) hooks the game's IL2CPP methods at runtime. It scans a folder and adds the maps it finds to the level selection. Asset bundle patching (the early QuestSaberPatch method) was rejected because every new song would mean repatching.
- **Map location:** `/data/beatsaber/CustomLevels/<map folder>/`
- **Map format:** same as PC, with no conversion step for the user. Each map folder has `Info.dat`, the difficulty `.dat` files, `song.egg` (Ogg Vorbis) and a cover image (PNG/JPG). If the PS4 build can't read a format version, the loader converts it in memory. A separate pre-upload converter is the fallback only.

## Environment

- **PS4:** jailbroken, running GoldHEN. FTP is available through GoldHEN, and klog can be read over the network. Exact firmware and GoldHEN version: **not yet recorded, ask Siggi.**
- **Game:** Beat Saber (PS4) is owned. CUSA ID and update version: **not yet recorded, ask Siggi.** Hook offsets and the supported map formats both depend on this.
- **PC:** Beat Saber is also owned on PC. Which PC version is installed: **not yet recorded.** Ideally use the PC build that matches the PS4 version. DepotDownloader can fetch older Steam builds.
- **Languages:** helper tooling (converters, deploy scripts, analysis helpers) in Java or JavaScript, not Python. The plugin itself is C/C++, which the OpenOrbis toolchain requires. Existing C# tools such as Il2CppDumper and ILSpy are fine to use.

## Shared code (added 2026-12-16)

The FPFCMode plugin (`../FPFCMode`, finished) already solved the plugin plumbing. Its reusable part is
the shared repo `goldhen-il2cpp-bridge`, a git submodule here at `external/goldhen-il2cpp-bridge`
(working copy: `../Shared`). Use it rather than writing your own; its README.md has the details.

- `bridge/il2cpp_bridge.{c,h}`: finds the IL2CPP module, resolves the `il2cpp_*` API, runs a callback
  once `il2cpp_init` returns, looks up classes and methods (by name or dump RVA), replaces icalls.
- `bridge/hook.{c,h}`: relocating inline detour for hooking game methods, with a host test.
- `docker/Dockerfile`: the `ps4-goldhen-build` image (OpenOrbis toolchain + GoldHEN SDK).
- See `../FPFCMode/Makefile` and `../FPFCMode/docker/build.sh` for how a plugin builds with it, and
  `../FPFCMode/PLAN.md` and `docs/` for findings that also apply here: the game is CUSA12878 patch 2.04,
  hook offsets, IL2CPP calling-convention pitfalls, and testing over FTP and klog.
- The FPFC plugin lets the game run without the PSVR and adds a command socket (port 9888: list and
  click the UI, pause, restart), so custom maps can be tested in the menus and in levels without the
  headset.

## Background and reasoning

- Console Unity builds are IL2CPP, meaning the C# is compiled to native code. That's the same situation as the Quest version, so the Quest modding work is the closest reference:
  - `beatsaber-hook`, `bs-cordl` and the Quest SongCore/SongLoader all read PC-format map folders from disk on Quest.
  - The BSMG wiki covers Quest mod development: https://bsmg.wiki/modding/quest/intro.html
- The PC build is Mono, so `Beat Saber_Data/Managed/Assembly-CSharp.dll` decompiles to readable C# with ILSpy or dnSpy. Use it as the source of truth for class and method names and logic. Then find the same methods in the PS4 binary with an IL2CPP dump (Il2CppDumper or Cpp2IL on the decrypted `eboot.bin` plus `global-metadata.dat`).
- PC SongCore (https://github.com/Kylemc1413/SongCore) shows which methods a loader hooks to add level packs.
- **Possible shortcut:** the PC base game can load `Beat Saber_Data/CustomLevels` without mods, a feature added for the official level editor. If that loading code was compiled into the PS4 build but is disabled or unreachable, the plugin may only need to re-enable it, point it at `/data/beatsaber/CustomLevels`, and fix the PS4-specific gaps. Check this before writing a loader from scratch.

## Known risks and open questions

1. **Code stripping.** IL2CPP builds strip managed methods the game never calls. APIs the PC loader relies on may be missing from the PS4 binary, such as `Texture2D.LoadImage` and `UnityWebRequestMultimedia.GetAudioClip`. If so, decode natively in the plugin (stb_vorbis for `.egg`, stb_image for PNG/JPG) and hand the raw data to `AudioClip.Create`/`SetData` and `Texture2D.LoadRawTextureData`. Confirm what exists with the IL2CPP dump.
2. **Map format versions.** Beatmaps exist in v2, v3 and v4 formats, and `Info.dat` also changed between v2 and v4. The PS4 build only reads formats that existed when it was last updated. Find out which ones it supports, then decide what the loader converts.
3. **Filesystem access from the game process.** GoldHEN plugins read config from `/data/GoldHEN/`, so `/data` should be reachable. Check whether it also works through the game's own IL2CPP `System.IO` calls, or only through native calls in the plugin.
4. **Version lock.** Hook addresses are tied to one exact PS4 build. Write down the version the offsets are for, and keep them in one place so they're easy to update.
5. **Feedback loop.** Testing happens on hardware. klog is the main debug channel, and checking in game means Siggi putting on the headset. Make the loader log heavily, especially which maps were skipped and why (unsupported format, audio decode failure, missing file). Optionally write a summary file to `/data/beatsaber/loader.log`.

## Plan

1. **Collect versions.** Get the PS4 CUSA ID and game version, the GoldHEN version, and the PC version. Record them in this file.
2. **Dump and decrypt** the PS4 game (Siggi's own copy). Confirm it's IL2CPP by finding `global-metadata.dat`. Generate the IL2CPP dump (headers, method addresses, script JSON).
3. **Decompile the matching PC build.** Find the custom level loading path (look for `CustomLevelLoader` and related types) and the code that builds the level pack list.
4. **Check the PS4 dump** for the same classes and methods. Record which loading code exists and which needed Unity APIs were stripped. Identify the beatmap format versions the PS4 build parses.
5. **Hello world plugin.** Build a minimal GoldHEN plugin with OpenOrbis that hooks one harmless function (for example on main menu load) and logs to klog. Write a deploy script that FTPs the `.prx` to the console and updates `plugins.ini`.
6. **Loader, in stages:**
   - Scan `/data/beatsaber/CustomLevels` and log what's found.
   - Parse `Info.dat` and register levels so they appear in a custom pack in the song list. Metadata only at this stage.
   - Load the cover image.
   - Load audio (`.egg`).
   - Load and convert beatmap difficulties, then play a full map.
7. **Nice to have, later:** sort and search in the custom pack, score saving for custom levels, a PC-side tool to batch-upload BeatSaver zips over FTP.

## Status

Nothing built yet. Discussion and planning only. Steps 1–2 are next and need Siggi's input.
