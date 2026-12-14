#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Conflict-graph replay screen over earlier negotiation paths (Step R1).

Implements the replay experiment proposed in ``docs/PCB_ROUTING_SPEED_RESEARCH.md`` and
tracked as Step R1 in ``docs/NEXT_STEPS.md``:

Given a pass-by-pass negotiation trace (per-pass routed segments/vias, per-net rules,
HyperRoute conflict sets, and per-net A* expansions/searches), at each trigger checkpoint
pass ``t``:

1. Build the active pass-``t`` net-level conflict graph using HyperRoute's exact
   routed-to-routed clearance rules (matching ``src/router_negotiate.cpp``'s
   ``net_exact_conflict`` / ``segment_exact_conflict_with`` including ``routed_margin_um``,
   ``hole_clearance_um``, ``hole_to_hole_um``, and ``kZeroGap``).
2. Identify recurring conflict clusters (natural connected components and localized BFS
   neighborhoods around the highest-recurrence / highest-cost conflicts).
3. Collect all distinct earlier whole-net paths each cluster net found in passes ``1..t``.
4. Freeze all surrounding non-cluster nets at their pass-``t`` copper and filter every
   cluster candidate for exact clearance against the frozen board (also measuring an
   unfrozen internal-only upper bound to separate boundary-blocking from path-generation
   limits).
5. Build the candidate conflict graph and solve for a deterministic maximum-connections
   compatible selection via exact branch-and-bound (with a fixed solver node budget).
6. Independently verify zero clearance violations in the selected copper and compare
   against:
   - the pass-``t``-only compatible subset (isolating the value of earlier paths ``1..t-1``),
   - the original remaining negotiation passes ``t+1..P`` (connections restored, work to
     build and solve the graph, and searches/expansions potentially avoided).

Every metric is deterministic and machine-independent (connections, conflict nets,
pairwise geometry checks, solver nodes, searches, and A* expansions). No wall-clock
speed claims are made.
"""
from __future__ import annotations

import argparse
from collections import deque
from dataclasses import dataclass
import hashlib
import json
import math
import sys
from typing import Any


@dataclass(frozen=True)
class NetMeta:
    """Per-net routing rules matching HyperRoute's ``NetPlan``."""

    net_id: int
    name: str
    w: float
    c: float
    via_dia: float
    via_drill: float
    pads: int
    hpwl: float


@dataclass(frozen=True)
class BoardMeta:
    """Board-wide grid and clearance parameters matching ``GridRouter``."""

    grid_um: float
    w_def_um: float
    c_def_um: float
    nx: int
    ny: int
    nl: int
    hole_clearance_um: float
    hole_to_hole_um: float
    routed_margin_um: float
    k_zero_gap_um: float
    nets: dict[int, NetMeta]

    @property
    def eps_um(self) -> float:
        return 1e-9 * self.grid_um


@dataclass(frozen=True)
class SegmentGeom:
    """Canonicalized single-layer track segment (or zero-length point) in grid units."""

    layer: int
    x0: int
    y0: int
    x1: int
    y1: int
    narrow: int
    min_x: int
    min_y: int
    max_x: int
    max_y: int


_BUCKET_SIZE = 64


@dataclass(frozen=True)
class RouteCandidate:
    """One distinct whole-net route captured from a negotiation pass."""

    net_id: int
    cand_id: int
    first_pass: int
    passes: tuple[int, ...]
    routed: int
    connections: int
    segments: tuple[SegmentGeom, ...]
    segs_by_layer: dict[int, tuple[SegmentGeom, ...]]
    seg_buckets_by_layer: dict[int, dict[tuple[int, int], tuple[SegmentGeom, ...]]]
    all_seg_buckets: dict[tuple[int, int], tuple[SegmentGeom, ...]]
    vias: tuple[tuple[int, int], ...]
    bbox: tuple[int, int, int, int]  # (min_x, min_y, max_x, max_y); max < min if empty
    wire_length_cells: float
    fingerprint: str

    @property
    def is_empty(self) -> bool:
        return self.bbox[2] < self.bbox[0]


@dataclass(frozen=True)
class PassRecord:
    """One negotiation pass captured from HyperRoute."""

    pass_num: int
    pass_expansions: int
    pass_searches: int
    conflict_vertices: int
    routed_nets: tuple[int, ...]
    conflict_nets: tuple[int, ...]
    net_work: dict[int, tuple[int, int]]  # net_id -> (expansions, searches)
    net_states: dict[int, RouteCandidate]


@dataclass(frozen=True)
class FinalRecord:
    """Final post-negotiation summary captured from HyperRoute."""

    iterations: int
    total_expansions: int
    total_searches: int
    final_nets: dict[int, tuple[int, int]]  # net_id -> (routed, connections)


@dataclass(frozen=True)
class ReplayTrace:
    """Complete pass-by-pass negotiation trace for one board."""

    meta: BoardMeta
    passes: tuple[PassRecord, ...]
    final: FinalRecord


@dataclass
class WorkCounter:
    """Machine-independent work counters for conflict-graph build and solve."""

    pair_checks: int = 0
    cache_hits: int = 0
    bbox_rejects: int = 0
    seg_bbox_rejects: int = 0
    geom_checks: int = 0

    def to_dict(self) -> dict[str, int]:
        return {
            "pair_checks": self.pair_checks,
            "cache_hits": self.cache_hits,
            "bbox_rejects": self.bbox_rejects,
            "seg_bbox_rejects": self.seg_bbox_rejects,
            "geom_checks": self.geom_checks,
        }


def _canonical_seg(raw: list[int] | tuple[int, ...]) -> tuple[int, int, int, int, int, int]:
    layer, x0, y0, x1, y1, narrow = (int(raw[0]), int(raw[1]), int(raw[2]), int(raw[3]), int(raw[4]), int(raw[5]))
    if (x1, y1) < (x0, y0):
        x0, y0, x1, y1 = x1, y1, x0, y0
    return (layer, x0, y0, x1, y1, 1 if narrow else 0)


def make_candidate(
    net_id: int,
    cand_id: int,
    first_pass: int,
    routed: int,
    connections: int,
    raw_conns: list[dict[str, Any]],
    passes: tuple[int, ...] | None = None,
) -> RouteCandidate:
    """Build a canonical, deduplicated ``RouteCandidate`` from trace connection geometry."""
    seg_set: set[tuple[int, int, int, int, int, int]] = set()
    via_set: set[tuple[int, int]] = set()
    for conn in raw_conns:
        for seg in conn.get("segs", ()):
            seg_set.add(_canonical_seg(seg))
        for via in conn.get("vias", ()):
            via_set.add((int(via[0]), int(via[1])))

    sorted_segs = sorted(seg_set)
    sorted_vias = tuple(sorted(via_set))

    by_layer_lists: dict[int, list[SegmentGeom]] = {}
    seg_objs: list[SegmentGeom] = []
    min_x = 10**9
    min_y = 10**9
    max_x = -(10**9)
    max_y = -(10**9)
    wire_len = 0.0

    for layer, x0, y0, x1, y1, narrow in sorted_segs:
        sx0 = x0 if x0 <= x1 else x1
        sx1 = x1 if x0 <= x1 else x0
        sy0 = y0 if y0 <= y1 else y1
        sy1 = y1 if y0 <= y1 else y0
        sg = SegmentGeom(layer, x0, y0, x1, y1, narrow, sx0, sy0, sx1, sy1)
        seg_objs.append(sg)
        by_layer_lists.setdefault(layer, []).append(sg)
        if sx0 < min_x:
            min_x = sx0
        if sy0 < min_y:
            min_y = sy0
        if sx1 > max_x:
            max_x = sx1
        if sy1 > max_y:
            max_y = sy1
        if x0 != x1 or y0 != y1:
            wire_len += math.hypot(x1 - x0, y1 - y0)

    for vx, vy in sorted_vias:
        if vx < min_x:
            min_x = vx
        if vy < min_y:
            min_y = vy
        if vx > max_x:
            max_x = vx
        if vy > max_y:
            max_y = vy

    bbox = (min_x, min_y, max_x, max_y) if (seg_objs or sorted_vias) else (0, 0, -1, -1)
    by_layer = {layer: tuple(items) for layer, items in sorted(by_layer_lists.items())}

    # 2D grid buckets for fast exact clearance queries on large multi-pin/power nets.
    seg_buckets_by_layer: dict[int, dict[tuple[int, int], tuple[SegmentGeom, ...]]] = {}
    all_bucket_lists: dict[tuple[int, int], list[SegmentGeom]] = {}
    if len(seg_objs) > 16:
        for layer, items in by_layer.items():
            lbuckets: dict[tuple[int, int], list[SegmentGeom]] = {}
            for sg in items:
                bx0 = sg.min_x // _BUCKET_SIZE
                bx1 = sg.max_x // _BUCKET_SIZE
                by0 = sg.min_y // _BUCKET_SIZE
                by1 = sg.max_y // _BUCKET_SIZE
                for bx in range(bx0, bx1 + 1):
                    for by in range(by0, by1 + 1):
                        key = (bx, by)
                        lbuckets.setdefault(key, []).append(sg)
                        all_bucket_lists.setdefault(key, []).append(sg)
            seg_buckets_by_layer[layer] = {k: tuple(v) for k, v in lbuckets.items()}
    all_seg_buckets = {k: tuple(v) for k, v in all_bucket_lists.items()}

    h = hashlib.sha256()
    h.update(f"{routed}:{connections}:".encode("ascii"))
    for s in sorted_segs:
        h.update(f"S{s[0]},{s[1]},{s[2]},{s[3]},{s[4]},{s[5]};".encode("ascii"))
    for vx, vy in sorted_vias:
        h.update(f"V{vx},{vy};".encode("ascii"))
    fp = h.hexdigest()[:24]

    return RouteCandidate(
        net_id=net_id,
        cand_id=cand_id,
        first_pass=first_pass,
        passes=passes if passes is not None else (first_pass,),
        routed=int(routed),
        connections=int(connections),
        segments=tuple(seg_objs),
        segs_by_layer=by_layer,
        seg_buckets_by_layer=seg_buckets_by_layer,
        all_seg_buckets=all_seg_buckets,
        vias=sorted_vias,
        bbox=bbox,
        wire_length_cells=round(wire_len, 6),
        fingerprint=fp,
    )


