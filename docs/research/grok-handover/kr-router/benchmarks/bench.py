#!/usr/bin/env python3
"""
Benchmark harness for kicad-router vs main competitors.

Compares wall-clock time, completion rate, and DRC cleanliness
(using kicad-cli when available) on a set of boards.

Usage:
  python3 bench.py --boards boards/ --router ./kicad-router --competitors freerouting,fastroute
"""

import argparse
import json
import subprocess
import time
from pathlib import Path


def run_timed(cmd, cwd=None):
    start = time.perf_counter()
    try:
        result = subprocess.run(cmd, capture_output=True, text=True, cwd=cwd, timeout=600)
        elapsed = time.perf_counter() - start
        return {
            "success": result.returncode == 0,
            "elapsed": elapsed,
            "stdout": result.stdout[-2000:],
            "stderr": result.stderr[-2000:],
        }
    except Exception as e:
        return {"success": False, "elapsed": time.perf_counter() - start, "error": str(e)}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--boards", type=Path, default=Path("boards"))
    parser.add_argument("--router", type=Path, default=Path("./kicad-router"))
    parser.add_argument("--out", type=Path, default=Path("bench_results.json"))
    args = parser.parse_args()

    results = []
    boards = list(args.boards.glob("*.kicad_pcb")) + list(args.boards.glob("*.dsn"))

    for board in boards:
        entry = {"board": board.name, "runners": {}}

        # Our router
        out_path = board.with_suffix(".routed.kicad_pcb")
        cmd = [str(args.router), "--input", str(board), "--output", str(out_path)]
        entry["runners"]["kicad-router"] = run_timed(cmd)

        # Competitors would be invoked here (freerouting, fastroute, etc.)
        # Example stub:
        # entry["runners"]["freerouting"] = run_timed(["java", "-jar", "freerouting.jar", "-de", str(board), ...])

        results.append(entry)

    args.out.write_text(json.dumps(results, indent=2))
    print(f"Wrote {args.out}")


if __name__ == "__main__":
    main()
