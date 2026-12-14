#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline Read-Set Thread-Level Speculation (TLS) overlap replay screen (Step MC4 / Item 76).

Given a compact JSONL read/write event trace emitted by an instrumented build of
HyperRoute's ``GridRouter`` (every net routing event across negotiation passes,
endgame, second chance, rip-up repair, clean-up, clean-up second chance, via pair
removal, and layer-change reroute), this tool deterministically simulates exact
bit-identical Read-Set TLS execution across:

- Lookahead widths ``W in {1, 2, 4, 8, 16, 32}``
- Spatial conflict granularities:
  - ``3d_8x8``: layer-aware 8x8-cell tiles (matching ``exact_shift_ = 3`` / ``blk_nz_``)
  - ``2d_8x8``: layer-collapsed 8x8-cell tiles
  - ``3d_16x16``, ``2d_16x16``: 16x16-cell tiles
  - ``3d_32x32``, ``2d_32x32``: 32x32-cell tiles
  - ``bbox_rw``: 2D bounding box of read tiles vs 2D bounding box of write tiles
  - ``bbox_window``: ``net_window`` bounding box overlap (matches ``form_batch``)
- Two mathematically sound, bit-identical execution models:
  1. ``lockstep``: route ``W`` consecutive events against snapshot ``t``, commit
     the maximal conflict-free sequential prefix, squash the remainder, and re-queue
     in exact sequential order.
  2. ``pipelined``: sliding-window ``W``-worker in-order commit with immediate
     early squash on head commit (exact expansion-unit event-driven timeline).

