#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Load a private level_01_end save in a fresh runtime and exercise the next mission."""

import argparse
import json
import math
import shutil
import sys
import tempfile
from pathlib import Path

import test_m2_gameplay as m2
from test_issue2_unicode_and_options import _stage_runtime_tree
from test_m3_replay import execute_session


# The end-of-mission save resumes in the elevator at the start of LEVEL01.
ELEVATOR_START = (23.1369, 1.9926, 0.0197)
SCRIPT = """\
pad_ms 26400 26800 START
pad_ms 28700 29000 DOWN
pad_ms 30000 30400 A
capture_ms 31900 slots.bmp
pad_ms 32600 33000 A
pad_ms 34500 34800 A
pad_ms 37000 37400 START
pad_ms 39000 39400 A
pad_ms 42000 42400 A
capture_ms 52000 elevator.bmp
pad_ms 69000 69350 A
pad_ms 71400 72800 none 20000 0 0 0 0 0
capture_ms 73500 gameplay.bmp
pad_ms 75000 75350 START
capture_ms 76500 pause.bmp
pad_ms 76800 77050 DOWN
pad_ms 77300 77550 DOWN
pad_ms 77800 78050 DOWN
pad_ms 78300 78550 DOWN
pad_ms 78800 79050 DOWN
pad_ms 79800 80100 A
pad_ms 80900 81150 UP
pad_ms 81900 82250 A
capture_ms 89500 restarted.bmp
exit_ms 91000
"""


def verify_gameplay(state_log: Path, restart_ms: int | None = None) -> list[str]:
    reached_elevator = False
    restarted = False
    movement = []
    if state_log.is_file():
        with state_log.open(encoding="utf-8") as records:
            for line in records:
                row = json.loads(line)
                if row["phase"] != "gameplay_active" or "player_x" not in row:
                    continue
                pos = tuple(row["player_" + axis] for axis in "xyz")
                if math.dist(pos, ELEVATOR_START) < 1.0:
                    reached_elevator = True
                    if restart_ms is not None and row["timestamp_us"] >= restart_ms * 1000:
                        restarted = True
                if reached_elevator and row.get("pad_lx", 0) > 15000:
                    movement.append((pos[0], pos[2]))  # exclude the elevator's vertical travel
    if not reached_elevator:
        return ["The next mission's elevator spawn was never observed."]
    if len(movement) < 2 or math.dist(movement[0], movement[-1]) < 0.25:
        return ["Player position did not change under controller input after the elevator ride."]
    if restart_ms is not None and not restarted:
        return ["Restart Checkpoint did not return the player to the elevator spawn."]
    return []


def main() -> int:
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--platform", required=True, choices=("win64", "linux"))
    parser.add_argument("--save-slot", required=True, type=Path, help="Private Xbox save-slot directory containing SaveMeta.xbx")
    parser.add_argument("--exe", type=Path, help="Full release executable with its matching game library")
    parser.add_argument("--iso", type=Path, default=root / m2.EXPECTED_ISO_REL)
    parser.add_argument("--wsl-distro")
    args = parser.parse_args()
    slot = args.save_slot.resolve()
    if not (slot / "SaveMeta.xbx").is_file():
        parser.error("--save-slot must contain SaveMeta.xbx")
    saves = [f for f in slot.iterdir() if f.is_file() and f.suffix.lower() != ".xbx"]
    if len(saves) != 1:
        parser.error("expected one save payload in the selected slot")
    with saves[0].open("rb") as save:
        save.seek(0x194)  # checkpoint label in the USA retail save header
        if save.read(13) != b"level_01_end\0":
            parser.error("the selected slot is not the first end-of-mission save")

    win = args.platform == "win64"
    default_exe = "release/PsiOps.exe" if win else "linux-release/PsiOps"
    source = (args.exe or root / "out/build" / default_exe).resolve()
    library = source.with_name("PsiOps.dll" if win else "libPsiOps.so")
    if not source.is_file() or not library.is_file() or not args.iso.is_file():
        parser.error("the executable, matching game library and retail disc image are required")
    distro = ""
    use_wsl = not win and sys.platform == "win32"
    if use_wsl:
        distro = m2.discover_wsl_ubuntu2204_distro(args.wsl_distro)
    local = root / ".local"
    local.mkdir(exist_ok=True)
    out = Path(tempfile.mkdtemp(prefix="issue7-checkpoint-", dir=local))
    exe = _stage_runtime_tree(args.platform, source, out / "runtime", include_game_lib=True)
    title = exe.parent / "hdd/E/UDATA/4d570016"
    shutil.copytree(slot, title / slot.name)
    for metadata in slot.parent.glob("*.xbx"):
        shutil.copy2(metadata, title / metadata.name)
    script = out / "input.txt"
    script.write_text(SCRIPT, encoding="ascii")
    path = m2.to_wsl_path if use_wsl else str
    result, _ = execute_session(
        name="issue7_checkpoint", platform=args.platform, build_kind="release", exe_path=exe,
        iso_path=args.iso.resolve(), repo_root=root, run_dir=out, cli_args=[],
        extra_env={"XBE_AUTOTEST_SCRIPT": path(script), "XBE_AUTOTEST_OUT_DIR": path(out)},
        replay_mode="live", timeout_s=180, wsl_distro=distro, dry_run=False, strict_full_lifecycle=False,
    )
    errors = result.errors + verify_gameplay(out / "state_log.jsonl", restart_ms=82250)
    log = Path(result.log_path)
    if log.is_file() and "rejected unreadable pixel shader" in log.read_text(encoding="utf-8", errors="replace"):
        errors.append("The renderer rejected a shader during the transition.")
    print(f"{'FAIL' if errors else 'PASS'} {args.platform} ({out})")
    for error in errors:
        print(error)
    return int(bool(errors))


if __name__ == "__main__":
    raise SystemExit(main())
