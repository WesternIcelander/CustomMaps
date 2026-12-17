# Environment tools (step 14)

Analysis scripts from the feasibility check (`docs/recon/environments.md`). Node, no packages. The paths to the
Steam install and `../GameDump` are written into the scripts; `index.js` takes them as arguments.

- `unityfs.js`: reads UnityFS bundles (LZ4/LZ4HC) and SerializedFiles (format 22) and deserializes objects with
  their type trees. The basis of the converter.
- `commonstrings.js`: extracts Unity's common type-tree strings (`commonstrings.json`, not in git: run it first).
- `index.js <bundle dir> <pc|ps4> <out.json>`: CAB → bundle index with externals and class counts.
- `deps.js`, `refs.js <env>`, `scripts.js`, `usage.js <classes…>`, `builtin.js`: dependencies, references,
  script classes and Unity class layouts of the missing environments, PC vs PS4.
- `tex2.js`, `tex-timbaland.js`, `tiling-timbaland.js`: texture formats and the PS4 tiling.