Every figure is deterministic and machine-independent (A* expansions, speculative
lookahead survival rates, wasted expansion overhead, and critical-path parallel
speedup). No wall-clock timing claims are made.
"""
from __future__ import annotations

import argparse
from dataclasses import dataclass
import json
from pathlib import Path
import sys
from typing import Any, Iterable, Sequence


DEFAULT_WIDTHS: tuple[int, ...] = (1, 2, 4, 8, 16, 32)
ALL_GRANULARITIES: tuple[str, ...] = (
    "3d_8x8",
    "2d_8x8",
    "3d_16x16",
    "2d_16x16",
    "3d_32x32",
    "2d_32x32",
    "bbox_rw",
    "bbox_window",
    "board_wide",
)
GRANULARITY_SPECS: dict[str, tuple[str, int, bool]] = {
    "3d_8x8": ("mask", 0, True),
    "2d_8x8": ("mask", 0, False),
    "3d_16x16": ("mask", 1, True),
    "2d_16x16": ("mask", 1, False),
    "3d_32x32": ("mask", 2, True),
    "2d_32x32": ("mask", 2, False),
    "bbox_rw": ("bbox_rw", 0, False),
    "bbox_window": ("bbox_window", 0, False),
    "board_wide": ("board_wide", 0, False),
}

KILL_GATE_MIN_SURVIVAL = 0.60
KILL_GATE_MIN_SPEEDUP = 1.80
KILL_GATE_TARGET_BOARDS: tuple[str, ...] = (
    "video",
    "kit-dev-coldfire-xilinx_5213",
    "ulx3s",
)
EMPTY_BOX: tuple[int, int, int, int] = (0, 0, -1, -1)


@dataclass(frozen=True)
class TraceMeta:
    """Grid and reach metadata from the trace header."""

    nl: int
    nx: int
    ny: int
    blk_nx: int
    blk_ny: int
    exact_shift: int
    grid_um: float
    reach_cells: int
    exact_reach_cells: int
    routable_nets: int
    total_nets: int
    threads: int

    def to_dict(self) -> dict[str, Any]:
        return {
            "nl": self.nl,
            "nx": self.nx,
            "ny": self.ny,
            "blk_nx": self.blk_nx,
            "blk_ny": self.blk_ny,
            "exact_shift": self.exact_shift,
            "grid_um": self.grid_um,
            "reach_cells": self.reach_cells,
            "exact_reach_cells": self.exact_reach_cells,
            "routable_nets": self.routable_nets,
            "total_nets": self.total_nets,
            "threads": self.threads,
        }


@dataclass(frozen=True)
class TraceSummary:
    """End-of-run totals recorded by the tracer."""

    expansions: int
    searches: int
    connections: int
    connections_routed: int
    events: int
    long_tracks_seen: int

    def to_dict(self) -> dict[str, int]:
        return {
            "expansions": self.expansions,
            "searches": self.searches,
            "connections": self.connections,
            "connections_routed": self.connections_routed,
            "events": self.events,
            "long_tracks_seen": self.long_tracks_seen,
        }


@dataclass(frozen=True)
class TraceEvent:
    """One sequential net-routing event with conservative read/write tile spans."""

    seq: int
    phase: str
    pass_num: int
    net: int
    name: str
    exp: int
    searches: int
    changed: bool
    batch_id: int
    batch_size: int
    solo: bool
    clipped_exp: int
    wbox: tuple[int, int, int, int]
    wnets: frozenset[int]
    read_runs: tuple[tuple[int, int, int, int], ...]
    write_runs: tuple[tuple[int, int, int, int], ...]


@dataclass(frozen=True)
class ReplayTrace:
    """Complete read/write trace for one routed board."""

    meta: TraceMeta
    events: tuple[TraceEvent, ...]
    summary: TraceSummary


@dataclass(frozen=True)
class PreparedEvent:
    """Granularity-compiled event for O(1) conflict checking during replay."""

    net: int
    exp: int
    changed: bool
    wnets: frozenset[int]
    read_rep: Any  # int bitmask or 4-int bbox tuple
    write_rep: Any  # int bitmask or 4-int bbox tuple


@dataclass
class SimStats:
    """Deterministic TLS replay counters over one segment or phase rollup."""

    events: int = 0
    changed_events: int = 0
    unchanged_events: int = 0
    seq_exp: int = 0
    crit_exp: int = 0
    wasted_exp: int = 0
    lookahead_attempts: int = 0
    lookahead_survivors: int = 0
    squashes: int = 0
    waves: int = 0

    @property
    def total_work_exp(self) -> int:
        return self.seq_exp + self.wasted_exp

    @property
    def speedup(self) -> float:
        if self.crit_exp <= 0:
            return 1.0
        return self.seq_exp / self.crit_exp

    @property
    def survival_rate(self) -> float | None:
        if self.lookahead_attempts <= 0:
            return None
        return self.lookahead_survivors / self.lookahead_attempts

    @property
    def wasted_overhead(self) -> float:
        if self.seq_exp <= 0:
            return 0.0
        return self.wasted_exp / self.seq_exp

    def add(self, other: SimStats) -> None:
        self.events += other.events
        self.changed_events += other.changed_events
        self.unchanged_events += other.unchanged_events
        self.seq_exp += other.seq_exp
        self.crit_exp += other.crit_exp
        self.wasted_exp += other.wasted_exp
        self.lookahead_attempts += other.lookahead_attempts
        self.lookahead_survivors += other.lookahead_survivors
        self.squashes += other.squashes
        self.waves += other.waves

    def to_dict(self) -> dict[str, Any]:
        sr = self.survival_rate
        return {
            "events": self.events,
            "changed_events": self.changed_events,
            "unchanged_events": self.unchanged_events,
            "seq_exp": self.seq_exp,
            "crit_exp": self.crit_exp,
            "wasted_exp": self.wasted_exp,
            "total_work_exp": self.total_work_exp,
            "speedup": round(self.speedup, 6),
            "lookahead_attempts": self.lookahead_attempts,
            "lookahead_survivors": self.lookahead_survivors,
            "squashes": self.squashes,
            "survival_rate": None if sr is None else round(sr, 6),
            "wasted_overhead": round(self.wasted_overhead, 6),
            "waves": self.waves,
        }


def parse_runs(flat: Sequence[int]) -> tuple[tuple[int, int, int, int], ...]:
    """Parse flattened ``[l, by, bx0, bx1, ...]`` tile runs into 4-tuples."""
    n = len(flat)
    if n % 4 != 0:
        raise ValueError(f"Tile run list length {n} is not a multiple of 4")
    return tuple(
        (int(flat[i]), int(flat[i + 1]), int(flat[i + 2]), int(flat[i + 3]))
        for i in range(0, n, 4)
    )


def load_trace(path: str | Path) -> ReplayTrace:
    """Load a JSONL read/write trace emitted by the instrumented GridRouter."""
    meta: TraceMeta | None = None
    summary: TraceSummary | None = None
    events: list[TraceEvent] = []
    with open(path, "r", encoding="utf-8") as fh:
        for line_no, raw in enumerate(fh, 1):
            line = raw.strip()
            if not line:
                continue
            obj = json.loads(line)
            kind = obj.get("type")
            if kind == "meta":
                meta = TraceMeta(
                    nl=int(obj["nl"]),
                    nx=int(obj["nx"]),
                    ny=int(obj["ny"]),
                    blk_nx=int(obj["blk_nx"]),
                    blk_ny=int(obj["blk_ny"]),
                    exact_shift=int(obj.get("exact_shift", 3)),
                    grid_um=float(obj.get("grid_um", 0.0)),
                    reach_cells=int(obj.get("reach_cells", 0)),
                    exact_reach_cells=int(obj.get("exact_reach_cells", 0)),
                    routable_nets=int(obj.get("routable_nets", 0)),
                    total_nets=int(obj.get("total_nets", 0)),
                    threads=int(obj.get("threads", 1)),
                )
            elif kind == "summary":
                summary = TraceSummary(
                    expansions=int(obj["expansions"]),
                    searches=int(obj["searches"]),
                    connections=int(obj["connections"]),
                    connections_routed=int(obj["connections_routed"]),
                    events=int(obj["events"]),
                    long_tracks_seen=int(obj.get("long_tracks_seen", 0)),
                )
            elif kind == "ev":
                wb = obj.get("wbox", EMPTY_BOX)
                wbox = (int(wb[0]), int(wb[1]), int(wb[2]), int(wb[3]))
                events.append(
                    TraceEvent(
                        seq=int(obj["seq"]),
                        phase=str(obj["phase"]),
                        pass_num=int(obj["pass"]),
                        net=int(obj["net"]),
                        name=str(obj.get("name", "")),
                        exp=int(obj["exp"]),
                        searches=int(obj.get("searches", 0)),
                        changed=bool(obj["changed"]),
                        batch_id=int(obj.get("batch_id", -1)),
                        batch_size=int(obj.get("batch_size", 1)),
                        solo=bool(obj.get("solo", False)),
                        clipped_exp=int(obj.get("clipped_exp", 0)),
                        wbox=wbox,
                        wnets=frozenset(int(x) for x in obj.get("wnets", ())),
                        read_runs=parse_runs(obj.get("r", ())),
                        write_runs=parse_runs(obj.get("w", ())),
                    )
                )
            else:
                raise ValueError(f"Unknown trace record type {kind!r} at line {line_no}")
    if meta is None:
        raise ValueError("Trace is missing a 'meta' header record")
    if summary is None:
        summary = TraceSummary(
            expansions=sum(e.exp for e in events),
            searches=sum(e.searches for e in events),
            connections=0,
            connections_routed=0,
            events=len(events),
            long_tracks_seen=0,
        )
    return ReplayTrace(meta=meta, events=tuple(events), summary=summary)


def build_tile_mask(
    runs: Sequence[tuple[int, int, int, int]],
    blk_nx: int,
    blk_ny: int,
    *,
    shift: int = 0,
    use_layer: bool = True,
) -> int:
    """Pack horizontal 8x8-tile runs into a Python int bitmask at ``8 << shift`` granularity."""
    if not runs:
        return 0
    cnx = max(1, (blk_nx + (1 << shift) - 1) >> shift)
    cny = max(1, (blk_ny + (1 << shift) - 1) >> shift)
    plane = cnx * cny
    max_bit = 0
    encoded: list[tuple[int, int]] = []
    for layer, by, bx0, bx1 in runs:
        cby = by >> shift
        cbx0 = bx0 >> shift
        cbx1 = bx1 >> shift
        bit_off = (layer * plane if use_layer else 0) + cby * cnx + cbx0
        bit_end = bit_off + (cbx1 - cbx0)
        if bit_end > max_bit:
            max_bit = bit_end
        encoded.append((bit_off, bit_end))
    buf = bytearray((max_bit >> 3) + 1)
    for bit_off, bit_end in encoded:
        b0 = bit_off >> 3
        b1 = bit_end >> 3
        o0 = bit_off & 7
        o1 = bit_end & 7
        if b0 == b1:
            buf[b0] |= ((1 << (o1 - o0 + 1)) - 1) << o0
        else:
            buf[b0] |= (0xFF << o0) & 0xFF
            mid = b1 - b0 - 1
            if mid > 0:
                buf[b0 + 1 : b1] = b"\xff" * mid
            buf[b1] |= (1 << (o1 + 1)) - 1
    return int.from_bytes(buf, "little")


def runs_bbox(runs: Sequence[tuple[int, int, int, int]]) -> tuple[int, int, int, int]:
    """Return the 2D bounding box ``(min_bx, min_by, max_bx, max_by)`` of tile runs."""
    if not runs:
        return EMPTY_BOX
    x0 = runs[0][2]
    y0 = runs[0][1]
    x1 = runs[0][3]
    y1 = runs[0][1]
    for _, by, bx0, bx1 in runs[1:]:
        if bx0 < x0:
            x0 = bx0
        if bx1 > x1:
            x1 = bx1
        if by < y0:
            y0 = by
        if by > y1:
            y1 = by
    return (x0, y0, x1, y1)


def boxes_overlap(a: tuple[int, int, int, int], b: tuple[int, int, int, int]) -> bool:
    """True iff two inclusive 2D integer bounding boxes are non-empty and intersect."""
    if a[2] < a[0] or b[2] < b[0]:
        return False
    return not (a[2] < b[0] or a[0] > b[2] or a[3] < b[1] or a[1] > b[3])


def prepare_events(
    events: Sequence[TraceEvent],
    meta: TraceMeta,
    granularity: str,
) -> tuple[PreparedEvent, ...]:
    """Compile trace events into fast conflict-check representations for ``granularity``."""
    if granularity not in GRANULARITY_SPECS:
        raise ValueError(f"Unknown granularity {granularity!r}; expected one of {ALL_GRANULARITIES}")
    mode, shift, use_layer = GRANULARITY_SPECS[granularity]
    out: list[PreparedEvent] = []
    for ev in events:
        if mode == "mask":
            r_rep = build_tile_mask(ev.read_runs, meta.blk_nx, meta.blk_ny, shift=shift, use_layer=use_layer)
            w_rep = (
                build_tile_mask(ev.write_runs, meta.blk_nx, meta.blk_ny, shift=shift, use_layer=use_layer)
                if ev.changed
                else 0
            )
        elif mode == "bbox_rw":
            r_rep = runs_bbox(ev.read_runs)
            w_rep = runs_bbox(ev.write_runs) if ev.changed else EMPTY_BOX
        elif mode == "board_wide":
            # Whole-board invalidation (spec_drop_all semantics): any board mutation
            # invalidates all later events that read dynamic state.
            r_rep = 1 if ev.read_runs else 0
            w_rep = 1 if ev.changed else 0
        else:  # bbox_window
            # Pass 1 with pres == 0 has an empty read set (no occupancy dependency).
            r_rep = ev.wbox if ev.read_runs else EMPTY_BOX
            w_rep = ev.wbox if ev.changed else EMPTY_BOX
        out.append(
            PreparedEvent(
                net=ev.net,
                exp=ev.exp,
                changed=ev.changed,
                wnets=ev.wnets,
                read_rep=r_rep,
                write_rep=w_rep,
            )
        )
    return tuple(out)


def events_conflict(earlier: PreparedEvent, later: PreparedEvent, *, is_bbox: bool) -> bool:
    """Exact conservative Read-After-Write / same-net conflict predicate.

    If ``earlier`` did not mutate any net's routed copper (``not earlier.changed``),
    the board state is byte-for-byte identical before and after ``earlier``, so
    ``later`` can never conflict with ``earlier``.
    """
    if not earlier.changed:
        return False
    if later.net == earlier.net or later.net in earlier.wnets:
        return True
    if is_bbox:
        return boxes_overlap(later.read_rep, earlier.write_rep)
    return (later.read_rep & earlier.write_rep) != 0


def partition_segments(events: Sequence[TraceEvent]) -> list[tuple[str, int, list[TraceEvent]]]:
    """Partition events into contiguous barrier-respecting ``(phase, pass_num)`` segments."""
    segments: list[tuple[str, int, list[TraceEvent]]] = []
    for ev in events:
        if not segments or segments[-1][0] != ev.phase or segments[-1][1] != ev.pass_num:
            segments.append((ev.phase, ev.pass_num, [ev]))
        else:
            segments[-1][2].append(ev)
    return segments


def simulate_lockstep(
    events: Sequence[PreparedEvent],
    width: int,
    *,
    is_bbox: bool,
) -> SimStats:
    """Simulate bit-identical Lockstep Wave TLS with strict sequential prefix commit.

    Each wave launches ``m = min(width, N - pos)`` consecutive events against the
    frozen board snapshot at ``pos``. Slot 0 always commits; slot ``j > 0`` commits
    iff slots ``0..j-1`` all committed and slot ``j`` has zero conflict with any
    earlier committed event in the wave. The first conflicting slot ``j`` and all
    later slots ``j+1..m-1`` are squashed and re-queued starting at ``pos + j``,
    guaranteeing 100% bit-identical sequential output.
    """
    if width < 1:
        raise ValueError("width must be >= 1")
    n = len(events)
    stats = SimStats(
        events=n,
        changed_events=sum(1 for e in events if e.changed),
        unchanged_events=sum(1 for e in events if not e.changed),
        seq_exp=sum(e.exp for e in events),
    )
    if n == 0:
        return stats
    if width == 1:
        stats.crit_exp = stats.seq_exp
        stats.waves = n
        return stats

    pos = 0
    while pos < n:
        end = min(n, pos + width)
        wave_size = end - pos
        stats.waves += 1
        stats.lookahead_attempts += wave_size - 1

        max_exp = 0
        for idx in range(pos, end):
            e_exp = events[idx].exp
            if e_exp > max_exp:
                max_exp = e_exp
        stats.crit_exp += max_exp

        # Slot 0 always commits.
        committed = 1
        if is_bbox:
            committed_writers: list[PreparedEvent] = [events[pos]] if events[pos].changed else []
            for idx in range(pos + 1, end):
                cand = events[idx]
                conflict = False
                for w_ev in committed_writers:
                    if events_conflict(w_ev, cand, is_bbox=True):
                        conflict = True
                        break
                if conflict:
                    break
                committed += 1
                if cand.changed:
                    committed_writers.append(cand)
        else:
            head_ev = events[pos]
            write_union = head_ev.write_rep if head_ev.changed else 0
            written_nets: set[int] = set(head_ev.wnets) if head_ev.changed else set()
            if head_ev.changed:
                written_nets.add(head_ev.net)
            for idx in range(pos + 1, end):
                cand = events[idx]
                if (cand.net in written_nets) or ((cand.read_rep & write_union) != 0):
                    break
                committed += 1
                if cand.changed:
                    write_union |= cand.write_rep
                    written_nets.add(cand.net)
                    written_nets.update(cand.wnets)

        stats.lookahead_survivors += committed - 1
        squashed = wave_size - committed
        if squashed > 0:
            stats.squashes += squashed
            for idx in range(pos + committed, end):
                stats.wasted_exp += events[idx].exp
        pos += committed

    return stats


def simulate_pipelined(
    events: Sequence[PreparedEvent],
    width: int,
    *,
    is_bbox: bool,
) -> SimStats:
    """Simulate bit-identical Pipelined Sliding-Window TLS with immediate early squash.

    Maintains up to ``width`` active events ``[head .. min(N, head + width) - 1]`` on
    a deterministic expansion-unit timeline. When ``head`` completes at time ``t``,
    it commits in exact sequential order:

    - Every in-flight or buffered event ``k > head`` in the window is checked against
      ``head``'s write set.
    - If ``k`` conflicts with ``head``, ``k`` is squashed immediately at time ``t``
      (paying ``min(t - start_k, exp_k)`` wasted expansions) and restarted immediately
      against the new snapshot ``head + 1``.
    - If ``k`` does NOT conflict with ``head``, ``k`` keeps running (or stays ready in
      the reorder buffer), preserving the inductive invariant that ``k`` has zero
      conflict with every commit in ``[snap_k, head + 1)``.
    - If ``head + 1`` already completed and survived, it commits immediately at the
      same timestamp ``t`` (cascading in-order commits).
    """
    if width < 1:
        raise ValueError("width must be >= 1")
    n = len(events)
    stats = SimStats(
        events=n,
        changed_events=sum(1 for e in events if e.changed),
        unchanged_events=sum(1 for e in events if not e.changed),
        seq_exp=sum(e.exp for e in events),
    )
    if n == 0:
        return stats
    if width == 1:
        stats.crit_exp = stats.seq_exp
        stats.waves = n
        return stats

    # Active sliding window state indexed by event index k in [head, next_spawn).
    start_t = [0] * n
    finish_t = [0] * n
    is_spec = [False] * n

    now = 0
    head = 0
    next_spawn = min(n, width)
    for k in range(next_spawn):
        start_t[k] = 0
        finish_t[k] = events[k].exp
        if k > 0:
            is_spec[k] = True
            stats.lookahead_attempts += 1

    while head < n:
        # Wait for head to finish (0 additional time if already buffered in reorder buffer).
        if finish_t[head] > now:
            now = finish_t[head]

        # Commit head (and any cascading survivors already finished at <= now).
        stats.waves += 1
        while head < n and finish_t[head] <= now:
            committed_ev = events[head]
            if is_spec[head]:
                stats.lookahead_survivors += 1
            head += 1

            # Check every remaining active speculative event against the newly committed event.
            if committed_ev.changed:
                for k in range(head, next_spawn):
                    if events_conflict(committed_ev, events[k], is_bbox=is_bbox):
                        # Squash k immediately at `now` and relaunch against snapshot `head`.
                        wasted = now - start_t[k]
                        if wasted > events[k].exp:
                            wasted = events[k].exp
                        if wasted < 0:
                            wasted = 0
                        stats.wasted_exp += wasted
                        stats.squashes += 1
                        start_t[k] = now
                        finish_t[k] = now + events[k].exp
                        if k > head:
                            is_spec[k] = True
                            stats.lookahead_attempts += 1
                        else:
                            is_spec[k] = False

            # Slide the window forward by spawning the next event into the freed worker slot.
            while next_spawn < n and (next_spawn - head) < width:
                k = next_spawn
                start_t[k] = now
                finish_t[k] = now + events[k].exp
                if k > head:
                    is_spec[k] = True
                    stats.lookahead_attempts += 1
                else:
                    is_spec[k] = False
                next_spawn += 1

    stats.crit_exp = now
    return stats


def compute_default_batch_baseline(events: Sequence[TraceEvent]) -> dict[str, Any]:
    """Compute exact expansion critical path of HyperRoute's default disjoint-bbox batching."""
    total_seq = 0
    total_crit = 0
    neg_seq = 0
    neg_crit = 0
    neg_batches = 0
    neg_nets = 0
    neg_serial_batches = 0
    neg_serial_exp = 0
    neg_solo_reroutes = 0
    neg_parallel_exp = 0

    # Group negotiation events by (pass_num, batch_id) while preserving order.
    neg_groups: dict[tuple[int, int], list[TraceEvent]] = {}
    for ev in events:
        total_seq += ev.exp
        if ev.phase == "negotiate":
            neg_seq += ev.exp
            key = (ev.pass_num, ev.batch_id)
            neg_groups.setdefault(key, []).append(ev)
        else:
            total_crit += ev.exp

    for group in neg_groups.values():
        neg_batches += 1
        neg_nets += len(group)
        bsize = max(ev.batch_size for ev in group)
        if bsize <= 1:
            neg_serial_batches += 1
            batch_exp = sum(ev.exp for ev in group)
            neg_serial_exp += batch_exp
            neg_crit += batch_exp
            total_crit += batch_exp
        else:
            max_clipped = 0
            solo_sum = 0
            batch_total = 0
            for ev in group:
                batch_total += ev.exp
                if ev.solo:
                    neg_solo_reroutes += 1
                    clipped = ev.clipped_exp
                    solo_part = max(0, ev.exp - clipped)
                    if clipped > max_clipped:
                        max_clipped = clipped
                    solo_sum += solo_part
                else:
                    if ev.exp > max_clipped:
                        max_clipped = ev.exp
            neg_parallel_exp += batch_total
            batch_crit = max_clipped + solo_sum
            neg_crit += batch_crit
            total_crit += batch_crit

    return {
        "total_seq_exp": total_seq,
        "total_crit_exp": total_crit,
        "total_speedup": round(total_seq / total_crit, 6) if total_crit > 0 else 1.0,
        "neg_seq_exp": neg_seq,
        "neg_crit_exp": neg_crit,
        "neg_speedup": round(neg_seq / neg_crit, 6) if neg_crit > 0 else 1.0,
        "neg_batches": neg_batches,
        "neg_nets": neg_nets,
        "neg_avg_batch_size": round(neg_nets / neg_batches, 4) if neg_batches > 0 else 0.0,
        "neg_serial_batch_fraction": round(neg_serial_batches / neg_batches, 6) if neg_batches > 0 else 0.0,
        "neg_serial_exp_fraction": round(neg_serial_exp / neg_seq, 6) if neg_seq > 0 else 0.0,
        "neg_parallel_exp_fraction": round(neg_parallel_exp / neg_seq, 6) if neg_seq > 0 else 0.0,
        "neg_solo_reroutes": neg_solo_reroutes,
    }


