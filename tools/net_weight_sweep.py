# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 300. Run the frozen calibration, then check one selection on independent demos."""
import argparse
from fractions import Fraction
import hashlib
import json
from pathlib import Path
import re
import subprocess
import tempfile

import demo_placement_score as demo
import kicad_roundtrip as rt


ROOT = Path(__file__).resolve().parents[1]
PROTOCOL = ROOT / "bench/sweeps/2026-12-26_item300-net-weights/protocol.json"
PIN = "0380e5f6d7cfe1c8a6c4da186ee1476932ff1190242936c9cd1ccceab3957da0"


def require(ok, message):
    if not ok:
        raise ValueError(message)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


require(digest(PROTOCOL) == PIN, "The item 300 protocol changed.")
PLAN = json.loads(PROTOCOL.read_bytes())
ARMS = ["inferred", "equal"] + [
    f"{scale}:{role}" for role in PLAN["roles"] for scale in ("half", "double")
]
# Only video retains the item 178 exception for fixed edge connectors.
# The complete copper and courtyard checks now clear both findings on interf_u.
PRIOR = ROOT / "bench/sweeps/2026-12-20_item178-demo-placement/results.json"
require(digest(PRIOR) == "ac2aa149d60742b7158b562a7b7b0701f61d6249946f6a50604f6803c186cba6",
        "The item 178 placement record changed.")
FIXED = {
    entry["board"]: entry["trials"]["all"]["candidates"]["inferred_s1"]["placer_summary"][
        "preexisting_fixed_violations"]
    for entry in json.loads(PRIOR.read_bytes())["boards"] if entry["board"] == "video"
}


def jobs(selected=None):
    if selected is None:
        boards, arms = PLAN["calibration"], ARMS
    else:
        require(selected in ARMS and selected != "equal", "Invalid selection.")
        boards = PLAN["check"]
        arms = ["inferred", "equal"] + ([] if selected == "inferred" else [selected])
    return [(board, arm) for board in boards for arm in arms]


def valid_hash(value):
    return isinstance(value, str) and re.fullmatch("[0-9a-f]{64}", value) is not None


def check_attempt(row):
    # Exit 2 also covers connections the router tried but could not finish.
    code = row.get("router_exit")
    require(type(code) is int and code in (0, 2), f"Invalid router exit {code}.")
    report = row.get("router")
    require(isinstance(report, dict), "Missing or invalid router report.")
    require(report.get("stopped_early") is False, "The router must report stopped_early=false.")
    missed = report.get("connections_not_attempted")
    require(type(missed) is int and missed == 0, "The router must report connections_not_attempted=0.")
    require(report.get("pins_not_found") == [], "The router must report an empty pins_not_found list.")
    # The ordinary DSN command emits a verdict only for pending rule checks.
    require("verdict" not in report, f"Unexpected router verdict {report.get('verdict')}.")


def validate(rows, selected=None, *, partial=False):
    expected = jobs(selected)
    require(isinstance(rows, list) and len(rows) <= len(expected)
            and (partial or len(rows) == len(expected)), "Incomplete or extra sweep rows.")
    inputs = {}
    for row, (board, arm) in zip(rows, expected):
        key = f"{board} {arm}"
        require(isinstance(row, dict) and (row.get("board"), row.get("arm")) == (board, arm),
                f"Expected {key}.")
        check_attempt(row)
        for field in ("prepared", "reference", "placed", "session"):
            require(valid_hash(row.get(field)), f"{key} lacks a valid {field} hash.")
        require(row.get("placed") == row.get("repeat") and row.get("movable_legal") is True
                and row.get("fixed_findings") in ([], FIXED.get(Path(board).name, [])),
                f"{key} failed the placement check.")
        require(row.get("complete") is True and row.get("refill") is True
                and row.get("kicad") == PLAN["kicad"], f"{key} lacks a complete route and DRC.")
        for field in ("movable", "connections", "routed", "unconnected", "off_board", "new_drc"):
            require(type(row.get(field)) is int and row[field] >= 0, f"{key} has invalid {field}.")
        require(row["movable"] > 0 and row["connections"] > 0 and row["off_board"] == 0
                and row["routed"] + row["unconnected"] == row["connections"],
                f"{key} has inconsistent counts.")
        identity = (row["prepared"], row["reference"], row["movable"], row["connections"], row["fixed_findings"])
        require(inputs.setdefault(board, identity) == identity, f"{key} changed the comparison input.")


