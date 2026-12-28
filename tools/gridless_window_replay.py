#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Step R2: Replay long legal segments and free rectangles in hard search windows.

Replays captured or synthetic 3D PCB routing windows under two gridless search arms
against an exact octilinear Grid A* baseline, verifying every path for connectivity,
zero obstacle/copper clearance violations, and legal via placement:

- Arm 1 (Line Exploration): straight (0/90 deg) and 45-degree segments cast to the
  next obstacle, exact-blocked edge, obstacle corner, target projection, or legal
  via site, with explicit fallback when blocked in narrow slots.
- Arm 2 (Expansion Rectangles): Finch-style connected free rooms per layer with
  portals wide enough for the track and legal via-site regions, explicitly charging
  construction, invalidation/local rebuild after a copper change, exact clearance
  checks, and grid fallback when narrow slots reject rectangles.

Also measures real per-decision and per-wave candidate batch sizes to answer the
Step R7 GPU-filter trigger condition.
"""

from __future__ import annotations

import argparse
from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass, field
import hashlib
import heapq
import json
import math
from pathlib import Path
import re
import statistics
import sys
from typing import Dict, Iterable, List, Optional, Sequence, Set, Tuple

SQRT2 = math.sqrt(2.0)
# Direction order matches HyperRoute (src/router_internal.hpp):
# 0:E, 1:NE, 2:N, 3:NW, 4:W, 5:SW, 6:S, 7:SE
DX = (1, 1, 0, -1, -1, -1, 0, 1)
DY = (0, 1, 1, 1, 0, -1, -1, -1)
STEP_LEN = (1.0, SQRT2, 1.0, SQRT2, 1.0, SQRT2, 1.0, SQRT2)
DIR_VIA = 8
DIR_NONE = 9

Point3 = Tuple[int, int, int]  # (layer, x, y)


def bend_penalty(prev_dir: int, new_dir: int, bend_cost: float) -> float:
    """HyperRoute bend penalty between octilinear directions (router_search.cpp)."""
    if prev_dir >= 8 or prev_dir == new_dir:
        return 0.0
    diff = abs(prev_dir - new_dir)
    diff = min(diff, 8 - diff)
    if diff == 1:
        return bend_cost
    if diff == 2:
        return 2.0 * bend_cost
    return 8.0 * bend_cost


def octile_distance(x0: int, y0: int, x1: int, y1: int) -> float:
    dx = abs(x1 - x0)
    dy = abs(y1 - y0)
    mn = dx if dx < dy else dy
    mx = dy if dx < dy else dx
    return (mx - mn) + mn * SQRT2


def direction_of_step(dx: int, dy: int) -> int:
    """Return octilinear direction index 0..7 for a non-zero collinear/45-deg vector."""
    if dx == 0 and dy == 0:
        return DIR_NONE
    if dx != 0 and dy != 0 and abs(dx) != abs(dy):
        return -1
    sx = 0 if dx == 0 else (1 if dx > 0 else -1)
    sy = 0 if dy == 0 else (1 if dy > 0 else -1)
    for d in range(8):
        if DX[d] == sx and DY[d] == sy:
            return d
    return -1


def summarize_batch_sizes(samples: Sequence[int]) -> Dict[str, float]:
    """Return deterministic min/p50/p95/max/mean summary for candidate batch sizes."""
    if not samples:
        return {
            "count": 0,
            "min": 0,
            "p50": 0.0,
            "p95": 0.0,
            "max": 0,
            "mean": 0.0,
        }
    ordered = sorted(samples)
    n = len(ordered)

    def pct(p: float) -> float:
        idx = int(math.ceil(p * n)) - 1
        idx = max(0, min(n - 1, idx))
        return float(ordered[idx])

    return {
        "count": n,
        "min": int(ordered[0]),
        "p50": pct(0.50),
        "p95": pct(0.95),
        "max": int(ordered[-1]),
        "mean": round(sum(ordered) / float(n), 3),
    }


@dataclass
class WindowSpec:
    """Self-contained deterministic routing window snapshot."""

    window_id: str
    board: str
    bucket: str
    phase: str
    net_name: str
    width: int
    height: int
    nl: int
    grid_step_um: float
    track_width_um: float
    clearance_um: float
    via_diam_um: float
    via_drill_um: float
    via_spacing_um: float
    via_cost: float
    bend_cost: float
    forbid_vias: bool
    free_grid: List[List[str]]  # [nl][height], chars: '1'=free, '0'=static, '2'=foreign copper
    via_legal: List[str]  # [height], chars: '1'=legal via site, '0'=illegal
    blocked_edges: Set[Tuple[int, int, int, int]]  # (l, x, y, d)
    sources: List[Point3]
    targets: List[Point3]
    hard: bool = True
    hyperroute_expansions: int = 0
    hyperroute_path_len: int = 0
    hyperroute_vias: int = 0
    baseline_path: List[Point3] = field(default_factory=list)

    @property
    def blocked_ratio(self) -> float:
        total = max(1, self.nl * self.width * self.height)
        free = sum(row.count("1") for layer in self.free_grid for row in layer)
        return round(1.0 - free / float(total), 4)

    @property
    def foreign_copper_ratio(self) -> float:
        total = max(1, self.nl * self.width * self.height)
        copper = sum(row.count("2") for layer in self.free_grid for row in layer)
        return round(copper / float(total), 4)

    @property
    def via_legal_ratio(self) -> float:
        total = max(1, self.width * self.height)
        legal = sum(row.count("1") for row in self.via_legal)
        return round(legal / float(total), 4)

    def cell_free(self, l: int, x: int, y: int) -> bool:
        return (
            0 <= l < self.nl
            and 0 <= x < self.width
            and 0 <= y < self.height
            and self.free_grid[l][y][x] == "1"
        )

    def edge_legal(self, l: int, x: int, y: int, d: int) -> bool:
        nx, ny = x + DX[d], y + DY[d]
        if not (self.cell_free(l, x, y) and self.cell_free(l, nx, ny)):
            return False
        if (l, x, y, d) in self.blocked_edges:
            return False
        if (l, nx, ny, (d + 4) & 7) in self.blocked_edges:
            return False
        return True

    def build_edge_masks(self) -> Tuple[bytearray, bytearray, bytearray]:
        """Precompute flat free, via_legal, and 8-bit legal-edge mask bytearrays."""
        W, H, NL = self.width, self.height, self.nl
        plane = W * H
        free_flat = bytearray(NL * plane)
        via_flat = bytearray(plane)
        edge_mask = bytearray(NL * plane)

        for y in range(H):
            vrow = self.via_legal[y]
            yoff = y * W
            for x in range(W):
                if vrow[x] == "1":
                    via_flat[yoff + x] = 1

        for l in range(NL):
            lbase = l * plane
            rows = self.free_grid[l]
            for y in range(H):
                row = rows[y]
                yoff = lbase + y * W
                for x in range(W):
                    if row[x] == "1":
                        free_flat[yoff + x] = 1

        blocked = self.blocked_edges
        for l in range(NL):
            lbase = l * plane
            for y in range(H):
                yoff = lbase + y * W
                for x in range(W):
                    nid = yoff + x
                    if not free_flat[nid]:
                        continue
                    mask = 0
                    for d in range(8):
                        nx, ny = x + DX[d], y + DY[d]
                        if 0 <= nx < W and 0 <= ny < H and free_flat[lbase + ny * W + nx]:
                            if (l, x, y, d) not in blocked and (l, nx, ny, (d + 4) & 7) not in blocked:
                                mask |= 1 << d
                    edge_mask[nid] = mask

        return free_flat, via_flat, edge_mask

    @classmethod
    def from_dict(cls, data: Dict) -> "WindowSpec":
        blocked: Set[Tuple[int, int, int, int]] = set()
        for e in data.get("blocked_edges", []):
            l, x, y, d = int(e[0]), int(e[1]), int(e[2]), int(e[3])
            blocked.add((l, x, y, d))
            nx, ny = x + DX[d], y + DY[d]
            if 0 <= nx < int(data["width"]) and 0 <= ny < int(data["height"]):
                blocked.add((l, nx, ny, (d + 4) & 7))
        return cls(
            window_id=str(data["window_id"]),
            board=str(data.get("board", "synthetic")),
            bucket=str(data.get("bucket", "unknown")),
            phase=str(data.get("phase", "replay")),
            net_name=str(data.get("net_name", "net")),
            width=int(data["width"]),
            height=int(data["height"]),
            nl=int(data["nl"]),
            grid_step_um=float(data.get("grid_step_um", 100.0)),
            track_width_um=float(data.get("track_width_um", 200.0)),
            clearance_um=float(data.get("clearance_um", 150.0)),
            via_diam_um=float(data.get("via_diam_um", 600.0)),
            via_drill_um=float(data.get("via_drill_um", 300.0)),
            via_spacing_um=float(data.get("via_spacing_um", 650.0)),
            via_cost=float(data.get("via_cost", 10.0)),
            bend_cost=float(data.get("bend_cost", 0.2)),
            forbid_vias=bool(data.get("forbid_vias", False)),
            free_grid=[[str(r) for r in layer] for layer in data["free_grid"]],
            via_legal=[str(r) for r in data["via_legal"]],
            blocked_edges=blocked,
            sources=[(int(p[0]), int(p[1]), int(p[2])) for p in data["sources"]],
            targets=[(int(p[0]), int(p[1]), int(p[2])) for p in data["targets"]],
            hard=bool(data.get("hard", True)),
            hyperroute_expansions=int(data.get("hyperroute_expansions", 0)),
            hyperroute_path_len=int(data.get("hyperroute_path_len", 0)),
            hyperroute_vias=int(data.get("hyperroute_vias", 0)),
            baseline_path=[(int(p[0]), int(p[1]), int(p[2])) for p in data.get("baseline_path", [])],
        )

    def to_dict(self) -> Dict:
        return {
            "window_id": self.window_id,
            "board": self.board,
            "bucket": self.bucket,
            "phase": self.phase,
            "net_name": self.net_name,
            "width": self.width,
            "height": self.height,
            "nl": self.nl,
            "grid_step_um": self.grid_step_um,
            "track_width_um": self.track_width_um,
            "clearance_um": self.clearance_um,
            "via_diam_um": self.via_diam_um,
            "via_drill_um": self.via_drill_um,
            "via_spacing_um": self.via_spacing_um,
            "via_cost": self.via_cost,
            "bend_cost": self.bend_cost,
            "forbid_vias": self.forbid_vias,
            "hard": self.hard,
            "blocked_ratio": self.blocked_ratio,
            "foreign_copper_ratio": self.foreign_copper_ratio,
            "via_legal_ratio": self.via_legal_ratio,
            "hyperroute_expansions": self.hyperroute_expansions,
            "hyperroute_path_len": self.hyperroute_path_len,
            "hyperroute_vias": self.hyperroute_vias,
            "free_grid": self.free_grid,
            "via_legal": self.via_legal,
            "blocked_edges": sorted(self.blocked_edges),
            "sources": [list(p) for p in self.sources],
            "targets": [list(p) for p in self.targets],
            "baseline_path": [list(p) for p in self.baseline_path],
        }


@dataclass
class VerificationResult:
    ok: bool
    reason: str
    cells_checked: int
    edge_checks: int
    via_checks: int
    length_cells: float
    length_um: float
    vias: int
    bends: int
    total_cost: float
    segment_lengths: List[int] = field(default_factory=list)


def verify_path(window: WindowSpec, path: Sequence[Point3]) -> VerificationResult:
    """Independently verify connectivity, exact edge/obstacle clearance, and via rules."""
    if not path:
        return VerificationResult(False, "empty path", 0, 0, 0, 0.0, 0.0, 0, 0, 0.0)

    src_set = set(window.sources)
    tgt_set = set(window.targets)
    if path[0] not in src_set:
        return VerificationResult(False, f"start {path[0]} not in sources", 0, 0, 0, 0.0, 0.0, 0, 0, 0.0)
    if path[-1] not in tgt_set:
        return VerificationResult(False, f"end {path[-1]} not in targets", 0, 0, 0, 0.0, 0.0, 0, 0, 0.0)

    l0, x0, y0 = path[0]
    if not window.cell_free(l0, x0, y0):
        return VerificationResult(False, f"start cell {path[0]} blocked", 1, 0, 0, 0.0, 0.0, 0, 0, 0.0)

    cells_checked = 1
    edge_checks = 0
    via_checks = 0
    length_cells = 0.0
    vias = 0
    bends = 0
    total_cost = 0.0
    prev_dir = DIR_NONE
    via_sites: List[Tuple[int, int]] = []
    seg_lengths: List[int] = []
    cur_run_dir = DIR_NONE
    cur_run_steps = 0

    for i in range(1, len(path)):
        la, xa, ya = path[i - 1]
        lb, xb, yb = path[i]
        if (la, xa, ya) == (lb, xb, yb):
            continue
        if la != lb:
            if xa != xb or ya != yb:
                return VerificationResult(
                    False,
                    f"layer jump moved xy from {(la, xa, ya)} to {(lb, xb, yb)}",
                    cells_checked,
                    edge_checks,
                    via_checks,
                    length_cells,
                    length_cells * window.grid_step_um,
                    vias,
                    bends,
                    total_cost,
                    seg_lengths,
                )
            via_checks += 1
            if window.forbid_vias:
                return VerificationResult(
                    False,
                    "via used when forbid_vias is set",
                    cells_checked,
                    edge_checks,
                    via_checks,
                    length_cells,
                    length_cells * window.grid_step_um,
                    vias,
                    bends,
                    total_cost,
                    seg_lengths,
                )
            if not (0 <= xa < window.width and 0 <= ya < window.height) or window.via_legal[ya][xa] != "1":
                return VerificationResult(
                    False,
                    f"illegal via site at ({xa}, {ya})",
                    cells_checked,
                    edge_checks,
                    via_checks,
                    length_cells,
                    length_cells * window.grid_step_um,
                    vias,
                    bends,
                    total_cost,
                    seg_lengths,
                )
            if not window.cell_free(lb, xb, yb):
                return VerificationResult(
                    False,
                    f"via destination {(lb, xb, yb)} blocked",
                    cells_checked,
                    edge_checks,
                    via_checks,
                    length_cells,
                    length_cells * window.grid_step_um,
                    vias,
                    bends,
                    total_cost,
                    seg_lengths,
                )
            for vx, vy in via_sites:
                dist_um = math.hypot(xa - vx, ya - vy) * window.grid_step_um
                if dist_um + 1e-6 < window.via_spacing_um:
                    return VerificationResult(
                        False,
                        f"via spacing violation between ({vx},{vy}) and ({xa},{ya}): {dist_um:.1f} < {window.via_spacing_um:.1f} um",
                        cells_checked,
                        edge_checks,
                        via_checks,
                        length_cells,
                        length_cells * window.grid_step_um,
                        vias,
                        bends,
                        total_cost,
                        seg_lengths,
                    )
            via_sites.append((xa, ya))
            cells_checked += 1
            vias += 1
            total_cost += window.via_cost
            if cur_run_steps > 0:
                seg_lengths.append(cur_run_steps)
                cur_run_steps = 0
                cur_run_dir = DIR_NONE
            prev_dir = DIR_VIA
            continue

        dx, dy = xb - xa, yb - ya
        d = direction_of_step(dx, dy)
        if d < 0:
            return VerificationResult(
                False,
                f"non-octilinear segment from {(la, xa, ya)} to {(lb, xb, yb)}",
                cells_checked,
                edge_checks,
                via_checks,
                length_cells,
                length_cells * window.grid_step_um,
                vias,
                bends,
                total_cost,
                seg_lengths,
            )
        steps = max(abs(dx), abs(dy))
        if prev_dir < 8 and prev_dir != d:
            bends += 1
            total_cost += bend_penalty(prev_dir, d, window.bend_cost)
        if cur_run_dir == d:
            cur_run_steps += steps
        else:
            if cur_run_steps > 0:
                seg_lengths.append(cur_run_steps)
            cur_run_dir = d
            cur_run_steps = steps

        cx, cy = xa, ya
        for _ in range(steps):
            edge_checks += 1
            if not window.edge_legal(la, cx, cy, d):
                return VerificationResult(
                    False,
                    f"blocked edge or obstacle at ({la}, {cx}, {cy}) dir {d}",
                    cells_checked,
                    edge_checks,
                    via_checks,
                    length_cells,
                    length_cells * window.grid_step_um,
                    vias,
                    bends,
                    total_cost,
                    seg_lengths,
                )
            cx += DX[d]
            cy += DY[d]
            cells_checked += 1
        seg_cost = steps * STEP_LEN[d]
        length_cells += seg_cost
        total_cost += seg_cost
        prev_dir = d

    if cur_run_steps > 0:
        seg_lengths.append(cur_run_steps)

    return VerificationResult(
        True,
        "ok",
        cells_checked,
        edge_checks,
        via_checks,
        round(length_cells, 4),
        round(length_cells * window.grid_step_um, 2),
        vias,
        bends,
        round(total_cost, 4),
        seg_lengths,
    )


def _target_bbox_and_layers(targets: Sequence[Point3]) -> Tuple[int, int, int, int, Set[int]]:
    xs = [p[1] for p in targets]
    ys = [p[2] for p in targets]
    layers = {p[0] for p in targets}
    return min(xs), min(ys), max(xs), max(ys), layers


def _octile_to_bbox(x: int, y: int, tx0: int, ty0: int, tx1: int, ty1: int) -> float:
    dx = tx0 - x if x < tx0 else (x - tx1 if x > tx1 else 0)
    dy = ty0 - y if y < ty0 else (y - ty1 if y > ty1 else 0)
    mn = dx if dx < dy else dy
    mx = dy if dx < dy else dx
    return (mx - mn) + mn * SQRT2


def _via_spacing_ok_parent(
    parent_map: Dict[int, Optional[int]],
    via_map: Dict[int, Optional[Tuple[int, int]]],
    node: int,
    vx: int,
    vy: int,
    min_dist_sq_cells: float,
) -> bool:
    if min_dist_sq_cells <= 0.0:
        return True
    cur: Optional[int] = node
    # Check ancestor vias stored along the chain.
    while cur is not None:
        vpos = via_map.get(cur)
        if vpos is not None:
            dx = vx - vpos[0]
            dy = vy - vpos[1]
            if dx * dx + dy * dy + 1e-9 < min_dist_sq_cells:
                return False
        cur = parent_map.get(cur)
    return True


def _measure_wave_batch(
    heap: List[Tuple[float, int]],
    closed: Set[int],
    f_min: float,
    fanout_fn,
    current_cands: int,
) -> Tuple[int, int, int]:
    """Measure exact equal-f frontier queries, 1-step f-band queries, and exact-f state count."""
    exact_nodes: Set[int] = set()
    band_nodes: Set[int] = set()
    eps_exact = f_min + 1e-4
    eps_band = f_min + 1.0
    for f_val, nid in heap:
        if nid in closed:
            continue
        if f_val <= eps_band:
            band_nodes.add(nid)
            if f_val <= eps_exact:
                exact_nodes.add(nid)
    exact_queries = current_cands + sum(fanout_fn(nid) for nid in exact_nodes)
    band_queries = current_cands + sum(fanout_fn(nid) for nid in band_nodes)
    return exact_queries, band_queries, len(exact_nodes) + 1


# ---------------------------------------------------------------------------
# Baseline: Exact 3D Octilinear Grid A*
# ---------------------------------------------------------------------------


def run_grid_astar(
    window: WindowSpec,
    *,
    max_expansions: int = 300_000,
    record_waves: bool = True,
) -> Dict:
    """Deterministic octilinear Grid A* matching HyperRoute's legality and costs."""
    W, H, NL = window.width, window.height, window.nl
    plane = W * H
    free_flat, via_flat, edge_mask = window.build_edge_masks()

    if not window.sources or not window.targets:
        return {
            "found": False,
            "decisions": 0,
            "edge_checks": 0,
            "via_checks": 0,
            "total_work": 0,
            "path": [],
            "verified": False,
            "verify_reason": "no sources or targets",
            "batch_per_decision": summarize_batch_sizes([]),
            "batch_per_wave_exact_f": summarize_batch_sizes([]),
            "batch_per_wave_band_1step": summarize_batch_sizes([]),
        }

    tx0, ty0, tx1, ty1, goal_layers = _target_bbox_and_layers(window.targets)
    target_nids = {(l * H + y) * W + x for (l, x, y) in window.targets if window.cell_free(l, x, y)}
    if not target_nids:
        return {
            "found": False,
            "decisions": 0,
            "edge_checks": 0,
            "via_checks": 0,
            "total_work": 0,
            "path": [],
            "verified": False,
            "verify_reason": "all targets blocked",
            "batch_per_decision": summarize_batch_sizes([]),
            "batch_per_wave_exact_f": summarize_batch_sizes([]),
            "batch_per_wave_band_1step": summarize_batch_sizes([]),
        }

    min_via_sq = (window.via_spacing_um / window.grid_step_um) ** 2 if window.via_spacing_um > 0 else 0.0
    step_delta = (1, W + 1, W, W - 1, -1, -W - 1, -W, -W + 1)

    g_score: Dict[int, float] = {}
    parent: Dict[int, Optional[int]] = {}
    pdir: Dict[int, int] = {}
    last_via: Dict[int, Optional[Tuple[int, int]]] = {}
    closed: Set[int] = set()
    heap: List[Tuple[float, int]] = []

    for l, x, y in window.sources:
        nid = (l * H + y) * W + x
        if not free_flat[nid]:
            continue
        g_score[nid] = 0.0
        parent[nid] = None
        pdir[nid] = DIR_NONE
        last_via[nid] = None
        h = _octile_to_bbox(x, y, tx0, ty0, tx1, ty1)
        heapq.heappush(heap, (h, nid))

    decisions = 0
    edge_checks = 0
    via_checks = 0
    found_nid: Optional[int] = None
    per_dec_batches: List[int] = []
    wave_exact_batches: List[int] = []
    wave_band_batches: List[int] = []

    def grid_fanout(q_nid: int) -> int:
        m = edge_mask[q_nid]
        c = m.bit_count()
        if not window.forbid_vias and NL > 1 and via_flat[q_nid % plane]:
            c += NL - 1
        return c

    while heap:
        f_val, nid = heapq.heappop(heap)
        if nid in closed:
            continue
        if decisions >= max_expansions:
            break
        closed.add(nid)
        decisions += 1

        if nid in target_nids:
            found_nid = nid
            break

        l, rem = divmod(nid, plane)
        y, x = divmod(rem, W)
        gn = g_score[nid]
        in_d = pdir[nid]
        mask = edge_mask[nid]

        cands_this_dec = 0
        for d in range(8):
            edge_checks += 1
            if not (mask & (1 << d)):
                continue
            nb = nid + step_delta[d]
            if nb in closed:
                continue
            cands_this_dec += 1
            ng = gn + STEP_LEN[d] + bend_penalty(in_d, d, window.bend_cost)
            old_g = g_score.get(nb)
            if old_g is None or ng < old_g - 1e-9:
                g_score[nb] = ng
                parent[nb] = nid
                pdir[nb] = d
                last_via[nb] = None
                nx, ny = x + DX[d], y + DY[d]
                h = _octile_to_bbox(nx, ny, tx0, ty0, tx1, ty1)
                heapq.heappush(heap, (ng + h, nb))

        if not window.forbid_vias and NL > 1 and in_d != DIR_VIA:
            via_checks += 1
            if via_flat[rem]:
                # Check via spacing against any prior via on the path
                if _via_spacing_ok_parent(parent, last_via, nid, x, y, min_via_sq):
                    for l2 in range(NL):
                        if l2 == l:
                            continue
                        nb = l2 * plane + rem
                        if not free_flat[nb] or nb in closed:
                            continue
                        cands_this_dec += 1
                        ng = gn + window.via_cost
                        old_g = g_score.get(nb)
                        if old_g is None or ng < old_g - 1e-9:
                            g_score[nb] = ng
                            parent[nb] = nid
                            pdir[nb] = DIR_VIA
                            last_via[nb] = (x, y)
                            h = _octile_to_bbox(x, y, tx0, ty0, tx1, ty1)
                            heapq.heappush(heap, (ng + h, nb))

        per_dec_batches.append(cands_this_dec)
        if record_waves and (decisions <= 256 or (decisions & 31) == 0):
            ex_b, bd_b, _ = _measure_wave_batch(heap, closed, f_val, grid_fanout, cands_this_dec)
            wave_exact_batches.append(ex_b)
            wave_band_batches.append(bd_b)

    path: List[Point3] = []
    if found_nid is not None:
        cur: Optional[int] = found_nid
        while cur is not None:
            l, rem = divmod(cur, plane)
            y, x = divmod(rem, W)
            path.append((l, x, y))
            cur = parent[cur]
        path.reverse()

    ver = verify_path(window, path) if path else VerificationResult(False, "not found", 0, 0, 0, 0.0, 0.0, 0, 0, 0.0)
    return {
        "found": found_nid is not None,
        "decisions": decisions,
        "edge_checks": edge_checks,
        "via_checks": via_checks,
        "total_work": edge_checks + via_checks,
        "path": path,
        "verified": ver.ok,
        "verify_reason": ver.reason,
        "length_cells": ver.length_cells,
        "length_um": ver.length_um,
        "vias": ver.vias,
        "bends": ver.bends,
        "path_cost": ver.total_cost,
        "batch_per_decision": summarize_batch_sizes(per_dec_batches),
        "batch_per_wave_exact_f": summarize_batch_sizes(wave_exact_batches),
        "batch_per_wave_band_1step": summarize_batch_sizes(wave_band_batches),
    }