def phase_buckets_for_segment(phase: str, pass_num: int) -> tuple[str, ...]:
    """Return every reporting bucket a ``(phase, pass_num)`` segment contributes to."""
    buckets = ["all"]
    if phase == "negotiate":
        buckets.append("negotiate_all")
        if pass_num == 1:
            buckets.append("negotiate_pass1")
        else:
            buckets.append("negotiate_2plus")
            if pass_num <= 5:
                buckets.append("negotiate_early_2_5")
            elif pass_num <= 15:
                buckets.append("negotiate_mid_6_15")
            else:
                buckets.append("negotiate_late_16plus")
    else:
        buckets.append("post_negotiate")
        buckets.append(phase)
    return tuple(buckets)


def analyze_trace(
    trace: ReplayTrace,
    *,
    board_name: str,
    widths: Sequence[int] = DEFAULT_WIDTHS,
    granularities: Sequence[str] = ALL_GRANULARITIES,
) -> dict[str, Any]:
    """Run full deterministic Read-Set TLS replay across widths, granularities, models, and phases."""
    segments = partition_segments(trace.events)
    baseline = compute_default_batch_baseline(trace.events)

    # Per-phase descriptive inventory (unchanged rates, event counts, expansion shares,
    # tile footprint sizes, and adjacent-lag conflict rates at 3d_8x8).
    total_3d_tiles = max(1, trace.meta.nl * trace.meta.blk_nx * trace.meta.blk_ny)
    phase_inventory: dict[str, dict[str, Any]] = {}
    lag_accum: dict[str, dict[int, list[int]]] = {}
    for phase, pass_num, seg_evs in segments:
        seg_exp = sum(e.exp for e in seg_evs)
        seg_chg = sum(1 for e in seg_evs if e.changed)
        seg_unchg = len(seg_evs) - seg_chg
        seg_zero_r = sum(1 for e in seg_evs if not e.read_runs)
        seg_r_tiles = sum(sum(bx1 - bx0 + 1 for _, _, bx0, bx1 in e.read_runs) for e in seg_evs)
        seg_w_tiles = sum(sum(bx1 - bx0 + 1 for _, _, bx0, bx1 in e.write_runs) for e in seg_evs if e.changed)
        p3d = prepare_events(seg_evs, trace.meta, "3d_8x8")
        seg_n = len(p3d)
        lag_hits: dict[int, tuple[int, int]] = {}
        for lag in (1, 2, 4, 8):
            pairs = max(0, seg_n - lag)
            hits = 0
            for idx in range(pairs):
                if events_conflict(p3d[idx], p3d[idx + lag], is_bbox=False):
                    hits += 1
            lag_hits[lag] = (hits, pairs)
        for bucket in phase_buckets_for_segment(phase, pass_num):
            rec = phase_inventory.setdefault(
                bucket,
                {
                    "events": 0,
                    "changed": 0,
                    "unchanged": 0,
                    "empty_read": 0,
                    "exp": 0,
                    "segments": 0,
                    "sum_read_tiles": 0,
                    "sum_write_tiles": 0,
                },
            )
            rec["events"] += len(seg_evs)
            rec["changed"] += seg_chg
            rec["unchanged"] += seg_unchg
            rec["empty_read"] += seg_zero_r
            rec["exp"] += seg_exp
            rec["segments"] += 1
            rec["sum_read_tiles"] += seg_r_tiles
            rec["sum_write_tiles"] += seg_w_tiles
            la = lag_accum.setdefault(bucket, {1: [0, 0], 2: [0, 0], 4: [0, 0], 8: [0, 0]})
            for lag, (h, p) in lag_hits.items():
                la[lag][0] += h
                la[lag][1] += p

    for bucket, rec in phase_inventory.items():
        ev_n = max(1, rec["events"])
        chg_n = max(1, rec["changed"])
        mean_r = rec["sum_read_tiles"] / ev_n
        mean_w = rec["sum_write_tiles"] / chg_n if rec["changed"] > 0 else 0.0
        rec["mean_read_tiles_3d_8x8"] = round(mean_r, 2)
        rec["mean_read_board_pct"] = round(100.0 * mean_r / total_3d_tiles, 4)
        rec["mean_write_tiles_3d_8x8"] = round(mean_w, 2)
        rec["mean_write_board_pct"] = round(100.0 * mean_w / total_3d_tiles, 4)
        la = lag_accum[bucket]
        rec["lag_conflict_rate_3d_8x8"] = {
            str(lag): (None if pairs == 0 else round(hits / pairs, 6))
            for lag, (hits, pairs) in la.items()
        }

    results_by_gran: dict[str, Any] = {}
    for gran in granularities:
        mode = GRANULARITY_SPECS[gran][0]
        is_bbox = mode in ("bbox_rw", "bbox_window")
        prepared_segs = [
            (phase, pass_num, prepare_events(seg_evs, trace.meta, gran))
            for phase, pass_num, seg_evs in segments
        ]
        gran_out: dict[str, dict[str, dict[str, Any]]] = {"lockstep": {}, "pipelined": {}}
        for width in widths:
            w_key = str(width)
            ls_buckets: dict[str, SimStats] = {}
            pl_buckets: dict[str, SimStats] = {}
            for phase, pass_num, p_evs in prepared_segs:
                ls = simulate_lockstep(p_evs, width, is_bbox=is_bbox)
                pl = simulate_pipelined(p_evs, width, is_bbox=is_bbox)
                for bucket in phase_buckets_for_segment(phase, pass_num):
                    ls_buckets.setdefault(bucket, SimStats()).add(ls)
                    pl_buckets.setdefault(bucket, SimStats()).add(pl)
            gran_out["lockstep"][w_key] = {b: st.to_dict() for b, st in sorted(ls_buckets.items())}
            gran_out["pipelined"][w_key] = {b: st.to_dict() for b, st in sorted(pl_buckets.items())}
        results_by_gran[gran] = gran_out

    traced_exp = sum(e.exp for e in trace.events)
    return {
        "board": board_name,
        "meta": trace.meta.to_dict(),
        "summary": trace.summary.to_dict(),
        "traced_expansions": traced_exp,
        "untraced_expansions": trace.summary.expansions - traced_exp,
        "default_batch_baseline": baseline,
        "phase_inventory": phase_inventory,
        "widths": list(widths),
        "granularities": list(granularities),
        "replay": results_by_gran,
    }


