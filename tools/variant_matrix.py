#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compare the fixed development variants. Use --screen for the saved C12 data only."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys

import bench
from check_release_zip import reported_version
import kicad_roundtrip as kr

DRC_TYPE_CAP = kr.DRC_TYPE_CAP

ROOT = Path(__file__).resolve().parents[1]
KICAD = "10.0.9"
CONTROL_COMMIT = "69c26b7a708ae7c5e928396534eb8dd8b1f13684"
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


class ProgramError(ValueError):
    """The program is not a build of the --commit value."""


def unique_object(pairs):
    """Reject duplicate JSON keys before the decoder drops an earlier value."""
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"Duplicate JSON key {key}")
        result[key] = value
    return result


def load(path):
    return json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=unique_object)


def development_boards():
    demos = [Path(name).name for name in bench.DEMOS]
    krt = [entry["board"] for entry in load(ROOT / "bench/corpus/krt/corpus.json")["boards"]]
    if (len(demos), len(krt), len(set(demos + krt))) != (8, 21, 29):
        raise ValueError("Expected 8 demos and 21 distinct KRT boards")
    return dict.fromkeys(demos, "demos") | dict.fromkeys(krt, "krt")


def count(value):
    return type(value) is int and value >= 0


def valid_commit(value):
    return isinstance(value, str) and len(value) == 40 and all(c in "0123456789abcdef" for c in value)


def valid_violation_types(types):
    return (isinstance(types, dict)
            and all(isinstance(k, str) and bool(k) and count(n) and n < kr.drc_limit(k)
                    for k, n in types.items()))


def valid_drc(report):
    if not isinstance(report, dict):
        return False
    sigs = report.get("signatures")
    types = report.get("violation_types")
    total = report.get("violations")
    if (not count(total) or not isinstance(sigs, list) or len(sigs) != total
            or not all(isinstance(s, str) and bool(s) for s in sigs)
            or not valid_violation_types(types) or sum(types.values()) != total):
        return False
    counted = {}
    for sig in sigs:
        kind = sig.split("|", 1)[0]
        counted[kind] = counted.get(kind, 0) + 1
    return counted == types


def as_dict(value):
    return value if isinstance(value, dict) else {}


def attempt(row):
    """Input is a KiCad count record. Never replace a missing score with a router count."""
    if row is None:
        return {"status": "skipped"}
    if not isinstance(row, dict):
        return {"status": "unverified"}
    cell = {key: row.get(key) for key in ("routed", "connections", "new_violations", "vias", "expansions", "seconds")}
    seconds = cell["seconds"]
    vtypes = row.get("violation_types")
    commit = row.get("commit")
    ev = kr.evaluate_saved_drc(row, allow_legacy=True)
    if row.get("error") or row.get("timed_out") or row.get("stopped_early"):
        cell.update(status="failed", reason=row.get("error") or "incomplete run")
    elif (row.get("measure") != "kicad" or row.get("drc_truncated") or ev.unknown
          or not all(count(cell[k]) for k in ("routed", "connections", "vias", "expansions"))
          or cell["routed"] > cell["connections"] or type(seconds) not in (float, int)
          or not math.isfinite(seconds) or seconds < 0
          or (vtypes is not None and (not valid_violation_types(vtypes)
                                      or sum(vtypes.values()) != ev.count))
          or (commit is not None and not valid_commit(commit))):
        cell["status"] = "unverified"
        if row.get("reason"):
            cell["reason"] = row["reason"]
    elif ev.count:
        cell["status"] = "dirty"
    else:
        cell["status"] = "valid"
    return cell