# ---------------------------------------------------------------------------
# Arm 1: Line Exploration (Octilinear Long Segments + Strategic Via Sites)
# ---------------------------------------------------------------------------


def run_line_exploration(
    window: WindowSpec,
    *,
    max_decisions: int = 100_000,
    allow_grid_fallback: bool = True,
) -> Dict:
    """Mikami-Tabuchi / jump-point octilinear ray search with strategic via sites."""
    W, H, NL = window.width, window.height, window.nl
    plane = W * H
    free_flat, via_flat, edge_mask = window.build_edge_masks()

    empty_res = {
        "found": False,
        "decisions": 0,
        "total_decisions_with_fallback": 0,
        "ray_casts": 0,
        "ray_steps": 0,
        "via_ray_probes": 0,
        "geometric_ray_queries": 0,
        "exact_checks": 0,
        "via_checks": 0,
        "fallback_used": False,
        "fallback_decisions": 0,
        "fallback_checks": 0,
        "total_work": 0,
        "long_segments_accepted": 0,
        "mean_segment_len": 0.0,
        "max_segment_len": 0,
        "path": [],
        "verified": False,
        "verify_reason": "no sources or targets",
        "length_cells": 0.0,
        "length_um": 0.0,
        "vias": 0,
        "bends": 0,
        "path_cost": 0.0,
        "batch_per_decision": summarize_batch_sizes([]),
        "batch_per_wave_exact_f": summarize_batch_sizes([]),
        "batch_per_wave_band_1step": summarize_batch_sizes([]),
        "wave_states_exact_f": summarize_batch_sizes([]),
    }
    if not window.sources or not window.targets:
        return empty_res

    tx0, ty0, tx1, ty1, goal_layers = _target_bbox_and_layers(window.targets)
    target_nids = {(l * H + y) * W + x for (l, x, y) in window.targets if window.cell_free(l, x, y)}
    if not target_nids:
        empty_res["verify_reason"] = "all targets blocked"
        return empty_res

    # Key target projection lines (bbox edges + nearest representative target point)
    rep_tx = (tx0 + tx1) // 2
    rep_ty = (ty0 + ty1) // 2
    proj_xs = {tx0, tx1, rep_tx}
    proj_ys = {ty0, ty1, rep_ty}
    proj_d1 = {tx0 - ty0, tx1 - ty1, rep_tx - rep_ty}
    proj_d2 = {tx0 + ty0, tx1 + ty1, rep_tx + rep_ty}

    min_via_sq = (window.via_spacing_um / window.grid_step_um) ** 2 if window.via_spacing_um > 0 else 0.0
    step_delta = (1, W + 1, W, W - 1, -1, -W - 1, -W, -W + 1)

    g_score: Dict[int, float] = {}
    parent: Dict[int, Optional[int]] = {}
    pdir: Dict[int, int] = {}
    last_via: Dict[int, Optional[Tuple[int, int]]] = {}
    closed: Set[int] = set()
    heap: List[Tuple[float, int]] = []

    for l, x, y in window.sources:
        nid = (l * H + y) * W + x
        if not free_flat[nid]:
            continue
        g_score[nid] = 0.0
        parent[nid] = None
        pdir[nid] = DIR_NONE
        last_via[nid] = None
        h = _octile_to_bbox(x, y, tx0, ty0, tx1, ty1)
        heapq.heappush(heap, (h, nid))

    decisions = 0
    ray_casts = 0
    ray_steps = 0
    via_ray_probes = 0
    exact_checks = 0
    via_checks = 0
    local_fallback_checks = 0
    found_nid: Optional[int] = None
    per_dec_batches: List[int] = []
    wave_exact_batches: List[int] = []
    wave_band_batches: List[int] = []
    wave_exact_states: List[int] = []

    def line_fanout(q_nid: int) -> int:
        m = edge_mask[q_nid]
        in_q = pdir.get(q_nid, DIR_NONE)
        rev_q = (in_q + 4) & 7 if in_q < 8 else -1
        if rev_q >= 0:
            m &= ~(1 << rev_q)
        c = m.bit_count()
        if not window.forbid_vias and NL > 1 and in_q != DIR_VIA and via_flat[q_nid % plane]:
            c += NL - 1
        return c

    def has_forced_opening(lbase: int, cur_nid: int, nxt_nid: int, d: int) -> bool:
        """Detect an obstacle corner / newly opened perpendicular or diagonal escape."""
        nonlocal exact_checks
        cur_m = edge_mask[cur_nid]
        nxt_m = edge_mask[nxt_nid]
        if (d & 1) == 0:
            # Cardinal ray: check perpendicular openings (d+2, d+6) and forward diagonals (d+1, d+7)
            exact_checks += 2
            left_perp = (d + 2) & 7
            right_perp = (d + 6) & 7
            if (not (cur_m & (1 << left_perp))) and (nxt_m & (1 << left_perp)):
                return True
            if (not (cur_m & (1 << right_perp))) and (nxt_m & (1 << right_perp)):
                return True
            return False
        # Diagonal ray: check if either side-behind obstacle just cleared to open a cardinal escape
        exact_checks += 2
        c1 = (d + 7) & 7
        c2 = (d + 1) & 7
        b1 = (d + 5) & 7
        b2 = (d + 3) & 7
        if (not (cur_m & (1 << b1))) and (nxt_m & (1 << c1)):
            return True
        if (not (cur_m & (1 << b2))) and (nxt_m & (1 << c2)):
            return True
        return False

    while heap:
        f_val, nid = heapq.heappop(heap)
        if nid in closed:
            continue
        if decisions >= max_decisions:
            break
        closed.add(nid)
        decisions += 1

        if nid in target_nids:
            found_nid = nid
            break

        l, rem = divmod(nid, plane)
        y, x = divmod(rem, W)
        lbase = l * plane
        gn = g_score[nid]
        in_d = pdir[nid]
        rev_d = (in_d + 4) & 7 if in_d < 8 else -1

        emitted_cands: List[Tuple[int, int, float, int]] = []  # (nb, steps, seg_cost, dir)
        rays_launched = 0

        for d in range(8):
            if d == rev_d:
                continue
            if not (edge_mask[nid] & (1 << d)):
                exact_checks += 1
                continue
            ray_casts += 1
            rays_launched += 1
            dx_d, dy_d = DX[d], DY[d]
            step_d = step_delta[d]
            cur_nid = nid
            cx, cy = x, y
            steps = 0
            saw_first_via = False
            last_via_info: Optional[Tuple[int, int]] = None
            emitted_along_ray = False

            while edge_mask[cur_nid] & (1 << d):
                nxt_nid = cur_nid + step_d
                nx, ny = cx + dx_d, cy + dy_d
                steps += 1
                ray_steps += 1
                exact_checks += 1

                if nxt_nid in target_nids:
                    emitted_cands.append((nxt_nid, steps, steps * STEP_LEN[d], d))
                    emitted_along_ray = True
                    break

                # Check strategic via site along ray
                if not window.forbid_vias and NL > 1:
                    via_ray_probes += 1
                    nrem = ny * W + nx
                    if via_flat[nrem]:
                        other_free = False
                        for l2 in range(NL):
                            if l2 != l and free_flat[l2 * plane + nrem]:
                                other_free = True
                                break
                        if other_free:
                            last_via_info = (nxt_nid, steps)
                            if not saw_first_via and (l not in goal_layers or not via_flat[rem]):
                                saw_first_via = True
                                emitted_cands.append((nxt_nid, steps, steps * STEP_LEN[d], d))
                                emitted_along_ray = True

                # Target alignment projection stop
                aligned = (
                    (dx_d != 0 and nx in proj_xs)
                    or (dy_d != 0 and ny in proj_ys)
                    or ((d & 1) == 0 and ((nx - ny) in proj_d1 or (nx + ny) in proj_d2))
                )
                if aligned and steps >= 1:
                    emitted_cands.append((nxt_nid, steps, steps * STEP_LEN[d], d))
                    emitted_along_ray = True
                    break

                # Forced turn / obstacle corner opening
                if has_forced_opening(lbase, cur_nid, nxt_nid, d):
                    emitted_cands.append((nxt_nid, steps, steps * STEP_LEN[d], d))
                    emitted_along_ray = True
                    break

                # Obstacle termination: next step in direction d is blocked
                if not (edge_mask[nxt_nid] & (1 << d)):
                    exact_checks += 1
                    emitted_cands.append((nxt_nid, steps, steps * STEP_LEN[d], d))
                    if last_via_info is not None and last_via_info[0] != nxt_nid:
                        emitted_cands.append((last_via_info[0], last_via_info[1], last_via_info[1] * STEP_LEN[d], d))
                    emitted_along_ray = True
                    break

                cur_nid = nxt_nid
                cx, cy = nx, ny

            if not emitted_along_ray and steps > 0:
                emitted_cands.append((cur_nid, steps, steps * STEP_LEN[d], d))

        # Local grid fallback in tight neighborhoods if ray emission yielded few options
        if len(emitted_cands) <= 1:
            mask = edge_mask[nid]
            for d in range(8):
                if mask & (1 << d):
                    local_fallback_checks += 1
                    emitted_cands.append((nid + step_delta[d], 1, STEP_LEN[d], d))

        # Deduplicate emitted candidates keeping shortest cost per neighbor
        seen_nb: Dict[int, Tuple[float, int]] = {}
        for nb, _steps, seg_cost, d in emitted_cands:
            ng = gn + seg_cost + bend_penalty(in_d, d, window.bend_cost)
            prev_best = seen_nb.get(nb)
            if prev_best is None or ng < prev_best[0]:
                seen_nb[nb] = (ng, d)

        for nb, (ng, d) in seen_nb.items():
            if nb in closed:
                continue
            old_g = g_score.get(nb)
            if old_g is None or ng < old_g - 1e-9:
                g_score[nb] = ng
                parent[nb] = nid
                pdir[nb] = d
                last_via[nb] = None
                _, nrem = divmod(nb, plane)
                ny, nx = divmod(nrem, W)
                h = _octile_to_bbox(nx, ny, tx0, ty0, tx1, ty1)
                heapq.heappush(heap, (ng + h, nb))

        via_cands_this_dec = 0
        if not window.forbid_vias and NL > 1 and in_d != DIR_VIA:
            via_checks += 1
            if via_flat[rem] and _via_spacing_ok_parent(parent, last_via, nid, x, y, min_via_sq):
                for l2 in range(NL):
                    if l2 == l:
                        continue
                    nb = l2 * plane + rem
                    if not free_flat[nb] or nb in closed:
                        continue
                    via_cands_this_dec += 1
                    ng = gn + window.via_cost
                    old_g = g_score.get(nb)
                    if old_g is None or ng < old_g - 1e-9:
                        g_score[nb] = ng
                        parent[nb] = nid
                        pdir[nb] = DIR_VIA
                        last_via[nb] = (x, y)
                        h = _octile_to_bbox(x, y, tx0, ty0, tx1, ty1)
                        heapq.heappush(heap, (ng + h, nb))

        # Per-decision independent geometric candidate batch = rays launched + via transitions
        batch_now = rays_launched + via_cands_this_dec
        per_dec_batches.append(batch_now)
        if decisions <= 256 or (decisions & 15) == 0:
            ex_b, bd_b, st_b = _measure_wave_batch(heap, closed, f_val, line_fanout, batch_now)
            wave_exact_batches.append(ex_b)
            wave_band_batches.append(bd_b)
            wave_exact_states.append(st_b)

    path: List[Point3] = []
    if found_nid is not None:
        cur: Optional[int] = found_nid
        while cur is not None:
            l, rem = divmod(cur, plane)
            y, x = divmod(rem, W)
            path.append((l, x, y))
            cur = parent[cur]
        path.reverse()

    fallback_used = False
    fallback_decisions = 0
    fallback_checks = local_fallback_checks

    ver = verify_path(window, path) if path else VerificationResult(False, "not found", 0, 0, 0, 0.0, 0.0, 0, 0, 0.0)
    if (not ver.ok) and allow_grid_fallback:
        fb = run_grid_astar(window, max_expansions=max_decisions * 3, record_waves=False)
        fallback_used = True
        fallback_decisions = fb["decisions"]
        fallback_checks += fb["total_work"]
        if fb["found"] and fb["verified"]:
            path = fb["path"]
            ver = verify_path(window, path)

    long_segs = [s for s in ver.segment_lengths if s >= 4]
    mean_seg = round(sum(ver.segment_lengths) / float(len(ver.segment_lengths)), 2) if ver.segment_lengths else 0.0
    max_seg = max(ver.segment_lengths) if ver.segment_lengths else 0
    total_work = ray_steps + exact_checks + via_ray_probes + via_checks + fallback_checks

    return {
        "found": ver.ok,
        "decisions": decisions,
        "total_decisions_with_fallback": decisions + fallback_decisions,
        "ray_casts": ray_casts,
        "ray_steps": ray_steps,
        "via_ray_probes": via_ray_probes,
        "geometric_ray_queries": ray_casts + via_checks,
        "exact_checks": exact_checks,
        "via_checks": via_checks,
        "fallback_used": fallback_used,
        "fallback_decisions": fallback_decisions,
        "fallback_checks": fallback_checks,
        "total_work": total_work,
        "long_segments_accepted": len(long_segs),
        "mean_segment_len": mean_seg,
        "max_segment_len": max_seg,
        "path": path,
        "verified": ver.ok,
        "verify_reason": ver.reason,
        "length_cells": ver.length_cells,
        "length_um": ver.length_um,
        "vias": ver.vias,
        "bends": ver.bends,
        "path_cost": ver.total_cost,
        "batch_per_decision": summarize_batch_sizes(per_dec_batches),
        "batch_per_wave_exact_f": summarize_batch_sizes(wave_exact_batches),
        "batch_per_wave_band_1step": summarize_batch_sizes(wave_band_batches),
        "wave_states_exact_f": summarize_batch_sizes(wave_exact_states),
    }