def load_trace(path: str) -> ReplayTrace:
    """Load a JSONL pass-by-pass trace produced by the R1 trace instrumentation."""
    meta: BoardMeta | None = None
    passes: list[PassRecord] = []
    final: FinalRecord | None = None

    with open(path, encoding="utf-8") as fh:
        for line_no, raw in enumerate(fh, 1):
            line = raw.strip()
            if not line:
                continue
            obj = json.loads(line)
            kind = obj.get("type")
            if kind == "meta":
                nets = {
                    int(n["id"]): NetMeta(
                        net_id=int(n["id"]),
                        name=str(n["name"]),
                        w=float(n["w"]),
                        c=float(n["c"]),
                        via_dia=float(n["via_dia"]),
                        via_drill=float(n["via_drill"]),
                        pads=int(n["pads"]),
                        hpwl=float(n["hpwl"]),
                    )
                    for n in obj["nets"]
                }
                meta = BoardMeta(
                    grid_um=float(obj["grid_um"]),
                    w_def_um=float(obj["w_def_um"]),
                    c_def_um=float(obj["c_def_um"]),
                    nx=int(obj["nx"]),
                    ny=int(obj["ny"]),
                    nl=int(obj["nl"]),
                    hole_clearance_um=float(obj["hole_clearance_um"]),
                    hole_to_hole_um=float(obj["hole_to_hole_um"]),
                    routed_margin_um=float(obj["routed_margin_um"]),
                    k_zero_gap_um=float(obj.get("k_zero_gap_um", 1e-6)),
                    nets=nets,
                )
            elif kind == "pass":
                pnum = int(obj["pass"])
                net_work = {
                    int(k): (int(v[0]), int(v[1]))
                    for k, v in obj.get("net_work", {}).items()
                }
                net_states: dict[int, RouteCandidate] = {}
                for ns in obj.get("net_states", ()):
                    nid = int(ns["net"])
                    net_states[nid] = make_candidate(
                        net_id=nid,
                        cand_id=-1,
                        first_pass=pnum,
                        routed=int(ns["routed"]),
                        connections=int(ns["connections"]),
                        raw_conns=ns.get("conns", []),
                    )
                passes.append(
                    PassRecord(
                        pass_num=pnum,
                        pass_expansions=int(obj["pass_expansions"]),
                        pass_searches=int(obj["pass_searches"]),
                        conflict_vertices=int(obj.get("conflict_vertices", 0)),
                        routed_nets=tuple(int(x) for x in obj.get("routed_nets", ())),
                        conflict_nets=tuple(int(x) for x in obj.get("conflict_nets", ())),
                        net_work=net_work,
                        net_states=net_states,
                    )
                )
            elif kind == "final":
                final = FinalRecord(
                    iterations=int(obj["iterations"]),
                    total_expansions=int(obj["total_expansions"]),
                    total_searches=int(obj["total_searches"]),
                    final_nets={
                        int(row[0]): (int(row[1]), int(row[2]))
                        for row in obj.get("final_nets", ())
                    },
                )
            else:
                raise ValueError(f"unknown trace record type {kind!r} on line {line_no}")

    if meta is None:
        raise ValueError("trace is missing meta record")
    if not passes:
        raise ValueError("trace has no pass records")
    if final is None:
        final_nets = {
            nid: (cand.routed, cand.connections)
            for nid, cand in passes[-1].net_states.items()
        }
        final = FinalRecord(
            iterations=len(passes),
            total_expansions=sum(p.pass_expansions for p in passes),
            total_searches=sum(p.pass_searches for p in passes),
            final_nets=final_nets,
        )
    passes.sort(key=lambda p: p.pass_num)
    return ReplayTrace(meta=meta, passes=tuple(passes), final=final)


def dist_point_segment_sq(px: int, py: int, ax: int, ay: int, bx: int, by: int) -> float:
    """Squared Euclidean distance from point ``(px, py)`` to segment ``(ax, ay)-(bx, by)``."""
    dx = bx - ax
    dy = by - ay
    denom = dx * dx + dy * dy
    if denom == 0:
        ex = px - ax
        ey = py - ay
        return float(ex * ex + ey * ey)
    t = ((px - ax) * dx + (py - ay) * dy) / denom
    if t <= 0.0:
        ex = px - ax
        ey = py - ay
        return float(ex * ex + ey * ey)
    if t >= 1.0:
        ex = px - bx
        ey = py - by
        return float(ex * ex + ey * ey)
    qx = ax + t * dx - px
    qy = ay + t * dy - py
    return qx * qx + qy * qy


def _orient(ax: int, ay: int, bx: int, by: int, cx: int, cy: int) -> int:
    return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax)


def _on_segment(ax: int, ay: int, bx: int, by: int, px: int, py: int) -> bool:
    return (
        min(ax, bx) <= px <= max(ax, bx)
        and min(ay, by) <= py <= max(ay, by)
    )


def segments_intersect(
    ax: int, ay: int, bx: int, by: int, cx: int, cy: int, dx: int, dy: int
) -> bool:
    """Exact integer predicate for 2D closed segment intersection (including endpoints/collinear)."""
    o1 = _orient(ax, ay, bx, by, cx, cy)
    o2 = _orient(ax, ay, bx, by, dx, dy)
    o3 = _orient(cx, cy, dx, dy, ax, ay)
    o4 = _orient(cx, cy, dx, dy, bx, by)
    if (o1 > 0 and o2 < 0 or o1 < 0 and o2 > 0) and (o3 > 0 and o4 < 0 or o3 < 0 and o4 > 0):
        return True
    if o1 == 0 and _on_segment(ax, ay, bx, by, cx, cy):
        return True
    if o2 == 0 and _on_segment(ax, ay, bx, by, dx, dy):
        return True
    if o3 == 0 and _on_segment(cx, cy, dx, dy, ax, ay):
        return True
    if o4 == 0 and _on_segment(cx, cy, dx, dy, bx, by):
        return True
    return False


def dist_segment_segment_sq(
    ax: int, ay: int, bx: int, by: int, cx: int, cy: int, dx: int, dy: int
) -> float:
    """Squared Euclidean distance between two 2D segments in grid units."""
    if segments_intersect(ax, ay, bx, by, cx, cy, dx, dy):
        return 0.0
    d1 = dist_point_segment_sq(ax, ay, cx, cy, dx, dy)
    d2 = dist_point_segment_sq(bx, by, cx, cy, dx, dy)
    d3 = dist_point_segment_sq(cx, cy, ax, ay, bx, by)
    d4 = dist_point_segment_sq(dx, dy, ax, ay, bx, by)
    return min(d1, d2, d3, d4)


def _too_near_um(d_um: float, radii_um: float, need_um: float, eps_um: float, k_zero: float) -> bool:
    return d_um <= radii_um + need_um + eps_um or (d_um - radii_um) <= k_zero


def _net_pair_reach_cells(net_a: NetMeta, net_b: NetMeta, meta: BoardMeta) -> float:
    need_c = max(net_a.c, net_b.c)
    ra = max(net_a.w * 0.5, net_a.via_dia * 0.5, net_a.via_drill * 0.5)
    rb = max(net_b.w * 0.5, net_b.via_dia * 0.5, net_b.via_drill * 0.5)
    max_need = need_c
    if net_a.via_drill > 0.0 or net_b.via_drill > 0.0:
        max_need = max(max_need, meta.hole_clearance_um)
    if net_a.via_drill > 0.0 and net_b.via_drill > 0.0:
        max_need = max(max_need, meta.hole_to_hole_um)
    return (ra + rb + max_need + meta.eps_um + meta.k_zero_gap_um) / meta.grid_um


