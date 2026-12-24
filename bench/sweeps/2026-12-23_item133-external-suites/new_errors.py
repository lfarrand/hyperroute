"""List the new errors of a saved external run by board, type and the rule that KiCad names.

Run: python3 -I new_errors.py SCRATCH OUTPUT.csv
SCRATCH is the folder of one tools/external_bench.py run. No board is routed.
The class "routed" has a new track, arc or via. The class "pour" is a pour fault after the refill.
The class "cut list" has only copper of the input board, and KiCad cut one of the two lists at its
limit, so the error is possibly old. The class "input copper" is the same with two complete lists.
"""
from collections import Counter
import csv
import json
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools"))
import kicad_roundtrip as rt  # noqa: E402

ROUTED = ("Track", "Arc [", "Via")
POUR = ("starved_thermal", "isolated_copper")


def rule(text):
    """The rule in the text of KiCad, without the measured values."""
    found = re.search(r"\((.*);[^;]*actual", text)
    return re.sub(r"\s+", " ", re.sub(r"[\d.]+ mm", "", found[1])).strip() if found else ""


def classify(violation, cut):
    if violation["type"] in POUR:
        return "pour"
    if any(i["description"].startswith(ROUTED) for i in violation["items"]):
        return "routed"
    return "cut list" if violation["type"] in cut else "input copper"


def board_rows(folder, row):
    left = Counter(row.get("hyperroute", {}).get("new_violations", []))
    if not left:
        return
    lists = row.get("drc_truncated", {})
    cut = set(lists.get("routed", [])) | set(lists.get("unrouted_baseline", []))
    report = json.loads((folder / "route/board.routed.drc.json").read_text(encoding="utf-8"))
    found = Counter()
    for violation in report["violations"]:
        key = rt.violation_signature(violation)
        if left[key] > 0:
            left[key] -= 1
            found[violation["type"], classify(violation, cut), rule(violation["description"])] += 1
    if +left:
        raise ValueError(f"{row['id']}: {sum((+left).values())} new errors are not in the report")
    for (kind, group, text), count in sorted(found.items()):
        yield dict(board=row["id"], type=kind, **{"class": group}, rule=text, errors=count)


def main(work, output):
    rows = [json.loads(p.read_text(encoding="utf-8")) for p in work.glob("*/row.json")]
    out = [e for r in sorted(rows, key=lambda r: r["id"]) for e in board_rows(work / r["artifact_dir"], r)]
    with output.open("w", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(stream, ["board", "type", "class", "rule", "errors"], lineterminator="\n")
        writer.writeheader()
        writer.writerows(out)
    errors, boards = Counter(), {}
    for e in out:
        errors[e["class"], e["type"]] += e["errors"]
        boards.setdefault((e["class"], e["type"]), set()).add(e["board"])
    for key, count in errors.most_common():
        print(*key, count, "errors on", len(boards[key]), "boards")


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]))
