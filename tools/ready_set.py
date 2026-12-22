#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""How many nets could be routed at once? (docs/PLAN.md item 27, step 2: "measure before building".)

Reads router reports made with --profile-nets, which list every net routed in every negotiation
pass with its search window, its batch and its A* expansions, and replays each pass under two
rules of scheduling, counting time in expansions (the same on every machine):

  batches     today's rule: the batches as they were formed. The nets of a batch run side by
              side, a batch waits for its slowest net, and a net that failed in its window is
              then routed alone.
  dependence  the rule of item 27's step 2: in the pass's fixed order, a net may start as soon
              as every earlier net whose window overlaps its own has finished. A net whose
              routing did not stay inside its window (or was rerouted alone) waits for every
              earlier net, and every later net waits for it.

  exact       item 12's exact schedule, at its best: a net routed ahead of its turn keeps its
              result only if nothing it read has changed, so it must wait for every earlier net
              whose route, as it was or as it becomes, reaches into the cells its searches
              read. Replay a sequential run (--batch-size 1) for this one: that is the run
              the schedule reproduces. It is a ceiling: a scheduler cannot know in advance
              which nets will turn out to wait, and what it routes too early it routes twice.
  snapshot-G  a ceiling for item 12: the pass's nets taken G at a time in their fixed order,
              whatever their windows, each group routed side by side against the maps as they
              stood before it. It counts no net twice, so it leaves out what item 12 has to
              prove: that nets routed without seeing each other do not cost more passes.

For each rule and each number of workers it gives the pass's span (the expansions on the longest
chain of waiting) and so the speed-up over one worker: of negotiation alone, and of the whole run
with everything outside the nets' routing left on one thread. "width" is the work over the span
with workers to spare: the mean number of nets running at once.

These are bounds from one sequential run, not measurements of a scheduler: a net's expansions
are taken as they were, although under another rule it would be clipped differently and meet
other nets' copper in another state.

Usage:
  build/hyperroute --input b.dsn --output b.ses --report b.json --profile-nets
  python3 tools/ready_set.py b.json [more.json ...] [--workers 2,4,8,16,32] [--json out.json]
"""
import argparse
import heapq
import json
import os
import sys

COLUMNS = ["order", "net", "batch", "x0", "y0", "x1", "y1", "expansions", "solo_expansions", "solo", "inside",
           "complete", "read", "route_old", "route_new"]
UNLIMITED = 0  # a worker count that stands for "as many as there are nets"


def overlap(a, b):
    """The router's own test (route_pass): windows that touch overlap."""
    return not (a["x1"] < b["x0"] or a["x0"] > b["x1"] or a["y1"] < b["y0"] or a["y0"] > b["y1"])


def phase_nets(phase):
    """A negotiation phase's nets as dicts, in the pass's fixed order."""
    cols = phase.get("net_columns") or COLUMNS
    nets = [dict(zip(cols, row)) for row in phase.get("nets", [])]
    return sorted(nets, key=lambda n: n["order"])


def greedy_span(costs, workers):
    """Span of independent tasks handed, in order, to the worker that is free first."""
    if not costs:
        return 0
    if workers == UNLIMITED or workers >= len(costs):
        return max(costs)
    free = [0] * workers
    heapq.heapify(free)
    for c in costs:
        heapq.heappush(free, heapq.heappop(free) + c)
    return max(free)


def batches_span(nets, workers):
    """Today's rule: batch after batch, each as long as its nets take on `workers`, then its
    nets that failed in their window one after another."""
    by_batch = {}
    for n in nets:
        by_batch.setdefault(n["batch"], []).append(n)
    span = 0
    for b in sorted(by_batch):
        members = sorted(by_batch[b], key=lambda n: n["order"])
        span += greedy_span([n["expansions"] for n in members], workers)
        span += sum(n["solo_expansions"] for n in members)
    return span


def snapshot_span(nets, workers, group):
    """Item 12's ceiling: consecutive groups of `group` nets, each group as long as its nets
    take on `workers`."""
    costs = [t["expansions"] + t["solo_expansions"] for t in nets]
    return sum(greedy_span(costs[i:i + group], workers) for i in range(0, len(costs), group))


