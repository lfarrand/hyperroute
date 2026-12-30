#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Replay item 179 with a Release study binary and KiCad 10.0.9 on PATH."""
import argparse
from collections import Counter
from fractions import Fraction
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import kicad_roundtrip as rt
import verify_power_refill as refill

LOADS = {"A": 2.0, "A_RET": 2.0, "B": 0.75, "B_RET": 0.75}


def require(ok, message):
    if not ok:
        raise ValueError(message)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def ranking(report):
    # Both orders have distinct scores. Fail if that changes, since ties
    # require average ranks and a different denominator.
    rows = report["samples"]
    require(len(rows) == 20, "incomplete ranking")
    for field in ("kernel", "full"):
        key = field + "_rise_c"
        require(len({r[key] for r in rows}) == 20, "tied scores")
        for rank, r in enumerate(sorted(rows, key=lambda row: row[key]), 1):
            r[field + "_rank"] = rank
    d2 = sum((r["kernel_rank"] - r["full_rank"]) ** 2 for r in rows)
    exact = 1 - Fraction(6 * d2, 20 * (20 ** 2 - 1))
    require(float(exact) == report["rho"], "rank calculation disagrees")
    report.update(rho_exact=str(exact), sum_squared_rank_difference=d2,
                  meets_target=exact >= Fraction(9, 10))
    return report


def drc(board):
    path = board.with_suffix(".json")
    subprocess.run(["kicad-cli", "pcb", "drc", "--refill-zones", "--save-board",
                    "--severity-error", "--all-track-errors", "--format", "json",
                    "-o", path, board], check=True, stdout=subprocess.DEVNULL)
    report = json.loads(path.read_text())
    return path, Counter(map(rt.violation_signature, report["violations"]))


def check_output(row, board, baseline, loads):
    path, violations = drc(board)
    audit = refill.audit_refilled_board(
        str(board), skip_refill=True, drc_json_path=str(path),
        net_currents={n: refill.parse_net_current_spec(f"{n}:{a}@10") for n, a in loads.items()})
    summary = audit["summary"]
    # These are absolute opens. A changed ratsnest can give different open
    # pairs for the same incomplete net.
    del summary["new_unconnected_items"]
    summary["new_drc_errors"] = sum((violations - baseline).values())
    require(summary["new_drc_errors"] == 0, f"{board.stem}: new KiCad violations")
    nets = {e["net"]: e["bottleneck"] for e in audit["nets"] if e["has_declared_current"]}
    require(set(nets) == set(loads), "missing post-refill branch")
    row["refill"] = dict(summary=summary, bottlenecks=nets, audit_pass=audit["pass"],
                         starved_thermals=audit["starved_thermals"])
    loop = row.pop("loop")
    rounds = loop["rounds"]
    for r, snapshot in zip(rounds, row.pop("round_reports"), strict=True):
        r["unmet"] = snapshot["unmet_requirements"]
        r.pop("connectors")
    for key in ("verdict", "rounds", "unmet_requirements"):
        row[key] = loop[key]
    last = rounds[-1]
    checks = last["copper_checks"]
    row["accepted"] = bool(
        loop["verdict"] == "converged" and not row["unmet_requirements"]
        and last["placement_legal"] and not last["placement_violations"]
        and not row["fixed_moved"] and row["solver_ok"] and row["solver_converged"]
        and not row["verify_routes"]
        and not row["disconnected_nets"] and not summary["unconnected_items"]
        and last["connections"] == last["connections_routed"] and not last["connections_off_board"]
        and checks["all_passed"] and checks["checked_count"] == len(loads)
        and audit["pass"] and all(nets[n]["capacity_a"] >= a for n, a in loads.items()))
    if loads:
        require(row["accepted"] and summary["zone_count"] == 1, f"power check failed: {row['refill']}")
    return row


def study(binary, source, project, loads):
    data = {"input_sha256": digest(source), "loads_a": loads}
    if project:
        data["project_sha256"] = digest(project)
    with tempfile.TemporaryDirectory() as tmp:
        def local_board(name):
            board = Path(tmp) / (name + ".kicad_pcb")
            if project:
                shutil.copyfile(project, board.with_suffix(".kicad_pro"))
            return board

        original = local_board("input")
        shutil.copyfile(source, original)
        _, baseline = drc(original)
        data["input_drc_errors"] = sum(baseline.values())
        modes = ["rank", "designer", "non_thermal", "thermal"]
        if loads:
            modes.append("thermal_default")
        for mode in modes:
            board = local_board(mode)
            start = time.monotonic()
            row = json.loads(subprocess.check_output([binary, source, project or "-", mode, board]))
            row["diagnostic_seconds"] = round(time.monotonic() - start, 3)
            if mode == "rank":
                data[mode] = ranking(row)
            else:
                row["output_sha256"] = digest(board)
                data[mode] = check_output(row, board, baseline, loads)
            print(source.stem, mode, row.get("rho", row.get("verdict")), flush=True)
    if loads:
        require(data["thermal_default"]["output_sha256"] == data["non_thermal"]["output_sha256"],
                "the default-weight power result changed")
    else:
        require(data["thermal"]["output_sha256"] == data["non_thermal"]["output_sha256"],
                "zero-power control changed the board")
        for mode in ("non_thermal", "thermal"):
            row = data[mode]
            require(row["moved"] == 19 and not row["fixed_moved"] and not row["disconnected_nets"]
                    and not row["refill"]["summary"]["unconnected_items"], "mixer regression")
    return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("demos", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    version = subprocess.check_output(["kicad-cli", "version"], text=True).strip()
    require(version == "10.0.9", version)
    mixer = args.demos / "multichannel"
    result = {
        "base": "2aabd609fec1310cdcc5c96ef9829025c93110ea",
        "kicad": version, "simulated_temperatures": True, "seed": 179, "rho_target": 0.9,
        "timing": "Non-exclusive Mac diagnostic, one invocation per row. StudyPC resources pending.",
        "multichannel_mixer": study(args.binary, mixer / "multichannel_mixer-unrouted.kicad_pcb",
                                    mixer / "multichannel_mixer.kicad_pro", {}),
        "synthetic_power": study(args.binary, ROOT / "tests/fixtures/item179-power.kicad_pcb", None, LOADS),
    }
    args.output.write_text(json.dumps(result, indent=2, allow_nan=False) + "\n")


if __name__ == "__main__":
    main()
