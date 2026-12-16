#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Screen: can an open connection be made by rerouting it together with the nets in its way?

Run with KiCad's Python, after `tools/bench.py --explain-unrouted --out BENCH_OUT_DIR`:
  probe_reroute.py [--resume-only] BENCH_OUT_DIR PROBE_DIR ROUTER OUT.json BOARD.kicad_pcb [BOARD.kicad_pcb ...]

No router source is changed. Each probe is one more run of the same router through the same
round trip the benchmark uses (`kicad_roundtrip.run`: strip, export, route, import, KiCad DRC),
started from the session the benchmark left (`--initial-session BOARD.ses`), so that every net
it does not name keeps its copper exactly:

  resume       no net is removed. The incomplete nets are tried again on the finished board.
  pad NET PAD  `--only-nets NET --reroute-nets NET,<the nets --explain-unrouted named as in the
               way of PAD>`: those nets are removed and routed again together; nothing else moves.
  all          `--reroute-nets` with every incomplete net and every net named as in a way.

`--resume-only` runs the first probe alone.

A probe counts for the connection only by KiCad's count and KiCad's DRC, which this script
records as it finds them. It is a screen of whether a local reroute exists, not a fix.
"""
import hashlib
import json
import os
from pathlib import Path
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "tools"))
import kicad_roundtrip as rt  # noqa: E402

ROUTE_TIMEOUT_S = 1800


def sha256(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def dsn_body_sha256(path):
    """SHA-256 of a DSN after its first line, which holds the path KiCad exported it to."""
    return hashlib.sha256(Path(path).read_bytes().split(b"\n", 1)[1]).hexdigest()


def probe(board_path, name, base_dir, probe_dir, router, label, only=None, reroute=()):
    outdir = Path(probe_dir) / name / label
    outdir.mkdir(parents=True, exist_ok=True)
    extra = ["--initial-session", str(Path(base_dir) / (name + ".ses"))]
    if only is not None:
        extra += ["--only-nets", "@" + write_list(outdir / "only-nets.txt", [only])]
    if reroute:
        extra += ["--reroute-nets", "@" + write_list(outdir / "reroute-nets.txt", reroute)]
    result = rt.run(board_path, str(outdir), router, extra, route_timeout=ROUTE_TIMEOUT_S)
    row = dict(board=name, probe=label, only_net=only, rerouted=list(reroute),
               router_exit=result.get("router_exit"), timed_out=result.get("timed_out"))
    if "error" in result:
        row["error"] = result["error"]
        row["router_stderr"] = result.get("router_stderr")
        return row
    report = result.get("router") or {}
    row.update(score=result["score"], new_violations=len(result["new_violations"]),
               new_violation_types=sorted({v.get("type", "?") for v in result["new_violations"]}),
               open_by_net=result["drc"].get("unconnected_nets", {}),
               copper=result["copper"],
               router={k: report.get(k) for k in (
                   "connections", "connections_routed", "connections_existing", "nets_not_selected",
                   "expansions", "stopped_early", "nets_dropped_by_verifier", "notes")},
               existing_violations=len(report.get("existing_violations") or []),
               dsn_body_same_as_benchmark=(dsn_body_sha256(outdir / (name + ".dsn"))
                                           == dsn_body_sha256(Path(base_dir) / (name + ".dsn"))),
               ses_sha256=sha256(outdir / (name + ".ses")))
    return row


def write_list(path, nets):
    path.write_text("".join(net + "\n" for net in nets), encoding="utf-8")
    return str(path)


def board_probes(board_path, base_dir, probe_dir, router, resume_only):
    name = os.path.splitext(os.path.basename(board_path))[0]
    report = json.loads((Path(base_dir) / (name + ".route.json")).read_text(encoding="utf-8"))
    rows = [probe(board_path, name, base_dir, probe_dir, router, "resume")]
    if resume_only:
        print(json.dumps({k: rows[0].get(k) for k in ("board", "probe", "score", "new_violations", "error")}),
              flush=True)
        return rows
    everything = []
    for index, detail in enumerate(report.get("unrouted_details") or [], 1):
        for e in detail.get("explain") or []:
            in_way = [b["net"] for b in e.get("blockers") or []]
            nets = [detail["net"]] + [n for n in in_way if n != detail["net"]]
            everything += [n for n in nets if n not in everything]
            label = "pad-%02d-%s" % (index, "".join(c if c.isalnum() else "_" for c in e["pad"]))
            row = probe(board_path, name, base_dir, probe_dir, router, label, only=detail["net"], reroute=nets)
            row.update(net=detail["net"], pad=e["pad"])
            rows.append(row)
            print(json.dumps({k: row.get(k) for k in ("board", "probe", "score", "new_violations", "error")}),
                  flush=True)
    rows.append(probe(board_path, name, base_dir, probe_dir, router, "all", reroute=everything))
    return rows


def main(argv):
    resume_only = len(argv) > 1 and argv[1] == "--resume-only"
    if resume_only:
        del argv[1]
    if len(argv) < 6:
        print(__doc__, file=sys.stderr)
        return 64
    base_dir, probe_dir, router, out = argv[1:5]
    rows = []
    for board_path in argv[5:]:
        rows += board_probes(board_path, base_dir, probe_dir, router, resume_only)
        Path(out).write_text(json.dumps(rows, indent=1) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
