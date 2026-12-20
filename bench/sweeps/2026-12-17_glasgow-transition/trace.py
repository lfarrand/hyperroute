# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Print the KiCad groups and the gap ledger for Glasgow +3V3. Use KiCad Python."""
import hashlib
import json
from collections import Counter
from pathlib import Path
import sys

import pcbnew

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools"))
import gap_report

NET = "+3V3"
NAME = "glasgow_revC"


def point(p):
    return [p.x / 1e6, p.y / 1e6]


def tree_groups(path, vias):
    """Include every layer of each through via in the four-layer Glasgow tree."""
    tree = path.read_text(encoding="utf-8").split("after layer-change reroute ")[1]
    groups = []
    transitions = []
    for line in tree.partition("\nafter ")[0].splitlines()[1:]:
        kind, name, *points = line.split()
        nodes = set(points)
        if kind == "conn":
            for a, b in zip(points, points[1:]):
                layer, xy = a.split(":")
                other, end = b.split(":")
                if layer == other:
                    continue
                if xy != end:
                    raise ValueError("A layer change moved the via center.")
                x, y = map(int, xy.split(","))
                transitions.append([[x / 1000, -y / 1000], "F.Cu", "B.Cu"])
                nodes.update(f"{l}:{xy}" for l in range(4))
        pads = {name} if kind == "pad" else set()
        for old in groups.copy():
            if nodes & old[0]:
                nodes.update(old[0])
                pads.update(old[1])
                groups.remove(old)
        groups.append((nodes, pads))
    if sorted(transitions) != vias:
        raise ValueError("The tree and KiCad disagree on via positions or spans.")
    return sorted(sorted(pads) for _, pads in groups)


def check_session(board, session):
    """Compare each segment and via with the KiCad import in 0.1 um units."""
    root, = gap_report._dsn_sexpr_parse(session)
    routes, = [r for r in root if isinstance(r, list) and r[0] == "routes"]
    if ["resolution", "um", "10"] not in routes:
        raise ValueError("The session must use 10 units per micrometer.")
    library, = [r for r in routes if isinstance(r, list) and r[0] == "library_out"]
    spans = {via[1]: [s[1][1] for s in via[2:] if s[0] == "shape"] for via in library[1:]}
    network, = [r for r in routes if isinstance(r, list) and r[0] == "network_out"]
    net, = [n for n in network[1:] if n[1] == NET]
    expected = []
    for item in net[2:]:
        if item[0] == "via":
            expected.append(("via", int(item[2]), int(item[3]), spans[item[1]]))
        elif item[0] == "wire":
            _, layer, width, *coords = item[1]
            pts = list(zip(map(int, coords[::2]), map(int, coords[1::2])))
            expected.extend((layer, int(width), a, b) for a, b in zip(pts, pts[1:]))
        else:
            raise ValueError(item)

    def xy(p):
        return p.x / 100, -p.y / 100

    actual = []
    for t in board.GetTracks():
        if t.GetNetname() != NET:
            continue
        if t.GetClass() == "PCB_VIA":
            layers = [board.GetLayerName(l) for l in t.GetLayerSet().CuStack()]
            actual.append(("via", *xy(t.GetPosition()), layers))
        else:
            actual.append((board.GetLayerName(t.GetLayer()), t.GetWidth() / 100, xy(t.GetStart()), xy(t.GetEnd())))
    if sorted(expected) != sorted(actual):
        raise ValueError("The session and KiCad disagree on the copper.")
    return len(actual)


def groups(board):
    board.BuildConnectivity()
    graph = board.GetConnectivity()
    pads = {p.m_Uuid.AsString(): p for p in board.GetPads() if p.GetNetname() == NET}
    tracks = {t.m_Uuid.AsString(): t for t in board.GetTracks() if t.GetNetname() == NET}
    items = pads | tracks
    seen = set()
    result = []
    for uid, obj in items.items():
        if uid in seen:
            continue
        peers = {t.m_Uuid.AsString() for t in graph.GetConnectedItems(obj)}
        group = (peers & items.keys()) | {uid}
        seen.update(group)
        refs = sorted(pads[u].GetParentFootprint().GetReference() + "-" + pads[u].GetNumber()
                      for u in group & pads.keys())
        row = dict(pads=refs, tracks=len(group & tracks.keys()))
        if not refs:
            row["copper"] = sorted([board.GetLayerName(tracks[u].GetLayer()), point(tracks[u].GetStart()),
                                    point(tracks[u].GetEnd())] for u in group)
        result.append(row)
    vias = [v for v in tracks.values() if v.GetClass() == "PCB_VIA"]
    return dict(board_open=graph.GetUnconnectedCount(False), groups=sorted(result, key=lambda g: g["pads"]),
                vias=sorted([point(v.GetPosition()), board.GetLayerName(v.TopLayer()),
                             board.GetLayerName(v.BottomLayer())] for v in vias))