def evaluate_kill_gate(
    board_reports: dict[str, dict[str, Any]],
    *,
    primary_granularity: str = "3d_8x8",
    primary_model: str = "pipelined",
    target_boards: Sequence[str] = KILL_GATE_TARGET_BOARDS,
    check_widths: Sequence[int] = (8, 16),
    min_survival: float = KILL_GATE_MIN_SURVIVAL,
    min_speedup: float = KILL_GATE_MIN_SPEEDUP,
) -> dict[str, Any]:
    """Evaluate the Step MC4 kill gate across target boards (whole-run and per-phase)."""
    present_targets = [b for b in target_boards if b in board_reports]

    def _check_bucket(bucket: str) -> dict[str, Any]:
        per_board: dict[str, Any] = {}
        all_pass = bool(present_targets)
        for bname in present_targets:
            rep = board_reports[bname]["replay"][primary_granularity][primary_model]
            best_w = None
            best_speedup = 0.0
            best_surv: float | None = None
            passed = False
            for w in check_widths:
                w_key = str(w)
                if w_key not in rep or bucket not in rep[w_key]:
                    continue
                st = rep[w_key][bucket]
                sp = float(st["speedup"])
                sr = st["survival_rate"]
                ok = sr is not None and sr >= min_survival and sp >= min_speedup
                if ok and (not passed or sp > best_speedup):
                    passed = True
                    best_w = w
                    best_speedup = sp
                    best_surv = sr
                elif not passed and sp > best_speedup:
                    best_w = w
                    best_speedup = sp
                    best_surv = sr
            per_board[bname] = {
                "passed": passed,
                "best_width": best_w,
                "speedup": round(best_speedup, 6),
                "survival_rate": None if best_surv is None else round(best_surv, 6),
            }
            if not passed:
                all_pass = False
        return {"all_targets_pass": all_pass, "boards": per_board}

    whole_run = _check_bucket("all")
    phase_buckets = [
        "negotiate_all",
        "negotiate_2plus",
        "negotiate_early_2_5",
        "negotiate_mid_6_15",
        "negotiate_late_16plus",
        "endgame",
        "second chance",
        "repair",
        "cleanup",
        "cleanup second chance",
        "via pair removal",
        "layer-change reroute",
        "post_negotiate",
    ]
    per_phase = {b: _check_bucket(b) for b in phase_buckets}

    passing_phases = [p for p, r in per_phase.items() if r["all_targets_pass"]]
    if whole_run["all_targets_pass"]:
        verdict = "GO"
    elif passing_phases:
        verdict = "CONDITIONAL-GO"
    else:
        verdict = "NO-GO"

    return {
        "verdict": verdict,
        "primary_granularity": primary_granularity,
        "primary_model": primary_model,
        "target_boards": list(present_targets),
        "check_widths": list(check_widths),
        "min_survival": min_survival,
        "min_speedup": min_speedup,
        "whole_run": whole_run,
        "passing_phases": passing_phases,
        "per_phase": per_phase,
    }


