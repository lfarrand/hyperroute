#!/usr/bin/env python3
"""Route a set of KiCad boards with kicad-router and score them with KiCad's own DRC.

Usage:
  python3 tools/bench.py --router build/kicad-router [--out bench-out] [--json results.json] BOARD.kicad_pcb...
  python3 tools/bench.py --router build/kicad-router --demos     # KiCad's bundled demo boards
  python3 tools/bench.py --router build/kicad-router --demos -- --time-limit-s 600   # extra router options

Each board is copied, stripped of tracks/vias/copper pours, exported to DSN, routed,
imported back and checked with `kicad-cli pcb drc`. Originals are never modified.
Violations are reported relative to the unrouted copy, so pre-existing issues are not
counted against the router.
"""
import argparse
import glob
import json
import os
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


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--router", required=True)
    ap.add_argument("--out", default="bench-out")
    ap.add_argument("--json")
    ap.add_argument("--demos", action="store_true")
    ap.add_argument("--timeout", type=int, default=1800)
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
        try:
            proc = subprocess.run([sys.executable, os.path.join(HERE, "kicad_roundtrip.py"), "run", board, args.out,
                                   args.router] + args.router_args, capture_output=True, text=True, timeout=args.timeout)
            line = [l for l in proc.stdout.splitlines() if l.startswith("{")]
            rows.append(json.loads(line[-1]) if line else {"board": os.path.basename(board), "error": proc.stderr[-500:]})
        except subprocess.TimeoutExpired:
            rows.append({"board": os.path.basename(board), "error": "timeout"})
    print("| board | routed | nets complete | time (s) | KiCad DRC new violations | unconnected after |")
    print("|---|---|---|---|---|---|")
    for r in rows:
        if "error" in r:
            print(f"| {r['board']} | error: {r['error'][:60]} | | | | |")
            continue
        ro, d, base = r.get("router", {}), r.get("drc", {}), r["unrouted_baseline"]
        new_v = (d.get("violations", 0) - base["violations"]) if d else "n/a"
        types = {k: v - base["violation_types"].get(k, 0) for k, v in d.get("violation_types", {}).items()
                 if v - base["violation_types"].get(k, 0) > 0}
        print(f"| {r['board']} | {ro.get('connections_routed')}/{ro.get('connections')} | "
              f"{ro.get('nets_complete')}/{ro.get('nets_to_route')} | {ro.get('seconds', 0):.2f} | "
              f"{new_v}{' ' + json.dumps(types) if types else ''} | {d.get('unconnected')} |")
    if args.json:
        with open(args.json, "w") as f:
            json.dump(rows, f, indent=2)
    return 0


if __name__ == "__main__":
    sys.exit(main())
