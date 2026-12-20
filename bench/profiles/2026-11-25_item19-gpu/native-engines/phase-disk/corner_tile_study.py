# SPDX-License-Identifier: AGPL-3.0-or-later
"""Replay first-use track/via tile residency under equal fine-cell budgets."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from corner_batch_bound import ROOT, as_csv
from corner_lane_evidence import BUILDS

FIELDS = ("square_side", "all_layers", "capacity_cells", "distinct_tiles", "loads", "reloads",
          "fault_corners", "peak_slots", "loaded_layer_cells")


def study():
    with ZipFile(ROOT / "m4-corner-lanes.zip") as archive, TemporaryDirectory() as tmp:
        path = Path(tmp)
        pins = json.loads(archive.read("archive-sha256.json"))
        summary = json.loads(archive.read("summary.json"))
        names = []
        for b in BUILDS:
            name = f"corner-{b}.prices"
            data = archive.read(name)
            if hashlib.sha256(data).hexdigest() != pins[name]:
                raise ValueError("first-use price hash differs")
            (path/name).write_bytes(data)
            names.append(name)
        subprocess.run(["c++","-std=c++20","-O2",str(ROOT/"corner_tile_cache.cpp"),"-o",str(path/"check")],check=True)
        output = subprocess.check_output([path/"check",*names],cwd=path,text=True)
    original = {r["build"]:r for r in summary["rows"]}
    rows = []
    for line in output.splitlines():
        name,*counts = line.split(",")
        b = int(name.removeprefix("corner-").removesuffix(".prices"))
        r = dict(zip(FIELDS,map(int,counts),strict=True))
        src = original[b]
        cells = 16*r["square_side"]**2*(4 if r["all_layers"] else 1)
        if (r["loads"] != r["distinct_tiles"]+r["reloads"]
                or r["fault_corners"]>min(src["fresh_corners"],r["loads"])
                or r["loaded_layer_cells"] != r["loads"]*cells
                or (r["capacity_cells"] and r["peak_slots"]*cells>r["capacity_cells"])
                or (not r["capacity_cells"] and r["reloads"])):
            raise ValueError("inconsistent tile counts")
        rows.append(dict(build=b, window=src["window"], phase=src["phase"], fresh_corners=src["fresh_corners"], **r))
    if len(rows)!=len(BUILDS)*30:
        raise ValueError("incomplete cache study")
    return rows


def budgets(rows):
    """Compare all traffic with half of the original measured time of this exact block build."""
    with ZipFile(ROOT/"m4-corner-lanes.zip") as archive:
        trials=json.loads(archive.read("summary.json"))["clock_budgets"]
    results=[]
    for row in rows:
        if row["square_side"]!=4 or row["all_layers"] or not row["capacity_cells"]:
            continue
        for trial in trials:
            if trial["scope"]!=str(row["window"]):
                continue
            target=trial["block_ns"]/2
            results.append(dict(window=row["window"],capacity_cells=row["capacity_cells"],
                                engine=trial["engine"],round=trial["round"],block_ns=trial["block_ns"],
                                fault_corners=row["fault_corners"],loaded_layer_cells=row["loaded_layer_cells"],
                                ns_per_fault_corner=target/row["fault_corners"],
                                raw_track_layout_GB_s=12*row["loaded_layer_cells"]/target,
                                negotiation_s=trial["negotiation_s"],second_chance_s=trial["second_chance_s"],
                                combined_s=trial["combined_s"],whole_s=trial["whole_s"]))
    if len(results)!=len(BUILDS)*2*6:
        raise ValueError("incomplete original clock join")
    return results


if __name__ == "__main__":
    rows=study()
    if sys.argv[1:] == ["--clocks"]:
        rows=budgets(rows)
    elif sys.argv[1:]:
        raise SystemExit("usage: corner_tile_study.py [--clocks]")
    print(as_csv(rows),end="")
