#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Collect Step MC9's switch evidence (plan item 81) into results.json, and check it.

Usage:
  python3 collect.py RUNS_DIR [--out results.json] [--md tables.md] [--provenance FILE.json]

RUNS_DIR holds what the README's replay commands write:
  <arm>-<suite>.json          tools/bench.py --json, one per arm and suite
  <arm>/<suite>/<board>.ses   the sessions, hashed here
  det/<arm>/<board>.json      tools/determinism.py --threads 8 --json, one per board
  det16/<arm>/<board>.json    the same with --threads 16 (the tiled board)

Arms: base_default (the binary of main), default, rnd, pe, both (the binary of this branch), and on
the tiled board gr (--global-route) and rnd_gr (--rnd-decompose --global-route), where the portals
steer the corridors.
Suites: demos (KiCad's 8), krt (bench/corpus/krt, 21 boards), tiled (synthetic video-4x).
Counts, expansions, DRC and session hashes only: no seconds are read or written.
Exit status 1 when a required check fails, with each failure printed.
"""
import argparse
import hashlib
import json
import os
import sys

ARMS = {
    "base_default": [],
    "default": [],
    "rnd": ["--rnd-decompose"],
    "pe": ["--parallel-endgame"],
    "both": ["--rnd-decompose", "--parallel-endgame"],
    "gr": ["--global-route"],
    "rnd_gr": ["--rnd-decompose", "--global-route"],
}
SWITCH_ARMS = ("rnd", "pe", "both", "rnd_gr")
# The arm a switch arm is compared with: the same options without the item's switches.
REFERENCE = {"rnd": "default", "pe": "default", "both": "default", "rnd_gr": "gr"}
TABLE_ARMS = ("rnd", "pe", "both")
SUITES = ("demos", "krt", "tiled")
DET_DIRS = (("det", 8), ("det16", 16))  # folder, N of its runs at N, N and 1 thread
RND_KEYS = ("rnd_decompose", "parallel_endgame", "rnd_regions", "rnd_portals_placed", "waves", "nets",
            "conflicts_deferred")


def sha256_file(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def load_json(path):
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def phase_work(report):
    """Expansions by phase, in the order of the run, the negotiation passes summed."""
    out = {}
    for p in report.get("phases") or []:
        name = str(p.get("phase"))
        if name.startswith("negotiate"):
            name = "negotiation"
        if p.get("expansions"):
            out[name] = out.get(name, 0) + p["expansions"]
    return out


def bench_cell(row, ses_path):
    """One board under one arm, from a tools/bench.py row and its session file."""
    score = row.get("score") or {}
    report = row.get("router") or {}
    drc = row.get("drc") or {}
    base = row.get("unrouted_baseline") or {}
    violations = row["new_violations"]  # missing DRC evidence cannot count as zero violations
    cell = {
        "router_exit": row.get("router_exit"),
        "timed_out": row.get("timed_out"),
        "kicad_connections": score.get("connections"),
        "kicad_routed": score.get("routed"),
        "off_board": score.get("off_board"),
        "router_connections": report.get("connections"),
        "router_routed": report.get("connections_routed"),
        "nets_dropped_by_verifier": report.get("nets_dropped_by_verifier"),
        "stopped_early": report.get("stopped_early"),
        "expansions": report.get("expansions"),
        "searches": report.get("searches"),
        "expansions_by_phase": phase_work(report),
        "nets_to_route": report.get("nets_to_route"),
        "nets_complete": report.get("nets_complete"),
        "iterations": report.get("iterations"),
        "workers": report.get("workers"),
        "vias": (row.get("copper") or {}).get("vias"),
        "drc_violations_routed": drc.get("violations"),
        "drc_violations_unrouted": base.get("violations"),
        "new_drc_violations": len(violations),
        "new_drc_violation_types": sorted({str(v).split("|", 1)[0] for v in violations}),
        "ses_sha256": sha256_file(ses_path) if os.path.exists(ses_path) else None,
    }
    rnd = report.get("rnd_endgame")
    cell["rnd_endgame"] = None if rnd is None else {k: rnd.get(k) for k in RND_KEYS}
    if rnd is not None:
        cell["rnd_endgame"]["phases"] = rnd.get("phases")
    return cell


def det_cell(path, board):
    """One board's tools/determinism.py result: two runs at N threads and one at 1 thread."""
    doc = load_json(path)
    rows = doc.get("rows") or []
    if len(rows) != 1 or rows[0]["board"] != board:
        raise ValueError(f"{path}: expected exactly one result for {board}")
    row = rows[0]
    return {
        "same": row["ok"] is True and doc["failures"] == [],
        "sha256": row.get("sha256"),
        "connections_routed": row.get("connections_routed"),
        "expansions": row.get("expansions"),
        "searches": row.get("searches"),
        "failures": doc.get("failures") or [],
    }


def collect(runs):
    boards = {}  # (suite, board) -> record
    order = []
    for arm in ARMS:
        for suite in SUITES:
            path = os.path.join(runs, "%s-%s.json" % (arm, suite))
            if not os.path.exists(path):
                continue
            for row in load_json(path):
                key = (suite, row["board"])
                if key not in boards:
                    boards[key] = {"suite": suite, "board": row["board"], "arms": {}, "determinism": {}}
                    order.append(key)
                if arm in boards[key]["arms"]:
                    raise ValueError(f"{path}: duplicate result for {row['board']}")
                ses = os.path.join(runs, arm, suite, row["board"] + ".ses")
                boards[key]["arms"][arm] = bench_cell(row, ses)
    for key in order:
        suite, board = key
        for arm in SWITCH_ARMS:
            bench = boards[key]["arms"].get(arm) or {}
            for folder, threads in DET_DIRS:
                path = os.path.join(runs, folder, arm, board + ".json")
                if not os.path.exists(path):
                    continue
                cell = det_cell(path, board)
                cell["threads"] = [threads, threads, 1]
                cell["matches_bench_session"] = (cell["sha256"] is not None and cell["sha256"] == bench.get("ses_sha256"))
                cell["matches_bench_expansions"] = (cell["expansions"] is not None
                                                    and cell["expansions"] == bench.get("expansions"))
                boards[key]["determinism"].setdefault(arm, []).append(cell)
    return [boards[k] for k in order]


def check_inputs(records):
    """Check the full matrix even when a file or a whole suite is missing."""
    for suite, count in (("demos", 8), ("krt", 21), ("tiled", 1)):
        names = {r["board"] for r in records if r["suite"] == suite}
        if len(names) != count or (suite == "tiled" and names != {"video-4x"}):
            yield f"{suite}: expected {count} boards, got {sorted(names)}"
    for r in records:
        tiled = r["suite"] == "tiled"
        expected = {"default", *TABLE_ARMS} | ({"gr", "rnd_gr"} if tiled else {"base_default"})
        board = r["board"]
        if r["arms"].keys() != expected:
            yield f"{board}: expected {sorted(expected)}, got {sorted(r['arms'])}"
        for arm, cell in r["arms"].items():
            if not cell["ses_sha256"] or any(v is None for k, v in cell.items() if k != "rnd_endgame"):
                yield f"{board} ({arm}): missing session or incomplete bench row"
            report = cell["rnd_endgame"]
            if arm not in SWITCH_ARMS:
                if report is not None:
                    yield f"{board} ({arm}): unexpected rnd_endgame report"
                continue
            if (not report or report["rnd_decompose"] != ("--rnd-decompose" in ARMS[arm])
                    or report["parallel_endgame"] != ("--parallel-endgame" in ARMS[arm])):
                yield f"{board} ({arm}): wrong or missing switch report"
            # The extra global-route comparison only ran the 16, 16, 1 batch.
            required = {16} if arm == "rnd_gr" else ({8, 16} if tiled else {8})
            checks = r["determinism"].get(arm, [])
            if not required.issubset(t["threads"][0] for t in checks):
                yield f"{board} ({arm}): missing determinism evidence, expected {sorted(required)}"
            for t in checks:
                if t["connections_routed"] != cell["router_routed"] or t["searches"] != cell["searches"]:
                    yield f"{board} ({arm}): determinism counts differ from the benchmark"


def check(records):
    """(summary, failures). A failure is a broken requirement; a loss is reported, board by board."""
    failures, losses, gains = list(check_inputs(records)), [], []
    summary = {"boards": len(records), "arms": {}}
    same_default = [r for r in records if "base_default" in r["arms"] and "default" in r["arms"]]
    identical = 0
    for r in same_default:
        a, b = r["arms"]["base_default"], r["arms"]["default"]
        if a["ses_sha256"] and a["ses_sha256"] == b["ses_sha256"] and a["expansions"] == b["expansions"]:
            identical += 1
        else:
            failures.append("%s: default session or expansions differ from main's" % r["board"])
    summary["default_identical_to_main"] = "%d/%d" % (identical, len(same_default))
    # Below its gates --rnd-decompose cuts nothing, and it turns the waves on: the same routes as pe.
    # With the waves on already, --parallel-endgame adds nothing to it: the same routes as both.
    for other in ("pe", "both"):
        pairs = [r for r in records if "rnd" in r["arms"] and other in r["arms"]]
        same = [r for r in pairs if r["arms"]["rnd"]["ses_sha256"]
                and r["arms"]["rnd"]["ses_sha256"] == r["arms"][other]["ses_sha256"]]
        summary["rnd_session_equals_%s" % other] = "%d/%d" % (len(same), len(pairs))
        summary["rnd_session_differs_from_%s" % other] = [r["board"] for r in pairs if r not in same]
    summary["boards_cut_by_rnd"] = [r["board"] for r in records
                                    if ((r["arms"].get("rnd") or {}).get("rnd_endgame") or {}).get("rnd_regions")]
    for arm in ("base_default", "default", "gr"):
        for r in records:
            cell = r["arms"].get(arm)
            if cell and (cell["stopped_early"] or cell["nets_dropped_by_verifier"]):
                failures.append(f"{r['board']} ({arm}): reference stopped early or dropped nets")
            if cell and (cell["router_exit"] not in (0, 2) or cell["timed_out"] or cell["new_drc_violations"]):
                failures.append("%s (%s, a reference arm): router exit %r, timed out %r, %d new DRC violations"
                                % (r["board"], arm, cell["router_exit"], cell["timed_out"], cell["new_drc_violations"]))
    for arm in SWITCH_ARMS:
        have = [r for r in records if arm in r["arms"]]
        s = {"reference": REFERENCE[arm], "boards": len(have), "zero_new_drc": 0, "kicad_routed_not_below_reference": 0,
             "router_routed_not_below_reference": 0, "session_equals_reference": 0, "determinism_same": 0,
             "determinism_boards": 0, "determinism_checks": 0, "determinism_matches_bench_session": 0,
             "kicad_routed_total": 0,
             "reference_kicad_routed_total": 0, "expansions_total": 0, "reference_expansions_total": 0}
        for r in have:
            cell, ref = r["arms"][arm], r["arms"].get(REFERENCE[arm])
            if cell["router_exit"] not in (0, 2) or cell["timed_out"] or cell["stopped_early"]:
                failures.append("%s (%s): router exit %r, timed out %r, stopped early %r"
                                % (r["board"], arm, cell["router_exit"], cell["timed_out"], cell["stopped_early"]))
            if cell["new_drc_violations"] == 0:
                s["zero_new_drc"] += 1
            else:
                failures.append("%s (%s): %d new DRC violations %s" % (r["board"], arm, cell["new_drc_violations"],
                                                                       cell["new_drc_violation_types"]))
            if cell["nets_dropped_by_verifier"]:
                failures.append("%s (%s): verifier dropped %d nets" % (r["board"], arm, cell["nets_dropped_by_verifier"]))
            if ref:
                s["kicad_routed_total"] += cell["kicad_routed"] or 0
                s["reference_kicad_routed_total"] += ref["kicad_routed"] or 0
                s["expansions_total"] += cell["expansions"] or 0
                s["reference_expansions_total"] += ref["expansions"] or 0
                dk = (cell["kicad_routed"] or 0) - (ref["kicad_routed"] or 0)
                dr = (cell["router_routed"] or 0) - (ref["router_routed"] or 0)
                if dk >= 0:
                    s["kicad_routed_not_below_reference"] += 1
                if dr >= 0:
                    s["router_routed_not_below_reference"] += 1
                if dk < 0 or dr < 0:
                    losses.append({"board": r["board"], "arm": arm, "reference": REFERENCE[arm],
                                   "kicad_delta": dk, "router_delta": dr,
                                   "reference_kicad_routed": ref["kicad_routed"], "kicad_routed": cell["kicad_routed"],
                                   "connections": cell["kicad_connections"]})
                elif dk > 0 or dr > 0:
                    gains.append({"board": r["board"], "arm": arm, "kicad_delta": dk, "router_delta": dr})
                if cell["ses_sha256"] and cell["ses_sha256"] == ref["ses_sha256"]:
                    s["session_equals_reference"] += 1
            dets = r["determinism"].get(arm) or []
            if dets:
                s["determinism_boards"] += 1
            for det in dets:
                s["determinism_checks"] += 1
                what = "%s (%s, %d threads)" % (r["board"], arm, det["threads"][0])
                if det["same"]:
                    s["determinism_same"] += 1
                else:
                    failures.append("%s: sessions differ across thread counts: %s"
                                    % (what, "; ".join(det["failures"])[:300]))
                if det["matches_bench_session"] and det["matches_bench_expansions"]:
                    s["determinism_matches_bench_session"] += 1
                else:
                    failures.append("%s: the determinism session or work is not the benchmark's" % what)
        summary["arms"][arm] = s
    summary["losses"] = losses
    summary["gains"] = gains
    return summary, failures


def _n(v):
    return "" if v is None else format(v, ",")


def _delta(v, ref):
    if v is None or ref is None:
        return ""
    d = v - ref
    return "%s (%s)" % (_n(v), "=" if d == 0 else format(d, "+,"))


def thread_counts(checks):
    """The benchmark's thread count comes from the run settings, not the determinism files."""
    if not checks:
        return ""
    if not all(t["same"] and t["matches_bench_session"] and t["matches_bench_expansions"] for t in checks):
        return "NO"
    return "=".join(["1"] + [str(t["threads"][0]) for t in checks] + ["bench"])


def tables(records):
    """The README's tables, in Markdown: one of counts and DRC, one of work and determinism."""
    out = ["The thread columns compare session SHA-256 and work with the benchmark (`bench`).", ""]
    for suite in SUITES:
        rows = [r for r in records if r["suite"] == suite and "default" in r["arms"]]
        if not rows:
            continue
        out.append("### %s: routed connections (KiCad's count) and new DRC violations\n" % suite)
        out.append("| Board | Connections | default | `rnd` | `pe` | `both` | New DRC `rnd` / `pe` / `both` | Vias default / `rnd` / `pe` / `both` |")
        out.append("|---|---:|---:|---:|---:|---:|---:|---:|")
        tot = {a: 0 for a in ("default",) + TABLE_ARMS}
        conn = 0
        for r in rows:
            d = r["arms"]["default"]
            conn += d["kicad_connections"] or 0
            cells, drc, vias = [], [], [_n(d["vias"])]
            tot["default"] += d["kicad_routed"] or 0
            for a in TABLE_ARMS:
                c = r["arms"].get(a)
                cells.append(_delta(c["kicad_routed"], d["kicad_routed"]) if c else "")
                drc.append(str(c["new_drc_violations"]) if c else "")
                vias.append(_n(c["vias"]) if c else "")
                tot[a] += (c["kicad_routed"] or 0) if c else 0
            out.append("| `%s` | %s | %s | %s | %s | %s |" % (r["board"], _n(d["kicad_connections"]), _n(d["kicad_routed"]),
                                                          " | ".join(cells), " / ".join(drc), " / ".join(vias)))
        out.append("| **total** | %s | %s | %s | | |" % (_n(conn), _n(tot["default"]),
                                                       " | ".join(_delta(tot[a], tot["default"]) for a in TABLE_ARMS)))
        out.append("")
        out.append("### %s: expansions, waves and determinism\n" % suite)
        out.append("| Board | Expansions default | `rnd` | `pe` | `both` | Regions / portals (`rnd`) | Waves / nets / deferred (`pe`) | Thread counts with one session `rnd` / `pe` / `both` | Session = default's `rnd` / `pe` / `both` |")
        out.append("|---|---:|---:|---:|---:|---:|---:|---|---|")
        for r in rows:
            d = r["arms"]["default"]
            exps, det, same = [], [], []
            for a in TABLE_ARMS:
                c = r["arms"].get(a)
                exps.append(_n(c["expansions"]) if c else "")
                det.append(thread_counts(r["determinism"].get(a)))
                same.append("" if not c else ("yes" if c["ses_sha256"] == d["ses_sha256"] else "no"))
            rnd = (r["arms"].get("rnd") or {}).get("rnd_endgame") or {}
            pe = (r["arms"].get("pe") or {}).get("rnd_endgame") or {}
            out.append("| `%s` | %s | %s | %s / %s | %s / %s / %s | %s | %s |" % (
                r["board"], _n(d["expansions"]), " | ".join(exps), _n(rnd.get("rnd_regions")),
                _n(rnd.get("rnd_portals_placed")), _n(pe.get("waves")), _n(pe.get("nets")),
                _n(pe.get("conflicts_deferred")), " / ".join(det), " / ".join(same)))
        out.append("")
    for r in records:
        if r["suite"] != "tiled":
            continue
        out.append("### %s: every setting, one row each\n" % r["board"])
        out.append("| Setting | Options | Routed (KiCad), against its reference | New DRC | Vias | Expansions | Regions / portals | Waves / nets / deferred | Thread counts with one session | Session SHA-256 (first 12) |")
        out.append("|---|---|---:|---:|---:|---:|---:|---:|---|---|")
        for a in ARMS:
            c = r["arms"].get(a)
            if not c or a == "base_default":
                continue
            ref = r["arms"].get(REFERENCE.get(a, ""))
            routed = _delta(c["kicad_routed"], ref["kicad_routed"]) if ref else _n(c["kicad_routed"])
            e = c.get("rnd_endgame") or {}
            det = thread_counts(r["determinism"].get(a))
            out.append("| `%s` | %s | %s | %d | %s | %s | %s / %s | %s / %s / %s | %s | `%s` |" % (
                a, " ".join("`%s`" % o for o in ARMS[a]) or "none", routed, c["new_drc_violations"], _n(c["vias"]),
                _n(c["expansions"]), _n(e.get("rnd_regions")), _n(e.get("rnd_portals_placed")), _n(e.get("waves")),
                _n(e.get("nets")), _n(e.get("conflicts_deferred")), det, (c["ses_sha256"] or "")[:12]))
        out.append("")
        arms = [a for a in ARMS if a != "base_default" and a in r["arms"]]
        phases = []
        for a in arms:
            phases += [p for p in r["arms"][a]["expansions_by_phase"] if p not in phases]
        out.append("### %s: expansions by phase\n" % r["board"])
        out.append("| Phase | %s |" % " | ".join("`%s`" % a for a in arms))
        out.append("|---|%s" % ("---:|" * len(arms)))
        for p in phases:
            out.append("| %s | %s |" % (p, " | ".join(_n(r["arms"][a]["expansions_by_phase"].get(p)) for a in arms)))
        out.append("| **total** | %s |" % " | ".join(_n(r["arms"][a]["expansions"]) for a in arms))
        out.append("| complete nets of %s | %s |" % (_n(r["arms"][arms[0]]["nets_to_route"]),
                                               " | ".join(_n(r["arms"][a]["nets_complete"]) for a in arms)))
        out.append("")
    return "\n".join(out)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("runs")
    ap.add_argument("--out", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "results.json"))
    ap.add_argument("--provenance", help="a JSON object to store as results.json's provenance")
    ap.add_argument("--md", help="also write the README's tables here, in Markdown")
    args = ap.parse_args(argv)
    records = collect(args.runs)
    summary, failures = check(records)
    doc = {
        "schema": "hyperroute-mc9-rnd-switches-v1",
        "plan_item": 81,
        "step": "MC9",
        "provenance": load_json(args.provenance) if args.provenance else {},
        "arms": {arm: {"options": opts} for arm, opts in ARMS.items()},
        "summary": summary,
        "failures": failures,
        "boards": records,
    }
    with open(args.out, "w", encoding="utf-8", newline="\n") as f:
        json.dump(doc, f, indent=1)
        f.write("\n")
    if args.md and not failures:
        with open(args.md, "w", encoding="utf-8", newline="\n") as f:
            f.write(tables(records))
    print(json.dumps({k: v for k, v in summary.items() if k not in ("losses", "gains")}, indent=1))
    for x in summary["losses"]:
        print("LOSS:", x)
    for x in summary["gains"]:
        print("gain:", x)
    for x in failures:
        print("FAIL:", x)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
