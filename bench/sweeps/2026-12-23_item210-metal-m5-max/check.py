# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare the .ses file of each GPU selection with the CPU file, on actual Metal hardware (plan item 210).

Usage: python3 check.py REPO WORK

WORK holds `hr-metal/` (-DKR_NATIVE_GPU=ON -DKR_GPU_ENGINES=metal), `hr-default/` (no GPU option) and
`kdsns/` (the 29 boards, from `kicad_roundtrip.py prepare` with the Python of KiCad). README.md gives
each step. The runs share the processor cores, so this script makes no speed claim.
"""
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
import subprocess
import sys
import threading

REPO, WORK = map(os.path.abspath, sys.argv[1:3])
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(REPO, "tools"))
import ab_bench as ab  # noqa: E402

CORES = 18
MATRIX = ("ecc83-pp", "StickHub", "interf_u")  # The boards of the HIP check on the RX 9070 XT.
LONG_FIRST = ("haasoscope_pro_max_test", "video", "kit-dev-coldfire-xilinx_5213", "glasgow_revC", "ulx3s",
              "fb_t2q_fresh", "fb_t2q_pairs", "orangecrab_ext_pll", "rp2350_fpga_eensy_prePlane",
              "fb_t2q_human", "fb_t2q_pairs2")
FORCED = {"HR_GPU_VARIANT": "metal-shared"}
ARMS = {
    "default-build": ("hr-default", {}),
    "cpu": ("hr-metal", {"HR_GPU_ENGINE": "cpu"}),
    "auto": ("hr-metal", {}),
    "forced": ("hr-metal", FORCED),
    "forced-verify": ("hr-metal", {**FORCED, "HR_GPU_VERIFY": "1"}),
}
boards = {name: (dsn, rules) for name, dsn, rules in ab.collect_boards(dsn_dir=os.path.join(WORK, "kdsns"))}
free, changed = CORES, threading.Condition()


def sha(data):
    return hashlib.sha256(data).hexdigest()


def run(job):
    global free
    board, threads, arm = job
    dsn, rules = boards[board]
    build, settings = ARMS[arm]
    folder = os.path.join(WORK, "runs", f"{board}-t{threads}-{arm}")
    os.makedirs(folder, exist_ok=True)
    for old in ("board.ses", "board.json"):
        if os.path.exists(os.path.join(folder, old)):
            os.remove(os.path.join(folder, old))
    env = {k: v for k, v in os.environ.items() if not k.startswith("HR_GPU_")}
    with changed:
        changed.wait_for(lambda: free >= threads)
        free -= threads
    try:
        p = subprocess.run([os.path.join(WORK, build, "hyperroute"), "--input", dsn, "--output", "board.ses",
                            "--report", "board.json", "--threads", str(threads), *rules],
                           cwd=folder, env={**env, **settings}, capture_output=True, text=True, timeout=3600)
    finally:
        with changed:
            free += threads
            changed.notify_all()
    row = dict(board=board, threads=threads, arm=arm, exit=p.returncode)
    if p.returncode not in (0, 2):
        return {**row, "stderr_tail": p.stderr[-400:]}
    with open(os.path.join(folder, "board.json"), encoding="utf-8") as f:
        report = json.load(f)
    ses = os.path.join(folder, "board.ses")
    with open(ses, "rb") as f:
        row.update(ses_sha256=sha(f.read()), session_sha256=ab.session_hash(ses))
    return {**row, "expansions": report["expansions"], "routed": report["connections_routed"],
            "connections": report["connections"], "gpu": report["gpu"]}


jobs = [(b, t, a) for b in MATRIX for t in (1, 4, CORES) for a in ARMS]
order = [b for b in LONG_FIRST if b in boards] + [b for b in boards if b not in LONG_FIRST]
jobs += [(b, 4, a) for b in order if b not in MATRIX for a in ("cpu", "forced-verify")]
with ThreadPoolExecutor(CORES) as pool:
    rows = list(pool.map(run, jobs))

cpu = {(r["board"], r["threads"]): r for r in rows if r["arm"] == "cpu"}
with open(os.path.join(REPO, "bench/sweeps/2026-12-22_metal-price-m5-max/inputs.json"), encoding="utf-8") as f:
    earlier = json.load(f)["ses_sha256_cpu_round1"]
failures = []
for r in rows:
    where = f"{r['board']} t{r['threads']} {r['arm']}"
    if r["exit"] not in (0, 2) or "ses_sha256" not in cpu[r["board"], r["threads"]]:
        failures.append(f"{where}: exit {r['exit']} {r.get('stderr_tail', '')}")
        continue
    base = cpu[r["board"], r["threads"]]
    if any(r[k] != base[k] for k in ("ses_sha256", "expansions", "routed")):
        failures.append(f"{where}: not the CPU result")
    status = {"default-build": "not_built", "cpu": "cpu_selected"}.get(r["arm"], "active")
    if r["gpu"]["status"] != status:
        failures.append(f"{where}: GPU status {r['gpu']['status']}, expected {status}")
    if status == "active" and r["gpu"]["workloads"][0]["variant"] != "metal-shared":
        failures.append(f"{where}: variant {r['gpu']['workloads'][0]['variant']}")

inputs = {}
for board, (dsn, _) in boards.items():
    with open(dsn, "rb") as f:
        inputs[board] = sha(f.read().split(b"\n", 1)[1])
device = [r for r in rows if r.get("gpu", {}).get("status") == "active"]
work = [r["gpu"]["workloads"][0] for r in device]
verified = [r["gpu"]["workloads"][0] for r in device if r["arm"] == "forced-verify"]
summary = {
    "boards": len(boards), "runs": len(rows), "device_runs": len(device), "failures": failures,
    "batches": sum(w["batches"] for w in work), "prices_used": sum(w["results_used"] for w in work),
    "prices_verified": sum(w["results_used"] for w in verified),
    "device_runs_with_prices": sum(w["results_used"] > 0 for w in work),
    "boards_with_the_session_of_2026_12_22": sum(
        r.get("session_sha256") == earlier[b] for (b, t), r in cpu.items() if t == 4),
}
with open(os.path.join(HERE, "results.json"), "w", encoding="utf-8") as f:
    json.dump({"summary": summary, "dsn_sha256_without_line_1": inputs, "runs": rows}, f, indent=1)
    f.write("\n")
print(json.dumps(summary, indent=1))
sys.exit(bool(failures))