def candidates_conflict(
    cand_a: RouteCandidate,
    cand_b: RouteCandidate,
    meta: BoardMeta,
    counter: WorkCounter | None = None,
    cache: dict[tuple[tuple[int, str], tuple[int, str]], bool] | None = None,
) -> bool:
    """Exact copper-to-copper clearance conflict check matching HyperRoute.

    Checks all via-via, via-track (all layers for through vias), and same-layer
    track-track pairs using the exact thresholds of ``GridRouter::net_exact_conflict``
    and ``GridRouter::segment_exact_conflict_with``.
    """
    if cand_a.net_id == cand_b.net_id or cand_a.is_empty or cand_b.is_empty:
        return False

    if counter is not None:
        counter.pair_checks += 1

    cache_key: tuple[tuple[int, str], tuple[int, str]] | None = None
    if cache is not None:
        ka = (cand_a.net_id, cand_a.fingerprint)
        kb = (cand_b.net_id, cand_b.fingerprint)
        cache_key = (ka, kb) if ka <= kb else (kb, ka)
        hit = cache.get(cache_key)
        if hit is not None:
            if counter is not None:
                counter.cache_hits += 1
            return hit

    net_a = meta.nets[cand_a.net_id]
    net_b = meta.nets[cand_b.net_id]
    g = meta.grid_um
    eps = meta.eps_um
    k_zero = meta.k_zero_gap_um

    reach = _net_pair_reach_cells(net_a, net_b, meta)
    ax0, ay0, ax1, ay1 = cand_a.bbox
    bx0, by0, bx1, by1 = cand_b.bbox
    if ax1 + reach < bx0 or bx1 + reach < ax0 or ay1 + reach < by0 or by1 + reach < ay0:
        if counter is not None:
            counter.bbox_rejects += 1
        if cache is not None and cache_key is not None:
            cache[cache_key] = False
        return False

    need_c = max(net_a.c, net_b.c)
    hc = meta.hole_clearance_um
    hh = meta.hole_to_hole_um
    va_r = net_a.via_dia * 0.5
    vb_r = net_b.via_dia * 0.5
    da_r = net_a.via_drill * 0.5
    db_r = net_b.via_drill * 0.5

    def _finish(result: bool) -> bool:
        if cache is not None and cache_key is not None:
            cache[cache_key] = result
        return result

    # 1. Via-to-via checks (all through-vias span every layer).
    if cand_a.vias and cand_b.vias:
        thr_vv = max(va_r + vb_r + need_c + eps, va_r + vb_r + k_zero)
        if net_a.via_drill > 0.0:
            thr_vv = max(thr_vv, da_r + vb_r + hc + eps, da_r + vb_r + k_zero)
        if net_b.via_drill > 0.0:
            thr_vv = max(thr_vv, db_r + va_r + hc + eps, db_r + va_r + k_zero)
        if net_a.via_drill > 0.0 and net_b.via_drill > 0.0:
            thr_vv = max(thr_vv, da_r + db_r + hh + eps, da_r + db_r + k_zero)
        thr_vv_cells = thr_vv / g
        thr_vv_sq = thr_vv_cells * thr_vv_cells
        for vax, vay in cand_a.vias:
            for vbx, vby in cand_b.vias:
                dx = vax - vbx
                dy = vay - vby
                if abs(dx) > thr_vv_cells or abs(dy) > thr_vv_cells:
                    if counter is not None:
                        counter.seg_bbox_rejects += 1
                    continue
                if counter is not None:
                    counter.geom_checks += 1
                d2 = dx * dx + dy * dy
                if d2 <= thr_vv_sq:
                    d_um = math.sqrt(d2) * g
                    if _too_near_um(d_um, va_r + vb_r, need_c, eps, k_zero):
                        return _finish(True)
                    if net_a.via_drill > 0.0 and _too_near_um(d_um, da_r + vb_r, hc, eps, k_zero):
                        return _finish(True)
                    if net_b.via_drill > 0.0 and _too_near_um(d_um, db_r + va_r, hc, eps, k_zero):
                        return _finish(True)
                    if net_a.via_drill > 0.0 and net_b.via_drill > 0.0 and _too_near_um(
                        d_um, da_r + db_r, hh, eps, k_zero
                    ):
                        return _finish(True)

    # 2. Via(A)-to-Segment(B) and Via(B)-to-Segment(A) across all layers.
    def _vias_vs_segs(
        vias: tuple[tuple[int, int], ...],
        via_net: NetMeta,
        segs: tuple[SegmentGeom, ...],
        seg_buckets: dict[tuple[int, int], tuple[SegmentGeom, ...]],
        seg_net: NetMeta,
    ) -> bool:
        if not vias or not segs:
            return False
        vr = via_net.via_dia * 0.5
        dr = via_net.via_drill * 0.5
        has_drill = via_net.via_drill > 0.0
        hw_norm = seg_net.w * 0.5
        hw_nar = meta.w_def_um * 0.5
        thr_norm = max(vr + hw_norm + need_c + eps, vr + hw_norm + k_zero)
        thr_nar = max(vr + hw_nar + need_c + eps, vr + hw_nar + k_zero)
        if has_drill:
            thr_norm = max(thr_norm, dr + hw_norm + hc + eps, dr + hw_norm + k_zero)
            thr_nar = max(thr_nar, dr + hw_nar + hc + eps, dr + hw_nar + k_zero)
        thr_norm_c = thr_norm / g
        thr_nar_c = thr_nar / g
        max_tc = max(thr_norm_c, thr_nar_c)
        use_buckets = bool(seg_buckets)
        for vx, vy in vias:
            if use_buckets:
                bx0 = math.floor(vx - max_tc) // _BUCKET_SIZE
                bx1 = math.ceil(vx + max_tc) // _BUCKET_SIZE
                by0 = math.floor(vy - max_tc) // _BUCKET_SIZE
                by1 = math.ceil(vy + max_tc) // _BUCKET_SIZE
                seen_ids: set[int] = set()
                cand_segs: list[SegmentGeom] = []
                for bx in range(bx0, bx1 + 1):
                    for by in range(by0, by1 + 1):
                        bkt = seg_buckets.get((bx, by))
                        if not bkt:
                            continue
                        for s in bkt:
                            sid = id(s)
                            if sid not in seen_ids:
                                seen_ids.add(sid)
                                cand_segs.append(s)
            else:
                cand_segs = segs  # type: ignore[assignment]
            for s in cand_segs:
                tc = thr_nar_c if s.narrow else thr_norm_c
                if vx < s.min_x - tc or vx > s.max_x + tc or vy < s.min_y - tc or vy > s.max_y + tc:
                    if counter is not None:
                        counter.seg_bbox_rejects += 1
                    continue
                if counter is not None:
                    counter.geom_checks += 1
                d_um = math.sqrt(dist_point_segment_sq(vx, vy, s.x0, s.y0, s.x1, s.y1)) * g
                hw = hw_nar if s.narrow else hw_norm
                if _too_near_um(d_um, vr + hw, need_c, eps, k_zero):
                    return True
                if has_drill and _too_near_um(d_um, dr + hw, hc, eps, k_zero):
                    return True
        return False

    if _vias_vs_segs(cand_a.vias, net_a, cand_b.segments, cand_b.all_seg_buckets, net_b):
        return _finish(True)
    if _vias_vs_segs(cand_b.vias, net_b, cand_a.segments, cand_a.all_seg_buckets, net_a):
        return _finish(True)

    # 3. Same-layer segment-to-segment checks.
    hw_a_norm = net_a.w * 0.5
    hw_b_norm = net_b.w * 0.5
    hw_def = meta.w_def_um * 0.5
    max_tc_ss = max(max(hw_a_norm, hw_def) + max(hw_b_norm, hw_def) + need_c + eps, k_zero) / g
    for layer, segs_a in cand_a.segs_by_layer.items():
        segs_b = cand_b.segs_by_layer.get(layer)
        if not segs_b:
            continue
        # Iterate over the smaller segment list and query buckets of the larger when large.
        if len(segs_a) <= len(segs_b):
            outer_segs, outer_hw_norm = segs_a, hw_a_norm
            inner_segs, inner_hw_norm = segs_b, hw_b_norm
            inner_buckets = cand_b.seg_buckets_by_layer.get(layer)
        else:
            outer_segs, outer_hw_norm = segs_b, hw_b_norm
            inner_segs, inner_hw_norm = segs_a, hw_a_norm
            inner_buckets = cand_a.seg_buckets_by_layer.get(layer)

        use_buckets = bool(inner_buckets) and len(outer_segs) * len(inner_segs) > 64
        for sa in outer_segs:
            hwa = hw_def if sa.narrow else outer_hw_norm
            if use_buckets and inner_buckets is not None:
                bx0 = math.floor(sa.min_x - max_tc_ss) // _BUCKET_SIZE
                bx1 = math.ceil(sa.max_x + max_tc_ss) // _BUCKET_SIZE
                by0 = math.floor(sa.min_y - max_tc_ss) // _BUCKET_SIZE
                by1 = math.ceil(sa.max_y + max_tc_ss) // _BUCKET_SIZE
                seen_ids_ss: set[int] = set()
                cand_inner: list[SegmentGeom] = []
                for bx in range(bx0, bx1 + 1):
                    for by in range(by0, by1 + 1):
                        bkt = inner_buckets.get((bx, by))
                        if not bkt:
                            continue
                        for sb in bkt:
                            sid = id(sb)
                            if sid not in seen_ids_ss:
                                seen_ids_ss.add(sid)
                                cand_inner.append(sb)
            else:
                cand_inner = inner_segs  # type: ignore[assignment]
            for sb in cand_inner:
                hwb = hw_def if sb.narrow else inner_hw_norm
                radii = hwa + hwb
                thr_um = max(radii + need_c + eps, radii + k_zero)
                tc = thr_um / g
                if (
                    sa.max_x + tc < sb.min_x
                    or sb.max_x + tc < sa.min_x
                    or sa.max_y + tc < sb.min_y
                    or sb.max_y + tc < sa.min_y
                ):
                    if counter is not None:
                        counter.seg_bbox_rejects += 1
                    continue
                if counter is not None:
                    counter.geom_checks += 1
                d_um = (
                    math.sqrt(
                        dist_segment_segment_sq(
                            sa.x0, sa.y0, sa.x1, sa.y1, sb.x0, sb.y0, sb.x1, sb.y1
                        )
                    )
                    * g
                )
                if _too_near_um(d_um, radii, need_c, eps, k_zero):
                    return _finish(True)

    return _finish(False)