def from_bench(row, expected_commit=None):
    """Require a completed round trip and both DRC reports, including for exit 2."""
    if not isinstance(row, dict):
        return {"measure": None}
    score = as_dict(row.get("score"))
    report = as_dict(row.get("router"))
    baseline, routed = row.get("unrouted_baseline"), row.get("drc")
    fresh = row.get("new_violations")
    off_board = row.get("off_board")
    copper = row.get("copper")
    large_pages = report.get("large_pages")
    exit_code = row.get("router_exit")
    row_commit = row.get("commit") if "commit" in row else report.get("commit")
    if "commit" in row and "commit" in report and row["commit"] != report["commit"]:
        commit_ok = False
    elif expected_commit is not None and row_commit is not None:
        commit_ok = row_commit == expected_commit
    else:
        commit_ok = row_commit is None or valid_commit(row_commit)
    ev = kr.evaluate_saved_drc(row)
    verified = (row.get("router_kind") == "hyperroute" and type(exit_code) is int
                and exit_code in (0, 2) and row.get("timed_out") is False
                and report.get("stopped_early") is False and row.get("class_width_issues") == []
                and (off_board is None or (isinstance(off_board, dict)
                                           and (off_board.get("router_agrees") is None
                                                or off_board.get("router_agrees") is True)))
                and isinstance(copper, dict)
                and (large_pages is None or (isinstance(large_pages, dict)
                                             and large_pages.get("status") == "off"))
                and row.get("pour_nets") in (None, [])
                and (row.get("refill_baseline") is None or row.get("refill_baseline") is False)
                and row.get("refill_routed") is True
                and commit_ok
                and valid_drc(baseline) and valid_drc(routed)
                and not ev.unknown and not ev.legacy_signature_only
                and isinstance(fresh, list) and fresh == ev.new_violations
                and count(score.get("connections")) and count(score.get("unconnected")) and count(score.get("routed"))
                and score["routed"] + score["unconnected"] == score["connections"])
    error = row.get("error")
    if exit_code is not None and (type(exit_code) is not int or exit_code not in (0, 2)):
        error = error or f"router exit {exit_code}"
    out = dict(measure="kicad" if verified else None, error=error, timed_out=row.get("timed_out"),
               stopped_early=report.get("stopped_early"), routed=score.get("routed"),
               connections=score.get("connections"), seconds=row.get("route_seconds"),
               new_violations=None if ev.unknown else ev.count,
               vias=as_dict(copper).get("vias"), expansions=report.get("expansions"))
    if ev.audit is not None:
        out["drc_comparison"] = ev.audit
    if row_commit is not None:
        out["commit"] = row_commit
    if not commit_ok:
        out["reason"] = f"commit {row_commit} is not {expected_commit or 'one full hash'}"
    return out


def index(rows, boards):
    if not isinstance(rows, list):
        raise ValueError("Expected a list of board results")
    result = {}
    for row in rows:
        if not isinstance(row, dict):
            raise ValueError("Expected a mapping for each board result")
        name = row.get("board")
        if not isinstance(name, str) or name not in boards or name in result:
            raise ValueError(f"Unexpected or repeated board {name}")
        result[name] = row
    return result


def compare(boards, runs):
    """Use a common set of boards. The first option wins ties, with the default first."""
    if next(iter(runs), None) != "default":
        raise ValueError("Put the default first")
    for arm, results in runs.items():
        if not isinstance(results, dict):
            raise ValueError(f"Expected a board map for {arm}")
        unexpected = set(results) - set(boards)
        if unexpected:
            raise ValueError(f"Unexpected boards for {arm}: {', '.join(sorted(map(str, unexpected)))}")
    counts = dict.fromkeys(("valid", "dirty", "skipped", "failed", "unverified"), 0)
    totals = dict.fromkeys(runs, 0)
    oracle = compared = 0
    rows = {}
    commits = set()
    for board, suite in boards.items():
        raw_cells = {arm: results.get(board) for arm, results in runs.items()}
        cells = {arm: attempt(raw_row) for arm, raw_row in raw_cells.items()}
        control = cells["default"]
        control_commit = raw_cells["default"].get("commit") if isinstance(raw_cells["default"], dict) else None
        for arm, cell in cells.items():
            raw_row = raw_cells[arm]
            cell_commit = raw_row.get("commit") if isinstance(raw_row, dict) else None
            if control["status"] == cell["status"] == "valid":
                if control["connections"] != cell["connections"]:
                    cell.update(status="unverified", reason="different KiCad connection total")
                elif control_commit != cell_commit:
                    cell.update(status="unverified", reason="different source commit")
                else:
                    cell["delta"] = cell["routed"] - control["routed"]
            counts[cell["status"]] += 1
        row = {"suite": suite, "group": "fb_t2q" if board.startswith("fb_t2q_") else board, "attempts": cells}
        rows[board] = row
        if all(c["status"] == "valid" for c in cells.values()):
            commits.add(control_commit)
            if len(commits) > 1:
                raise ValueError("Mixed source commits across boards")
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
        if record.get("kicad") != KICAD or record.get("commit") != CONTROL_COMMIT:
            raise ValueError("Wrong C12 control")
        names = {b for b in boards if boards[b] == suite}
        rows = index(record["routers"]["hyperroute"], names)
        if rows.keys() != names:
            raise ValueError(f"Incomplete C12 control for {suite}")
        controls.update(rows)
    source = load(ROOT / C12)
    if source.get("baseline_records") != {"demos": "pc/0026", "krt": "krt-boards/0019"}:
        raise ValueError("Different C12 baseline")
    runs = {"default": controls}
    for arm in ("pass_rollback", "prune_unroutable"):
        config = source["configs"][arm]
        if config.get("flags") != FLAGS[arm]:
            raise ValueError(f"Wrong flags for {arm}")
        runs[arm] = {}
        for board, row in index(config["boards"], boards).items():
            control = controls[board]
            if (row.get("suite") != boards[board] or type(row.get("connections")) is not int
                    or row["connections"] != control["connections"]
                    or any(type(row.get(k)) is not int or type(row.get("delta_" + k)) is not int
                           or row[k] - row["delta_" + k] != control[k]
                           for k in ("routed", "vias", "expansions"))):
                raise ValueError(f"C12 control mismatch for {board}")
            measure = row.get("measure", "kicad")
            if row.get("large_pages_status") not in (None, "off"):
                measure = None
            runs[arm][board] = dict(row, measure=measure, new_violations=row.get("new_drc"),
                                    seconds=row.get("route_seconds"))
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


