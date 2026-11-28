#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Reproduce the saved-evidence scheduling evaluations and sensitivity tables for plan item 12.

Reads only committed artifacts in the repository (no router runs):
  - bench/profiles/2026-11-22_video-single-thread/video_prof.json
  - bench/profiles/2026-11-22_video-single-thread/video_prof_run.json
  - bench/sweeps/2026-11-23_item12-conflict-coloring-design/video-coloring-witness.json
  - bench/history/pc/0003..0006

Methodological notes (kept explicit in both stdout and JSON):
  - List-scheduling makespan (`makespan`) models an idealized global least-loaded dispatcher
    over fixed saved per-net costs; it is a feasible-schedule proxy for the specific schedule
    evaluated, not an exact simulation of WorkerPool (which deals Spread + steals) and not a
    proven universal upper bound.
  - A graph critical-path bound (`dag_makespan(..., workers=0)`) applies ONLY to the specific
    fixed dependency DAG that supplies it (e.g., exact keep-if-unchanged or route-box DAG).
  - Greedy DSATUR on `route_old` 2D bounding boxes produces one valid proper coloring (an upper
    bound on chromatic number `chi`, NOT a minimum coloring or universal ceiling across proper
    colorings). `video-coloring-witness.json` exhibits a verified proper coloring of the same
    164,140 `route_old` 2D-box overlap edges with ∞-worker span 316,604,996 (1.613069x vs
    greedy DSATUR's 330,523,729 / 1.545141x).
  - For `K`-class sweeps, three dispatch orders are reported separately:
      1. `8w_todo_inorder`: canonical `todo` order (ascending HPWL) preserved inside each bucket.
      2. `8w_lagged_lpt`: descending previous-pass expansions (`prev_net_exp_`, fallback window
         box area on pass 1 — a proxy for the runtime's `pads * round(hpwl)` fallback).
      3. `8w_oracle_lpt`: descending realized current-pass cost (optimistic oracle reference).
  - Serial fractions `s = 3%` and `s = 5%` are illustrative Amdahl sensitivity parameters, NOT
    measured irreducible negotiation-only CPU fractions (`video_prof_run.json`'s stamp and
    conflict timers are whole-run totals across all phases).

Usage:
  python bench/sweeps/2026-11-23_item12-conflict-coloring-design/analyze.py
  python bench/sweeps/2026-11-23_item12-conflict-coloring-design/analyze.py --json out.json
"""
import argparse
import collections
import heapq
import json
import math
import os


HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))


def box_valid(b):
    return b is not None and b[2] >= b[0] and b[3] >= b[1]


def box_overlap(a, b):
    if not box_valid(a) or not box_valid(b):
        return False
    return not (a[2] < b[0] or a[0] > b[2] or a[3] < b[1] or a[1] > b[3])


def box_union(a, b):
    if not box_valid(a):
        return b
    if not box_valid(b):
        return a
    return (min(a[0], b[0]), min(a[1], b[1]), max(a[2], b[2]), max(a[3], b[3]))


def box_area(b):
    return (b[2] - b[0] + 1) * (b[3] - b[1] + 1) if box_valid(b) else 0


def box_inter(a, b):
    if not box_overlap(a, b):
        return 0
    return (min(a[2], b[2]) - max(a[0], b[0]) + 1) * (min(a[3], b[3]) - max(a[1], b[1]) + 1)


def box_iou(a, b):
    inter = box_inter(a, b)
    if inter == 0:
        return 0.0
    return inter / (box_area(a) + box_area(b) - inter)


def makespan(xs, workers, lpt=False):
    """Feasible list-scheduling makespan on `workers` identical workers (0 = infinite)."""
    if not xs:
        return 0
    if lpt:
        xs = sorted(xs, reverse=True)
    if workers <= 0 or len(xs) <= workers:
        return max(xs)
    loads = [0] * workers
    heapq.heapify(loads)
    for c in xs:
        heapq.heappush(loads, heapq.heappop(loads) + c)
    return max(loads)


def dag_makespan(costs, deps, workers):
    """Critical-path list-scheduling makespan for a fixed task DAG (0 = infinite workers)."""
    n = len(costs)
    if n == 0:
        return 0
    if workers <= 0:
        fin = [0] * n
        for i in range(n):
            fin[i] = max((fin[p] for p in deps[i]), default=0) + costs[i]
        return max(fin)
    children = [[] for _ in range(n)]
    indeg = [len(deps[i]) for i in range(n)]
    for i in range(n):
        for p in deps[i]:
            children[p].append(i)
    blevel = [0] * n
    for i in range(n - 1, -1, -1):
        blevel[i] = costs[i] + max((blevel[c] for c in children[i]), default=0)
    ready = []
    for i in range(n):
        if indeg[i] == 0:
            heapq.heappush(ready, (-blevel[i], i))
    running = []
    now = 0
    done = 0
    while done < n:
        while ready and len(running) < workers:
            _, u = heapq.heappop(ready)
            heapq.heappush(running, (now + costs[u], u))
        if not running:
            break
        now, u = heapq.heappop(running)
        done += 1
        while running and running[0][0] == now:
            _, u2 = heapq.heappop(running)
            done += 1
            for c in children[u2]:
                indeg[c] -= 1
                if indeg[c] == 0:
                    heapq.heappush(ready, (-blevel[c], c))
        for c in children[u]:
            indeg[c] -= 1
            if indeg[c] == 0:
                heapq.heappush(ready, (-blevel[c], c))
    return now


def ternary_partition_makespan(indices, boxes, costs, workers, axis=0, min_leaf=8):
    """ParaDRo-style Ternary Partition Tree makespan on fixed route boxes."""
    if not indices:
        return 0
    if len(indices) <= min_leaf or workers == 1:
        return sum(costs[i] for i in indices)
    mids = sorted((boxes[i][axis] + boxes[i][axis + 2]) * 0.5 for i in indices)
    cut = mids[len(mids) // 2]
    left, right, cross = [], [], []
    for i in indices:
        b = boxes[i]
        if b[axis + 2] < cut:
            left.append(i)
        elif b[axis] > cut:
            right.append(i)
        else:
            cross.append(i)
    if not left or not right:
        other = 1 - axis
        mids2 = sorted((boxes[i][other] + boxes[i][other + 2]) * 0.5 for i in indices)
        cut2 = mids2[len(mids2) // 2]
        left, right, cross = [], [], []
        for i in indices:
            b = boxes[i]
            if b[other + 2] < cut2:
                left.append(i)
            elif b[other] > cut2:
                right.append(i)
            else:
                cross.append(i)
        if not left or not right:
            return sum(costs[i] for i in indices)
        axis = other
    w_left = max(1, workers // 2) if workers > 0 else 0
    w_right = max(1, workers - w_left) if workers > 0 else 0
    t_left = ternary_partition_makespan(left, boxes, costs, w_left, 1 - axis, min_leaf)
    t_right = ternary_partition_makespan(right, boxes, costs, w_right, 1 - axis, min_leaf)
    t_cross = sum(costs[i] for i in cross)
    return max(t_left, t_right) + t_cross


def load_json(relpath):
    with open(os.path.join(ROOT, relpath), encoding="utf-8") as f:
        return json.load(f)


def analyze():
    vp = load_json("bench/profiles/2026-11-22_video-single-thread/video_prof.json")
    vpr = load_json("bench/profiles/2026-11-22_video-single-thread/video_prof_run.json")
    neg = [p for p in vp["phases"] if p["phase"].startswith("negotiate ")]
    neg_exp = sum(p["expansions"] for p in neg)
    tot_exp = vp["expansions"]
    neg_tasks = sum(len(p["nets"]) for p in neg)
    neg_batches = sum(p["batches"] for p in neg)

    # 1. PC benchmark records
    pc_records = []
    for fn in (
        "bench/history/pc/0003_2026-11-22_pr-66-plan-item-10_f2f00cc.json",
        "bench/history/pc/0005_2026-11-23_pr-82-binary-std-max-in-hot-loops_01a1f88.json",
        "bench/history/pc/0006_2026-11-23_pr-79-plan-item-36-pads-off-the-board-not-counted_8873c92.json",
    ):
        d = load_json(fn)
        for r in d["routers"]["hyperroute"]:
            if r["board"] in ("video", "kit-dev-coldfire-xilinx_5213"):
                rn = [ph for ph in r.get("phases", []) if ph["phase"].startswith("negotiate ")]
                ns = sum(ph["seconds"] for ph in rn)
                ne = sum(ph["expansions"] for ph in rn)
                wk = r.get("work", {})
                pc_records.append({
                    "record": os.path.basename(fn)[:4],
                    "board": r["board"],
                    "router_s": round(r["router_seconds"], 2),
                    "neg_s": round(ns, 2),
                    "neg_s_pct": round(100.0 * ns / r["router_seconds"], 1),
                    "exp": r["expansions"],
                    "neg_exp": ne,
                    "neg_exp_pct": round(100.0 * ne / r["expansions"], 1),
                    "passes": len(rn),
                    "whole_run_stamp_s": round(wk.get("stamp_seconds", 0.0), 2),
                    "whole_run_conf_s": round(wk.get("conflict_seconds", 0.0), 2),
                })

    # 2. Fixed-profile scheduling ceilings for serial-equivalent / box-based models
    cur_span8 = cur_span_inf = 0
    first_at_once_span8 = first_at_once_span_inf = 0
    exact_dag_span8 = exact_dag_span_inf = 0
    rbox_dag_span8 = rbox_dag_span_inf = 0
    tpt_span8 = tpt_span_inf = 0
    dsatur_rbox_span8 = dsatur_rbox_span_inf = 0
    dsatur_rbox_batches = 0
    dsatur_rbox_per_pass = []

    for pi, p in enumerate(neg):
        ci = {c: i for i, c in enumerate(p["net_columns"])}
        rows = sorted(p["nets"], key=lambda x: x[ci["order"]])
        costs = [x[ci["expansions"]] + x[ci["solo_expansions"]] for x in rows]
        n = len(rows)

        by_b = collections.defaultdict(list)
        for x in rows:
            by_b[x[ci["batch"]]].append(x[ci["expansions"]] + x[ci["solo_expansions"]])
        c8 = sum(makespan(g, 8, False) for g in by_b.values())
        cinf = sum(max(g) for g in by_b.values())
        cur_span8 += c8
        cur_span_inf += cinf

        if pi == 0:
            s8_free = makespan(costs, 8, True)
            sinf_free = max(costs)
            first_at_once_span8 += s8_free
            first_at_once_span_inf += sinf_free
            exact_dag_span8 += s8_free
            exact_dag_span_inf += sinf_free
            rbox_dag_span8 += s8_free
            rbox_dag_span_inf += sinf_free
            tpt_span8 += s8_free
            tpt_span_inf += sinf_free
            dsatur_rbox_span8 += s8_free
            dsatur_rbox_span_inf += sinf_free
            dsatur_rbox_batches += 1
            continue

        first_at_once_span8 += c8
        first_at_once_span_inf += cinf

        reads = [tuple(x[ci["read"]]) for x in rows]
        rolds = [tuple(x[ci["route_old"]]) for x in rows]
        rnews = [tuple(x[ci["route_new"]]) for x in rows]
        rboxes = [box_union(rolds[i], rnews[i]) for i in range(n)]

        deps_exact = [[] for _ in range(n)]
        deps_rbox = [[] for _ in range(n)]
        for i in range(n):
            ri = reads[i]
            bi = rboxes[i]
            for j in range(i):
                if box_overlap(ri, rboxes[j]):
                    deps_exact[i].append(j)
                if box_overlap(bi, rboxes[j]):
                    deps_rbox[i].append(j)
        exact_dag_span8 += dag_makespan(costs, deps_exact, 8)
        exact_dag_span_inf += dag_makespan(costs, deps_exact, 0)
        rbox_dag_span8 += dag_makespan(costs, deps_rbox, 8)
        rbox_dag_span_inf += dag_makespan(costs, deps_rbox, 0)

        tpt_span8 += ternary_partition_makespan(list(range(n)), rboxes, costs, 8, 0)
        tpt_span_inf += ternary_partition_makespan(list(range(n)), rboxes, costs, 0, 0)

        # Greedy DSATUR proper coloring of route_old 2D bounding-box overlap graph
        # (upper bound on chi; feasible coloring, not optimal coloring or clique witness).
        adj = [set() for _ in range(n)]
        for i in range(n):
            for j in range(i + 1, n):
                if box_overlap(rolds[i], rolds[j]):
                    adj[i].add(j)
                    adj[j].add(i)
        colors = [-1] * n
        sat = [set() for _ in range(n)]
        deg = [len(adj[i]) for i in range(n)]
        for _ in range(n):
            u = max((i for i in range(n) if colors[i] == -1), key=lambda i: (len(sat[i]), deg[i], -i))
            c = 0
            while c in sat[u]:
                c += 1
            colors[u] = c
            for v in adj[u]:
                if colors[v] == -1:
                    sat[v].add(c)
        nc = max(colors) + 1
        dsatur_rbox_batches += nc
        groups = collections.defaultdict(list)
        for i, c in enumerate(colors):
            groups[c].append(costs[i])
        s8 = sum(makespan(g, 8, True) for g in groups.values())
        sinf = sum(max(g) for g in groups.values())
        dsatur_rbox_span8 += s8
        dsatur_rbox_span_inf += sinf
        if pi in (1, 2, 7, 14):
            dsatur_rbox_per_pass.append({
                "phase": p["phase"],
                "nets": n,
                "greedy_dsatur_colors": nc,
                "max_deg": max(deg),
                "feasible_8w_lpt": round(sum(costs) / s8, 2),
            })

    # Verify committed improved proper coloring witness (`video-coloring-witness.json`) against
    # every route_old 2D bounding-box overlap edge across passes 2..15.
    witness_path = os.path.join(HERE, "video-coloring-witness.json")
    witness_res = None
    if os.path.isfile(witness_path):
        with open(witness_path, encoding="utf-8") as wf:
            witness = json.load(wf)
        w_phases = {ph["phase"]: ph["color_by_todo_order"] for ph in witness["phases"]}
        w_edges_checked = 0
        w_violations = 0
        w_span8 = 0
        w_span_inf = 0
        w_batches = 0
        for pi, p in enumerate(neg):
            ci = {c: i for i, c in enumerate(p["net_columns"])}
            rows = sorted(p["nets"], key=lambda x: x[ci["order"]])
            costs = [x[ci["expansions"]] + x[ci["solo_expansions"]] for x in rows]
            cols_w = w_phases[p["phase"]]
            assert len(cols_w) == len(rows), f"witness length mismatch on {p['phase']}"
            if pi > 0:
                rolds = [tuple(x[ci["route_old"]]) for x in rows]
                for i in range(len(rows)):
                    for j in range(i + 1, len(rows)):
                        if box_overlap(rolds[i], rolds[j]):
                            w_edges_checked += 1
                            if cols_w[i] == cols_w[j]:
                                w_violations += 1
            groups = collections.defaultdict(list)
            for i, c in enumerate(cols_w):
                groups[c].append(costs[i])
            w_batches += len(groups)
            w_span8 += sum(makespan(g, 8, True) for g in groups.values())
            w_span_inf += sum(max(g) for g in groups.values())
        assert w_violations == 0, f"coloring witness had {w_violations} edge violations"
        assert w_span_inf == witness["span"], f"witness span {w_span_inf} != {witness['span']}"
        assert neg_exp == witness["work"], f"witness work {neg_exp} != {witness['work']}"
        witness_res = {
            "file": "video-coloring-witness.json",
            "edges_verified": w_edges_checked,
            "violations": w_violations,
            "work": neg_exp,
            "span_8w_lpt": w_span8,
            "span_inf": w_span_inf,
            "batches": w_batches,
            "exp_sp_8w_exact": round(neg_exp / w_span8, 6),
            "exp_sp_inf_exact": round(neg_exp / w_span_inf, 6),
            "dsatur_span_inf": dsatur_rbox_span_inf,
            "dsatur_exp_sp_inf_exact": round(neg_exp / dsatur_rbox_span_inf, 6),
        }

    box_serial_models = [
        {"model": "Current disjoint net_window() batches (actual)", "batches": neg_batches,
         "exp_sp_8w": round(neg_exp / cur_span8, 2), "exp_sp_inf": round(neg_exp / cur_span_inf, 2)},
        {"model": "--first-pass-at-once (PR #75; combined with passes 2..15)", "batches": neg_batches - neg[0]["batches"] + 1,
         "exp_sp_8w": round(neg_exp / first_at_once_span8, 2), "exp_sp_inf": round(neg_exp / first_at_once_span_inf, 2)},
        {"model": "Ternary Partition Tree (ParaDRo on fixed route_old U route_new)", "batches": None,
         "exp_sp_8w": round(neg_exp / tpt_span8, 2), "exp_sp_inf": round(neg_exp / tpt_span_inf, 2)},
        {"model": "Exact keep-if-unchanged DAG (critical path on fixed read/route DAG)", "batches": None,
         "exp_sp_8w": round(neg_exp / exact_dag_span8, 2), "exp_sp_inf": round(neg_exp / exact_dag_span_inf, 2)},
        {"model": "Route-box dependence DAG (critical path on fixed route_old U route_new)", "batches": None,
         "exp_sp_8w": round(neg_exp / rbox_dag_span8, 2), "exp_sp_inf": round(neg_exp / rbox_dag_span_inf, 2)},
        {"model": "Greedy DSATUR proper coloring of route_old 2D boxes (evaluated)", "batches": dsatur_rbox_batches,
         "exp_sp_8w": round(neg_exp / dsatur_rbox_span8, 2), "exp_sp_inf": round(neg_exp / dsatur_rbox_span_inf, 2)},
    ]
    if witness_res is not None:
        box_serial_models.append({
            "model": "Improved proper coloring of route_old 2D boxes (verified witness)",
            "batches": witness_res["batches"],
            "exp_sp_8w": round(neg_exp / witness_res["span_8w_lpt"], 2),
            "exp_sp_inf": round(neg_exp / witness_res["span_inf"], 2),
        })

    # 3. K-class balanced sweep (passes 2..15, pass 1 = 1 batch) comparing:
    #    - canonical todo order inside each bucket (ascending HPWL, NOT descending area!)
    #    - lagged-estimator LPT (previous-pass expansion count, matching runtime)
    #    - oracle current-pass LPT (realized cost, optimistic reference)
    #    plus illustrative Amdahl sensitivity at s = 3% and s = 5% (NOT measured neg serial share).
    k_table = []
    for K in (1, 2, 3, 4, 5, 6, 8, 10, 12, 16):
        sp_todo = 0
        sp_lagged = 0
        sp_oracle = 0
        prev_exp = {}
        for pi, p in enumerate(neg):
            ci = {c: i for i, c in enumerate(p["net_columns"])}
            rows = sorted(p["nets"], key=lambda x: x[ci["order"]])
            costs = [x[ci["expansions"]] + x[ci["solo_expansions"]] for x in rows]
            net_ids = [x[ci["net"]] for x in rows]
            win_areas = [box_area((x[ci["x0"]], x[ci["y0"]], x[ci["x1"]], x[ci["y1"]])) for x in rows]
            est = [prev_exp.get(net_ids[i], win_areas[i]) for i in range(len(rows))]

            if pi == 0 or K == 1:
                sp_todo += makespan(costs, 8, lpt=False)
                lag_ord = sorted(range(len(rows)), key=lambda i: (-est[i], i))
                sp_lagged += makespan([costs[i] for i in lag_ord], 8, lpt=False)
                sp_oracle += makespan(costs, 8, lpt=True)
            else:
                k_eff = min(K, len(rows))
                buckets = [[] for _ in range(k_eff)]
                boxes = [tuple(x[ci["route_old"]]) for x in rows]
                for rank, idx in enumerate(sorted(range(len(rows)), key=lambda i: (-box_area(boxes[i]), i))):
                    buckets[rank % k_eff].append(idx)
                for b in buckets:
                    # Preserve canonical todo order inside each bucket for in-order baseline.
                    b_todo = sorted(b)
                    sp_todo += makespan([costs[i] for i in b_todo], 8, lpt=False)
                    # Lagged-estimator LPT (what the runtime knows before routing).
                    b_lag = sorted(b_todo, key=lambda i: (-est[i], i))
                    sp_lagged += makespan([costs[i] for i in b_lag], 8, lpt=False)
                    # Oracle current-pass LPT (realized cost).
                    sp_oracle += makespan([costs[i] for i in b_todo], 8, lpt=True)

            for i in range(len(rows)):
                prev_exp[net_ids[i]] = costs[i]

        e_todo = neg_exp / sp_todo
        e_lag = neg_exp / sp_lagged
        e_ora = neg_exp / sp_oracle
        k_table.append({
            "K": K,
            "avg_batch_size": round(sum(len(p["nets"]) for p in neg[1:]) / (14 * K), 1),
            "exp_sp_8w_todo_inorder": round(e_todo, 2),
            "exp_sp_8w_lagged_lpt": round(e_lag, 2),
            "exp_sp_8w_oracle_lpt": round(e_ora, 2),
            "amdahl_lagged_s3": round(1.0 / (0.03 + 0.97 / e_lag), 2),
            "amdahl_lagged_s5": round(1.0 / (0.05 + 0.95 / e_lag), 2),
            "amdahl_lagged_s3_10pct_exp": round(1.0 / (0.03 + 1.10 * 0.97 / e_lag), 2),
            "amdahl_lagged_s5_10pct_exp": round(1.0 / (0.05 + 1.10 * 0.95 / e_lag), 2),
        })

    # 4. HPWL slicing (PR #63) vs Min-IoU dispersion on passes 2..15
    dispersion = []
    for K in (2, 3, 4, 6, 8):
        for scheme in ("hpwl_slice", "min_iou"):
            ov_pairs = tot_pairs = 0
            iou_sum = 0.0
            span_lag = 0
            prev_exp = {}
            for pi, p in enumerate(neg):
                ci = {c: i for i, c in enumerate(p["net_columns"])}
                rows = sorted(p["nets"], key=lambda x: x[ci["order"]])
                costs = [x[ci["expansions"]] + x[ci["solo_expansions"]] for x in rows]
                net_ids = [x[ci["net"]] for x in rows]
                win_areas = [box_area((x[ci["x0"]], x[ci["y0"]], x[ci["x1"]], x[ci["y1"]])) for x in rows]
                est = [prev_exp.get(net_ids[i], win_areas[i]) for i in range(len(rows))]
                if pi == 0:
                    lag_ord = sorted(range(len(rows)), key=lambda i: (-est[i], i))
                    span_lag += makespan([costs[i] for i in lag_ord], 8, lpt=False)
                    for i in range(len(rows)):
                        prev_exp[net_ids[i]] = costs[i]
                    continue
                rolds = [tuple(x[ci["route_old"]]) for x in rows]
                rnews = [tuple(x[ci["route_new"]]) for x in rows]
                rboxes = [box_union(rolds[i], rnews[i]) for i in range(len(rows))]
                n = len(rows)
                nb = min(K, n)
                cap = math.ceil(n / nb)
                if scheme == "hpwl_slice":
                    batches = [list(range(i, min(i + cap, n))) for i in range(0, n, cap)]
                else:
                    order_area = sorted(range(n), key=lambda i: (-box_area(rolds[i]), i))
                    batches = [[] for _ in range(nb)]
                    for idx in order_area:
                        kb = rolds[idx]
                        best_b = min(
                            (bi for bi in range(nb) if len(batches[bi]) < cap),
                            key=lambda bi: (
                                sum(box_iou(kb, rolds[m]) for m in batches[bi]),
                                sum(1 for m in batches[bi] if box_overlap(kb, rolds[m])),
                                len(batches[bi]),
                                bi,
                            ),
                        )
                        batches[best_b].append(idx)
                for grp in batches:
                    g_todo = sorted(grp)
                    g_lag = sorted(g_todo, key=lambda i: (-est[i], i))
                    span_lag += makespan([costs[i] for i in g_lag], 8, lpt=False)
                    for a_i in range(len(g_todo)):
                        for b_i in range(a_i + 1, len(g_todo)):
                            tot_pairs += 1
                            if box_overlap(rboxes[g_todo[a_i]], rboxes[g_todo[b_i]]):
                                ov_pairs += 1
                                iou_sum += box_iou(rboxes[g_todo[a_i]], rboxes[g_todo[b_i]])
                for i in range(len(rows)):
                    prev_exp[net_ids[i]] = costs[i]
            dispersion.append({
                "K": K,
                "scheme": scheme,
                "exp_sp_8w_lagged_lpt": round(neg_exp / span_lag, 2),
                "rbox_overlap_pct": round(100.0 * ov_pairs / tot_pairs, 1),
                "mean_rbox_iou": round(iou_sum / tot_pairs, 3),
            })

    return {
        "methodology": {
            "list_scheduler": "Feasible list-scheduling makespan on 8 identical workers for the specific schedule evaluated (not a WorkerPool simulator and not a universal upper bound).",
            "dag_bound_note": "Infinite-worker critical-path bounds apply only to the specific fixed dependency DAG supplying them.",
            "dsatur_note": "Greedy DSATUR produces one valid proper coloring (upper bound on chi, not optimal coloring or universal ceiling); video-coloring-witness.json verifies an improved proper coloring at 1.613069x.",
            "serial_fraction_note": "s=3% and s=5% are illustrative Amdahl sensitivity parameters; video_prof_run.json stamp/conflict timers are whole-run totals across all phases.",
        },
        "video_prof": {
            "passes": len(neg),
            "neg_tasks": neg_tasks,
            "neg_batches": neg_batches,
            "avg_batch_size": round(neg_tasks / neg_batches, 2),
            "tot_exp": tot_exp,
            "neg_exp": neg_exp,
            "neg_exp_pct": round(100.0 * neg_exp / tot_exp, 1),
            "pass1_exp_pct_of_neg": round(100.0 * neg[0]["expansions"] / neg_exp, 2),
            "video_prof_run_whole_run_seconds": round(vpr["seconds"], 2),
            "video_prof_run_whole_run_stamp_seconds": round(vpr["work"]["stamp_seconds"], 2),
            "video_prof_run_whole_run_conflict_seconds": round(vpr["work"]["conflict_seconds"], 2),
        },
        "pc_records": pc_records,
        "box_and_serial_models": box_serial_models,
        "route_old_coloring_witness": witness_res,
        "dsatur_rbox_samples": dsatur_rbox_per_pass,
        "k_color_sensitivity": k_table,
        "hpwl_vs_dispersed": dispersion,
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--json", help="Write summary JSON to this path")
    args = ap.parse_args()
    res = analyze()

    vp = res["video_prof"]
    print(f"video_prof.json: {vp['passes']} neg passes, {vp['neg_tasks']} net tasks, {vp['neg_batches']} batches "
          f"(avg {vp['avg_batch_size']} nets/batch), neg_exp={vp['neg_exp']:,} ({vp['neg_exp_pct']}% of {vp['tot_exp']:,}), "
          f"pass1={vp['pass1_exp_pct_of_neg']}% of neg")
    print(f"video_prof_run.json (whole-run totals across all phases): router={vp['video_prof_run_whole_run_seconds']}s, "
          f"stamp={vp['video_prof_run_whole_run_stamp_seconds']}s, conflicts={vp['video_prof_run_whole_run_conflict_seconds']}s")

    print("\nEvaluated fixed-profile schedules and fixed-DAG critical-path bounds (video negotiation):")
    for m in res["box_and_serial_models"]:
        b = str(m["batches"]) if m["batches"] is not None else "-"
        print(f"  {m['model']:68s} batches={b:>5s}  8w={m['exp_sp_8w']:4.2f}x  inf={m['exp_sp_inf']:4.2f}x")
    if res.get("route_old_coloring_witness"):
        w = res["route_old_coloring_witness"]
        print(f"  [witness verified: {w['edges_verified']:,} route_old overlap edges, 0 violations, "
              f"span_inf={w['span_inf']:,} ({w['exp_sp_inf_exact']:.6f}x) vs DSATUR {w['dsatur_span_inf']:,} ({w['dsatur_exp_sp_inf_exact']:.6f}x)]")

    print("\nBalanced K-class sensitivity on video (passes 2..15, pass 1 = 1 batch; illustrative s=3%/5%):")
    print(f"{'K':>3s} {'avg_sz':>7s} {'8w_todo':>8s} {'8w_lag':>7s} {'8w_ora':>7s} {'lag@3%s':>8s} {'lag@5%s':>8s} {'l3%+10e':>8s} {'l5%+10e':>8s}")
    for row in res["k_color_sensitivity"]:
        print(f"{row['K']:3d} {row['avg_batch_size']:7.1f} {row['exp_sp_8w_todo_inorder']:7.2f}x "
              f"{row['exp_sp_8w_lagged_lpt']:6.2f}x {row['exp_sp_8w_oracle_lpt']:6.2f}x "
              f"{row['amdahl_lagged_s3']:7.2f}x {row['amdahl_lagged_s5']:7.2f}x "
              f"{row['amdahl_lagged_s3_10pct_exp']:7.2f}x {row['amdahl_lagged_s5_10pct_exp']:7.2f}x")

    print("\nSame-batch route-box overlap on video passes 2..15 (HPWL slice vs Min-IoU dispersion):")
    for row in res["hpwl_vs_dispersed"]:
        print(f"  K={row['K']:2d} {row['scheme']:10s}: 8w_lag={row['exp_sp_8w_lagged_lpt']:4.2f}x  "
              f"pair_overlap={row['rbox_overlap_pct']:4.1f}%  mean_IoU={row['mean_rbox_iou']:.3f}")

    if args.json:
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump(res, f, indent=2)
            f.write("\n")


if __name__ == "__main__":
    main()