def trace(folder):
    def file(ext):
        return folder / (NAME + ext)

    version = pcbnew.GetBuildVersion()
    if version != "10.0.9":
        raise ValueError(f"This replay needs KiCad 10.0.9. The Python module reports {version}.")
    board = pcbnew.LoadBoard(str(file(".kicad_pcb")))
    dsn = gap_report._dsn_sexpr_parse(file(".dsn").read_text(encoding="utf-8"))[0]
    network, = [x for x in dsn if isinstance(x, list) and x[0] == "network"]
    net, = [x for x in network if isinstance(x, list) and x[:2] == ["net", NET]]
    pins = sorted(net[2][1:])
    original = groups(pcbnew.LoadBoard(str(ROOT / "bench" / "corpus" / "krt" / (NAME + ".kicad_pcb"))))
    if (original != groups(board) or ["wiring"] not in dsn
            or [[pin] for pin in pins] != [g["pads"] for g in original["groups"]]):
        raise ValueError("The DSN and the stripped board must have the same isolated pads.")
    if not pcbnew.ImportSpecctraSES(board, str(file(".ses"))):
        raise RuntimeError("ImportSpecctraSES failed")
    count = check_session(board, file(".ses").read_text(encoding="utf-8"))
    imported = groups(board)
    saved = groups(pcbnew.LoadBoard(str(file(".routed.kicad_pcb"))))
    if imported != saved:
        raise ValueError("The groups or vias changed after the save.")
    gaps = json.loads(file(".gaps.json").read_text(encoding="utf-8"))
    report = json.loads(file(".route.json").read_text(encoding="utf-8"))
    detail, = [r for r in report["unrouted_details"] if r["net"] == NET]
    open_pads = sorted(e["pad"] for e in detail["explain"])

    def drc(ext):
        data = json.loads(file(ext).read_text(encoding="utf-8"))
        if data["kicad_version"] != version:
            raise ValueError(f"{file(ext)} reports KiCad {data['kicad_version']}. The Python module reports {version}.")
        return dict(signatures=[gap_report.rt.violation_signature(v) for v in data["violations"]],
                    open=len(data["unconnected_items"]))

    routed = drc(".routed.drc.json")
    new = gap_report.rt.new_violations(routed, drc(".unrouted.drc.json"))
    if not (imported["board_open"] == routed["open"] == len(gaps["connections"]) == sum(gaps["counts"].values())):
        raise ValueError("The graph, DRC and ledger disagree on the number of open edges.")
    ledger = []
    for row in gaps["connections"]:
        if row["net"] == NET:
            ledger.append(dict(cause=row["cause"], match=row["match"],
                               ends=[[e["description"], e["pos"]] for e in row["endpoints"]]))
    return dict(kicad_version=version, ses_sha256=hashlib.sha256(file(".ses").read_bytes()).hexdigest(), dsn_pads=pins,
                router_open_pads=open_pads, router_board_open=gaps["router_open"],
                matches=Counter(row["match"] for row in gaps["connections"]), new_violations=new,
                copper_items=count, imported=imported, ledger=ledger, counts=gaps["counts"],
                differences=gaps["net_count_differences"])


if __name__ == "__main__":
    report = trace(Path(sys.argv[1]))
    if len(sys.argv) > 2:
        if tree_groups(Path(sys.argv[2]), report["imported"]["vias"]) != [g["pads"] for g in report["imported"]["groups"]]:
            raise ValueError("The route tree and KiCad disagree on the groups.")
    print(json.dumps(report, indent=1))
    isolated = sorted(g["pads"][0] for g in report["imported"]["groups"] if len(g["pads"]) == 1)
    if report["router_open_pads"] != isolated:
        sys.exit("The router and KiCad disagree on the isolated pads.")
