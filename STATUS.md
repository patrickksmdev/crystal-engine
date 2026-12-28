# Prism Recomp — STATUS

Updated: 2026-12-28 (`v0.8.0` released)

## Overview
Unified static recompilation tool (x86-64 Linux) for the *Final Fantasy I–VI Pixel Remaster* collection (Switch, Unity 2020.3.37f1 IL2CPP + SDK 14.3.0 + NVN 55.15), designed to evolve into a generic base.
- Workspace root: `/games/crystal-recomp`
- Repository: `/games/crystal-recomp/crystal-recomp` (derived from `EchoRecomp`, rebranded from `crystal-engine` to **Prism Recomp** / `prism-recomp`)
- Reference bases: `EchoRecomp`, `nxnative` (FF V / FF VI profiles), `nxrecomp`, `Switch2RECOMP`
- Current host binary: `crystal-recomp/build/prism_recomp` (zero game code)
- Per-game recompiled libraries:
  - FF VI: `crystal-recomp/build/libprism_game.so` (symlink to `libecho_game.so`)
  - FF V: `crystal-recomp/games/ff5/libprism_game.so`
- **Rules:**
  - Never copy or commit extracted game files (`.xci`, `.nsp`, `exefs/`, `romfs/`, `prod.keys`) into the repository.
  - Keep this `STATUS.md` up to date on every completed milestone.
  - **Never hand-edit `generated/*.c` for permanent fixes** — any jump table, hook, or code-gen fix belongs in `tools/` (`gen.py`, `lifter.py`, `fix_jumptables.py`, etc.) or `runtime/`.

## Current State
- **Host (`prism-recomp`):**
  - Rebranded from `crystal-engine` / `crystal_engine` to **`Prism Recomp`** / **`prism_recomp`** (`PRISM_DATA`, `PRISM_GAME_LIB`, `libprism_game.so`, `prism_settings.ini`, `PrismRecomp-x86_64.AppImage`).
  - **Per-`build_id` profiles (`runtime/src/game_profile.{h,c}`):** all 6 games registered with real `build_id`s and Boehm GC addresses (`gc_push_current_stack`, `gc_heap_lo_ptr`, `gc_heap_hi_ptr`, `gc_mark_fn`) extracted automatically via the same 24-byte signature.
  - **Multi-game Launcher (`--launcher`, `runtime/src/launcher.cpp`):** lists all 6 games with status (`READY`, `UNBUILT`, `DUMPED`, `MISSING`), `build_id` validation, **PLAY** button, full background build pipeline (including 2-pass `fix_jumptables.py`), save backups/export/import, diagnostics export, and optional async update check.
  - **Overlay menu `F1` (`runtime/src/nnsdk/nvn/menu.{h,cpp}`):** `PRISM RECOMP` with 5 tabs (`Video | Audio | Input | Mods | Cheats`) and full controller navigation.
- **FF I–VI:** all 6 games boot and run in-game (`6/6 PASS` in headless smoke test).
  - **FF VI (`0100AA001415E000`, `v393216`, `1.2.1`):** `subsdk0` (`19,984` funcs, `95` chunks), `main` (`260,938` funcs, `753` chunks), jump tables `6,203 / 6,273 (98.9%)`.
  - **FF V (`0100AA201415C000`):** `subsdk0` (`19,984` funcs, `95` chunks), `main` (`250,810` funcs, `721` chunks), jump tables `2,451 / 2,521` (2-pass), `eh_instrument.py`: `31,997` trampolines / `44,089` call sites, `libprism_game.so` (`284 MB`, `3m13s` with `clang`).

## Game Inventory
| Game | Title ID | Folder | `main` Build ID | GC Hook | Status |
| --- | --- | --- | --- | --- | --- |
| Final Fantasy I | `01000EA014150000` | `games/ff1/` | `6b0bd4f481c4114952b2702defc18bcd` | `0x71010f0a90` | **Running in-game** |
| Final Fantasy II | `01006B7014156000` | `games/ff2/` | `c3e3f12d5c46367da151be3710fe2b84` | `0x71010f0930` | **Running in-game** |
| Final Fantasy III | `01002E2014158000` | `games/ff3/` | `a2fd98846a80b5918dab52822ad807ae` | `0x71010f0a20` | **Running in-game (`swkbd` OK)** |
| Final Fantasy IV | `01004B301415A000` | `games/ff4/` | `820f132913929855e52b88c24d6aef22` | `0x71010f2d00` | **Playable (intro → Baron Castle / world map)** |
| Final Fantasy V | `0100AA201415C000` | `games/ff5/` | `398e519cea82a9bd850888b1b04fccbc` | `0x71010f20c0` | **Playable (up to Karnak Castle)** |
| Final Fantasy VI | `0100AA001415E000` | `games/ff6/` | `e77331aa7883b5886f853491d38d61ef` | `0x71010fab80` | **Playable (Narshe exit / world map)** |

