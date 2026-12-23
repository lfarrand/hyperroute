# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reproduce the item 112 supplement from the saved default runs of PR 278."""
import hashlib
import json
from pathlib import Path
import sys

import pcbnew

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools"))
import bench
import compare_routes
import kicad_roundtrip as kr


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def copper(board):
    items = []
    for t in board.GetTracks():
        start, end = sorted((tuple(t.GetStart()), tuple(t.GetEnd())))
        if t.GetClass() == "PCB_VIA":
            width = tuple(t.GetWidth(layer) for layer in t.GetLayerSet().Seq())
            detail = (t.TopLayer(), t.BottomLayer(), t.GetDrillValue())
        else:
            width = t.GetWidth()
            detail = tuple(t.GetMid()) if t.GetClass() == "PCB_ARC" else ()
        items.append((t.GetClass(), t.GetNetname(), start, end, t.GetLayer(), width, detail))
    return sorted(items)


def survey(folder, series, number, inputs, ledger):
    record = next((ROOT / "bench/history" / series).glob(number + "_*.json"))
    run = json.loads(record.read_text(encoding="utf-8"))
    rows = {}
    for row in run["routers"]["hyperroute"]:
        name = row["board"]
        source = inputs[name]
        routed = folder / (name + ".routed.kicad_pcb")
        session = folder / (name + ".ses")
        if digest(session) != ledger[name]["ses_sha256"]:
            raise ValueError(f"{name} session differs from the item 94 ledger")
        replay = pcbnew.LoadBoard(str(folder / (name + ".kicad_pcb")))
        if not pcbnew.ImportSpecctraSES(replay, str(session)):
            raise ValueError(f"Cannot import {session}")
        if copper(replay) != copper(pcbnew.LoadBoard(str(routed))):
            raise ValueError(f"{name} routed copper differs from the saved session")
        for path, expected in ((source, row.get("original")), (routed, row)):
            counts = kr.copper_stats(str(path), reader=kr.BoardReader(False))
            expected = expected or dict(tracks=0, vias=0, track_mm=0)
            if any(counts[k] != expected[k] for k in counts):
                raise ValueError(f"{path} copper differs from {record.name}: {counts}")
        print(name, flush=True)
        rows[name] = {"designer_sha256": digest(source), "routed_sha256": digest(routed),
                      "ses_sha256": digest(session),
                      "designer_parity": compare_routes.designer_parity(source, routed)}
    target = record.parent / "designer-parity" / record.name
    target.parent.mkdir(exist_ok=True)
    data = {"commit": run["commit"], "boards": rows}
    target.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8", newline="\n")


if __name__ == "__main__":
    if pcbnew.GetBuildVersion() != "10.0.9":
        raise SystemExit("Use KiCad 10.0.9")
    ledger_file = ROOT / "bench/sweeps/2026-12-19_item94-escape-lanes/results.json"
    ledger = {r["board"]: r for r in json.loads(ledger_file.read_text(encoding="utf-8"))}
    demos = {Path(path).stem: Path(path) for path in bench.demo_boards()}
    krt = {path.stem: path for path in (ROOT / "bench/corpus/krt").glob("*.kicad_pcb")}
    survey(Path(sys.argv[1]), "pc", "0034", demos, ledger)
    survey(Path(sys.argv[2]), "krt-boards", "0027", krt, ledger)