def build_state_at_pass(
    trace: ReplayTrace, checkpoint_pass: int
) -> tuple[dict[int, RouteCandidate], dict[int, list[RouteCandidate]], dict[int, int]]:
    """Replay passes ``1..checkpoint_pass`` and return:

    - ``active``: latest route per net as of ``checkpoint_pass``
    - ``pools``: deduplicated distinct routes per net accumulated across ``1..checkpoint_pass``
      (in deterministic first-seen pass order, with updated ``cand_id`` and ``passes``)
    - ``recurrence``: number of passes in ``1..checkpoint_pass`` where each net was in conflict
    """
    if checkpoint_pass < 1 or checkpoint_pass > len(trace.passes):
        raise ValueError(f"checkpoint_pass {checkpoint_pass} out of range 1..{len(trace.passes)}")

    active: dict[int, RouteCandidate] = {}
    seen_fp: dict[int, dict[str, tuple[RouteCandidate, list[int]]]] = {}
    recurrence: dict[int, int] = {nid: 0 for nid in trace.meta.nets}

    for p in trace.passes[:checkpoint_pass]:
        for nid, cand in p.net_states.items():
            net_map = seen_fp.setdefault(nid, {})
            if cand.fingerprint not in net_map:
                cid = len(net_map)
                stored = RouteCandidate(
                    net_id=cand.net_id,
                    cand_id=cid,
                    first_pass=p.pass_num,
                    passes=(p.pass_num,),
                    routed=cand.routed,
                    connections=cand.connections,
                    segments=cand.segments,
                    segs_by_layer=cand.segs_by_layer,
                    seg_buckets_by_layer=cand.seg_buckets_by_layer,
                    all_seg_buckets=cand.all_seg_buckets,
                    vias=cand.vias,
                    bbox=cand.bbox,
                    wire_length_cells=cand.wire_length_cells,
                    fingerprint=cand.fingerprint,
                )
                net_map[cand.fingerprint] = (stored, [p.pass_num])
                active[nid] = stored
            else:
                stored, plist = net_map[cand.fingerprint]
                plist.append(p.pass_num)
                active[nid] = stored
        for nid in p.conflict_nets:
            recurrence[nid] = recurrence.get(nid, 0) + 1

    pools: dict[int, list[RouteCandidate]] = {}
    for nid, net_map in seen_fp.items():
        cands: list[RouteCandidate] = []
        for stored, plist in net_map.values():
            finalized = RouteCandidate(
                net_id=stored.net_id,
                cand_id=stored.cand_id,
                first_pass=stored.first_pass,
                passes=tuple(plist),
                routed=stored.routed,
                connections=stored.connections,
                segments=stored.segments,
                segs_by_layer=stored.segs_by_layer,
                seg_buckets_by_layer=stored.seg_buckets_by_layer,
                all_seg_buckets=stored.all_seg_buckets,
                vias=stored.vias,
                bbox=stored.bbox,
                wire_length_cells=stored.wire_length_cells,
                fingerprint=stored.fingerprint,
            )
            cands.append(finalized)
            if active[nid].fingerprint == finalized.fingerprint:
                active[nid] = finalized
        cands.sort(key=lambda c: c.cand_id)
        pools[nid] = cands

    return active, pools, recurrence


def build_active_conflict_graph(
    active: dict[int, RouteCandidate],
    meta: BoardMeta,
    cache: dict[tuple[tuple[int, str], tuple[int, str]], bool] | None = None,
) -> tuple[dict[int, set[int]], WorkCounter]:
    """Build the exact net-level conflict graph among all active routes at a checkpoint."""
    counter = WorkCounter()
    adj: dict[int, set[int]] = {}
    net_ids = sorted(active.keys())
    for i, na in enumerate(net_ids):
        ca = active[na]
        if ca.is_empty:
            continue
        for nb in net_ids[i + 1 :]:
            cb = active[nb]
            if cb.is_empty:
                continue
            if candidates_conflict(ca, cb, meta, counter=counter, cache=cache):
                adj.setdefault(na, set()).add(nb)
                adj.setdefault(nb, set()).add(na)
    return adj, counter


def connected_components(adj: dict[int, set[int]]) -> list[list[int]]:
    """Return sorted connected components of an undirected graph deterministically."""
    visited: set[int] = set()
    comps: list[list[int]] = []
    for start in sorted(adj.keys()):
        if start in visited:
            continue
        comp: list[int] = []
        q: deque[int] = deque([start])
        visited.add(start)
        while q:
            u = q.popleft()
            comp.append(u)
            for v in sorted(adj[u]):
                if v not in visited:
                    visited.add(v)
                    q.append(v)
        comp.sort()
        comps.append(comp)
    comps.sort(key=lambda c: (-len(c), c[0]))
    return comps


def extract_local_cluster(
    adj: dict[int, set[int]],
    seed_net: int,
    max_size: int,
    recurrence: dict[int, int],
) -> list[int]:
    """Extract a deterministic connected conflict cluster up to ``max_size`` nets around ``seed_net``.

    Expands greedily from ``seed_net`` prioritizing neighbors with the most edges into the
    current cluster, then highest recurrence, then lowest net ID.
    """
    if max_size < 1 or seed_net not in adj:
        return [seed_net] if seed_net in adj else []
    selected: list[int] = [seed_net]
    in_set: set[int] = {seed_net}
    while len(selected) < max_size:
        frontier: set[int] = set()
        for u in selected:
            for v in adj.get(u, ()):
                if v not in in_set:
                    frontier.add(v)
        if not frontier:
            break
        best = min(
            frontier,
            key=lambda v: (
                -sum(1 for u in adj[v] if u in in_set),
                -recurrence.get(v, 0),
                -len(adj[v]),
                v,
            ),
        )
        selected.append(best)
        in_set.add(best)
    selected.sort()
    return selected


@dataclass(frozen=True)
class SolveResult:
    """Result of solving the candidate conflict graph for one cluster."""

    selected: dict[int, RouteCandidate | None]
    total_routed: int
    total_possible: int
    nets_assigned: int
    nets_total: int
    all_nets_assigned: bool
    all_nets_full_routed: bool
    total_vias: int
    total_wire_cells: float
    solver_nodes: int
    solver_pruned: int
    budget_hit: bool
    graph_vertices: int
    graph_edges: int
    surviving_per_net: dict[int, int]
    verified_clean: bool


