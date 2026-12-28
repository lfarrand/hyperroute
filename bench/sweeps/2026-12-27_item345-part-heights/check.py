#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the height report on the eight KiCad 10.0.9 demo boards."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

DEMOS = {
    "kit-dev-coldfire-xilinx_5213/kit-dev-coldfire-xilinx_5213": (153, 160),
    "complex_hierarchy/complex_hierarchy": (68, 68),
    "ecc83/ecc83-pp": (10, 15),
    "interf_u/interf_u": (21, 25),
    "multichannel/multichannel_mixer": (0, 114),
    "pic_programmer/pic_programmer": (54, 63),
    "stickhub/StickHub": (69, 94),
    "video/video": (166, 189),
}


def main(router, demos):
    known = total = 0
    with tempfile.TemporaryDirectory() as directory:
        plan = Path(directory) / "limits.json"
        for name, expected in DEMOS.items():
            test_area = name == "complex_hierarchy/complex_hierarchy"
            area = {"side": "Front", "box_mm": [-500, -500, 500, 500], "max_mm": 5.08}
            plan.write_text(json.dumps({"areas": [area] if test_area else []}), encoding="utf-8")
            board = Path(demos) / (name + ".kicad_pcb")
            run = subprocess.run([router, "--pcb-in", board, "--check-heights", plan],
                                 stdout=subprocess.PIPE, text=True, check=False)
            if run.returncode != (3 if test_area else 0):
                raise RuntimeError(f"{name} gave exit code {run.returncode}")
            result = json.loads(run.stdout)
            parts = result["parts"]
            count = sum(p["source"].startswith(("STEP:", "field:")) for p in parts)
            print(f"{name}  {count}/{len(parts)}  {count/len(parts):.2%}  above {result['above']}")
            if (count, len(parts)) != expected or (result["known"], result["total"]) != expected:
                raise RuntimeError(f"Check the height count for {name}.")
            if any((p["height_mm"] is None) != (p["source"] == "unknown") for p in parts):
                raise RuntimeError(f"Check the sources for {name}.")
            if test_area:
                if result["above"] != 26 or any(len(p["checks"]) != 1 for p in parts):
                    raise RuntimeError("Check the front area on complex_hierarchy.")
                for part in parts:
                    state = "above" if part["height_mm"] > 5.08 else "within"
                    if part["checks"][0]["result"] != state:
                        raise RuntimeError(f"Check the result for {part['ref']}.")
            known += count
            total += len(parts)
    print(f"Total  {known}/{total}  {known/total:.2%}")
    if 2 * known < total:
        raise RuntimeError("Use only the plan input. Fewer than half of the parts have heights.")


if __name__ == "__main__":
    main(*sys.argv[1:])
