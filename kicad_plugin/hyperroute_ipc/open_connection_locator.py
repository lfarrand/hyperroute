# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Display-only open connections from a HyperRoute --explain-unrouted report.

All points and boxes use KiCad millimetres (Y down). The CLI gives one DSN
pin and a diagnostic point, which can be the first conflict, not the pad.
Supply the editor snapshot for physical pad positions and layers. For nets
with more than two pads, targets[(net, source_pin)] can name a ratsnest
endpoint or a labelled representative of the joined tree.
"""
from collections import Counter
from dataclasses import asdict, dataclass
import json
import math
from typing import Optional, Tuple


__all__ = ("Blocker", "Box", "COLUMNS", "EditorLocator", "Locator", "Mark", "Pad", "Point",
           "Row", "Selection", "parse_report", "render_json", "render_text", "table_row")

Point = Tuple[float, float]
Box = Tuple[float, float, float, float]


@dataclass(frozen=True)
class Pad:
    name: str
    ref: str
    pin: str
    position: Optional[Point]
    layers: Tuple[str, ...]


@dataclass(frozen=True)
class Blocker:
    kind: str
    nets: Tuple[str, ...]
    layer: Optional[int]
    layer_name: str
    points: Tuple[Point, ...]
    id: str = ""
    ref: str = ""
    detail: str = ""


@dataclass(frozen=True)
class Row:
    net: str
    source: Optional[Pad]
    target: Optional[Pad]
    cause_code: str
    stage: str
    location: Optional[Point]
    blocking_nets: Tuple[Tuple[str, int, Optional[int]], ...]  # net, cells, reverse_cells
    objects: Tuple[Blocker, ...]
    status: str
    reason: Optional[str]
    proof_scope: str
    window: Optional[Box]
    candidates: Optional[int]

    @property
    def proof_label(self):
        if self.proof_scope == "window":
            count = self.candidates if self.candidates is not None else "the tested"
            return f"no solution among {count} candidates in this window {self.window} mm"
        if self.proof_scope == "bare_board":
            return "no path on the bare board"
        return "Proof scope unknown"


def _number(value):
    return type(value) in (int, float) and math.isfinite(value)


def _point(data, x="x_um", y="y_um", scale=1000):
    if _number(data.get(x)) and _number(data.get(y)):
        return data[x] / scale, -data[y] / scale
    return None


def _proof(entry, core):
    # v1 has no scope field. Status and both flags together define the
    # proof. Even a bare-board proof or a no_core result can carry a box.
    status = core.get("status")
    bare = core.get("bare_board_proven")
    has_core = core.get("has_core")
    unknown = ("unknown", None)
    if core.get("schema_version") != "unrouted_explain.v1":
        return unknown
    if status == "bare_board_no_path" and bare is True and has_core is False:
        scope, box = "bare_board", None
    elif status == "window_unsat_core" and bare is False and has_core is True:
        window = core.get("window")
        if not isinstance(window, dict):
            return unknown
        a = _point(window, "x0_um", "y0_um")
        b = _point(window, "x1_um", "y1_um")
        if not a or not b or a[0] > b[0] or a[1] < b[1]:
            return unknown
        scope, box = "window", (a[0], b[1], b[0], a[1])
    else:
        return unknown
    for record in (entry, core):
        if any(record.get(key, scope) != scope for key in ("scope", "proof_scope")):
            return unknown
    return scope, box


def _blocker(item):
    kind = item.get("class") or item["kind"]
    nets = item.get("nets") or ([item["net"]] if item.get("net") else [])
    start = _point(item)
    end = _point(item, "x2_um", "y2_um") if kind == "track" else None
    points = tuple(pt for pt in (start, end) if pt is not None)
    return Blocker(kind, tuple(sorted(nets)), item.get("layer"), item.get("layer_name", ""),
                   points, item.get("id", ""), item.get("ref", ""), item.get("detail", ""))


def _pad_index(snapshot):
    by_net = {}
    for item in snapshot.get("pads", ()):
        ref, pin = item["ref"], str(item["pad_number"])
        name = item.get("dsn_pin") or (f"{ref}-{pin}" if ref else pin)
        x, y = item.get("x_nm"), item.get("y_nm")
        if _number(x) and _number(y):
            point = x / 1e6, y / 1e6
        else:
            x, y = item.get("x_mm"), item.get("y_mm")
            point = (x, y) if _number(x) and _number(y) else None
        layers = tuple(sorted(item.get("copper_layers") or item.get("layers") or ()))
        pads = by_net.setdefault(item["net"], {})
        # Repeated pad numbers need a disambiguated dsn_pin from the editor.
        pads[name] = None if name in pads else Pad(name, ref, pin, point, layers)
    return by_net


def _resolve(name, pads):
    if not name or name == "*":
        return None
    if pads.get(name):
        return pads[name]
    ref, _, pin = name.rpartition("-")
    return Pad(name, ref, pin, None, ())


def _pair(entry, net, pads, targets):
    source = _resolve(entry.get("pad"), pads)
    # A two-pad net has only one possible pair, even after an early stop.
    if len(pads) == 2 and all(pads.values()):
        first, second = sorted(pads)
        if source is None or source.name == first:
            return pads[first], pads[second]
        if source.name == second:
            return pads[second], pads[first]
    name = targets.get((net, source.name)) if source else None
    return source, _resolve(name, pads) if source and name != source.name else None


def parse_report(report, board_snapshot=None, targets=None):
    """Build immutable rows. Accept decoded JSON or the report JSON text."""
    if isinstance(report, (str, bytes)):
        report = json.loads(report)
    return _parse_rows(report, _pad_index(board_snapshot or {}), targets or {})


def _parse_rows(report, index, targets):
    rows = []
    for detail in report["unrouted_details"]:
        net = detail["net"]
        pads = index.get(net, {})
        entries = detail.get("explain") or ()
        # Preserve missing connections even when the search stopped early.
        for i in range(max(len(entries), detail.get("missing", 1))):
            entry = entries[i] if i < len(entries) else {}
            source, target = _pair(entry, net, pads, targets)
            core = entry.get("scoped_core")
            if not isinstance(core, dict):
                core = {}
            scope, window = _proof(entry, core)
            count = core.get("total_candidates_tried")
            if type(count) is not int or count < 0:
                count = None
            objects = tuple(_blocker(item) for key in ("bare_board_obstacles", "contended")
                            for item in core.get(key, ()))
            # Keep the CLI ranking (conflict count, then reverse conflict count).
            nets = tuple((b["net"], b["cells"], b.get("reverse_cells"))
                         for b in entry.get("blockers", ()))
            rows.append(Row(net, source, target, entry.get("cause_code") or entry.get("kind", ""),
                            entry.get("stage") or "; ".join(detail.get("reasons", ())),
                            _point(entry, "x_mm", "y_mm", 1), nets, objects,
                            core.get("status", ""), core.get("reason"), scope, window, count))
    return tuple(sorted(rows, key=lambda r: (r.net, r.source.name if r.source else "", r.cause_code)))


def render_json(rows):
    return json.dumps([dict(asdict(row), proof_label=row.proof_label) for row in rows],
                      sort_keys=True, ensure_ascii=False, allow_nan=False)


def render_text(rows):
    lines = []
    for row in rows:
        pair = " to ".join(pad.name if pad else "?" for pad in (row.source, row.target))
        blockers = [net for net, _, _ in row.blocking_nets]
        for obj in row.objects:
            blockers.append(" ".join(filter(None, (obj.kind, obj.id, "/".join(obj.nets), obj.layer_name))))
        lines.append(" | ".join((row.net, pair, row.cause_code, row.reason or "",
                                 ", ".join(blockers), row.proof_label)))
    return "\n".join(lines)


@dataclass(frozen=True)
class Mark:
    kind: str
    points: Tuple[Point, ...]
    layers: Tuple[str, ...]
    label: str


@dataclass(frozen=True)
class Selection:
    viewport: Optional[Box]
    marks: Tuple[Mark, ...]


class Locator:
    """Replace the transient selection on each click. No board or file handles."""

    def __init__(self, rows):
        self.rows = tuple(rows)
        self.selection = None

    def select(self, index):
        """Return the tight bounding box and marks. Select None to clear."""
        if index is None:
            self.selection = None
            return None
        if not 0 <= index < len(self.rows):
            raise IndexError(index)
        row = self.rows[index]
        marks = [Mark("pad", (pad.position,), pad.layers, pad.name)
                 for pad in (row.source, row.target) if pad and pad.position]
        for obj in row.objects:
            if obj.points:
                layers = (obj.layer_name,) if obj.layer_name else ()
                marks.append(Mark(obj.kind, obj.points, layers, obj.id or "/".join(obj.nets)))
        points = [point for mark in marks for point in mark.points]
        if row.location and row.location not in points:
            points.append(row.location)
            marks.append(Mark("diagnostic", (row.location,), (), row.net))
        if row.window:
            points.extend((row.window[:2], row.window[2:]))
        viewport = None
        if points:
            xs, ys = zip(*points)
            viewport = min(xs), min(ys), max(xs), max(ys)
        self.selection = Selection(viewport, tuple(marks))
        return self.selection


COLUMNS = ("Net", "From", "To", "Cause code", "Proof scope", "Blocking objects",
           "Where (mm)", "Stage", "Proof details")


def table_row(row, *, tree=False):
    counts = Counter(" ".join(filter(None, (obj.kind, obj.id, "/".join(obj.nets), obj.layer_name)))
                     for obj in row.objects)
    blockers = [label if n == 1 else f"{label} (x{n})" for label, n in counts.items()]
    blockers.extend("%s (%d%s)" % (net, cells, "; %d of its own" % reverse if reverse else "")
                    for net, cells, reverse in row.blocking_nets)
    where = row.location or (row.source and row.source.position)
    target = row.target.name if row.target else "?"
    return (row.net, row.source.name if row.source else "?", target + (" (tree)" if tree else ""),
            row.cause_code or "unknown", row.proof_scope, ", ".join(blockers),
            "%.3f, %.3f" % where if where else "", row.stage, row.proof_label)


def _tree_targets(report, by_net):
    """explain_net targets the joined tree. pad_reasons lists every unjoined on-board
    pad. Use a stable representative of that tree, never another open pad."""
    targets = {}
    for detail in report.get("unrouted_details", ()):
        net = detail["net"]
        net_pads = by_net.get(net, {})
        names = net_pads.keys()
        entries = detail.get("explain") or ()
        missing = {e.get("pad") for e in entries}
        if (len(names) > 2 and all(net_pads.values()) and len(missing) == detail.get("missing") == len(entries)
                and missing < names and not any(e.get("kind") == "plane fan-out" for e in entries)):
            representative = min(names - missing)
            for source in missing:
                targets[net, source] = representative
    return targets


def _uuid(item):
    node = item["node"].find("uuid")
    return node.atom(1) if node else ""


def _blocking_ids(board, obj):
    """Only match existing objects. Candidate copper and grid cells stay in the overlay."""
    if not obj.points:
        return
    points = [(round(x * 1e6), round(y * 1e6)) for x, y in obj.points]

    def near(a, b):
        # DSN export rounds coordinates to about six significant digits.
        return max(abs(a[0] - b[0]), abs(a[1] - b[1])) <= 1000

    layer = board["dsn_to_canonical"].get(obj.layer_name, obj.layer_name)
    if obj.kind == "track" and len(points) == 2:
        for t in board["tracks"]:
            if (t["kind"] == "segment" and t["net"] in obj.nets and (not layer or t["layer"] == layer)
                    and any(near(a, t["start_nm"]) and near(b, t["end_nm"])
                            for a, b in (points, points[::-1]))):
                yield _uuid(t)
    elif obj.kind == "keepout":
        for z in board["zones"]:
            if z["is_rule_area"] and z["outline"] and (not layer or layer in z["layers"]):
                center = [(min(axis) + max(axis)) / 2 for axis in zip(*z["outline"])]
                if near(center, points[0]):
                    yield _uuid(z)
    elif obj.kind in ("via", "hole"):
        for via in board["vias"]:
            if near(via["pos_nm"], points[0]) and (not obj.nets or via["net"] in obj.nets):
                yield _uuid(via)
    if obj.kind in ("same_part_pad", "other_part_pad", "hole"):
        for pad in board["pads"]:
            if near(pad["pos_nm"], points[0]) and (not obj.ref or pad["ref"] == obj.ref):
                yield pad["uuid"]


class EditorLocator(Locator):
    """Read the same saved copy that supplied the DSN, once per dialog."""

    def __init__(self, report, board_path):
        import kicad_noswig as ns

        with open(board_path, encoding="utf-8") as f:
            self.board = ns.parse_board(f.read())
        pads = []
        self.pad_ids = {}
        off = {(p["net"], p["pad"]) for p in report.get("off_board_pads", ())}
        for pad in self.board["pads"]:
            if not pad["dsn_pin"]:
                continue
            name = pad["ref"] + "-" + pad["dsn_pin"]
            net = ns._dsn_net_name(pad["net"])
            key = net, name
            if key in off:
                continue
            self.pad_ids[key] = None if key in self.pad_ids else pad["uuid"]
            x, y = pad["pos_nm"]
            pads.append(dict(net=net, ref=pad["ref"], pad_number=pad["number"], dsn_pin=name,
                             x_nm=x, y_nm=y, copper_layers=pad["cu_layers"]))
        index = _pad_index({"pads": pads})
        self.targets = _tree_targets(report, index)
        super().__init__(_parse_rows(report, index, self.targets))

    def table_rows(self):
        return [table_row(row, tree=row.source and (row.net, row.source.name) in self.targets)
                for row in self.rows]

    def focus(self, index, live):
        selection = self.select(index)
        row = self.rows[index]
        ids = [self.pad_ids.get((row.net, pad.name)) for pad in (row.source, row.target) if pad]
        for obj in row.objects:
            ids.extend(_blocking_ids(self.board, obj))
        ids = tuple(dict.fromkeys(uid for uid in ids if uid))
        target = None
        if selection.viewport:
            x0, y0, x1, y1 = selection.viewport
            target = dict(center_mm=dict(x_mm=(x0 + x1) / 2, y_mm=(y0 + y1) / 2),
                          zoom_bbox_mm=dict(x_min_mm=x0 - 1, y_min_mm=y0 - 1,
                                            x_max_mm=x1 + 1, y_max_mm=y1 + 1))
        live.focus_connection(ids, target)
        return selection
