# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check a native GPU phase profile against the route from its exact input."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "tools"))
from ab_bench import session_hash


def counters(line):
    return {k: float(v) if any(c in v.lower() for c in ".e") else int(v)
            for k, v in re.findall(r"([a-z_]+)=([\d.eE+-]+)", line)}


def main():
    p = argparse.ArgumentParser()
    p.add_argument("profile", type=Path, help="stem of .log, .json and .ses")
    p.add_argument("control", type=Path, help="stem of reference .json and .ses")
    p.add_argument("dsn", type=Path)
    p.add_argument("executable", type=Path)
    p.add_argument("module", type=Path)
    p.add_argument("output", type=Path)
    p.add_argument("--mac-sample", type=Path, help="macOS sample report for the same process")
    args = p.parse_args()
    raw = args.profile.with_suffix(".log").read_text()
    reports = [json.loads(stem.with_suffix(".json").read_text()) for stem in (args.profile, args.control)]
    keys = ("connections", "connections_routed", "expansions", "searches")
    metrics = {k: reports[0][k] for k in keys}
    if metrics != {k: reports[1][k] for k in keys}:
        raise ValueError("profiled route work differs from control")
    metrics["session"] = session_hash(args.profile.with_suffix(".ses"))
    if metrics["session"] != session_hash(args.control.with_suffix(".ses")):
        raise ValueError("profiled copper differs from control")
    phases = [dict(phase=m[1], **counters(m[2]))
              for m in re.finditer(r"^native GPU phase (.*?) \| (.*)$", raw, re.M)]
    # The engine opens during static build, after the setup phase.
    phase_names = [p["phase"] for p in reports[0]["phases"]]
    if [p["phase"] for p in phases] != phase_names[phase_names.index("static build"):]:
        raise ValueError("missing GPU phase profile")
    totals = {k: sum(p[k] for p in phases) for k in phases[0] if k != "phase"}
    device = counters(re.search(r"^native (?:Metal|HIP) device (.*)$", raw, re.M)[1])
    if (device["launches"] != totals["batches"] or device["samples"] != (device["launches"] + 31) // 32
            or device.get("complete", 1) != 1 or totals["batches"] + totals["busy"] != totals["eligible"]):
        raise ValueError("incomplete device profile")
    actual = re.search(r"native GPU prices (\d+) batches, (\d+) consumed", raw)
    if (totals["batches"], totals["consumed"]) != tuple(map(int, actual.groups())):
        raise ValueError("phase counters differ from complete router counters")
    data = dict(metrics=metrics, host_totals=totals, device=device, phases=phases,
                sha256={k: hashlib.sha256(getattr(args, k).read_bytes()).hexdigest()
                        for k in ("dsn", "executable", "module")})
    if args.mac_sample:
        sample = args.mac_sample.read_text()
        collapsed = sample.split("Sort by top of stack, same collapsed (when >= 5):")[1].split("Binary images")[0]
        rows = [dict(function=m[1], image=m[2], samples=int(m[3]))
                for m in re.finditer(r"^ +(.+?)  \(in ([^)]+)\) +(\d+) *$", collapsed, re.M)]
        data["stack_sample"] = dict(main_thread_samples=int(re.search(r"(\d+) Thread_\d+: Main Thread", sample)[1]),
                                    collapsed_leaf_counts_at_least_five=rows)
    args.output.write_text(json.dumps(data, indent=2) + "\n")


if __name__ == "__main__":
    main()
