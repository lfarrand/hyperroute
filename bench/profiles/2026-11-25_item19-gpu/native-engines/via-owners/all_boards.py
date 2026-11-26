# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reopen both disjoint StudyPC timing suites and publish their combined 29-board record."""
import argparse
import json
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile

from compare import compare, read


def cell(summary):
    return f"{summary['median']:.3f} [{summary['minimum']:.3f}–{summary['maximum']:.3f}]"


def publish(first, remaining, inputs, references, control, candidate, output, cached_rejection=False):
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
    stem = "studypc-all-board-timings"
    archive = output / (stem + ".zip")
    groups = {(r["board"], r["mode"]): r for suite in data for r in suite["groups"]}
    modes = ["cpu", "candidate-cpu", "hip", "candidate-hip"]
    title = "cached via-rejection" if cached_rejection else "via-owner"
    arms = ("field", "shortcut") if cached_rejection else ("scan", "field")
    legend = ("Both arms precompute the via-owner field. The candidate also skips cached via rejections."
              if cached_rejection else "The original scalar scan and the precomputed field use the same saved DSN and project rules.")
    lines = [f"# StudyPC {title} timings on 29 boards", "",
             "Median seconds [minimum–maximum] from three interleaved complete routes per arm, one worker and large pages. "
             + legend + " The PC was available for ordinary use.", "",
             "[All 348 trials, settings, phase results, reports and sessions](" + archive.name + ")", ""]
    for measure, label in (("wall_s", "Whole route"), ("static_build_s", "Static build"), ("negotiation_s", "Negotiation")):
        lines.extend(["## " + label, "", f"| Board | CPU {arms[0]} | CPU {arms[1]} | HIP {arms[0]} | HIP {arms[1]} |",
                      "|---|---:|---:|---:|---:|"])
        for board in boards:
            lines.append("| " + board + " | " + " | ".join(cell(groups[board, m][measure]) for m in modes) + " |")
        lines.append("")
    gold = {b: read(references / f"{b}-1-cpu.json")["work"] for b in boards}
    with ZipFile(archive.with_suffix(".partial"), "w", ZIP_DEFLATED) as z:
        for i, (path, summary) in enumerate(zip((first, remaining), data), 1):
            prefix = f"suite-{i}/"
            z.writestr(prefix + "phases.json", json.dumps(summary, indent=2) + "\n")
            for name in ("settings.json", "runs.jsonl"):
                z.write(path / name, prefix + name)
            for r in summary["trials"]:
                board = r["board"]
                base = f"{board}-{r['round']}-{r['mode']}"
                actual = read(path / (base + ".json"))["work"]
                counters = {k: v for k, v in actual.items() if not k.endswith("_seconds")}
                reference = {k: v for k, v in gold[board].items() if not k.endswith("_seconds")}
                if counters != reference:
                    raise ValueError(f"work differs for {base}")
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
    parser.add_argument("--cached-rejection", action="store_true", help="label the field versus shortcut comparison")
    args = parser.parse_args()
    publish(**vars(args))
