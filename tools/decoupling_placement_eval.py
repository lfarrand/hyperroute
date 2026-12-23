#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Measure how near the placer puts decoupling capacitors to supply pins (plan item 328).

The tool moves the capacitors of a board off the board and discards their positions.
Then it runs `--place missing --place-only` and measures each capacitor that has one pad on
a supply net and one pad on a ground net. The distance is from the supply pad to the nearest
IC pad on the same net. The designer placement is the first column.

Usage: decoupling_placement_eval.py --router build/hyperroute [--board FILE] [--seeds 1,2,3]
           [--weights inferred,uniform] [--decoupling off,on] [--json FILE]

Use `--decoupling none` for a router that does not have the option `--place-decoupling`.
"""
import argparse
import json
import math
import os
from pathlib import Path
import re
import statistics
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import kicad_roundtrip as rt  # noqa: E402
import placement_eval as pe  # noqa: E402

DEFAULT_BOARD = Path(HERE).parent / "tests" / "fixtures" / "protection_switch" / "usb_c.kicad_pcb"
# The names that the plan text uses. This list only selects what the tool measures.
DEFAULT_SUPPLY = ("+3V3", "VBIAS", "VBUS")
CAP_REF = re.compile(r"^C\d+$")
IC_REF = re.compile(r"^(?:U|IC)\d+$")


def withhold_capacitors(pcb_text):
    """Return the board without copper and with each unlocked capacitor off the board."""
    board = pe.parse_kicad_pcb(pcb_text)
    fixed = [fp.ref for fp in board.footprints if not CAP_REF.match(fp.ref)]
    text, meta = pe.build_reference_free_board(pcb_text, fixed_refs=fixed, strip_filled_polygons=True)
    return text, meta["movable_refs"]


def capacitor_distances(pcb_text, supply_nets=DEFAULT_SUPPLY, ground_net="GND"):
    """Return {capacitor: (net, IC pin, distance in mm)} for the capacitors on the supply nets."""
    board = pe.parse_kicad_pcb(pcb_text)
    pins = {}
    for fp in board.footprints:
        if IC_REF.match(fp.ref):
            for pad in fp.pads:
                if pad.net in supply_nets:
                    pins.setdefault(pad.net, []).append((fp.ref, pad.pad_number, pad.board_x_mm, pad.board_y_mm))
    out = {}
    for fp in board.footprints:
        nets = {pad.net for pad in fp.pads}
        if not CAP_REF.match(fp.ref) or ground_net not in nets:
            continue
        for pad in fp.pads:
            if pad.net in pins:
                d, ref, pin = min((math.hypot(pad.board_x_mm - x, pad.board_y_mm - y), ref, pin)
                                  for ref, pin, x, y in pins[pad.net])
                out[fp.ref] = (pad.net, f"{ref}.{pin}", round(d, 3))
    return out


def place(router, pcb_text, *, seed, weights, decoupling, threads=1):
    """Place the parts that are off the board. Return the board text and the report."""
    with tempfile.TemporaryDirectory(prefix="hr_item328_") as tmp:
        src, dst, rep = (os.path.join(tmp, n) for n in ("in.kicad_pcb", "out.kicad_pcb", "report.json"))
        Path(src).write_text(pcb_text, encoding="utf-8", newline="\n")
        cmd = [str(router), "--pcb-in", src, "--place", "missing", "--place-only", "--place-weights", weights,
               "--place-seed", str(seed), "--threads", str(threads), "--pcb-out", dst, "--place-report", rep]
        if decoupling != "none":
            cmd += ["--place-decoupling", decoupling]
        proc = rt.run_hidden(cmd, capture_output=True, text=True, timeout=300, check=False)
        if not os.path.isfile(dst):
            raise RuntimeError(f"The router wrote no board: {proc.stderr.strip()}")
        report = json.loads(Path(rep).read_text(encoding="utf-8"))
        return Path(dst).read_text(encoding="utf-8"), report, proc.returncode


def evaluate(router, board_path=DEFAULT_BOARD, seeds=(1, 2, 3), weights=("inferred",), decoupling=("off", "on")):
    """Measure the designer placement and each combination of weights, rule and seed."""
    text = Path(board_path).read_text(encoding="utf-8")
    withheld, refs = withhold_capacitors(text)
    runs = []
    for w in weights:
        for rule in decoupling:
            for seed in seeds:
                placed, report, code = place(router, withheld, seed=seed, weights=w, decoupling=rule)
                runs.append({"weights": w, "decoupling": rule, "seed": seed, "legal": code == 0 and report["ok"],
                             "distances": capacitor_distances(placed), "report": report.get("decoupling")})
    return {"board": Path(board_path).stem, "capacitors": refs, "designer": capacitor_distances(text), "runs": runs}


def format_table(result):
    """Return one Markdown row for each capacitor and one column for each run."""
    runs = result["runs"]
    heads = ["Capacitor", "Net", "Designer"] + [f"{r['weights']}, {r['decoupling']}, seed {r['seed']}" for r in runs]
    lines = ["| " + " | ".join(heads) + " |", "|---|---|" + "---:|" * (len(heads) - 2)]
    for ref in sorted(result["designer"], key=pe._natural_ref_key):
        net, _, d = result["designer"][ref]
        lines.append(f"| {ref} | {net} | {d:.2f} | " + " | ".join(f"{r['distances'][ref][2]:.2f}" for r in runs) + " |")
    for name, func in (("Median", statistics.median), ("Largest", max)):
        cells = [func([v[2] for v in d.values()]) for d in [result["designer"]] + [r["distances"] for r in runs]]
        lines.append(f"| {name} | | " + " | ".join(f"{c:.2f}" for c in cells) + " |")
    lines.append("| Legal | | | " + " | ".join("yes" if r["legal"] else "no" for r in runs) + " |")
    return "\n".join(lines)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--router", required=True)
    parser.add_argument("--board", default=str(DEFAULT_BOARD))
    parser.add_argument("--seeds", default="1,2,3")
    parser.add_argument("--weights", default="inferred")
    parser.add_argument("--decoupling", default="off,on")
    parser.add_argument("--json", default=None)
    args = parser.parse_args(argv)
    result = evaluate(args.router, args.board, [int(s) for s in args.seeds.split(",")],
                      args.weights.split(","), args.decoupling.split(","))
    print(format_table(result))
    if args.json:
        Path(args.json).write_text(json.dumps(result, indent=1, sort_keys=True) + "\n", encoding="utf-8", newline="\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
