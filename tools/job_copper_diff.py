#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Audit one job from independent KiCad board copies, including unsaved edits.

Use capture_live(live) before Apply, after Apply and after the editor's Undo.
Pass the snapshots to job_report. For saved copies, run this file with
BEFORE AFTER [UNDO] [--net NAME ...] [--json]. No board is written in place.
"""

import argparse
from collections import Counter
from dataclasses import asdict, dataclass
import hashlib
import json
from pathlib import Path
import tempfile

import kicad_noswig as pcb


@dataclass(frozen=True, order=True)
class Copper:
    net: str
    kind: str
    uuid: str
    data: str
    footprint: str = ""


@dataclass(frozen=True)
class Snapshot:
    sha256: str
    state_sha256: str
    copper: tuple


def format_json(report):
    return json.dumps(report, sort_keys=True, separators=(",", ":"), ensure_ascii=False)


def _digest(value):
    return hashlib.sha256(format_json(value).encode("utf-8")).hexdigest()


def _canonical(node):
    # Keep exact tokens, including layer spans, arc midpoints and filled polygons.
    # Preserve the order of coordinates, stackup layers and polygon vertices.
    if node.is_list:
        return "(" + " ".join(map(_canonical, node.items)) + ")"
    return pcb._quote_kicad_str(node.value) if node.quoted else node.value


def _uuid(node):
    key = node.find("uuid") or node.find("tstamp")
    return key.atom(1) if key else ""


def snapshot(text):
    """Hash the whole board, independent of whitespace and top-level item order.

    Board settings, footprints, pads, edges and other non-routing records have
    their own digest so that even a mismatch with no track edits is explicit.
    """
    roots = pcb.parse_sexpr(text)
    if len(roots) != 1 or roots[0].head != "kicad_pcb":
        raise ValueError("expected one kicad_pcb board")
    board = roots[0]
    nets = {int(n.atom(1)): n.atom(2) for n in board.find_all("net")
            if len(n.items) == 3 and n.atom(1).isdigit()}
    kinds = {"segment": "track", "arc": "arc", "via": "via", "zone": "zone"}
    copper, state = [], []
    ids = set()

    def add(node, parent=""):
        uid = _uuid(node)
        if uid and uid in ids:
            raise ValueError(f"duplicate copper UUID {uid}")
        if uid:
            ids.add(uid)
        name = node.find("net_name")
        net = pcb.read_net(node.find("net"), nets, net_name=name.atom(1) if name else None,
                           where=uid or node.head)
        copper.append(Copper(net or "", kinds[node.head], uid, _canonical(node), parent))

    for item in board.items[1:]:
        if item.head in kinds:
            add(item)
        elif item.head == "footprint" and item.find("zone"):
            # Keep the association with the parent even for an old anonymous footprint.
            body = "(" + " ".join(_canonical(n) for n in item.items if n.head != "zone") + ")"
            state.append(body)
            for zone in item.find_all("zone"):
                add(zone, _uuid(item) or _digest(body))
        else:
            state.append(_canonical(item))
    state_hash = _digest(sorted(state))
    items = tuple(sorted(copper))
    return Snapshot(_digest([state_hash, [asdict(c) for c in items]]), state_hash, items)


def capture_live(live):
    """Read the same save_copy interface as route_preview, never the last disk save."""
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "job.kicad_pcb"
        live.save_copy(str(path))
        return snapshot(path.read_text(encoding="utf-8"))


def copper_diff(before, after, expected_nets=None):
    """Pair only stable identities. Anonymous items use exact multiset subtraction.

    A net reassignment appears under both names. A replacement with a new UUID
    is a removal and an addition, even if its geometry did not move.
    """
    old, new = Counter(before.copper), Counter(after.copper)
    removed = sorted((old - new).elements())
    added = sorted((new - old).elements())
    pairs = {item.uuid: item for item in added if item.uuid}
    by_net = {}

    def group(net):
        return by_net.setdefault(net, {"added": [], "removed": [], "changed": []})

    for item in removed:
        replacement = pairs.pop(item.uuid, None)
        if replacement is None:
            group(item.net)["removed"].append(asdict(item))
        else:
            change = {"before": asdict(item), "after": asdict(replacement)}
            for net in sorted({item.net, replacement.net}):
                group(net)["changed"].append(change)
    for item in added:
        if not item.uuid or item.uuid in pairs:
            group(item.net)["added"].append(asdict(item))
    if isinstance(expected_nets, str):
        expected_nets = [expected_nets]
    unexpected = [] if expected_nets is None else sorted(set(by_net).difference(expected_nets))
    return {"by_net": dict(sorted(by_net.items())), "unexpected_nets": unexpected,
            "board_state_changed": before.state_sha256 != after.state_sha256}


def verify_undo(before, undone):
    residual = copper_diff(before, undone)
    restored = before.sha256 == undone.sha256
    return {"undo_sha256": undone.sha256, "undo_restored": restored,
            "error": None if restored else "Undo did not restore the board",
            "residual": residual}


def job_report(before, after, *, expected_nets=None, undo=None):
    report = {"before_sha256": before.sha256, "after_sha256": after.sha256,
              **copper_diff(before, after, expected_nets)}
    if undo is not None:
        report.update(verify_undo(before, undo))
    return report


def _describe(item):
    label = item["kind"] + " " + (item["uuid"] or item["data"])
    if item["footprint"]:
        label += " in footprint " + item["footprint"]
    return label


def _summary(diff):
    if diff["board_state_changed"]:
        yield "Board state outside the listed copper changed."
    for net, edits in sorted(diff["by_net"].items()):
        label = " (unexpected)" if net in diff["unexpected_nets"] else ""
        yield f"Net {format_json(net)}{label}"
        for action in ("added", "removed", "changed"):
            for edit in edits[action]:
                if action == "changed":
                    old, new = edit["before"], edit["after"]
                    if old["net"] != new["net"] or _describe(old) != _describe(new):
                        yield (f"  changed {_describe(old)} on {format_json(old['net'])}"
                               f" -> {_describe(new)} on {format_json(new['net'])}")
                    else:
                        yield f"  changed {_describe(old)}"
                    # Keep large zone fills in the JSON report only.
                    if old["kind"] != "zone" and new["kind"] != "zone":
                        yield f"    {old['data']} -> {new['data']}"
                else:
                    yield f"  {action} {_describe(edit)}"


def format_summary(report):
    lines = ["Before " + report["before_sha256"], "After  " + report["after_sha256"]]
    if not report["by_net"]:
        lines.append("No changes to tracks, arcs, vias or zones.")
    lines.extend(_summary(report))
    if "undo_restored" in report:
        lines.append("Undo   " + report["undo_sha256"])
        lines.append("ERROR " + report["error"] if report["error"] else "Undo restored the board.")
        lines.extend(_summary(report["residual"]))
    return "\n".join(lines)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path)
    parser.add_argument("after", type=Path)
    parser.add_argument("undo", type=Path, nargs="?")
    parser.add_argument("--net", action="append", help="expected net (repeat for each net)")
    parser.add_argument("--json", action="store_true")
    args = parser.parse_args(argv)

    def load(path):
        return snapshot(path.read_text(encoding="utf-8"))

    report = job_report(load(args.before), load(args.after), expected_nets=args.net,
                        undo=load(args.undo) if args.undo else None)
    print(format_json(report) if args.json else format_summary(report))
    return int(bool(report.get("error")))


if __name__ == "__main__":
    raise SystemExit(main())
