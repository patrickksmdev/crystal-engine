# Changelog

All notable changes to **Prism Recomp** are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [1.3.0] - 2027-01-01

### Added
- **FF I & FF III `Restore Spell Charges After Battle` (`FF1`, `FF3`):** added a `FF I / FF III GAMEPLAY MODS` card with `Restore Spell Charges After Battle`, recovering `+1` spell charge per magic level (`1`–`8`, up to `ConfirmedMaxMpCount`) for each party member on map return after winning a battle.
- **FF IV `Kain: Fast Jump` (`FF4`):** added a dedicated `Kain: Fast Jump` toggle in `FF IV GAMEPLAY MODS` that skips Kain's `JumpDown` (`AbilityType = 16`) air-time wait independently of `Instant Spell & Skill Cast`.
- **FF V Gameplay Mods (`FF5`):**
  - **`All Jobs Unlocked (Job Fiesta)`:** unlocks all 22 jobs (`UserDataClient::AddReleaseJob`) and enables the Job/Ability menus from the start without modifying crystal flags.
  - **`Always Control & Catch (100%)`:** guarantees Beastmaster's `!Control` (`ability_id = 28` via `FunctionGroupInfo::HitCalc` + `CommonUtility::GetRandPlus` in `ClacExecuteFF5`) and `!Catch` (`AddCalcCapture::execute` HP threshold override), while preserving boss immunities.
  - **`Always Sword Dance`:** overrides `AbilityRandomGroup::get_InvocationRate` (`grp = 39` and `57`) so Dancer's `!Dance` always performs *Sword Dance* (`ability_id = 556`), with or without dance gear.
- **FF V Area Extras Overlay (`FF5`):** added per-town and world-map Piano & Bard Song tracking (`area_extras_data.h`) with checkbox indicators in `UI OVERLAYS`.
- **FF V Spellblade Element in Attack Badges (`FF5`):** included the active Spellblade element when computing contextual `Weak` / `Resisted` / `Null` / `Absorb` badges on the `Attack` command.
- **GPS Map Bestiary Preview (`FF1`–`FF6`):** previews the cursor-selected area's Bestiary progress (and FF5 Area Extras) while navigating the GPS Map Selection menu.
- **FF VI `Setzer: No Joker's Death` (`FF6`):** hooks `SlotInfomationData::GetHitAbility` to replace `7-7-BAR` (`PlayerJokerDeathAbilityId = 215` party wipe) with *Airship* (*Dive Bomb*).