def solve_conflict_graph(
    cluster_nets: list[int],
    feasible_cands: dict[int, list[RouteCandidate]],
    meta: BoardMeta,
    intra_counter: WorkCounter,
    cache: dict[tuple[tuple[int, str], tuple[int, str]], bool] | None = None,
    max_solver_nodes: int = 100_000,
    frozen_routes: dict[int, RouteCandidate] | None = None,
) -> SolveResult:
    """Build the intra-cluster candidate conflict graph and solve exact maximum-connections MWIS.

    For each net ``n`` in ``cluster_nets``, chooses either one candidate from
    ``feasible_cands[n]`` or ``None`` (0 connections) so that no two chosen candidates
    conflict, maximizing ``(total_routed, nets_assigned, -total_vias, -total_wire_cells)``.
    """
    nets = sorted(cluster_nets)
    n_nets = len(nets)

    # Sort each net's candidates deterministically: best routed first, then fewer vias, shorter, earlier.
    ordered_cands: list[list[RouteCandidate]] = []
    surviving_per_net: dict[int, int] = {}
    for nid in nets:
        cands = sorted(
            feasible_cands.get(nid, ()),
            key=lambda c: (-c.routed, len(c.vias), c.wire_length_cells, c.first_pass, c.cand_id),
        )
        ordered_cands.append(cands)
        surviving_per_net[nid] = len(cands)

    # Index all candidate vertices and build bitmask adjacency for O(1) forward checking.
    vert_id: dict[tuple[int, int], int] = {}
    verts: list[tuple[int, int, RouteCandidate]] = []
    for ni, cands in enumerate(ordered_cands):
        for ci, cand in enumerate(cands):
            vid = len(verts)
            vert_id[(ni, ci)] = vid
            verts.append((ni, ci, cand))

    num_verts = len(verts)
    conflict_mask = [0] * num_verts
    graph_edges = 0

    for i in range(n_nets):
        cands_i = ordered_cands[i]
        if not cands_i:
            continue
        for j in range(i + 1, n_nets):
            cands_j = ordered_cands[j]
            if not cands_j:
                continue
            for ci, ca in enumerate(cands_i):
                vi = vert_id[(i, ci)]
                for cj, cb in enumerate(cands_j):
                    if candidates_conflict(ca, cb, meta, counter=intra_counter, cache=cache):
                        vj = vert_id[(j, cj)]
                        conflict_mask[vi] |= 1 << vj
                        conflict_mask[vj] |= 1 << vi
                        graph_edges += 1

    # Precompute static vertex degree in the candidate conflict graph.
    vert_deg = [m.bit_count() for m in conflict_mask]
    vert_bit = [1 << v for v in range(num_verts)]
    vert_routed = [verts[v][2].routed for v in range(num_verts)]
    vert_vias = [len(verts[v][2].vias) for v in range(num_verts)]
    vert_wire_milli = [int(round(verts[v][2].wire_length_cells * 1000.0)) for v in range(num_verts)]

    # Re-order each net's candidates with conflict degree as secondary heuristic (low degree first).
    # Keep deterministic indexing using original (ni, ci) ids via domain masks per net.
    net_cand_vids: list[list[int]] = []
    for ni, cands in enumerate(ordered_cands):
        vids = [vert_id[(ni, ci)] for ci in range(len(cands))]
        vids.sort(
            key=lambda v: (
                -vert_routed[v],
                vert_deg[v],
                vert_vias[v],
                verts[v][2].wire_length_cells,
                verts[v][2].first_pass,
                verts[v][2].cand_id,
            )
        )
        net_cand_vids.append(vids)

    init_masks = []
    for vids in net_cand_vids:
        m = 0
        for v in vids:
            m |= vert_bit[v]
        init_masks.append(m)

    # Objective tuple: (total_routed, nets_assigned, -total_vias, -round(wire_cells*1000))
    best_score: tuple[int, int, int, int] = (-1, -1, -(10**9), -(10**12))
    best_assign: list[int | None] = [None] * n_nets
    cur_assign: list[int | None] = [None] * n_nets

    solver_nodes = 0
    solver_pruned = 0
    budget_hit = False

    def _net_max_routed(ni: int, mask: int) -> int:
        if mask == 0:
            return 0
        # net_cand_vids[ni] is sorted by descending routed, so first set bit gives max routed.
        for v in net_cand_vids[ni]:
            if mask & vert_bit[v]:
                return vert_routed[v]
        return 0

    def _dfs(
        unassigned: list[int],
        domains: list[int],
        cur_routed: int,
        cur_assigned: int,
        cur_vias: int,
        cur_wire_milli: int,
    ) -> None:
        nonlocal best_score, best_assign, solver_nodes, solver_pruned, budget_hit
        if solver_nodes >= max_solver_nodes:
            budget_hit = True
            return
        solver_nodes += 1

        if not unassigned:
            score = (cur_routed, cur_assigned, -cur_vias, -cur_wire_milli)
            if score > best_score:
                best_score = score
                best_assign = cur_assign.copy()
            return

        # Compute optimistic upper bound on remaining routed connections and assigned nets.
        rem_routed = 0
        rem_assignable = 0
        for ni in unassigned:
            dom_ni = domains[ni]
            if dom_ni:
                rem_routed += _net_max_routed(ni, dom_ni)
                rem_assignable += 1

        if (cur_routed + rem_routed, cur_assigned + rem_assignable) < (best_score[0], best_score[1]):
            solver_pruned += 1
            return

        # MRV deterministic variable selection: fewest remaining candidates (0 first -> forced None),
        # tie-break by highest max routed weight, highest total conflict degree, lowest net_id.
        chosen_pos = 0
        chosen_key: tuple[int, int, int, int] | None = None
        for pos, ni in enumerate(unassigned):
            dom = domains[ni]
            cnt = dom.bit_count()
            mr = _net_max_routed(ni, dom)
            deg = sum(vert_deg[v] for v in net_cand_vids[ni] if dom & vert_bit[v])
            key = (cnt, -mr, -deg, nets[ni])
            if chosen_key is None or key < chosen_key:
                chosen_key = key
                chosen_pos = pos

        ni = unassigned[chosen_pos]
        rest = unassigned[:chosen_pos] + unassigned[chosen_pos + 1 :]
        dom = domains[ni]

        # Try each surviving candidate in deterministic order.
        for v in net_cand_vids[ni]:
            if not (dom & vert_bit[v]):
                continue
            cmask = conflict_mask[v]
            next_domains = domains.copy()
            next_domains[ni] = 0
            if cmask:
                inv_cmask = ~cmask
                for u in rest:
                    next_domains[u] &= inv_cmask
            cur_assign[ni] = v
            _dfs(
                rest,
                next_domains,
                cur_routed + vert_routed[v],
                cur_assigned + 1,
                cur_vias + vert_vias[v],
                cur_wire_milli + vert_wire_milli[v],
            )
            if budget_hit:
                return

        # Also consider leaving this net unassigned (None, weight 0) if it can still beat best.
        cur_assign[ni] = None
        if (cur_routed + rem_routed - _net_max_routed(ni, dom), cur_assigned + rem_assignable - (1 if dom else 0)) >= (
            best_score[0],
            best_score[1],
        ):
            next_domains = domains.copy()
            next_domains[ni] = 0
            _dfs(rest, next_domains, cur_routed, cur_assigned, cur_vias, cur_wire_milli)

    _dfs(list(range(n_nets)), init_masks, 0, 0, 0, 0)

    selected: dict[int, RouteCandidate | None] = {}
    total_routed = 0
    total_possible = 0
    nets_assigned = 0
    total_vias = 0
    total_wire = 0.0
    all_full = True

    for ni, nid in enumerate(nets):
        v = best_assign[ni]
        cands = ordered_cands[ni]
        net_conns = cands[0].connections if cands else max(0, meta.nets[nid].pads - 1)
        total_possible += net_conns
        if v is not None:
            cand = verts[v][2]
            selected[nid] = cand
            total_routed += cand.routed
            nets_assigned += 1
            total_vias += len(cand.vias)
            total_wire += cand.wire_length_cells
            if cand.routed < cand.connections:
                all_full = False
        else:
            selected[nid] = None
            all_full = False

    # Independent uncached exact verification of the selected compatible set.
    verified = verify_selection(selected, frozen_routes or {}, meta)

    return SolveResult(
        selected=selected,
        total_routed=total_routed,
        total_possible=total_possible,
        nets_assigned=nets_assigned,
        nets_total=n_nets,
        all_nets_assigned=(nets_assigned == n_nets),
        all_nets_full_routed=(nets_assigned == n_nets and all_full),
        total_vias=total_vias,
        total_wire_cells=round(total_wire, 6),
        solver_nodes=solver_nodes,
        solver_pruned=solver_pruned,
        budget_hit=budget_hit,
        graph_vertices=num_verts,
        graph_edges=graph_edges,
        surviving_per_net=surviving_per_net,
        verified_clean=verified,
    )


def verify_selection(
    selected: dict[int, RouteCandidate | None],
    frozen_routes: dict[int, RouteCandidate],
    meta: BoardMeta,
) -> bool:
    """Uncached exact clearance verification of a selected compatible set."""
    chosen = [c for c in selected.values() if c is not None]
    for i, ca in enumerate(chosen):
        for cb in chosen[i + 1 :]:
            if candidates_conflict(ca, cb, meta, counter=None, cache=None):
                return False
        for fid, fc in frozen_routes.items():
            if fid == ca.net_id:
                continue
            if candidates_conflict(ca, fc, meta, counter=None, cache=None):
                return False
    return True


def filter_candidates_against_frozen(
    cluster_nets: list[int],
    pools: dict[int, list[RouteCandidate]],
    frozen_routes: dict[int, RouteCandidate],
    meta: BoardMeta,
    counter: WorkCounter,
    cache: dict[tuple[tuple[int, str], tuple[int, str]], bool] | None = None,
) -> dict[int, list[RouteCandidate]]:
    """Filter each cluster net's candidate pool for exact clearance against all frozen nets."""
    frozen_list = [fc for fid, fc in sorted(frozen_routes.items()) if not fc.is_empty]
    feasible: dict[int, list[RouteCandidate]] = {}
    for nid in sorted(cluster_nets):
        ok: list[RouteCandidate] = []
        for cand in pools.get(nid, ()):
            blocked = False
            for fc in frozen_list:
                if fc.net_id == nid:
                    continue
                if candidates_conflict(cand, fc, meta, counter=counter, cache=cache):
                    blocked = True
                    break
            if not blocked:
                ok.append(cand)
        feasible[nid] = ok
    return feasible


