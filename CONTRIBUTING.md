# Contributing to Prism Recomp

Thanks for your interest in contributing!

## Before You Start
- **No game assets:** Never attach, commit, or share `.xci`, `.nsp`, `exefs/`, `romfs/`, `prod.keys`, or extracted assets in issues or pull requests.
- **Setup & building:** See [README.md](README.md).
- **Architecture & coding rules:** See [AGENTS.md](AGENTS.md) (plugin boundaries, pointer safety, save isolation, and documentation workflow).

## Reporting Bugs
Please open an issue with:
- Game title, update version, and `main` `build_id`.
- Steps to reproduce.
- If it crashed, attach the matching log from `$PRISM_DATA/logs/crash_<game_id>_<epoch>.log` (or the output of **Export Diagnostics** from the Launcher).

## Pull Requests
1. Keep changes focused and follow the existing style (English for code comments, docs, and commit messages).
2. Rebuild `prism_recomp` and run `python3 tools/smoke_test.py --duration 10` when touching `runtime/` or `tools/`.
3. Clearly state in the PR which games were tested **in-game** vs. only compiled or smoke-tested.
4. Add a one-line summary under `## [Unreleased]` in [CHANGELOG.md](CHANGELOG.md) for notable user-facing changes.