# ---------------------------------------------------------------------------
# Arm 2: Expansion Rectangles (Finch Connected Free Rooms + Portals + Vias)
# ---------------------------------------------------------------------------


@dataclass
class FreeRoom:
    room_id: int
    layer: int
    x0: int
    y0: int
    x1: int
    y1: int

    @property
    def width(self) -> int:
        return self.x1 - self.x0 + 1

    @property
    def height(self) -> int:
        return self.y1 - self.y0 + 1

    @property
    def area(self) -> int:
        return self.width * self.height


@dataclass
class Portal:
    portal_id: int
    layer: int
    room_a: int
    room_b: int
    orientation: str  # 'v' (vertical seam x constant) or 'h' (horizontal seam y constant)
    cells_a: List[Tuple[int, int]]
    cells_b: List[Tuple[int, int]]

    @property
    def opening_cells(self) -> int:
        return len(self.cells_a)


@dataclass
class RoomDecomposition:
    rooms: List[FreeRoom]
    cell_room: List[int]  # flat [NL * H * W], -1 if not in a room
    portals: List[Portal]
    via_links: List[Tuple[int, int, int, int]]  # (room_a, room_b, vx, vy)
    cell_visits: int
    rect_splits: int
    exact_checks: int
    portal_checks: int
    narrow_slot_rejections: int
    construction_batch_per_layer: List[int]


def _decompose_region_layer(
    l: int,
    W: int,
    H: int,
    free_flat: bytearray,
    edge_mask: bytearray,
    cell_room: List[int],
    allowed_mask: Optional[Set[int]],
    next_room_id: int,
) -> Tuple[List[FreeRoom], int, int, int, int]:
    """Finch 2-way (horiz-first vs vert-first) maximal free-rectangle partition on one layer.

    Every room guarantees that ALL interior cells are free and ALL interior orthogonal
    and diagonal edges are clear of `blocked_edges`, so any 2-segment octilinear path
    connecting two boundary/via points inside the room is 100% obstacle-free.
    """
    plane = W * H
    lbase = l * plane
    rooms: List[FreeRoom] = []
    cell_visits = 0
    rect_splits = 0
    exact_checks = 0

    def eligible(x: int, y: int) -> bool:
        nid = lbase + y * W + x
        if not free_flat[nid] or cell_room[nid] != -1:
            return False
        if allowed_mask is not None and (y * W + x) not in allowed_mask:
            return False
        return True

    def row_add_ok(x0: int, x1: int, y_new: int) -> bool:
        """Check if row y_new can be appended below y_new-1 with all interior edges legal."""
        nonlocal cell_visits, exact_checks
        y_prev = y_new - 1
        for x in range(x0, x1 + 1):
            cell_visits += 1
            if not eligible(x, y_new):
                return False
            nid_new = lbase + y_new * W + x
            m_new = edge_mask[nid_new]
            # Vertical edge to y_prev (direction 6: S = dy=-1)
            exact_checks += 1
            if not (m_new & (1 << 6)):
                return False
            # Horizontal edge inside new row (direction 4: W to x-1)
            if x > x0:
                exact_checks += 3
                if not (m_new & (1 << 4)):
                    return False
                # Diagonals between (x, y_new) <-> (x-1, y_prev) (SW=5) and (x-1, y_new) <-> (x, y_prev) (SE=7)
                if not (m_new & (1 << 5)):
                    return False
                if not (edge_mask[nid_new - 1] & (1 << 7)):
                    return False
        return True

    def col_add_ok(x_new: int, y0: int, y1: int) -> bool:
        """Check if col x_new can be appended right of x_new-1 with all interior edges legal."""
        nonlocal cell_visits, exact_checks
        for y in range(y0, y1 + 1):
            cell_visits += 1
            if not eligible(x_new, y):
                return False
            nid_new = lbase + y * W + x_new
            m_new = edge_mask[nid_new]
            # Horizontal edge to x_new-1 (direction 4: W)
            exact_checks += 1
            if not (m_new & (1 << 4)):
                return False
            if y > y0:
                exact_checks += 3
                # Vertical edge to y-1 (direction 6: S)
                if not (m_new & (1 << 6)):
                    return False
                # Diagonals (x_new, y) <-> (x_new-1, y-1) (SW=5) and (x_new-1, y) <-> (x_new, y-1) (SE=7)
                if not (m_new & (1 << 5)):
                    return False
                if not (edge_mask[nid_new - 1] & (1 << 7)):
                    return False
        return True

    if allowed_mask is None:
        ys_iter: Iterable[int] = range(H)
        xs_by_y = None
    else:
        by_y: Dict[int, List[int]] = defaultdict(list)
        for rem in sorted(allowed_mask):
            yy, xx = divmod(rem, W)
            by_y[yy].append(xx)
        ys_iter = sorted(by_y.keys())
        xs_by_y = by_y

    for y0 in ys_iter:
        xs_iter = range(W) if xs_by_y is None else xs_by_y[y0]
        for x0 in xs_iter:
            cell_visits += 1
            if not eligible(x0, y0):
                continue

            # Candidate A: expand right first, then down
            x1_a = x0
            while x1_a + 1 < W:
                cell_visits += 1
                if not eligible(x1_a + 1, y0):
                    break
                exact_checks += 1
                if not (edge_mask[lbase + y0 * W + x1_a] & (1 << 0)):
                    break
                x1_a += 1
            y1_a = y0
            while y1_a + 1 < H and row_add_ok(x0, x1_a, y1_a + 1):
                y1_a += 1
            area_a = (x1_a - x0 + 1) * (y1_a - y0 + 1)

            # Candidate B: expand down first, then right
            y1_b = y0
            while y1_b + 1 < H:
                cell_visits += 1
                if not eligible(x0, y1_b + 1):
                    break
                exact_checks += 1
                if not (edge_mask[lbase + y1_b * W + x0] & (1 << 2)):
                    break
                y1_b += 1
            x1_b = x0
            while x1_b + 1 < W and col_add_ok(x1_b + 1, y0, y1_b):
                x1_b += 1
            area_b = (x1_b - x0 + 1) * (y1_b - y0 + 1)

            if area_b > area_a:
                x1, y1 = x1_b, y1_b
            else:
                x1, y1 = x1_a, y1_a

            rid = next_room_id
            next_room_id += 1
            rect_splits += 1
            rooms.append(FreeRoom(rid, l, x0, y0, x1, y1))
            for yy in range(y0, y1 + 1):
                row_off = lbase + yy * W
                for xx in range(x0, x1 + 1):
                    cell_room[row_off + xx] = rid

    return rooms, next_room_id, cell_visits, rect_splits, exact_checks


