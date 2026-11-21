#!/usr/bin/env python3
"""Summarise an ab.py CSV: per slice and variant the median and range of user CPU seconds, the
ratio of base's median to it, and whether expansions, routed count and session match base.
The reference is the variant named `base`, wherever its rows stand in the file. A run that
failed (ab.py writes it with no time) is counted and shown, never dropped silently; a slice
with no timed `base` run is an error. Exits 1 if any run failed or any slice had no base."""
import csv, statistics, sys

BASE = "base"


def main(paths):
    rows = []
    for path in paths:
        with open(path, newline="") as f:
            rows.extend(csv.DictReader(f))
    if not rows:
        print("no rows to summarize", file=sys.stderr)
        return 1
    bad = False
    for s in dict.fromkeys(r["slice"] for r in rows):
        every = [r for r in rows if r["slice"] == s]
        timed = [r for r in every if r["user_s"]]
        failed = len(every) - len(timed)
        base = [r for r in timed if r["variant"] == BASE]
        if not base:
            print(f"{s}: no timed `{BASE}` run ({len(every)} rows, {failed} failed): no summary")
            bad = True
            continue
        bm = statistics.median(float(r["user_s"]) for r in base)
        ident = (base[0]["expansions"], base[0]["routed"], base[0]["session"])
        print(f"{s} ({base[0]['expansions']} expansions)")
        for v in dict.fromkeys(r["variant"] for r in every):
            x = [r for r in timed if r["variant"] == v]
            lost = sum(1 for r in every if r["variant"] == v) - len(x)
            note = f"  FAILED RUNS: {lost}" if lost else ""
            if not x:
                print(f"  {v:14s} n=0{note}")
                continue
            t = sorted(float(r["user_s"]) for r in x)
            m = statistics.median(t)
            same = all((r["expansions"], r["routed"], r["session"]) == ident for r in x)
            print(f"  {v:14s} n={len(t)} median {m:7.2f} s  range {t[0]:7.2f}..{t[-1]:7.2f}  {bm / m:5.3f}x  "
                  f"output {'identical' if same else 'DIFFERS'}  thp {x[0]['thp_mb']} MB{note}")
        bad = bad or failed > 0
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
