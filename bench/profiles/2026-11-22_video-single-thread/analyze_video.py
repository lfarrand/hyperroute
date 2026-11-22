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
    wf = sorted(win_fracs)
    rf = sorted(read_fracs)
    wr = sorted(wr_ratios)

    def pct(xs, p):
        return xs[min(len(xs) - 1, int(len(xs) * p))] if xs else 0.0

    print(f"Grid: {nx} x {ny} = {board_area:,} cells/layer | total exp: {whole:,} (neg: {tot_neg:,}, post: {post:,})")
    print(
        f"Boxes ({len(wf)} tasks): win mean={100*sum(wf)/len(wf):.1f}% p75={100*pct(wf,0.75):.1f}% p90={100*pct(wf,0.90):.1f}% | "
        f"read mean={100*sum(rf)/len(rf):.1f}% p75={100*pct(rf,0.75):.1f}% | "
        f"win/read p50={pct(wr,0.50):.2f}x p90={pct(wr,0.90):.2f}x"
    )
    print(f"Batches: {n_bat} ({n1_bat} size-1 = {100*n1_bat/n_bat:.1f}%), size-1 exp: {100*n1_exp/tot_neg:.1f}%, size<=4 exp: {100*size_le4_exp/tot_neg:.1f}%")
    print(f"Multi-net batches: sum={multi_sum:,}, sum_of_max={multi_max:,} ({100*multi_max/multi_sum:.1f}% heaviest net, {multi_sum/multi_max:.2f}x)")
    print(f"Current batch ceiling (neg):   4w={tot_neg/crit_4w:.4f}x  32w={tot_neg/crit_32w:.4f}x  inf={tot_neg/crit_inf:.4f}x")
    print(f"Current batch ceiling (whole): 4w={whole/(crit_4w+post):.4f}x  32w={whole/(crit_32w+post):.4f}x  inf={whole/(crit_inf+post):.4f}x")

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
        print(f"  {label}: {tb:4d} batches, neg_ceil={tot_neg/tc:5.2f}x, whole_ceil={whole/(tc+post):4.2f}x")


def analyze_cpu_prof(path, exe=None, sym_exe="llvm-symbolizer"):
    with open(path, encoding="utf-8") as f:
        d = json.load(f)
    mc, wc = d["main_cycles"], d["worker_cycles"]
    tc = mc + wc
    tot_ticks = sum(d["concurrency_hist"].values())
    print(f"\nCPU profile: wall={d['wall_s']:.2f}s, ticks={d['ticks']:,}, samples={d['samples']:,}, threads={d['thread_count_seen']}")
    print(f"Cycles: main={100*mc/max(1,tc):.2f}%, workers={100*wc/max(1,tc):.2f}% (tot/main={tc/max(1,mc):.3f}x)")
    for k in sorted(d["concurrency_hist"], key=int):
        v = d["concurrency_hist"][k]
        print(f"  {k} active threads: {v:7,d} ({100*v/max(1,tot_ticks):6.2f}%)")
    if not exe:
        return
    rvas = sorted({int(tok) for key in d["stacks"] for tok in key.split("|", 2)[2].split(",") if tok.isdigit()})
    inp = "\n".join(hex(d["pe_image_base"] + r) for r in rvas) + "\n"
    p = subprocess.run([sym_exe, "--inlining=true", "--demangle", "--output-style=JSON", "-e", exe],
                       input=inp, capture_output=True, text=True, check=True)
    symmap = {r: json.loads(ln).get("Symbol", []) for r, ln in zip(rvas, p.stdout.splitlines())}
    top = collections.Counter()
    tot = 0
    for key, cnt in d["stacks"].items():
        tot += cnt
        tok0 = key.split("|", 2)[2].split(",")[0]
        syms = symmap.get(int(tok0), []) if tok0.isdigit() else []
        lbl = f"{os.path.basename(syms[0].get('FileName',''))}:{syms[0].get('Line',0)} ({syms[0].get('FunctionName','')[:48]})" if syms else "external"
        top[lbl] += cnt
    print("\nTop 10 leaf lines:")
    for lbl, c in top.most_common(10):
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
