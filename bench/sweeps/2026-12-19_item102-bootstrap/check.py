# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check the recorded negative controls. No board-wide negative labels."""
import argparse
from collections import Counter, defaultdict
import csv
from hashlib import sha256
from pathlib import Path
import re
import runpy

import pcbnew

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
REPLAY = runpy.run_path(str(HERE.parent / "2026-12-19_item102-labels/replay.py"))
DEMOS = (
    "complex_hierarchy/complex_hierarchy", "ecc83/ecc83-pp", "interf_u/interf_u",
    "kit-dev-coldfire-xilinx_5213/kit-dev-coldfire-xilinx_5213",
    "multichannel/multichannel_mixer-unrouted", "pic_programmer/pic_programmer",
    "stickhub/StickHub", "video/video",
)


def controls(paths):
    text = (HERE / "expected.tsv").read_text(encoding="utf-8")
    if sha256(text.encode()).hexdigest() != "0556a8e5df2d7b9ecc8bfe43f0a4fe2728729aa352ed3b597835508a5a904a43":
        raise ValueError("The recorded connections changed")
    rows = defaultdict(list)
    for board, kind, subject, peers, expected in list(csv.reader(text.splitlines(), delimiter="\t"))[1:]:
        if board not in paths or expected != "none":
            raise ValueError((board, subject, expected))
        rows[board].append((kind, subject, peers.split(",")))
    return rows


HINT = re.compile(r"boot|bst|boost|^(bs|vb|hb)[0-9]*(_[a-z0-9]+)?$", re.IGNORECASE)


def verify_pads(path, rows, counts):
    board = pcbnew.LoadBoard(str(path))
    pads = defaultdict(set)
    members = defaultdict(set)
    for fp in board.GetFootprints():
        for pad in fp.Pads():
            key = f"{fp.GetReference()}.{pad.GetNumber()}"
            net = pad.GetNetname()
            if pad.GetNumber():
                counts["numbered"] += 1
                fn = pad.GetPinFunction()
                counts["no_function"] += int(not fn)
                if HINT.search(fn) or HINT.search(net):
                    print("Inspect", path.stem, key, fn, net)
            if net:
                members[net].add(key)
                pads[key].add(net)

    def net_for(key):
        if len(pads[key]) != 1:
            raise ValueError(f"{path}: absent or ambiguous pad {key}")
        return next(iter(pads[key]))

    checked = []
    for kind, subject, peers in rows:
        if kind == "capacitor":
            nets = [net_for(f"{subject}.1"), net_for(f"{subject}.2")]
            if nets[0] == nets[1]:
                raise ValueError(f"{path}: shorted {subject}")
            for net, group in zip(nets, peers, strict=True):
                if any(net_for(pin) != net for pin in group.split("+")):
                    raise ValueError(f"{path}: wrong peers for {subject} on {net}")
        else:
            nets = [net_for(subject)]
            if members[nets[0]] != {subject, *peers} or any(net_for(pin) != nets[0] for pin in peers):
                raise ValueError(f"{path}: wrong net members for {subject}")
        checked.append((kind, subject, nets))
    return checked


def compare(board, checked, report):
    if report["schema_version"] != 1 or not report["nets"]:
        raise ValueError(f"{board}: unexpected or empty report")
    roles = {net["name"]: net["role"] for net in report["nets"]}
    relations = report.get("bootstrap", [])  # The writer omits an empty array.
    for kind, subject, nets in checked:
        for net in nets:
            if net not in roles:
                raise ValueError(f"{board}: missing net {net}")
        for pair in relations:
            if kind == "capacitor":
                hit = pair["cap_ref"] == subject
            else:
                hit = nets[0] in (pair["supply_net"], pair["switch_net"])
            if hit:
                raise ValueError(f"{board}: unexpected bootstrap for {subject}: {pair}")
        if kind == "switch":
            print(board, subject, nets[0], roles[nets[0]])
    return len(relations)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    parser.add_argument("demos", type=Path)
    args = parser.parse_args()
    if pcbnew.GetBuildVersion() != "10.0.9":
        raise ValueError(pcbnew.GetBuildVersion())
    boards = [args.demos / (name + ".kicad_pcb") for name in DEMOS]
    boards.extend(sorted((ROOT / "bench/corpus/krt").glob("*.kicad_pcb"), key=lambda p: p.stem.lower()))
    REPLAY["check_inputs"](boards)
    paths = {path.stem: path for path in boards}
    rows = controls(paths)
    # Verify every control before the first prediction. Never send controls to the reader.
    counts = Counter()
    checked = {name: verify_pads(path, rows.get(name, []), counts) for name, path in paths.items()}
    print("Pad occurrences:", dict(counts))
    totals = Counter(kind for cases in checked.values() for kind, _, _ in cases)
    relations = 0
    for name, path in paths.items():
        report = REPLAY["infer"](args.exe.resolve(), path.resolve())
        relations += compare(name, checked[name], report)
    print(f"{len(paths)} boards, {relations} reported relations, {len(rows)} boards with controls")
    print("Negative controls passed:", dict(totals))


if __name__ == "__main__":
    main()