### Fixed
- **World Map Tilemap Flicker (`FF1`–`FF6`, `runtime/src/nnsdk/nvn/executor.cpp`):** extended `BufferCache::get()` full-byte hashing (`full_hash`) from `256 KB` to `4 MB`. Larger Mode 7 / world-map `MapLayerMesh` buffers previously fell back to `range_hash` (sampling only 64 bytes per 2 KB), so partial tilemap updates (e.g., FF5's Lonka Ruins rising cutscene) could miss the sampled windows and cycle through stale arena snapshots until scrolling forced a rewrite.
- **Missing `.eh_frame` Landing-Pad Labels (`tools/gen.py`, `tools/eh_instrument.py`):** emitted `L_<addr>:;` labels for all resolved LSDA landing pads in `gen.py` and added `--fix-missing-lps` to `eh_instrument.py` to upgrade already-generated `main_*.c` chunks across FF1–FF6 (`12,740` functions / `163,863` call sites). Previously, landing pads with no direct branch target—including `il2cpp::vm::Runtime::Invoke`—were silently skipped during EH instrumentation, turning transient Unity/IL2CPP C# exceptions (such as `FieldSpriteEntity::UpdateEntity` in FF6's Opera House) into fatal `uncaught guest C++ exception` aborts.
- **HLE Event/Semaphore Reuse & File Handle Thread Safety (`hle_nn_os.c`, `hle_nn_fs.c`, `hle_unity.c`):** fixed guest event/semaphore slot reuse and guarded file handle access across threads.

## [1.2.0] - 2026-12-30

### Added
- **FF IV Gameplay Mods (`FF4`):** added a dedicated `FF IV GAMEPLAY MODS` card with:
  - **`Edward: No Auto-Hide`:** hooks `HideDyingConditionFunction::Update` so Edward no longer auto-hides at low HP while manual `Hide` still works.
  - **`Edward: Sing 100%`:** removes the 25% dud song from `AbilityRandomGroup` (`grp=1, ab=220`) and raises song accuracy (`ab=77, 78, 79, 82`) to `100%`.
  - **`Cecil DK: Darkness No HP Cost`:** hooks `BattleFunction44::UpdateParameter` to run `BattleBasicFunction::UpdateParameter` for enemy damage while skipping the self-HP sacrifice.
  - **`Tellah: Recall No-Fail`:** removes the 20% `RecallFailure` roll (`grp=2, ab=230`) so `Recall` always casts a spell.
  - **`Rosa: Pray 100%`:** removes the 50% failure roll (`grp=4, ab=222`) so `Pray` always heals the party.
  - **`Instant Spell & Skill Cast`:** zeroes `BattleProgressATB::ChantingInfo.time` for party actions (preserving enemy cast times and Kain's `JumpDown` air-time).
- **FF V Job Mastered Notification (`FF5`):** added `Job Mastered Notification` in `UI OVERLAYS`, comparing pre- and post-battle job mastery via `JobInfomationProvider::IsJobMaster` (excluding Freelancer) and displaying a `JOB MASTERED: <Character> (<Job>)` toast on map return.
- **FF VI Esper QoL (`FF6`):**
  - **`Unlimited Esper Summons`:** hooks `BattleStatusControlInfo::IsUsedMagicStoneAbilityInBattle` so Espers can be summoned more than once per battle.
  - **`Esper Mastered Notification` (`UI OVERLAYS`):** compares each character's equipped Esper mastery before and after battle (`MagicStoneProvider::IsMasterLearnableAbility`) and displays a post-battle toast (`ESPER MASTERED: <Character> (<Esper>)`) on map return when all spells on the equipped Esper are learned.
  - **`Retroactive Esper Bonus` (`Off` / `From Lv 10` / `15` / `20` / `25`):** virtually applies the equipped Esper's `Str`/`Spd`/`Sta`/`Mag` bonus from the selected starting level onward via `PlayerCharacterParameter::Confirmed*` without modifying `saveData`. Uses `max(0, (lv - start_lv) * bval - (addtionalPower + addtionalVitality + addtionalAgility + addtionalMagic))` so real level-up bonuses are always preserved and never double-stacked (if real gains already meet or exceed the floor, nothing is added or subtracted; HP%/MP% Esper gains are intentionally excluded from the raw budget due to their different scale).
- **Architecture & Data Integrity Tests (`tests/`):** added a stdlib `unittest` suite (`python3 -m unittest discover -s tests`) verifying generated header invariants (`ff6_rage_info.h`, `ff6_rage_parties.h`, `blue_magic_data.h`, `missable_monsters.h`), `menu.h` / host include boundaries, `ff_pr_ui.cpp` INI key round-trip symmetry, `tools/gen_*.py` compilation, and `ff_pr_internal.h` helper behavior; wired into `.github/workflows/release.yml` before building the release AppImage.
- **Persistent Exception Details in Crash Reports (`main.c` / `hle_eh.c` / `rt.h`):** included `fatal:` reason, IL2CPP `exception:` class/message, and `original_throw_backtrace:` (captured before `finally` landing pads re-throw) directly inside `$PRISM_DATA/logs/crash_<game>_<epoch>.log` so diagnostics survive `session.log` overwrites.

### Changed
- **Host / Plugin Decoupling (`menu.h` / `PrismPlugin`):** moved FF I–VI specific setting getters, status icon enums, and overlay snapshot structs (`PrismEnemyAtbEntry`, `PrismTreasureSnapshot`, `PrismBestiarySnapshot`, `PrismRageSnapshot`) out of generic `runtime/src/nnsdk/nvn/menu.h` into `runtime/src/plugins/ff_pr/ff_pr_api.h`, and replaced the direct `prism_enemy_atb_clear()` call in `menu.cpp` with `PrismPlugin::on_battle_timeout`.
- **Optional Built-In Plugin Build Flag (`CMakeLists.txt`):** added `PRISM_ENABLE_PLUGIN_FF_PR` (default `ON`) to control compilation of `runtime/src/plugins/ff_pr/`.
- **FF PR Hook Helpers & Initial Split (`ff_pr_internal.h` / `ff_pr_hooks_ff5.c`):** added shared `FfPrGame` enum, `ff_pr_is_game()`, guest pointer validation helpers, and `FF_PR_CACHE_ORIG` / `FF_PR_CACHE_ADDR` macros in `runtime/src/plugins/ff_pr/ff_pr_internal.h`, replaced literal `strcmp(g_game_profile->id, "ffX")` checks in `ff_pr_hooks.c`, cached previously uncached `dlsym` lookups, and extracted the FF V gameplay hooks into `runtime/src/plugins/ff_pr/ff_pr_hooks_ff5.c`.

### Fixed
- **Auto-Turbo Pause in Additional Menus & Prompts (`FF1`–`FF6`):** hooked `PartySettingManager::UpdateController`, `GpsMenuUIManager::UpdateController`, `ExpandMinimapUIManager::UpdateController`, `TitleWindowController::Update`, `FieldHelpController::UpdateController`, `MessageSelectWindowManager::UpdateController`, `MessageChoiceWindowManager::UpdateController`, and `SelectFieldContentControllerBase::UpdateStateMachine` so `Pause Turbo in Menus` also pauses Turbo in party selection, GPS map, expanded minimap, Press Any Button, field pause, Yes/No / multi-choice dialogues, and NPC item-selection prompts (while keeping normal dialogue text accelerated).
- **Field Overlays in Menus & Title Screen (`FF1`–`FF6`):** cleared Bestiary/Treasure/Veldt snapshots on the Title Screen (`TitleWindowController::Update` / `TitleMenuCommandController::UpdateController`) and suppressed the field overlay while any in-game menu is open.
- **Post-Battle Bestiary Overlay Refresh (`FF1`–`FF6`):** flagged `ff_bestiary_refresh(..., 1)` on battle end (`StartWinResult`, `BattleProgressATB::Clear`, `BattleProgressTurn::Clear`) and consumed it on return to the map in `MapUIManager::UpdateController` so newly registered monsters update immediately without changing areas.
- **Guest Thread Slot Exhaustion (`hle_nn_os.c`):** recycled exited/destroyed `GuestThread` slots in `nn::os::CreateThread` (reaping finished host pthreads via `pthread_join`, reusing host-allocated guest stacks, clearing `gt->cpu` atomically on thread exit, and moving worker TLS slots past `TLS_BASE + 0x10000` with zero-init on reuse), fixing `FATAL: too many guest threads` aborts during long sessions once cumulative thread creations hit `256`.
- **AppImage Desktop Packaging (`tools/linux/`):** added a `256x256` PNG icon and AppStream metadata for cleaner Linux desktop integration.

## [1.1.0] - 2026-12-30

### Added
- **Gau / Veldt Overlays & QoL (`FF6`):**
  - **Unlearned Rage Indicator & Veldt Counter:** displays an emerald square on Veldt enemies whose Rage Gau has not learned yet (`saveData.skillLevel > 0`, restricted to `BeastFieldEncount::IsBeastField()`) and shows `VELDT` + `Rages: X/Y (252)` synchronized with unlocked formations from `BeastFieldEncount.openGroupList` (generated via `tools/gen_ff6_rage_parties.py` → `ff6_rage_parties.h`).
  - **Rage Preview Tooltip & Elemental Badges:** compact battle card showing action probabilities, innate statuses (`Protect`, `Shell`, `Haste`, `Reflect`, `Float`, etc.), and elemental profile (`Weak`/`Resist`/`Immune`/`Absorb`) generated via `tools/gen_ff6_rage_info.py` → `ff6_rage_info.h`, while feeding `action_attr_mask` into the existing enemy elemental badge pipeline.
  - **`GAU / VELDT MODS` card:** dedicated UI group with `Skip Completed Veldt Packs` (skips completed groups and rerolls incomplete formations within a pack via `CreateLotteryMonsterParty`), `Learn All Rages While Gau Is Away` (tracks encountered Veldt enemies between `RemoveGauInBattle` and `JoinGauInBattle`), and `Instant Gau Return (Full ATB)` (fills the returning enemy Gau's ATB after `ChangeEnemyPartyGau`).
- **Sabin Instant Blitz (`FF6`):** added `Instant Blitz (Sabin)` toggle hooking `KeyInput.BattleInfomationController::SpecialAbilityInputUpdate` so pressing Confirm once after choosing a Blitz satisfies the final input step immediately.
- **Cyan Instant Bushido (`FF6`):** added `Instant Bushido (Cyan)` toggle clearing `BattleProgressATB.ChantingInfo.time` for `AbilityType.Hissatsu (601)` abilities so techniques execute without waiting.
- **Celes Runic Icon & Mods (`FF6`):**
  - **Runic Active Indicator:** dynamic violet shield-and-blade icon floating above the sprite of any ally with `ConditionType.MagicSealSword (612)` (independent of party order or custom name).
  - **`CELES / RUNIC MODS` card:** `Runic Ignores Ally Spells` (`MagicSealSwordConditionFunction::ForciblyTarget`), `Keep Runic When Acting` (`MagicSealSwordConditionFunction::Remove` + `InterruptAddCondition`, still expiring after absorbing a spell, on KO, or at battle end), and `Runic Without Sword` (`CommandUtility::IsAvailable` for command ID `16`).

### Fixed
- **Missing Missable Areas (`FF5` / `FF6`):** added missing permanently missable areas (including FF6 Phantom Train `22`, Dreamscape `19`/`23`/`51`/`52`, Imperial Palace `41`, Crumbling House `49`, Burning Home `56`, Imperial Observation Post `62`; and FF5 Fire-Powered Ship `26`, Big Bridge `54`, Xezat's Fleet `56`, Barrier Tower `57`, Fork Tower `66`/`67`/`68`, Forest of Moore `79`/`86`) and regenerated `missable_monsters.h` (`FF5`: 38 → 57, `FF6`: 24 → 39).

## [1.0.1] - 2026-12-29

### Fixed
- **Lingering Battle SEs in Turbo Mode (`FF1`–`FF6`):** tracked SE serials started via `AudioManager::PlaySe` during battle and faded them out (`0.08s`) on `BattleController::StartWinResult` (with `BattleProgressATB::Clear` / `BattleProgressTurn::Clear` fallback for escapes and no-result battles) when Turbo was used, preventing long skill/boss-death effects from bleeding past the battle fanfare or stacking across consecutive fights.
- **Battle Victory Menu Turbo Pause (`FF1`–`FF6`):** hooked `ResultUIManager::UpdateController` (guarded by post-`StartWinResult` state) to keep Turbo paused at `1x` during the victory screen when `Pause Turbo in Menus` is enabled, even after the 800 ms `in_battle` watchdog flips `false`.
- **In-Game Battle Pause Overlays & Turbo (`FF1`–`FF6`):** hooked `BattlePauseController::UpdateSelect` (`isActivePauseMenu @ 0x71`) to immediately hide enemy and map/bestiary overlays and keep Turbo paused while the battle pause screen is open.
- **Map/Bestiary Overlay on Victory Screen (`FF1`–`FF6`):** suppressed the map/treasure/bestiary overlay while the battle menu or result screen heartbeat is active so it only appears after returning to the map.
- **Battle-to-Title Teardown Crash (`FF1`–`FF6`):** guarded `EntityMeshRenderer::get_material()` (per-game `meshRenderer` offset: `0x30` FF1–FF4, `0x40` FF5, `0x38` FF6) and `EffectReaction::End()` against destroyed native Unity `Renderer` / `EntityMeshRenderer` objects (`m_CachedPtr == 0`), fixing uncaught `NullReferenceException` crashes (`get_material` / `StopDamageColorShader(null)`) when returning to the title screen mid-animation.

## [1.0.0] - 2026-12-29

### Added
- **Contextual Attack Weapon Badges (`FF1`–`FF6`):** extended the `Weak` / `Resisted` / `Null` / `Absorb` overlay pipeline to equipped weapon elements (including dual-wield in `FF5`/`FF6`) when hovering or selecting the `Attack` command (`BattleCommandSelectController::UpdateController` reading `contentList[selectCursor.Index].TargetCommand`, with flicker-free `NormalInit` sync).
- **Contextual Battle Item Badges (`FF1`–`FF6`):** extended the `Weak` / `Resisted` / `Null` / `Absorb` overlay pipeline to battle items (including spell-casting weapons used as items and equipped weapons via `SetEquipDescription` / `equipList`) by hooking `BattleItemInfomationController::SetDescription`, `SetEquipDescription`, `SetDescriptionMessage`, and `Reset`, covering elemental items/weapons, HP-healing/Revive items vs. Undead, and status-inflicting items via `FunctionGroup`.
- **Visual Presets (`F1 → Video`):** added a `Visual Preset` selector (`Custom`, `Original`, `Crisp`, `Vibrant`, `Warm CRT`, `Handheld`) above the post-process shader and color tuning sliders; manually adjusting any slider switches the label back to `Custom`.

### Changed
- **`Rare Encounters` UI (`FF5`):** simplified to an `On / Off` toggle (`Rare Encounters Only`) in `FF5`, since all `256 / 256` `monster_set` tables share fixed `350 / 350 / 230 / 70` weights with a single `7%` rare slot.
- **`Always Steal (100%)` (`FF4`):** removed the `[Experimental]` tag (verified against `Il2CppDumper` with the same `StealItem` / `HitCalc` / `IsMiss` path as `FF5`; remains `[Experimental]` in `FF3` pending Thief job unlock).
- **Upgrade Note (from `v0.6.0` / Crystal Engine):** environment variable and default paths were renamed from `CRYSTAL_DATA` / `~/.config/crystal-engine/data_dir.txt` / `~/.local/share/crystal-engine` to `PRISM_DATA` / `~/.config/prism-recomp/data_dir.txt` / `~/.local/share/prism-recomp`.

### Fixed
- **Per-Game Element Icon Mapping (`FF1`–`FF6`):** replaced the shared non-FF6 `attribute_id` table in `ff_pr_ui.cpp` with exact per-game mappings verified against each game's `ability.csv` and message bundle (e.g., `FF3` `6=Holy`, `5=Wind`; `FF4` `5=Holy`, `7=Earth`; `FF5` `5=Water`, `7=Holy`, `8=Wind`; `FF2` `4=Poison`; `FF1` `9=Holy`).
- **Battle Item Weapon Badges (`FF1`–`FF6`):** only show elemental badges for weapons in the battle Item menu when `trigger_ability_id > 0` (prevents non-usable swords like *Wightslayer* from displaying offensive badges).
- **`Always Steal` (`ff_steal_item_hook`, `FF3`–`FF5`):** removed the legacy `x1 <= 1` check that could read leftover garbage on 0-arg instance `StealItem()` calls instead of using `!g_steal_missed`.

### Removed
- **Legacy Rebrand Files:** removed unused `echo-recomp` / `crystal-engine` assets from `tools/linux/` (`crystal-engine.png`, `echo-recomp.appdata.xml`, `echo-recomp.desktop`, `echo-recomp.png`, `echo-recomp.svg`) and the obsolete Tkinter `tools/builder_gui.py` (superseded by `prism_recomp --launcher`).

### Known Limitations
- `Always Steal (100%)` in `FF3` remains `[Experimental]` pending Thief job unlock.
- `Free Command Slots` in `FF5` remains `(Experimental)` pending late-game job/Mime validation.
- `Missable Enemy Indicator` (`!`) is implemented and awaiting an encounter with a missable Bestiary enemy in `FF2`–`FF6`.
- Intermittent `KeyNotFoundException` (`SubSceneManagerMainGame$$CheckStateProcess`) remains under monitoring via the Crash Reporter.

## [0.9.0] - 2026-12-28

### Added
- **FF VI `Shadow Never Leaves` (`F1 → Mods`):** new `FF VI GAMEPLAY MODS` card hooking `IsShadowCanSecede()` to prevent Shadow from randomly leaving after battles while keeping scripted story exits intact.
- **Icon Legend Popup (`F1 → Mods`):** compact modal listing all debuff/buff status icons, elemental icons, and `Weak` / `Resisted` / `Null` / `Absorb` badge styles using the live vector renderers.
- **Missable Enemy Badge (FF II–VI):** dedicated `Show Missable Enemy Indicator` toggle in `F1 → Mods` (enabled automatically by `Completionist`), drawing an amber `!` warning triangle next to the enemy HP/ATB bar for missable Bestiary enemies and hiding it once registered (auto-generated by `tools/gen_missable_monsters.py`).
- **Always Run (`F1 → Cheats`, FF I–VI):** optional per-game toggle hooking `BattleFucntion16*::GetIsEscape` to pass `randValue = 9999` so escape rolls succeed in runnable battles while keeping unrunnable boss/scripted flags intact.
- **Battle Start (`F1 → Cheats`, FF I–VI):** per-game selector (`Normal` / `No Ambush` / `Preemptive`) hooking `BattlePopPlug::Calculation` (`No Ambush` downgrades enemy Back Attack `2`, Ambush `3`, and Pincer `4` to `Normal` `0`; `Preemptive` forces first strike `1`).
- **Rare Drops (`F1 → Cheats`, FF I–VI):** upgraded `Rare Drop Only` to a 3-mode selector (`Off` / `Rare Pool` / `Rarest Only`); `Rare Pool` cycles round-robin across the top 2 distinct non-empty drop slots.
- **Rare Encounters (`F1 → Cheats`, FF I–VI):** per-game selector (`Off` / `Rare Pool` / `Rarest Only`) backed by the active area's `monster_set` dictionary (`Rare Pool` cycles round-robin across the rarest tier(s) `<= 10%`; `Rarest Only` locks the lowest-weight slot; Veldt unaffected).
- **Compiler Cache Auto-Detection (Launcher):** automatically wraps gamelib compilation with `ccache` or `sccache` when available on `PATH` (no behavior change when absent).

### Changed
- **On-Screen Keyboard (`swkbd`) Polish:** fixed clipped title padding, centered uniform-width QWERTY keycaps, vertically centered display input with length counter, wider `SPACE`, gold `SHIFT ON` highlight, subtle red `CLEAR`, warm gold focus highlight, and gamepad/keyboard footer hint.
- **Status Icons (`Confuse` / `Berserk` / `Old` / `Zombie`):** replaced `Confuse` with a crisp `?` and `Berserk` with crossed swords, and added dedicated cane (`Old`) and skull (`Zombie`) icons.
- **Host/Plugin Decoupling (`PrismPlugin`):** replaced direct `ff_pr::ui::*` calls in `menu.cpp` with the generic `PrismPlugin` callback table (`runtime/src/prism_plugin.h`), removing all `ff_pr` references from `menu.cpp`.

### Fixed
- **FF VI `IsForcedExitEffect` Null-Guard (`runtime/src/plugins/ff_pr/ff_pr_hooks.c`):** guarded `SerialBattleUtility::IsForcedExitEffect()` against `NullReferenceException` when async battle-start condition effects (e.g., Haste accessory via `StartConditionEffect`) execute before `EffectEntityController.effectAssetLoader` or `battleActData` is initialized.
- **EH Stale `_eh.site` Across `try/finally` (`tools/eh_instrument.py`):** cleared `_eh.site = 0;` immediately after each instrumented call returns normally (and added `--fix-stale-site` to upgrade already-generated `main_*.c` files without re-lifting). Previously, a later exception thrown outside a `try` block could be hijacked into a stale `finally` landing pad — e.g., double-exiting `Monitor.Exit` inside `UnitySynchronizationContext::Exec` and throwing `SynchronizationLockException`.
- **Bestiary Tracker (Story-Phase Dungeons):** split dungeon areas with disjoint encounter groups (e.g., FF VI *Cave to South Figaro* `Map 333` vs. `448–454` vs. `630`, *Narshe*, FF V *Rift*) into per-`map_id` entries so counters reflect the active story phase (`3/3` instead of `6/10`).
- **Status Icon Mapping (`ConditionType`):** hid redundant `Dying` (`4`, Near Fatal) status dot (HP bar already turns red), added missing `Slow` (`16`), `Stop` (`17`), and `Kappa / Imp` (`601`), and fixed swapped `Mini` (`401`) / `Toad` (`402`) IDs.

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
