# SPDX-License-Identifier: AGPL-3.0-or-later
"""Read saved copper only. Use the installed demos and the PR 112 control archive."""
import argparse
import hashlib
import json
from pathlib import Path
import statistics
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools"))
import compare_routes as cr
import kicad_noswig as ns


def measure(path):
    data = path.read_bytes()
    board = ns.parse_board(data.decode("utf-8"), board_path=str(path))
    rows = cr.detours(cr._graph(str(path), board, None), cr.DETOUR_RATIO, cr.DETOUR_VIAS)
    return rows, hashlib.sha256(data).hexdigest()


def summary(rows):
    out = {"pairs": len(rows), "flagged": sum(r["flagged"] for r in rows)}
    for field in ("routed_mm", "airline_mm", "ratio", "vias"):
        values = sorted(r[field] for r in rows if r[field] is not None)
        out[field] = {"n": len(values), "median": statistics.median(values) if values else None,
                      "p95": values[(95 * len(values) - 1) // 100] if values else None,
                      "max": values[-1] if values else None}
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("archive", type=Path)
    ap.add_argument("demos", type=Path)
    ap.add_argument("output", type=Path)
    args = ap.parse_args()
    records = {}
    pooled = {"designer": [], "control": []}
    for suite, count in (("demos", 8), ("krt", 21)):
        saved = sorted((args.archive / suite).glob("*/control/*.routed.kicad_pcb"))
        if len(saved) != count:
            raise ValueError(f"{suite}: expected {count} saved boards")
        for control in saved:
            name = control.parents[1].name
            if suite == "demos":
                # The benchmark starts from the unrouted copy of the mixer.
                original = name.removesuffix("-unrouted")
                designer, = args.demos.glob(f"*/{original}.kicad_pcb")
            else:
                designer = ROOT / "bench/corpus/krt" / (name + ".kicad_pcb")
            record = records[name] = {}
            for side, path in (("designer", designer), ("control", control)):
                rows, sha = measure(path)
                pooled[side].extend(rows)
                record[side] = dict(summary(rows), file=path.name, sha256=sha)
            print(name, flush=True)
    output = {"ratio_limit": cr.DETOUR_RATIO, "via_limit": cr.DETOUR_VIAS,
              "pooled": {k: summary(v) for k, v in pooled.items()}, "boards": records}
    args.output.write_text(json.dumps(output, indent=2) + "\n", encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