## Key Technical Fixes

### Runtime Base & Environment
- **Derived from `EchoRecomp`:** copied and rebranded to `prism-recomp`; UE5 / *Final Fantasy Resonance* hardcoded hooks removed.
- **Multi-game support (`game_profile.{h,c}` + `gamelib.c` + `launcher.cpp`):** central registry by `build_id` and dynamic loading via `PRISM_GAME_LIB`.
- **Dependencies:** `.venv` (`capstone 5.0.9`, `unicorn 2.1.4`); `third_party/` (Eden shader recompiler, `fmt`, `sirit`, `SPIRV-Headers`, `opus`, `boost`) and Dear ImGui `v1.91.9`.

### Unity 2020.3.37f1 / SDK 14.3.0 Fixes
- **`nn::mem::StandardAllocator` (`runtime/src/hle_libc.c`):** 7 symbols backed by `guest_alloc`/`guest_realloc`.
- **Chained jump tables (`tools/fix_jumptables.py`):** `re_tail.finditer(line)` and **2-pass** invocation in the launcher/pipeline to resolve `br` instructions depending on `switch (c->pc)` edges created in pass 1 (needed for FF V at `0x71014d5260`).
- **C++ Itanium ABI exceptions (`tools/eh_parse.py`, `tools/eh_instrument.py`, `runtime/src/hle_eh.{h,c}`):** `.eh_frame` + LSDA unwinder with `b imm26` trampoline resolution and conditional `musttail` fix without `eh_pop(&_eh)`.
- **`HLE_HEAP` (`runtime/src/rt.h`):** moved to `GUEST_LO + 0x0160000000` with **2.5 GB** (`demand-paged`) and segregated free-list recycling for standard alignments. *(Open: recycle `align > 16` allocations.)*
- **Multi-threaded Boehm GC (`runtime/src/hle_nn_os.c`, `runtime/src/dispatch.c`, `runtime/src/game_profile.c`):** `hle_nn_os_stack_top()` + `hle_nn_os_gc_mark_other_threads()` enabled via `g_game_profile` for all 6 games.
- **Unity / SDK HLE (`runtime/src/hle_unity.c`, `runtime/src/hle_nn_hid.c`):** `pthread_key_*`, `Semaphore`, recursive mutex, `nn::pl` shared font, `std::__1::basic_string<char>`, `bsearch`, `strlcpy`, `log10f`, `nn::swkbd` (character naming), `BindNpadStyleSetUpdateEvent`, `GetNpadJoyHoldType`.
- **64/128-bit exclusive pairs (`tools/lifter.py`, `runtime/src/cpu.h`):** `ldxp`/`ldaxp`/`stxp`/`stlxp` via `lock cmpxchg16b`.
- **Per-game isolated saves (`runtime/src/hle_nn_fs.c`):** `$PRISM_DATA/saves/<game_id>/` (commit `62a8601`).
- **Door z-fighting (`runtime/src/nnsdk/nvn/{commands.h,cmdbuf.cpp,executor.cpp}`):** `nvnCommandBufferSetPolygonOffsetClamp` via `VK_DYNAMIC_STATE_DEPTH_BIAS` / `vkCmdSetDepthBias` when `PolygonState::offset_enables != 0` (commit `7c7259d`).
- **Tilemap buffer cache flicker (`runtime/src/nnsdk/nvn/executor.cpp`):** replaced `range_hash()` sampling with `overlay_hash()` (full hash up to 256 KB) in `BufferCache::get()`.

## Milestones

