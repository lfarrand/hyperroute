#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check the nine changed open counts in the saved synthetic video-4x pair."""
import argparse
from collections import Counter
import gzip
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

import pcbnew

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2] / "tools"))
import kicad_roundtrip as kr

STEM = "video-4x"
PAIR = json.loads((HERE / "video-4x-pair.json").read_bytes())
CHANGES = PAIR["comparison"]["changed_open_counts"]
CLEARANCE = 200_000  # nm, both classes in this project


def check(ok, detail):
    if not ok:
        raise ValueError(detail)


def verified(data, expected):
    digest = hashlib.sha256(data).hexdigest()
    check(digest == expected, f"Expected SHA-256 {expected}, got {digest}")
    return data


def session(run):
    data = gzip.decompress((HERE / run["session_file"]).read_bytes())
    return verified(data, run["session_sha256"]).decode()


def blocks(text):
    # Read only the two pinned SES files. Keep each whole net for DRC.
    return {name.strip('"'): block for block, name in re.findall(
        r"(^      \(net (.+)\n(?:        .+\n)*      \)\n)", text, re.M)}


def copper(block):
    # Convert tenths of a micrometre to KiCad board coordinates in nm.
    for line in block.splitlines()[1:-1]:
        fields = line.strip(" ()").split()
        if fields[0] == "via":
            size = re.fullmatch(r"Via\[0-3\]_(800|889):400_um", fields[1])
            check(size, line)
            point = (int(fields[2]) * 100, -int(fields[3]) * 100)
            yield "via", int(size[1]) * 1000, point, point
        else:
            check(fields[:2] == ["wire", "(path"] and len(fields) % 2 == 0, line)
            points = [(int(x) * 100, -int(y) * 100)
                      for x, y in zip(fields[4::2], fields[5::2])]
            for a, b in zip(points, points[1:]):
                yield fields[2], int(fields[3]) * 100, *sorted((a, b))


def compare(pieces, net, board):
    """Compare complete segments and through vias. All widths are even in nm."""
    nearest = None
    blocked = set()
    hits = {}
    shared = []
    for i, (layer, width, a, b) in enumerate(pieces):
        axis = pcbnew.SEG(*a, *b)
        # Both sessions have a nearest gap below 1 mm for each test net.
        # Include the two radii in the bounding box test.
        left, right = sorted((a[0], b[0]))
        low, high = sorted((a[1], b[1]))
        for other, items in board.items():
            if other == net:
                continue
            for side, diameter, c, d in items:
                if side != layer and "via" not in (layer, side):
                    continue
                radii = (width + diameter) // 2
                box = radii + 1_000_000
                if (c[0] > right + box or d[0] < left - box or
                        min(c[1], d[1]) > high + box or max(c[1], d[1]) < low - box):
                    continue
                gap = axis.Distance(pcbnew.SEG(*c, *d)) - radii
                nearest = gap if nearest is None else min(nearest, gap)
                if gap < CLEARANCE + 1000:
                    blocked.add(i)
                    hits[other] = min(gap, hits.get(other, gap))
                    if (layer, width, a, b) == (side, diameter, c, d):
                        shared.append([other, layer, width, *a, *b])
    check(nearest is not None and nearest < 1_000_000, net)
    return dict(min_gap_nm=nearest, affected_pieces=len(blocked),
                by_net_nm=hits, identical_pieces=sorted(shared))


def analyse(sessions):
    boards = {}
    for index, run in enumerate(PAIR["runs"]):
        arm = run["arm"]
        board = {n: list(copper(b)) for n, b in blocks(sessions[arm]).items()}
        check(len(board) == PAIR["comparison"]["net_blocks"][index], arm)
        boards[arm] = board
        counts = Counter(s[0] == "via" for items in board.values() for s in items)
        check((counts[False], counts[True]) == (run["segments"], run["vias"]), arm)
    result = {}
    for row in CHANGES:
        net = row["net"]
        source, target = ("rnd", "control") if row["control_open"] else ("control", "rnd")
        pieces = boards[source][net]
        original = compare(pieces, net, boards[source])
        swap = compare(pieces, net, boards[target])
        check(not original["by_net_nm"], net)
        check(set(swap["by_net_nm"]) <= set(PAIR["comparison"]["changed_copper_nets"]), net)
        result[net] = dict(source=source, source_min_gap_nm=original["min_gap_nm"],
                           pieces=len(pieces), target_pieces=len(boards[target].get(net, [])),
                           **swap)
    return result


