# SPDX-License-Identifier: AGPL-3.0-or-later
"""Replay the four item 98 sessions and check one local change to video."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import shutil
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2] / "tools"))
import kicad_roundtrip as rt

VIDEO_SHA256 = "70a3cdab5832ff5b85a026dd33b39c50665904ff865c9d0f8b561e9e79015e63"


def require(ok, message):
    if not ok:
        raise ValueError(message)


def groups(board, net):
    """Count separate groups of pads. One zone UUID can occur in many groups."""
    seen = set()
    result = []
    connectivity = board.GetConnectivity()
    labels = {}
    for pad in board.GetPads():
        if pad.GetNetname() == net:
            labels[pad.m_Uuid.AsString()] = pad.GetParentFootprint().GetReference() + "-" + pad.GetNumber()
    counts = Counter(labels.values())
    for pad in board.GetPads():
        if pad.GetNetname() != net or pad.m_Uuid.AsString() in seen:
            continue
        items = list(connectivity.GetConnectedItems(pad))
        pads = [x for x in items if x.GetClass() == "PAD"]
        ids = {x.m_Uuid.AsString() for x in pads}
        require(pad.m_Uuid.AsString() in ids and not ids & seen, f"{net}: invalid pad group")
        seen.update(ids)
        names = sorted(labels[i] if counts[labels[i]] == 1 else labels[i] + "@" + i for i in ids)
        result.append(dict(pads=names, vias=sum(x.GetClass() == "PCB_VIA" for x in items),
                           zone=any(x.GetClass() == "ZONE" for x in items)))
    return sorted(result, key=lambda group: (-len(group["pads"]), group["pads"]))


def repair(session):
    require(hashlib.sha256(session).hexdigest() == VIDEO_SHA256, "wrong session for video repair")
    # Only the video session checked by replay(). Units are 0.1 um, Y increases upwards.
    start = b"(net /X_IRQ\n"
    require(session.count(start) == 1, "expected a single /X_IRQ net")
    path = (b"        (wire (path top_copper 2000  1354300 -1032900  1354300 -1057200"
            b"  1350900 -1060600  1350900 -1078000  1362000 -1089100  1362000 -1120000"
            b"  1360800 -1121200  1360800 -1143150))\n")
    return session.replace(start, start + path)


def replay(k, folder, row, work, fix=False):
    name = row["board"]
    session = (folder / (name + ".ses")).read_bytes()
    require(hashlib.sha256(session).hexdigest() == row["session_sha256"], f"{name}: wrong session")
    expected = row["kicad_opens"].copy()
    if fix:
        require(name == "video" and row["mode"] == "after", "wrong case for repair")
        session = repair(session)
        require(expected.pop("/X_IRQ") == 1, "expected one open on /X_IRQ")

    source = folder / (name + ".kicad_pcb")
    copy = work / source.name
    require(source.with_suffix(".kicad_pro").is_file(), f"{name}: missing project")
    shutil.copyfile(source, copy)
    rt.copy_project_rules(str(source), str(copy))
    ses = work / (name + ".ses")
    ses.write_bytes(session)
    routed = work / (name + ".routed.kicad_pcb")
    rt.import_ses(str(copy), str(ses), str(routed), reader=rt.BoardReader(False))
    drc = rt.drc(str(routed), refill=True, all_track_errors=True)
    require(not drc["violations"], f"{name}: {drc['violation_types']}")
    require(drc["unconnected_nets"] == expected, f"{name}: expected {expected}, got {drc['unconnected_nets']}")

    board = k.LoadBoard(str(routed))
    k.ZONE_FILLER(board).Fill(board.Zones())
    board.BuildConnectivity()
    total = board.GetConnectivity().GetUnconnectedCount(False)
    require(total == sum(expected.values()), f"{name}: unexpected total {total}")
    nets = set(row["excess_kicad_opens"])
    if name == "video":
        nets.add("/X_IRQ")
    details = {}
    for net in sorted(nets):
        parts = groups(board, net)
        require(len(parts) == expected.get(net, 0) + 1, f"{net}: group count differs from DRC")
        details[net] = parts
    return dict(board=name, mode="repair" if fix else row["mode"],
                session_sha256=hashlib.sha256(session).hexdigest(), opens=total,
                violations=drc["violations"], groups=details)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path)
    parser.add_argument("after", type=Path)
    args = parser.parse_args()
    version = rt.run_hidden(["kicad-cli", "version"], check=True, capture_output=True, text=True)
    k = rt._pcbnew()
    require(version.stdout.strip() == k.GetBuildVersion() == "10.0.9", "use KiCad 10.0.9")
    rows = json.loads((HERE.parent / "2026-12-18_item98-pour-layer-cost/retained.json").read_bytes())
    video = next(row for row in rows if row["board"] == "video" and row["mode"] == "after")
    results = []
    for row in rows:
        with tempfile.TemporaryDirectory() as work:
            results.append(replay(k, getattr(args, row["mode"]), row, Path(work)))
    original = results[rows.index(video)]["groups"]
    with tempfile.TemporaryDirectory() as work:
        fixed = replay(k, args.after, video, Path(work), fix=True)
    for net in ("GND", "+5V"):
        require(original[net] == fixed["groups"][net], f"{net} changed")
    results.append(fixed)
    print(json.dumps(results, indent=2))


if __name__ == "__main__":
    main()