### M0 — Feasibility & Setup
- [x] Evaluate feasibility using `nxnative`, `EchoRecomp`, `nxrecomp`, and `Switch2RECOMP`.
- [x] Confirm Unity 2020.3.37f1 + SDK 14.3.0 + NVN 55.15 stack.
- [x] Prepare Python environment (`.venv` with `capstone`, `unicorn`).

### M1 — Game Extraction & Inventory
- [x] Extract and validate `exefs/` + `romfs/` + `build_id` for all 6 games (`games/ff1/`–`games/ff6/`).

### M2 — Decoupled Base Runtime (`prism-recomp`)
- [x] Derive `EchoRecomp` and rebrand to `prism-recomp` (`PRISM_DATA`, `PRISM_GAME_LIB`, `libprism_game.so`).
- [x] Per-`build_id` profile registry (`game_profile.{h,c}`) with Boehm GC addresses for all 6 games.
- [x] Clean `F1` overlay menu (`Video | Audio | Input | Mods | Cheats`).
- [x] Upgrade `HLE_HEAP` from bump allocator to size-segregated O(1) free-list.

### M3 — First Booting & Playable Game (FF VI `v393216`)
- [x] C generation, jump tables (`98.9%`), EH trampolines + `musttail`, `libprism_game.so`.
- [x] Title screen, audio, UI, Pro Controller, opening skip, Narshe, and `nn::swkbd` character naming.
- [ ] Validate extended play session (first battle → quick save → long-term stability).

### M4 — Expansion to All 6 Games
- [x] Final Fantasy I (running in-game)
- [x] Final Fantasy II (running in-game)
- [x] Final Fantasy III (running in-game + interactive `nn::swkbd` OK)
- [x] Final Fantasy IV (running in-game — Baron Castle / world map)
- [x] Final Fantasy V (playable — up to Karnak Castle)
- [x] Final Fantasy VI (playable — Narshe exit / world map)

### M5 — Polish, QoL & Distribution
- [x] Unified multi-game launcher (`--launcher`) with per-game build pipeline.
- [x] Per-game LayeredFS mods and interactive ImGui `nn::swkbd` input.
- [x] AppImage / CI pipeline (`v0.1.5` clean on VirusTotal; `v0.1.6` onward standardized naming).
- [x] `ui_theme.h` port, redesigned `F1` menu, TTF launcher fonts, and `SendVibrationValue` (`SDL_GameControllerRumble`) (`901f297`, `0ad8185`).
- [x] **Optional FF V mods (`runtime/src/plugins/ff_pr/`, off by default):**
  - Master job passives on any job (`ff5_master_passives`, `f80fbd7`).
  - Master job stat bonuses on any job (`ff5_master_stats`, `f80fbd7`).
  - Allow all equipment on any job (`ff5_all_equip`, `f80fbd7`).
  - Free Command Slots (`ff5_free_commands`, `16035a3`).
  - Learn Blue Magic on any job (`job_id = 19`, live refresh via `OwnedCharacterList`, `151b856`).
- [x] **Enemy ATB & HP Bars / Numbers (FF I–VI, `UI OVERLAYS`, off by default):**
  - World-space ATB bars for FF IV–VI (`5140add`, `07d201b`, `00db4c0`).
  - HP bars + `HP / MaxHP` for FF I–VI (`2e48e9d`).
- [x] **Turbo Mode + `Auto-Turbo in Battle` + `Skip Intro Logos` (FF I–VI):**
  - Unified Turbo card (`975ae47`, `55ff4e1`), separate map/battle turbo (`2x / 3x / 4x`, `3f7c68b`).
  - `Skip Intro Logos` via `Last.UI.SplashController::InitializePlaySplash`.
- [x] **`Require Libra (Scan)` + `Also Reveal Bestiary Monsters` (FF II–VI):**
  - `ScanBattleFunction::AddHpMessageId` (`66ae559`) and `PictureBookClient::GetPictureBooks` (`53e217b`).
