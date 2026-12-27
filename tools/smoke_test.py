#!/usr/bin/env python3
"""Headless smoke test runner for Final Fantasy I-VI Pixel Remaster (crystal-engine).

Boots each game in an isolated temporary CRYSTAL_DATA directory using SDL dummy
video/audio drivers, monitors stdout/stderr for FATAL/crash signals, and reports
boot milestones (game profile, Vulkan/NVN, audio, asset bundles, NVN draws).

Example:
    python3 tools/smoke_test.py
    python3 tools/smoke_test.py --games ff4,ff5,ff6 --duration 12
    python3 tools/smoke_test.py --save-logs /tmp/crystal_smoke_logs
"""

from __future__ import annotations

import argparse
import json
import os
import re
import signal
import subprocess
import sys
import tempfile
import time
from dataclasses import asdict, dataclass
from pathlib import Path

ALL_GAMES = ("ff1", "ff2", "ff3", "ff4", "ff5", "ff6")

RE_PROFILE = re.compile(r"\[profile\].*?\b(ff[1-6])\b", re.IGNORECASE)
RE_GPU = re.compile(r"\[nvn\]\s+GPU:\s*(.+)")
RE_AUDIO = re.compile(r"\[audio\]\s+opened\s+SDL2\s+AudioOut")
RE_BUNDLE = re.compile(r"\[fs\]\s+OpenFile\(rom:/.*?\.bundle\)\s*->\s*ok")
RE_DRAW = re.compile(r"\[nvn\]\s+draw\s+(\d+):")
RE_FATAL = re.compile(r"(FATAL:|signal \d+|Segmentation fault|Aborted)", re.IGNORECASE)
RE_UNIMPL = re.compile(r"\[hle\]\s+UNIMPLEMENTED\s+(\S+)")
RE_GAMELIB = re.compile(r"\[gamelib\]\s+loaded\s+.*libcrystal_game\.so|\[dispatch\]\s+initialized")


@dataclass
class GameResult:
    game: str
    status: str  # PASS | FAIL | SKIP
    elapsed_s: float
    reason: str
    exit_code: int | None
    gamelib_ok: bool
    profile_matched: bool
    vulkan_gpu: str
    audio_ok: bool
    bundles_opened: int
    max_draw: int
    unimpl_count: int
    fatal_lines: list[str]
    log_path: str | None


def resolve_gamelib(game: str, libs_dir: Path, build_dir: Path) -> Path | None:
    candidate = libs_dir / game / "libcrystal_game.so"
    if candidate.is_file():
        return candidate
    if game == "ff6":
        fallback = build_dir / "libcrystal_game.so"
        if fallback.is_file():
            return fallback
    return None


