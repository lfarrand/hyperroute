# SPDX-License-Identifier: AGPL-3.0-or-later
"""Score item 102 without routing. Use the frozen item 175 scorer and its original splits."""
import argparse
from collections import Counter, defaultdict
from hashlib import sha256
import json
from pathlib import Path
import runpy
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools"))
from kicad_roundtrip import run_hidden

SAMPLE = {"fb_t2q_human", "esp_prog", "splitflap_driver", "glasgow_revC", "ulx3s"}
SWITCH = "switching_node"


def frozen(path, digest):
    data = path.read_bytes()
    if sha256(data).hexdigest() != digest:
        raise ValueError(f"Incorrect frozen input: {path}")
    return data


def check_inputs(boards):
    # Check all files that the native reader uses, in the frozen order.
    digest = sha256()
    for board in boards:
        for ext in (".kicad_pcb", ".kicad_pro", ".kicad_dru"):
            path = board.with_suffix(ext)
            digest.update(sha256(path.read_bytes()).digest() if path.exists() else bytes(32))
    if digest.hexdigest() != "e56969598b770437891bf1e6b362b8fee766ea711b8c478078788ba49d37e50d":
        raise ValueError("Board files or companion rules differ from the recorded inputs")


def infer(exe, board):
    def report():
        return run_hidden([str(exe), str(board)], check=True, capture_output=True).stdout

    data = report()
    if data != report():
        raise ValueError(f"Different reports for {board}")
    return json.loads(data)


def row(name, split, counts):
    def fraction(key):
        return f"{counts[key + '_ok']}/{counts[key]}" if counts[key] else "n/a"

    values = [fraction(k) for k in ("part", "region", "net", "converter", "motor", "other")]
    return "| " + " | ".join([name, split, *values, str(counts["bootstrap"])]) + " |"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    parser.add_argument("demos", type=Path)
    parser.add_argument("frozen", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    cases = json.loads(frozen(args.frozen / "labels.json",
                              "654710cdfd350ba5c8cf78a18477d92587711657f8dcfb85d764fd50143ee3e1"))
    scorer = args.frozen / "region_agreement.py"
    frozen(scorer, "c80f14dcb048ef81cdad2da4856adde561253a6a159c8dba2e7aa70ad32c56d9")
    score = runpy.run_path(str(scorer))["score"]
    roots = {"demos": args.demos, "krt": ROOT / "bench/corpus/krt"}
    boards = []
    for case in cases:
        suite, name = case["file"].split("/", 1)
        boards.append(roots[suite] / name)
    check_inputs(boards)
    totals = defaultdict(Counter)
    rows, errors, switches = [], [], []
    for case, board in zip(cases, boards, strict=True):
        split = case["split"]
        report = infer(args.exe, board)
        counts, misses = score(case, report)
        counts["bootstrap"] = len(report.get("bootstrap", []))
        nets = {n["name"]: n for n in report["nets"]}
        for net, role in case["nets"].items():
            if role in ("unknown", "ambiguous"):
                continue
            got = nets.get(net, {})
            if role == SWITCH:
                key = "motor" if "channels" in case else "converter"
                switches.append(f"| {board.stem} | {net} | {got.get('role', 'missing')} | "
                                f"{got.get('evidence', 'missing')} |")
            else:
                key = "other"
            counts[key] += 1
            if got and (got["role"] == SWITCH) == (role == SWITCH):
                counts[key + "_ok"] += 1
        rows.append(row(board.stem, split, counts))
        totals["All", split].update(counts)
        if board.stem in SAMPLE:
            totals["Item 47 sample", split].update(counts)
        errors.extend(f"| {board.stem} | {miss} |" for miss in misses)

    rows.extend(row(name, split, totals[name, split])
                for name in ("Item 47 sample", "All") for split in ("calibration", "verification"))
    lines = ["# Item 102 agreement", "",
             "Parts, regions and nets require exact matches. The next three columns test only",
             "the switch decision. Other counts labelled non-switch nets correctly rejected.",
             "Each fraction shows matches / labels. A cell with no labels shows n/a. Bootstrap counts",
             "predictions only. No label tests them.", "",
             "| Board | Split | Parts | Regions | Nets | Converter | Motor | Other | Bootstrap |",
             "|---|---|---|---|---|---|---|---|---|", *rows, "",
             "## Labelled switch nodes", "",
             "| Board | Net | Reported role | Evidence |", "|---|---|---|---|", *switches, "",
             "## All disagreements", "",
             "| Board | Label | Expected | Reported |", "|---|---|---|---|", *errors]
    args.output.write_bytes(("\n".join(lines) + "\n").encode())


if __name__ == "__main__":
    main()
