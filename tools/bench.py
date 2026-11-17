#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Route a set of KiCad boards with kicad-router and score them with KiCad's own DRC.

Usage:
  python3 tools/bench.py --router build/kicad-router [--out bench-out] [--json results.json] BOARD.kicad_pcb...
  python3 tools/bench.py --router build/kicad-router --demos     # KiCad's bundled demo boards
  python3 tools/bench.py --router build/kicad-router --demos -- --time-limit-s 600   # extra router options
  python3 tools/bench.py --router build/kicad-router --router freerouting-2.2.4.jar --demos   # compare with Freerouting

Each board is copied, stripped of tracks/vias/copper pours, exported to DSN, routed,
imported back and checked with `kicad-cli pcb drc`. Originals are never modified.
Violations are reported relative to the unrouted copy, so pre-existing issues are not
counted against the router.
"""
import argparse
import glob
import json
import os
import signal
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DEMOS = ["ecc83/ecc83-pp", "interf_u/interf_u", "pic_programmer/pic_programmer", "stickhub/StickHub",
         "multichannel/multichannel_mixer-unrouted", "complex_hierarchy/complex_hierarchy",
         "kit-dev-coldfire-xilinx_5213/kit-dev-coldfire-xilinx_5213", "video/video"]


def demo_boards():
    for root in ("/usr/share/kicad/demos", "/usr/local/share/kicad/demos",
                 "C:/Program Files/KiCad/10.0/share/kicad/demos",
                 "/Applications/KiCad/KiCad.app/Contents/SharedSupport/demos"):
        if os.path.isdir(root):
            return [os.path.join(root, d + ".kicad_pcb") for d in DEMOS if os.path.exists(os.path.join(root, d + ".kicad_pcb"))]
    return []


def run_tree(cmd, timeout):
    """Run cmd in its own process group; on timeout kill the whole tree (router included).

    Returns (returncode, stdout, stderr), with returncode None on timeout.
    """
    kwargs = {"stdout": subprocess.PIPE, "stderr": subprocess.PIPE, "text": True}
    if os.name == "nt":
        kwargs["creationflags"] = subprocess.CREATE_NEW_PROCESS_GROUP
    else:
        kwargs["start_new_session"] = True
    proc = subprocess.Popen(cmd, **kwargs)
    try:
        out, err = proc.communicate(timeout=timeout)
        return proc.returncode, out, err
    except subprocess.TimeoutExpired:
        if os.name == "nt":
            subprocess.run(["taskkill", "/T", "/F", "/PID", str(proc.pid)], capture_output=True)
        else:
            os.killpg(proc.pid, signal.SIGKILL)
        proc.communicate()
        return None, "", ""


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--router", required=True, action="append",
                    help="kicad-router binary, or a Freerouting .jar; repeat to compare routers")
    ap.add_argument("--out", default="bench-out")
    ap.add_argument("--json")
    ap.add_argument("--demos", action="store_true")
    ap.add_argument("--timeout", type=int, default=1800)
    ap.add_argument("--keep-pours", action="store_true",
                    help="keep copper pours and leave their nets to them (zones refilled before DRC)")
    ap.add_argument("boards", nargs="*")
    argv = sys.argv[1:]
    router_args = []
    if "--" in argv:
        cut = argv.index("--")
        argv, router_args = argv[:cut], argv[cut + 1:]
    args = ap.parse_args(argv)
    args.router_args = router_args
    boards = list(args.boards) + (demo_boards() if args.demos else [])
    if not boards:
        ap.error("no boards given (pass paths or --demos)")
    rows = []
    for board in boards:
        for router in args.router:
            label = os.path.splitext(os.path.basename(router))[0]
            outdir = os.path.join(args.out, label) if len(args.router) > 1 else args.out
            extra = args.router_args if not router.lower().endswith(".jar") else []
            if args.keep_pours:
                extra = ["--keep-pours"] + extra
            cmd = [sys.executable, os.path.join(HERE, "kicad_roundtrip.py"), "run", board, outdir, router] + extra
            code, out, err = run_tree(cmd, args.timeout)
            if code is None:
                rows.append({"board": os.path.basename(board), "label": label, "error": "timeout"})
                continue
            line = [l for l in out.splitlines() if l.startswith("{")]
            row = json.loads(line[-1]) if line else {"board": os.path.basename(board), "error": err[-500:]}
            row["label"] = label
            rows.append(row)
    print("| board | router | routed | nets complete | time (s) | KiCad DRC new violations | unconnected after |")
    print("|---|---|---|---|---|---|---|")
    for r in rows:
        if "error" in r:
            print(f"| {r['board']} | {r.get('label', '')} | error: {r['error'][:60]} | | | | |")
            continue
        ro, d = r.get("router", {}), r.get("drc", {})
        new = r.get("new_violations", [])
        new_v = len(new)
        types = {}
        for sig in new:  # count by type, from violations matched by identity
            t = sig.split("|", 1)[0]
            types[t] = types.get(t, 0) + 1
        nets = f"{ro.get('nets_complete')}/{ro.get('nets_to_route')}" if ro.get("nets_to_route") is not None else "n/a"
        print(f"| {r['board']} | {r.get('label', '')} | {ro.get('connections_routed')}/{ro.get('connections')} | "
              f"{nets} | {ro.get('seconds', 0):.2f} | "
              f"{new_v}{' ' + json.dumps(types) if types else ''} | {d.get('unconnected')} |")
    if args.json:
        with open(args.json, "w") as f:
            json.dump(rows, f, indent=2)
    return 0


if __name__ == "__main__":
    sys.exit(main())
