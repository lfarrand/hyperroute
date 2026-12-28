# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the outer pad after KiCad fills the zone. Pass the path to kr_tests."""

from collections import Counter
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import pcbnew


def refill(board):
    report = board.with_suffix(".json")
    subprocess.run(["kicad-cli", "pcb", "drc", "--format", "json", "--severity-all",
                    "--refill-zones", "--save-board", "-o", report, board], check=True)
    drc = json.loads(report.read_text(encoding="utf-8"))
    issues = Counter((row["type"], row["description"])
                     for key in ("violations", "unconnected_items") for row in drc[key])
    return issues, drc["unconnected_items"]


def main(binary):
    version = subprocess.check_output(["kicad-cli", "version"], text=True).strip()
    if version != "10.0.9" or not pcbnew.GetBuildVersion().startswith(version):
        raise RuntimeError("Use KiCad 10.0.9 for both commands.")
    with tempfile.TemporaryDirectory() as folder:
        subprocess.run([binary, "[gap533]"], env={**os.environ, "KR_THERMAL_FIXTURE_DIR": folder},
                       check=True)
        before, _ = refill(Path(folder) / "before.kicad_pcb")
        path = Path(folder) / "after.kicad_pcb"
        after, opens = refill(path)
        if after - before or opens or any("thermal" in code for code, _ in after):
            raise AssertionError((after - before, opens, after))
        board = pcbnew.LoadBoard(str(path))
        zone = board.GetArea(0)

        def copper(x, y):
            point = pcbnew.VECTOR2I_MM(10 + x, 5 + y)
            return zone.HitTestFilledArea(pcbnew.B_Cu, point)

        # Test the copper between the pad edge (0.80 mm) and the zone (1.32 mm).
        spokes = sum(all(copper(dx * r, dy * r) for r in (0.85, 1.05, 1.25, 1.40))
                     for dx, dy in ((1, 0), (0, 1), (-1, 0), (0, -1)))
        if spokes < 2 or any(copper(x, y) for x in (-0.75, 0.75) for y in (-0.75, 0.75)):
            raise AssertionError(f"Check the thermal gap and the {spokes} spokes on G2.")
        print(f"KiCad {version} found {spokes} spokes on G2 and no new DRC violations.")


if __name__ == "__main__":
    main(sys.argv[1])