def format_markdown_summary(
    board_reports: dict[str, dict[str, Any]],
    gate: dict[str, Any],
) -> str:
    """Render a compact Markdown summary table of all boards, granularities, and phases."""
    lines: list[str] = []
    lines.append(f"## Kill-Gate Verdict: **{gate['verdict']}**")
    lines.append("")
    lines.append(
        f"Criteria: survival `>= {gate['min_survival'] * 100:.0f}%` and speedup `>= {gate['min_speedup']:.2f}x` "
        f"at `W in {gate['check_widths']}` (`{gate['primary_granularity']}`, `{gate['primary_model']}`)."
    )
    lines.append("")
    lines.append("### Whole-Run Summary (`3d_8x8` Pipelined vs Lockstep vs Default Disjoint-BBox)")
    lines.append("")
    lines.append(
        "| Board | Seq exp | Default batch | Pipelined W=8 (surv / waste) | Pipelined W=16 (surv / waste) "
        "| Lockstep W=8 (surv) | Lockstep W=16 (surv) |"
    )
    lines.append("|---|---:|---:|---:|---:|---:|---:|")
    for bname, rep in board_reports.items():
        base = rep["default_batch_baseline"]
        pl = rep["replay"]["3d_8x8"]["pipelined"]
        ls = rep["replay"]["3d_8x8"]["lockstep"]

        def _fmt(d: dict[str, Any], show_waste: bool = False) -> str:
            sr = d["survival_rate"]
            sr_s = "n/a" if sr is None else f"{sr * 100:.1f}%"
            if show_waste:
                return f"{d['speedup']:.2f}x ({sr_s} / {d['wasted_overhead'] * 100:.1f}%)"
            return f"{d['speedup']:.2f}x ({sr_s})"

        lines.append(
            f"| `{bname}` | {rep['traced_expansions']:,} | {base['total_speedup']:.2f}x "
            f"(neg {base['neg_avg_batch_size']:.2f}/b) | "
            f"{_fmt(pl['8']['all'], True)} | {_fmt(pl['16']['all'], True)} | "
            f"{_fmt(ls['8']['all'])} | {_fmt(ls['16']['all'])} |"
        )
    lines.append("")
    return "\n".join(lines)


