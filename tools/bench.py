#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Route a set of KiCad boards with one or more routers and score them all with KiCad's own DRC.

Usage:
  python3 tools/bench.py --router build/hyperroute [--out bench-out] [--json results.json] BOARD.kicad_pcb...
  python3 tools/bench.py --router build/hyperroute --demos     # KiCad's bundled demo boards
  python3 tools/bench.py --router build/hyperroute --demos -- --time-limit-s 600   # extra hyperroute options
  # compare routers (same boards, same time cap, same scoring):
  KR_JAVA=/usr/lib/jvm/java-25-openjdk-amd64/bin/java python3 tools/bench.py --demos --route-timeout 1200 \
      --router build/hyperroute --router freerouting-2.5.0.jar \
      --router "fastroute=/opt/fastroute/fastroute -de {dsn} -do {ses} --max-time=1150"

Thread sweep: route one board at several thread counts (hyperroute only); each count is its own
column, and a sweep table follows:
  python3 tools/bench.py --router build/hyperroute --threads 1,2,4,8,16 path/to/video.kicad_pcb

Every row records the round-trip stages separately (`stages`: export, route, import, drc, plus
the bench-only baseline_drc and score), and the stage table shows them.

Other routers at their latest versions: `python3 tools/other_routers.py update DIR`, then pass
`--others DIR/routers.json` (see docs/OTHER_ROUTERS.md).

A router is the hyperroute binary, a Freerouting .jar, or a command template with {dsn} and
{ses} placeholders for any other DSN -> SES router; prefix it with LABEL= to name its column.

Each board is copied, stripped of tracks/vias/copper pours, exported to DSN, routed,
imported back and checked with `kicad-cli pcb drc`. Originals are never modified.
Every router is scored the same way: routed connections are the stripped board's unconnected
items minus those left after import, and violations are reported relative to the unrouted
copy, so pre-existing issues are not counted against any router.
"""
import argparse
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from kicad_roundtrip import round_trip_share, router_kind, run_tree, split_label  # noqa: E402
import other_routers  # noqa: E402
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


def violation_types(signatures):
    types = {}
    for sig in signatures:  # count by type, from violations matched by identity
        t = sig.split("|", 1)[0]
        types[t] = types.get(t, 0) + 1
    return types


def table(rows):
    """Markdown results table plus one total line per router. A board a router failed on
    counts as nothing routed, against the connections the other routers saw there, so every
    router's total is over the same work."""
    out = ["| board | router | routed (KiCad) | % | time (s) | vias | track (mm) | new DRC violations |",
           "|---|---|---|---|---|---|---|---|"]
    board_conns = {}
    for r in rows:
        if "score" in r and "error" not in r:
            board_conns[r.get("board")] = max(board_conns.get(r.get("board"), 0), r["score"]["connections"])
    totals = {}
    for r in rows:
        label = r.get("label", "")
        t = totals.setdefault(label, {"routed": 0, "boards": set(), "seconds": 0.0, "violations": 0, "failed": 0})
        t["boards"].add(r.get("board"))
        if "error" in r or "score" not in r:
            t["failed"] += 1
            out.append(f"| {r.get('board', '')} | {label} | {r.get('error', 'no result')[:60]} | | "
                       f"{r.get('route_seconds', 0):.1f} | | | |")
            continue
        sc, cu = r["score"], r.get("copper", {})
        new = r.get("new_violations", [])
        types = violation_types(new)
        t["routed"] += sc["routed"]
        t["seconds"] += r.get("route_seconds", 0)
        t["violations"] += len(new)
        cap = " (cap)" if r.get("timed_out") else ""
        out.append(f"| {r['board']} | {label} | {sc['routed']}/{sc['connections']} | {sc['percent']:.1f} | "
                   f"{r.get('route_seconds', 0):.2f}{cap} | {cu.get('vias', '')} | {cu.get('track_mm', '')} | "
                   f"{len(new)}{' ' + json.dumps(types) if types else ''} |")
    out.append("")
    out.append("| router | boards scored | routed (KiCad) | total time (s) | new DRC violations |")
    out.append("|---|---|---|---|---|")
    for label, t in totals.items():
        conns = sum(board_conns.get(b, 0) for b in t["boards"])
        pct = 100.0 * t["routed"] / conns if conns else 0.0
        n = len(t["boards"])
        out.append(f"| {label} | {n - t['failed']}/{n} | {t['routed']}/{conns} "
                   f"({pct:.1f}%) | {t['seconds']:.1f} | {t['violations']} |")
    out.append("")
    out.append("A board without a result counts as nothing routed; times count the boards with a result.")
    return "\n".join(out)


