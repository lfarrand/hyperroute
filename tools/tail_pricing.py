#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Pass-by-pass negotiation tail pricing and marginal-yield stop-rule analysis (Step S11).

Reads HyperRoute ``--report`` JSON (optionally with ``--profile-nets``) and KiCad-scored
``tools/bench.py --json`` checkpoint runs across ``--max-iterations K`` pass caps, builds
pass-by-pass marginal-yield curves, simulates deterministic marginal-yield stop rules across
all boards, and produces a decision-32 pricing menu.

Every figure is a machine-independent count (A* expansions, passes, conflict nets, routed
connections, vias, and KiCad DRC violations). Wall-clock seconds are intentionally ignored.

Usage:
  python3 tools/tail_pricing.py --bench baseline.json \\
      --checkpoints video_sweep.json coldfire_sweep.json \\
      [--window 4] [--rules rules.json] [--json out.json] [--md out.md]
  python3 tools/tail_pricing.py --reports board1.route.json board2.route.json [--json out.json]
"""
from __future__ import annotations

import argparse
from dataclasses import asdict, dataclass
import json
import os
import sys
from typing import Any

# Plan decision 32 reference: pc/0003 (2026-11-22, PR #66) total expansions across the 8 demos,
# and the +25% ceiling named in docs/PLAN.md decision 32.
PC0003_TOTAL_EXPANSIONS = 982_727_155
DECISION32_EXPANSION_CAP = int(round(PC0003_TOTAL_EXPANSIONS * 1.25))

DEFAULT_STALL_ITERATIONS = 6


@dataclass(frozen=True)
class StopRule:
    """A pure negotiation stop rule.

    A stop rule leaves passes 1..K byte-identical to ``main`` and only decides when negotiation
    stops cleanly and hands off to the endgame. All trigger predicates use exact integer
    arithmetic so behavior is deterministic across compilers, operating systems, and thread counts.
    """

    name: str
    kind: str  # "window_exp_per_cleared", "window_pass1_mult", "stall_min_drop", "max_passes"
    window: int = 4
    max_exp_per_cleared: int = 0
    pass1_mult: int = 0
    min_pass: int = 1
    min_window_exp: int = 0
    min_drop: int = 1
    stall_iterations: int = DEFAULT_STALL_ITERATIONS
    max_passes: int = 40

    def to_dict(self) -> dict[str, Any]:
        return asdict(self)


def default_candidate_rules() -> list[StopRule]:
    """Candidate deterministic marginal-yield stop rules spanning the decision-32 frontier."""
    rules: list[StopRule] = []
    # Primary family: trailing-window marginal expansion cost per conflict-net cleared
    # Exact integer predicate: window_exp >= min_window_exp and
    #                          window_exp > max_exp_per_cleared * max(1, window_cleared)
    for window in (3, 4, 5):
        for m_millions in (8, 10, 12, 15, 20, 25, 30, 40, 50, 60, 80, 100):
            m_exp = m_millions * 1_000_000
            rules.append(
                StopRule(
                    name=f"yield_w{window}_m{m_millions}M_p10",
                    kind="window_exp_per_cleared",
                    window=window,
                    max_exp_per_cleared=m_exp,
                    min_pass=10,
                    min_window_exp=m_exp,
                )
            )
    # Board-scale-normalized family: multiples of pass-1 exp/net per conflict-net cleared,
    # with an absolute window work floor so small/cheap demos remain untouched.
    for mult in (200, 300, 400, 500, 750, 1000, 1500):
        rules.append(
            StopRule(
                name=f"norm_w4_k{mult}_floor10M",
                kind="window_pass1_mult",
                window=4,
                pass1_mult=mult,
                min_pass=10,
                min_window_exp=10_000_000,
            )
        )
    # Stall-with-min-drop reference family (minimum conflict drop to reset stall counter,
    # guarded by a window work floor so cheap boards stay on standard stall_iterations=6).
    for drop in (2, 3, 5, 8):
        rules.append(
            StopRule(
                name=f"stall_drop{drop}_s6_floor10M",
                kind="stall_min_drop",
                window=6,
                min_drop=drop,
                min_pass=10,
                min_window_exp=10_000_000,
                stall_iterations=6,
            )
        )
    # Fixed pass-cap references for direct comparison against marginal-yield stop rules.
    for cap in (15, 18, 20, 22, 25):
        rules.append(
            StopRule(
                name=f"cap_{cap}",
                kind="max_passes",
                max_passes=cap,
            )
        )
    # Explicit unmodified baseline reference (default --max-iterations 40, --stall-iterations 6).
    rules.append(StopRule(name="baseline_default", kind="max_passes", max_passes=40))
    return rules


def _board_name(report: dict[str, Any], row: dict[str, Any] | None = None) -> str:
    if row and row.get("board"):
        return str(row["board"])
    inp = report.get("input", "")
    if inp:
        return os.path.splitext(os.path.basename(str(inp)))[0]
    return "unknown"


def _phase_conflict_vertices(phase: dict[str, Any]) -> int | None:
    conflicts = phase.get("conflicts")
    if not isinstance(conflicts, list):
        return None
    cols = phase.get("conflict_columns") or [
        "net",
        "name",
        "vertices",
        "x0",
        "y0",
        "x1",
        "y1",
        "cells_hash",
    ]
    if "vertices" not in cols:
        return None
    v_idx = cols.index("vertices")
    total = 0
    for entry in conflicts:
        if isinstance(entry, (list, tuple)) and len(entry) > v_idx:
            total += int(entry[v_idx])
    return total


def _phase_top_net_share(phase: dict[str, Any]) -> float | None:
    nets = phase.get("nets")
    exp = int(phase.get("expansions", 0) or 0)
    if not isinstance(nets, list) or not nets or exp <= 0:
        return None
    cols = phase.get("net_columns") or [
        "order",
        "net",
        "batch",
        "x0",
        "y0",
        "x1",
        "y1",
        "expansions",
        "solo_expansions",
    ]
    if "expansions" not in cols:
        return None
    e_idx = cols.index("expansions")
    s_idx = cols.index("solo_expansions") if "solo_expansions" in cols else None
    top = 0
    for entry in nets:
        if isinstance(entry, (list, tuple)) and len(entry) > e_idx:
            val = int(entry[e_idx])
            if s_idx is not None and len(entry) > s_idx:
                val += int(entry[s_idx])
            if val > top:
                top = val
    return top / exp


def extract_pass_trace(report_or_row: dict[str, Any]) -> dict[str, Any]:
    """Extract a deterministic pass-by-pass negotiation trace from a report or bench row."""
    if isinstance(report_or_row.get("router"), dict):
        row: dict[str, Any] | None = report_or_row
        report = report_or_row["router"]
    else:
        row = None
        report = report_or_row

    phases = report.get("phases") or []
    neg_phases = [p for p in phases if str(p.get("phase", "")).startswith("negotiate ")]
    post_phases = [
        p
        for p in phases
        if not str(p.get("phase", "")).startswith("negotiate ")
        and str(p.get("phase", "")) not in ("setup", "static build", "global route", "global replan")
    ]

    pass_rows: list[dict[str, Any]] = []
    cum_neg = 0
    cum_fine_neg = 0
    best_conf: int | None = None
    since_best = 0

    for idx, ph in enumerate(neg_phases):
        pass_num = idx + 1
        exp = int(ph.get("expansions", 0) or 0)
        coarse_exp = int(ph.get("coarse_expansions", 0) or 0)
        if coarse_exp < 0 or coarse_exp > exp:
            raise ValueError(
                f"negotiate {pass_num}: coarse_expansions ({coarse_exp}) exceeds phase expansions ({exp})"
            )
        fine_exp = exp - coarse_exp
        searches = int(ph.get("searches", 0) or 0)
        nets_routed = int(ph.get("batched_nets", len(ph.get("nets") or [])) or 0)
        cum_neg += exp
        cum_fine_neg += fine_exp

        raw_conf = ph.get("conflict_nets")
        if raw_conf is not None and int(raw_conf) >= 0:
            conf_nets: int | None = int(raw_conf)
        elif isinstance(ph.get("conflicts"), list):
            conf_nets = len(ph["conflicts"])
        elif idx + 1 < len(neg_phases) and neg_phases[idx + 1].get("batched_nets") is not None:
            conf_nets = int(neg_phases[idx + 1]["batched_nets"])
        else:
            conf_nets = None

        delta_best = 0
        if conf_nets is not None:
            if best_conf is None:
                best_conf = conf_nets
                since_best = 0
            elif conf_nets < best_conf:
                delta_best = best_conf - conf_nets
                best_conf = conf_nets
                since_best = 0
            else:
                since_best += 1

        pass_rows.append(
            {
                "pass": pass_num,
                "nets_routed": nets_routed,
                "searches": searches,
                "expansions": exp,
                "coarse_expansions": coarse_exp,
                "fine_expansions": fine_exp,
                "cum_neg_expansions": cum_neg,
                "cum_fine_neg_expansions": cum_fine_neg,
                "conflict_nets": conf_nets,
                "conflict_vertices": _phase_conflict_vertices(ph),
                "best_conflict_nets": best_conf if conf_nets is not None else None,
                "delta_best_conflicts": delta_best,
                "since_best": since_best,
                "top_net_share": _phase_top_net_share(ph),
            }
        )

    post_neg_exp = sum(int(p.get("expansions", 0) or 0) for p in post_phases)
    post_phase_map = {str(p.get("phase", "")): int(p.get("expansions", 0) or 0) for p in post_phases if p.get("expansions")}
    total_exp = int(report.get("expansions", cum_neg + post_neg_exp) or 0)
    score = (row.get("score") or {}) if row else {}
    copper = (row.get("copper") or {}) if row else {}
    new_viols = None
    if row and any(k in row for k in ("new_violations", "drc_comparison", "drc", "unrouted_baseline")):
        import kicad_roundtrip as _kr
        _ev = _kr.evaluate_saved_drc(row, allow_legacy=True)
        new_viols = None if _ev.unknown else _ev.count

    first_exp = pass_rows[0]["expansions"] if pass_rows else 0
    first_nets = pass_rows[0]["nets_routed"] if pass_rows else 0

    return {
        "board": _board_name(report, row),
        "total_passes": len(pass_rows),
        "neg_expansions": cum_neg,
        "fine_neg_expansions": cum_fine_neg,
        "post_neg_expansions": post_neg_exp,
        "post_phases": post_phase_map,
        "total_expansions": total_exp,
        "connections": score.get("connections", report.get("connections")),
        "routed_kicad": score.get("routed"),
        "routed_router": report.get("connections_routed"),
        "off_board": score.get("off_board", report.get("connections_off_board", 0)),
        "vias": copper.get("vias"),
        "track_mm": copper.get("track_mm"),
        "new_violations": new_viols,
        "first_pass_expansions": first_exp,
        "first_pass_nets": first_nets,
        "pass1_exp_per_net": (first_exp / first_nets) if first_nets > 0 else 0.0,
        "passes": pass_rows,
    }


def extract_checkpoint_summary(row: dict[str, Any], pass_cap: int | None = None) -> dict[str, Any]:
    """Extract a compact KiCad-scored checkpoint summary from a ``tools/bench.py`` row."""
    trace = extract_pass_trace(row)
    effective_cap = trace["total_passes"] if pass_cap is None else int(pass_cap)
    end_conf = trace["passes"][-1]["conflict_nets"] if trace["passes"] else 0
    best_conf = trace["passes"][-1]["best_conflict_nets"] if trace["passes"] else 0
    return {
        "board": trace["board"],
        "pass_cap": effective_cap,
        "passes_run": trace["total_passes"],
        "connections": trace["connections"],
        "routed_kicad": trace["routed_kicad"],
        "routed_router": trace["routed_router"],
        "off_board": trace["off_board"],
        "total_expansions": trace["total_expansions"],
        "neg_expansions": trace["neg_expansions"],
        "post_neg_expansions": trace["post_neg_expansions"],
        "vias": trace["vias"],
        "track_mm": trace["track_mm"],
        "new_violations": trace["new_violations"],
        "end_conflict_nets": end_conf,
        "best_conflict_nets": best_conf,
        "post_phases": dict(trace["post_phases"]),
    }


def build_yield_curve(
    trace: dict[str, Any],
    checkpoints: dict[int, dict[str, Any]] | None = None,
    window: int = 4,
) -> dict[str, Any]:
    """Build pass-by-pass marginal-yield curve and checkpoint pricing tables for one board."""
    if window < 1:
        raise ValueError("window must be at least 1")
    cps = dict(checkpoints or {})
    passes = trace["passes"]
    first_exp = trace["first_pass_expansions"]
    first_nets = max(1, trace["first_pass_nets"])

    curve_passes: list[dict[str, Any]] = []
    for idx, p in enumerate(passes):
        p_num = p["pass"]
        row = dict(p)
        if idx >= window:
            prev = passes[idx - window]
            w_exp = p["cum_fine_neg_expansions"] - prev["cum_fine_neg_expansions"]
            prev_best = prev["best_conflict_nets"]
            cur_best = p["best_conflict_nets"]
            if prev_best is not None and cur_best is not None:
                w_cleared = max(0, prev_best - cur_best)
                w_cost = (w_exp / w_cleared) if w_cleared > 0 else None
                w_eff = w_exp / max(1, w_cleared)
                w_p1_mult = (w_eff * first_nets / first_exp) if first_exp > 0 else None
            else:
                w_cleared = None
                w_cost = None
                w_eff = None
                w_p1_mult = None
            row["window_expansions"] = w_exp
            row["window_cleared"] = w_cleared
            row["window_exp_per_cleared"] = w_cost
            row["window_effective_exp_per_cleared"] = w_eff
            row["window_pass1_mult"] = w_p1_mult
        else:
            row["window_expansions"] = None
            row["window_cleared"] = None
            row["window_exp_per_cleared"] = None
            row["window_effective_exp_per_cleared"] = None
            row["window_pass1_mult"] = None

        cp = cps.get(p_num)
        if cp is not None:
            row["checkpoint"] = {
                "routed_kicad": cp["routed_kicad"],
                "routed_router": cp["routed_router"],
                "total_expansions": cp["total_expansions"],
                "neg_expansions": cp["neg_expansions"],
                "post_neg_expansions": cp["post_neg_expansions"],
                "vias": cp["vias"],
                "new_violations": cp["new_violations"],
            }
        curve_passes.append(row)

    # Sort KiCad-scored checkpoints and compute consecutive marginal intervals + baseline deltas.
    sorted_caps = sorted(cps)
    base_cap = trace["total_passes"]
    base_cp = cps.get(base_cap)
    if base_cp is None and trace["routed_kicad"] is not None:
        base_cp = {
            "board": trace["board"],
            "pass_cap": base_cap,
            "passes_run": base_cap,
            "connections": trace["connections"],
            "routed_kicad": trace["routed_kicad"],
            "routed_router": trace["routed_router"],
            "total_expansions": trace["total_expansions"],
            "neg_expansions": trace["neg_expansions"],
            "post_neg_expansions": trace["post_neg_expansions"],
            "vias": trace["vias"],
            "new_violations": trace["new_violations"],
            "best_conflict_nets": passes[-1]["best_conflict_nets"] if passes else 0,
        }

    checkpoint_rows: list[dict[str, Any]] = []
    intervals: list[dict[str, Any]] = []
    for i, cap in enumerate(sorted_caps):
        cp = cps[cap]
        entry = dict(cp)
        if base_cp is not None and cp["routed_kicad"] is not None and base_cp["routed_kicad"] is not None:
            exp_saved = base_cp["total_expansions"] - cp["total_expansions"]
            neg_saved = base_cp["neg_expansions"] - cp["neg_expansions"]
            conn_traded = base_cp["routed_kicad"] - cp["routed_kicad"]
            entry["expansions_saved"] = exp_saved
            entry["expansions_saved_pct"] = (
                100.0 * exp_saved / base_cp["total_expansions"] if base_cp["total_expansions"] else 0.0
            )
            entry["neg_expansions_saved"] = neg_saved
            entry["connections_traded"] = conn_traded
            entry["exp_per_traded_connection"] = (exp_saved / conn_traded) if conn_traded > 0 else None
            entry["vias_delta"] = (
                cp["vias"] - base_cp["vias"]
                if cp.get("vias") is not None and base_cp.get("vias") is not None
                else None
            )
        checkpoint_rows.append(entry)

        if i > 0:
            prev_cp = cps[sorted_caps[i - 1]]
            d_routed = (
                cp["routed_kicad"] - prev_cp["routed_kicad"]
                if cp["routed_kicad"] is not None and prev_cp["routed_kicad"] is not None
                else None
            )
            d_router = (
                cp["routed_router"] - prev_cp["routed_router"]
                if cp["routed_router"] is not None and prev_cp["routed_router"] is not None
                else None
            )
            d_neg = cp["neg_expansions"] - prev_cp["neg_expansions"]
            d_tot = cp["total_expansions"] - prev_cp["total_expansions"]
            d_conf = (
                prev_cp["best_conflict_nets"] - cp["best_conflict_nets"]
                if prev_cp.get("best_conflict_nets") is not None and cp.get("best_conflict_nets") is not None
                else None
            )
            d_vias = (
                cp["vias"] - prev_cp["vias"]
                if cp.get("vias") is not None and prev_cp.get("vias") is not None
                else None
            )
            intervals.append(
                {
                    "from_pass": sorted_caps[i - 1],
                    "to_pass": cap,
                    "delta_routed_kicad": d_routed,
                    "delta_routed_router": d_router,
                    "delta_best_conflicts_cleared": d_conf,
                    "delta_neg_expansions": d_neg,
                    "delta_total_expansions": d_tot,
                    "delta_vias": d_vias,
                    "neg_exp_per_connection": (d_neg / d_routed) if d_routed and d_routed > 0 else None,
                    "total_exp_per_connection": (d_tot / d_routed) if d_routed and d_routed > 0 else None,
                }
            )

    return {
        "board": trace["board"],
        "window": window,
        "baseline_passes": base_cap,
        "connections": trace["connections"],
        "baseline_routed_kicad": trace["routed_kicad"],
        "baseline_routed_router": trace["routed_router"],
        "baseline_total_expansions": trace["total_expansions"],
        "baseline_neg_expansions": trace["neg_expansions"],
        "baseline_vias": trace["vias"],
        "baseline_new_violations": trace["new_violations"],
        "pass1_exp_per_net": trace["pass1_exp_per_net"],
        "passes": curve_passes,
        "checkpoints": checkpoint_rows,
        "checkpoint_intervals": intervals,
    }


def simulate_stop_rule(trace: dict[str, Any], rule: StopRule) -> dict[str, Any]:
    """Simulate a pure stop rule on a board's pass-by-pass negotiation trace.

    Because a stop rule does not change any pass before it fires, passes 1..K are identical to
    the baseline trace. The simulator returns the exact pass ``stop_pass`` at which negotiation
    terminates and the deterministic reason.
    """
    passes = trace["passes"]
    board = trace["board"]
    base_passes = len(passes)
    base_neg_exp = trace["neg_expansions"]
    base_fine_neg_exp = trace["fine_neg_expansions"]

    if not passes:
        return {
            "board": board,
            "rule": rule.name,
            "baseline_passes": 0,
            "stop_pass": 0,
            "triggered": False,
            "reason": "empty",
            "window_exp_at_stop": 0,
            "window_cleared_at_stop": 0,
            "effective_exp_per_cleared_at_stop": None,
            "neg_expansions_at_stop": 0,
            "neg_expansions_saved": 0,
            "fine_neg_expansions_at_stop": 0,
            "fine_neg_expansions_saved": 0,
        }

    first_exp = trace["first_pass_expansions"]
    first_nets = max(1, trace["first_pass_nets"])

    best_conf: int | None = None
    since_best = 0
    drop_best: int | None = None
    drop_since_best = 0

    stop_idx = base_passes - 1
    reason = "baseline_end"
    win_exp_stop = 0
    win_cleared_stop = 0
    eff_cost_stop: float | None = None

    for idx, p in enumerate(passes):
        p_num = p["pass"]
        conf = p["conflict_nets"]

        if conf is not None:
            if best_conf is None:
                best_conf = conf
                since_best = 0
            elif conf < best_conf:
                best_conf = conf
                since_best = 0
            else:
                since_best += 1

            if drop_best is None:
                drop_best = conf
                drop_since_best = 0
            elif drop_best - conf >= rule.min_drop:
                drop_best = conf
                drop_since_best = 0
            else:
                drop_since_best += 1

        if conf == 0:
            stop_idx = idx
            reason = "converged"
            break

        if rule.stall_iterations > 0 and conf is not None and since_best >= rule.stall_iterations:
            stop_idx = idx
            reason = "baseline_stall"
            break

        if rule.kind == "max_passes":
            if p_num >= rule.max_passes:
                stop_idx = idx
                reason = "max_passes" if p_num < base_passes else "baseline_end"
                break
        elif rule.kind == "window_exp_per_cleared":
            w = rule.window
            if (
                rule.max_exp_per_cleared > 0
                and w > 0
                and p_num >= rule.min_pass
                and idx >= w
                and conf is not None
            ):
                prev = passes[idx - w]
                prev_best = prev["best_conflict_nets"]
                cur_best = p["best_conflict_nets"]
                if prev_best is not None and cur_best is not None:
                    w_exp = p["cum_fine_neg_expansions"] - prev["cum_fine_neg_expansions"]
                    w_cleared = max(0, prev_best - cur_best)
                    denom = max(1, w_cleared)
                    if w_exp >= rule.min_window_exp and w_exp > rule.max_exp_per_cleared * denom:
                        stop_idx = idx
                        reason = "marginal_yield"
                        win_exp_stop = w_exp
                        win_cleared_stop = w_cleared
                        eff_cost_stop = w_exp / denom
                        break
        elif rule.kind == "window_pass1_mult":
            w = rule.window
            if (
                rule.pass1_mult > 0
                and w > 0
                and p_num >= rule.min_pass
                and idx >= w
                and conf is not None
                and first_exp > 0
            ):
                prev = passes[idx - w]
                prev_best = prev["best_conflict_nets"]
                cur_best = p["best_conflict_nets"]
                if prev_best is not None and cur_best is not None:
                    w_exp = p["cum_fine_neg_expansions"] - prev["cum_fine_neg_expansions"]
                    w_cleared = max(0, prev_best - cur_best)
                    denom = max(1, w_cleared)
                    if w_exp >= rule.min_window_exp and (w_exp * first_nets) > (rule.pass1_mult * first_exp * denom):
                        stop_idx = idx
                        reason = "marginal_yield_norm"
                        win_exp_stop = w_exp
                        win_cleared_stop = w_cleared
                        eff_cost_stop = w_exp / denom
                        break
        elif rule.kind == "stall_min_drop":
            w = rule.window
            if p_num >= rule.min_pass and idx >= w and conf is not None:
                prev = passes[idx - w]
                w_exp = p["cum_fine_neg_expansions"] - prev["cum_fine_neg_expansions"]
                if w_exp >= rule.min_window_exp and drop_since_best >= rule.stall_iterations:
                    stop_idx = idx
                    reason = "stall_min_drop"
                    win_exp_stop = w_exp
                    prev_best = prev["best_conflict_nets"]
                    cur_best = p["best_conflict_nets"]
                    win_cleared_stop = max(0, prev_best - cur_best) if (prev_best is not None and cur_best is not None) else 0
                    eff_cost_stop = w_exp / max(1, win_cleared_stop)
                    break
        else:
            raise ValueError(f"unknown stop-rule kind: {rule.kind}")

        if p_num >= rule.max_passes:
            stop_idx = idx
            reason = "max_passes" if p_num < base_passes else "baseline_end"
            break

    stop_pass = passes[stop_idx]["pass"]
    neg_at_stop = passes[stop_idx]["cum_neg_expansions"]
    fine_neg_at_stop = passes[stop_idx]["cum_fine_neg_expansions"]
    triggered = stop_pass < base_passes

    return {
        "board": board,
        "rule": rule.name,
        "baseline_passes": base_passes,
        "stop_pass": stop_pass,
        "triggered": triggered,
        "reason": reason,
        "window_exp_at_stop": win_exp_stop,
        "window_cleared_at_stop": win_cleared_stop,
        "effective_exp_per_cleared_at_stop": eff_cost_stop,
        "neg_expansions_at_stop": neg_at_stop,
        "neg_expansions_saved": base_neg_exp - neg_at_stop,
        "fine_neg_expansions_at_stop": fine_neg_at_stop,
        "fine_neg_expansions_saved": base_fine_neg_exp - fine_neg_at_stop,
    }


def evaluate_rule(
    traces_by_board: dict[str, dict[str, Any]],
    checkpoints_by_board: dict[str, dict[int, dict[str, Any]]],
    rule: StopRule,
    pc0003_total_exp: int = PC0003_TOTAL_EXPANSIONS,
) -> dict[str, Any]:
    """Evaluate one stop rule across all boards and attach KiCad-verified checkpoint results."""
    per_board: dict[str, dict[str, Any]] = {}
    boards_triggered: list[str] = []
    untouched_boards: list[str] = []
    all_verified = True
    all_drc_clean = True

    base_tot_routed = 0
    base_tot_conns = 0
    base_tot_exp = 0
    base_tot_vias = 0

    cand_tot_routed = 0
    cand_tot_exp = 0
    cand_tot_vias = 0
    cand_tot_viols = 0
    has_kicad_totals = True

    for board, trace in traces_by_board.items():
        sim = simulate_stop_rule(trace, rule)
        b_routed = trace["routed_kicad"]
        b_conns = trace["connections"]
        b_exp = trace["total_expansions"]
        b_vias = trace["vias"]
        b_viols = trace["new_violations"]

        if b_routed is None or b_conns is None or b_vias is None or b_viols is None:
            has_kicad_totals = False
        else:
            base_tot_routed += b_routed
            base_tot_conns += b_conns
            base_tot_exp += b_exp
            base_tot_vias += b_vias

        if not sim["triggered"]:
            untouched_boards.append(board)
            b_entry = {
                **sim,
                "untouched": True,
                "verified_checkpoint": (
                    b_routed is not None
                    and b_conns is not None
                    and b_vias is not None
                    and b_viols is not None
                ),
                "connections": b_conns,
                "routed_kicad": b_routed,
                "baseline_routed_kicad": b_routed,
                "connections_traded": 0,
                "total_expansions": b_exp,
                "post_neg_expansions": trace["post_neg_expansions"],
                "post_phases": dict(trace.get("post_phases") or {}),
                "baseline_total_expansions": b_exp,
                "expansions_saved": 0,
                "expansions_saved_pct": 0.0,
                "exp_per_traded_connection": None,
                "vias": b_vias,
                "vias_delta": 0 if b_vias is not None else None,
                "new_violations": b_viols,
            }
            if has_kicad_totals:
                cand_tot_routed += b_routed
                cand_tot_exp += b_exp
                cand_tot_vias += b_vias
                cand_tot_viols += b_viols
                if b_viols > 0:
                    all_drc_clean = False
        else:
            boards_triggered.append(board)
            cp = (checkpoints_by_board.get(board) or {}).get(sim["stop_pass"])
            if (
                cp is not None
                and cp.get("routed_kicad") is not None
                and cp.get("total_expansions") is not None
                and cp.get("vias") is not None
                and cp.get("new_violations") is not None
            ):
                c_routed = cp["routed_kicad"]
                c_exp = cp["total_expansions"]
                c_vias = cp["vias"]
                c_viols = cp["new_violations"]
                exp_saved = b_exp - c_exp
                conn_traded = (b_routed - c_routed) if b_routed is not None else None
                b_entry = {
                    **sim,
                    "untouched": False,
                    "verified_checkpoint": True,
                    "connections": b_conns,
                    "routed_kicad": c_routed,
                    "baseline_routed_kicad": b_routed,
                    "connections_traded": conn_traded,
                    "total_expansions": c_exp,
                    "post_neg_expansions": cp.get("post_neg_expansions"),
                    "post_phases": dict(cp.get("post_phases") or {}),
                    "baseline_total_expansions": b_exp,
                    "expansions_saved": exp_saved,
                    "expansions_saved_pct": (100.0 * exp_saved / b_exp) if b_exp else 0.0,
                    "exp_per_traded_connection": (
                        exp_saved / conn_traded if conn_traded is not None and conn_traded > 0 else None
                    ),
                    "vias": c_vias,
                    "vias_delta": (c_vias - b_vias) if (c_vias is not None and b_vias is not None) else None,
                    "new_violations": c_viols,
                }
                if has_kicad_totals:
                    cand_tot_routed += c_routed
                    cand_tot_exp += c_exp
                    cand_tot_vias += c_vias
                    cand_tot_viols += c_viols
                    if c_viols > 0:
                        all_drc_clean = False
            else:
                all_verified = False
                all_drc_clean = False
                b_entry = {
                    **sim,
                    "untouched": False,
                    "verified_checkpoint": False,
                    "connections": b_conns,
                    "routed_kicad": None,
                    "baseline_routed_kicad": b_routed,
                    "connections_traded": None,
                    "total_expansions": None,
                    "baseline_total_expansions": b_exp,
                    "expansions_saved": None,
                    "expansions_saved_pct": None,
                    "exp_per_traded_connection": None,
                    "vias": None,
                    "vias_delta": None,
                    "new_violations": None,
                }
        per_board[board] = b_entry

    summary: dict[str, Any] = {
        "rule": rule.to_dict(),
        "boards_triggered": boards_triggered,
        "untouched_boards": untouched_boards,
        "all_verified": all_verified and has_kicad_totals,
        "all_drc_clean": all_drc_clean and all_verified and has_kicad_totals,
        "per_board": per_board,
    }
    if all_verified and has_kicad_totals:
        exp_saved_all = base_tot_exp - cand_tot_exp
        conn_traded_all = base_tot_routed - cand_tot_routed
        summary["totals"] = {
            "routed_kicad": cand_tot_routed,
            "baseline_routed_kicad": base_tot_routed,
            "connections": base_tot_conns,
            "connections_traded": conn_traded_all,
            "total_expansions": cand_tot_exp,
            "baseline_total_expansions": base_tot_exp,
            "expansions_saved": exp_saved_all,
            "expansions_saved_pct": (100.0 * exp_saved_all / base_tot_exp) if base_tot_exp else 0.0,
            "exp_per_traded_connection": (exp_saved_all / conn_traded_all) if conn_traded_all > 0 else None,
            "vs_pc0003_pct": (100.0 * (cand_tot_exp - pc0003_total_exp) / pc0003_total_exp) if pc0003_total_exp else None,
            "within_decision32_25pct": cand_tot_exp <= int(round(pc0003_total_exp * 1.25)),
            "vias": cand_tot_vias,
            "vias_delta": cand_tot_vias - base_tot_vias,
            "new_violations": cand_tot_viols,
        }
    else:
        summary["totals"] = None
    return summary


def select_decision32_menu(evaluations: list[dict[str, Any]]) -> list[dict[str, Any]]:
    """Collapse evaluated rules onto distinct verified operating points for Lee's pricing menu.

    Two rules that produce identical ``(board -> stop_pass)`` vectors across every board have
    identical routing outputs; keeping the cleanest representative (preferring
    ``window_exp_per_cleared``, then ``window_pass1_mult``, then ``stall_min_drop``, then
    ``max_passes``) yields a concise menu ordered from most expansions saved to baseline.
    """
    kind_rank = {
        "window_exp_per_cleared": 0,
        "window_pass1_mult": 1,
        "stall_min_drop": 2,
        "max_passes": 3,
    }
    by_sig: dict[tuple[tuple[str, int], ...], list[dict[str, Any]]] = {}
    for ev in evaluations:
        if not ev.get("all_verified") or ev.get("totals") is None:
            continue
        sig = tuple((b, ev["per_board"][b]["stop_pass"]) for b in sorted(ev["per_board"]))
        by_sig.setdefault(sig, []).append(ev)

    menu: list[dict[str, Any]] = []
    for sig, group in by_sig.items():
        group.sort(
            key=lambda e: (
                0 if not e["boards_triggered"] and e["rule"]["name"].startswith("baseline") else 1,
                kind_rank.get(e["rule"]["kind"], 99),
                abs(e["rule"]["window"] - 4),
                e["rule"]["window"],
                e["rule"]["max_exp_per_cleared"],
                e["rule"]["pass1_mult"],
                e["rule"]["name"],
            )
        )
        rep = dict(group[0])
        rep["equivalent_rules"] = [g["rule"]["name"] for g in group]
        menu.append(rep)

    menu.sort(key=lambda e: (e["totals"]["total_expansions"], -e["totals"]["routed_kicad"]))
    return menu


def _fmt_m(n: int | float | None) -> str:
    if n is None:
        return "-"
    return f"{n / 1_000_000:.2f}M"


def _fmt_signed_m(n: int | float | None) -> str:
    if n is None:
        return "-"
    if n == 0:
        return "0.00M"
    return f"{n / 1_000_000:+.2f}M"


def format_curve_markdown(curve: dict[str, Any]) -> str:
    """Format one board's pass-by-pass negotiation curve and checkpoint table as Markdown."""
    w = curve["window"]
    lines = [
        f"### {curve['board']} (pass-by-pass, trailing window W={w})",
        "",
        "| pass | nets | expansions | cum neg exp | conflicts | best | Δbest | w_exp | w_clr | eff exp/clr | KiCad routed | total exp | vias | new DRC |",
        "|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|",
    ]
    for r in curve["passes"]:
        cp = r.get("checkpoint")
        routed = f"{cp['routed_kicad']}/{curve['connections']}" if cp and cp["routed_kicad"] is not None else ""
        tot_exp = _fmt_m(cp["total_expansions"]) if cp else ""
        vias = str(cp["vias"]) if cp and cp["vias"] is not None else ""
        drc = str(cp["new_violations"]) if cp and cp["new_violations"] is not None else ""
        w_clr = str(r["window_cleared"]) if r["window_cleared"] is not None else "-"
        lines.append(
            f"| {r['pass']} | {r['nets_routed']} | {_fmt_m(r['expansions'])} | {_fmt_m(r['cum_neg_expansions'])} | "
            f"{r['conflict_nets'] if r['conflict_nets'] is not None else '-'} | "
            f"{r['best_conflict_nets'] if r['best_conflict_nets'] is not None else '-'} | "
            f"{r['delta_best_conflicts']} | {_fmt_m(r['window_expansions'])} | {w_clr} | "
            f"{_fmt_m(r['window_effective_exp_per_cleared'])} | {routed} | {tot_exp} | {vias} | {drc} |"
        )

    if curve["checkpoints"]:
        lines += [
            "",
            f"#### {curve['board']}: KiCad-scored pass-cap checkpoints",
            "",
            "| cap K | passes | KiCad routed | Δrouted vs base | total exp | saved vs base | exp / traded conn | vias (Δ) | new DRC |",
            "|---:|---:|---:|---:|---:|---:|---:|---:|---:|",
        ]
        for cp in curve["checkpoints"]:
            traded = cp.get("connections_traded")
            d_routed = f"{-traded:+d}" if traded is not None else "-"
            saved = cp.get("expansions_saved")
            saved_pct = cp.get("expansions_saved_pct")
            saved_cell = f"{_fmt_m(saved)} ({saved_pct:.1f}%)" if saved is not None else "-"
            v_delta = cp.get("vias_delta")
            v_cell = f"{cp['vias']} ({v_delta:+d})" if cp.get("vias") is not None and v_delta is not None else str(cp.get("vias", "-"))
            lines.append(
                f"| {cp['pass_cap']} | {cp['passes_run']} | {cp['routed_kicad']}/{cp['connections']} | {d_routed} | "
                f"{_fmt_m(cp['total_expansions'])} | {saved_cell} | {_fmt_m(cp.get('exp_per_traded_connection'))} | "
                f"{v_cell} | {cp['new_violations']} |"
            )

    if curve["checkpoint_intervals"]:
        lines += [
            "",
            f"#### {curve['board']}: Marginal yield between consecutive checkpoints",
            "",
            "| interval | Δrouted (KiCad) | Δbest conflicts | Δneg exp | Δtotal exp | total exp / conn | Δvias |",
            "|---|---:|---:|---:|---:|---:|---:|",
        ]
        for iv in curve["checkpoint_intervals"]:
            d_r = iv["delta_routed_kicad"]
            d_r_s = f"{d_r:+d}" if d_r is not None else "-"
            d_c = iv["delta_best_conflicts_cleared"]
            d_c_s = f"{d_c:+d}" if d_c is not None else "-"
            d_v = iv["delta_vias"]
            d_v_s = f"{d_v:+d}" if d_v is not None else "-"
            lines.append(
                f"| {iv['from_pass']} → {iv['to_pass']} | {d_r_s} | {d_c_s} | "
                f"{_fmt_m(iv['delta_neg_expansions'])} | {_fmt_m(iv['delta_total_expansions'])} | "
                f"{_fmt_m(iv['total_exp_per_connection'])} | {d_v_s} |"
            )
    return "\n".join(lines)


