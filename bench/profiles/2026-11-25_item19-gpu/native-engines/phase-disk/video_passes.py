# SPDX-License-Identifier: AGPL-3.0-or-later
"""Join control wall times and two separate deterministic audits by video routing phase."""
import json
import math
from pathlib import Path
from statistics import median
import sys
import tempfile
from zipfile import ZipFile

from combined_counts import checked_counts

here = Path(__file__).resolve().parent
sys.path.insert(0, str(here.parent / "via-owners"))
from all_boards import logical_report
from compare import session_hash


def read_route(archive, folder, mode, trial):
    rows = [r for r in map(json.loads, archive.read(folder + "/runs.jsonl").splitlines())
            if (r["board"], r["round"], r["mode"]) == ("video", trial, mode)]
    row, = rows
    base = f"{folder}/video-{trial}-{mode}"
    with tempfile.TemporaryDirectory() as tmp:
        session = Path(tmp) / "video.ses"
        session.write_bytes(archive.read(base + ".ses"))
        if session_hash(session) != row["session"]:
            raise ValueError("video session does not match journal")
    report = json.loads(archive.read(base + ".json"))
    return report, row.get("wall_s"), (row["dsn_sha256"], row["session"], logical_report(report))


def table():
    with (ZipFile(here / "m4-combined-checks.zip") as checks,
          ZipFile(here.parent / "via-cached-reject/m5-max-checked.zip") as original,
          ZipFile(here / "m4-bounded-neighbour-checks.zip") as bounded,
          ZipFile(here.parent / "queue-replay/studypc-retained-pivot-timings.zip") as timed):
        audit, _, identity = read_route(checks, "audit/checks", "metal", 0)
        combined = checked_counts(checks.read("audit/checks/video-0-metal.log").decode(), audit,
                                  original.read("audit-video.log").decode())
        disks = json.loads(bounded.read("checked-counts.json"))["video"]
        if read_route(bounded, "audit/checks", "metal", 0)[2] != identity:
            raise ValueError("bounded disk audit differs from combined audit")
        times = []
        elapsed = []
        for trial in range(1, 4):
            control, process_time, other = read_route(timed, "timings", "hip", trial)
            if other != identity:
                raise ValueError("StudyPC route or logical phase work differs")
            readings = [p["seconds"] for p in control["phases"]]
            if (process_time is None or not math.isfinite(process_time) or process_time <= 0
                    or any(not math.isfinite(t) or t < 0 for t in readings)):
                raise ValueError("invalid StudyPC control time")
            elapsed.append(process_time)
            times.append(readings)

    lines = ["# Negotiation passes and second chance on video", "",
             "StudyPC seconds are medians [minimum–maximum] of three HIP control runs. "
             "Counts come from two separate M4 Pro audits with identical copper and logical phase work. "
             "The bounded disk and cached rejection columns describe different candidates. "
             "A packed flag lookup uses a word shared with other cells in the same square.", "",
             "| Phase | StudyPC seconds | Expansions | Cached via rejections | Packed cell flag lookups | Occupancy reads avoided by a neighbouring maximum |",
             "|---|---:|---:|---:|---:|---:|"]
    for i, (p, work) in enumerate(zip(audit["phases"], combined, strict=True)):
        name = p["phase"]
        if name != "second chance" and not name.startswith("negotiate "):
            continue
        readings = [run[i] for run in times]
        cells = disks[name]
        saved = cells["original"] - cells["fringe"] - cells["common"]
        flags = work["track_flag_reads"] + work["via_flag_reads"]
        lines.append(f"| {name} | {median(readings):.3f} [{min(readings):.3f}–{max(readings):.3f}] "
                     f"| {p['expansions']:,} | {work['rejected_sites']:,} | {flags:,} | {saved:,} |")
    target = json.loads((here.parent / "field-profile/video-phase-budget.json").read_bytes())["target_seconds"]
    lines.extend(["", "## Time available for the two phases", "",
                  f"The existing project target is {target:.3f} s, one third of the paired scalar control median. "
                  "For each StudyPC route, hold time outside negotiation and second chance fixed. "
                  "Subtract that time from the target to find the time available for the two phases together.", "",
                  "| HIP control round | Whole route (s) | Negotiation + second chance (s) | Other time (s) | Available (s) | Required phase speedup |",
                  "|---:|---:|---:|---:|---:|---:|"])
    for trial, (wall, readings) in enumerate(zip(elapsed, times, strict=True), 1):
        combined_time = sum(s for s, p in zip(readings, combined, strict=True)
                            if p["phase"].startswith("negotiate ") or p["phase"] == "second chance")
        other = wall - combined_time
        available = target - other
        if other < 0 or available <= 0:
            raise ValueError("phase budget is inconsistent or target is unreachable within these phases")
        lines.append(f"| {trial} | {wall:.3f} | {combined_time:.3f} | {other:.3f} | {available:.3f} | "
                     f"{combined_time / available:.2f}× |")
    lines.extend(["", "[Original project target](../field-profile/video-phase-budget.json) · [All three control reports](../queue-replay/studypc-retained-pivot-timings.zip) · "
                  "[Combined audit](m4-combined-checks.zip) · [Bounded disk audit](m4-bounded-neighbour-checks.zip)"])
    return "\n".join(lines)


if __name__ == "__main__":
    print(table())
