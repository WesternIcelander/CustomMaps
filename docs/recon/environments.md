# Environments the PS4 lacks: feasibility check (step 14, 2026-12-17)

Compared: PS4 2.04 (`../GameDump/CUSA12878-patch0/Media/StreamingAssets/aa/PS4`) and PC 1.44.2 from Steam
(`D:\Software\SteamLibrary\steamapps\common\Beat Saber`). Scripts: `tools/environments/`.

## Which environments

PC 1.44.2 has 52 `EnvironmentInfoSO`s, the PS4 has 44. Missing on the PS4 (scene and info both):

| Environment | Bundles (PC) | Size | Maps in Siggi's library |
|---|---|---|---|
| ColdplayEnvironment | coldplayenvironment | 6.8 MB | 1 |
| GridEnvironment | gridenvironment | 2.4 MB | 1 |
| Halloween2026Environment | halloween2026environment | 5.2 MB | 0 |
| Halloween2Environment | an extra scene (CAB-a5bc87e4…) in halloweenenvironment | | 0 |
| HipHopMixtape2Environment | hiphopmixtape2environment | 5.2 MB | 1 |
| PrismEnvironment | prismenvironment | 2.6 MB | 0 |
| ProdigyEnvironment | prodigyenvironment | 4.3 MB | 0 |
| RockMixtape2Environment (info: RockMixtapeTwoEnvironmentInfo) | rockmixtape2environment | 4.5 MB | 0 |

**Origins isn't missing.** Its environment is `OriginsEnvironment`, which the PS4 has. Maps that say `Origins` use a
name that PC 1.40.6's `EnvironmentsListModel` doesn't know either: PC falls back to the default as CustomMaps does.

The PS4 has two environments PC lacks: LadyGaga and RocketLeague (bundle names only).

## Unity versions

| Source | Unity | Missing environments included |
|---|---|---|
| PS4 2.04 | 2022.3.33f1 | none |
| PC 1.40.5–1.40.8 (BSManager) | 2022.3.33f1 | none |
| PC 1.44.1 (BSManager) | 6000.0.40f1 | Coldplay, Grid, Prodigy |
| PC 1.44.2 (Steam) | 6000.3.19f1 | all 8 |

The missing environments exist only in Unity 6 builds, so converting them means converting Unity 6 serialized data to
Unity 2022.3's.

## Format

- **Bundles:** UnityFS format 8 on both, LZ4HC blocks, SerializedFile version 22, **type trees included** on both.
  PC platform 19 (StandaloneWindows64), PS4 31.
- **CAB names are the same on both platforms** (e.g. Timbaland is `CAB-46dab136…` on both, with the same shared CABs
  as externals). Object path ids in shared bundles match too.
- **Type trees** use Unity's common string table, read from the players: 112 strings in Unity 6 (adds
  `RenderingLayerMask`, `fixed_array`, `EntityId`), 109 in 2022.3.
- The reader parses all objects of the 7 bundled environments; about 1 in 1,000 `MonoBehaviour`s comes up 4 bytes
  short (not looked into yet; likely managed references).

## Dependencies

Every missing environment's bundles reference only bundles the PS4 has: `maincore`, `sharedassets`,
`coretrackdefinitions`, `textmeshprofonts` (Halloween2026 also `theweekndenvironment`), and Unity's built-in
resources. **No environment bundle contains a shader**, so materials use the shaders in those shared bundles, which the
PS4 has, compiled for PS4. Grid contains one `ComputeShader` (DirectX bytecode, unusable on PS4), used by
`TextureProcessor3D`, a class the PS4 lacks anyway.

All references into the shared bundles resolve on the PS4 except:
- 4 `MonoScript`s whose path ids differ on PS4: TubeBloomPrePassLight, MaterialPropertyBlockController, ImageView,
  SetParticleSystemSeed. Map them by class name.
- Coldplay: 2 textures in `sharedassets` the PS4 lacks (LutAzure, LaserGlowSprite2Wider): ship them converted.

## Unity classes

