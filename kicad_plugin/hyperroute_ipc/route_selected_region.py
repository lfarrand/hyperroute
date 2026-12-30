# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Route whole nets touching an editor selection. All coordinates are nm."""
import os
from dataclasses import dataclass

NOTE = ("The rectangle selects whole nets. Routing is not confined to the rectangle. "
        "Inspect changes outside it before applying.")


def _box(x, y, u, v):
    return min(x, u), min(y, v), max(x, u), max(y, v)


def _bounds(board, items):
    if not items:
        return []
    boxes = board.get_item_bounding_box(items)
    if len(boxes) != len(items) or any(b is None for b in boxes):
        raise ValueError("Incomplete item bounds from KiCad")
    return [_box(b.pos.x, b.pos.y, b.pos.x + b.size.x, b.pos.y + b.size.y) for b in boxes]


def selected_box(board):
    items = list(board.get_selection())
    if not items:
        raise ValueError("Select board items or a User.Drawings rectangle")
    rectangles = [item for item in items if hasattr(item, "top_left") and hasattr(item, "bottom_right")]
    if rectangles:
        if len(rectangles) != 1 or board.get_layer_name(rectangles[0].layer) not in ("User.Drawings", "Dwgs.User"):
            raise ValueError("Select one rectangle on User.Drawings")
        a, b = rectangles[0].top_left, rectangles[0].bottom_right
        return _box(a.x, a.y, b.x, b.y)
    left, top, right, bottom = zip(*_bounds(board, items))
    return min(left), min(top), max(right), max(bottom)


def _capsule(a, b, width, box):
    """Exact segment/disk distance to a closed rectangle, including grazing."""
    x, y, u, v = box
    for p in (a, b):
        dx, dy = max(x - p.x, 0, p.x - u), max(y - p.y, 0, p.y - v)
        if 4 * (dx * dx + dy * dy) <= width * width:
            return True
    dx, dy = b.x - a.x, b.y - a.y
    length2 = dx * dx + dy * dy
    if not length2:
        return False
    sides = []
    for px, py in ((x, y), (u, y), (u, v), (x, v)):
        rx, ry = px - a.x, py - a.y
        cross = dx * ry - dy * rx
        sides.append(cross)
        if 0 <= dx * rx + dy * ry <= length2 and 4 * cross * cross <= length2 * width * width:
            return True
    return (max(a.x, b.x) >= x and min(a.x, b.x) <= u and max(a.y, b.y) >= y
            and min(a.y, b.y) <= v and min(sides) <= 0 <= max(sides))


def candidate_nets(board, bbox=None):
    """Use IPC envelopes for pads and curved tracks, exact strokes for lines and vias."""
    box = selected_box(board) if bbox is None else _box(*bbox)
    x, y, u, v = box
    nets = set()
    bounded = list(board.get_pads())
    for item in board.get_tracks():
        if hasattr(item, "mid"):
            bounded.append(item)
        elif _capsule(item.start, item.end, item.width, box):
            nets.add(item.net.name)
    for item in board.get_vias():
        if _capsule(item.position, item.position, item.diameter, box):
            nets.add(item.net.name)
    for item, (l, t, r, b) in zip(bounded, _bounds(board, bounded)):
        if l <= u and x <= r and t <= v and y <= b:
            nets.add(item.net.name)
    return tuple(sorted(nets - {""}))


@dataclass(frozen=True)
class RegionPreview:
    fingerprint: str
    nets: tuple
    create: tuple
    remove: tuple
    notes: tuple


class RegionBoard:
    """Adapt LiveBoard to the normal selected-net preview and stale-board checks."""

    def __init__(self, live, bbox=None):
        self.live = live
        self._reviewed = None
        self.fingerprint_before = live.fingerprint()
        self.nets = candidate_nets(live.board, bbox)
        if not self.nets:
            raise ValueError("No connected copper in the selected region")

    def __getattr__(self, name):
        return getattr(self.live, name)

    def selection(self):
        return set(self.nets), set()

    def plan(self, changes):
        for action in ("add", "remove"):
            if any(item["net"] not in self.nets for item in changes.get(action, ())):
                raise ValueError("Unexpected change on an unselected net")
        create, remove, notes = self.live.plan(changes)
        return create, remove, [NOTE, *notes]

    def preview(self, changes):
        create, remove, notes = self.plan(changes)
        self._reviewed = RegionPreview(self.fingerprint_before, self.nets, tuple(create), tuple(remove), tuple(notes))
        return self._reviewed

    def apply(self, create, remove, message):
        if self.live.fingerprint() != self.fingerprint_before:
            raise ValueError("Board changed since region selection")
        # LiveBoard.apply owns begin_commit, push_commit and rollback on failure.
        return self.live.apply(create, remove, message)

    def commit(self, preview):
        if preview is None or preview is not self._reviewed:
            raise ValueError("Preview belongs to another region")
        self._reviewed = None
        return self.apply(list(preview.create), list(preview.remove), "HyperRoute: route selected region")


def main():
    import hr_core
    import hr_kicad

    def make_ui(env):
        ui = hr_core.hr_ui.make_ui(env)
        ui.info(NOTE)
        return ui

    return hr_core.main("route_selected_nets", env=dict(os.environ, HYPERROUTE_PREVIEW="1"),
                        make_live=lambda ipc: RegionBoard(hr_kicad.LiveBoard(ipc)), make_ui=make_ui)


if __name__ == "__main__":
    raise SystemExit(main())
