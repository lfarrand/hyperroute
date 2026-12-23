# SPDX-License-Identifier: AGPL-3.0-or-later
"""After the timed block: one pass of the default build, and one Metal pass that checks each price it uses.

Usage: python3 post.py REPO WORK

WORK also holds `build-default/`, a Release build without KR_NATIVE_GPU. The script writes WORK/post.json.
"""
import json
import os
import re
import subprocess
import sys

R, N = sys.argv[1], sys.argv[2]
sys.path.insert(0, os.path.join(R, "tools"))
import ab_bench as ab  # noqa: E402

boards = ab.collect_boards(dsn_dir=os.path.join(N, "kdsns"))
out = os.path.join(N, "post")
os.makedirs(out, exist_ok=True)
arms = {
    "default": (os.path.join(N, "build-default", "hyperroute"), {}),
    "metal-verify": (os.path.join(N, "build-native", "hyperroute"), {"HR_GPU_ENGINE": "metal", "HR_GPU_VERIFY": "1"}),
}
rows = []
for name, dsn, rules in boards:
    for arm, (exe, extra) in arms.items():
        ses = os.path.join(out, f"{name}-{arm}.ses")
        rep = os.path.join(out, f"{name}-{arm}.json")
        env = {k: v for k, v in os.environ.items() if not k.startswith("HR_GPU_")}
        env.update(extra)
        p = subprocess.run([exe, "--input", dsn, "--output", ses, "--report", rep, *rules],
                           capture_output=True, text=True, env=env, timeout=3600)
        row = dict(board=name, arm=arm, exit=p.returncode)
        if p.returncode in (0, 2):
            with open(rep) as f:
                st = json.load(f)
            row.update(session_sha256=ab.session_hash(ses), expansions=st["expansions"], searches=st["searches"],
                       connections=st["connections"], connections_routed=st["connections_routed"],
                       workers=st["workers"], stopped_early=st["stopped_early"])
        else:
            row["stderr_tail"] = p.stderr[-400:]
        m = re.search(r"native GPU prices (\d+) batches, (\d+) consumed", p.stderr)
        if m:
            row.update(batches=int(m.group(1)), consumed=int(m.group(2)))
        row["device"] = "HyperRoute GPU metal on " in p.stderr
        rows.append(row)
        print(json.dumps(row), flush=True)
with open(os.path.join(N, "post.json"), "w") as f:
    json.dump(rows, f, indent=1)
