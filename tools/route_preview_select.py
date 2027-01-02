# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Keep selected nets from a route preview on a saved KiCad board (item 471).

Capture Revision.read(path) before routing. Give RoutePreview the revision,
session_copper.changes in board net names, and nets with no changes. Supply
nonstandard pairs and copper dependencies as groups of net names. Read rows,
then call accept(names). An edit returns one Undo object. Discard returns None.
The caller must own the file during the final replacement, as for a file save.
"""
from collections import defaultdict
from copy import deepcopy
from dataclasses import dataclass
import math
import os
from pathlib import Path
import shutil
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from kicad_plugin import ordered_selection as ordered  # noqa: E402
import check_diff_pairs  # noqa: E402

preview, rt, ns = ordered.preview, ordered.rt, ordered.ns
RULES = (".kicad_pro", ".kicad_dru")


def _optional(path):
    try:
        return path.read_bytes()
    except FileNotFoundError:
        return None


@dataclass(frozen=True)
class Revision:
    path: Path
    board: bytes
    rules: tuple

    @classmethod
    def read(cls, path):
        path = Path(path).resolve()
        return cls(path, path.read_bytes(), tuple(_optional(path.with_suffix(s)) for s in RULES))

    def check(self):
        if any(_optional(self.path.with_suffix(s)) != data for s, data in zip(RULES, self.rules)):
            raise ValueError("Stale preview. The design rules changed.")
        if _optional(self.path) != self.board:
            raise ValueError("Stale preview. The board changed.")

    def _replace(self, data):
        # Use the same file system. Check again after DRC and the temporary write.
        with tempfile.TemporaryDirectory(dir=self.path.parent) as folder:
            staged = Path(folder) / self.path.name
            staged.write_bytes(data)
            shutil.copymode(self.path, staged)
            self.check()
            os.replace(staged, self.path)


@dataclass(frozen=True)
class Undo:
    accepted: Revision
    original: bytes

    def undo(self):
        self.accepted._replace(self.original)


def _inspect(revision, candidate):
    # KiCad saves fills and can rewrite unrelated text. Only the two check
    # copies get that rewrite. The edit uses the exact delta on the original.
    with tempfile.TemporaryDirectory(prefix="hr-select-") as folder:
        before = Path(folder) / "original.kicad_pcb"
        after = Path(folder) / "candidate.kicad_pcb"
        before.write_bytes(revision.board)
        for suffix, data in zip(RULES, revision.rules):
            if data is not None:
                before.with_suffix(suffix).write_bytes(data)
        after.write_bytes(candidate)
        result = preview.prepare_kicad_preview_artifacts(
            str(before), str(Path(folder) / "check"), after_src_path=str(after), refill_zones=True)
    if not result["zones_refilled"] or result["verification_errors"]:
        raise ValueError("Incomplete preview checks. " + "; ".join(result["verification_errors"]))
    return result


def _opens(drc):
    items = drc["unconnected_items"]
    counts = rt.open_nets(items)
    if ns.open_count(items) is None or "" in counts:
        raise ValueError("KiCad did not identify all open connections.")
    return counts


def _verify(result, selected, expected_opens, expected_groups):
    before, after = result["before_drc"], result["after_drc"]
    new, audit = rt.drc_comparison({"drc": after, "unrouted_baseline": before}, records=True)
    if new is None:
        raise ValueError("Incomplete KiCad DRC evidence: " + " ".join(audit["reasons"]))
    if new:
        raise ValueError("New DRC violations: " + ", ".join(rt.violation_signature(v) for v in new))
    base, final = result["before_snapshot"], result["after_snapshot"]
    ok, issues = preview.cs._check_pad_identity_preservation(base["pads"], final["pads"])
    if not ok:
        raise ValueError("; ".join(issues))
    old, current = _opens(before), _opens(after)
    for net, count in current.items():
        if count > old.get(net, 0) or (net in selected and count > expected_opens.get(net, 0)):
            raise ValueError("More open connections on " + net)
    groups = final["pad_groups_by_net"]
    # Equal totals can hide the loss of one connection and the gain of another.
    promised = {n: g for n, g in expected_groups.items() if n in selected}
    for source in (base["pad_groups_by_net"], promised):
        for net, previous in source.items():
            if net not in groups or preview.cs.diff_pad_groups(previous, groups[net])["split_groups"]:
                raise ValueError("Lost pad connection on " + net)


def _group(names, known, pair=False):
    members = frozenset(names)
    if (isinstance(names, str) or len(members) < 2 or not members <= known
            or (pair and len(members) != 2)):
        raise ValueError("Invalid pair or dependent copper group")
    return members


class RoutePreview:
    def __init__(self, revision, changes, *, nets=(), pairs=(), dependencies=()):
        revision.check()
        self._original = revision
        self._board = ns.parse_board(revision.board.decode("utf-8"))
        known = set(self._board["net_to_classes"]) | set(self._board["nets_by_name"])
        known.discard("")
        if changes.get("skipped"):
            raise ValueError("Incomplete session: " + "; ".join(changes["skipped"]))
        self._changes = {key: deepcopy(list(changes.get(key, ()))) for key in ("add", "remove")}
        added = defaultdict(list)
        for item in self._changes["add"]:
            added[item["net"]].append(item)
        self._nets = set(nets) | set(added) | {i["net"] for i in self._changes["remove"]}
        if isinstance(nets, str) or not self._nets <= known:
            raise ValueError("Unknown preview net")
        # The session and the DRC report use different escaping conventions.
        for spelling in (ns._dsn_net_name, rt.plain_net_name):
            if len({spelling(n) for n in known}) != len(known):
                raise ValueError("Ambiguous board net names")

        self._pairs = {_group(p, known, pair=True) for p in pairs}
        for row in check_diff_pairs.candidates({"nets": known, "pairs": []}):
            if not row["missing"]:
                self._pairs.add(frozenset((row["net_p"], row["net_n"])))
        self._dependencies = {_group(g, known) for g in dependencies}
        result = _inspect(revision, self._build(self._nets))
        self._opens = _opens(result["after_drc"])
        self._groups = result["after_snapshot"]["pad_groups_by_net"]
        self.rows = []
        for net in sorted(self._nets):
            count = self._opens.get(rt.plain_net_name(net), 0)
            items = added[net]
            self.rows.append({
                "net": net,
                "status": "routed" if not count else "partial" if items else "open",
                "open_connections": count,
                "added_length_mm": math.fsum(math.dist(i["start"], i["end"]) for i in items
                                             if i["kind"] == "track") / 1_000_000,
                "via_count": sum(i["kind"] == "via" for i in items),
                "pair_mates": sorted(m for p in self._pairs if net in p for m in p if m != net),
                "dependent_groups": sorted(sorted(g) for g in self._dependencies if net in g),
            })

    def _build(self, selected):
        subset = {key: [i for i in items if i["net"] in selected]
                  for key, items in self._changes.items()}
        text = preview._native_changes(self._board, subset)
        if ordered._locked(ns.parse_board(text), selected) != ordered._locked(self._board, selected):
            raise ValueError("The candidate changed copper outside the selection.")
        return text.encode("utf-8")

    def candidate(self, names):
        """Return the unverified board bytes. Only accept() can write the board."""
        selected = frozenset(names)
        if isinstance(names, str) or not selected <= self._nets:
            raise ValueError("Select nets from this preview")
        for group in self._pairs | self._dependencies:
            if selected & group and not group <= selected:
                raise ValueError("Select or discard together: " + ", ".join(sorted(group)))
        return self._build(selected)

    def accept(self, names):
        if isinstance(names, str):
            raise ValueError("Expected a collection of net names")
        selected = frozenset(names)
        if not selected:
            return None
        original = self._original
        original.check()
        data = self.candidate(selected)
        if data == original.board:
            return None
        result = _inspect(original, data)
        _verify(result, {rt.plain_net_name(n) for n in selected}, self._opens, self._groups)
        original._replace(data)
        return Undo(Revision(original.path, data, original.rules), original.board)