- [x] **Enemy Elemental Weaknesses (FF I–VI, `5659cb8`):** via `ConfirmedResistanceAttributeList()`.
- [x] **Enemy Active Status Icons (FF I–VI):** vector icons via `ConfirmedConditionList()` (Poison, Blind, Silence, Sleep, Paralysis, Stop, Slow, Petrify, Confuse, Berserk, Toad, Mini, Old, Zombie, Haste, Protect, Shell, Reflect, Regen, Blink).
- [x] **`Always Drop Items (100%)` (FF I–VI, `78e918e`, `e25bde1`):** validated in FF IV–VI.
- [x] **`Always Steal (100%)` (FF III–VI, `933a7a1`, `51a8f72`, `599f9c1`):** validated in FF V–VI; `[Experimental]` tag still shown in FF III–IV.
- [x] **Enemy Steal / Drop Overlay (FF I–VI, `5011e6b`):** shows `S:` items (strikethrough after stealing, `efe167c`) and `D:` items with real weighted drop probabilities.
- [x] **Blue Magic / Lore Indicator (FF V / VI, `ed2c0c1`):** compact diamond next to HP/ATB bar (`blue_magic_data.h`).
- [x] **Per-game mod settings (`prism_settings_<game_id>.ini`)** separated from global Video/Audio/Input (`prism_settings.ini`).
- [x] **Area Chest Counter Mini-Overlay (FF I–VI, `3f66e47`):** `treasure_data.h` + `MapUIManager::GetTreasureFlag`.
- [x] **Area Bestiary Counter Mini-Overlay (FF I–VI):** `bestiary_data.h` (keyed by `CurrentMapId` on world maps and `CurrentAreaId` in dungeons).
- [x] **Missable Area Badges (FF II–VI):** amber `! MISSABLE` badge via `missable_data.h`.
- [x] **LayeredFS Manager:** per-game `mods/<game_id>/`, `disabled_mods.txt`, `mods_order.txt`, load order `Up`/`Down`, `CONFLICT` badge (`e128aca`), case-insensitive `romfs/` detection, file hit counts, `Open Folder`, path traversal protection.
- [x] **Encounter Rate Control (`0.5x / 1x / 2x / 4x`, FF I–VI):** hook in `EncounterLot::CheckEncount`.
- [x] **Vulkan Post-Process Shaders (`F1 → Video`):** `Off`, `Sharp Bilinear`, `CRT Scanlines`, `Warm LCD` + intensity + `Saturation / Contrast / Gamma` + `Reset Color`.
- [x] **Native Screenshots (`F12` + configurable gamepad hotkey):** clean post-shader 24-bit `.bmp` in `$PRISM_DATA/screenshots/<game_id>/` (8-bit and 10-bit swapchain support).
- [x] **FF I–VI Plugin Modularization (`runtime/src/plugins/ff_pr/`, `bd1008f`):** extracted 95 hooks (`dispatch.c` `2,225 → 170` lines) and UI (`menu.cpp` `2,363 → 1,428` lines).
- [x] **Headless Smoke Test (`tools/smoke_test.py`):** **6/6 PASS** (`FF1`–`FF6`).
- [x] **Automatic Rotating Save Backups & Launcher Restore Modal:** `backups/YYYYMMDD_HHMMSS/` (debounce `5s`, last `5` snapshots, safety `_pre_restore` snapshot).
- [x] **Input Tab, Configurable Hotkeys & Full Gamepad Navigation:** `Menu Hotkey`, `Turbo Hotkey`, `Screenshot Hotkey`, `Button Prompt Style` (`Auto` / `Nintendo` / `Xbox` / `PlayStation`), 16-button keyboard/gamepad remapping.
- [x] **`v0.6.0` Release Cycle (`db62be6` .. `a45dddd`):**
  - QoL Mod Presets (`Vanilla`, `QoL Light`, `Completionist`, `Reset Mods`) and separate `Cheats` tab (removed redundant EXP/Gil/AP multipliers; added `Rare Drop Only` in `cb65761`).
  - Modder / Debug panel (`416ea20`), polished FPS pill (`99 → 999`), centered `TURBO` indicator, transparent `F1` menu while tuning video sliders.
  - Launcher cards (`Playtime`, `Last played`, `Last backup`), `Export Saves (.tar.gz)`, `Diagnostics`, async update check (`PRISM_NO_UPDATE_CHECK=1`), gamelib staleness check (`libprism_game.so.meta`), and direct `Restart` fix (`--game <g_game_dir>`).
  - `HLE_HEAP` larger-bin fallback and milestone logging (`hle_libc.c`).

