"""Rebuild saved-phases.csv from the published source files, without invoking a router."""
import csv
import io
import json
from pathlib import Path
import subprocess
import zipfile

HERE = Path(__file__).resolve().parent
BENCH = HERE.parents[1]
SWEEPS = HERE.parent
PHASES = ("second chance", "repair", "cleanup second chance")
KRT_HEAD = "9045b26ad5e60a448d626f3a8becc5dd782389c6"
KRT_ROW = "bench/history/krt-boards/0001_2026-11-23_first-krt-baseline-on-windows_9557422.json"
COLUMNS = ("source", "board", "phase", "shared_limit", "phase_expansions", "phase_searches", "phase_coarse",
           "charge_min", "charge_max", "balance_at_entry_min", "balance_at_entry_max",
           "balance_at_exit_min", "balance_at_exit_max", "budget_note_at_repair_exit")


def sources():
    folder = SWEEPS / "2026-11-22_completeness-gaps" / "runs"
    def rows(filename):
        return json.loads((folder / filename).read_text(encoding="utf-8"))

    original = [r for r in rows("default_7boards.json") if r.get("router", {}).get("phases")]
    yield "2026-11-22-default", original + rows("default_video.json"), 65_000_000
    yield "2026-11-22-floor400M", rows("budget400M_interf_u_stickhub_coldfire.json") + rows("budget400M_video.json"), 400_000_000
    with zipfile.ZipFile(SWEEPS / "2026-11-22_item37-quoted-pin" / "closeout" / "sessions-and-gate.zip") as archive:
        yield "pr78-full-gate", json.loads(archive.read("full-gate/bench-full.json")), 65_000_000
    pc = BENCH / "history" / "pc" / "0006_2026-11-23_pr-79-plan-item-36-pads-off-the-board-not-counted_8873c92.json"
    yield "pc/0006", json.loads(pc.read_text(encoding="utf-8"))["routers"]["hyperroute"], 65_000_000
    krt = subprocess.check_output(["git", "show", KRT_HEAD + ":" + KRT_ROW], cwd=HERE)
    yield "pr87-krt/0001", json.loads(krt)["routers"]["hyperroute"], 65_000_000


def bounds(source, row, floor):
    report = row.get("router", row)
    phases = report["phases"]
    names = [p["phase"] for p in phases]
    if sum(p.get("expansions", 0) for p in phases[:names.index("endgame")]) >= 10 * floor:
        raise ValueError(f"{row['board']}: cannot establish the shared floor")
    work = [phases[names.index(name)] for name in PHASES]
    upper = [p.get("expansions", 0) for p in work]
    lower = [0] + [p.get("expansions", 0) - p.get("coarse_expansions", 0) for p in work[1:]]
    exhausted = "rip-up repair stopped at its work budget" in report.get("notes", [])
    if exhausted:
        # Either phase must make up the part of the floor the other could not have spent.
        lower[0] = max(lower[0], floor - upper[1])
        lower[1] = max(lower[1], floor - upper[0])
    note = str(exhausted).lower() if "notes" in report else "unavailable"
    spent_min = spent_max = 0
    for i, p in enumerate(work):
        before = (max(0, floor - spent_max), max(0, floor - spent_min))
        spent_min += lower[i]
        spent_max += upper[i]
        if i == 1 and exhausted:
            spent_min = max(spent_min, floor)
        yield (source, row["board"], PHASES[i], floor, upper[i], p.get("searches", 0), p.get("coarse_expansions", 0),
               lower[i], upper[i], *before, max(0, floor - spent_max), max(0, floor - spent_min), note)


def render():
    buf = io.StringIO()
    writer = csv.writer(buf, lineterminator="\n")
    writer.writerow(COLUMNS)
    for source, rows, limit in sources():
        for row in rows:
            writer.writerows(bounds(source, row, limit))
    return buf.getvalue()


if __name__ == "__main__":
    saved = (HERE / "saved-phases.csv").read_text(encoding="utf-8")
    if saved != render():
        raise SystemExit("saved-phases.csv differs from its sources")
    print("All saved phase rows match their published sources.")