def format_menu_markdown(menu: list[dict[str, Any]]) -> str:
    """Format the decision-32 stop-rule pricing menu as Markdown."""
    lines = [
        "| rule | triggered boards (stop pass) | video routed (Δ) | video total exp (Δ) | coldfire routed (Δ) | all 8 routed | all 8 exp (vs pc/0003) | exp / traded conn | Δvias | untouched | new DRC |",
        "|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|",
    ]
    for ev in menu:
        pb = ev["per_board"]
        tot = ev["totals"]
        trig = ", ".join(f"{b}@{pb[b]['stop_pass']}" for b in ev["boards_triggered"]) or "none (baseline)"
        vid = pb.get("video")
        cf = pb.get("kit-dev-coldfire-xilinx_5213")
        if vid:
            v_tr = vid["connections_traded"] or 0
            vid_r = f"{vid['routed_kicad']}/{vid['connections']} ({-v_tr:+d})"
            v_delta_exp = -vid["expansions_saved"] if vid["expansions_saved"] is not None else None
            vid_e = f"{_fmt_m(vid['total_expansions'])} ({_fmt_signed_m(v_delta_exp)})"
        else:
            vid_r, vid_e = "-", "-"
        if cf:
            c_tr = cf["connections_traded"] or 0
            cf_r = f"{cf['routed_kicad']}/{cf['connections']} ({-c_tr:+d})"
        else:
            cf_r = "-"
        vs_p3 = f"{tot['vs_pc0003_pct']:+.1f}%" if tot["vs_pc0003_pct"] is not None else "-"
        cap_flag = " <=25%" if tot["within_decision32_25pct"] else " >25%"
        lines.append(
            f"| `{ev['rule']['name']}` | {trig} | {vid_r} | {vid_e} | {cf_r} | "
            f"{tot['routed_kicad']}/{tot['connections']} | {_fmt_m(tot['total_expansions'])} ({vs_p3}{cap_flag}) | "
            f"{_fmt_m(tot['exp_per_traded_connection'])} | {tot['vias_delta']:+d} | "
            f"{len(ev['untouched_boards'])}/{len(pb)} | {tot['new_violations']} |"
        )
    return "\n".join(lines)


