#!/usr/bin/env python3
"""Summarise an ab.py CSV: per slice and variant the median and range of user CPU seconds, the
ratio of base's median to it, and whether expansions, routed count and session match base."""
import csv, statistics, sys
rows = [r for f in sys.argv[1:] for r in csv.DictReader(open(f))]
slices = list(dict.fromkeys(r["slice"] for r in rows))
for s in slices:
    rs = [r for r in rows if r["slice"] == s and r["user_s"]]
    vs = list(dict.fromkeys(r["variant"] for r in rs))
    ref = vs[0]
    base = [r for r in rs if r["variant"] == ref]
    bm = statistics.median(float(r["user_s"]) for r in base)
    ident = (base[0]["expansions"], base[0]["routed"], base[0]["session"])
    print(f"{s} ({base[0]['expansions']} expansions)")
    for v in vs:
        x = [r for r in rs if r["variant"] == v]
        t = sorted(float(r["user_s"]) for r in x)
        m = statistics.median(t)
        same = all((r["expansions"], r["routed"], r["session"]) == ident for r in x)
        print(f"  {v:14s} n={len(t)} median {m:7.2f} s  range {t[0]:7.2f}..{t[-1]:7.2f}  {bm / m:5.3f}x  output {'identical' if same else 'DIFFERS'}  thp {x[0]['thp_mb']} MB")