### `v0.7.0` — Released
- [x] **Launcher `Import Saves` (`.tar.gz`):** safe archive validation (rejects absolute paths and `..`), automatic `_pre_import` safety backup, integrated into the `Backups` modal (`94258c3`).
- [x] **FF V `List<int>::Add` crash fix (`ff5_list_add_unique_int`):** fixed double-dereference and metadata initialization in slow path (`d3092e0`).
- [x] **`nn::os::ConvertToTimeSpan` overflow fix:** replaced `uint64_t` multiplication with exact `__int128` `(ticks * 625) / 12` to prevent wrap-around past ~16 min system uptime (`cba6420`).
- [x] **EH infinite rethrow loop / `HLE_HEAP` OOM fix:** clear `f->site = 0` upon entering landing pad in `hle_eh.c` (`99c830d`).
- [x] **FF V `Free Command Slots` Lv.0 primary command:** expose and allow equipping current job's intrinsic `change_command_2` without permanently unlocking it on other jobs (`7640d58`).
- [x] **Dynamic enemy overlay bounds & overlap avoidance (FF I–VI):** HP/ATB bars anchored above sprites via `UnityEngine.Renderer::get_bounds_Injected` (`MeshRenderer`/`SpriteRenderer`), status/weaknesses/loot below with dynamic vertical stacking (`cc5d6cd`).
- [x] **Independent Map / Battle Turbo + Auto-Turbo Hotkey & Toast:** configurable `Auto-Turbo Hotkey`, cycling `Off → 2x → 3x → 4x → Off` per context, independent map/battle states, and `AUTO-TURBO: ON/OFF` fade toast (`7134fff`).
- [x] **Per-game post-process shader & color tuning:** `post_shader`, intensity, saturation, contrast, and gamma moved to `prism_settings_<game_id>.ini` with global fallback on first read (`81943ee`).
- [x] **Rebranding to Prism Recomp (`prism-recomp` / `prism_recomp`):** updated CMake targets, `libprism_game.so`, `PRISM_*` env vars, `prism_settings*.ini`, AppImage/desktop/CI packaging, `recomplauncher.json`, `README.md`, and `STATUS.md` (`3362136`).

### `v0.8.0` — Released
- [x] **Automatic Crash Reporter (`$PRISM_DATA/logs/crash_<game_id>_<epoch>.log`):** async-signal-safe report capturing signal, `fault_addr`, `game_id`, `build_id`, current `area_id`/`map_id`/`area_name` (`prism_crash_set_location`), lock-free `HLE_HEAP` stats (`hle_heap_stats`), guest registers, and backtrace (`main.c`, `hle_libc.c`, `ff_pr_hooks.c`).
- [x] **IL2CPP Exception Diagnostics (`hle_eh.c`):** log exception class name, UTF-16 message (`il2cpp_exc + 0x20`), and original `__cxa_throw` backtrace on uncaught `FATAL` exceptions (`dceab0a`).
- [x] **Further `ff_pr` Plugin Decoupling:** moved `bestiary_data.h`, `blue_magic_data.h`, `treasure_data.h`, and `missable_data.h` into `runtime/src/plugins/ff_pr/` (updated `tools/gen_*_data.py` output paths); split all FF I–VI hook addresses and IL2CPP field offsets out of generic `GameProfile` into `FfPrProfile` (`runtime/src/plugins/ff_pr/ff_pr_profile.{h,c}`); added `ff_pr::ui::has_battle_hooks()` so `menu.cpp` no longer reads FF-specific profile fields.
  - *Note:* `GameProfile` now holds only generic host metadata (`id`, `name`, `title_id`, `required_version`, `build_id`) and Boehm GC hook addresses. Remaining optional future step: define a generic `PrismPlugin` callback struct so `menu.cpp` doesn't call `ff_pr::ui::*` directly.