def groups(path, names):
    board = pcbnew.LoadBoard(str(path))
    board.BuildConnectivity()
    links = board.GetConnectivity()
    result = {name: set() for name in names}
    for pad in board.GetPads():
        net = pad.GetNetname()
        if net in result:
            pads = [p for p in links.GetConnectedItems(pad) if p.GetClass() == "PAD"]
            labels = {(p.GetParentFootprint().GetReference(), p.GetNumber(),
                       p.GetPosition().x, p.GetPosition().y) for p in [pad, *pads]}
            result[net].add(tuple(sorted(":".join(map(str, key)) for key in labels)))
    return {net: sorted(map(list, parts)) for net, parts in result.items()}


def verify_imports(folder, work, sessions, results):
    """Check each net separately. Do not retain foreign copper between checks."""
    cli = subprocess.check_output(["kicad-cli", "version"], text=True).strip()
    check(cli == pcbnew.GetBuildVersion() == "10.0.9" and not kr.use_no_swig(), cli)
    for ext, key in [("dsn", "dsn"), ("kicad_pcb", "stripped_pcb"), ("kicad_pro", "project")]:
        name = f"{STEM}.{ext}"
        (work / name).write_bytes(verified((folder / name).read_bytes(), PAIR[key + "_sha256"]))
    rules = json.loads((work / f"{STEM}.kicad_pro").read_bytes())["net_settings"]["classes"]
    check({c["clearance"] for c in rules} == {CLEARANCE / 1e6}, rules)
    board = str(work / f"{STEM}.kicad_pcb")
    baseline = kr.drc(board, all_track_errors=True)

    def import_and_check(name, text):
        ses = work / (name + ".ses")
        ses.write_bytes(text.encode())
        out = str(work / (name + ".kicad_pcb"))
        kr.import_ses(board, str(ses), out)
        drc = kr.drc(out, all_track_errors=True)
        report = json.loads(Path(drc["report"]).read_bytes())
        check(report["kicad_version"] == cli, name)
        return out, drc, report["violations"]

    terminals = {}
    opens = {}
    for run in PAIR["runs"]:
        arm = run["arm"]
        path, drc, _ = import_and_check(arm, sessions[arm])
        check(drc["violations"] == run["after_drc"] and not kr.new_violations(drc, baseline), arm)
        check(drc["unconnected"] == run["kicad"]["unconnected"], arm)
        terminals[arm] = groups(path, results)
        opens[arm] = drc["unconnected"]
    keys = ("control_groups_split_by_rnd", "rnd_groups_split_by_control")
    splits = {row["net"]: row["parts"] for key in keys for row in PAIR["comparison"][key]}
    check(set(results) == set(splits), "Unexpected net list")
    for i, (net, row) in enumerate(results.items()):
        source = row["source"]
        target = "control" if source == "rnd" else "rnd"
        parts = splits[net]
        check(terminals[target][net] == sorted(parts), net)
        check(terminals[source][net] == [sorted(label for part in parts for label in part)], net)
        text = sessions[target]
        old = blocks(text).get(net)
        new = blocks(sessions[source])[net]
        if old:
            text = text.replace(old, new)
        else:
            text = text.replace("    (network_out\n", "    (network_out\n" + new)
        _, drc, errors = import_and_check(f"swap-{i}", text)
        check(drc["unconnected"] == opens[target] - 1, net)
        other = set()
        new_errors = Counter(kr.new_violations(drc, baseline))
        for error in errors:
            signature = kr.violation_signature(error)
            if not new_errors[signature]:
                continue
            new_errors[signature] -= 1
            nets = {kr.plain_net_name(m[1]) for item in error["items"]
                    if (m := kr._ITEM_NET.search(item["description"]))}
            check(kr.plain_net_name(net) in nets and len(nets) == 2, error)
            other.update(nets - {kr.plain_net_name(net)})
        expected = {kr.plain_net_name(n) for n, gap in row["by_net_nm"].items() if gap < CLEARANCE}
        check(other == expected, (net, other ^ expected))
        print(net, len(other), "conflicting nets,", len(kr.new_violations(drc, baseline)), "new errors")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--inputs", type=Path,
                        help="also check the exact DSN, PCB and project with KiCad")
    args = parser.parse_args()
    check(pcbnew.GetBuildVersion() == "10.0.9", pcbnew.GetBuildVersion())
    sessions = {run["arm"]: session(run) for run in PAIR["runs"]}
    results = analyse(sessions)
    expected = json.loads((HERE / "video-4x-netloss.json").read_bytes())
    check(results == expected, "Geometry differs from video-4x-netloss.json")
    print(f"Geometry matches for {len(results)} synthetic nets.")
    if args.inputs:
        with tempfile.TemporaryDirectory() as folder:
            verify_imports(args.inputs, Path(folder), sessions, results)


if __name__ == "__main__":
    main()
