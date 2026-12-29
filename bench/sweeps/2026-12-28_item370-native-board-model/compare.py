#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compare Item 370 with the two bench.py output directories. See README.md."""
import argparse
import csv
import json
from pathlib import Path
import subprocess

import kicad_roundtrip as rt
import pcbnew


def native(driver, pcb, dest):
    output = dest / pcb.name
    counts = subprocess.check_output(
        [driver, "route", pcb, output, output.with_suffix(".ses")], text=True).strip()
    rt.finish_routed_board(str(pcb), str(output))
    before = rt.drc(str(pcb), str(dest / (pcb.stem + ".before.json")))
    after = rt.drc(str(output), str(dest / (pcb.stem + ".after.json")))
    score, _ = rt.scored(str(pcb), str(output), False, False)
    session = dest / "imported" / pcb.name
    rt.import_ses(str(pcb), str(output.with_suffix(".ses")), str(session))
    imported = rt.drc(str(session), str(session.with_suffix(".drc.json")))
    ses_score, _ = rt.scored(str(pcb), str(session), False, False)
    return dict(board=pcb.stem, router=counts, score=score, new=rt.new_violations(after, before),
                ses_score=ses_score, ses_new=rt.new_violations(imported, before))


def row(driver, pcb, suite, job, run):
    # Keep the DSN out of the routing process. Read both models only after scoring.
    stats = subprocess.check_output([driver, "compare", pcb, pcb.with_suffix(".dsn")], text=True)
    model, = csv.DictReader(stats.splitlines())
    if job["board"] != run["board"] or job["router_exit"] not in (0, 2) or job["timed_out"]:
        raise ValueError(f"Invalid run for {pcb.stem}")
    routed, total, issues = map(int, run["router"].split(","))
    return dict(suite=suite, board=job["board"],
                dsn_routed=job["score"]["routed"], dsn_total=job["score"]["connections"],
                native_routed=run["score"]["routed"], native_total=run["score"]["connections"],
                dsn_new_drc=len(job["new_violations"]), native_new_drc=len(run["new"]),
                ses_routed=run["ses_score"]["routed"], ses_total=run["ses_score"]["connections"],
                ses_new_drc=len(run["ses_new"]),
                dsn_router_routed=job["router"]["connections_routed"],
                dsn_router_total=job["router"]["connections"],
                native_router_routed=routed, native_router_total=total,
                native_verifier_issues=issues, **model)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path)
    parser.add_argument("work", type=Path)
    args = parser.parse_args()
    driver = args.driver.resolve()
    dest = args.work / "native"
    dest.mkdir()
    (dest / "imported").mkdir()
    print(pcbnew.GetBuildVersion(), flush=True)
    rows = []
    for suite, size in (("demos", 8), ("krt", 21)):
        jobs = json.loads((args.work / (suite + ".json")).read_text(encoding="utf-8"))
        if len({job["board"] for job in jobs}) != size or len(jobs) != size:
            raise ValueError(f"Expected {size} boards for {suite}")
        for job in jobs:
            pcb = args.work / suite / (job["board"] + ".kicad_pcb")
            print(pcb.stem, flush=True)
            run = native(driver, pcb, dest)
            (dest / (pcb.stem + ".json")).write_text(json.dumps(run, indent=2), encoding="utf-8")
            rows.append(row(driver, pcb, suite, job, run))
            print(run["router"], run["score"]["routed"], run["new"], run["ses_new"], flush=True)
    with (args.work / "comparison.csv").open("w", newline="", encoding="utf-8") as out:
        writer = csv.DictWriter(out, fieldnames=list(rows[0]), lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)
    if any(r["native_verifier_issues"] or r["native_new_drc"] or r["dsn_new_drc"] or
           r["ses_new_drc"] or r["ses_routed"] != r["native_routed"] or r["ses_total"] != r["native_total"] or
           r["native_routed"] < r["dsn_routed"] or r["native_total"] != r["dsn_total"] or
           r["native_router_routed"] < r["dsn_router_routed"] or
           r["native_router_total"] != r["dsn_router_total"] for r in rows):
        raise SystemExit("At least one board failed the gate. See comparison.csv.")


if __name__ == "__main__":
    main()
