# CLAUDE.md

Custom map loader for Beat Saber on PS4 (GoldHEN plugin). The plan and current status are in `PLAN.md`; background is in `HANDOFF.md`.

## Rules

- **Commit when a step is complete.** When a step in `PLAN.md` is done, update its status in `PLAN.md`, then commit all changes for that step in one commit whose message names the step (e.g. `Step 2: Skeleton plugin`). Then push (Siggi, 2026-12-17: push after commits). When the shared submodule moved, push `../Shared` first.
- Python is not installed on this machine. Write helper scripts in Node (or PowerShell).
- In Git Bash, prefix `docker` commands with `MSYS_NO_PATHCONV=1`, or bind-mount paths get mangled.
- The IL2CPP bridge, the detour and the Dockerfile live in the shared repo `goldhen-il2cpp-bridge`: submodule `external/goldhen-il2cpp-bridge`, working copy `../Shared` (also used by FPFCMode; see its README.md). Edit and commit in `../Shared`, build against it with `docker/build.sh SHARED=../Shared`, then move the submodule (`git submodule update --remote`) and commit that here. Keep it free of CustomMaps-specific code, and run its host test (`tests/host/run.sh`) after changing `hook.c`.
- Use only the `CUSA12878-patch0` files from `../GameDump/` for analysis. The `app0` files are the v1.00 base game.
- **The plugin must not depend on FPFCMode.** `custommaps.prx` has to load and work whether `fpfc.prx` is present or not. FPFC is only a testing aid.
