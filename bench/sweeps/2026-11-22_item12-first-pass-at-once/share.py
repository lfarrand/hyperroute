#!/usr/bin/env python3
"""share.py REPORT...: the first negotiation pass's share of the work, per report."""
import json, sys
print("| board | pass 1 exp | negotiation exp | all exp | pass 1 / negotiation | pass 1 / all | pass-1 batches | nets | solo reroutes | pass 1 s / negotiation s / all s (this machine) |")
print("|---|---:|---:|---:|---:|---:|---:|---:|---:|---|")
for f in sys.argv[1:]:
    j = json.load(open(f))
    ph = j["phases"]
    ex = lambda p: p["expansions"]  # coarse ones included
    neg = [p for p in ph if p["phase"].startswith("negotiate ")]
    p1 = neg[0]
    n, a = sum(map(ex, neg)), sum(map(ex, ph))
    print("| `%s` | %s | %s | %s | %.1f%% | %.1f%% | %d | %d | %d | %.2f / %.2f / %.2f |" % (
        f.split("/")[-1][:-5], f"{ex(p1):,}", f"{n:,}", f"{a:,}", 100 * ex(p1) / n, 100 * ex(p1) / a, p1["batches"], p1["batched_nets"],
        p1["solo_reroutes"], p1["seconds"], sum(p["seconds"] for p in neg), sum(p["seconds"] for p in ph)))