def evaluate(rows, selected=None):
    validate(rows, selected)
    scores = {}
    drc = {}
    for row in rows:
        arm = row["arm"]
        scores[arm] = scores.get(arm, 0) + Fraction(row["routed"], row["connections"])
        drc[arm] = drc.get(arm, 0) + row["new_drc"]
    means = {arm: str(score / 4) for arm, score in scores.items()}
    require(drc["equal"] == 0, "Equal weights have new DRC violations. No decision.")
    result = {"mean_routed_fraction": means, "new_drc": drc}
    if selected is None:
        clean = [arm for arm in ARMS if arm != "equal" and not drc[arm]]
        require(clean, "No clean inferred arm. No decision.")
        # max keeps the first arm on a tie. ARMS follows the frozen manifest order.
        result["selected"] = max(clean, key=scores.get)
    else:
        win = not drc[selected] and scores[selected] > scores["equal"]
        result.update(selected=selected, beats_equal=win, recommendation=selected if win else "equal")
    return result


def sources(demos, board):
    path = demos / (board + ".kicad_pcb")
    project = demos / (board.removesuffix("-unrouted") + ".kicad_pro")
    require({"board": digest(path), "project": digest(project)} == PLAN["inputs"][board],
            f"{board} differs from the frozen inputs.")
    for stem in (path, project):
        require(not stem.with_suffix(".kicad_dru").exists(), f"Unexpected custom rules for {board}.")
    return path, project


def prepare(demos, board):
    path, project = sources(demos, board)
    source = path.read_text(encoding="utf-8")
    fixed = PLAN["fixed"].get(path.stem, [])
    prepared, _, meta = demo.prepare_withheld_trial_board(source, trial_mode="all", fixed_refs=fixed)
    require(set(fixed) <= set(meta["fixed_refs"]) and meta["movable_refs"],
            f"Invalid movable parts for {board}.")
    return project, source, prepared, meta, "missing" if fixed else "all"


def place(router, arm, trial):
    project, source, prepared, meta, mode = trial
    count = len(meta["movable_refs"])
    checks = []
    for _ in range(2):
        # Match the item 178 experiment. Its single-placement helper defaults
        # to 180 seconds, which interrupts StickHub in missing mode.
        run = demo.run_hyperroute_place_only(prepared, router=router, mode=mode, weights=arm,
                                             seed=PLAN["seed"], source_board_path=project, timeout=600)
        report = run["placer_report"]
        require(run["exit_code"] in (0, 3) and report and f"weights={arm}," in run["stdout"],
                f"{arm} placement failed. {run['stdout']} {run['stderr']}")
        findings = report["legality"]["violations"]
        fixed_only = (run["exit_code"] == 3 and findings and findings == FIXED.get(project.stem)
                      and all(v["part_a"] in meta["fixed_refs"] and not v["part_b"] for v in findings))
        require((fixed_only or (run["exit_code"] == 0 and findings == []))
                and report["ok"] is (not findings) and report["legality"]["ok"] is (not findings)
                and report["error"] == "" and report["seed"] == PLAN["seed"]
                and report["unplaced_parts"] == []
                and report["placed_parts"] == report["movable_parts"] == count,
                f"{arm} placement failed. {run['stdout']} {run['stderr']}")
        placed = run["placed_pcb_text"]
        checks.append((demo.sha256_text(placed), findings))
    require(checks[0] == checks[1], f"{arm} did not repeat the placement.")
    require(set(meta["movable_refs"]) <= set(demo.pe.parse_kicad_pcb(placed).footprints_by_ref)
            and demo.check_fixed_parts(source, placed, meta["fixed_refs"])["ok"]
            and demo.check_on_board_parts(placed, refs=meta["movable_refs"])["ok"]
            and demo.check_zones_preserved(source, placed)["ok"], f"{arm} changed fixed parts, outline fit or zones.")
    return placed, dict(prepared=meta["prepared_input_sha256"], reference=meta["reference_coords_sha256"],
                        movable=count, placed=checks[0][0], repeat=checks[1][0],
                        movable_legal=True, fixed_findings=findings)


