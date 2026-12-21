# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check the two saved-board quality paths against the inputs from item 112."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys

import pcbnew

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools"))
import bench
import compare_routes as cr


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def pad_links(graph):
    """Count direct pad contacts before tracks and vias join any groups."""
    total = 0
    for net in graph["nets"].values():
        pads = net["pads"]
        links = [(a, b) for a, b in net["links"] if a.startswith("p") and b.startswith("p")]
        total += len(pads) - len(cr.islands({"pads": pads, "links": links}))
    return total


def measure(source, folder, expected, record):
    name = source.stem
    routed = folder / (name + ".routed.kicad_pcb")
    for kind, path in (("designer", source), ("routed", routed), ("ses", folder / (name + ".ses"))):
        if digest(path) != expected[kind + "_sha256"]:
            raise ValueError(f"{path} differs from item 112")
    graphs = [cr.load_board(str(path)) for path in (routed, source)]
    problems = cr.check_same_board(*graphs)
    if problems:
        raise ValueError(f"{name} has different pads: {problems[:3]}")
    contacts = pad_links(graphs[0])
    if contacts != pad_links(graphs[1]):
        raise ValueError(f"{name} has different direct pad contacts")
    result = {"pad_links": contacts}
    for side, path, graph in zip(("routed", "designer"), (routed, source), graphs):
        project = path.with_suffix(".kicad_pro")
        block = cr.quality(graph)
        if block != cr.designer_quality(str(path)):
            raise ValueError(f"{path} has different quality results")
        counts = record if side == "routed" else record.get("original") or {}
        if block["board"]["segments"] != counts.get("tracks", 0):
            raise ValueError(f"{path} has a different segment count")
        result[side] = block
        result[side + "_project_sha256"] = digest(project) if project.exists() else None
    if result["routed"]["board"]["connections"] - contacts != record["routed"]:
        raise ValueError(f"{name} differs from the saved KiCad score after pad contacts")
    return result


def main(demos, krt, manifests, output):
    version = subprocess.check_output(["kicad-cli", "version"], text=True).strip()
    if version != "10.0.9" or pcbnew.GetBuildVersion() != version:
        raise SystemExit("Use KiCad 10.0.9 for both kicad-cli and pcbnew")
    rows = {}
    for folder, series, number, count, inputs in (
        (demos, "pc", "0034", 8, map(Path, bench.demo_boards())),
        (krt, "krt-boards", "0027", 21, (ROOT / "bench/corpus/krt").glob("*.kicad_pcb")),
    ):
        paths = {path.stem: path for path in inputs}
        record, = (ROOT / "bench/history" / series).glob(number + "_*.json")
        history = json.loads(record.read_text(encoding="utf-8"))
        scores = {row["board"]: row for row in history["routers"]["hyperroute"]}
        data = json.loads((manifests / series / "designer-parity" / record.name).read_text(encoding="utf-8"))
        if history["commit"] != data["commit"] or scores.keys() != paths.keys():
            raise ValueError(f"Incorrect record for {series}")
        if data["commit"] != "80b3995ad0463e5b6c9e6dc16fa69e9274b425fa":
            raise ValueError(f"Incorrect source commit for {series}")
        if len(paths) != count or paths.keys() != data["boards"].keys() or rows.keys() & paths.keys():
            raise ValueError(f"Incorrect board list for {series}")
        for name, expected in data["boards"].items():
            print(name, file=sys.stderr, flush=True)
            rows[name] = measure(paths[name], folder, expected, scores[name])
    with output.open("x", encoding="utf-8", newline="\n") as stream:
        for name, row in rows.items():
            print(json.dumps({"name": name, **row}, allow_nan=False, separators=(",", ":")), file=stream)


if __name__ == "__main__":
    main(*map(Path, sys.argv[1:]))
