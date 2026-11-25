"""Check the two #73 report sets against the recorded runs and print the item 13 target."""
import json
from pathlib import Path
from statistics import median
from zipfile import ZipFile

HERE = Path(__file__).resolve().parent
SWEEP = HERE.parents[1] / "sweeps" / "2026-11-23_item13-pc-threads"
RECORDS = {
    "before-82": "pc-ab-threads-and-speculation.json",
    "after-82": "pc-ab-5-rounds-after-82.json",
}
TARGET = ("endgame", "repair", "cleanup")


def load_reports(archive):
    reports = {}
    expected = set()
    for series, name in RECORDS.items():
        record = json.loads((SWEEP / name).read_text(encoding="utf-8"))
        if not record["require_identical"] or record["failures"] or record["differences"]:
            raise ValueError(f"{name}: unsuccessful comparison")
        for row in record["runs"]:
            board, variant, run = row["board"], row["variant"], row["round"]
            entry = f"{series}/r{run}_{variant}/{board}.json"
            if entry in expected:
                raise ValueError(f"duplicate recorded run: {entry}")
            expected.add(entry)
            report = json.loads(archive.read(entry))
            for field in ("connections", "connections_routed", "expansions", "searches", "stopped_early"):
                if report[field] != row[field]:
                    raise ValueError(f"{entry}: {field} differs from A/B record")
            if report["seconds"] != row["router_seconds"]:
                raise ValueError(f"{entry}: seconds differ from A/B record")
            reports.setdefault((series, board, variant), []).append(report)
    if set(archive.namelist()) != expected or len(archive.namelist()) != len(expected):
        raise ValueError("archive entries differ from recorded runs")
    return reports


def seconds(report, names):
    phases = {phase["phase"]: phase["seconds"] for phase in report["phases"]}
    return sum(phases[name] for name in names)


def main():
    with ZipFile(HERE / "reports.zip") as archive:
        reports = load_reports(archive)
        print(f"{len(archive.namelist())} reports match the committed run records.")
    print("board,one_thread_s,eight_threads_s,three_times_target_s,free_endgame_ceiling")
    for series, board, variant in sorted(reports):
        if series != "before-82" or variant != "br1":
            continue
        one = reports[series, board, variant]
        eight = reports[series, board, "br8"]
        serial = median(seconds(report, TARGET) for report in one)
        parallel = median(seconds(report, TARGET) for report in eight)
        remainder = median(seconds(report, ("repair", "cleanup")) for report in eight)
        ceiling = f"{serial / remainder:.2f}" if remainder else "undefined"
        print(f"{board},{serial:.6f},{parallel:.6f},{serial / 3:.6f},{ceiling}")


if __name__ == "__main__":
    main()