def build_room_decomposition(
    window: WindowSpec,
    *,
    min_portal_cells: int = 1,
) -> RoomDecomposition:
    """Build per-layer maximal free rectangles, legal portals, and via-site links."""
    W, H, NL = window.width, window.height, window.nl
    plane = W * H
    free_flat, via_flat, edge_mask = window.build_edge_masks()

    cell_room = [-1] * (NL * plane)
    all_rooms: List[FreeRoom] = []
    next_rid = 0
    total_visits = 0
    total_splits = 0
    total_exact = 0
    portal_checks = 0
    narrow_rejects = 0
    construction_batch: List[int] = []

    for l in range(NL):
        l_rooms, next_rid, visits, splits, exact = _decompose_region_layer(
            l, W, H, free_flat, edge_mask, cell_room, None, next_rid
        )
        all_rooms.extend(l_rooms)
        total_visits += visits
        total_splits += splits
        total_exact += exact
        construction_batch.append(len(l_rooms))

    portals: List[Portal] = []
    next_pid = 0

    # Extract shared orthogonal boundary intervals between adjacent rooms on each layer
    for r in all_rooms:
        l = r.layer
        lbase = l * plane
        # Right neighbor seam: x = r.x1 -> r.x1 + 1 (direction 0: E)
        if r.x1 + 1 < W:
            x_a = r.x1
            x_b = r.x1 + 1
            run_rb = -1
            run_a: List[Tuple[int, int]] = []
            run_b: List[Tuple[int, int]] = []
            for y in range(r.y0, r.y1 + 1):
                portal_checks += 1
                nid_a = lbase + y * W + x_a
                rb = cell_room[lbase + y * W + x_b]
                can_cross = rb >= 0 and rb != r.room_id and bool(edge_mask[nid_a] & (1 << 0))
                if can_cross and rb == run_rb:
                    run_a.append((x_a, y))
                    run_b.append((x_b, y))
                else:
                    if run_rb >= 0:
                        if len(run_a) >= min_portal_cells:
                            portals.append(Portal(next_pid, l, r.room_id, run_rb, "v", run_a, run_b))
                            next_pid += 1
                        else:
                            narrow_rejects += 1
                    if can_cross:
                        run_rb = rb
                        run_a = [(x_a, y)]
                        run_b = [(x_b, y)]
                    else:
                        run_rb = -1
                        run_a = []
                        run_b = []
            if run_rb >= 0:
                if len(run_a) >= min_portal_cells:
                    portals.append(Portal(next_pid, l, r.room_id, run_rb, "v", run_a, run_b))
                    next_pid += 1
                else:
                    narrow_rejects += 1

        # Top neighbor seam: y = r.y1 -> r.y1 + 1 (direction 2: N)
        if r.y1 + 1 < H:
            y_a = r.y1
            y_b = r.y1 + 1
            run_rb = -1
            run_a = []
            run_b = []
            for x in range(r.x0, r.x1 + 1):
                portal_checks += 1
                nid_a = lbase + y_a * W + x
                rb = cell_room[lbase + y_b * W + x]
                can_cross = rb >= 0 and rb != r.room_id and bool(edge_mask[nid_a] & (1 << 2))
                if can_cross and rb == run_rb:
                    run_a.append((x, y_a))
                    run_b.append((x, y_b))
                else:
                    if run_rb >= 0:
                        if len(run_a) >= min_portal_cells:
                            portals.append(Portal(next_pid, l, r.room_id, run_rb, "h", run_a, run_b))
                            next_pid += 1
                        else:
                            narrow_rejects += 1
                    if can_cross:
                        run_rb = rb
                        run_a = [(x, y_a)]
                        run_b = [(x, y_b)]
                    else:
                        run_rb = -1
                        run_a = []
                        run_b = []
            if run_rb >= 0:
                if len(run_a) >= min_portal_cells:
                    portals.append(Portal(next_pid, l, r.room_id, run_rb, "h", run_a, run_b))
                    next_pid += 1
                else:
                    narrow_rejects += 1

    # Extract legal via-site regions connecting overlapping rooms across layers
    via_links: List[Tuple[int, int, int, int]] = []
    if not window.forbid_vias and NL > 1:
        pair_sites: Dict[Tuple[int, int], List[Tuple[int, int]]] = defaultdict(list)
        for y in range(H):
            yoff = y * W
            for x in range(W):
                if not via_flat[yoff + x]:
                    continue
                portal_checks += 1
                layer_rooms: List[int] = []
                for l in range(NL):
                    rid = cell_room[l * plane + yoff + x]
                    if rid >= 0:
                        layer_rooms.append(rid)
                for i in range(len(layer_rooms)):
                    for j in range(i + 1, len(layer_rooms)):
                        ra, rb = layer_rooms[i], layer_rooms[j]
                        if ra > rb:
                            ra, rb = rb, ra
                        pair_sites[(ra, rb)].append((x, y))

        # Keep up to 3 representative legal via anchors per room pair (first, median, last)
        for (ra, rb), sites in sorted(pair_sites.items()):
            picks = [sites[0]]
            if len(sites) >= 3:
                picks.append(sites[len(sites) // 2])
            if len(sites) >= 2:
                picks.append(sites[-1])
            seen_v: Set[Tuple[int, int]] = set()
            for vx, vy in picks:
                if (vx, vy) not in seen_v:
                    seen_v.add((vx, vy))
                    via_links.append((ra, rb, vx, vy))

    return RoomDecomposition(
        rooms=all_rooms,
        cell_room=cell_room,
        portals=portals,
        via_links=via_links,
        cell_visits=total_visits,
        rect_splits=total_splits,
        exact_checks=total_exact,
        portal_checks=portal_checks,
        narrow_slot_rejections=narrow_rejects,
        construction_batch_per_layer=construction_batch,
    )


def _octilinear_room_points(l: int, x0: int, y0: int, x1: int, y1: int) -> List[Point3]:
    """Return a 1- or 2-segment octilinear path strictly inside [min(x0,x1)..max] x [min(y0,y1)..max]."""
    if x0 == x1 and y0 == y1:
        return [(l, x0, y0)]
    dx = x1 - x0
    dy = y1 - y0
    if dx == 0 or dy == 0 or abs(dx) == abs(dy):
        return [(l, x0, y0), (l, x1, y1)]
    sx = 1 if dx > 0 else -1
    sy = 1 if dy > 0 else -1
    diag = min(abs(dx), abs(dy))
    mx = x0 + sx * diag
    my = y0 + sy * diag
    return [(l, x0, y0), (l, mx, my), (l, x1, y1)]


def _portal_anchor_indices(length: int) -> List[int]:
    if length <= 0:
        return []
    if length == 1:
        return [0]
    if length == 2:
        return [0, 1]
    return [0, length // 2, length - 1]


def run_expansion_rectangles(
    window: WindowSpec,
    *,
    min_portal_cells: int = 1,
    max_decisions: int = 100_000,
    allow_grid_fallback: bool = True,
    decomposition: Optional[RoomDecomposition] = None,
) -> Dict:
    """Search across Finch connected free rooms, legal portals, and via regions."""
    W, H, NL = window.width, window.height, window.nl
    plane = W * H
    decomp = decomposition if decomposition is not None else build_room_decomposition(
        window, min_portal_cells=min_portal_cells
    )

    build_work = decomp.cell_visits + decomp.exact_checks + decomp.portal_checks
    areas = [r.area for r in decomp.rooms]
    mean_area = round(sum(areas) / float(len(areas)), 2) if areas else 0.0
    max_area = max(areas) if areas else 0

    if not window.sources or not window.targets:
        return {
            "found": False,
            "decisions": 0,
            "total_decisions_with_fallback": 0,
            "rooms_count": len(decomp.rooms),
            "portals_count": len(decomp.portals),
            "via_links_count": len(decomp.via_links),
            "mean_room_area": mean_area,
            "max_room_area": max_area,
            "construction_cell_visits": decomp.cell_visits,
            "construction_rect_splits": decomp.rect_splits,
            "construction_exact_checks": decomp.exact_checks,
            "construction_portal_checks": decomp.portal_checks,
            "construction_total_work": build_work,
            "narrow_slot_rejections": decomp.narrow_slot_rejections,
            "search_edge_checks": 0,
            "search_via_checks": 0,
            "fallback_used": False,
            "fallback_decisions": 0,
            "fallback_checks": 0,
            "total_work": build_work,
            "path": [],
            "verified": False,
            "verify_reason": "no sources or targets",
            "length_cells": 0.0,
            "length_um": 0.0,
            "vias": 0,
            "bends": 0,
            "path_cost": 0.0,
            "batch_per_decision": summarize_batch_sizes([]),
            "batch_per_wave_exact_f": summarize_batch_sizes([]),
            "batch_per_wave_band_1step": summarize_batch_sizes([]),
            "wave_states_exact_f": summarize_batch_sizes([]),
            "construction_batch_per_layer": decomp.construction_batch_per_layer,
        }

    # Build portal/via/terminal anchor graph inside rooms.
    # Anchor ID -> (room_id, l, x, y)
    anchors: List[Tuple[int, int, int, int]] = []
    anchor_index: Dict[Tuple[int, int, int, int], int] = {}
    room_anchors: Dict[int, List[int]] = defaultdict(list)
    cross_edges: Dict[int, List[Tuple[int, float, bool]]] = defaultdict(list)  # aid -> [(aid2, cost, is_via)]

    def get_anchor(rid: int, l: int, x: int, y: int) -> int:
        key = (rid, l, x, y)
        aid = anchor_index.get(key)
        if aid is None:
            aid = len(anchors)
            anchors.append(key)
            anchor_index[key] = aid
            room_anchors[rid].append(aid)
        return aid

    src_aids: List[int] = []
    for l, x, y in window.sources:
        if not window.cell_free(l, x, y):
            continue
        rid = decomp.cell_room[(l * H + y) * W + x]
        if rid >= 0:
            src_aids.append(get_anchor(rid, l, x, y))

    tgt_aids: Set[int] = set()
    for l, x, y in window.targets:
        if not window.cell_free(l, x, y):
            continue
        rid = decomp.cell_room[(l * H + y) * W + x]
        if rid >= 0:
            tgt_aids.add(get_anchor(rid, l, x, y))

    # Add portal boundary anchors and cross-portal 1-step edges
    for p in decomp.portals:
        for idx in _portal_anchor_indices(len(p.cells_a)):
            xa, ya = p.cells_a[idx]
            xb, yb = p.cells_b[idx]
            aa = get_anchor(p.room_a, p.layer, xa, ya)
            ab = get_anchor(p.room_b, p.layer, xb, yb)
            cross_edges[aa].append((ab, 1.0, False))
            cross_edges[ab].append((aa, 1.0, False))

    # Add via anchors and inter-layer via edges
    for ra, rb, vx, vy in decomp.via_links:
        la = decomp.rooms[ra].layer
        lb = decomp.rooms[rb].layer
        aa = get_anchor(ra, la, vx, vy)
        ab = get_anchor(rb, lb, vx, vy)
        cross_edges[aa].append((ab, window.via_cost, True))
        cross_edges[ab].append((aa, window.via_cost, True))

    tx0, ty0, tx1, ty1, goal_layers = _target_bbox_and_layers(window.targets)
    min_via_sq = (window.via_spacing_um / window.grid_step_um) ** 2 if window.via_spacing_um > 0 else 0.0

    g_score: Dict[int, float] = {}
    parent: Dict[int, Optional[int]] = {}
    last_via: Dict[int, Optional[Tuple[int, int]]] = {}
    closed: Set[int] = set()
    heap: List[Tuple[float, int]] = []

    for aid in src_aids:
        _, l, x, y = anchors[aid]
        g_score[aid] = 0.0
        parent[aid] = None
        last_via[aid] = None
        h = _octile_to_bbox(x, y, tx0, ty0, tx1, ty1)
        heapq.heappush(heap, (h, aid))

    decisions = 0
    search_edge_checks = 0
    search_via_checks = 0
    found_aid: Optional[int] = None
    per_dec_batches: List[int] = []
    wave_exact_batches: List[int] = []
    wave_band_batches: List[int] = []
    wave_exact_states: List[int] = []

    def rect_fanout(q_aid: int) -> int:
        q_rid = anchors[q_aid][0]
        return max(0, len(room_anchors[q_rid]) - 1) + len(cross_edges.get(q_aid, ()))

    while heap:
        f_val, aid = heapq.heappop(heap)
        if aid in closed:
            continue
        if decisions >= max_decisions:
            break
        closed.add(aid)
        decisions += 1

        if aid in tgt_aids:
            found_aid = aid
            break

        rid, l, x, y = anchors[aid]
        gn = g_score[aid]
        cands_this_dec = 0

        # Intra-room transitions to all other portal/via/target anchors in the same free room
        for nb in room_anchors[rid]:
            if nb == aid or nb in closed:
                continue
            search_edge_checks += 1
            cands_this_dec += 1
            _, _, nx, ny = anchors[nb]
            dx, dy = nx - x, ny - y
            bend = window.bend_cost if (dx != 0 and dy != 0 and abs(dx) != abs(dy)) else 0.0
            ng = gn + octile_distance(x, y, nx, ny) + bend
            old_g = g_score.get(nb)
            if old_g is None or ng < old_g - 1e-9:
                g_score[nb] = ng
                parent[nb] = aid
                last_via[nb] = None
                h = _octile_to_bbox(nx, ny, tx0, ty0, tx1, ty1)
                heapq.heappush(heap, (ng + h, nb))

        # Cross-portal and via transitions from this anchor
        for nb, step_cost, is_via in cross_edges.get(aid, ()):
            if nb in closed:
                continue
            if is_via:
                search_via_checks += 1
                if not _via_spacing_ok_parent(parent, last_via, aid, x, y, min_via_sq):
                    continue
            else:
                search_edge_checks += 1
            cands_this_dec += 1
            ng = gn + step_cost
            old_g = g_score.get(nb)
            if old_g is None or ng < old_g - 1e-9:
                g_score[nb] = ng
                parent[nb] = aid
                last_via[nb] = (x, y) if is_via else None
                _, nl2, nx, ny = anchors[nb]
                h = _octile_to_bbox(nx, ny, tx0, ty0, tx1, ty1)
                heapq.heappush(heap, (ng + h, nb))

        per_dec_batches.append(cands_this_dec)
        if decisions <= 256 or (decisions & 15) == 0:
            ex_b, bd_b, st_b = _measure_wave_batch(heap, closed, f_val, rect_fanout, cands_this_dec)
            wave_exact_batches.append(ex_b)
            wave_band_batches.append(bd_b)
            wave_exact_states.append(st_b)

    # Reconstruct exact octilinear path across rooms, portals, and vias
    path: List[Point3] = []
    if found_aid is not None:
        aid_chain: List[int] = []
        cur: Optional[int] = found_aid
        while cur is not None:
            aid_chain.append(cur)
            cur = parent[cur]
        aid_chain.reverse()

        for i, aid in enumerate(aid_chain):
            rid, l, x, y = anchors[aid]
            if i == 0:
                path.append((l, x, y))
                continue
            prev_rid, pl, px, py = anchors[aid_chain[i - 1]]
            if pl != l:
                path.append((l, x, y))
            elif prev_rid == rid:
                seg_pts = _octilinear_room_points(l, px, py, x, y)
                path.extend(seg_pts[1:])
            else:
                path.append((l, x, y))

    fallback_used = False
    fallback_decisions = 0
    fallback_checks = 0
    ver = verify_path(window, path) if path else VerificationResult(False, "not found", 0, 0, 0, 0.0, 0.0, 0, 0, 0.0)
    if (not ver.ok) and allow_grid_fallback:
        fb = run_grid_astar(window, max_expansions=max_decisions * 3, record_waves=False)
        fallback_used = True
        fallback_decisions = fb["decisions"]
        fallback_checks = fb["total_work"]
        if fb["found"] and fb["verified"]:
            path = fb["path"]
            ver = verify_path(window, path)

    total_work = build_work + search_edge_checks + search_via_checks + fallback_checks
    return {
        "found": ver.ok,
        "decisions": decisions,
        "total_decisions_with_fallback": decisions + fallback_decisions,
        "rooms_count": len(decomp.rooms),
        "portals_count": len(decomp.portals),
        "via_links_count": len(decomp.via_links),
        "mean_room_area": mean_area,
        "max_room_area": max_area,
        "construction_cell_visits": decomp.cell_visits,
        "construction_rect_splits": decomp.rect_splits,
        "construction_exact_checks": decomp.exact_checks,
        "construction_portal_checks": decomp.portal_checks,
        "construction_total_work": build_work,
        "narrow_slot_rejections": decomp.narrow_slot_rejections,
        "search_edge_checks": search_edge_checks,
        "search_via_checks": search_via_checks,
        "fallback_used": fallback_used,
        "fallback_decisions": fallback_decisions,
        "fallback_checks": fallback_checks,
        "total_work": total_work,
        "path": path,
        "verified": ver.ok,
        "verify_reason": ver.reason,
        "length_cells": ver.length_cells,
        "length_um": ver.length_um,
        "vias": ver.vias,
        "bends": ver.bends,
        "path_cost": ver.total_cost,
        "batch_per_decision": summarize_batch_sizes(per_dec_batches),
        "batch_per_wave_exact_f": summarize_batch_sizes(wave_exact_batches),
        "batch_per_wave_band_1step": summarize_batch_sizes(wave_band_batches),
        "wave_states_exact_f": summarize_batch_sizes(wave_exact_states),
        "construction_batch_per_layer": decomp.construction_batch_per_layer,
    }


# ---------------------------------------------------------------------------
# Copper-Change Invalidation & Local Rebuild Benchmark
# ---------------------------------------------------------------------------


def propose_conflicting_trace(window: WindowSpec, ref_path: Sequence[Point3]) -> List[Tuple[int, int, int, int, int]]:
    """Construct a deterministic conflicting net trace crossing near the window's corridor.

    Returns a list of segments `(layer, x0, y0, x1, y1)` that represent another net
    being stamped across free space inside the window (avoiding sources/targets).
    """
    W, H = window.width, window.height
    protected = {(x, y) for (_, x, y) in window.sources} | {(x, y) for (_, x, y) in window.targets}

    # Choose a crossing coordinate near the midpoint of the reference path (or window center)
    if len(ref_path) >= 3:
        mid_l, mid_x, mid_y = ref_path[len(ref_path) // 2]
    else:
        mid_l, mid_x, mid_y = 0, W // 2, H // 2

    # Build a vertical or horizontal conflicting trace spanning ~50% of the window across mid_x/mid_y
    span = max(6, min(W, H) // 2)
    # Try a vertical trace at mid_x first; if it touches protected terminals, shift x slightly
    chosen_x = mid_x
    for offset in (0, 2, -2, 4, -4, 6, -6):
        cx = max(1, min(W - 2, mid_x + offset))
        y0 = max(0, mid_y - span // 2)
        y1 = min(H - 1, mid_y + span // 2)
        if not any((cx, yy) in protected for yy in range(y0, y1 + 1)):
            chosen_x = cx
            return [(mid_l, chosen_x, y0, chosen_x, y1)]
    # Fallback: short segment near window center avoiding terminals
    y0 = max(0, mid_y - 3)
    y1 = min(H - 1, mid_y + 3)
    return [(mid_l, chosen_x, y0, chosen_x, y1)]


def apply_copper_change(
    window: WindowSpec,
    segments: Sequence[Tuple[int, int, int, int, int]],
    *,
    stamp_radius_cells: Optional[int] = None,
) -> Tuple[WindowSpec, Set[Point3], Set[Tuple[int, int]]]:
    """Stamp a conflicting net's segments into a copy of `window` as foreign copper ('2').

    Returns `(updated_window, changed_cells_3d, invalidated_via_sites_2d)`.
    """
    W, H, NL = window.width, window.height, window.nl
    if stamp_radius_cells is None:
        need_um = window.track_width_um + window.clearance_um
        stamp_radius_cells = max(1, int(math.ceil(need_um / max(1.0, window.grid_step_um))) - 1)
    via_r_cells = max(
        stamp_radius_cells,
        int(math.ceil((0.5 * window.via_diam_um + 0.5 * window.track_width_um + window.clearance_um) / max(1.0, window.grid_step_um))),
    )
    protected_3d = set(window.sources) | set(window.targets)

    grid_mut = [[list(row) for row in layer] for layer in window.free_grid]
    via_mut = [list(row) for row in window.via_legal]
    changed_3d: Set[Point3] = set()
    changed_vias: Set[Tuple[int, int]] = set()

    for l, x0, y0, x1, y1 in segments:
        if not (0 <= l < NL):
            continue
        steps = max(abs(x1 - x0), abs(y1 - y0), 1)
        for s in range(steps + 1):
            cx = int(round(x0 + (x1 - x0) * (s / float(steps))))
            cy = int(round(y0 + (y1 - y0) * (s / float(steps))))
            for dy in range(-stamp_radius_cells, stamp_radius_cells + 1):
                yy = cy + dy
                if not (0 <= yy < H):
                    continue
                for dx in range(-stamp_radius_cells, stamp_radius_cells + 1):
                    if dx * dx + dy * dy > stamp_radius_cells * stamp_radius_cells:
                        continue
                    xx = cx + dx
                    if not (0 <= xx < W):
                        continue
                    if (l, xx, yy) in protected_3d:
                        continue
                    if grid_mut[l][yy][xx] == "1":
                        grid_mut[l][yy][xx] = "2"
                        changed_3d.add((l, xx, yy))
            for dy in range(-via_r_cells, via_r_cells + 1):
                yy = cy + dy
                if not (0 <= yy < H):
                    continue
                for dx in range(-via_r_cells, via_r_cells + 1):
                    if dx * dx + dy * dy > via_r_cells * via_r_cells:
                        continue
                    xx = cx + dx
                    if 0 <= xx < W and via_mut[yy][xx] == "1":
                        via_mut[yy][xx] = "0"
                        changed_vias.add((xx, yy))

    new_win = WindowSpec(
        window_id=window.window_id + "_after_copper",
        board=window.board,
        bucket=window.bucket,
        phase=window.phase,
        net_name=window.net_name,
        width=W,
        height=H,
        nl=NL,
        grid_step_um=window.grid_step_um,
        track_width_um=window.track_width_um,
        clearance_um=window.clearance_um,
        via_diam_um=window.via_diam_um,
        via_drill_um=window.via_drill_um,
        via_spacing_um=window.via_spacing_um,
        via_cost=window.via_cost,
        bend_cost=window.bend_cost,
        forbid_vias=window.forbid_vias,
        free_grid=[["".join(r) for r in layer] for layer in grid_mut],
        via_legal=["".join(r) for r in via_mut],
        blocked_edges=set(window.blocked_edges),
        sources=list(window.sources),
        targets=list(window.targets),
        hard=window.hard,
    )
    return new_win, changed_3d, changed_vias


def measure_copper_invalidation(
    window: WindowSpec,
    decomp: RoomDecomposition,
    segments: Sequence[Tuple[int, int, int, int, int]],
    *,
    min_portal_cells: int = 1,
) -> Dict:
    """Measure local invalidation & rebuild cost for Arm 2 (and Arm 1) after a copper change."""
    W, H, NL = window.width, window.height, window.nl
    plane = W * H
    updated_win, changed_3d, changed_vias = apply_copper_change(window, segments)
    free_new, via_new, edge_new = updated_win.build_edge_masks()

    # Identify rooms invalidated by changed copper cells
    inv_rooms_by_layer: Dict[int, Set[int]] = defaultdict(set)
    for l, x, y in changed_3d:
        rid = decomp.cell_room[(l * H + y) * W + x]
        if rid >= 0:
            inv_rooms_by_layer[l].add(rid)

    inv_room_ids: Set[int] = set()
    for rids in inv_rooms_by_layer.values():
        inv_room_ids |= rids

    # Count portals & via links invalidated
    portals_inv = sum(
        1 for p in decomp.portals if p.room_a in inv_room_ids or p.room_b in inv_room_ids
    )
    via_links_inv = sum(
        1
        for (ra, rb, vx, vy) in decomp.via_links
        if ra in inv_room_ids or rb in inv_room_ids or (vx, vy) in changed_vias
    )

    # Locally re-decompose ONLY the cells that belonged to invalidated rooms
    cell_room_new = list(decomp.cell_room)
    rebuild_visits = 0
    rebuild_splits = 0
    rebuild_exact = 0
    rebuild_portal_checks = 0
    new_rooms_created = 0
    next_rid = len(decomp.rooms)

    for l, rids in sorted(inv_rooms_by_layer.items()):
        lbase = l * plane
        region_cells: Set[int] = set()
        for rid in sorted(rids):
            r = decomp.rooms[rid]
            for yy in range(r.y0, r.y1 + 1):
                row_off = yy * W
                for xx in range(r.x0, r.x1 + 1):
                    cell_room_new[lbase + row_off + xx] = -1
                    region_cells.add(row_off + xx)
                    rebuild_visits += 1
        new_rooms, next_rid, visits, splits, exact = _decompose_region_layer(
            l, W, H, free_new, edge_new, cell_room_new, region_cells, next_rid
        )
        new_rooms_created += len(new_rooms)
        rebuild_visits += visits
        rebuild_splits += splits
        rebuild_exact += exact
        # Charge boundary portal rescan around every newly created room
        for nr in new_rooms:
            rebuild_portal_checks += 2 * (nr.width + nr.height)
            # Charge via-site rescan inside newly created rooms
            for yy in range(nr.y0, nr.y1 + 1):
                for xx in range(nr.x0, nr.x1 + 1):
                    if via_new[yy * W + xx]:
                        rebuild_portal_checks += 1

    # Also charge via-site checks on untouched rooms hit by changed_vias
    rebuild_portal_checks += len(changed_vias)

    rebuild_total_work = rebuild_visits + rebuild_exact + rebuild_portal_checks
    initial_build_work = max(1, decomp.cell_visits + decomp.exact_checks + decomp.portal_checks)

    return {
        "changed_copper_cells": len(changed_3d),
        "invalidated_via_sites": len(changed_vias),
        "rooms_before": len(decomp.rooms),
        "rooms_invalidated": len(inv_room_ids),
        "new_rooms_created": new_rooms_created,
        "rooms_after": len(decomp.rooms) - len(inv_room_ids) + new_rooms_created,
        "portals_invalidated": portals_inv,
        "via_links_invalidated": via_links_inv,
        "invalidation_cell_visits": rebuild_visits,
        "rebuild_rect_splits": rebuild_splits,
        "rebuild_exact_checks": rebuild_exact,
        "rebuild_portal_checks": rebuild_portal_checks,
        "rebuild_total_work": rebuild_total_work,
        "rebuild_fraction_of_initial_build": round(rebuild_total_work / float(initial_build_work), 4),
        # Line exploration has no persistent room mesh; invalidation work is zero.
        "line_exploration_invalidation_work": 0,
    }


# ---------------------------------------------------------------------------
# Full Window Replay + Report Aggregation
# ---------------------------------------------------------------------------


def replay_window(
    window: WindowSpec,
    *,
    min_portal_cells: int = 1,
    max_expansions: int = 300_000,
) -> Dict:
    """Run Baseline Grid A*, Arm 1 (Line Exploration), Arm 2 (Expansion Rectangles), and copper invalidation."""
    grid_res = run_grid_astar(window, max_expansions=max_expansions)
    line_res = run_line_exploration(window, max_decisions=max_expansions)
    decomp = build_room_decomposition(window, min_portal_cells=min_portal_cells)
    rect_res = run_expansion_rectangles(
        window,
        min_portal_cells=min_portal_cells,
        max_decisions=max_expansions,
        decomposition=decomp,
    )

    ref_path = grid_res["path"] or window.baseline_path
    conflict_segs = propose_conflicting_trace(window, ref_path)
    inv_res = measure_copper_invalidation(window, decomp, conflict_segs, min_portal_cells=min_portal_cells)

    g_dec = max(1, grid_res["decisions"])
    g_work = max(1, grid_res["total_work"])

    def strip_path(d: Dict) -> Dict:
        return {k: v for k, v in d.items() if k != "path"}

    return {
        "window_id": window.window_id,
        "board": window.board,
        "bucket": window.bucket,
        "phase": window.phase,
        "net_name": window.net_name,
        "dims": [window.nl, window.width, window.height],
        "grid_step_um": window.grid_step_um,
        "track_width_um": window.track_width_um,
        "clearance_um": window.clearance_um,
        "via_diam_um": window.via_diam_um,
        "blocked_ratio": window.blocked_ratio,
        "foreign_copper_ratio": window.foreign_copper_ratio,
        "via_legal_ratio": window.via_legal_ratio,
        "hyperroute_live": {
            "expansions": window.hyperroute_expansions,
            "path_len": window.hyperroute_path_len,
            "vias": window.hyperroute_vias,
        },
        "grid_astar": strip_path(grid_res),
        "line_exploration": strip_path(line_res),
        "expansion_rectangles": strip_path(rect_res),
        "copper_invalidation": inv_res,
        "ratios": {
            "line_decisions_vs_grid": round(line_res["total_decisions_with_fallback"] / float(g_dec), 4),
            "line_work_vs_grid": round(line_res["total_work"] / float(g_work), 4),
            "line_geom_queries_vs_grid_work": round(line_res["geometric_ray_queries"] / float(g_work), 4),
            "rect_decisions_vs_grid": round(rect_res["total_decisions_with_fallback"] / float(g_dec), 4),
            "rect_work_vs_grid": round(rect_res["total_work"] / float(g_work), 4),
            "rect_search_only_work_vs_grid": round(
                (rect_res["search_edge_checks"] + rect_res["search_via_checks"] + rect_res["fallback_checks"])
                / float(g_work),
                4,
            ),
        },
    }


def compute_verdicts(window_results: Sequence[Dict]) -> Dict:
    """Compute summary statistics and explicit verdicts for Arm 1, Arm 2, and Step R7."""
    if not window_results:
        return {
            "windows_count": 0,
            "all_paths_verified": False,
            "line_exploration_verdict": "no_data",
            "expansion_rectangles_verdict": "no_data",
            "step_r7_gpu_trigger": "no_data",
        }

    all_verified = all(
        r["grid_astar"]["verified"]
        and r["line_exploration"]["verified"]
        and r["expansion_rectangles"]["verified"]
        for r in window_results
    )

    line_dec_ratios = [r["ratios"]["line_decisions_vs_grid"] for r in window_results]
    line_work_ratios = [r["ratios"]["line_work_vs_grid"] for r in window_results]
    rect_dec_ratios = [r["ratios"]["rect_decisions_vs_grid"] for r in window_results]
    rect_work_ratios = [r["ratios"]["rect_work_vs_grid"] for r in window_results]

    line_p50_dec_batch = [r["line_exploration"]["batch_per_decision"]["p50"] for r in window_results]
    line_max_dec_batch = max(r["line_exploration"]["batch_per_decision"]["max"] for r in window_results)
    line_p50_exact_wave = [r["line_exploration"]["batch_per_wave_exact_f"]["p50"] for r in window_results]
    line_p95_exact_wave = [r["line_exploration"]["batch_per_wave_exact_f"]["p95"] for r in window_results]
    line_max_exact_wave = max(r["line_exploration"]["batch_per_wave_exact_f"]["max"] for r in window_results)
    line_max_band_wave = max(r["line_exploration"]["batch_per_wave_band_1step"]["max"] for r in window_results)

    rect_p50_dec_batch = [r["expansion_rectangles"]["batch_per_decision"]["p50"] for r in window_results]
    rect_max_dec_batch = max(r["expansion_rectangles"]["batch_per_decision"]["max"] for r in window_results)
    rect_p50_exact_wave = [r["expansion_rectangles"]["batch_per_wave_exact_f"]["p50"] for r in window_results]
    rect_p95_exact_wave = [r["expansion_rectangles"]["batch_per_wave_exact_f"]["p95"] for r in window_results]
    rect_max_exact_wave = max(r["expansion_rectangles"]["batch_per_wave_exact_f"]["max"] for r in window_results)
    rect_max_band_wave = max(r["expansion_rectangles"]["batch_per_wave_band_1step"]["max"] for r in window_results)

    # Step R7 GPU filter trigger requires thousands of concurrent independent geometric queries
    # (>= 1024 concurrent queries at typical decision/exact-f wave scale) to amortize dispatch/sync.
    max_exact_wave_any = max(line_max_exact_wave, rect_max_exact_wave)
    max_dec_any = max(line_max_dec_batch, rect_max_dec_batch)
    median_p50_exact_wave = statistics.median(line_p50_exact_wave + rect_p50_exact_wave)
    median_p95_exact_wave = statistics.median(line_p95_exact_wave + rect_p95_exact_wave)
    r7_open = max_dec_any >= 1024 or median_p95_exact_wave >= 1024

    open_wins = [r for r in window_results if r["blocked_ratio"] < 0.30]
    cong_wins = [r for r in window_results if r["blocked_ratio"] >= 0.30]

    return {
        "windows_count": len(window_results),
        "open_windows_count": len(open_wins),
        "congested_windows_count": len(cong_wins),
        "all_paths_verified": all_verified,
        "line_exploration": {
            "median_decisions_vs_grid": round(statistics.median(line_dec_ratios), 4),
            "median_total_work_vs_grid": round(statistics.median(line_work_ratios), 4),
            "open_median_decisions_vs_grid": round(
                statistics.median([r["ratios"]["line_decisions_vs_grid"] for r in open_wins]), 4
            )
            if open_wins
            else None,
            "congested_median_decisions_vs_grid": round(
                statistics.median([r["ratios"]["line_decisions_vs_grid"] for r in cong_wins]), 4
            )
            if cong_wins
            else None,
            "median_per_decision_batch_p50": round(statistics.median(line_p50_dec_batch), 2),
            "max_per_decision_batch": line_max_dec_batch,
            "median_wave_exact_f_p50": round(statistics.median(line_p50_exact_wave), 2),
            "median_wave_exact_f_p95": round(statistics.median(line_p95_exact_wave), 2),
            "max_wave_exact_f_batch": line_max_exact_wave,
            "max_wave_band_1step_batch": line_max_band_wave,
        },
        "expansion_rectangles": {
            "median_decisions_vs_grid": round(statistics.median(rect_dec_ratios), 4),
            "median_total_work_vs_grid": round(statistics.median(rect_work_ratios), 4),
            "open_median_decisions_vs_grid": round(
                statistics.median([r["ratios"]["rect_decisions_vs_grid"] for r in open_wins]), 4
            )
            if open_wins
            else None,
            "congested_median_decisions_vs_grid": round(
                statistics.median([r["ratios"]["rect_decisions_vs_grid"] for r in cong_wins]), 4
            )
            if cong_wins
            else None,
            "median_per_decision_batch_p50": round(statistics.median(rect_p50_dec_batch), 2),
            "max_per_decision_batch": rect_max_dec_batch,
            "median_wave_exact_f_p50": round(statistics.median(rect_p50_exact_wave), 2),
            "median_wave_exact_f_p95": round(statistics.median(rect_p95_exact_wave), 2),
            "max_wave_exact_f_batch": rect_max_exact_wave,
            "max_wave_band_1step_batch": rect_max_band_wave,
        },
        "step_r7_gpu_trigger": {
            "open_r7": bool(r7_open),
            "verdict": "GO" if r7_open else "NO-GO",
            "max_per_decision_batch_any_arm": max_dec_any,
            "median_wave_exact_f_p50_any_arm": round(median_p50_exact_wave, 2),
            "median_wave_exact_f_p95_any_arm": round(median_p95_exact_wave, 2),
            "max_exact_f_wave_batch_any_arm": max_exact_wave_any,
            "threshold_concurrent_queries": 1024,
            "reason": (
                "Concurrent geometric query batches reach GPU-amortizable scale (>=1024)."
                if r7_open
                else "Per-decision batches are single-digit to tens and typical exact-f waves stay far below GPU dispatch amortization (~1024+ independent queries per launch)."
            ),
        },
    }


def format_markdown_table(window_results: Sequence[Dict]) -> str:
    """Render a compact Markdown summary table of all replayed windows."""
    lines = [
        "| Window | Regime | Dims (L×W×H) | Blocked | Grid A* dec | Line dec (×Grid) | Line work (×Grid) | Rect dec (×Grid) | Rect work (×Grid) | Rooms | Inv. rebuild | Verified | Line batch p50/p95/max (dec) | Line wave max (f / +1) | Rect batch p50/p95/max (dec) |",
        "|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|:---:|---:|---:|---:|",
    ]
    for r in window_results:
        nl, w, h = r["dims"]
        ga = r["grid_astar"]
        le = r["line_exploration"]
        er = r["expansion_rectangles"]
        inv = r["copper_invalidation"]
        rat = r["ratios"]
        ok = "PASS" if (ga["verified"] and le["verified"] and er["verified"]) else "FAIL"
        lb = le["batch_per_decision"]
        rb = er["batch_per_decision"]
        lines.append(
            f"| `{r['window_id']}` | {r['bucket']} | {nl}×{w}×{h} | {r['blocked_ratio']*100:.1f}% "
            f"| {ga['decisions']:,} "
            f"| {le['total_decisions_with_fallback']:,} ({rat['line_decisions_vs_grid']:.2f}×) "
            f"| {le['total_work']:,} ({rat['line_work_vs_grid']:.2f}×) "
            f"| {er['total_decisions_with_fallback']:,} ({rat['rect_decisions_vs_grid']:.2f}×) "
            f"| {er['total_work']:,} ({rat['rect_work_vs_grid']:.2f}×) "
            f"| {er['rooms_count']:,} "
            f"| {inv['rebuild_total_work']:,} ({inv['rebuild_fraction_of_initial_build']*100:.1f}%) "
            f"| {ok} "
            f"| {lb['p50']:.0f}/{lb['p95']:.0f}/{lb['max']} "
            f"| {le['batch_per_wave_exact_f']['max']} / {le['batch_per_wave_band_1step']['max']} "
            f"| {rb['p50']:.0f}/{rb['p95']:.0f}/{rb['max']} |"
        )
    return "\n".join(lines)


def load_window(path: Path) -> WindowSpec:
    with open(path, encoding="utf-8") as f:
        return WindowSpec.from_dict(json.load(f))


# ---------------------------------------------------------------------------
# Plan Item 240: Free-Angle vs Grid Path Measurement on Open Connections
# ---------------------------------------------------------------------------

FREE_ANGLE_CLASSES = ("grid_path", "off_grid_45_only", "free_angle_only", "no_path")
FREE_ANGLE_KILL_THRESHOLD = 20


def _build_same_net_copper_index(routed: Dict) -> Dict[str, Dict]:
    """Pre-index routed tracks and vias per net with spatial buckets for O(1) pad-to-copper lookup."""
    import kicad_noswig as ns

    tracks_by_net: Dict[str, List[Dict]] = defaultdict(list)
    vias_by_net: Dict[str, List[Dict]] = defaultdict(list)
    for t in routed["tracks"]:
        if t.get("net"):
            tracks_by_net[t["net"]].append(t)
    for v in routed["vias"]:
        if v.get("net"):
            vias_by_net[v["net"]].append(v)

    index: Dict[str, Dict] = {}
    all_nets = set(tracks_by_net) | set(vias_by_net)
    cell_nm = 100_000  # 100 um spatial bucket for fast contact union & pad matching
    for net in all_nets:
        tracks = tracks_by_net.get(net, [])
        vias = vias_by_net.get(net, [])
        n_items = len(tracks) + len(vias)
        parent = list(range(n_items))

        def find(a: int) -> int:
            while parent[a] != a:
                parent[a] = parent[parent[a]]
                a = parent[a]
            return a

        def union(a: int, b: int) -> None:
            ra, rb = find(a), find(b)
            if ra != rb:
                parent[rb] = ra

        buckets: Dict[Tuple[str, int, int], List[int]] = defaultdict(list)
        end_buckets: Dict[Tuple[str, int, int], List[int]] = defaultdict(list)
        for ti, t in enumerate(tracks):
            layer = t["layer"]
            for end in ("start_nm", "end_nm"):
                x, y = t[end]
                end_buckets[(layer, int(x // 10_000), int(y // 10_000))].append(ti)
                buckets[(layer, int(x // cell_nm), int(y // cell_nm))].append(ti)
        via_layer_cache = [ns.via_layers(routed, v) for v in vias]
        for vi, (v, vlayers) in enumerate(zip(vias, via_layer_cache)):
            idx = len(tracks) + vi
            x, y = v["pos_nm"]
            for layer in vlayers:
                end_buckets[(layer, int(x // 10_000), int(y // 10_000))].append(idx)
                buckets[(layer, int(x // cell_nm), int(y // cell_nm))].append(idx)

        for (layer, bx, by), items in list(end_buckets.items()):
            first = items[0]
            for it in items[1:]:
                union(first, it)
            for dx in (-1, 0, 1):
                for dy in (-1, 0, 1):
                    if dx == 0 and dy == 0:
                        continue
                    other = end_buckets.get((layer, bx + dx, by + dy))
                    if other:
                        union(first, other[0])

        # Group copper vertices by union-find component root once per net.
        d2c = routed["canonical_to_dsn"]
        comp_pts: Dict[int, List[Tuple[str, float, float]]] = defaultdict(list)
        for ti, t in enumerate(tracks):
            root = find(ti)
            dsn_layer = d2c.get(t["layer"], t["layer"])
            for end in ("start_nm", "end_nm"):
                x_nm, y_nm = t[end]
                comp_pts[root].append((dsn_layer, x_nm * 1e-3, -y_nm * 1e-3))
        for vi, v in enumerate(vias):
            root = find(len(tracks) + vi)
            x_nm, y_nm = v["pos_nm"]
            comp_pts[root].append(("*", x_nm * 1e-3, -y_nm * 1e-3))

        index[net] = {
            "tracks": tracks,
            "vias": vias,
            "via_layers": via_layer_cache,
            "buckets": buckets,
            "roots": [find(i) for i in range(n_items)],
            "comp_pts": comp_pts,
            "cell_nm": cell_nm,
        }
    return index


def _same_net_copper_by_group(
    routed: Dict,
    pad_groups: Tuple[Sequence[int], Sequence[int]],
    copper_index: Optional[Dict[str, Dict]] = None,
) -> Tuple[List[Tuple[str, float, float]], List[Tuple[str, float, float]]]:
    """Return same-net routed copper vertices (dsn_layer, x_um, y_um_dsn) belonging to each pad group."""
    import kicad_noswig as ns

    net_names = {routed["pads"][i]["net"] for g in pad_groups for i in g if 0 <= i < len(routed["pads"])}
    if not net_names:
        return [], []
    target_net = next(iter(net_names))
    if copper_index is None:
        copper_index = _build_same_net_copper_index(routed)
    entry = copper_index.get(target_net)
    if not entry:
        return [], []

    tracks = entry["tracks"]
    vias = entry["vias"]
    buckets = entry["buckets"]
    roots = entry["roots"]
    comp_pts = entry["comp_pts"]
    cell_nm = entry["cell_nm"]
    n_tracks = len(tracks)

    group_roots: List[Set[int]] = [set(), set()]
    for gi, g in enumerate(pad_groups):
        for pi in g:
            pad = routed["pads"][pi]
            bbox = pad["shape"].get("bbox")
            if bbox is None:
                px, py = pad["pos_nm"]
                x0 = x1 = px
                y0 = y1 = py
            else:
                x0, y0, x1, y1 = bbox
            bx0 = int((x0 - 100_000) // cell_nm)
            bx1 = int((x1 + 100_000) // cell_nm)
            by0 = int((y0 - 100_000) // cell_nm)
            by1 = int((y1 + 100_000) // cell_nm)
            px, py = pad["pos_nm"]
            seen_items: Set[int] = set()
            for layer in pad["cu_layers"]:
                for bx in range(bx0, bx1 + 1):
                    for by in range(by0, by1 + 1):
                        for item_idx in buckets.get((layer, bx, by), ()):
                            if item_idx in seen_items:
                                continue
                            seen_items.add(item_idx)
                            root = roots[item_idx]
                            if root in group_roots[gi]:
                                continue
                            if item_idx < n_tracks:
                                t = tracks[item_idx]
                                for end in ("start_nm", "end_nm"):
                                    if math.dist(t[end], (px, py)) <= 50_000 or any(
                                        ns._poly_poly_dist_nm([t[end]], poly) <= t["width_nm"] * 0.5 + 1000
                                        for poly in pad["shape"]["polys"]
                                    ):
                                        group_roots[gi].add(root)
                                        break
                            else:
                                v = vias[item_idx - n_tracks]
                                if math.dist(v["pos_nm"], (px, py)) <= v["size_nm"] * 0.5 + 50_000:
                                    group_roots[gi].add(root)

    out: List[List[Tuple[str, float, float]]] = [[], []]
    for gi in (0, 1):
        for r in sorted(group_roots[gi]):
            out[gi].extend(comp_pts.get(r, ()))
    return out[0], out[1]


def extract_open_connections_from_run(
    run_dir: Path,
    board_name: str,
) -> Tuple[List[Dict], Tuple[float, float, float]]:
    """Extract all KiCad-reported open connections and grid parameters from a saved bench.py run."""
    import designer_replay as dr
    import kicad_noswig as ns

    base = Path(run_dir) / board_name
    drc_path = Path(str(base) + ".routed.drc.json")
    route_json_path = Path(str(base) + ".route.json")
    routed_pcb_path = Path(str(base) + ".routed.kicad_pcb")

    with open(drc_path, encoding="utf-8") as f:
        items = json.load(f).get("unconnected_items", [])
    with open(route_json_path, encoding="utf-8") as f:
        route_meta = json.load(f)
    grid_um = float(route_meta.get("grid_um", 100.0))

    if not items:
        return [], (grid_um, 0.0, 0.0)

    routed = dr.read_pcb(str(routed_pcb_path))
    if routed["tracks"] or routed["vias"]:
        grid = dr.lattice(routed, grid_um)
        # Convert KiCad Y-down phase to DSN Y-up phase.
        grid = (float(grid[0]), float(grid[1]), float((-grid[2]) % grid[0]))
    else:
        grid = (grid_um, 0.0, 0.0)

    groups = dr.open_groups(routed, items)
    import kicad_roundtrip as rt
    off_pad_ids = {id(p) for p, _ in ns.off_board_pads_from_board(routed, rt.pad_place)}
    copper_index = _build_same_net_copper_index(routed)
    conns: List[Dict] = []
    for edge, (item, pair) in enumerate(zip(items, groups), 1):
        pad_indices_a = [i for i in pair[0] if id(routed["pads"][i]) not in off_pad_ids]
        pad_indices_b = [i for i in pair[1] if id(routed["pads"][i]) not in off_pad_ids]
        if not pad_indices_a or not pad_indices_b:
            continue
        first_pad = routed["pads"][pad_indices_a[0]]
        net = first_pad["net"]
        dsn_net = ns._dsn_net_name(net)
        end_items = item.get("items", [])
        ax = float(end_items[0]["pos"]["x"]) * 1000.0
        ay = -float(end_items[0]["pos"]["y"]) * 1000.0
        bx = float(end_items[1]["pos"]["x"]) * 1000.0
        by = -float(end_items[1]["pos"]["y"]) * 1000.0
        pads_a = [
            (
                routed["pads"][i]["ref"],
                routed["pads"][i]["number"],
                routed["pads"][i]["pos_nm"][0] * 1e-3,
                -routed["pads"][i]["pos_nm"][1] * 1e-3,
            )
            for i in pad_indices_a
        ]
        pads_b = [
            (
                routed["pads"][i]["ref"],
                routed["pads"][i]["number"],
                routed["pads"][i]["pos_nm"][0] * 1e-3,
                -routed["pads"][i]["pos_nm"][1] * 1e-3,
            )
            for i in pad_indices_b
        ]
        cu_a, cu_b = _same_net_copper_by_group(routed, (pad_indices_a, pad_indices_b), copper_index)
        conns.append(
            {
                "id": f"edge_{edge}",
                "edge": edge,
                "board": board_name,
                "net": net,
                "dsn_net": dsn_net,
                "ends": " <-> ".join(e.get("description", "") for e in end_items),
                "anchor_a": (ax, ay),
                "anchor_b": (bx, by),
                "pads_a": pads_a,
                "pads_b": pads_b,
                "cu_a": cu_a,
                "cu_b": cu_b,
            }
        )
    return conns, grid


def run_free_angle_fixture(
    verifier_exe: Path,
    dsn_path: Path,
    rules: Sequence[str],
    connections: Sequence[Dict],
    *,
    grid_um: float,
    phase: Tuple[float, float] = (0.0, 0.0),
    ses_path: Optional[Path] = None,
    include_routed: bool = False,
    extra_args: Sequence[str] = (),
) -> List[Dict]:
    """Run `kr_verify_fixture BOARD.dsn free-angle ...` and parse per-connection JSON lines."""
    import subprocess
    import kicad_roundtrip as rt

    if not connections:
        return []
    cmd = [
        str(verifier_exe),
        str(dsn_path),
        "free-angle",
        "--grid-um",
        f"{grid_um:.6f}",
        "--phase-x",
        f"{phase[0]:.6f}",
        "--phase-y",
        f"{phase[1]:.6f}",
        "--routed",
        "1" if include_routed else "0",
        *list(rules),
        *list(extra_args),
    ]
    if include_routed and ses_path is not None:
        cmd.extend(["--ses", str(ses_path)])

    lines: List[str] = []
    for c in connections:
        cid = str(c["id"])
        ax, ay = c["anchor_a"]
        bx, by = c["anchor_b"]
        lines.append(f"conn\t{cid}\t{c['dsn_net']}\t{ax:.4f}\t{ay:.4f}\t{bx:.4f}\t{by:.4f}")
        for ref, pin, px, py in c["pads_a"]:
            lines.append(f"pad_a\t{cid}\t{ref}\t{pin}\t{px:.4f}\t{py:.4f}")
        for ref, pin, px, py in c["pads_b"]:
            lines.append(f"pad_b\t{cid}\t{ref}\t{pin}\t{px:.4f}\t{py:.4f}")
        if include_routed:
            for layer, cx, cy in c.get("cu_a", ()):
                lines.append(f"cu_a\t{cid}\t{layer}\t{cx:.4f}\t{cy:.4f}")
            for layer, cx, cy in c.get("cu_b", ()):
                lines.append(f"cu_b\t{cid}\t{layer}\t{cx:.4f}\t{cy:.4f}")

    done = rt.run_hidden(
        cmd,
        input="\n".join(lines) + "\n",
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        encoding="utf-8",
    )
    if done.returncode != 0:
        raise RuntimeError(f"kr_verify_fixture free-angle failed on {dsn_path}: {done.stderr.strip()}")
    parsed = [json.loads(line) for line in done.stdout.splitlines() if line.strip()]
    if len(parsed) != len(connections):
        raise RuntimeError(
            f"kr_verify_fixture free-angle returned {len(parsed)} rows for {len(connections)} connections"
        )
    return parsed


def analyze_board_free_angle(
    run_dir: Path,
    board_name: str,
    verifier_exe: Path,
    *,
    extra_args: Sequence[str] = (),
) -> Dict:
    """Measure bare-board and routed-copper path classes for every open connection on one board."""
    import kicad_roundtrip as rt

    base = Path(run_dir) / board_name
    dsn_path = Path(str(base) + ".dsn")
    ses_path = Path(str(base) + ".ses")
    pcb_path = Path(str(base) + ".kicad_pcb")

    conns, grid = extract_open_connections_from_run(run_dir, board_name)
    if not conns:
        return {
            "board": board_name,
            "grid_um": grid[0],
            "open": 0,
            "connections": [],
        }

    rules = rt.project_rules(str(pcb_path)) if pcb_path.exists() else []
    bare_res = run_free_angle_fixture(
        verifier_exe,
        dsn_path,
        rules,
        conns,
        grid_um=grid[0],
        phase=(grid[1], grid[2]),
        include_routed=False,
        extra_args=extra_args,
    )
    routed_res = run_free_angle_fixture(
        verifier_exe,
        dsn_path,
        rules,
        conns,
        grid_um=grid[0],
        phase=(grid[1], grid[2]),
        ses_path=ses_path,
        include_routed=True,
        extra_args=extra_args,
    )

    merged: List[Dict] = []
    for c, br, rr in zip(conns, bare_res, routed_res):
        merged.append(
            {
                "board": board_name,
                "edge": c["edge"],
                "net": c["net"],
                "dsn_net": c["dsn_net"],
                "ends": c["ends"],
                "bare": br,
                "routed": rr,
            }
        )
    return {
        "board": board_name,
        "grid_um": grid[0],
        "open": len(merged),
        "connections": merged,
    }


SHIFT_AXES = {"original": (0, 0), "x": (1, 0), "y": (0, 1), "xy": (1, 1)}


def shift_searches(verifier, dsn, rules, connections, grid, session, threads, limit=120_000):
    """Run independent instances of item 240's grid stage, in fixed output order."""
    pitch, x0, y0 = grid
    if not math.isfinite(pitch) or pitch <= 0:
        raise ValueError("invalid grid pitch")

    def search(axes):
        dx, dy = axes
        return run_free_angle_fixture(
            verifier, dsn, rules, connections, grid_um=pitch,
            phase=(x0 + dx * pitch / 2, y0 + dy * pitch / 2),
            ses_path=session, include_routed=session is not None,
            extra_args=["--grid-only", "1", "--max-grid-exp", str(limit)],
        )

    with ThreadPoolExecutor(max_workers=threads) as pool:
        arms = list(pool.map(search, SHIFT_AXES.values()))
    return [dict(zip(SHIFT_AXES, rows)) for rows in zip(*arms)]


def _is_valid_window(win):
    return (
        isinstance(win, (list, tuple))
        and len(win) == 4
        and all(isinstance(v, (int, float)) and not isinstance(v, bool) and math.isfinite(v) for v in win)
        and win[0] <= win[2]
        and win[1] <= win[3]
    )


def shift_comparison(arms):
    """Screen for candidates only. A board copy must still pass connectivity and DRC."""
    original = arms["original"]
    window = original["window"]
    if not _is_valid_window(window):
        raise ValueError(f"invalid shift window: {window!r}")
    results = {}
    candidates = []
    for name, row in arms.items():
        if row["window"] != window:
            raise ValueError(f"shift window mismatch on {name}: {row['window']!r} != {window!r}")
        status = row["note"]
        if status not in ("verified_grid", "exhausted", "work_limit", "no_access", "via_pruned", "rejected"):
            raise ValueError(f"unusable grid result: {status}")
        if status == "verified_grid" and not (row["verified"] and row["has_grid_path"]):
            raise ValueError("missing exact grid verification")
        comparable = all(original["access"]) and all(row["access"])
        is_candidate = comparable and original["note"] == "exhausted" and status == "verified_grid"
        if is_candidate:
            candidates.append(name)
        results[name] = {
            "status": status, "access": row["access"], "comparable": comparable,
            "expansions": row["ops"]["grid_expansions"],
            "segments": sum(max(0, len(w) - 3) for w in row["wires"]),
            "vias": len(row["via_sites"]),
            "wires": row["wires"] if is_candidate else [],
            "via_sites": row["via_sites"] if is_candidate else [],
        }
    return {"window": window, "grids": results, "candidate_shifts": candidates}


def shift_summary(rows):
    summary = {"candidates": sum(bool(row["candidate_shifts"]) for row in rows)}
    for name in SHIFT_AXES:
        grids = [row["grids"][name] for row in rows]
        summary[name] = {
            "status": dict(Counter(g["status"] for g in grids)),
            "excluded_access": sum(not g["comparable"] for g in grids),
            "expansions": sum(g["expansions"] for g in grids),
        }
    return summary


_SHIFT_TRACK_RE = re.compile(r"^Track \[.*\] on ([^,]+), length ([0-9.]+) mm$")
_SHIFT_VIA_RE = re.compile(r"^Via \[.*\] on (.+) - (.+)$")


def _norm_layer(routed_pcb, name):
    return routed_pcb.get("dsn_to_canonical", {}).get(name, name)


def _via_layer_set(routed_pcb, layers):
    norm = [_norm_layer(routed_pcb, l) for l in layers]
    stack = routed_pcb.get("copper_canonical")
    if stack and len(norm) == 2 and norm[0] in stack and norm[1] in stack:
        i0, i1 = stack.index(norm[0]), stack.index(norm[1])
        return frozenset(stack[min(i0, i1):max(i0, i1) + 1])
    if set(norm) == {"F.Cu", "B.Cu"}:
        board_layers = {"F.Cu", "B.Cu"}
        for s in routed_pcb.get("tracks", ()):
            board_layers.add(_norm_layer(routed_pcb, s["layer"]))
        for v in routed_pcb.get("vias", ()):
            board_layers.update(_norm_layer(routed_pcb, l) for l in v["layers"])
        for p in routed_pcb.get("pads", ()):
            board_layers.update(_norm_layer(routed_pcb, l) for l in p.get("cu_layers", ()))
        return frozenset(board_layers)
    return frozenset(norm)


def _layers_connected_at_vertex(routed_pcb, net, layers_a, layers_b, pt):
    if layers_a & layers_b:
        return True
    for v in routed_pcb.get("vias", ()):
        if v.get("net") != net:
            continue
        vp = (v["pos_nm"][0] * 1e-3, -v["pos_nm"][1] * 1e-3)
        if math.hypot(vp[0] - pt[0], vp[1] - pt[1]) <= 2.0:
            vl = _via_layer_set(routed_pcb, v["layers"])
            if (vl & layers_a) and (vl & layers_b):
                return True
    for p in routed_pcb.get("pads", ()):
        if p.get("net") != net or p.get("type") != "thru_hole":
            continue
        pl = frozenset(_norm_layer(routed_pcb, l) for l in p.get("cu_layers", ()))
        if not ((pl & layers_a) and (pl & layers_b)):
            continue
        pp = (p["pos_nm"][0] * 1e-3, -p["pos_nm"][1] * 1e-3)
        if math.hypot(pp[0] - pt[0], pp[1] - pt[1]) <= 2.0:
            return True
    return False


def _copper_item_endpoints(routed_pcb, net, desc, anchor=None):
    """Return [(anchor_um, [endpoint_um, ...], layer_set)] for routed tracks/vias matching a KiCad DRC description."""
    out = []
    m = _SHIFT_TRACK_RE.match(desc)
    if m:
        layer, length_mm = _norm_layer(routed_pcb, m.group(1)), m.group(2)
        for s in routed_pcb["tracks"]:
            if s["net"] != net or s["kind"] != "segment" or _norm_layer(routed_pcb, s["layer"]) != layer:
                continue
            p1 = (s["start_nm"][0] * 1e-3, -s["start_nm"][1] * 1e-3)
            p2 = (s["end_nm"][0] * 1e-3, -s["end_nm"][1] * 1e-3)
            if f"{math.hypot(p2[0] - p1[0], p2[1] - p1[1]) / 1000.0:.4f}" != length_mm:
                continue
            if anchor is None or math.hypot(p1[0] - anchor[0], p1[1] - anchor[1]) <= 2.0:
                out.append((p1, [p1, p2], frozenset((layer,))))
        return out
    m = _SHIFT_VIA_RE.match(desc)
    if m:
        layers = [_norm_layer(routed_pcb, m.group(1)), _norm_layer(routed_pcb, m.group(2))]
        for v in routed_pcb["vias"]:
            if v["net"] != net or [_norm_layer(routed_pcb, l) for l in v["layers"]] != layers:
                continue
            p = (v["pos_nm"][0] * 1e-3, -v["pos_nm"][1] * 1e-3)
            if anchor is None or math.hypot(p[0] - anchor[0], p[1] - anchor[1]) <= 2.0:
                out.append((p, [p], _via_layer_set(routed_pcb, v["layers"])))
        return out
    return out


def _bare_window_from_pads(pa, pb, outers):
    _, a, b = min(((math.hypot(x1 - x2, y1 - y2), (x1, y1), (x2, y2)) for x1, y1 in pa for x2, y2 in pb))
    x0, x1 = min(a[0], b[0]), max(a[0], b[0])
    y0, y1 = min(a[1], b[1]), max(a[1], b[1])
    span = max(x1 - x0, y1 - y0)
    margin = max(4000.0, min(12000.0, span * 0.25))
    win = [x0 - margin, y0 - margin, x1 + margin, y1 + margin]
    pts = [pt for poly in outers for pt in poly]
    if pts:
        ox0 = min(p[0] * 1e-3 for p in pts) - 1000.0
        ox1 = max(p[0] * 1e-3 for p in pts) + 1000.0
        oy0 = min(-p[1] * 1e-3 for p in pts) - 1000.0
        oy1 = max(-p[1] * 1e-3 for p in pts) + 1000.0
        win = [max(win[0], ox0), max(win[1], oy0), min(win[2], ox1), min(win[3], oy1)]
    return win


def _item240_duplicate_pin_bare_window_ok(routed_pcb, conn, actual_window, ref_window):
    """Verify both the new suffixed-pad bare window and item 240's collapsed bare window exactly."""
    if not (_is_valid_window(actual_window) and _is_valid_window(ref_window)):
        return False
    if list(actual_window) == list(ref_window):
        return False
    first_pos = {}
    for p in routed_pcb["pads"]:
        k = (p["net"], p["ref"], p["number"])
        if k not in first_pos:
            first_pos[k] = (p["pos_nm"][0] * 1e-3, -p["pos_nm"][1] * 1e-3)
    net = conn["net"]
    collapsed = False
    for side in ("pads_a", "pads_b"):
        for ref_name, pin, x, y in conn[side]:
            fp = first_pos.get((net, ref_name, pin))
            if fp is not None and math.hypot(fp[0] - x, fp[1] - y) > 2.0:
                collapsed = True
    if not collapsed:
        return False
    actual_pa = [(x, y) for _, _, x, y in conn["pads_a"]]
    actual_pb = [(x, y) for _, _, x, y in conn["pads_b"]]
    ref_pa = [first_pos.get((net, r, p), (x, y)) for r, p, x, y in conn["pads_a"]]
    ref_pb = [first_pos.get((net, r, p), (x, y)) for r, p, x, y in conn["pads_b"]]
    if not actual_pa or not actual_pb:
        return False
    outers = routed_pcb.get("outers", ())
    expected_actual = _bare_window_from_pads(actual_pa, actual_pb, outers)
    expected_ref = _bare_window_from_pads(ref_pa, ref_pb, outers)
    return (
        all(abs(u - v) <= 1.0 for u, v in zip(expected_actual, actual_window))
        and all(abs(u - v) <= 1.0 for u, v in zip(expected_ref, ref_window))
    )


def match_shift_edges(connections, reference, routed_pcb=None):
    """KiCad can reverse or reorder the two ends. Never guess between duplicate descriptions."""
    def key(c):
        return c["dsn_net"], tuple(sorted(c["ends"].split(" <-> ")))

    saved = defaultdict(list)
    for c in connections:
        saved[key(c)].append(c)
    counts = Counter(key(c) for c in reference)
    matched, missing_refs = [], []
    used_src = set()
    for ref in reference:
        choices = saved[key(ref)]
        if len(choices) != 1 or counts[key(ref)] != 1:
            missing_refs.append(ref)
            continue
        c = choices[0].copy()
        used_src.add(c["edge"])
        if c["ends"] != ref["ends"]:
            for prefix in ("pads", "cu", "anchor"):
                a, b = prefix + "_a", prefix + "_b"
                c[a], c[b] = c[b], c[a]
        c["id"] = ref["bare"]["id"]
        matched.append((c, ref))

    # KiCad DRC can break a tie between two copper items meeting at the same ratsnest vertex
    # differently across session imports. Match only when one end is identical and the routed
    # board has a unique electrically connected copper item matching item 240's description at that vertex.
    still_missing = []
    if routed_pcb is not None and missing_refs:
        rem_src = [c for c in connections if c["edge"] not in used_src]
        ref_candidates = {}
        src_hits = Counter()
        for ref in missing_refs:
            r_parts = ref["ends"].split(" <-> ")
            if len(r_parts) != 2:
                ref_candidates[ref["edge"]] = []
                continue
            ra, rb = r_parts
            cands = []
            for c in rem_src:
                if c["dsn_net"] != ref["dsn_net"]:
                    continue
                c_parts = c["ends"].split(" <-> ")
                if len(c_parts) != 2:
                    continue
                ca, cb = c_parts
                for swapped, (sa, sb) in ((False, (ca, cb)), (True, (cb, ca))):
                    if sa == ra and sb != rb:
                        side, s_desc, r_desc = 1, sb, rb
                        s_anc = c["anchor_a"] if swapped else c["anchor_b"]
                    elif sb == rb and sa != ra:
                        side, s_desc, r_desc = 0, sa, ra
                        s_anc = c["anchor_b"] if swapped else c["anchor_a"]
                    else:
                        continue
                    src_verts = [
                        (pt, layers)
                        for _, pts, layers in _copper_item_endpoints(routed_pcb, c["net"], s_desc, s_anc)
                        for pt in pts
                    ]
                    if not src_verts:
                        continue
                    incident = [
                        anc
                        for anc, pts, r_layers in _copper_item_endpoints(routed_pcb, c["net"], r_desc, None)
                        if any(
                            math.hypot(p[0] - q[0], p[1] - q[1]) <= 2.0
                            and _layers_connected_at_vertex(routed_pcb, c["net"], s_layers, r_layers, p)
                            for p in pts
                            for q, s_layers in src_verts
                        )
                    ]
                    if len(incident) == 1:
                        cands.append((c, swapped, side, incident[0], s_desc, r_desc))
            ref_candidates[ref["edge"]] = cands
            for cand in cands:
                src_hits[cand[0]["edge"]] += 1

        for ref in missing_refs:
            cands = ref_candidates.get(ref["edge"], [])
            if len(cands) != 1 or src_hits[cands[0][0]["edge"]] != 1:
                still_missing.append(ref["edge"])
                continue
            src_c, swapped, side, new_anchor, s_desc, r_desc = cands[0]
            c = src_c.copy()
            if swapped:
                for prefix in ("pads", "cu", "anchor"):
                    a, b = prefix + "_a", prefix + "_b"
                    c[a], c[b] = c[b], c[a]
            c["anchor_b" if side == 1 else "anchor_a"] = new_anchor
            c["id"] = ref["bare"]["id"]
            c["anchor_resolution"] = {
                "side": "b" if side == 1 else "a",
                "drc_end": s_desc,
                "item240_end": r_desc,
            }
            matched.append((c, ref))
        matched.sort(key=lambda pair: pair[1]["edge"])
    else:
        still_missing = [ref["edge"] for ref in missing_refs]
    return matched, still_missing


def shift_board(directory, ref, expected_sha, expansions, verifier, threads):
    import designer_replay as dr
    import kicad_roundtrip as rt

    name = ref["board"]
    base = directory / name
    dsn = base.with_suffix(".dsn")
    ses = base.with_suffix(".ses")
    drc = json.loads(base.with_suffix(".routed.drc.json").read_text(encoding="utf-8"))
    meta = json.loads(base.with_suffix(".route.json").read_text(encoding="utf-8"))
    design = dsn.read_bytes()
    if drc["kicad_version"] != "10.0.9" or not re.search(rb'\(host_version "10\.0\.9(?:-[^"]+)?"\)', design):
        raise ValueError(f"{name}: expected a KiCad 10.0.9 export and DRC report")
    if hashlib.sha256(ses.read_bytes()).hexdigest() != expected_sha or meta["expansions"] != expansions:
        raise ValueError(f"{name}: session or expansion count differs from item 240")
    connections, grid = extract_open_connections_from_run(directory, name)
    if len(connections) != ref["open"] or grid[0] != ref["grid_um"]:
        raise ValueError(f"{name}: open count or pitch differs from item 240")
    routed_pcb = dr.read_pcb(str(base.with_suffix(".routed.kicad_pcb"))) if connections else None
    matched, missing = match_shift_edges(connections, ref["connections"], routed_pcb=routed_pcb)
    rules = rt.project_rules(str(base.with_suffix(".kicad_pcb")))
    rows = []
    for c, r in matched:
        entry = {"edge": r["edge"], "source_edge": c["edge"], "net": r["net"], "ends": r["ends"]}
        if "anchor_resolution" in c:
            entry["anchor_resolution"] = c["anchor_resolution"]
        rows.append(entry)
    summary = {}
    for mode, session in (("bare", None), ("routed", ses)):
        results = shift_searches(verifier, dsn, rules, [c for c, _ in matched], grid, session, threads)
        for row, (c, r), arms in zip(rows, matched, results):
            win0 = arms["original"]["window"]
            for arm in arms.values():
                if arm["id"] != r[mode]["id"] or arm["net"] != r["dsn_net"] or arm["window"] != win0:
                    raise ValueError(f"{name} edge {r['edge']}: {mode} identity or window differs from item 240")
                if arm["window"] != r[mode]["window"]:
                    if (mode == "bare" and routed_pcb is not None
                            and _item240_duplicate_pin_bare_window_ok(routed_pcb, c, arm["window"], r["bare"]["window"])):
                        row["bare_item240_window"] = r["bare"]["window"]
                    else:
                        raise ValueError(f"{name} edge {r['edge']}: {mode} identity or window differs from item 240")
            row[mode] = shift_comparison(arms)
        summary[mode] = shift_summary([row[mode] for row in rows])
    return {
        "board": name, "session_sha256": expected_sha, "dsn_sha256": hashlib.sha256(design).hexdigest(),
        "router_expansions": expansions,
        "grid_um": grid[0], "phase_um": [round(v, 6) for v in grid[1:]], "rules": rules,
        "open": ref["open"], "unmatched_edges": missing, "summary": summary, "connections": rows,
    }


def shift_ledger(directories, verifier, threads):
    root = Path(__file__).resolve().parents[1]
    record = root / "bench/sweeps/2026-12-25_item240-free-angle-open/results.json"
    ledger = json.loads(record.read_text(encoding="utf-8"))
    expansions = {}
    for path in ledger["baseline_records"].values():
        history = json.loads((root / path).read_text(encoding="utf-8"))
        expansions.update({b["board"]: b["expansions"] for b in history["routers"]["hyperroute"]})
    runs = {}
    for directory in directories:
        reports = sorted(Path(directory).glob("*.routed.drc.json"))
        if not reports:
            raise ValueError(f"{directory}: no routed DRC reports")
        for report in reports:
            name = report.name[:-len(".routed.drc.json")]
            if name in runs or name not in ledger["session_sha256"]:
                raise ValueError(f"{name}: duplicate or unknown board")
            runs[name] = report.parent
    boards, missing = [], {}
    for ref in ledger["boards"]:
        name = ref["board"]
        sha = ledger["session_sha256"][name]
        if name not in runs:
            missing[name] = sha
            continue
        board = shift_board(runs[name], ref, sha, expansions[name], verifier, threads)
        boards.append(board)
        print(f"{name}: {len(board['connections'])}/{ref['open']} matching windows", file=sys.stderr)
    return {"item": 319, "stage": "clearance_screen", "missing_session_sha256": missing, "boards": boards}


def summarize_free_angle_ledger(
    board_results: Sequence[Dict],
    *,
    kill_threshold: int = FREE_ANGLE_KILL_THRESHOLD,
) -> Dict:
    """Summarize 29-board bare-board and routed-copper counts and evaluate Item 240's Kill gate."""

    def tally(rows: Sequence[Dict], key: str) -> Dict:
        counts = {cls: 0 for cls in FREE_ANGLE_CLASSES}
        ops_sum = {
            "grid_expansions": 0,
            "offgrid45_expansions": 0,
            "free_angle_expansions": 0,
            "clearance_checks": 0,
            "via_checks": 0,
            "exact_predicates": 0,
            "verify_calls": 0,
            "waypoints_built": 0,
            "total_operations": 0,
        }
        verified_paths = 0
        for r in rows:
            res = r[key]
            cls = res["path_class"]
            counts[cls] = counts.get(cls, 0) + 1
            if res.get("verified"):
                verified_paths += 1
            for ok in ops_sum:
                ops_sum[ok] += int(res.get("ops", {}).get(ok, 0))
        return {
            "open": len(rows),
            "grid_path": counts["grid_path"],
            "off_grid_45_only": counts["off_grid_45_only"],
            "free_angle_only": counts["free_angle_only"],
            "no_path": counts["no_path"],
            "non_grid_total": counts["off_grid_45_only"] + counts["free_angle_only"],
            "verified_paths": verified_paths,
            "ops": ops_sum,
        }

    per_board: List[Dict] = []
    all_rows: List[Dict] = []
    for b in board_results:
        conns = b["connections"]
        all_rows.extend(conns)
        per_board.append(
            {
                "board": b["board"],
                "grid_um": b.get("grid_um", 0.0),
                "open": len(conns),
                "bare": tally(conns, "bare"),
                "routed": tally(conns, "routed"),
            }
        )

    tot_bare = tally(all_rows, "bare")
    tot_routed = tally(all_rows, "routed")
    kill_triggered = tot_routed["free_angle_only"] < kill_threshold
    return {
        "boards_count": len(board_results),
        "open_connections": len(all_rows),
        "kill_threshold": kill_threshold,
        "bare": tot_bare,
        "routed": tot_routed,
        "kill_criterion": {
            "threshold_free_angle_only": kill_threshold,
            "routed_free_angle_only": tot_routed["free_angle_only"],
            "bare_free_angle_only": tot_bare["free_angle_only"],
            "routed_off_grid_45_only": tot_routed["off_grid_45_only"],
            "bare_off_grid_45_only": tot_bare["off_grid_45_only"],
            "close_items_241_and_245": kill_triggered,
            "verdict": "KILL_241_245" if kill_triggered else "KEEP_241_245",
        },
        "boards": per_board,
    }


def format_free_angle_markdown(summary: Dict) -> str:
    """Format a Markdown classification table across all boards for bare-board and routed-copper cases."""
    lines = [
        "| Board | Open | Bare: grid | Bare: off-grid 45 | Bare: free-angle only | Bare: no path | Routed: grid | Routed: off-grid 45 | Routed: free-angle only | Routed: no path |",
        "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|",
    ]
    for b in summary["boards"]:
        ba, ro = b["bare"], b["routed"]
        lines.append(
            f"| `{b['board']}` | {b['open']} | {ba['grid_path']} | {ba['off_grid_45_only']} "
            f"| {ba['free_angle_only']} | {ba['no_path']} | {ro['grid_path']} "
            f"| {ro['off_grid_45_only']} | {ro['free_angle_only']} | {ro['no_path']} |"
        )
    ba, ro = summary["bare"], summary["routed"]
    lines.append(
        f"| **All ({summary['boards_count']} boards)** | **{summary['open_connections']}** "
        f"| **{ba['grid_path']}** | **{ba['off_grid_45_only']}** | **{ba['free_angle_only']}** | **{ba['no_path']}** "
        f"| **{ro['grid_path']}** | **{ro['off_grid_45_only']}** | **{ro['free_angle_only']}** | **{ro['no_path']}** |"
    )
    return "\n".join(lines)


def main(argv: Optional[Sequence[str]] = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--window", action="append", default=[], help="Path to a window JSON file (repeatable).")
    ap.add_argument("--windows-dir", default="", help="Directory of window *.json files to replay.")
    ap.add_argument("--free-angle-runs", action="append", default=[], help="Run directory from bench.py for Item 240 free-angle replay (repeatable).")
    ap.add_argument("--shift-runs", action="append", default=[], help="Replay saved item 240 inputs on four grids (repeatable).")
    ap.add_argument("--shift-threads", type=int, choices=(1, 4), default=1, help="Concurrent grid replays for item 319.")
    ap.add_argument("--verifier", default="", help="Path to kr_verify_fixture for free-angle or shifted grid replay.")
    ap.add_argument("--min-portal-cells", type=int, default=1, help="Minimum portal opening width in grid cells.")
    ap.add_argument("--max-expansions", type=int, default=300_000, help="Expansion cap per search arm.")
    ap.add_argument("--out-json", default="", help="Optional path to write JSON results.")
    ap.add_argument("--out-md", default="", help="Optional path to write Markdown summary table.")
    args = ap.parse_args(argv)

    if args.shift_runs:
        if not args.verifier or not args.out_json or args.free_angle_runs or args.window or args.windows_dir:
            ap.error("use --shift-runs with --verifier and --out-json as a separate study")
        payload = shift_ledger(args.shift_runs, Path(args.verifier), args.shift_threads)
        output = Path(args.out_json)
        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_text(json.dumps(payload, separators=(",", ":")) + "\n", encoding="utf-8")
        return 0

    if args.free_angle_runs:
        if not args.verifier:
            print("error: --free-angle-runs requires --verifier", file=sys.stderr)
            return 2
        verifier = Path(args.verifier)
        board_results: List[Dict] = []
        for rdir in args.free_angle_runs:
            rd = Path(rdir)
            drcs = sorted(rd.glob("*.routed.drc.json"))
            for drc in drcs:
                name = drc.name[: -len(".routed.drc.json")]
                b_res = analyze_board_free_angle(rd, name, verifier)
                board_results.append(b_res)
                if b_res["open"] > 0:
                    s_one = summarize_free_angle_ledger([b_res])
                    ba, ro = s_one["bare"], s_one["routed"]
                    print(
                        f"item240 {name}: open={b_res['open']} "
                        f"bare={ba['grid_path']}/{ba['off_grid_45_only']}/{ba['free_angle_only']}/{ba['no_path']} "
                        f"routed={ro['grid_path']}/{ro['off_grid_45_only']}/{ro['free_angle_only']}/{ro['no_path']}",
                        file=sys.stderr,
                        flush=True,
                    )
        summary = summarize_free_angle_ledger(board_results)
        payload = {
            "item": 240,
            "summary": summary,
            "boards": board_results,
        }
        if args.out_json:
            out_p = Path(args.out_json)
            out_p.parent.mkdir(parents=True, exist_ok=True)
            out_p.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
        md = format_free_angle_markdown(summary)
        if args.out_md:
            out_m = Path(args.out_md)
            out_m.parent.mkdir(parents=True, exist_ok=True)
            out_m.write_text(md + "\n", encoding="utf-8")
        else:
            print(md)
        return 0

    paths: List[Path] = [Path(p) for p in args.window]
    if args.windows_dir:
        paths.extend(sorted(Path(args.windows_dir).glob("*.json")))
    if not paths:
        print("error: provide at least one --window or --windows-dir", file=sys.stderr)
        return 2

    results: List[Dict] = []
    for p in paths:
        win = load_window(p)
        results.append(
            replay_window(
                win,
                min_portal_cells=args.min_portal_cells,
                max_expansions=args.max_expansions,
            )
        )

    summary = compute_verdicts(results)
    payload = {
        "step": "R2",
        "min_portal_cells": args.min_portal_cells,
        "max_expansions": args.max_expansions,
        "summary": summary,
        "windows": results,
    }

    if args.out_json:
        out_p = Path(args.out_json)
        out_p.parent.mkdir(parents=True, exist_ok=True)
        out_p.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")

    md = format_markdown_table(results)
    if args.out_md:
        out_m = Path(args.out_md)
        out_m.parent.mkdir(parents=True, exist_ok=True)
        out_m.write_text(md + "\n", encoding="utf-8")
    else:
        print(md)

    return 0 if summary["all_paths_verified"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
