# Prism Recomp — STATUS

Technical state snapshot as of **2026-12-29** (latest release: `v1.0.1`).
- User-facing overview, features & compatibility table: [README.md](README.md)
- Release history: [CHANGELOG.md](CHANGELOG.md)
- Contributor/agent rules & commands: [AGENTS.md](AGENTS.md)

## Runtime Snapshot
- **Target stack:** Unity 2020.3.37f1 IL2CPP + SDK 14.3.0 + NVN 55.15 (x86-64 Linux)
- **Host binary:** `build/prism_recomp` (zero game code)
- **Smoke test:** `6/6 PASS` (`FF1`–`FF6`, headless `tools/smoke_test.py`)
- **Recompiled libraries (local):**
  - FF VI: `build/libprism_game.so` (symlink to `libecho_game.so`)
  - FF V: `games/ff5/libprism_game.so`
- **Memory (`HLE_HEAP`):** `2.5 GB` demand-paged, O(1) segregated free-list + best-fit `heap_unpooled_free` recycling for `align > 16`.

## Game Technical Profiles
| Game | Folder | GC Hook |
| --- | --- | --- |
| FF I | `games/ff1/` | `0x71010f0a90` |
| FF II | `games/ff2/` | `0x71010f0930` |
| FF III | `games/ff3/` | `0x71010f0a20` |
| FF IV | `games/ff4/` | `0x71010f2d00` |
| FF V | `games/ff5/` | `0x71010f20c0` |
| FF VI | `games/ff6/` | `0x71010fab80` |

## Code-Gen Metrics
- **FF VI (`v393216`, `1.2.1`):** `subsdk0` (`19,984` funcs, `95` chunks), `main` (`260,938` funcs, `753` chunks), jump tables `6,203 / 6,273 (98.9%)`.
- **FF V (`v327680`, `1.2.0`):** `subsdk0` (`19,984` funcs, `95` chunks), `main` (`250,810` funcs, `721` chunks), jump tables `2,451 / 2,521` (2-pass), `eh_instrument.py`: `31,997` trampolines / `44,089` call sites, `libprism_game.so` (`284 MB`, `3m13s` with `clang`).

## Known Gaps
- `Always Steal (100%)` carries an `[Experimental]` tag in FF III pending Thief job unlock (FF IV shares the verified `FF5` `StealItem` / `HitCalc` / `IsMiss` path; Edge not yet reached in playtest).
- `Free Command Slots` in FF V carries an `(Experimental)` tag pending late-game job/Mime validation.
- `Missable Enemy Indicator` (`!`) is implemented across FF II–VI and awaiting an encounter with a missable Bestiary enemy; `Rare Drop Only` in FF V has not yet been observed on a multi-drop enemy (same verified hook as FF I–III & FF VI).
- Intermittent `KeyNotFoundException` crash (`SubSceneManagerMainGame$$CheckStateProcess`, seen in FF VI Vargas battle and 3 older FF V crashes) remains under monitoring.