Layouts compared from the type trees (PC environment bundles against PS4 environment bundles):
- Same: GameObject, Transform, Material, MeshFilter, TextAsset, RenderSettings, ParticleSystem, Canvas,
  CanvasRenderer, RectTransform, CanvasGroup, PlayableDirector, NavMeshSettings.
- Small differences (drop new fields, add old ones with defaults): MeshRenderer, ParticleSystemRenderer and
  SpriteRenderer (ray tracing and mesh LOD fields), Mesh (mesh LOD), Texture2D and Cubemap (PS4 has
  `m_ForcedFallbackFormat`, `m_DownscaleFallback`), colliders (`PPtr<PhysicsMaterial>` was `PPtr<PhysicMaterial>`),
  Animator, LightmapSettings, LightingSettings, Sprite.
- No PS4 layout in environment bundles yet: CapsuleCollider, Texture3D (Coldplay), ComputeShader (Grid). Other PS4
  bundles may have them.

## Textures

The PS4 stores textures **tiled**: blocks (pixels, or 4×4 blocks for BC formats) in 8×8 Morton-ordered tiles, tiles
in row order, each mip padded to whole tiles. Checked against identical textures on both platforms: every mip level
matches for BC7 (191 textures), DXT1, DXT5 and power-of-two RGBA32. Still to work out:
- Non-power-of-two textures appear to be stored untiled (same size as on PC).
- RGB24 (lightmaps, light gradients, cubemaps) is stored with 4 bytes per pixel on PS4.
- The smallest mips of Alpha8 textures are padded differently.
- Crunched DXT5 (format 29) appears in shared bundles, not in the missing environments.

The missing environments use RGBA32, DXT1, DXT5, BC7, RGB24 (incl. 20 NPOT and 14 cubemap faces), one format 63 and
one Texture3D.

## Scripts

The 7 bundled environments use 112 script classes:
- 78: the same serialized fields on PS4.
- 20: different fields, mostly added ones (`_groupId`/`_elementId` on the light-with-id classes, `Mirror`,
  `FloatMaterialPropertyEffectTarget`, `HMUI.CurvedTextMeshPro`), `EnvironmentInfoSO` (PS4 has `_sceneInfo`, PC has
  `_nextGroupId`), `SaberBurnMarkArea` (PS4 needs a `LineRenderer` prefab), and `LightGroupSO` (PC uses managed
  references for its element count).
- 14: classes the PS4 build doesn't have. Used by:

| Environment | Classes the PS4 lacks (component count) |
|---|---|
| Coldplay | SwitchGameObjectArrayEffectTarget 37, FloatLocalScaleEffect 96, SDFArrayManager 1, FloatSDFPointScaleEffect 3, SDFPoint 3, SwitchGameObjectEffectTarget 1 |
| Grid | GridElementController 216, FloatLocalScaleEffect 149, TextureProcessor3D 1 + 3 effect targets, SwitchGameObjectEffectTarget 3 |
| Halloween2026 | none |
| HipHopMixtape2 | none |
| Prism | FloatLocalScaleEffect 199 |
| Prodigy | TubeBloomPrePassLightCollisionEffectUpdater 33 |
| RockMixtape2 | MaterialPropertyBlockPanStutter 39, RotateToTargetEffect 3 |

The game can't create a component whose class it doesn't have: those components would have to be dropped (the
environment loses those effects) or implemented in the plugin.

## Conclusion

Converting is feasible: same CAB names and path ids, type trees on both sides, no shaders in the environment
bundles, and a texture tiling that matches. The work:
1. A converter (Node, on the user's PC): read the PC bundles, rewrite each object from the Unity 6 layout to the
   PS4 layout, tile the textures, retarget the 4 MonoScripts, write a PS4 bundle (platform 31).
2. The plugin: load the converted bundle, add its `EnvironmentInfoSO` to `EnvironmentsListModel`, and load its scene
   (the game loads environment scenes through Addressables: not yet looked into).
3. Classes the PS4 lacks: drop or implement per environment.

Halloween2026 and HipHopMixtape2 need no missing classes, and HipHopMixtape2 is used by a map: the first candidate.

Open for the tool: the PS4 type trees (target layouts) come from the PS4 game files. A user's tool would read them from
their own console over FTP, or the tool ships the layouts (structure only, no game content).
