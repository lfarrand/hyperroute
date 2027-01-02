# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Ordered partial routing for the KiCad IPC plugin (item 275).

Call route_selected(live, router, [{"net": "CLK", "priority": 10},
{"net_class": "Fast", "priority": 5}, {"region": [0, 0, 5000000, 2000000],
"priority": 1}]). Regions are closed rectangles in board nm. They select whole
nets by copper bounding box, including pads and zone outlines. Highest priority
wins on overlap. The job manifest is plugin metadata, not a C++ --plan file.
The CLI's --only-nets is a set, so each step gets one name and the previous
step's board. No lock flags or intermediate sessions are written to the editor.
"""
import hashlib
import json
from pathlib import Path
import sys
import tempfile

# The IPC actions import their siblings by name, also in an unpacked plugin.
sys.path.insert(0, str(Path(__file__).resolve().parent / "hyperroute_ipc"))
import hr_core  # noqa: E402
import route_preview as preview  # noqa: E402
import session_copper  # noqa: E402

rt = hr_core.rt
ns = rt._noswig()
UNDO_LABEL = "HyperRoute: route selected nets in priority order"


def _region_nets(board, box, copper):
    if (not isinstance(box, (tuple, list)) or len(box) != 4 or
            any(type(v) is not int for v in box) or box[0] >= box[2] or box[1] >= box[3]):
        raise ValueError("Expected a non-empty region [left, top, right, bottom] in nm")
    names = {name for name, (_, items, _) in copper.items()
             if name and any(ns._boxes_overlap_nm(item.box, box) for item in items)}
    for zone in board["zones"]:
        if (zone["net"] and not zone["is_rule_area"] and zone["outline"] and
                ns._boxes_overlap_nm(ns._bbox_of_polys([zone["outline"]]), box)):
            names.add(zone["net"])
    return names


def resolve_selection(board, selectors):
    """Resolve against kicad_noswig.parse_board. Reject stale selectors even in a mix."""
    classes = board["net_to_classes"]
    priorities = {}
    copper = None
    for rule in selectors:
        if not isinstance(rule, dict) or len(rule) != 2 or type(rule.get("priority")) is not int:
            raise ValueError("Each selector needs one target and an integer priority")
        if "region" in rule:
            if copper is None:
                copper = ns._copper_clusters(board)
            names = _region_nets(board, rule["region"], copper)
        elif "net" in rule and isinstance(rule["net"], str):
            names = {rule["net"]} & classes.keys()
        elif "net_class" in rule and isinstance(rule["net_class"], str):
            names = {name for name, members in classes.items() if rule["net_class"] in members}
        else:
            raise ValueError("Expected net, net_class or region")
        if not names:
            raise ValueError("Selector matches no nets: %r" % rule)
        for name in names:
            if not name.strip() or name != name.strip() or any(c in name for c in "\0\r\n"):
                raise ValueError("Net name cannot be represented in an --only-nets file")
            priorities[name] = max(rule["priority"], priorities.get(name, rule["priority"]))
    if not priorities:
        raise ValueError("Empty selection")
    # KiCad's DSN spelling changes a double quote to two apostrophes.
    # A collision would let a selected name refer to another net's copper.
    targets = {ns._dsn_net_name(n) for n in priorities}
    if len(targets) != len(priorities) or any(
            ns._dsn_net_name(n) in targets for n in classes if n not in priorities):
        raise ValueError("Ambiguous DSN net name in selection")
    return [{"net_name": n, "priority": priorities[n]}
            for n in sorted(priorities, key=lambda n: (-priorities[n], n))]


def _locked(board, selected):
    """Frame the actual item bytes. Keep duplicates, UUIDs, lock bits and zone fills."""
    records = []
    for group in ("tracks", "vias", "zones"):
        for item in board[group]:
            if item["net"] in selected or item.get("is_rule_area"):
                continue
            node = item["node"]
            records.append(board["text"][node.start:node.end].encode("utf-8"))
    digest = hashlib.sha256()
    for raw in sorted(records):
        digest.update(len(raw).to_bytes(8, "big"))
        digest.update(raw)
    return len(records), digest.hexdigest()


def _read(path):
    return ns.parse_board(path.read_bytes().decode("utf-8"), str(path))


def _route_one(router, path, name, step):
    step.mkdir()
    dsn, ses, report = (str(step / f) for f in ("job.dsn", "job.ses", "job.route.json"))
    rt.export_for_routing(str(path), dsn, keep_pours=True, reader=rt.BoardReader(True))
    dsn_text = Path(dsn).read_text(encoding="utf-8")
    target = ns._dsn_net_name(name)
    if target not in session_copper.dsn_nets(dsn_text):
        raise ValueError("Net absent from DSN: " + name)
    names = step / "nets.txt"
    names.write_bytes((target + "\n").encode("utf-8"))
    kind, cmd = rt.router_command(router, dsn, ses, report, rt.project_rules(str(path)),
                                  ["--only-nets", "@" + str(names)])
    if kind != "hyperroute":
        raise ValueError("Ordered selection requires HyperRoute")
    proc = rt.run_hidden(cmd, capture_output=True, text=True)
    if proc.returncode not in (0, 2):
        raise RuntimeError("HyperRoute failed on %s (%d): %s" % (name, proc.returncode, proc.stderr))
    changes = session_copper.changes(dsn_text, Path(ses).read_text(encoding="utf-8"))
    if changes["skipped"]:
        raise ValueError("Incomplete session: " + "; ".join(changes["skipped"]))
    for item in changes["add"] + changes["remove"]:
        if item["net"] != target:
            raise ValueError("Router changed locked copper on " + item["net"])
        item["net"] = name
    return changes, target in json.loads(Path(report).read_bytes())["unrouted_nets"]


def route_selected(live, router, selectors):
    """Apply one LiveBoard commit. Already complete nets need no edits or Undo step."""
    with tempfile.TemporaryDirectory(prefix="hr-ordered-") as folder:
        work = Path(folder)
        path = work / "board.kicad_pcb"
        original = live.path()
        generation = preview.edit_generation(live)
        fingerprint = live.fingerprint()
        live.save_copy(str(path))
        state = preview.capture_board_state(live, original, str(path), board_fingerprint=fingerprint,
                                            initial_generation=generation)
        hr_core.bring_rules(original, str(path))
        board = _read(path)
        order = resolve_selection(board, selectors)
        names = [entry["net_name"] for entry in order]
        selected = set(names)
        locked = _locked(board, selected)
        before = rt.drc(str(path), refill=True)
        combined = {"add": [], "remove": []}
        opens = set()
        changed = set()
        for i, name in enumerate(names):
            changes, incomplete = _route_one(router, path, name, work / str(i))
            if incomplete:
                opens.add(name)
            if changes["add"] or changes["remove"]:
                changed.add(name)
            for key in combined:
                combined[key].extend(changes[key])
            path.write_bytes(preview._native_changes(board, changes).encode("utf-8"))
            board = _read(path)
            if _locked(board, selected) != locked:
                raise ValueError("Locked copper changed on the working copy")

        after = rt.drc(str(path), refill=True)
        if after["unconnected_truncated"] or "" in after["unconnected_nets"]:
            raise ValueError("KiCad did not identify all open nets")
        added, audit = rt.drc_comparison({"drc": after, "unrouted_baseline": before})
        if added is None:
            raise ValueError("KiCad DRC evidence was incomplete or reached a reporting limit: "
                             + " ".join(audit["reasons"]))
        if added:
            raise ValueError("Ordered routing introduced DRC violations")
        opens.update(n for n in names if rt.plain_net_name(n) in after["unconnected_nets"])
        create, remove, notes = live.plan(combined)
        if notes:
            raise ValueError("Incomplete IPC plan: " + "; ".join(notes))
        # LiveBoard.fingerprint deliberately omits zone fills. Check those bytes too.
        actual = work / "actual.kicad_pcb"
        live.save_copy(str(actual))
        current = preview.capture_board_state(live, original, str(actual))
        fresh, reasons = preview.compare_board_states(state, current)
        if not fresh:
            raise ValueError("Stale selection: " + "; ".join(reasons))
        if _locked(_read(actual), selected) != locked:
            raise ValueError("Locked copper changed before apply")
        live.apply(create, remove, UNDO_LABEL)
        live.save_copy(str(actual))
        count, digest = _locked(_read(actual), selected)
        if (count, digest) != locked:
            raise RuntimeError("Locked copper changed after apply. Undo the HyperRoute commit.")
        return {
            "plan": {"schema_version": 1, "order": order, "undo_label": UNDO_LABEL},
            "routed_nets": [n for n in names if n in changed and n not in opens],
            "open_nets": [n for n in names if n in opens],
            "unchanged_item_count": count,
            "before_sha256": locked[1],
            "after_sha256": digest,
        }
