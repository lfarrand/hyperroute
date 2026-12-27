#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the synthetic GPU2 carriers with KiCad 10.0.9."""
from collections import Counter
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from kicad_noswig import parse_board
from kicad_roundtrip import _pcbnew, drc, new_violations, run_hidden, unconnected_count, use_no_swig


def main(executable, directory):
    version = run_hidden(["kicad-cli", "version"], capture_output=True, text=True, check=True).stdout.strip()
    if version != "10.0.9":
        raise SystemExit(f"Item 84 requires KiCad 10.0.9. Found {version}.")
    run_hidden([executable, directory], check=True)
    for layers, suffix, nets in ((8, "", 300), (16, "", 300), (16, "-carrier", 5000)):
        check_board(directory, version, layers, suffix, nets)


def fixture_pads(path, layers, nets):
    board = parse_board(path.read_text(encoding="utf-8"))
    counts = Counter(p["net"] for p in board["pads"] if p["net"])
    if len(board["copper_layers"]) != layers or len(counts) != nets or any(n != 2 for n in counts.values()):
        raise SystemExit(f"Expected {layers} layers and {nets} nets with two pads each in {path}.")
    return Counter((p["ref"], p["number"], p["pos_nm"], tuple(p["cu_layers"]), p["net"])
                   for p in board["pads"])


def check_board(directory, version, layers, suffix, nets):
    if not use_no_swig():
        module_version = _pcbnew().GetBuildVersion()
        if module_version.partition("-")[0] != version:
            raise SystemExit(f"Expected pcbnew {version}. Found {module_version}.")

    before_board = Path(directory) / f"synthetic-{layers}{suffix}-before.kicad_pcb"
    after_board = Path(directory) / f"synthetic-{layers}{suffix}-after.kicad_pcb"
    if fixture_pads(before_board, layers, nets) != fixture_pads(after_board, layers, nets):
        raise SystemExit(f"The pads or their nets changed in synthetic-{layers}{suffix}.")

    def report(board):
        result = drc(str(board), all_track_errors=True)
        # KiCad can stop the DRC list at 499 entries. Count all the connections.
        return result, unconnected_count(str(board), off_board=False)

    before, opens_before = report(before_board)
    after, opens_after = report(after_board)
    new = new_violations(after, before)
    print(json.dumps(dict(synthetic=True, kicad=version, layers=layers, nets=nets,
                          opens_before=opens_before, opens_after=opens_after,
                          errors_before=before["violations"], errors_after=after["violations"],
                          new_errors=len(new), types=after["violation_types"])))
    if opens_before != nets or opens_after or after["unconnected"] or new:
        raise SystemExit(f"Check the DRC reports in {directory}.")


if __name__ == "__main__":
    main(*sys.argv[1:])