def boxes_meet(a, b):
    """Two [x0, y0, x1, y1] boxes of cells share a cell; one with x1 < x0 is empty."""
    if not a or not b or a[2] < a[0] or b[2] < b[0]:
        return False
    return not (a[2] < b[0] or a[0] > b[2] or a[3] < b[1] or a[1] > b[3])


def reads_what_changes(earlier, later):
    """The exact schedule's test: the earlier net's route, old or new, lies in cells the later
    net's searches read."""
    return boxes_meet(later.get("read"), earlier.get("route_old")) or \
        boxes_meet(later.get("read"), earlier.get("route_new"))


def has_read_boxes(nets):
    return bool(nets) and all("read" in t for t in nets)


def dependence_span(nets, workers, waits_for=None):
    """The dependence rule: (span, levels). A free worker takes the ready net that comes first
    in the pass's order. levels is the length of the longest chain of waiting, in nets.
    waits_for(earlier, later) says which earlier nets a net waits for: by default those whose
    windows overlap its own, with a net that left its window a barrier to all."""
    n = len(nets)
    if n == 0:
        return 0, 0
    cost = [t["expansions"] + t["solo_expansions"] for t in nets]
    if waits_for is None:
        waits_for = overlap
        barrier = [bool(t["solo"]) or not t["inside"] for t in nets]
    else:
        barrier = [False] * n
    deps = [[] for _ in range(n)]
    last_barrier = -1
    for k in range(n):
        if barrier[k]:
            deps[k] = list(range(k))
        else:
            deps[k] = [j for j in range(max(0, last_barrier), k)
                       if j == last_barrier or waits_for(nets[j], nets[k])]
        if barrier[k]:
            last_barrier = k
    waiting = [len(d) for d in deps]
    users = [[] for _ in range(n)]
    level = [1] * n
    for k, d in enumerate(deps):
        for j in d:
            users[j].append(k)
            level[k] = max(level[k], level[j] + 1)
    ready = [k for k in range(n) if waiting[k] == 0]
    heapq.heapify(ready)
    running = []  # (finish, k)
    limit = n if workers == UNLIMITED else workers
    now = 0
    done = 0
    while done < n:
        while ready and len(running) < limit:
            k = heapq.heappop(ready)
            heapq.heappush(running, (now + cost[k], k))
        # Every net that finishes at this instant releases its dependents before any worker
        # takes more work: otherwise a net later in the order could be started ahead of one
        # that became ready at the same moment.
        now = running[0][0]
        while running and running[0][0] == now:
            _, k = heapq.heappop(running)
            done += 1
            for u in users[k]:
                waiting[u] -= 1
                if waiting[u] == 0:
                    heapq.heappush(ready, u)
    return now, max(level)


def rule_names(groups, exact=False):
    return ["batches", "dependence"] + (["exact"] if exact else []) + ["snapshot-%d" % g for g in groups]


def analyse(report, workers, groups=()):
    """One report's figures: per pass and in total, for each rule and worker count."""
    passes = []
    for p in report.get("phases", []):
        nets = phase_nets(p)
        if not nets:
            continue
        work = sum(t["expansions"] + t["solo_expansions"] for t in nets)
        row = {"phase": p.get("phase"), "nets": len(nets), "batches": len({t["batch"] for t in nets}),
               "work": work, "outside": sum(1 for t in nets if t["solo"] or not t["inside"]),
               "batches_span": {}, "dependence_span": {}}
        for g in groups:
            row["snapshot-%d_span" % g] = {str(w): snapshot_span(nets, w, g) for w in workers}
        for w in workers:
            row["batches_span"][str(w)] = batches_span(nets, w)
            span, levels = dependence_span(nets, w)
            row["dependence_span"][str(w)] = span
            if has_read_boxes(nets):
                row.setdefault("exact_span", {})[str(w)] = dependence_span(nets, w, reads_what_changes)[0]
            if w == UNLIMITED:
                row["levels"] = levels
        passes.append(row)
    if not passes:
        raise ValueError("no negotiation pass with nets: was the report made with --profile-nets?")
    total = int(report.get("expansions") or 0)
    work = sum(r["work"] for r in passes)
    out = {"passes": passes, "expansions": total, "work": work, "rest": max(0, total - work),
           "nets": sum(r["nets"] for r in passes), "batches": sum(r["batches"] for r in passes),
           "outside": sum(r["outside"] for r in passes), "rules": {}}
    exact = all("exact_span" in r for r in passes)
    for rule in rule_names(groups, exact):
        out["rules"][rule] = {}
        for w in workers:
            span = sum(r[rule + "_span"][str(w)] for r in passes)
            out["rules"][rule][str(w)] = {
                "span": span,
                "negotiation_speedup": round(work / span, 3) if span else None,
                "run_speedup": round(total / (span + out["rest"]), 3) if span + out["rest"] else None,
            }
    out["mean_nets_per_batch"] = round(out["nets"] / out["batches"], 3)
    return out