def parse_trace_arg(spec: str) -> tuple[str, Path]:
    """Parse ``BOARD=PATH`` or ``PATH`` (deriving board name from stem)."""
    if "=" in spec:
        board, raw_path = spec.split("=", 1)
        return board.strip(), Path(raw_path.strip())
    p = Path(spec.strip())
    stem = p.stem
    if stem.startswith("trace_"):
        stem = stem[len("trace_") :]
    return stem, p


def main(argv: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Offline Read-Set Thread-Level Speculation (TLS) overlap replay screen (Step MC4).",
    )
    parser.add_argument(
        "--trace",
        action="append",
        required=True,
        help="Input JSONL trace as BOARD=PATH or PATH (repeatable).",
    )
    parser.add_argument(
        "--widths",
        default=",".join(str(w) for w in DEFAULT_WIDTHS),
        help="Comma-separated lookahead widths (default: 1,2,4,8,16,32).",
    )
    parser.add_argument(
        "--granularities",
        default=",".join(ALL_GRANULARITIES),
        help="Comma-separated spatial granularities.",
    )
    parser.add_argument("--json", dest="json_out", help="Optional path to write sanitized JSON summary.")
    parser.add_argument("--markdown", dest="md_out", help="Optional path to write Markdown summary table.")
    args = parser.parse_args(argv)

    widths = tuple(int(x.strip()) for x in args.widths.split(",") if x.strip())
    granularities = tuple(x.strip() for x in args.granularities.split(",") if x.strip())

    board_reports: dict[str, dict[str, Any]] = {}
    for spec in args.trace:
        board_name, trace_path = parse_trace_arg(spec)
        trace = load_trace(trace_path)
        board_reports[board_name] = analyze_trace(
            trace,
            board_name=board_name,
            widths=widths,
            granularities=granularities,
        )

    gate = evaluate_kill_gate(board_reports)
    payload = {
        "schema": "hyperroute.tls_replay.v1",
        "widths": list(widths),
        "granularities": list(granularities),
        "kill_gate": gate,
        "boards": board_reports,
    }
    if args.json_out:
        Path(args.json_out).write_text(json.dumps(payload, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    md = format_markdown_summary(board_reports, gate)
    if args.md_out:
        Path(args.md_out).write_text(md + "\n", encoding="utf-8")
    else:
        print(md)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
