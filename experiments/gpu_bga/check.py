#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the synthetic GPU2 carriers with KiCad 10.0.9."""
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from kicad_roundtrip import drc, new_violations, run_hidden, unconnected_count


def main(executable, directory):
    version = run_hidden(["kicad-cli", "version"], capture_output=True, text=True, check=True).stdout.strip()
    if version != "10.0.9":
        raise SystemExit(f"Item 84 requires KiCad 10.0.9. Found {version}.")
    run_hidden([executable, directory], check=True)
    for layers, suffix, nets in ((8, "", 300), (16, "", 300), (16, "-carrier", 5000)):
        check_board(directory, version, layers, suffix, nets)


def check_board(directory, version, layers, suffix, nets):
    def report(stage):
        board = Path(directory) / f"synthetic-{layers}{suffix}-{stage}.kicad_pcb"
        result = drc(str(board), all_track_errors=True)
        # KiCad can stop the DRC list at 499 entries. Count all the connections.
        return result, unconnected_count(str(board), off_board=False)

    before, opens_before = report("before")
    after, opens_after = report("after")
    new = new_violations(after, before)
    print(json.dumps(dict(synthetic=True, kicad=version, layers=layers, nets=nets,
                          opens_before=opens_before, opens_after=opens_after,
                          errors_before=before["violations"], errors_after=after["violations"],
                          new_errors=len(new), types=after["violation_types"])))
    if opens_before != nets or opens_after or after["unconnected"] or new:
        raise SystemExit(f"Check the DRC reports in {directory}.")


if __name__ == "__main__":
    main(*sys.argv[1:])