def _load_json(path: str) -> Any:
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def _load_checkpoints(paths: list[str]) -> dict[str, dict[int, dict[str, Any]]]:
    out: dict[str, dict[int, dict[str, Any]]] = {}
    for path in paths:
        data = _load_json(path)
        rows = data if isinstance(data, list) else data.get("checkpoints") or [data]
        for row in rows:
            if not isinstance(row, dict):
                continue
            if "router" in row:
                cap = row.get("pass_cap")
                cp = extract_checkpoint_summary(row, pass_cap=cap)
            elif "pass_cap" in row and "board" in row:
                cp = dict(row)
            else:
                continue
            out.setdefault(cp["board"], {})[int(cp["pass_cap"])] = cp
    return out


def _load_rules(path: str | None) -> list[StopRule]:
    if not path:
        return default_candidate_rules()
    raw = _load_json(path)
    items = raw if isinstance(raw, list) else raw.get("rules") or []
    return [StopRule(**item) for item in items]


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--bench", help="baseline tools/bench.py JSON covering all boards")
    ap.add_argument("--reports", nargs="*", default=[], help="hyperroute --report JSON files")
    ap.add_argument("--checkpoints", nargs="*", default=[], help="KiCad-scored checkpoint bench JSON files")
    ap.add_argument("--window", type=int, default=4, help="trailing pass window W for marginal-yield curve (default 4)")
    ap.add_argument("--rules", help="optional JSON list of StopRule definitions")
    ap.add_argument("--json", dest="json_out", help="write full machine-readable analysis JSON")
    ap.add_argument("--md", dest="md_out", help="write Markdown report to this file")
    args = ap.parse_args(argv)

    if args.window < 1:
        ap.error("--window must be at least 1")
    if not args.bench and not args.reports:
        ap.error("pass --bench and/or --reports")

    traces_by_board: dict[str, dict[str, Any]] = {}
    checkpoints_by_board = _load_checkpoints(args.checkpoints)

    if args.bench:
        rows = _load_json(args.bench)
        if not isinstance(rows, list):
            ap.error("--bench must be a JSON list of bench rows")
        for row in rows:
            tr = extract_pass_trace(row)
            traces_by_board[tr["board"]] = tr
            # Baseline itself is also a verified KiCad checkpoint at its final pass count.
            cp = extract_checkpoint_summary(row, pass_cap=tr["total_passes"])
            checkpoints_by_board.setdefault(tr["board"], {}).setdefault(cp["pass_cap"], cp)

    for rep_path in args.reports:
        tr = extract_pass_trace(_load_json(rep_path))
        traces_by_board[tr["board"]] = tr

    curves = {
        board: build_yield_curve(tr, checkpoints_by_board.get(board), window=args.window)
        for board, tr in traces_by_board.items()
    }
    rules = _load_rules(args.rules)
    evaluations = [evaluate_rule(traces_by_board, checkpoints_by_board, r) for r in rules]
    menu = select_decision32_menu(evaluations)

    result = {
        "window": args.window,
        "pc0003_total_expansions": PC0003_TOTAL_EXPANSIONS,
        "decision32_expansion_cap": DECISION32_EXPANSION_CAP,
        "curves": curves,
        "evaluations": evaluations,
        "menu": menu,
    }

    md_parts = []
    if menu:
        md_parts += ["## Decision-32 Stop-Rule Pricing Menu", "", format_menu_markdown(menu), ""]
    for board, curve in curves.items():
        md_parts += [format_curve_markdown(curve), ""]
    md_text = "\n".join(md_parts).rstrip() + "\n"

    if args.json_out:
        with open(args.json_out, "w", encoding="utf-8") as f:
            json.dump(result, f, indent=2)
            f.write("\n")
    if args.md_out:
        with open(args.md_out, "w", encoding="utf-8") as f:
            f.write(md_text)
    else:
        print(md_text, end="")
    return 0


if __name__ == "__main__":
    sys.exit(main())
