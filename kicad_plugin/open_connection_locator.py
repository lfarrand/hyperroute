# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Display-only open connections from a HyperRoute --explain-unrouted report.

All points and boxes use KiCad millimetres (Y down). The CLI gives one DSN
pin and a diagnostic point, which can be the first conflict, not the pad.
Supply the editor snapshot for physical pad positions and layers. On a net
with more than two pads, supply the other DSN pin from the ratsnest in
targets[(net, source_pin)]. Never select a guessed neighbour.
"""
from dataclasses import asdict, dataclass
import json
import math
from typing import Optional, Tuple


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
    index = _pad_index(board_snapshot or {})
    rows = []
    for detail in report["unrouted_details"]:
        net = detail["net"]
        pads = index.get(net, {})
        entries = detail.get("explain") or ()
        # Preserve missing connections even when the search stopped early.
        for i in range(max(len(entries), detail.get("missing", 1))):
            entry = entries[i] if i < len(entries) else {}
            source, target = _pair(entry, net, pads, targets or {})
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