def check_program(router, commit):
    """Stop before the first route if --version gives a commit that is not `commit`."""
    try:
        done = kr.run_hidden([str(router), "--version"], capture_output=True, text=True, timeout=60)
    except (OSError, subprocess.SubprocessError) as e:
        raise ProgramError(f"Cannot run {router} --version: {e}") from e
    if done.returncode != 0 or reported_version(done.stdout) is None:
        raise ProgramError(f"{router} --version gave exit code {done.returncode} and {done.stdout.strip()!r}")
    lines = done.stdout.strip().splitlines()
    if len(lines) == 1:
        return  # A build from before item 362 has no commit to compare.
    found = lines[1].split(":", 1)[1].strip()
    if found == commit:
        return
    if found == "unknown":
        raise ProgramError("The program does not know its commit, so the tool cannot confirm its source. "
                           f"Build it with -DKR_BUILD_COMMIT={commit}")
    if found.endswith("-dirty"):
        raise ProgramError(f"The program has local changes ({found}). Build it from a clean checkout of {commit}")
    raise ProgramError(f"The program gives commit {found}, but --commit is {commit}")


def collect(router, out, commit):
    """Call bench.py serially. Keep the raw data for each option in a new directory."""
    if not valid_commit(commit):
        raise ValueError("Specify the full 40-character lowercase hex commit SHA")
    check_program(router, commit)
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
        runs[arm] = {name: from_bench(row, expected_commit=commit) for name, row in index(load(raw), boards).items()}
    result = compare(boards, runs)
    summary = result["summary"]
    decision = "pending"
    if summary["compared"] == len(boards):
        decision = "stop" if summary["gain_over_default"] < 15 else "study"
    return dict(result, scope="development", item_135=decision, kicad=KICAD, flags=FLAGS,
                commit=commit, sha256=hashes, threads=32, page_mode="ordinary", route_timeout_s=3600)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--screen", action="store_true", help="Read the saved C12 counts without routing")
    mode.add_argument("--router", type=Path, help="Run the fixed matrix on Lee's PC")
    parser.add_argument("--commit", help="Full source commit of the executable. Before the first route, the tool compares it with "
                             "the commit from the --version output of the program. It stops for a different commit, a "
                             "-dirty build and an unknown commit. For an unknown commit, build the program with "
                             "-DKR_BUILD_COMMIT=<sha>. A program that gives no commit (built before plan item 362) "
                             "is accepted.")
    parser.add_argument("--out", type=Path, required=True, help="New output directory")
    args = parser.parse_args(argv)
    if args.screen:
        result = screen(development_boards())
        args.out.mkdir(parents=True, exist_ok=False)
    else:
        if not valid_commit(args.commit):
            parser.error("Specify the full source SHA with --commit")
        try:
            result = collect(args.router.resolve(strict=True), args.out, args.commit)
        except ProgramError as e:
            parser.error(str(e))
    bench.write_json(str(args.out / "matrix.json"), result)
    print(json.dumps(result["summary"]))
    return int(result["summary"]["excluded"] != 0)


if __name__ == "__main__":
    sys.exit(main())
