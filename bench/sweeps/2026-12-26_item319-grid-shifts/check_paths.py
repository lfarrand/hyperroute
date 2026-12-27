# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Verify each item 319 candidate path on its own KiCad 10.0.9 board copy."""
from collections import Counter
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys

import pcbnew

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2] / "tools"))
import designer_replay as dr
import gridless_window_replay as g
import kicad_noswig as ns
import kicad_roundtrip as rt


def require(test, message):
    if not test:
        raise ValueError(message)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def pads(board, group, net):
    by_pos = {}
    for fp in board.GetFootprints():
        for pad in fp.Pads():
            if pad.GetNetname() == net:
                pos = pad.GetPosition()
                key = fp.GetReference(), pad.GetNumber(), pos.x, pos.y
                by_pos.setdefault(key, []).append(pad)
    keys = [(ref, pin, round(x * 1000), -round(y * 1000)) for ref, pin, x, y in group]
    require(keys and all(len(by_pos.get(key, [])) == 1 for key in keys), ("ambiguous pads", keys))
    return [by_pos[key][0] for key in keys]


def connected(board, conn):
    a, b = [pads(board, conn[k], conn["net"]) for k in ("pads_a", "pads_b")]
    targets = {p.m_Uuid.AsString() for p in b}
    return any(
        peer.m_Uuid.AsString() in targets
        for pad in a
        for peer in board.GetConnectivity().GetConnectedItems(pad)
    )


def drc(copy, report):
    subprocess.run(
        [
            "kicad-cli",
            "pcb",
            "drc",
            "--format",
            "json",
            "--severity-all",
            "--all-track-errors",
            "--output",
            str(report),
            str(copy),
        ],
        check=True,
        stdout=subprocess.DEVNULL,
    )
    data = json.loads(report.read_text(encoding="utf-8"))
    require(data["kicad_version"] == "10.0.9", "wrong DRC version")
    return {
        "signatures": [rt.violation_signature(v) for v in data["violations"]],
        "opens": ns.open_count(data["unconnected_items"]),
    }


def geometry(board):
    for t in board["tracks"]:
        require(t["kind"] == "segment", "expected straight tracks")
        yield dr._uuid(t), (
            t["net"],
            board["canonical_to_dsn"][t["layer"]],
            t["width_nm"],
            tuple(t["start_nm"]),
            tuple(t["end_nm"]),
        )
    for v in board["vias"]:
        yield dr._uuid(v), (
            v["net"],
            tuple(board["canonical_to_dsn"][l] for l in v["layers"]),
            v["size_nm"],
            v["drill_nm"],
            tuple(v["pos_nm"]),
        )


def clearance(source, copy, added, dsn, verifier, rules):
    board = dr.read_pcb(str(copy))
    copper = list(geometry(board))
    before = Counter(item for _, item in geometry(dr.read_pcb(str(source))))
    require(Counter(item for uid, item in copper if uid not in added) == before, "original copper changed")
    require({uid: item for uid, item in copper if uid in added} == added, "new copper changed")
    requests = []
    for uid, (net, layer, width, first, second) in copper:
        path = 1 if uid in added else "*"
        name = ns._dsn_net_name(net)
        if isinstance(layer, tuple):
            via = dict(
                x=second[0] / 1e6,
                y=second[1] / 1e6,
                layers=layer,
                diameter=width / 1e6,
                drill=first / 1e6,
            )
            requests.extend(dr._request(path, name, [], [via]))
        else:
            pts = [(x / 1e6, y / 1e6) for x, y in (first, second)]
            track = dict(layer=layer, width=width / 1e6, pts=pts)
            requests.extend(dr._request(path, name, [track], []))
    _, _, results = dr.run_verifier(verifier, dsn, rules, requests)
    return results[1]


def insert(board, conn, grid, layers, rule):
    net = conn["net"]
    code = pads(board, conn["pads_a"], net)[0].GetNetCode()
    added = {}
    for layer, width, *points in grid["wires"]:
        vertices = [(round(x * 1000), -round(y * 1000)) for x, y in points]
        for a, b in zip(vertices, vertices[1:]):
            track = pcbnew.PCB_TRACK(board)
            track.SetNetCode(code)
            track.SetLayer(board.GetLayerID(layers[layer]))
            track.SetWidth(round(width * 1000))
            track.SetStart(pcbnew.VECTOR2I(*a))
            track.SetEnd(pcbnew.VECTOR2I(*b))
            board.Add(track)
            added[track.m_Uuid.AsString()] = net, layers[layer], round(width * 1000), a, b
    for _, x, y in grid["via_sites"]:
        pos = round(x * 1000), -round(y * 1000)
        via = pcbnew.PCB_VIA(board)
        via.SetNetCode(code)
        via.SetViaType(pcbnew.VIATYPE_THROUGH)
        via.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu)
        via.SetPosition(pcbnew.VECTOR2I(*pos))
        via.SetWidth(round(rule["via"] * 1000))
        via.SetDrill(round(rule["drill"] * 1000))
        board.Add(via)
        added[via.m_Uuid.AsString()] = (
            net,
            (layers[0], layers[-1]),
            round(rule["via"] * 1000),
            round(rule["drill"] * 1000),
            pos,
        )
    require(added, "empty path")
    return added