STAGES = ("export", "route", "import", "drc")


def stage_table(rows):
    """Markdown table of the round-trip stages per board and router: what a user's run costs
    beyond routing, and that cost as a share of the end-to-end run."""
    out = ["| board | router | export (s) | route (s) | import (s) | DRC (s) | outside the router |",
           "|---|---|---|---|---|---|---|"]
    for r in rows:
        st = r.get("stages") or {}
        share = round_trip_share(st)
        cells = [f"{st[k]:.2f}" if k in st else "" for k in STAGES]
        out.append(f"| {r.get('board', '')} | {r.get('label', '')} | " + " | ".join(cells) +
                   f" | {'' if share is None else f'{100 * share:.0f}%'} |")
    return "\n".join(out)


def parse_threads(text):
    """'1,2,4' -> [1, 2, 4]: distinct positive counts, in the order given."""
    out = []
    for part in text.split(","):
        part = part.strip()
        if not part.isdigit() or int(part) < 1:
            raise argparse.ArgumentTypeError(f"--threads takes positive integers separated by commas, not '{text}'")
        if int(part) not in out:
            out.append(int(part))
    return out


def sweep_table(rows):
    """Markdown table of a thread sweep: per board and router, each thread count's route time
    (whole process, and the router's own), its speed-up over that router's first count, and
    the work, which must not change with the thread count."""
    out = ["| board | router | threads | route (s) | router (s) | speed-up | expansions | routed |",
           "|---|---|---|---|---|---|---|---|"]
    first = {}
    for r in rows:
        if "threads" not in r:
            continue
        rep_ = r.get("router") or {}
        secs = rep_.get("seconds")
        key = (r.get("board"), r.get("sweep_router", ""))  # each router is its own baseline
        if first.get(key) is None:  # the first count with a result is the base
            first[key] = secs
        base = first[key]
        speed = f"{base / secs:.2f}x" if secs and base else ""
        sc = r.get("score") or {}
        out.append(f"| {r.get('board', '')} | {r.get('sweep_router', '')} | {r['threads']} | "
                   f"{r.get('route_seconds', 0):.2f} | "
                   f"{'' if secs is None else f'{secs:.2f}'} | {speed} | {rep_.get('expansions', '')} | "
                   f"{sc.get('routed', '')}/{sc.get('connections', '')} |")
    return "\n".join(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--others", metavar="ROUTERS.json",
                    help="also run the routers in this manifest (written by tools/other_routers.py update)")
    ap.add_argument("--router", action="append", default=[],
                    help="hyperroute binary, Freerouting .jar, or [LABEL=]template with {dsn} {ses}; repeatable")
    ap.add_argument("--out", default="bench-out")
    ap.add_argument("--json")
    ap.add_argument("--md", help="also write the results table to this file")
    ap.add_argument("--demos", action="store_true")
    ap.add_argument("--route-timeout", type=float, default=None,
                    help="wall-clock cap per router run, seconds (a session already on disk is still scored)")
    ap.add_argument("--timeout", type=int, default=None,
                    help="cap for the whole prepare/route/DRC step per board (default: route timeout + 900 s, or 1800 s)")
    ap.add_argument("--keep-pours", action="store_true",
                    help="keep copper pours and leave their nets to them (zones refilled before DRC)")
    ap.add_argument("--threads", type=parse_threads, metavar="N,N,...",
                    help="thread sweep: route with each of these thread counts (hyperroute only), e.g. 1,2,4,8,16")
    ap.add_argument("boards", nargs="*")
    argv = sys.argv[1:]
    router_args = []
    if "--" in argv:
        cut = argv.index("--")
        argv, router_args = argv[:cut], argv[cut + 1:]
    args = ap.parse_args(argv)
    args.router_args = router_args
    outer = args.timeout or ((args.route_timeout + 900) if args.route_timeout else 1800)
    boards = list(args.boards) + (demo_boards() if args.demos else [])
    if not boards:
        ap.error("no boards given (pass paths or --demos)")
    routers = [split_label(spec) for spec in args.router]
    versions = {}
    if args.others:
        # A router that keeps its best result gets a limit just inside the cap.
        limit = max(1, int(args.route_timeout or 3600) - 10)
        for label, spec, version in other_routers.load_manifest(args.others, limit):
            routers.append((label, spec))
            versions[label] = version
    if not routers:
        ap.error("no routers: pass --router and/or --others")
    if args.threads:
        if any(router_kind(r) != "hyperroute" for _, r in routers):
            ap.error("--threads sweeps hyperroute only")
        if "--threads" in args.router_args:
            ap.error("--threads is set by the sweep; don't pass it after --")
        routers = [(f"{label}-t{t}", router, (label, t)) for label, router in routers for t in args.threads]
    else:
        routers = [(label, router, None) for label, router in routers]
    labels = [label for label, _, _ in routers]
    if len(set(labels)) != len(labels):
        ap.error("two routers share a label; name them with LABEL=")
    rows = []
    for board in boards:
        for label, router, sweep in routers:
            threads = sweep[1] if sweep else None
            outdir = os.path.join(args.out, label) if len(routers) > 1 else args.out
            extra = args.router_args if router_kind(router) == "hyperroute" else []
            if threads:
                extra = extra + ["--threads", str(threads)]
            if args.keep_pours:
                extra = ["--keep-pours"] + extra
            if args.route_timeout:
                extra = ["--route-timeout", str(args.route_timeout)] + extra
            cmd = [sys.executable, os.path.join(HERE, "kicad_roundtrip.py"), "run", board, outdir, router] + extra
            code, out, err = run_tree(cmd, outer)
            name = os.path.splitext(os.path.basename(board))[0]
            if code is None:  # the whole-board cap: still recorded, with its version, like any row
                row = {"board": name, "error": "timeout", "route_seconds": outer}
            else:
                line = [l for l in out.splitlines() if l.startswith("{")]
                row = json.loads(line[-1]) if line else {"board": name, "error": (err or "")[-500:] or f"exit {code}"}
            row["label"] = label
            if sweep:
                row["sweep_router"], row["threads"] = sweep
            if label in versions:
                row["router_version"] = versions[label]
            rows.append(row)
            print(f"{name} / {label}: " + (row.get("error") or f"{row['score']['routed']}/{row['score']['connections']} "
                                          f"in {row.get('route_seconds', 0):.1f}s"), file=sys.stderr, flush=True)
            if args.json:  # write as we go, so a long run that is interrupted keeps its results
                with open(args.json, "w", encoding="utf-8") as f:
                    json.dump(rows, f, indent=2)
    md = table(rows) + "\n\n" + stage_table(rows)
    if args.threads:
        md += "\n\n" + sweep_table(rows)
    print(md)
    if args.md:
        with open(args.md, "w", encoding="utf-8") as f:
            f.write(md + "\n")
    if args.json:
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump(rows, f, indent=2)
    return 0


if __name__ == "__main__":
    sys.exit(main())
