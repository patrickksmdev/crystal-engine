# Changelog

All notable changes to **Prism Recomp** are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added
- **Rare Encounters Only (`F1 → Cheats`, FF I–VI):** optional per-game toggle that selects the lowest-weight valid slot from the active area's `monster_set` dictionary (falls back to vanilla roll if unavailable; Veldt unaffected).
- **Compiler Cache Auto-Detection (Launcher):** automatically wraps gamelib compilation with `ccache` or `sccache` when available on `PATH` (no behavior change when absent).

### Changed
- **Host/Plugin Decoupling (`PrismPlugin`):** replaced direct `ff_pr::ui::*` calls in `menu.cpp` with the generic `PrismPlugin` callback table (`runtime/src/prism_plugin.h`), removing all `ff_pr` references from `menu.cpp`.

## [0.8.0] - 2026-12-28

### Added
- **Crash Reporter:** automatic async-signal-safe crash logs in `$PRISM_DATA/logs/` with signal, build ID, area/map, heap stats, registers, and backtrace.
- **IL2CPP Exception Diagnostics:** log exception class, message, and original throw backtrace on fatal uncaught exceptions.
- **Contextual Battle Badges (FF I–VI):** `Weak`, `Resisted`, `Null`, and `Absorb` badges with element/shield icons, `Cure` vs. Undead detection, and status-resistance `Null` checks.
- **Pause Turbo in Menus:** optional toggle in `F1 → Mods → TURBO MODE` dropping Turbo to `1x` in menus, shops, battle selectors, and save/load screens (`F3` overrides).
- **Persistent Map Turbo:** saved per game in `prism_settings_<game_id>.ini`.
- **Native Stolen Tracking (FF III–VI):** `Steal / Drop` overlay reads native stolen state to mark already-stolen enemies.

### Changed
- **`ff_pr` Plugin Decoupling:** moved FF I–VI data headers, hook addresses, and IL2CPP offsets out of generic host code into `runtime/src/plugins/ff_pr/`.
- **Launcher:** renamed `LIFTED` status badge to `UNBUILT`.
- **FF V Playtest:** verified playable through **Karnak Castle**.

### Fixed
- **`HLE_HEAP`:** recycle `align > 16` allocations via best-fit unpooled free list.
- **Battle Overlay Cleanup (FF I–VI):** clear battle state and enemy overlays immediately on party wipe or stale battle tick.
- **Escaped / Removed Enemies (FF I–VI):** hide overlays for fled/removed units and guard entity pointer scans against battle-transition crashes.
- **Blue Magic / Lore (FF V–VI):** fixed learned/unlearned detection using the correct character ability list.
- **FF V `Free Command Slots` Status Screen:** fixed duplicated intrinsic commands and duplicated *Item* on non-Mime jobs.
- **FF V Live Passive Refresh:** defer refresh until field/battle runtime state is ready.

## [0.7.0] - 2026-12-27

### Added
- **Launcher `Import Saves` (`.tar.gz`):** archive validation with automatic `_pre_import` safety backup.
- **Dynamic Enemy Overlay Bounds (FF I–VI):** anchor HP/ATB bars above sprites via renderer bounds with dynamic vertical stacking below.
- **Independent Map / Battle Turbo:** configurable `Auto-Turbo Hotkey`, per-context `Off → 2x → 3x → 4x` cycling, and fade toast.
- **Per-Game Shader & Color Tuning:** moved shader/color settings to `prism_settings_<game_id>.ini` with global fallback.

### Changed
- **Rebrand to Prism Recomp:** renamed targets, `libprism_game.so`, `PRISM_*` env vars, settings files, packaging, and docs.

### Fixed
- **FF V `List<int>::Add` Crash:** fixed double-dereference and metadata initialization in slow path.
- **`ConvertToTimeSpan` Overflow:** fixed wrap-around past ~16 min uptime using 128-bit arithmetic.
- **EH Rethrow Loop / Heap OOM:** cleared landing-pad site tracking on entry.
- **FF V `Free Command Slots` Lv.0:** exposed current job's primary command without permanently unlocking it on other jobs.

## [0.6.0] - 2026-12-26

### Added
- **QoL Mod Presets:** `Vanilla`, `QoL Light`, `Completionist`, and `Reset Game Mods`.
- **Cheats Tab:** added `Rare Drop Only` (FF I–VI) and removed redundant EXP/Gil/AP multipliers (native in Pixel Remaster).
- **Modder / Debug Panel:** area/map IDs, on-screen monster IDs, and FPS / frame-time.
- **Native Clean Screenshots (`F12` + Gamepad Hotkey):** post-shader 24-bit `.bmp` in `$PRISM_DATA/screenshots/<game_id>/` (8-bit and 10-bit swapchains).
- **Color Tuning:** `Saturation`, `Contrast`, and `Gamma` sliders with `Reset Color` and transparent `F1` menu while tuning.
- **Launcher:** playtime / last-played / last-backup metadata, `Export Saves (.tar.gz)`, `Export Diagnostics`, async update check, and gamelib staleness detection.
- **HUD Polish:** FPS pill raised to `999` (top-right) and centered `TURBO` indicator.

### Fixed
- **Direct `Restart`:** relaunches with `--game` and flushes playtime instead of returning to the Launcher.
- **FF V Live Blue Magic / Passive Refresh:** validated live character list and removed existing passives before re-adding.
- **`HLE_HEAP`:** reuse larger free bins before OOM and log heap growth milestones.

## [0.5.0] - Early Foundation (v0.1.0 – v0.5.0)

### Added
- **Decoupled Host Runtime:** derived from `EchoRecomp` with per-`build_id` `GameProfile` registry and Boehm GC hooks for FF I–VI.
- **All 6 Games Running In-Game:** headless smoke test passing `6/6` (`FF1`–`FF6`).
- **Multi-Game Launcher (`--launcher`):** status detection, background build pipeline, and rotating save backups with restore modal.
- **`F1` Overlay Menu & Input:** 5 tabs (`Video | Audio | Input | Mods | Cheats`), configurable hotkeys, button prompt icons, gamepad navigation, and rumble.
- **LayeredFS Mod Manager:** per-game mods, load order, `CONFLICT` detection, file hit counts, and path traversal protection.
- **FF I–VI Overlays & QoL Mods:** HP/ATB bars, weaknesses, status icons, `Steal / Drop` overlay, `Always Drop/Steal`, `Require Libra` / `Reveal Bestiary`, area chest/bestiary counters, `! MISSABLE` badges, Blue Magic / Lore indicator, Encounter Rate control, `Skip Intro Logos`, and FF V job mods.
- **Vulkan Post-Processing & Distribution:** `Off`, `Sharp Bilinear`, `CRT Scanlines`, `Warm LCD` shaders; AppImage / CI pipeline.

### Fixed
- **Unity 2020.3.37f1 / SDK 14.3.0 / NVN 55.15 Compatibility:** `StandardAllocator`, 2-pass jump tables, Itanium C++ exceptions, `2.5 GB` `HLE_HEAP` free-list, multi-threaded Boehm GC marking, 64/128-bit exclusives, isolated per-game saves, `nn::swkbd`, door z-fighting, and tilemap buffer cache flicker.