def evaluate_cluster_at_checkpoint(
    trace: ReplayTrace,
    checkpoint_pass: int,
    cluster_nets: list[int],
    label: str,
    active: dict[int, RouteCandidate],
    pools: dict[int, list[RouteCandidate]],
    recurrence: dict[int, int],
    max_solver_nodes: int = 100_000,
    cache: dict[tuple[tuple[int, str], tuple[int, str]], bool] | None = None,
) -> dict[str, Any]:
    """Run the complete R1 replay experiment on one conflict cluster at ``checkpoint_pass``."""
    cluster_sorted = sorted(cluster_nets)
    cluster_set = set(cluster_sorted)
    frozen_routes = {nid: cand for nid, cand in active.items() if nid not in cluster_set}

    # 1. Baseline: pass-t routes only (no earlier paths), with frozen surrounding board.
    pass_t_only_pool = {nid: [active[nid]] for nid in cluster_sorted if nid in active}
    base_frozen_work = WorkCounter()
    base_feasible = filter_candidates_against_frozen(
        cluster_sorted, pass_t_only_pool, frozen_routes, trace.meta, base_frozen_work, cache=cache
    )
    base_intra_work = WorkCounter()
    base_solve = solve_conflict_graph(
        cluster_sorted,
        base_feasible,
        trace.meta,
        base_intra_work,
        cache=cache,
        max_solver_nodes=max_solver_nodes,
        frozen_routes=frozen_routes,
    )

    # 2. R1 replay: all distinct earlier paths 1..t, with frozen surrounding board.
    r1_frozen_work = WorkCounter()
    r1_feasible = filter_candidates_against_frozen(
        cluster_sorted, pools, frozen_routes, trace.meta, r1_frozen_work, cache=cache
    )
    r1_intra_work = WorkCounter()
    r1_solve = solve_conflict_graph(
        cluster_sorted,
        r1_feasible,
        trace.meta,
        r1_intra_work,
        cache=cache,
        max_solver_nodes=max_solver_nodes,
        frozen_routes=frozen_routes,
    )

    # 3. Diagnostic upper bound: all distinct earlier paths 1..t WITHOUT frozen-board filtering.
    unfrozen_intra_work = WorkCounter()
    unfrozen_solve = solve_conflict_graph(
        cluster_sorted,
        {nid: pools.get(nid, []) for nid in cluster_sorted},
        trace.meta,
        unfrozen_intra_work,
        cache=cache,
        max_solver_nodes=max_solver_nodes,
        frozen_routes=None,
    )

    # 4. Compare against original pass t state and original remaining passes t+1..P.
    remaining_passes = trace.passes[checkpoint_pass:]
    cluster_future_exp = 0
    cluster_future_srch = 0
    cluster_future_reroutes = 0
    board_future_exp = 0
    board_future_srch = 0
    for p in remaining_passes:
        board_future_exp += p.pass_expansions
        board_future_srch += p.pass_searches
        for nid in cluster_sorted:
            if nid in p.net_work:
                e, s = p.net_work[nid]
                cluster_future_exp += e
                cluster_future_srch += s
                cluster_future_reroutes += 1

    # Original pass-t and final routed counts for this cluster.
    pass_t_routed_sum = sum(active[nid].routed for nid in cluster_sorted if nid in active)
    pass_t_conns_sum = sum(active[nid].connections for nid in cluster_sorted if nid in active)
    last_pass_conflicts = set(trace.passes[-1].conflict_nets)
    cluster_still_conflicting_at_end = sum(1 for nid in cluster_sorted if nid in last_pass_conflicts)
    final_routed_sum = sum(trace.final.final_nets.get(nid, (0, 0))[0] for nid in cluster_sorted)

    # Distinct candidate stats.
    cand_counts = [len(pools.get(nid, ())) for nid in cluster_sorted]
    surviving_counts = [len(r1_feasible.get(nid, ())) for nid in cluster_sorted]
    zero_survivor_nets = sum(1 for c in surviving_counts if c == 0)

    # Avoided searches/expansions attribution:
    # Full avoidance if all cluster nets are assigned cleanly; partial credit proportional only
    # if cleanly assigned nets are frozen (reported conservatively both ways!).
    assigned_nets_r1 = {nid for nid, cand in r1_solve.selected.items() if cand is not None}
    assigned_future_exp = 0
    assigned_future_srch = 0
    for p in remaining_passes:
        for nid in assigned_nets_r1:
            if nid in p.net_work:
                e, s = p.net_work[nid]
                assigned_future_exp += e
                assigned_future_srch += s

    # Strict searches avoided: only credited when the ENTIRE cluster resolves conflict-free
    # (so none of its nets needs further negotiation passes).
    full_avoided_exp = cluster_future_exp if r1_solve.all_nets_assigned else 0
    full_avoided_srch = cluster_future_srch if r1_solve.all_nets_assigned else 0

    total_build_geom = r1_frozen_work.geom_checks + r1_intra_work.geom_checks
    total_build_pairs = r1_frozen_work.pair_checks + r1_intra_work.pair_checks

    if r1_solve.all_nets_assigned:
        outcome_class = "resolved"
    elif r1_solve.budget_hit or unfrozen_solve.budget_hit:
        outcome_class = "budget_hit"
    elif unfrozen_solve.all_nets_assigned:
        outcome_class = "frozen_blocked"
    else:
        outcome_class = "path_generation_shortage"

    return {
        "label": label,
        "checkpoint_pass": checkpoint_pass,
        "cluster_size": len(cluster_sorted),
        "outcome_class": outcome_class,
        "cluster_nets": [
            {
                "id": nid,
                "name": trace.meta.nets[nid].name,
                "connections": active[nid].connections if nid in active else max(0, trace.meta.nets[nid].pads - 1),
                "pass_t_routed": active[nid].routed if nid in active else 0,
                "recurrence_passes": recurrence.get(nid, 0),
                "distinct_candidates": len(pools.get(nid, ())),
                "frozen_surviving": len(r1_feasible.get(nid, ())),
                "selected_pass": r1_solve.selected[nid].first_pass if r1_solve.selected[nid] is not None else None,
                "selected_routed": r1_solve.selected[nid].routed if r1_solve.selected[nid] is not None else 0,
                "unfrozen_selected_pass": (
                    unfrozen_solve.selected[nid].first_pass if unfrozen_solve.selected[nid] is not None else None
                ),
            }
            for nid in cluster_sorted
        ],
        "candidates": {
            "total_distinct": sum(cand_counts),
            "min_per_net": min(cand_counts) if cand_counts else 0,
            "max_per_net": max(cand_counts) if cand_counts else 0,
            "mean_per_net": round(sum(cand_counts) / len(cand_counts), 2) if cand_counts else 0.0,
            "total_surviving_frozen": sum(surviving_counts),
            "zero_survivor_nets": zero_survivor_nets,
        },
        "pass_t_baseline": {
            "sum_connections_possible": pass_t_conns_sum,
            "sum_pass_t_routed_with_conflicts": pass_t_routed_sum,
            "clean_subset_routed": base_solve.total_routed,
            "clean_subset_nets": base_solve.nets_assigned,
            "clean_subset_verified": base_solve.verified_clean,
        },
        "r1_frozen_result": {
            "routed": r1_solve.total_routed,
            "connections_possible": r1_solve.total_possible,
            "connections_restored_vs_pass_t_clean": r1_solve.total_routed - base_solve.total_routed,
            "nets_assigned": r1_solve.nets_assigned,
            "nets_restored_vs_pass_t_clean": r1_solve.nets_assigned - base_solve.nets_assigned,
            "all_nets_assigned": r1_solve.all_nets_assigned,
            "all_nets_full_routed": r1_solve.all_nets_full_routed,
            "vias": r1_solve.total_vias,
            "wire_cells": r1_solve.total_wire_cells,
            "verified_clean": r1_solve.verified_clean,
            "budget_hit": r1_solve.budget_hit,
        },
        "r1_unfrozen_upper_bound": {
            "routed": unfrozen_solve.total_routed,
            "nets_assigned": unfrozen_solve.nets_assigned,
            "all_nets_assigned": unfrozen_solve.all_nets_assigned,
            "all_nets_full_routed": unfrozen_solve.all_nets_full_routed,
            "graph_vertices": unfrozen_solve.graph_vertices,
            "graph_edges": unfrozen_solve.graph_edges,
            "solver_nodes": unfrozen_solve.solver_nodes,
            "budget_hit": unfrozen_solve.budget_hit,
            "verified_clean": unfrozen_solve.verified_clean,
        },
        "graph_work": {
            "graph_vertices": r1_solve.graph_vertices,
            "graph_edges": r1_solve.graph_edges,
            "frozen_filter": r1_frozen_work.to_dict(),
            "intra_graph_build": r1_intra_work.to_dict(),
            "total_pair_checks": total_build_pairs,
            "total_geom_checks": total_build_geom,
            "solver_nodes": r1_solve.solver_nodes,
            "solver_pruned": r1_solve.solver_pruned,
        },
        "original_next_passes": {
            "remaining_passes": len(remaining_passes),
            "cluster_future_reroutes": cluster_future_reroutes,
            "cluster_future_searches": cluster_future_srch,
            "cluster_future_expansions": cluster_future_exp,
            "board_future_searches": board_future_srch,
            "board_future_expansions": board_future_exp,
            "cluster_still_conflicting_at_neg_end": cluster_still_conflicting_at_end,
            "final_post_endgame_routed": final_routed_sum,
            "strict_avoided_searches": full_avoided_srch,
            "strict_avoided_expansions": full_avoided_exp,
            "assigned_subset_future_searches": assigned_future_srch,
            "assigned_subset_future_expansions": assigned_future_exp,
            "strict_avoided_share_of_board_tail_pct": (
                round(100.0 * full_avoided_exp / board_future_exp, 3) if board_future_exp > 0 else 0.0
            ),
        },
    }


