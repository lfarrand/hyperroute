"""Match both hosted repeats to the pinned qualified outputs."""
import json
import os
from pathlib import Path

data = Path(__file__).resolve().parent
captures, out = Path("captures"), Path("verdict")
out.mkdir()
expected = json.loads((data / "reference.json").read_text())
source = json.loads((data / "pins.json").read_text())["candidate"]
rows = []
differences = []
totals = [[0, 0, 0], [0, 0, 0]]
for suite, count in (("demos", 8), ("krt", 21)):
    receipt = json.loads((captures / f"pr104-merged-{suite}" / "capture.json").read_text())
    if (receipt["source"] != source or receipt["suite"] != suite
            or len(receipt["repeats"]) != 2 or len(expected["boards"][suite]) != count):
        raise RuntimeError(f"{suite}: incomplete or unpinned capture")
    reference = expected["boards"][suite]
    for repeat, data_rows in enumerate(receipt["repeats"]):
        if data_rows.keys() != reference.keys():
            raise RuntimeError(f"{suite}: board roster differs")
        for name, row in data_rows.items():
            base, pc = (reference[name][k] for k in ("b1", "pc"))
            actual = {k: row[k] for k in ("native", "drc", "expansions", "ses_sha256")}
            mismatch = {key: [actual[key], value] for key, value in base.items()
                        if actual[key] != value}
            mismatch.update({f"pc_{k}": [actual[k], value] for k, value in pc.items()
                             if actual[k] != value})
            if mismatch:
                differences.append(dict(board=name, repeat=repeat + 1, mismatch=mismatch))
            rows.append(dict(board=name, repeat=repeat + 1, actual=actual, matches=not mismatch))
            totals[repeat][0] += actual["native"][0]
            totals[repeat][1] += actual["native"][1]
            totals[repeat][2] += actual["drc"]
    if len(reference) != count:
        raise RuntimeError("Unexpected suite size")
passed = not differences and totals == [[6228, 7523, 0], [6228, 7523, 0]]
result = dict(source=source, reference=expected["source"], passed=passed, totals=totals,
              differences=differences, rows=rows)
(out / "verdict.json").write_text(json.dumps(result, indent=2) + "\n")
summary = (f"# #104 merged equivalence\n\nSource {source} against matched B1 and PC output.\n\n"
           f"Pass: {passed}. Totals (routed, connections, DRC): {totals}.\n\n"
           f"Board repeats matched: {sum(row['matches'] for row in rows)}/{len(rows)}.\n\n"
           f"Differences: {differences}.\n")
(out / "report.md").write_text(summary)
with open(os.environ["GITHUB_STEP_SUMMARY"], "a") as report:
    report.write(summary)
if not passed:
    raise SystemExit(1)
