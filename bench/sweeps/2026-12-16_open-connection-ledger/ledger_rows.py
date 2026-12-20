#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""One row per open connection, from a `tools/gap_report.py --json` file and the bench output
folder it was made from, with the facts of the pad the router explained.

Run with KiCad's Python:
  ledger_rows.py GAPS.json BENCH_OUT_DIR OUT.json OUT.csv

Each row is a connection KiCad counts open (off-board edges are left out, as the score leaves
them out), with gap_report's cause, how it was found and its group, and for every pad whose
explanation gap_report joined to it: the router's `--explain-unrouted` fields, the pad's
footprint, type and layer, the centre-to-centre pitch and copper gap to the nearest pad of
another number on the same footprint (gap_report's `fine_pitch` measure), the board's default
track + 2 x clearance, and `rows_from_edge`: how many pad pitches the pad's centre lies inside
the box of its footprint's pad centres (0 for the outer row of a ball grid and for every pad of
a part with pads on its rim only). Coordinates are KiCad's (y down), in mm.

A board with an error in GAPS.json, or a pad that cannot be found on the routed board, stops the
script: nothing is filled in.
"""
import csv
import json
import math
import os
from pathlib import Path
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "tools"))
import gap_report  # noqa: E402
import kicad_roundtrip as rt  # noqa: E402

PAD_TYPES = {"PAD_ATTRIB_SMD": "SMD", "PAD_ATTRIB_PTH": "PTH", "PAD_ATTRIB_NPTH": "NPTH", "PAD_ATTRIB_CONN": "CONN"}


def nearest_gap(pcbnew, pad, neighbours):
    """(pitch_um, gap_um) to the nearest pad of another number, as gap_report.fine_pitch measures."""
    pos = pad.GetPosition()
    pairs = [(math.hypot(q.GetPosition().x - pos.x, q.GetPosition().y - pos.y), q)
             for q in neighbours if q.GetNumber() != pad.GetNumber()]
    nearest = min((pair for pair in pairs if pair[0] > 1), key=lambda pair: pair[0], default=None)
    if nearest is None:
        return None, None
    pitch, other = nearest
    a, b = pad.GetBoundingBox(), other.GetBoundingBox()
    dx = max(0, max(a.GetLeft(), b.GetLeft()) - min(a.GetRight(), b.GetRight()))
    dy = max(0, max(a.GetTop(), b.GetTop()) - min(a.GetBottom(), b.GetBottom()))
    s, t = pad.GetSize(pcbnew.F_Cu), other.GetSize(pcbnew.F_Cu)
    gap = max(math.hypot(dx, dy), pitch - (min(s.x, s.y) + min(t.x, t.y)) / 2)
    return round(pitch / 1000), round(gap / 1000)


def rows_from_edge(part, pad, neighbours, pitch_um):
    """Pad pitches between the pad's centre and the nearest side of the box of the footprint's
    pad centres, in the footprint's own axes. None without a pitch."""
    if not pitch_um:
        return None
    angle = math.radians(part.GetOrientationDegrees())
    origin = part.GetPosition()

    def local(p):
        dx, dy = p.GetPosition().x - origin.x, p.GetPosition().y - origin.y
        return dx * math.cos(angle) - dy * math.sin(angle), dx * math.sin(angle) + dy * math.cos(angle)

    points = [local(p) for p in neighbours]
    x, y = local(pad)
    inside = min(x - min(px for px, _ in points), max(px for px, _ in points) - x,
                 y - min(py for _, py in points), max(py for _, py in points) - y)
    return int(round(inside / (pitch_um * 1000)))


def pad_facts(pcbnew, board, report, space, dsn_text):
    """{(net, "REF-PIN"): facts} for every pad of the routed board, keyed as gap_report keys them."""
    keyed, _, _ = gap_report.pad_evidence(pcbnew, board, report, space, dsn=dsn_text)
    types = {getattr(pcbnew, name): label for name, label in PAD_TYPES.items()}
    facts = {}
    for part in board.GetFootprints():
        neighbours = [pad for pad in part.Pads() if list(pad.GetLayerSet().CuStack())]
        for pad in neighbours:
            key, off = keyed[pad.m_Uuid.AsString()]
            pitch, gap = nearest_gap(pcbnew, pad, neighbours)
            layers = [board.GetLayerName(layer) for layer in pad.GetLayerSet().CuStack()]
            facts.setdefault(key, []).append(dict(
                ref=part.GetReference(), footprint=str(part.GetFPID().GetLibItemName()),
                pad_type=types[pad.GetAttribute()], pads_on_footprint=len(neighbours),
                pad_layers=layers[0] if len(layers) == 1 else "through",
                pitch_um=pitch, gap_um=gap, rows_from_edge=rows_from_edge(part, pad, neighbours, pitch),
                off_board=off))
    return facts