def compute_board_relaxation_controls(
    trace: ReplayTrace,
    active: dict[int, RouteCandidate],
    pools: dict[int, list[RouteCandidate]],
    adj: dict[int, set[int]],
    cache: dict[tuple[tuple[int, str], tuple[int, str]], bool] | None = None,
    power_pad_threshold: int = 15,
) -> dict[str, Any]:
    """Whole-board diagnostic controls separating frozen-board drift from path-generation limits.

    Evaluates:
    1. Clean-frozen survival: freeze only non-conflicting nets at pass ``t``; count surviving
       earlier candidates and active conflict edges that have at least one mutually compatible
       candidate pair (both against clean-frozen copper and completely unfrozen).
    2. Signal-only decomposition: remove high-fanout power nets (``pads >= power_pad_threshold``)
       from the active conflict graph to test whether conflicts shatter into small local clusters.
    3. Whole-board monotonic extension: start from a deterministic conflict-free packing of
       pass-``t`` routes (against clean-frozen copper) and greedily add dropped conflicting nets
       using any earlier pass ``1..t-1`` candidate.
    """
    conf_sorted = sorted(adj.keys())
    conf_set = set(conf_sorted)
    clean_frozen = {nid: c for nid, c in active.items() if nid not in conf_set}
    clean_conns = sum(c.routed for c in clean_frozen.values())
    total_board_conns = sum(c.connections for c in active.values())

    f_work = WorkCounter()
    surv_clean = filter_candidates_against_frozen(
        conf_sorted, pools, clean_frozen, trace.meta, f_work, cache=cache
    )
    total_cands = sum(len(pools.get(n, ())) for n in conf_sorted)
    total_surv = sum(len(surv_clean.get(n, ())) for n in conf_sorted)
    le1_surv = sum(1 for n in conf_sorted if len(surv_clean.get(n, ())) <= 1)

    edges = [(u, v) for u in conf_sorted for v in sorted(adj[u]) if u < v]
    edges_compat_clean = 0
    edges_compat_unfrozen = 0
    for u, v in edges:
        ok_cf = any(
            not candidates_conflict(cu, cv, trace.meta, cache=cache)
            for cu in surv_clean.get(u, ())
            for cv in surv_clean.get(v, ())
        )
        if ok_cf:
            edges_compat_clean += 1
            edges_compat_unfrozen += 1
        elif any(
            not candidates_conflict(cu, cv, trace.meta, cache=cache)
            for cu in pools.get(u, ())
            for cv in pools.get(v, ())
        ):
            edges_compat_unfrozen += 1

    power_ids = {nid for nid, nm in trace.meta.nets.items() if nm.pads >= power_pad_threshold}
    sig_adj = {
        u: {v for v in nbrs if v not in power_ids}
        for u, nbrs in adj.items()
        if u not in power_ids
    }
    sig_adj = {u: nbrs for u, nbrs in sig_adj.items() if nbrs}
    sig_comps = connected_components(sig_adj)

    # Deterministic pass-t-only greedy packing among conflicting nets (all pass-t routes are
    # already clean against clean_frozen by definition of clean_frozen).
    pack_order = sorted(
        conf_sorted,
        key=lambda n: (-active[n].routed, len(adj[n]), n),
    )
    base_chosen: list[RouteCandidate] = []
    base_map: dict[int, RouteCandidate] = {}
    base_conns = 0
    for n in pack_order:
        cand = active[n]
        if all(not candidates_conflict(cand, prev, trace.meta, cache=cache) for prev in base_chosen):
            base_chosen.append(cand)
            base_map[n] = cand
            base_conns += cand.routed

    # Monotonic extension: try to add dropped conflicting nets using any earlier surviving candidate.
    ext_chosen = list(base_chosen)
    ext_map = dict(base_map)
    ext_added_nets = 0
    ext_added_conns = 0
    for n in pack_order:
        if n in ext_map:
            continue
        for cand in sorted(
            surv_clean.get(n, ()),
            key=lambda c: (-c.routed, -max(c.passes), len(c.vias), c.wire_length_cells, c.cand_id),
        ):
            if all(not candidates_conflict(cand, prev, trace.meta, cache=cache) for prev in ext_chosen):
                ext_chosen.append(cand)
                ext_map[n] = cand
                ext_added_nets += 1
                ext_added_conns += cand.routed
                break

    ext_verified = verify_selection(ext_map, clean_frozen, trace.meta)

    return {
        "clean_frozen_nets": len(clean_frozen),
        "clean_frozen_connections": clean_conns,
        "total_board_connections": total_board_conns,
        "conflicting_total_candidates": total_cands,
        "surviving_vs_clean_frozen": total_surv,
        "surviving_vs_clean_frozen_pct": round(100.0 * total_surv / total_cands, 2) if total_cands else 0.0,
        "conflicting_nets_le1_surviving": le1_surv,
        "active_conflict_edges": len(edges),
        "edges_compat_vs_clean_frozen": edges_compat_clean,
        "edges_compat_vs_clean_frozen_pct": round(100.0 * edges_compat_clean / len(edges), 2) if edges else 0.0,
        "edges_compat_unfrozen": edges_compat_unfrozen,
        "edges_compat_unfrozen_pct": round(100.0 * edges_compat_unfrozen / len(edges), 2) if edges else 0.0,
        "signal_only_component_sizes": [len(c) for c in sig_comps],
        "pass_t_greedy_nets": len(base_map),
        "pass_t_greedy_connections": base_conns,
        "mono_ext_added_nets": ext_added_nets,
        "mono_ext_added_connections": ext_added_conns,
        "mono_ext_total_board_clean_connections": clean_conns + base_conns + ext_added_conns,
        "mono_ext_verified_clean": ext_verified,
    }


