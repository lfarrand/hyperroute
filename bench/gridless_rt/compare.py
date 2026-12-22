"""Run serial, balanced CPU / Vulkan compute / Vulkan ray-query replays."""
import argparse
import hashlib
import itertools
import json
import random
import subprocess
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--shaders", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("replays", nargs="+", type=Path)
    args = parser.parse_args()
    rng = random.Random(41899)
    runs = []
    orders = list(itertools.permutations(("cpu", "compute", "rt")))
    for replay in args.replays:
        digest = hashlib.sha256(replay.read_bytes()).hexdigest()
        rng.shuffle(orders)
        for round_no, order in enumerate(orders, 1):
            for mode in order:
                cmd = [str(args.exe.resolve()), mode, str(replay), str(args.shaders)]
                result = subprocess.run(cmd, capture_output=True, text=True)
                if result.returncode:
                    raise SystemExit(f"{mode} failed on {replay}: {result.stderr} {result.stdout}")
                row = json.loads(result.stdout)
                row.update(replay=replay.name, sha256=digest, round=round_no)
                runs.append(row)
    args.out.write_text(json.dumps(runs, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