class RejectedRoute(ValueError):
    """A returned round trip with insufficient evidence. Keep its observations."""

    def __init__(self, reason, evidence):
        super().__init__(reason)
        self.evidence = evidence


def route(router, project, placed):
    # Keep the raw status. Item 178's display defaults missing counts to zero.
    with tempfile.TemporaryDirectory(prefix="hr300_") as tmp:
        pcb = Path(tmp) / "input.kicad_pcb"
        pcb.write_bytes(placed.encode("utf-8"))
        rt.copy_project_rules(str(project), str(pcb))
        out = Path(tmp) / "out"
        out.mkdir()
        row = rt.run(str(pcb), str(out), str(router), [], refill=True, reader=rt.BoardReader(True))
    require(isinstance(row, dict), "Missing round-trip evidence.")
    report = row.get("router")
    if isinstance(report, dict):
        fields = ("stopped_early", "connections_not_attempted", "pins_not_found", "verdict")
        report = {field: report[field] for field in fields if field in report}
    evidence = dict(session=row.get("session_sha256"), complete=False, router=report,
                    router_exit=row.get("router_exit"),
                    refill=row.get("refill_baseline") is True and row.get("refill_routed") is True)
    score_fields = ("connections", "routed", "unconnected", "off_board")
    if isinstance(row.get("score"), dict):
        for field in score_fields:
            evidence[field] = row["score"].get(field)
    if isinstance(row.get("new_violations"), list):
        evidence["new_drc"] = len(row["new_violations"])
    if isinstance(row.get("drc"), dict):
        evidence["kicad"] = row["drc"].get("kicad_version")
    try:
        require("error" not in row and row.get("timed_out") is False and row.get("router_kind") == "hyperroute",
                f"Route failed. {row.get('error', '')} {row.get('router_stderr', '')}")
        check_attempt(evidence)
        require(isinstance(row.get("off_board"), dict) and row["off_board"].get("router_agrees") is True,
                "Missing off-board agreement.")
        require(evidence["refill"] and evidence.get("kicad") == PLAN["kicad"]
                and isinstance(row.get("unrouted_baseline"), dict)
                and row["unrouted_baseline"].get("kicad_version") == PLAN["kicad"]
                and all(isinstance(row[key].get("signatures"), list)
                        and all(isinstance(sig, str) for sig in row[key]["signatures"])
                        for key in ("drc", "unrouted_baseline"))
                and isinstance(row.get("new_violations"), list)
                and row["new_violations"] == rt.drc_comparison(row)[0],
                "Invalid DRC evidence.")
        require(valid_hash(evidence["session"]) and all(type(evidence.get(k)) is int for k in score_fields),
                "Missing session or score evidence.")
    except ValueError as error:
        raise RejectedRoute(str(error), evidence) from error
    evidence["complete"] = True
    return evidence


def save(path, data):
    tmp = path.with_suffix(".tmp")
    tmp.write_bytes((json.dumps(data, indent=2, sort_keys=True) + "\n").encode())
    tmp.replace(path)


