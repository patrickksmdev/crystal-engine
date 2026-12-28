# AGENTS.md — Prism Recomp

Guidelines and invariants for AI coding agents working in this repository.

## Project Context
- **Repository:** `crystal-recomp` (**Prism Recomp** / `prism-recomp`)
- **Goal:** Unified static recompilation host (x86-64 Linux) for *Final Fantasy I–VI Pixel Remaster* (Switch, Unity 2020.3.37f1 IL2CPP + SDK 14.3.0 + NVN 55.15), designed to evolve into a generic base.
- **Host binary:** `build/prism_recomp` (zero game code)
- **Plugin boundary:** Game-specific hooks, offsets, and generated lookup tables belong in `runtime/src/plugins/ff_pr/`, not in generic host code (`runtime/src/game_profile.{h,c}`, `runtime/src/nnsdk/nvn/menu.cpp`, etc.).

## Hard Rules
1. **No game assets in git:** Never copy, stage, or commit extracted game files (`.xci`, `.nsp`, `exefs/`, `romfs/`, `prod.keys`).
2. **Never hand-edit `generated/*.c` for permanent fixes:** Fix jump tables, hooks, or code generation in `tools/` (`gen.py`, `lifter.py`, `fix_jumptables.py`, `eh_parse.py`, `eh_instrument.py`) or `runtime/`.
3. **Keep `GameProfile` generic:** Only host metadata (`id`, `name`, `title_id`, `required_version`, `build_id`) and Boehm GC hook addresses belong in `runtime/src/game_profile.{h,c}`. Put FF I–VI hooks/offsets in `runtime/src/plugins/ff_pr/ff_pr_profile.{h,c}`.
4. **Defensive pointer checks in hooks:** Always validate guest/IL2CPP heap pointers (range and alignment) before dereferencing in runtime hooks to avoid battle-transition or menu-transition SIGSEGVs.
5. **Preserve save safety:** Never break per-game save isolation (`$PRISM_DATA/saves/<game_id>/`), archive validation in `Import Saves`, or automatic `_pre_restore` / `_pre_import` safety backups.

## Documentation Workflow
Keep each file strictly scoped to one role to prevent drift:
- **`STATUS.md` (present):** Concise snapshot of the *current state* (what works today, game inventory, code-gen metrics, known gaps). Update only when current state or metrics change. **Do not** add commit hashes, closed milestone logs, or task checklists here.
- **`CHANGELOG.md` (past):** Historical record of releases and notable changes in [Keep a Changelog](https://keepachangelog.com/en/1.1.0/) format (`Added` / `Changed` / `Fixed`). Record completed changes under `## [Unreleased]` (or the release version when tagging).
- **`TODO.md` (future, local gitignored):** Short-term backlog, validation items, and discarded ideas. Remove `[x]` items once they are recorded in `CHANGELOG.md` / `git log`.
- **`README.md`:** User-facing overview, setup, and usage.
- **Language:** Write committed documentation, commit messages, and code comments in English.

## Build & Verification
```bash
# Build host binary
cmake --build build --target prism_recomp -j$(nproc)

# Headless smoke test (all 6 games)
python3 tools/smoke_test.py --duration 10

# Launch multi-game UI
./build/prism_recomp --launcher

# Run FF VI / FF V directly (adjust game dump path as needed)
./build/prism_recomp --game ../games/ff6
PRISM_GAME_LIB=./games/ff5/libprism_game.so ./build/prism_recomp --game ../games/ff5
```

- When changing `runtime/` or `tools/` code, rebuild `prism_recomp` and verify with the headless smoke test when applicable.
- For in-game UI/hook changes, note clearly which games were verified in-game vs. only compiled/smoke-tested.
- Do not commit or push changes unless explicitly asked.

## Local Hook Discovery (`Il2CppDumper`)
- When finding new IL2CPP method addresses, enums, or field offsets, prefer `../Il2CppDumper` over guesswork in `generated/*.c`.
- Run with `dotnet --roll-forward Major ../Il2CppDumper/Il2CppDumper/bin/Release/net6.0/Il2CppDumper.dll <exefs/main> <global-metadata.dat> ../data/il2cpp/<game_id>` (keep dumps outside git).
- If a game dump is not generated yet in `../data/il2cpp/<game_id>/`, ask the user to run it (or map matching functions in `generated/*.c` only when signatures are unambiguous).
