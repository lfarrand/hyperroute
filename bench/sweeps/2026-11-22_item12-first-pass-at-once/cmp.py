#!/usr/bin/env python3
"""cmp.py DIR_A DIR_B: per board, compare sessions (minus lines naming the file) and reports
(minus what depends on the clock, the thread count and the option itself)."""
import json, sys, os, hashlib
a, b = sys.argv[1:3]
TIMING = {"seconds", "stamp_seconds", "conflict_seconds", "worker_busy_seconds", "pool_stolen", "pool_tasks",
          "input", "output", "large_pages", "at_once_nets"}
def strip(x, path=""):
    if isinstance(x, dict):
        return {k: strip(v, path + "/" + k) for k, v in x.items() if k not in TIMING and not k.endswith("_seconds")}
    if isinstance(x, list):
        return [strip(v, path) for v in x]
    return x
def diff(x, y, path, out):
    if type(x) != type(y): out.append(path); return
    if isinstance(x, dict):
        for k in sorted(set(x) | set(y)):
            if k not in x or k not in y: out.append(path + "/" + k)
            else: diff(x[k], y[k], path + "/" + k, out)
    elif isinstance(x, list):
        if len(x) != len(y): out.append(path + "[len]"); return
        for i, (u, v) in enumerate(zip(x, y)): diff(u, v, "%s[%d]" % (path, i), out)
    elif x != y: out.append("%s: %r != %r" % (path, x, y))
bad = 0
for f in sorted(os.listdir(a)):
    if not f.endswith(".ses") or not os.path.exists(os.path.join(b, f)): continue
    board = f[:-4]
    sa = [l for l in open(os.path.join(a, f)) if board not in l]
    sb = [l for l in open(os.path.join(b, f)) if board not in l]
    ja, jb = (json.load(open(os.path.join(d, board + ".json"))) for d in (a, b))
    out = []
    diff(strip(ja), strip(jb), "", out)
    same = sa == sb
    bad += (not same) or (ja["expansions"] != jb["expansions"])
    print("%-32s session %s  expansions %d %s %d  routed %d/%d  at-once nets %d  report diffs %d %s" % (
        board, "SAME" if same else "DIFFERENT", ja["expansions"], "==" if ja["expansions"] == jb["expansions"] else "!=",
        jb["expansions"], jb["connections_routed"], jb["connections"], sum(p.get("at_once_nets", 0) for p in jb["phases"]),
        len(out), out[:4] if out else ""))
sys.exit(1 if bad else 0)
