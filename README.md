<p align="center">
  <img src="tools/linux/crystal-engine.svg" alt="Crystal Engine Logo" width="128" />
</p>

<h1 align="center">Crystal Engine</h1>

<p align="center">
  Unified static recompilation engine and toolchain (<strong>AArch64 → C → x86-64 Linux</strong>) for Nintendo Switch games built on <strong>Unity 2020.3.37f1 IL2CPP + Nintendo SDK 14.3.0 + NVN 55.15</strong>, currently targeting the <strong>Final Fantasy I–VI Pixel Remaster</strong> collection.
</p>

<p align="center">
  <a href="https://recomplauncher.com/">
    <picture>
      <source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg">
      <img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48">
    </picture>
  </a>
</p>

> **Legal Notice:** This repository contains **no game code, keys, ROMs, or assets**. You must supply your own legally extracted `exefs/` and `romfs/` directories outside the repository.
>
> **AI Notice:** Parts of this project (code, debugging, tooling, and documentation) were developed with the assistance of AI tools.

## Features

- **Unified multi-game architecture:** One host binary (`crystal_engine`) loads any per-game recompiled library (`libcrystal_game.so`) dynamically via `dlopen`.
- **Automatic `build_id` profiling:** [`runtime/src/game_profile.c`](runtime/src/game_profile.c) automatically identifies each game from its `main` NSO header and activates per-build hooks (such as multi-threaded Boehm GC stack/register marking).
- **Built-in multi-game Launcher (`--launcher`):** Dear ImGui + Vulkan launcher displaying live status for all 6 games (`READY`, `LIFTED`, `DUMPED`, `MISSING`), configurable `Games Directory` and `Data Directory`, and a one-click background build pipeline (`gen.py` → 2-pass `fix_jumptables.py` → `eh_instrument.py` → parallel `clang` link).
- **NVN-over-Vulkan renderer:** Powered by the Eden shader recompiler, dynamic `vkCmdSetDepthBias` (`nvnCommandBufferSetPolygonOffsetClamp`), FSR 1 RCAS sharpening, and native **60 FPS** presentation.
- **Unity IL2CPP & C++ Exceptions:** Full Itanium C++ ABI exception unwinder based on `.eh_frame` + `.gcc_except_table` (LSDA) with trampoline landing-pad resolution, plus HLE implementations for `nn::pl` shared fonts, `nn::swkbd`, `nn::hid` controller events, `nn::os` threads/semaphores, and `nn::mem::StandardAllocator`.
- **Per-game isolated saves:** Saves are stored in `$CRYSTAL_DATA/saves/<game_id>/` so games sharing identical hashed save filenames never overwrite each other.
- **In-game settings overlay (`F1`):** Clean Dear ImGui sidebar with **Video**, **Audio**, and **Mods** tabs. Video/Audio/global Turbo settings are saved to `$CRYSTAL_DATA/crystal_settings.ini`, while per-game mod settings are isolated in `$CRYSTAL_DATA/crystal_settings_<game_id>.ini`.
- **Optional opt-in mods & battle QoL (`F1 → Mods`):** Turbo + Auto-Turbo in Battle, Skip Intro Logos, EXP/Gil/ABP multipliers (`0x`–`8x`), Always Drop (100%) / Always Steal (100%), Enemy HP/ATB bars, Weaknesses, localized Drop/Steal items with exact global drop %, Require Libra (Scan) + Bestiary reveal, Blue Magic (FF5) / Lore (FF6) learned/unlearned diamond indicator, and FF5 job/command mods.
- **LayeredFS mods:** Place mods under `$CRYSTAL_DATA/mods/<mod_name>/romfs/`.

## Game Compatibility & Required Updates

> **Important:** Match the exact update version (`build_id`) below for each game so all runtime hooks and mod profiles activate properly.

See [STATUS.md](STATUS.md) for detailed bring-up logs and milestones.

