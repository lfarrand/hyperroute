#!/usr/bin/env python3
"""Interleaved A/B timing of router builds. One process at a time, the order of the variants
rotated each round. Appends one CSV row per run: round, slice, variant, wall seconds, user CPU
seconds, expansions, routed, session hash (first line dropped: it holds the file name), peak
resident MB, peak AnonHugePages MB."""
import argparse
import csv
import hashlib
import json
import os
import resource
import subprocess
import sys
import threading
import time

AB = os.path.dirname(os.path.abspath(__file__))
ARGS = json.load(open(os.path.join(AB, "args.json")))
VARIANTS = {
    "base": ("base/hyperroute", {}),
    "thp": ("base/hyperroute", {"GLIBC_TUNABLES": "glibc.malloc.hugetlb=1"}),
    "jemalloc": ("base/hyperroute", {"LD_PRELOAD": "/usr/lib/x86_64-linux-gnu/libjemalloc.so.2"}),
    "clang": ("clang/hyperroute", {}),
    "v3": ("v3/hyperroute", {}),
    "hoist": ("hoist/hyperroute", {}),
    "thp+hoist": ("hoist/hyperroute", {"GLIBC_TUNABLES": "glibc.malloc.hugetlb=1"}),
}
SLICES = {
    "interf_u": ("boards/interf_u.dsn", ARGS["interf_u"]),
    "coldfire-2pass": ("boards/coldfire.dsn", ARGS["coldfire"] + ["--max-iterations", "2", "--no-cleanup", "--repair-rounds", "0"]),
    "video-third": ("boards/video.dsn", ARGS["video"] + ["--only-nets", "@video_nets3.txt"]),
    "coldfire": ("boards/coldfire.dsn", ARGS["coldfire"]),
    "video": ("boards/video.dsn", ARGS["video"]),
}


def run(variant, slice_, tag, build_dir):
    exe, env = VARIANTS[variant]
    exe = os.path.join(build_dir, exe)
    dsn, extra = SLICES[slice_]
    ses = f"/tmp/ab-{tag}.ses"
    rep = f"/tmp/ab-{tag}.json"
    cmd = [exe, "--input", dsn, "--output", ses, "--report", rep, "--threads", "1"] + extra
    e = dict(os.environ)
    for name in ("GLIBC_TUNABLES", "LD_PRELOAD"):
        e.pop(name, None)
    e.update(env)
    r0 = resource.getrusage(resource.RUSAGE_CHILDREN)
    t0 = time.perf_counter()
    p = subprocess.Popen(cmd, cwd=AB, env=e, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    peak = {"rss": 0, "thp": 0}

    def watch():
        while p.poll() is None:
            try:
                for line in open(f"/proc/{p.pid}/smaps_rollup"):
                    if line.startswith("Rss:"):
                        peak["rss"] = max(peak["rss"], int(line.split()[1]))
                    elif line.startswith("AnonHugePages:"):
                        peak["thp"] = max(peak["thp"], int(line.split()[1]))
            except OSError:
                pass
            time.sleep(1.0)

    th = threading.Thread(target=watch, daemon=True)
    th.start()
    rc = p.wait()
    wall = time.perf_counter() - t0
    r1 = resource.getrusage(resource.RUSAGE_CHILDREN)
    th.join()
    # Exit 2 is the router's "routed, but not every connection": a result, not a failure.
    if rc not in (0, 2):
        return [slice_, variant, f"{wall:.3f}", "", "", "", f"exit {rc}", "", ""]
    d = json.load(open(rep))
    body = open(ses, "rb").read().split(b"\n", 1)[1]
    return [slice_, variant, f"{wall:.3f}", f"{r1.ru_utime - r0.ru_utime:.3f}", d["expansions"], d["connections_routed"],
            hashlib.sha256(body).hexdigest()[:16], peak["rss"] // 1024, peak["thp"] // 1024]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build-dir", required=True, type=os.path.abspath)
    ap.add_argument("--variants", required=True)
    ap.add_argument("--slices", required=True)
    ap.add_argument("--rounds", type=int, default=3)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    vs, ss = a.variants.split(","), a.slices.split(",")
    new = not os.path.exists(a.out)
    with open(a.out, "a", newline="") as f:
        w = csv.writer(f)
        if new:
            w.writerow(["round", "slice", "variant", "wall_s", "user_s", "expansions", "routed", "session", "rss_mb", "thp_mb"])
        for r in range(a.rounds):
            for s in ss:
                order = vs[r % len(vs):] + vs[:r % len(vs)]
                for v in order:
                    row = [r] + run(v, s, f"{s}-{v}", a.build_dir)
                    w.writerow(row)
                    f.flush()
                    print(row, file=sys.stderr, flush=True)
    print("done", file=sys.stderr, flush=True)


if __name__ == "__main__":
    main()
