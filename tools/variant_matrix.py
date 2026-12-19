#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compare the fixed development variants. Use --screen for the saved C12 data only."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import sys

import bench
from bench_history import DRC_TYPE_CAP
import kicad_roundtrip as kr

ROOT = Path(__file__).resolve().parents[1]
KICAD = "10.0.9"
FLAGS = {
    "default": [],
    "portfolio": ["--portfolio", "8"],
    "pass_rollback": ["--pass-rollback"],
    "prune_unroutable": ["--prune-unroutable"],
    "parallel_astar": ["--parallel-astar"],
    "global_route": ["--global-route"],
}
CONTROLS = {
    "demos": "bench/history/pc/0026_2026-12-16_pr-239-steps-c4-c5-witnessed-regional-repair-on-windows_69c26b7.json",
    "krt": "bench/history/krt-boards/0019_2026-12-16_pr-239-steps-c4-c5-witnessed-regional-repair-on-krt-boards_69c26b7.json",
}
C12 = "bench/sweeps/2026-12-16_phase-p-c12-m2-qualification/c12_29boards_summary.json"


def load(path):
    return json.loads(path.read_text(encoding="utf-8"))


def development_boards():
    demos = [Path(name).name for name in bench.DEMOS]
    krt = [entry["board"] for entry in load(ROOT / "bench/corpus/krt/corpus.json")["boards"]]
    if (len(demos), len(krt), len(set(demos + krt))) != (8, 21, 29):
        raise ValueError("Expected 8 demos and 21 distinct KRT boards")
    return dict.fromkeys(demos, "demos") | dict.fromkeys(krt, "krt")


def count(value):
    return type(value) is int and value >= 0


def attempt(row):
    """Input is a KiCad count record. Never replace a missing score with a router count."""
    if row is None:
        return {"status": "skipped"}
    cell = {key: row.get(key) for key in ("routed", "connections", "new_violations", "vias", "expansions", "seconds")}
    seconds = cell["seconds"]
    if row.get("error") or row.get("timed_out") or row.get("stopped_early"):
        cell.update(status="failed", reason=row.get("error") or "incomplete run")
    elif (row.get("measure") != "kicad" or row.get("drc_truncated")
          or not all(count(cell[k]) for k in ("routed", "connections", "new_violations", "vias", "expansions"))
          or cell["routed"] > cell["connections"] or type(seconds) not in (float, int)
          or not math.isfinite(seconds) or seconds < 0):
        cell["status"] = "unverified"
    elif cell["new_violations"]:
        cell["status"] = "dirty"
    else:
        cell["status"] = "valid"
    return cell


def from_bench(row):
    """Require a completed round trip and both DRC reports, including for exit 2."""
    score = row.get("score") or {}
    report = row.get("router") or {}
    baseline, routed = row.get("unrouted_baseline") or {}, row.get("drc") or {}
    fresh = row.get("new_violations")
    verified = (row.get("router_kind") == "hyperroute" and type(row.get("router_exit")) is int
                and row["router_exit"] in (0, 2) and row.get("timed_out") is False
                and report.get("stopped_early") is False and row.get("class_width_issues") == []
                and (row.get("off_board") or {}).get("router_agrees") is not False
                and all(isinstance(d.get("signatures"), list) and d.get("violations") == len(d["signatures"])
                        and isinstance(d.get("violation_types"), dict)
                        and all(count(n) and n < DRC_TYPE_CAP for n in d["violation_types"].values())
                        and sum(d["violation_types"].values()) == d["violations"]
                        for d in (baseline, routed))
                and fresh == kr.new_violations(routed, baseline)
                and count(score.get("unconnected")) and count(score.get("routed"))
                and score["routed"] + score["unconnected"] == score.get("connections"))
    error = row.get("error")
    if row.get("router_exit") not in (None, 0, 2):
        error = error or f"router exit {row['router_exit']}"
    return dict(measure="kicad" if verified else None, error=error, timed_out=row.get("timed_out"),
                stopped_early=report.get("stopped_early"), routed=score.get("routed"),
                connections=score.get("connections"), seconds=row.get("route_seconds"),
                new_violations=len(fresh) if isinstance(fresh, list) else None,
                vias=(row.get("copper") or {}).get("vias"), expansions=report.get("expansions"))


def index(rows, boards):
    result = {}
    for row in rows:
        name = row["board"]
        if name not in boards or name in result:
            raise ValueError(f"Unexpected or repeated board {name}")
        result[name] = row
    return result


def compare(boards, runs):
    """Use a common set of boards. The first option wins ties, with the default first."""
    if next(iter(runs), None) != "default":
        raise ValueError("Put the default first")
    counts = dict.fromkeys(("valid", "dirty", "skipped", "failed", "unverified"), 0)
    totals = dict.fromkeys(runs, 0)
    oracle = compared = 0
    rows = {}
    for board, suite in boards.items():
        cells = {arm: attempt(results.get(board)) for arm, results in runs.items()}
        control = cells["default"]
        for cell in cells.values():
            if control["status"] == cell["status"] == "valid":
                if control["connections"] != cell["connections"]:
                    cell.update(status="unverified", reason="different KiCad connection total")
                else:
                    cell["delta"] = cell["routed"] - control["routed"]
            counts[cell["status"]] += 1
        row = {"suite": suite, "group": "fb_t2q" if board.startswith("fb_t2q_") else board, "attempts": cells}
        rows[board] = row
        if all(c["status"] == "valid" for c in cells.values()):
            compared += 1
            for arm, cell in cells.items():
                totals[arm] += cell["routed"]
            winner = max(cells, key=lambda arm: cells[arm]["routed"])
            row.update(winner=winner, gain=cells[winner]["delta"])
            oracle += cells[winner]["routed"]
    summary = {"attempts": counts, "compared": compared, "excluded": len(rows) - compared}
    if compared:
        best = max(totals, key=totals.get)
        summary.update(totals=totals, best_single=best, oracle=oracle,
                       gap=oracle - totals[best], gain_over_default=oracle - totals["default"])
    return {"summary": summary, "boards": rows}


