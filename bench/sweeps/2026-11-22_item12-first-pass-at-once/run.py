#!/usr/bin/env python3
"""run.py BIN BOARD OUTDIR [extra router args...]: route /tmp/cmp/dsn/BOARD.dsn, print a summary."""
import json, subprocess, sys, time, hashlib, os
bin_, board, out = sys.argv[1:4]
extra = sys.argv[4:]
os.makedirs(out, exist_ok=True)
args = json.load(open(f"/tmp/cmp/dsn/{board}.args.json"))
rep = {"--input": f"/tmp/cmp/dsn/{board}.dsn", "--output": f"{out}/{board}.ses", "--report": f"{out}/{board}.json"}
a = []
i = 0
while i < len(args):
    if args[i] in rep:
        a += [args[i], rep[args[i]]]
    else:
        a += [args[i], args[i + 1]]
    i += 2
t = time.time()
r = subprocess.run([bin_] + a + extra, capture_output=True, text=True)
dt = time.time() - t
open(f"{out}/{board}.err", "w").write(r.stderr)
j = json.load(open(f"{out}/{board}.json"))
ses = [l for l in open(f"{out}/{board}.ses") if board not in l]
h = hashlib.sha256("".join(ses).encode()).hexdigest()[:16]
w = j.get("work", {})
print(json.dumps({"board": board, "exit": r.returncode, "s": round(dt, 1), "ses": h,
                  "routed": j["connections_routed"], "of": j["connections"], "exp": j["expansions"],
                  "searches": j["searches"], "passes": j["iterations"]}))