def run_one(
    game: str,
    engine_bin: Path,
    games_dir: Path,
    libs_dir: Path,
    duration: float,
    min_bundles: int,
    save_logs_dir: Path | None,
    verbose: bool,
) -> GameResult:
    game_path = games_dir / game
    if not (game_path / "exefs" / "main").is_file():
        return GameResult(
            game=game, status="SKIP", elapsed_s=0.0, reason="missing exefs/main",
            exit_code=None, gamelib_ok=False, profile_matched=False, vulkan_gpu="",
            audio_ok=False, bundles_opened=0, max_draw=0, unimpl_count=0,
            fatal_lines=[], log_path=None,
        )

    gamelib = resolve_gamelib(game, libs_dir, engine_bin.parent)
    if gamelib is None:
        return GameResult(
            game=game, status="SKIP", elapsed_s=0.0, reason="missing libcrystal_game.so",
            exit_code=None, gamelib_ok=False, profile_matched=False, vulkan_gpu="",
            audio_ok=False, bundles_opened=0, max_draw=0, unimpl_count=0,
            fatal_lines=[], log_path=None,
        )

    if save_logs_dir is not None:
        save_logs_dir.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix=f"crystal_smoke_{game}_") as tmp_data:
        env = os.environ.copy()
        env["CRYSTAL_DATA"] = tmp_data
        env["CRYSTAL_GAME_LIB"] = str(gamelib)
        env["SDL_VIDEODRIVER"] = "dummy"
        env["SDL_AUDIODRIVER"] = "dummy"
        env["ECHO_NO_LAUNCHER"] = "1"

        cmd = [str(engine_bin), "--game", str(game_path)]
        t0 = time.monotonic()
        proc = subprocess.Popen(
            cmd,
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            errors="replace",
            start_new_session=True,
        )
        timed_out = False
        try:
            out, _ = proc.communicate(timeout=duration)
        except subprocess.TimeoutExpired:
            timed_out = True
            try:
                os.killpg(proc.pid, signal.SIGTERM)
            except ProcessLookupError:
                pass
            try:
                out, _ = proc.communicate(timeout=3.0)
            except subprocess.TimeoutExpired:
                try:
                    os.killpg(proc.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                out, _ = proc.communicate(timeout=2.0)

        elapsed = time.monotonic() - t0
        rc = proc.returncode

    log_path: str | None = None
    if save_logs_dir is not None:
        lp = save_logs_dir / f"{game}.log"
        lp.write_text(out, encoding="utf-8")
        log_path = str(lp)

    gamelib_ok = False
    profile_matched = False
    vulkan_gpu = ""
    audio_ok = False
    bundles_opened = 0
    max_draw = 0
    unimpl_syms: set[str] = set()
    fatal_lines: list[str] = []

    for line in out.splitlines():
        if not gamelib_ok and RE_GAMELIB.search(line):
            gamelib_ok = True
        if not profile_matched and (m := RE_PROFILE.search(line)):
            if m.group(1).lower() == game:
                profile_matched = True
        if not vulkan_gpu and (m := RE_GPU.search(line)):
            vulkan_gpu = m.group(1).strip()
        if not audio_ok and RE_AUDIO.search(line):
            audio_ok = True
        if RE_BUNDLE.search(line):
            bundles_opened += 1
        if m := RE_DRAW.search(line):
            max_draw = max(max_draw, int(m.group(1)))
        if m := RE_UNIMPL.search(line):
            unimpl_syms.add(m.group(1))
        if RE_FATAL.search(line):
            fatal_lines.append(line.strip())

    # Evaluate pass/fail criteria
    if fatal_lines:
        status = "FAIL"
        reason = fatal_lines[0][:80]
    elif not timed_out and rc not in (0, None):
        status = "FAIL"
        reason = f"exited early with rc={rc}"
    elif not gamelib_ok:
        status = "FAIL"
        reason = "gamelib/dispatch did not initialize"
    elif bundles_opened < min_bundles:
        status = "FAIL"
        reason = f"only {bundles_opened} bundle(s) opened (expected >= {min_bundles})"
    else:
        status = "PASS"
        reason = "alive through timeout" if timed_out else f"clean exit (rc={rc})"

    if verbose:
        print(f"=== {game.upper()} ({status}, {elapsed:.1f}s) ===", file=sys.stderr)
        for line in out.splitlines()[-20:]:
            print(f"  {line}", file=sys.stderr)

    return GameResult(
        game=game,
        status=status,
        elapsed_s=round(elapsed, 2),
        reason=reason,
        exit_code=rc,
        gamelib_ok=gamelib_ok,
        profile_matched=profile_matched,
        vulkan_gpu=vulkan_gpu,
        audio_ok=audio_ok,
        bundles_opened=bundles_opened,
        max_draw=max_draw,
        unimpl_count=len(unimpl_syms),
        fatal_lines=fatal_lines[:5],
        log_path=log_path,
    )


def print_table(results: list[GameResult]) -> None:
    hdr = f"{'GAME':<5} {'STATUS':<6} {'TIME':>6}  {'GPU':<22} {'AUD':<3} {'BUNDLES':>7} {'DRAWS':>5}  REASON"
    print(hdr)
    print("-" * len(hdr))
    for r in results:
        gpu_short = (r.vulkan_gpu[:20] + "..") if len(r.vulkan_gpu) > 22 else (r.vulkan_gpu or "-")
        aud = "yes" if r.audio_ok else "no"
        print(
            f"{r.game.upper():<5} {r.status:<6} {r.elapsed_s:>5.1f}s  "
            f"{gpu_short:<22} {aud:<3} {r.bundles_opened:>7} {r.max_draw:>5}  {r.reason}"
        )


def main() -> int:
    repo_root = Path(__file__).resolve().parent.parent
    workspace_root = repo_root.parent

    parser = argparse.ArgumentParser(description="Headless smoke test for FF1-FF6 on crystal-engine")
    parser.add_argument(
        "--games",
        default=",".join(ALL_GAMES),
        help="Comma-separated list of games to test (default: ff1,ff2,ff3,ff4,ff5,ff6)",
    )
    parser.add_argument(
        "--duration",
        type=float,
        default=10.0,
        help="Seconds to let each game run before SIGTERM (default: 10)",
    )
    parser.add_argument(
        "--min-bundles",
        type=int,
        default=3,
        help="Minimum number of asset bundles opened to count as PASS (default: 3)",
    )
    parser.add_argument(
        "--engine",
        type=Path,
        default=repo_root / "build" / "crystal_engine",
        help="Path to crystal_engine binary",
    )
    parser.add_argument(
        "--games-dir",
        type=Path,
        default=workspace_root / "games",
        help="Directory containing extracted ff1..ff6 game folders",
    )
    parser.add_argument(
        "--libs-dir",
        type=Path,
        default=repo_root / "games",
        help="Directory containing ff1..ff6/libcrystal_game.so",
    )
    parser.add_argument(
        "--save-logs",
        type=Path,
        default=None,
        help="Optional directory to write per-game log files",
    )
    parser.add_argument("--json", type=Path, default=None, help="Optional JSON report output path")
    parser.add_argument("--verbose", action="store_true", help="Print tail of each game log")
    args = parser.parse_args()

    if not args.engine.is_file():
        print(f"error: engine binary not found: {args.engine}", file=sys.stderr)
        return 2

    games = [g.strip().lower() for g in args.games.split(",") if g.strip()]
    results: list[GameResult] = []
    for g in games:
        print(f"[smoke] running {g.upper()} ({args.duration:.0f}s)...", flush=True)
        res = run_one(
            game=g,
            engine_bin=args.engine,
            games_dir=args.games_dir,
            libs_dir=args.libs_dir,
            duration=args.duration,
            min_bundles=args.min_bundles,
            save_logs_dir=args.save_logs,
            verbose=args.verbose,
        )
        results.append(res)

    print()
    print_table(results)

    if args.json is not None:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(json.dumps([asdict(r) for r in results], indent=2), encoding="utf-8")

    passed = sum(1 for r in results if r.status == "PASS")
    failed = sum(1 for r in results if r.status == "FAIL")
    skipped = sum(1 for r in results if r.status == "SKIP")
    print(f"\nSummary: {passed} passed, {failed} failed, {skipped} skipped (total {len(results)})")
    return 1 if failed > 0 else 0


if __name__ == "__main__":
    raise SystemExit(main())