def worker_label(w):
    return "any" if w == UNLIMITED else str(w)


def times(x):
    """A speed-up as text; a run with no work to divide has none."""
    return "n/a" if x is None else f"{x:.2f}x"


def table(results, workers, groups=()):
    """Markdown: one row per board and rule."""
    head = ["board", "rule", "nets", "outside window"] + [f"{worker_label(w)} workers" for w in workers]
    lines = ["| " + " | ".join(head) + " |", "|" + "---|" * len(head)]
    for name, r in results.items():
        for rule in rule_names(groups, "exact" in r["rules"]):
            cells = [name, rule, str(r["nets"]), str(r["outside"])]
            for w in workers:
                f = r["rules"][rule][str(w)]
                cells.append(f"{times(f['negotiation_speedup'])} ({times(f['run_speedup'])})")
            lines.append("| " + " | ".join(cells) + " |")
    return "\n".join(lines)


def parse_workers(text):
    out = []
    for tok in text.split(","):
        tok = tok.strip()
        if not tok.isdigit() or int(tok) < 1:
            raise argparse.ArgumentTypeError("--workers takes positive integers separated by commas, not %r" % text)
        out.append(int(tok))
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("reports", nargs="+", help="router reports made with --profile-nets")
    ap.add_argument("--workers", type=parse_workers, default=[2, 4, 8, 16, 32],
                    help="worker counts to replay (default 2,4,8,16,32); 'any number' is always added")
    ap.add_argument("--snapshot", type=parse_workers, default=[8, 32], metavar="G,G,...",
                    help="group sizes of the snapshot rule (default 8,32)")
    ap.add_argument("--json", help="write every figure here")
    args = ap.parse_args(argv)
    workers = list(dict.fromkeys(args.workers)) + [UNLIMITED]
    groups = list(dict.fromkeys(args.snapshot))
    results = {}
    for path in args.reports:
        name = os.path.basename(path)
        for suffix in (".route.json", ".json"):
            if name.endswith(suffix):
                name = name[:-len(suffix)]
                break
        if name in results:
            ap.error("two reports are named %r" % name)
        try:
            with open(path, encoding="utf-8") as f:
                results[name] = analyse(json.load(f), workers, groups)
        except (OSError, ValueError) as e:
            ap.error("%s: %s" % (path, e))
    print("Speed-up of negotiation over one worker (of the whole run in brackets), from expansions:\n")
    print(table(results, workers, groups))
    print()
    for name, r in results.items():
        any_w = str(UNLIMITED)
        print(f"{name}: {r['nets']} nets in {r['batches']} batches ({r['mean_nets_per_batch']:.2f} a batch); "
              f"width with workers to spare {times(r['rules']['batches'][any_w]['negotiation_speedup'])} by batches, "
              f"{times(r['rules']['dependence'][any_w]['negotiation_speedup'])} by dependence; "
              f"{100.0 * r['rest'] / r['expansions'] if r['expansions'] else 0:.0f}% of the run's expansions are outside the nets' routing")
    if args.json:
        with open(args.json, "w", encoding="utf-8", newline="\n") as f:
            json.dump(results, f, indent=2)
            f.write("\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
