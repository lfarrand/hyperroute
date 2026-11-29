# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reopen both disjoint StudyPC timing suites and publish their combined 29-board record."""
import argparse
import json
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile

from compare import MEASURES, compare, read


def cell(summary):
    return f"{summary['median']:.3f} [{summary['minimum']:.3f}–{summary['maximum']:.3f}]"


def trial_table(suites):
    lines = ["## Individual trials", "",
             "Seconds in journal order, starting with the three-board screen. Each sum uses the two phases from that route.", "",
             "| Board | Round | Arm | Negotiation | Second chance | Combined | Whole route |",
             "|---|---:|---|---:|---:|---:|---:|"]
    for suite in suites:
        for row in suite["trials"]:
            cells = [row["board"], str(row["round"]), row["mode"]]
            cells.extend(f"{row[k]:.3f}" for k in ("negotiation_s", "second_chance_s", "combined_s", "wall_s"))
            lines.append("| " + " | ".join(cells) + " |")
    return lines + [""]


def logical_report(report):
    """Keep routing decisions and phase work; clocks, filenames and OS allocation details vary."""
    def without_times(value):
        if isinstance(value, list):
            return [without_times(v) for v in value]
        if isinstance(value, dict):
            return {k: without_times(v) for k, v in value.items() if k != "seconds" and not k.endswith("_seconds")}
        return value

    return without_times({k: v for k, v in report.items() if k not in ("input", "output", "large_pages")})


def publish(first, remaining, inputs, references, control, candidate, output, cached_rejection=False, coarse_flags=False,
            early_bound=False, bounded_neighbour=False, combined_flags=False, terminal_box=False):
    boards = list(read(inputs / "input-manifest.json")["boards"])
    data = []
    covered = set()
    for path in (first, remaining):
        settings = read(path / "settings.json")
        names = set(settings["boards"])
        if settings["engine"] != "hip" or covered & names:
            raise ValueError("expected disjoint StudyPC HIP screens")
        data.append(compare(path, inputs, references, control, candidate))
        covered.update(names)
    if len(boards) != 29 or covered != set(boards):
        raise ValueError("timing inputs differ from the 29-board manifest")

    output.mkdir(exist_ok=True, parents=True)
    stem = "studypc-early-bound-all-board-timings" if early_bound else "studypc-all-board-timings"
    if bounded_neighbour:
        stem = "studypc-bounded-neighbour-all-board-timings"
    if combined_flags:
        stem = "studypc-combined-flags-all-board-timings"
    if terminal_box:
        stem = "studypc-terminal-box-all-board-timings"
    archive = output / (stem + ".zip")
    groups = {(r["board"], r["mode"]): r for suite in data for r in suite["groups"]}
    modes = ["cpu", "candidate-cpu", "hip", "candidate-hip"]
    if sum((coarse_flags, cached_rejection, early_bound, bounded_neighbour, combined_flags, terminal_box)) > 1:
        raise ValueError("Select one experiment for this table")
    if terminal_box:
        title, arms = "cached terminal boxes", ("control", "cached")
        legend = "The candidate prepares the fixed terminal bounds once for each net."
    elif combined_flags:
        title, arms = "cached via rejection and packed flags", ("control", "combined")
        legend = "The candidate combines cached via rejection with packed coarse flags."
    elif bounded_neighbour:
        title, arms = "bounded neighbouring occupancy", ("control", "bounded")
        legend = "The candidate uses the cached occupancy maximum of a neighbouring disk to bound the shared cells."
    elif early_bound:
        title, arms = "early cost bounds", ("control", "early bounds")
        legend = "The candidate checks cost bounds before reading the planar maps. Both arms use the pinned nightly runtime."
    elif coarse_flags:
        title, arms = "packed coarse flags", ("node flags", "packed flags")
        legend = "Both arms use the dense via-owner field. The candidate packs coarse terminal and neck flags."
    elif cached_rejection:
        title, arms = "cached via-rejection", ("field", "shortcut")
        legend = "Both arms precompute the via-owner field. The candidate also skips cached via rejections."
    else:
        title, arms = "via-owner", ("scan", "field")
        legend = "The original scalar scan and the precomputed field use the same saved DSN and project rules."
    lines = [f"# StudyPC {title} timings on 29 boards", "",
             "Median seconds [minimum–maximum] from three interleaved complete routes per arm, one worker and large pages. "
             + legend + " The PC was available for ordinary use.", "",
             "[All 348 trials, settings, phase results, reports and sessions](" + archive.name + ")", ""]
    for measure, label in MEASURES:
        lines.extend(["## " + label, "", f"| Board | CPU {arms[0]} | CPU {arms[1]} | HIP {arms[0]} | HIP {arms[1]} |",
                      "|---|---:|---:|---:|---:|"])
        for board in boards:
            lines.append("| " + board + " | " + " | ".join(cell(groups[board, m][measure]) for m in modes) + " |")
        lines.append("")
    lines.extend(trial_table(data))
    gold = {b: logical_report(read(references / f"{b}-1-cpu.json")) for b in boards}
    with ZipFile(archive.with_suffix(".partial"), "w", ZIP_DEFLATED) as z:
        for i, (path, summary) in enumerate(zip((first, remaining), data), 1):
            prefix = f"suite-{i}/"
            z.writestr(prefix + "phases.json", json.dumps(summary, indent=2) + "\n")
            for name in ("settings.json", "runs.jsonl"):
                z.write(path / name, prefix + name)
            for r in summary["trials"]:
                board = r["board"]
                base = f"{board}-{r['round']}-{r['mode']}"
                if logical_report(read(path / (base + ".json"))) != gold[board]:
                    raise ValueError(f"route or phase work differs for {base}")
                for ext in (".json", ".ses"):
                    z.write(path / (base + ext), prefix + base + ext)
    archive.with_suffix(".partial").replace(archive)
    table = output / (stem + ".md")
    table.with_suffix(".tmp").write_text("\n".join(lines), encoding="utf-8")
    table.with_suffix(".tmp").replace(table)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("first", "remaining", "inputs", "references", "control", "candidate", "output"):
        parser.add_argument(name, type=Path)
    labels = parser.add_mutually_exclusive_group()
    labels.add_argument("--coarse-flags", action="store_true", help="label the packed coarse flags comparison")
    labels.add_argument("--cached-rejection", action="store_true", help="label the field versus shortcut comparison")
    labels.add_argument("--early-bound", action="store_true", help="label the cost-bound check before map reads")
    labels.add_argument("--bounded-neighbour", action="store_true", help="label the neighbouring occupancy bound")
    labels.add_argument("--combined-flags", action="store_true", help="label cached via rejection and packed flags")
    labels.add_argument("--terminal-box", action="store_true", help="label the cached terminal bounds comparison")
    args = parser.parse_args()
    publish(**vars(args))
