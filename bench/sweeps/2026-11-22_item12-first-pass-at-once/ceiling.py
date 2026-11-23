#!/usr/bin/env python3
"""ceiling.py REPORT...: what routing pass 1 at once can give, in expansions, from a --profile-nets report.
Pass 1 as it runs today is a list of batches, each taking as long as its biggest net with workers
to spare; at once it is the pass's nets on W workers (longest net first onto the least loaded)."""
import json, sys, heapq
W = [2, 4, 8, 16, 32]
print("| board | nets | pass 1 | biggest net | today's batches | " + " | ".join("%d workers" % w for w in W) + " | negotiation at 8 | whole run at 8 |")
print("|---|---:|---:|---:|---:|" + "---:|" * len(W) + "---:|---:|")
for f in sys.argv[1:]:
    f, _, tot_f = f.partition(":")  # PROFILE[:REPORT_FOR_TOTALS] (a profile run cut short by a time limit)
    j = json.load(open(f)); ph = json.load(open(tot_f or f))["phases"]
    ex = lambda p: p["expansions"]
    neg = [p for p in ph if p["phase"].startswith("negotiate ")]
    p1 = [p for p in j["phases"] if p["phase"] == "negotiate 1"][0]; assert p1["expansions"] == neg[0]["expansions"]; cols = p1["net_columns"]; nets = [dict(zip(cols, r)) for r in p1["nets"]]
    cost = [n["expansions"] for n in nets]; solo = sum(n["solo_expansions"] for n in nets)
    tot = sum(cost) + solo
    by_batch = {}
    for n in nets: by_batch[n["batch"]] = max(by_batch.get(n["batch"], 0), n["expansions"])
    today = sum(by_batch.values()) + solo
    def span(w):
        h = [0] * w
        for c in sorted(cost, reverse=True): heapq.heappush(h, heapq.heappop(h) + c)
        return max(h) + solo
    n_all, a_all = sum(map(ex, neg)), sum(map(ex, ph))
    s8 = span(8)
    print("| `%s` | %d | %s | %s (%.0f%%) | %.2fx | %s | %.2fx | %.2fx |" % (
        f.split("/")[-1][:-5], len(nets), f"{tot:,}", f"{max(cost):,}", 100 * max(cost) / tot, tot / today,
        " | ".join("%.2fx" % (tot / span(w)) for w in W), n_all / (n_all - tot + s8), a_all / (a_all - tot + s8)))