| Game | Title ID | Required Version / Update | Build ID (`main`) | Status |
| --- | --- | --- | --- | --- |
| Final Fantasy I | `01000EA014150000` | `1.2.0` (`v196608`) | `6b0bd4f481c4114952b2702defc18bcd` | Running in-game |
| Final Fantasy II | `01006B7014156000` | `1.2.0` (`v196608`) | `c3e3f12d5c46367da151be3710fe2b84` | Running in-game |
| Final Fantasy III | `01002E2014158000` | `1.2.0` (`v196608`) | `a2fd98846a80b5918dab52822ad807ae` | Running in-game (`swkbd` OK) |
| Final Fantasy IV | `01004B301415A000` | `1.2.0` (`v262144`) | `820f132913929855e52b88c24d6aef22` | Playable (Baron Castle) |
| Final Fantasy V | `0100AA201415C000` | `1.2.0` (`v327680`) | `398e519cea82a9bd850888b1b04fccbc` | Playable (Wind Crystal / Jobs) |
| Final Fantasy VI | `0100AA001415E000` | `1.2.1` (`v393216`) | `e77331aa7883b5886f853491d38d61ef` | Playable (Narshe / World Map) |

## Requirements (Linux x86-64)

- **CMake** >= 3.22
- **Clang** (recommended) or GCC (C11 / C++20)
- **Python 3.10+** with `capstone` and `unicorn` (e.g. in `../.venv`)
- **SDL2**, **Vulkan** (`vulkan-icd-loader` / SDK), **FFmpeg** (`libavcodec`, `libavutil`, `libswscale`), **zlib**, **libopus**
- **Third-party deps** in `third_party/` (Eden shader recompiler, `fmt`, `sirit`, `SPIRV-Headers`, `opus`, `boost`, and Dear ImGui `v1.91.9`)

## Building the Host Engine

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target crystal_engine -j$(nproc)
```

## Directory Layout

Place your extracted game dumps outside the repo (default: `../games/`):

```text
../games/
├── ff1/  (exefs/, romfs/)
├── ff2/  (exefs/, romfs/)
├── ff3/  (exefs/, romfs/)
├── ff4/  (exefs/, romfs/)
├── ff5/  (exefs/, romfs/)
└── ff6/  (exefs/, romfs/)
```

Generated C sources and compiled game libraries live under `games/<id>/` (gitignored):

```text
games/<id>/
├── generated/            # Lifted C chunks, *_table.c, main_eh.c
├── obj/                  # Intermediate object files
└── libcrystal_game.so    # Dynamically loaded by crystal_engine
```

## Usage

### Multi-Game Launcher

```bash
./build/crystal_engine --launcher
```

From the launcher you can:
1. Set your **Games Directory** (where `ff1/`–`ff6/` live) and **Data Directory (`CRYSTAL_DATA`)** for saves, shader caches, settings, and mods.
2. Select any dumped game and click **COMPILE** / **REBUILD** to lift and build its `libcrystal_game.so`.
3. Click **PLAY** to launch the selected game.

### Direct Launch (CLI)

```bash
CRYSTAL_GAME_LIB=./games/ff6/libcrystal_game.so \
  ./build/crystal_engine --game ../games/ff6
```

### Environment Variables

| Variable | Description |
| --- | --- |
| `CRYSTAL_DATA` | Writable directory for saves, settings, shader cache, and mods (also configurable in `~/.config/crystal-engine/data_dir.txt` or via Launcher). |
| `CRYSTAL_GAME_LIB` | Path to the game's `libcrystal_game.so`. |
| `CRYSTAL_GAMES_DIR` | Default root directory scanned by the launcher for `ff1/`–`ff6/`. |
| `CRYSTAL_KBD` | Optional override text for `nn::swkbd::ShowKeyboard` (defaults to the game's initial UTF-16 text or `"Terra"`). |

## Controls

- **Gamepad:** SDL2 GameController (tested with Nintendo Switch Pro Controller)
- **`F1` / `Back+Start`:** Toggle settings overlay
- **`F11` / `Alt+Enter`:** Toggle borderless fullscreen
- **`Esc`:** Close settings overlay

## Credits & References

- Derived from **EchoRecomp**
- Informed by **nxnative**, **nxrecomp**, **Switch2RECOMP**, and the **Eden** shader recompiler
- UI built with **Dear ImGui**

## License

See [LICENSE](LICENSE).
