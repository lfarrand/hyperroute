#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Reproduce the batch-ceiling and active-CPU tables in this folder's README.

Usage:
  python3 analyze_video.py [--exe PATH_TO_PROF_HYPERROUTE --symbolizer llvm-symbolizer]

Reads video_prof.json (always) and video_cpu_prof.json (summary always; full-stack
symbolization when --exe is provided).
"""
import argparse
import collections
import json
import os
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))


def box_area(bx):
    if bx is None or bx[2] < bx[0] or bx[3] < bx[1]:
        return 0
    return (bx[2] - bx[0] + 1) * (bx[3] - bx[1] + 1)


def box_union(a, b):
    if a is None or a[2] < a[0]:
        return b
    if b is None or b[2] < b[0]:
        return a
    return (min(a[0], b[0]), min(a[1], b[1]), max(a[2], b[2]), max(a[3], b[3]))


def sim_batch_workers(exs, nw):
    if len(exs) <= 1 or nw <= 1:
        return sum(exs)
    if len(exs) <= nw:
        return max(exs)
    loads = [0] * nw
    for e in exs:
        j = min(range(nw), key=lambda i: loads[i])
        loads[j] += e
    return max(loads)


def sim_pass(items, box_fn, kbatch=32, lookahead=256):
    taken = [False] * len(items)
    first = 0
    nb = 0
    crit = 0
    while first < len(items):
        batch = []
        tests = []
        scanned = 0
        for k in range(first, len(items)):
            if len(batch) >= kbatch or scanned >= lookahead:
                break
            if taken[k]:
                continue
            scanned += 1
            b = box_fn(items[k][1])
            if b is not None and any(
                not (b[2] < o[0] or b[0] > o[2] or b[3] < o[1] or b[1] > o[3]) for o in tests
            ):
                continue
            taken[k] = True
            batch.append(items[k][0])
            if b is not None:
                tests.append(b)
        while first < len(items) and taken[first]:
            first += 1
        nb += 1
        crit += max(batch) if batch else 0
    return nb, crit


def analyze_profile_nets(path):
    with open(path, encoding="utf-8") as f:
        r = json.load(f)
    neg_phases = [p for p in r["phases"] if p["phase"].startswith("negotiate ")]
    if "grid_nx" in r and "grid_ny" in r:
        nx, ny = int(r["grid_nx"]), int(r["grid_ny"])
    else:
        max_rx = max_ry = 0
        for p in neg_phases:
            ci = {c: i for i, c in enumerate(p["net_columns"])}
            for row in p["nets"]:
                for k in ("read", "route_old", "route_new"):
                    bx = row[ci[k]]
                    if bx[2] >= bx[0]:
                        max_rx = max(max_rx, bx[2])
                        max_ry = max(max_ry, bx[3])
        nx, ny = max_rx + 1, max_ry + 1
    board_area = nx * ny

    def clamp_box(bx):
        return (max(0, bx[0]), max(0, bx[1]), min(nx - 1, bx[2]), min(ny - 1, bx[3]))

    tot_neg = crit_4w = crit_32w = crit_inf = 0
    n1_exp = n1_bat = n_bat = multi_sum = multi_max = 0
    size_le4_exp = 0
    win_fracs, read_fracs, wr_ratios = [], [], []
    for p in neg_phases:
        ci = {c: i for i, c in enumerate(p["net_columns"])}
        by_b = collections.defaultdict(list)
        for row in p["nets"]:
            ex = row[ci["expansions"]] + row[ci["solo_expansions"]]
            by_b[row[ci["batch"]]].append(ex)
            tot_neg += ex
            wa = box_area(clamp_box((row[ci["x0"]], row[ci["y0"]], row[ci["x1"]], row[ci["y1"]])))
            rb = row[ci["read"]]
            ra = box_area(rb if rb[2] >= rb[0] else None)
            win_fracs.append(wa / board_area)
            if ra > 0:
                read_fracs.append(ra / board_area)
                wr_ratios.append(wa / ra)
        for exs in by_b.values():
            n_bat += 1
            s = sum(exs)
            m = max(exs)
            if len(exs) == 1:
                n1_bat += 1
                n1_exp += s
            else:
                multi_sum += s
                multi_max += m
            if len(exs) <= 4:
                size_le4_exp += s
            crit_4w += sim_batch_workers(exs, 4)
            crit_32w += sim_batch_workers(exs, 32)
            crit_inf += m

    whole = r["expansions"]
    post = whole - tot_neg
    tot_s = sum(p.get("seconds", 0.0) for p in r["phases"])
    neg_s = sum(p.get("seconds", 0.0) for p in neg_phases)
    zero_s = sum(p.get("seconds", 0.0) for p in r["phases"] if p.get("expansions", 0) == 0)
    post_s = tot_s - neg_s
    wf = sorted(win_fracs)
    rf = sorted(read_fracs)
    wr = sorted(wr_ratios)

    def pct(xs, p):
        return xs[min(len(xs) - 1, int(len(xs) * p))] if xs else 0.0

    print(f"Grid: {nx} x {ny} = {board_area:,} cells/layer | total exp: {whole:,} (neg: {tot_neg:,}, post: {post:,})")
    if tot_s > 0:
        print(
            f"Measured phase wall time: total={tot_s:.2f}s | neg={neg_s:.2f}s ({100*neg_s/tot_s:.1f}%, {1e9*neg_s/tot_neg:.1f} ns/exp) | "
            f"non-neg={post_s:.2f}s ({100*post_s/tot_s:.1f}%, incl. {zero_s:.2f}s in 0-exp phases)"
        )
    print(
        f"Boxes ({len(wf)} tasks): win mean={100*sum(wf)/len(wf):.1f}% p75={100*pct(wf,0.75):.1f}% p90={100*pct(wf,0.90):.1f}% | "
        f"read mean={100*sum(rf)/len(rf):.1f}% p75={100*pct(rf,0.75):.1f}% | "
        f"win/read p50={pct(wr,0.50):.2f}x p90={pct(wr,0.90):.2f}x"
    )
    print(f"Batches: {n_bat} ({n1_bat} size-1 = {100*n1_bat/n_bat:.1f}%), size-1 exp: {100*n1_exp/tot_neg:.1f}%, size<=4 exp: {100*size_le4_exp/tot_neg:.1f}%")
    print(f"Multi-net batches: sum={multi_sum:,}, sum_of_max={multi_max:,} ({100*multi_max/multi_sum:.1f}% heaviest net, {multi_sum/multi_max:.2f}x exp-work ratio)")
    print("Expansion-work speedup estimates (uniform cost/expansion assumption, ignoring non-expansion work):")
    print(f"  Current batches (neg exp):   4w={tot_neg/crit_4w:.4f}x  32w={tot_neg/crit_32w:.4f}x  inf={tot_neg/crit_inf:.4f}x")
    print(f"  Current batches (whole exp): 4w={whole/(crit_4w+post):.4f}x  32w={whole/(crit_32w+post):.4f}x  inf={whole/(crit_inf+post):.4f}x")

    for label, kind, la in [
        ("current net_window (lookahead=256)", "win", 256),
        ("current net_window (lookahead=inf)", "win", 99999),
        ("oracle read U route_old U new     ", "all", 256),
        ("oracle route_old U new            ", "route", 256),
        ("all nets in pass concurrently     ", "none", 99999),
    ]:
        tb = tc = 0
        for p in neg_phases:
            ci = {c: i for i, c in enumerate(p["net_columns"])}
            rows_ord = sorted(p["nets"], key=lambda x: x[ci["order"]])
            items = [(x[ci["expansions"]] + x[ci["solo_expansions"]], x) for x in rows_ord]

            def bf(row, ci=ci, kind=kind):
                if kind == "none":
                    return None
                if kind == "win":
                    return clamp_box((row[ci["x0"]], row[ci["y0"]], row[ci["x1"]], row[ci["y1"]]))
                rb = tuple(row[ci["read"]]) if row[ci["read"]][2] >= row[ci["read"]][0] else None
                ob = tuple(row[ci["route_old"]]) if row[ci["route_old"]][2] >= row[ci["route_old"]][0] else None
                nb = tuple(row[ci["route_new"]]) if row[ci["route_new"]][2] >= row[ci["route_new"]][0] else None
                rtb = box_union(ob, nb)
                return rtb if kind == "route" else box_union(rb, rtb)

            nb_p, c_p = sim_pass(items, bf, 99999 if kind == "none" else 32, la)
            tb += nb_p
            tc += c_p
        print(f"  {label}: {tb:4d} batches, neg_exp_est={tot_neg/tc:5.2f}x, whole_exp_est={whole/(tc+post):4.2f}x")


def _basename(path):
    """Extract filename from either POSIX or Windows PDB paths on any host OS."""
    return (path or "").replace("\\", "/").rsplit("/", 1)[-1]


def classify_phase(all_names):
    s = " || ".join(all_names)
    if "second_chance" in s:
        return "second_chance"
    if "settle_conflicts" in s:
        return "endgame"
    if "try_rip_up" in s or "repair_net" in s:
        return "repair"
    if "cleanup" in s or "clean_up" in s or "router_cleanup" in s:
        return "cleanup"
    if any(
        k in s
        for k in (
            "route_pass",
            "run_batch",
            "WorkerPool::work",
            "WorkerPool::park",
            "WorkerPool::take_own",
            "WorkerPool::steal",
        )
    ):
        return "negotiate"
    if any(k in s for k in ("prepare(", "build_static", "build_coarse", "build_terminals", "allocate(")):
        return "static_build"
    if "pull_tight" in s or "smooth" in s:
        return "smoothing"
    if "verify_routes" in s:
        return "verify"
    if "export_result" in s:
        return "export"
    if "negotiate(" in s:
        return "negotiate_driver"
    return "other"


def classify_func(leaf_syms, all_syms):
    lnames = [s.get("FunctionName", "") for s in leaf_syms]
    lfiles = [_basename(s.get("FileName", "")).lower() for s in leaf_syms]
    anames = [s.get("FunctionName", "") for s in all_syms]
    afiles = [_basename(s.get("FileName", "")).lower() for s in all_syms]
    if not leaf_syms:
        if any("WorkerPool" in fn or "condition_variable" in fn or "mutex" in fn for fn in anames):
            return "pool_sync_ext"
        if any("init_ctx" in fn or "PageVec" in fn or "page_alloc" in fl for fn, fl in zip(anames, afiles)):
            return "mem_alloc_ext"
        if any("RadixHeap" in fn for fn in anames):
            return "radix_heap_ext"
        return "external_os_crt"
    if any("FastDiv" in fn for fn in lnames[:3]):
        return "fast_div"
    if any("RadixHeap" in fn or fl == "astar_heap.hpp" for fn, fl in zip(lnames, lfiles)):
        return "radix_heap"
    if any("RadixHeap" in fn for fn in anames[:6]) and any("vector" in fn for fn in lnames[:2]):
        return "radix_heap"
    if any("via_check" in fn for fn in lnames):
        return "via_check"
    if any("recent_via_near" in fn for fn in lnames):
        return "via_walk"
    if any(
        "CoarseHeuristic" in fn
        or "FineBackwardHeuristic" in fn
        or "activate_coarse_heuristic" in fn
        or fl == "heuristic.hpp"
        for fn, fl in zip(lnames, lfiles)
    ):
        return "heur_lookup" if any("lookup" in fn for fn in lnames[:3]) else "heur_build"
    if any(
        any(k in fn for k in ("edge_blocker", "exact_ok", "class_disk_ok", "class_occupancy", "static_ok", "wide_cell_ok", "SpatialIndex"))
        or fl in ("obstacles.cpp", "obstacles.hpp", "geometry.cpp", "geometry.hpp")
        for fn, fl in zip(lnames, lfiles)
    ):
        return "obstacle_legality"
    if any("make_corridor" in fn for fn in lnames):
        return "make_corridor"
    if any("stamp_net" in fn or "add_count" in fn or "add_history" in fn for fn in lnames):
        return "stamp_net"
    if any(
        k in fn
        for fn in lnames
        for k in ("conflicts", "vertex_conflict", "clean_seed", "bar_reverse_conflicts", "introduced_conflicts")
    ):
        return "conflicts_seed"
    if any(
        any(k in fn for k in ("search_keys", "SearchTable", "GridStamp", "Fenwick2D", "commit_search_tables"))
        or fl == "search_memo.hpp"
        for fn, fl in zip(lnames, lfiles)
    ):
        return "search_memo"
    if any("search_window" in fn for fn in lnames):
        return "search_window_core"
    if any("route_connection" in fn or "route_net" in fn for fn in lnames):
        return "route_conn_tree"
    if any(
        any(k in fn.lower() for k in ("sort", "nth_element", "byte_length", "max_element"))
        or "vector_algorithms" in fl
        for fn, fl in zip(lnames[:3], lfiles[:3])
    ):
        for fn, fl in zip(anames, afiles):
            if not fl.startswith("router"):
                continue
            if "route_connection" in fn or "route_net" in fn:
                return "route_conn_sort"
            if "make_corridor" in fn:
                return "make_corridor"
            if "edge_blocker" in fn or "exact_ok" in fn:
                return "obstacle_legality"
            if "search_window" in fn:
                return "search_window_core"
            break
        return "other_sort"
    if any("WorkerPool" in fn or fl == "scheduler.hpp" for fn, fl in zip(lnames, lfiles)):
        return "pool_sync"
    if any("init_ctx" in fn or "PageVec" in fn or fl == "page_alloc.cpp" for fn, fl in zip(lnames, lfiles)):
        return "mem_alloc"
    if any("form_batch" in fn or "net_window" in fn or "route_pass" in fn for fn in lnames):
        return "batch_driver"
    return "other_in_exe"


def find_router_caller(all_syms):
    for s in all_syms:
        fl = _basename(s.get("FileName", ""))
        if fl.lower().startswith("router"):
            return f"{fl}:{s.get('Line', 0)} ({s.get('FunctionName', '')[:48]})"
    return "unknown"


def analyze_cpu_prof(path, exe=None, sym_exe="llvm-symbolizer"):
    with open(path, encoding="utf-8") as f:
        d = json.load(f)
    mc, wc = d["main_cycles"], d["worker_cycles"]
    tc = mc + wc
    tot_ticks = sum(d["concurrency_hist"].values())
    ms_per_tick = 1000.0 * d["wall_s"] / max(1, d["ticks"])
    print(f"\nCPU profile: wall={d['wall_s']:.2f}s, polls={d['ticks']:,} ({ms_per_tick:.2f} ms/poll), samples={d['samples']:,}, threads={d['thread_count_seen']}")
    print(f"Cycles (QueryThreadCycleTime): main={100*mc/max(1,tc):.2f}%, workers={100*wc/max(1,tc):.2f}% (tot/main={tc/max(1,mc):.3f}x)")
    wall_us = d.get("concurrency_wall_us")
    tot_wall_us = sum(wall_us.values()) if wall_us else 0
    for k in sorted(d["concurrency_hist"], key=int):
        v = d["concurrency_hist"][k]
        extra = f" | wall={100*wall_us.get(k,0)/max(1,tot_wall_us):6.2f}%" if wall_us else ""
        print(f"  {k} active threads: {v:7,d} polls ({100*v/max(1,tot_ticks):6.2f}% of polls{extra})")
    if not exe:
        return
    rvas = sorted({int(tok) for key in d["stacks"] for tok in key.split("|", 2)[2].split(",") if tok.isdigit()})
    inp = "\n".join(hex(d["pe_image_base"] + r) for r in rvas) + "\n"
    p = subprocess.run([sym_exe, "--inlining=true", "--demangle", "--output-style=JSON", "-e", exe],
                       input=inp, capture_output=True, text=True, check=True)
    symmap = {r: json.loads(ln).get("Symbol", []) for r, ln in zip(rvas, p.stdout.splitlines())}

    phase_tot = collections.Counter()
    phase_1thr = collections.Counter()
    phase_main = collections.Counter()
    func_tot = collections.Counter()
    phase_func = collections.defaultdict(collections.Counter)
    hot_lines = collections.Counter()
    vec_alg_callers = collections.Counter()
    tot = 0

    for key, cnt in d["stacks"].items():
        tot += cnt
        who, nact_s, rva_str = key.split("|", 2)
        nact = int(nact_s)
        toks = rva_str.split(",")
        leaf_syms = symmap.get(int(toks[0]), []) if toks[0].isdigit() else []
        all_syms = []
        for t in toks:
            if t.isdigit():
                all_syms.extend(symmap.get(int(t), []))
        ph = classify_phase([s.get("FunctionName", "") for s in all_syms])
        fn = classify_func(leaf_syms, all_syms)
        phase_tot[ph] += cnt
        if nact == 1:
            phase_1thr[ph] += cnt
        if who == "M":
            phase_main[ph] += cnt
        func_tot[fn] += cnt
        phase_func[ph][fn] += cnt
        if leaf_syms:
            l0 = leaf_syms[0]
            fn0 = l0.get("FunctionName", "")
            fl0 = _basename(l0.get("FileName", ""))
            hot_lines[f"{fl0}:{l0.get('Line',0)} ({fn0[:48]})"] += cnt
            if any(k in fn0.lower() for k in ("sort", "byte_length", "max_element")) or "vector_algorithms" in fl0.lower():
                vec_alg_callers[find_router_caller(all_syms)] += cnt
        else:
            hot_lines[f"external ({fn})"] += cnt

    print(f"\nActive CPU samples by phase (total={tot:,}):")
    for ph, c in phase_tot.most_common():
        print(f"  {ph:18s}: {100*c/tot:6.2f}% ({c:6,d}) | 1-active-poll={100*phase_1thr[ph]/c:5.1f}% | main_tid={100*phase_main[ph]/c:5.1f}%")

    print("\nActive CPU samples by component (all phases | neg | sc | cleanup | endgame):")
    groups = [
        ("search_window core", ("search_window_core",)),
        ("RadixHeap open list", ("radix_heap",)),
        ("route_connection (dist_to_pad + tree)", ("route_conn_sort", "route_conn_tree")),
        ("via_check", ("via_check",)),
        ("Coarse+FineBackward heuristic", ("heur_build", "heur_lookup")),
        ("FastDiv", ("fast_div",)),
        ("Obstacle legality", ("obstacle_legality",)),
        ("stamp_net", ("stamp_net",)),
        ("WorkerPool sync / OS / CRT", ("pool_sync_ext", "pool_sync", "external_os_crt")),
    ]
    used = {k for _, ks in groups for k in ks}
    groups.append(("other (via_walk, make_corridor, ...)", tuple(k for k in func_tot if k not in used)))
    for label, ks in groups:
        all_p = 100 * sum(func_tot[k] for k in ks) / max(1, tot)
        vals = [100 * sum(phase_func[ph][k] for k in ks) / max(1, phase_tot[ph]) for ph in ("negotiate", "second_chance", "cleanup", "endgame")]
        print(f"  {label:38s}: {all_p:5.2f}% | {vals[0]:5.2f}% | {vals[1]:5.2f}% | {vals[2]:5.2f}% | {vals[3]:5.2f}%")

    print(f"\nCallers of std::sort / vector_algorithms (total={100*sum(vec_alg_callers.values())/max(1,tot):.2f}%):")
    for lbl, c in vec_alg_callers.most_common(8):
        print(f"  {100*c/tot:5.2f}% ({c:5,d})  {lbl}")

    print("\nTop 10 leaf lines:")
    for lbl, c in hot_lines.most_common(10):
        print(f"  {100*c/tot:5.2f}% ({c:6,d})  {lbl}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", help="RelWithDebInfo hyperroute.exe matching video_cpu_prof.json for symbolization")
    ap.add_argument("--symbolizer", default="llvm-symbolizer")
    args = ap.parse_args()
    analyze_profile_nets(os.path.join(HERE, "video_prof.json"))
    analyze_cpu_prof(os.path.join(HERE, "video_cpu_prof.json"), args.exe, args.symbolizer)


if __name__ == "__main__":
    main()