def check(source, conn, grid, rules, verifier, dsn, work):
    work.mkdir(parents=True, exist_ok=True)
    copy = work / source.name
    shutil.copyfile(source, copy)
    rt.copy_project_rules(str(source), str(copy))
    require(rt.project_rules(str(copy)) == rules, "wrong project rules")
    board = pcbnew.LoadBoard(str(copy))
    require(not connected(board, conn), "originally connected")
    before = drc(copy, work / "before.json")
    layers, nets, _ = dr.run_verifier(verifier, dsn, rules, [])
    with rt.seeded_uuids(pcbnew, str(source)):
        added = insert(board, conn, grid, list(layers), nets[conn["dsn_net"]])
    require(pcbnew.SaveBoard(str(copy), board), "cannot save board copy")
    saved = pcbnew.LoadBoard(str(copy))
    checks = clearance(source, copy, added, dsn, verifier, rules)
    after = drc(copy, work / "after.json")
    delta = rt.new_violations(after, before)
    joined = connected(saved, conn)
    vias = len(grid["via_sites"])
    return dict(
        segments=len(added) - vias,
        vias=vias,
        connected_before=False,
        connected_after=joined,
        opens_before=before["opens"],
        opens_after=after["opens"],
        exact=checks,
        violations_before=len(before["signatures"]),
        violations_after=len(after["signatures"]),
        new_violations=delta,
        accepted=joined and not delta and checks == {"margin": [], "rule": [], "copper": []},
    )


def _ends_match(conn, entry):
    if sorted(conn["ends"].split(" <-> ")) == sorted(entry["ends"].split(" <-> ")):
        return True
    res = entry.get("anchor_resolution")
    if not res:
        return False
    expected = entry["ends"].replace(res["item240_end"], res["drc_end"], 1)
    return sorted(conn["ends"].split(" <-> ")) == sorted(expected.split(" <-> "))


def main(record, verifier, out, runs):
    cli = subprocess.check_output(["kicad-cli", "version"], text=True).strip()
    api = pcbnew.GetBuildVersion()
    require(cli == api.split("-")[0] == "10.0.9", "use KiCad 10.0.9 for the CLI and Python")
    data = json.loads(record.read_text(encoding="utf-8"))
    proofs = []
    for b in data["boards"]:
        name = b["board"]
        rows = [(c, mode) for c in b["connections"] for mode in ("bare", "routed") if c[mode]["candidate_shifts"]]
        if not rows:
            continue
        (run,) = [p for p in runs if (p / (name + ".ses")).is_file()]
        dsn = run / (name + ".dsn")
        require(digest(dsn) == b["dsn_sha256"] and digest(run / (name + ".ses")) == b["session_sha256"], name)
        cs, _ = g.extract_open_connections_from_run(run, name)
        for c, mode in rows:
            (conn,) = [r for r in cs if r["edge"] == c["source_edge"]]
            require(conn["net"] == c["net"] and _ends_match(conn, c), c["edge"])
            source = run / (name + (".routed" if mode == "routed" else "") + ".kicad_pcb")
            row = c[mode]
            require(row["grids"]["original"]["status"] == "exhausted", "original has no proof of exhaustion")
            shifts = {}
            for shift in row["candidate_shifts"]:
                grid = row["grids"][shift]
                require(grid["comparable"] and grid["status"] == "verified_grid", "unverified candidate")
                folder = out / name / mode / str(c["edge"]) / shift
                shifts[shift] = check(source, conn, grid, b["rules"], verifier, dsn, folder)
            proofs.append(
                dict(
                    board=name,
                    edge=c["edge"],
                    net=c["net"],
                    ends=c["ends"],
                    mode=mode,
                    source_sha256=digest(source),
                    shifts=shifts,
                    accepted=any(s["accepted"] for s in shifts.values()),
                )
            )
    counts = {m: sum(p["accepted"] and p["mode"] == m for p in proofs) for m in ("bare", "routed")}
    print(json.dumps(dict(cli=cli, pcbnew=api, proofs=proofs, verified_connections=counts), indent=2))


if __name__ == "__main__":
    main(*map(Path, sys.argv[1:4]), list(map(Path, sys.argv[4:])))