def screen(boards):
    """Replay only the two standalone C12 variants in the fixed list, on their original controls."""
    controls = {}
    for suite, path in CONTROLS.items():
        record = load(ROOT / path)
        if record["kicad"] != KICAD or not record["commit"].startswith("69c26b7"):
            raise ValueError("Wrong C12 control")
        names = {b for b in boards if boards[b] == suite}
        rows = index(record["routers"]["hyperroute"], names)
        if rows.keys() != names:
            raise ValueError(f"Incomplete C12 control for {suite}")
        controls.update(rows)
    source = load(ROOT / C12)
    if source["baseline_records"] != {"demos": "pc/0026", "krt": "krt-boards/0019"}:
        raise ValueError("Different C12 baseline")
    runs = {"default": controls}
    for arm in ("pass_rollback", "prune_unroutable"):
        config = source["configs"][arm]
        if config["flags"] != FLAGS[arm]:
            raise ValueError(f"Wrong flags for {arm}")
        runs[arm] = {}
        for board, row in index(config["boards"], boards).items():
            control = controls[board]
            if (row["suite"] != boards[board] or row["connections"] != control["connections"]
                    or any(row[k] - row["delta_" + k] != control[k] for k in ("routed", "vias", "expansions"))):
                raise ValueError(f"C12 control mismatch for {board}")
            runs[arm][board] = dict(row, measure="kicad", new_violations=row["new_drc"], seconds=row["route_seconds"])
    return dict(compare(boards, runs), scope="historical screen", item_135="pending", kicad=KICAD,
                sources=[*CONTROLS.values(), C12], flags={arm: FLAGS[arm] for arm in runs},
                omitted=[arm for arm in FLAGS if arm not in runs])


def check_kicad():
    if sys.platform != "win32" or kr.use_no_swig():
        raise ValueError("Use native Windows and the KiCad Python interpreter")
    cli = kr.run_hidden(["kicad-cli", "version"], capture_output=True, text=True, check=True)
    if cli.stdout.strip() != KICAD or kr._pcbnew().GetBuildVersion() != KICAD:
        raise ValueError(f"Use KiCad {KICAD} for both kicad-cli and pcbnew")


def inputs(boards):
    paths = [Path(path) for path in bench.demo_boards()]
    krt = ROOT / "bench/corpus/krt"
    for board, suite in boards.items():
        if suite == "krt":
            path = krt / (board + ".kicad_pcb")
            if path.resolve().parent != krt:
                raise ValueError(f"Invalid KRT path for {board}")
            paths.append(path)
    if [path.stem for path in paths] != list(boards) or not all(path.is_file() for path in paths):
        raise ValueError("Install all eight demos and check the 21 KRT boards")
    return paths


def fingerprint(router, paths):
    files = [router]
    for path in paths:
        files.append(path)
        files.extend(p for p in (path.with_suffix(".kicad_pro"), path.with_suffix(".kicad_dru")) if p.exists())
    return {path.name: hashlib.sha256(path.read_bytes()).hexdigest() for path in files}


def collect(router, out, commit):
    """Call bench.py serially. Keep the raw data for each option in a new directory."""
    check_kicad()
    boards = development_boards()
    paths = inputs(boards)
    hashes = fingerprint(router, paths)
    out.mkdir(parents=True, exist_ok=False)
    runs = {}
    for arm, flags in FLAGS.items():
        raw = out / (arm + ".json")
        kr.run_hidden([sys.executable, str(ROOT / "tools/bench.py"), "--router", str(router),
                       "--out", str(out / arm), "--json", str(raw), "--route-timeout", "3600",
                       *map(str, paths), "--", "--threads", "32", *flags], check=True)
        if fingerprint(router, paths) != hashes:
            raise ValueError(f"Inputs changed during {arm}")
        runs[arm] = {name: from_bench(row) for name, row in index(load(raw), boards).items()}
    result = compare(boards, runs)
    summary = result["summary"]
    decision = "pending"
    if summary["compared"] == 29:
        decision = "stop" if summary["gain_over_default"] < 15 else "study"
    return dict(result, scope="development", item_135=decision, kicad=KICAD, flags=FLAGS,
                commit=commit, sha256=hashes, threads=32, page_mode="ordinary", route_timeout_s=3600)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--screen", action="store_true", help="Read the saved C12 counts without routing")
    mode.add_argument("--router", type=Path, help="Run the fixed matrix on Lee's PC")
    parser.add_argument("--commit", help="Full source commit of the executable")
    parser.add_argument("--out", type=Path, required=True, help="New output directory")
    args = parser.parse_args(argv)
    if args.screen:
        result = screen(development_boards())
        args.out.mkdir(parents=True, exist_ok=False)
    else:
        if not args.commit or len(args.commit) != 40 or any(c not in "0123456789abcdef" for c in args.commit):
            parser.error("Specify the full source SHA with --commit")
        result = collect(args.router.resolve(strict=True), args.out, args.commit)
    bench.write_json(str(args.out / "matrix.json"), result)
    print(json.dumps(result["summary"]))
    return int(result["summary"]["excluded"] != 0)


if __name__ == "__main__":
    sys.exit(main())
