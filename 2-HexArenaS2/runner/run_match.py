"""Unified local series launcher for HexArena S2 & HexArena_Online.

Supports:
  - classic: 2 teams x 3 seats (2-game side swap, optional --legacy-proto)
  - payload: one two-half match, 3 attackers + 2 defenders per half
  - crown:   3 teams x 2 seats (3-game spawn-edge rotation)
"""
import argparse
import json
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RUNNER = ROOT / "workspace" / "arena.exe"
if not RUNNER.is_file() and (ROOT / "bin" / "hexarena_runner.exe").is_file():
    RUNNER = ROOT / "bin" / "hexarena_runner.exe"


def run_single(mode, bots, seed, replay=None, map_path=None, variant=14, mirror=0, gate=1, steps=None, legacy_proto=False):
    cmd = [str(RUNNER), "play", *[str(b) for b in bots], "--mode", mode, "--seed", str(seed)]
    if map_path:
        cmd += ["--map", str(map_path)]
    if mode == "payload":
        cmd += ["--variant", str(variant), "--mirror", str(mirror)]
    if mode == "crown":
        cmd += ["--gate", str(gate)]
    if steps is not None:
        cmd += ["--steps", str(steps)]
    if legacy_proto:
        cmd += ["--legacy-proto"]
    if replay:
        cmd += ["--replay", str(replay)]
    res = subprocess.run(cmd, cwd=str(ROOT), capture_output=True, text=True, check=True)
    return json.loads(res.stdout)


def run_series(mode, team_bots, seed, out_dir=None, **kwargs):
    """Run canonical rotation series for a mode."""
    results = []
    if mode == "classic":
        # 2 teams x 3 seats, swap A/B
        order = [team_bots[0] + team_bots[1], team_bots[1] + team_bots[0]]
    elif mode == "payload":
        # Full payload match runs BOTH attack/defense halves continuously in a single replay (6 bots: A1..A3 + B1..B3)
        a3, b3 = team_bots[0], team_bots[1]
        order = [a3[:3] + b3[:3]]
    elif mode == "crown":
        # 3 teams x 2 seats; 3-game cyclic spawn-edge rotation
        a2, b2, c2 = team_bots[0], team_bots[1], team_bots[2]
        order = [a2 + b2 + c2, b2 + c2 + a2, c2 + a2 + b2]
    else:
        raise ValueError(f"unknown mode: {mode}")

    for idx, bots in enumerate(order):
        rep = Path(out_dir) / f"{mode}-r{idx}.txt" if out_dir else None
        results.append(run_single(mode, bots, seed + idx, replay=rep, **kwargs))
    return results


def main():
    ap = argparse.ArgumentParser(description="HexArena S2 unified match launcher")
    ap.add_argument("--mode", choices=("classic", "payload", "crown"), required=True)
    ap.add_argument("--bots", nargs="+", required=True, help="6 bots for a full match, 5 for a single payload half")
    ap.add_argument("--seed", type=int, default=7020)
    ap.add_argument("--map", dest="map_path", default=None)
    ap.add_argument("--variant", type=int, default=14)
    ap.add_argument("--mirror", type=int, default=0)
    ap.add_argument("--gate", type=int, default=1)
    ap.add_argument("--steps", type=int, default=None)
    ap.add_argument("--replay", default=None)
    ap.add_argument("--legacy-proto", action="store_true")
    args = ap.parse_args()
    out = run_single(args.mode, args.bots, args.seed, replay=args.replay, map_path=args.map_path,
                     variant=args.variant, mirror=args.mirror, gate=args.gate,
                     steps=args.steps, legacy_proto=args.legacy_proto)
    print(json.dumps(out, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