def explained(e, facts, space):
    found = facts.get((e["net"], e["pad"]))
    if not found:
        raise KeyError("pad %s of net %s is not on the routed board" % (e["pad"], e["net"]))
    out = dict(pad=e["pad"], kind=e.get("kind"), stage=e.get("stage"), cause=e["cause"], how=e["how"],
               fine_pitch=e.get("fine_pitch"), x_mm=e.get("x_mm"),
               y_mm=None if e.get("y_mm") is None else -e["y_mm"],
               conflict_cells=e.get("conflict_cells"), reverse_cells=e.get("reverse_cells"),
               path_mm=e.get("path_mm"), path_vias=e.get("path_vias"), max_history=e.get("max_history"),
               blockers=e.get("blockers"), copper_blockers=e.get("copper_blockers"),
               space_um=None if space is None else round(space / 1000),
               same_name_pads=len(found))
    out.update(found[0])
    return out


def board_rows(pcbnew, name, detail, folder):
    if "error" in detail:
        raise ValueError("%s: %s" % (name, detail["error"]))
    rows = []
    open_rows = [c for c in detail["connections"] if c["cause"] != "off-board"]
    open_rows += detail.get("additional_on_board_connections", [])
    if not open_rows:
        return rows
    report = json.loads((folder / (name + ".route.json")).read_text(encoding="utf-8"))
    dsn_text = (folder / (name + ".dsn")).read_text(encoding="utf-8")
    space = gap_report.track_space(dsn_text)
    board = pcbnew.LoadBoard(str(folder / (name + ".routed.kicad_pcb")))
    if board is None:
        raise ValueError("KiCad could not load the routed board of " + name)
    facts = pad_facts(pcbnew, board, report, space, dsn_text)
    for index, c in enumerate(open_rows, 1):
        joined = [c["explanation"]] if "explanation" in c else c.get("explanations", [])
        row = dict(board=name, n=index, net=c.get("net"), cause=c["cause"], how=c["how"], match=c["match"],
                   group=c["group"], stripped_pour_net=c["stripped_pour_net"],
                   endpoints=[e.get("description") for e in c.get("endpoints", [])],
                   pads=[explained(detail["explanations"][i], facts, space) for i in joined],
                   candidate_pads=[detail["explanations"][i]["pad"] for i in c.get("candidates", [])])
        rows.append(row)
    return rows


def csv_rows(rows):
    head = ["board", "n", "net", "cause", "how", "group", "stripped_pour_net", "match", "pad", "footprint",
            "pad_type", "pad_layers", "pitch_um", "gap_um", "space_um", "rows_from_edge", "kind", "conflict_cells",
            "reverse_cells", "path_mm", "path_vias", "max_history", "x_mm", "y_mm", "blockers", "stage",
            "endpoints"]
    yield head
    for r in rows:
        pads = r["pads"] or [{}]
        for p in pads:
            blockers = p.get("blockers")
            text = "" if blockers is None else "; ".join(
                "%s (%s/%s)" % (b["net"], b.get("cells"), b.get("reverse_cells")) for b in blockers)
            line = {**p, **r}  # the connection's cause, not the pad's, where both have the key
            line["blockers"] = text
            line["endpoints"] = " <-> ".join(str(e) for e in r["endpoints"])
            yield ["" if line.get(k) is None else line.get(k) for k in head]


def main(argv):
    if len(argv) != 5:
        print(__doc__, file=sys.stderr)
        return 64
    gaps = json.loads(Path(argv[1]).read_text(encoding="utf-8"))
    folder = Path(argv[2])
    pcbnew = rt._pcbnew()
    rows = []
    for name in sorted(gaps):
        rows += board_rows(pcbnew, name, gaps[name], folder)
    Path(argv[3]).write_text(json.dumps(rows, indent=1) + "\n", encoding="utf-8")
    with open(argv[4], "w", encoding="utf-8", newline="") as f:
        csv.writer(f, lineterminator="\n").writerows(csv_rows(rows))
    print("%d open connections on %d boards" % (len(rows), len({r["board"] for r in rows})))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