- [x] Recycle `align > 16` allocations in `HLE_HEAP` (`hle_libc.c`): added `heap_unpooled_free` best-fit free list matching `(sz, align)` on alloc/OOM-fallback and pushing unpooled blocks back on `free()`.
- [x] **Battle State & Enemy Overlay Cleanup (FF I–VI):** clear `in_battle` and enemy overlays immediately on party wipe (`g_saw_party_alive` in `ff_atb_update_gauge_hook` for FF IV–VI) or after `800 ms` without battle ticks (`g_last_battle_tick_ms` heartbeat in `menu.cpp`, covering victory/escape/Game Over across FF I–VI) (`fec521c`).
- [x] **Hide Overlays for Escaped / Removed Enemies (FF I–VI):** check semantic battle flags `BattleUnitData::<IsRemove>` (`+<IsWithdrawaled>` on FF V) and `AnimStateController::{isEscaping, isEscape}` (plus `isAnywhereEscaping`/`isMagicTrainEscaping` on FF VI) without touching renderer visibility icalls (`502c40a`, `6d3f3de`). Added heap pointer range/alignment guards in `ff_find_anim_state_ctrl()` and `ff_is_unit_removed()` to prevent battle-transition SIGSEGVs (`43c07fc`, `4c0d1b8`).
- [x] **Blue Magic / Lore Learned State Fix (FF V / VI):** fixed `ff_get_learned_blue_mask()` in `ff_pr_hooks.c` to read `OwnedCharacterData.OwnedAbilityList` (`+0x20` on FF V, `+0x10` on FF VI) → `saveData.abilityId` (`+0x20` → `+0x10`) instead of `AdditionOrderOwnedAbilityIds` / wrong offset (which stored `contentId`s colliding with Blue Magic `abilityId`s `383..412`), validated in-game on FF V (`4a53c1c`).
- [x] **FF V `Free Command Slots` Status Screen Fix:** hooked `StatusDetailsController::GetCommandInsertInfo` (`f_7102d6d5e0`) in `ff_pr_hooks.c` to return `(insert_index = 1, slot_count = 3)` for non-Mime jobs when `ff5_free_commands` is enabled, so `RemoveRange(1, 3 + Count - 4)` clears everything after Attack (including the trailing Item) before inserting all 3 custom slots from `ch + 0x70`. Fixes duplicated intrinsic commands (e.g. Mystic Knight *Encantar Arma*) and duplicated *Item* across all party jobs, validated in-game (`00fafac`, `0e19f45`). *(Note: Berserker `job_id == 11` intentionally keeps its vanilla 1-slot behavior.)*
- [x] **Pause Turbo in Menus + Persistent Map Turbo (FF I–VI):** optional `pause_turbo_in_menus` toggle in `F1 → Mods → TURBO MODE` (per-game `prism_settings_<game_id>.ini`), dropping Turbo to `1x` with a muted gray badge in map menu (`MenuManager::UpdateController`), shops (`ShopController::UpdateController`), battle command/target/magic/item selection (`BattleCommandSelectController`, `BattleTargetSelectController`, `BattleQuantityAbilityInfomationController`, `BattleItemInfomationController`), title menu (`TitleMenuCommandController`), and save/load screens (`SaveWindowManager` guarded by `IsOpen`, `LoadGameWindowController::SetActive` cleared via `MapUIManager::UpdateController`/`MenuManager`/battle start); hold `F3` to override; persist `turbo_map_on` per game (`c447f48`, `9708f82`).
- [x] **FF V Playtest Milestone:** playable through **Karnak Castle** (`4567543`, `fce3cef`).

### `v0.9.0` — Planned
- [ ] Validate `Rare Drop Only` (FF I–VI) in-game.
- [ ] Test and remove `[Experimental]` tag from `Always Steal (100%)` in FF III and FF IV.
- [ ] Optional post-game *Limit Break* (`9999 → 99999`) for FF IV–VI.

## Useful Commands
```bash
# Build host prism_recomp
cmake --build /games/crystal-recomp/crystal-recomp/build --target prism_recomp -j$(nproc)

# Headless smoke test for all 6 games
python3 /games/crystal-recomp/crystal-recomp/tools/smoke_test.py --duration 10

# Open multi-game launcher
cd /games/crystal-recomp/crystal-recomp && ./build/prism_recomp --launcher

# Run FF VI directly
cd /games/crystal-recomp/crystal-recomp && ./build/prism_recomp --game /games/crystal-recomp/games/ff6

# Run FF V directly
cd /games/crystal-recomp/crystal-recomp && PRISM_GAME_LIB=/games/crystal-recomp/crystal-recomp/games/ff5/libprism_game.so ./build/prism_recomp --game /games/crystal-recomp/games/ff5
```