def analyze_trace(
    trace: ReplayTrace,
    checkpoints: list[int],
    local_cluster_sizes: list[int] = (6, 10, 16),
    max_natural_component_size: int = 24,
    max_solver_nodes: int = 100_000,
    board_name: str = "",
) -> dict[str, Any]:
    """Run the full multi-checkpoint R1 conflict-graph replay screen on a trace."""
    cache: dict[tuple[tuple[int, str], tuple[int, str]], bool] = {}
    valid_checkpoints = [cp for cp in checkpoints if 1 <= cp <= len(trace.passes)]

    # Overall negotiation stats.
    total_neg_exp = sum(p.pass_expansions for p in trace.passes)
    pass1_exp = trace.passes[0].pass_expansions
    after_pass1_exp = total_neg_exp - pass1_exp
    total_neg_srch = sum(p.pass_searches for p in trace.passes)

    checkpoint_results: list[dict[str, Any]] = []
    for cp in valid_checkpoints:
        active, pools, recurrence = build_state_at_pass(trace, cp)
        adj, active_graph_work = build_active_conflict_graph(active, trace.meta, cache=cache)
        comps = connected_components(adj)

        # Parity check: compare exact pairwise conflict nets against HyperRoute's reported conflict_nets.
        hr_conf = set(trace.passes[cp - 1].conflict_nets)
        exact_conf = set(adj.keys())
        parity = {
            "hyperroute_conflict_nets": len(hr_conf),
            "exact_pairwise_conflict_nets": len(exact_conf),
            "intersection": len(hr_conf & exact_conf),
            "only_hyperroute": len(hr_conf - exact_conf),
            "only_exact_pairwise": len(exact_conf - hr_conf),
        }

        # Distinct path diversity across currently conflicting nets at pass cp.
        conf_pool_sizes = [len(pools.get(nid, ())) for nid in sorted(exact_conf)]
        diversity = {
            "conflicting_nets": len(exact_conf),
            "mean_distinct_paths": round(sum(conf_pool_sizes) / len(conf_pool_sizes), 2) if conf_pool_sizes else 0.0,
            "max_distinct_paths": max(conf_pool_sizes) if conf_pool_sizes else 0,
            "nets_with_single_path": sum(1 for x in conf_pool_sizes if x <= 1),
            "nets_with_ge_2_paths": sum(1 for x in conf_pool_sizes if x >= 2),
            "nets_with_ge_4_paths": sum(1 for x in conf_pool_sizes if x >= 4),
        }

        # Select clusters to test:
        # (a) All natural connected components of size 2..max_natural_component_size.
        # (b) Localized recurring clusters around top-1 and top-3 highest-recurrence/degree hotspots
        #     when any component exceeds max_natural_component_size (or on the largest component).
        clusters_to_run: list[tuple[str, list[int]]] = []
        small_comps = [c for c in comps if 2 <= len(c) <= max_natural_component_size]
        large_comps = [c for c in comps if len(c) > max_natural_component_size]

        for idx_c, comp in enumerate(small_comps):
            clusters_to_run.append((f"natural_comp_{idx_c + 1}_n{len(comp)}", comp))

        # Rank hotspot seeds by (recurrence_passes, active_degree, -net_id).
        if exact_conf and local_cluster_sizes:
            seeds_ranked = sorted(
                exact_conf,
                key=lambda nid: (-recurrence.get(nid, 0), -len(adj[nid]), nid),
            )
            # Pick up to 3 spatially distinct seeds (not directly adjacent to earlier seeds if possible).
            picked_seeds: list[int] = []
            for s in seeds_ranked:
                if all(s not in adj.get(prev, ()) and s != prev for prev in picked_seeds):
                    picked_seeds.append(s)
                if len(picked_seeds) >= 3:
                    break
            if not picked_seeds:
                picked_seeds = seeds_ranked[:1]

            seen_cluster_keys: set[tuple[int, ...]] = {tuple(c) for _, c in clusters_to_run}
            for rank_idx, seed in enumerate(picked_seeds, 1):
                sizes_for_seed = local_cluster_sizes if rank_idx == 1 else (local_cluster_sizes[0],)
                for sz in sizes_for_seed:
                    cl = extract_local_cluster(adj, seed, sz, recurrence)
                    cl_key = tuple(cl)
                    if len(cl) >= 2 and cl_key not in seen_cluster_keys:
                        seen_cluster_keys.add(cl_key)
                        seed_name = trace.meta.nets[seed].name
                        clusters_to_run.append((f"hotspot_{rank_idx}_{seed_name}_k{len(cl)}", cl))

        cluster_evals = [
            evaluate_cluster_at_checkpoint(
                trace=trace,
                checkpoint_pass=cp,
                cluster_nets=cl,
                label=lbl,
                active=active,
                pools=pools,
                recurrence=recurrence,
                max_solver_nodes=max_solver_nodes,
                cache=cache,
            )
            for lbl, cl in clusters_to_run
        ]

        # Aggregate across all natural components solved at this checkpoint.
        nat_evals = [e for e in cluster_evals if e["label"].startswith("natural_comp_")]
        nat_resolved = sum(1 for e in nat_evals if e["r1_frozen_result"]["all_nets_assigned"])
        nat_restored_conns = sum(e["r1_frozen_result"]["connections_restored_vs_pass_t_clean"] for e in nat_evals)
        nat_strict_avoided_exp = sum(e["original_next_passes"]["strict_avoided_expansions"] for e in nat_evals)
        nat_strict_avoided_srch = sum(e["original_next_passes"]["strict_avoided_searches"] for e in nat_evals)
        nat_total_geom = sum(e["graph_work"]["total_geom_checks"] for e in nat_evals)
        nat_total_solver_nodes = sum(e["graph_work"]["solver_nodes"] for e in nat_evals)
        rem_board_exp = sum(p.pass_expansions for p in trace.passes[cp:])
        rem_board_srch = sum(p.pass_searches for p in trace.passes[cp:])
        board_controls = compute_board_relaxation_controls(
            trace=trace,
            active=active,
            pools=pools,
            adj=adj,
            cache=cache,
        )

        checkpoint_results.append(
            {
                "checkpoint_pass": cp,
                "remaining_passes": len(trace.passes) - cp,
                "remaining_board_expansions": rem_board_exp,
                "remaining_board_searches": rem_board_srch,
                "parity": parity,
                "diversity": diversity,
                "component_sizes": [len(c) for c in comps],
                "natural_components_count": len(small_comps),
                "large_components_count": len(large_comps),
                "active_graph_work": active_graph_work.to_dict(),
                "board_controls": board_controls,
                "natural_aggregate": {
                    "components_tested": len(nat_evals),
                    "components_fully_resolved": nat_resolved,
                    "nets_in_tested_components": sum(e["cluster_size"] for e in nat_evals),
                    "connections_restored_vs_pass_t_clean": nat_restored_conns,
                    "strict_avoided_expansions": nat_strict_avoided_exp,
                    "strict_avoided_searches": nat_strict_avoided_srch,
                    "strict_avoided_share_of_board_tail_pct": (
                        round(100.0 * nat_strict_avoided_exp / rem_board_exp, 3) if rem_board_exp > 0 else 0.0
                    ),
                    "total_geom_checks": nat_total_geom,
                    "total_solver_nodes": nat_total_solver_nodes,
                },
                "clusters": cluster_evals,
            }
        )

    return {
        "board": board_name,
        "trace_summary": {
            "routable_nets": len(trace.meta.nets),
            "grid_um": trace.meta.grid_um,
            "nx": trace.meta.nx,
            "ny": trace.meta.ny,
            "nl": trace.meta.nl,
            "negotiation_passes": len(trace.passes),
            "pass1_expansions": pass1_exp,
            "after_pass1_expansions": after_pass1_exp,
            "total_negotiation_expansions": total_neg_exp,
            "total_negotiation_searches": total_neg_srch,
            "total_run_expansions": trace.final.total_expansions,
            "total_run_searches": trace.final.total_searches,
            "after_pass1_share_of_total_pct": (
                round(100.0 * after_pass1_exp / trace.final.total_expansions, 2)
                if trace.final.total_expansions > 0
                else 0.0
            ),
            "cache_entries": len(cache),
        },
        "checkpoints": checkpoint_results,
    }


def render_markdown_summary(analysis: dict[str, Any]) -> str:
    """Format a concise Markdown table summarizing checkpoint and cluster results."""
    ts = analysis["trace_summary"]
    lines = [
        f"### {analysis.get('board') or 'Board'} — Conflict-Graph Replay Summary",
        "",
        f"- Routable nets: `{ts['routable_nets']}`, passes: `{ts['negotiation_passes']}`, "
        f"total exp: `{ts['total_run_expansions']:,}`, after-pass-1 neg share: `{ts['after_pass1_share_of_total_pct']:.2f}%`.",
        "",
        "| pass | exact conf nets | comps (largest) | natural resolved | Δconns vs pass-t clean | strict avoided exp (% tail) | geom checks | solver nodes |",
        "|---:|---:|---|---:|---:|---:|---:|---:|",
    ]
    for cp in analysis["checkpoints"]:
        na = cp["natural_aggregate"]
        cs = cp["component_sizes"]
        comp_str = f"{len(cs)} (max {cs[0]})" if cs else "0"
        lines.append(
            f"| {cp['checkpoint_pass']} | {cp['parity']['exact_pairwise_conflict_nets']} | {comp_str} | "
            f"{na['components_fully_resolved']}/{na['components_tested']} | "
            f"+{na['connections_restored_vs_pass_t_clean']} | "
            f"{na['strict_avoided_expansions']:,} ({na['strict_avoided_share_of_board_tail_pct']:.2f}%) | "
            f"{na['total_geom_checks']:,} | {na['total_solver_nodes']:,} |"
        )
    return "\n".join(lines) + "\n"


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    ap = argparse.ArgumentParser(
        description="Replay earlier negotiation paths with an exact conflict-graph selector (Step R1)."
    )
    ap.add_argument("--trace", required=True, help="Path to JSONL pass-by-pass trace file.")
    ap.add_argument("--board", default="", help="Board label for reports.")
    ap.add_argument(
        "--checkpoints",
        default="5,10,15,20",
        help="Comma-separated 1-based negotiation pass checkpoints (default: 5,10,15,20).",
    )
    ap.add_argument(
        "--cluster-sizes",
        default="6,10,16",
        help="Comma-separated local hotspot cluster sizes (default: 6,10,16).",
    )
    ap.add_argument(
        "--max-natural-size",
        type=int,
        default=24,
        help="Maximum natural connected component size to solve directly (default: 24).",
    )
    ap.add_argument(
        "--max-solver-nodes",
        type=int,
        default=100_000,
        help="Deterministic branch-and-bound node budget per cluster (default: 100000).",
    )
    ap.add_argument("--json", dest="json_out", default="", help="Write full JSON results to this path.")
    ap.add_argument("--md", dest="md_out", default="", help="Write Markdown summary table to this path.")
    return ap.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    checkpoints = [int(x.strip()) for x in args.checkpoints.split(",") if x.strip()]
    cluster_sizes = [int(x.strip()) for x in args.cluster_sizes.split(",") if x.strip()]
    trace = load_trace(args.trace)
    result = analyze_trace(
        trace=trace,
        checkpoints=checkpoints,
        local_cluster_sizes=cluster_sizes,
        max_natural_component_size=args.max_natural_size,
        max_solver_nodes=args.max_solver_nodes,
        board_name=args.board,
    )
    md = render_markdown_summary(result)
    if args.json_out:
        with open(args.json_out, "w", encoding="utf-8") as fh:
            json.dump(result, fh, indent=2)
    if args.md_out:
        with open(args.md_out, "w", encoding="utf-8") as fh:
            fh.write(md)
    sys.stdout.write(md)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