def stage(out, router=None, demos=None, calibration=None):
    """Resume a validated prefix, or verify a finished record without a router."""
    selected = None if calibration is None else calibration["result"]["selected"]
    path = out / ("calibration.json" if selected is None else "check.json")
    record = json.loads(path.read_bytes()) if path.exists() else {}
    binary = digest(router) if router else record.get("binary")
    require(valid_hash(binary), f"Missing binary hash for {path.name}.")
    header = dict(binary=binary, protocol=PIN, pc="in use", seed=PLAN["seed"])
    if calibration is not None:
        require(binary == calibration["binary"], "The router changed after calibration.")
        header["calibration"] = digest(out / "calibration.json")
    if path.exists():
        require(all(record.get(k) == v for k, v in header.items()), f"Wrong provenance in {path.name}.")
        if "rejected" in record:
            raise ValueError(record["rejected"]["reason"])
        rows = record["rows"]
    else:
        rows = []
        record = dict(header, rows=rows)
    validate(rows, selected, partial=router is not None and "result" not in record)
    current = None
    for board, arm in jobs(selected)[len(rows):]:
        print(board, arm, flush=True)
        if current != board:
            trial = prepare(demos, board)
            current = board
        require(digest(router) == binary, "The router changed during the run.")
        placed, placement = place(router, arm, trial)
        observation = dict(board=board, arm=arm, **placement)
        rows.append(observation)
        try:
            observation.update(route(router, trial[0], placed))
            sources(demos, board)
            require(digest(router) == binary, "The router changed during the run.")
            validate(rows, selected, partial=True)
        except ValueError as error:
            # A completed, rejected route must not look like an interrupted job on resume.
            if isinstance(error, RejectedRoute):
                observation.update(error.evidence)
            expected = next((r["connections"] for r in rows[:-1] if r["board"] == board), None)
            actual = observation.get("connections")
            reason = f"{board} {arm} failed. {error}"
            if expected is not None and actual is not None and expected != actual:
                reason = f"{board} {arm} expected {expected} connections but got {actual}. {error}"
            record["rejected"] = dict(board=board, arm=arm, expected_connections=expected,
                                      actual_connections=actual, reason=reason)
            save(path, record)
            raise ValueError(reason) from error
        save(path, record)
    result = evaluate(rows, selected)
    if router is None or "result" in record:
        require(record.get("result") == result, f"Missing or incorrect result in {path.name}.")
    else:
        record["result"] = result
        save(path, record)
    return record


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["inputs", "calibrate", "check", "report"])
    parser.add_argument("--demos", type=Path, default=Path("/usr/share/kicad/demos"))
    parser.add_argument("--router", type=Path)
    parser.add_argument("--out", type=Path)
    args = parser.parse_args(argv)
    if args.action != "report":
        version = subprocess.check_output(["kicad-cli", "version"], text=True).strip()
        require(version == PLAN["kicad"], f"Unexpected KiCad version {version}.")
        for board in PLAN["inputs"]:
            sources(args.demos, board)
        if args.action == "inputs":
            print(f"KiCad {version}. All eight boards and projects match.")
            return
        require(args.router and args.router.is_file(), "Supply --router for a sweep.")
    require(args.out, "Supply --out for the records.")
    args.out.mkdir(parents=True, exist_ok=True)
    if args.action == "calibrate":
        result = stage(args.out, args.router.resolve(), args.demos)
    else:
        calibration = stage(args.out)
        router = args.router.resolve() if args.action == "check" else None
        result = stage(args.out, router, args.demos, calibration)
        if args.action == "report":
            print("Board\tArm\tRouted\tNew DRC")
            for row in calibration["rows"] + result["rows"]:
                print(f"{row['board']}\t{row['arm']}\t{row['routed']}/{row['connections']}\t{row['new_drc']}")
            print(json.dumps(calibration["result"], indent=2))
    print(json.dumps(result["result"], indent=2))


if __name__ == "__main__":
    main()
