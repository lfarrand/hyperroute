"""Compare landing stacks using the matched native reports and session bytes."""
from collections import defaultdict
import json
import os
from pathlib import Path
import re

labels = ("a1", "a2", "b1", "b2")
captures, out = Path("captures"), Path("verdict")
out.mkdir()
pins = json.loads(Path(__file__).with_name("pins.json").read_text())
arms = {name: {} for name in labels}
unstable = []
for arm in labels:
    for suite, expected in (("demos", 8), ("krt", 21)):
        receipt = json.loads((captures / f"landing-{arm}-{suite}" / "capture.json").read_text())
        if (receipt["source"] != pins[arm] or receipt["arm"] != arm or receipt["suite"] != suite
                or len(receipt["repeats"]) != 2):
            raise RuntimeError(f"{arm}/{suite}: incomplete or unpinned run")
        left, right = receipt["repeats"]
        if left.keys() != right.keys() or len(left) != expected or arms[arm].keys() & left.keys():
            raise RuntimeError(f"{arm}/{suite}: board roster mismatch")
        for board, first in left.items():
            second = right[board]
            if any(first[k] != second[k] for k in ("ses_sha256", "native", "router", "expansions")):
                unstable.append((arm, board))
            arms[arm][board] = [first, second]
if any(arm.keys() != arms["a1"].keys() for arm in arms.values()):
    raise RuntimeError("Missing boards in comparison")


def findings(row):
    groups = defaultdict(list)
    for finding in row["route_induced_drc"]:
        items = sorted((re.sub(r", length [\d.]+ mm", "", i["description"]), i["pos"]["x"], i["pos"]["y"])
                       for i in finding["items"])
        groups[(finding["type"], tuple(i[0] for i in items))].append(tuple(i[1:] for i in items))
    return groups


def unmatched(left, right):
    """Match type, description and both native item positions to 2 µm, with multiplicity."""
    base = findings(left)
    additions, removals = [], []
    for key, values in sorted(findings(right).items()):
        remaining = base.get(key, [])
        for candidate in values:
            match = next((i for i, old in enumerate(remaining)
                          if all(abs(x - y) <= 0.002 for point, fixed in zip(candidate, old)
                                 for x, y in zip(point, fixed))), None)
            if match is None:
                additions.append([key, candidate])
            else:
                del remaining[match]
    for key, values in sorted(base.items()):
        for position in values:
            removals.append([key, position])
    return {"added": additions, "removed": removals}


def measurements(first, second):
    return (first["native"], [first["drc"], second["drc"]], first["expansions"])


def arm_text(stats):
    native, drc, exp = stats
    return f"{native[0]}/{native[1]} · {drc[0]},{drc[1]} · {exp:,}"


def delta_text(before, after, positions, same):
    native, drc, exp = before
    n, d, e = after
    route_delta = f"{n[0]-native[0]:+d}"
    if n[1] != native[1]:
        route_delta += f"/{n[1]-native[1]:+d}"
    reports = f"{d[0]-drc[0]:+d},{d[1]-drc[1]:+d}"
    geometry = ",".join(f"+{len(p['added'])}/−{len(p['removed'])}" for p in positions)
    ses = "same" if same else "changed"
    return f"{route_delta} · {reports} · {e-exp:+,} · {geometry} · {ses}"


lines = ["# #98 landing-base comparison", "",
         "Each arm cell shows KiCad routed/total · route-induced DRC in runs 1 and 2 · A* expansions.",
         "Each delta cell shows changes in those fields, added/removed DRC positions in both runs, and SES equality.",
         "Position matches use violation type and native item description and coordinates, with 2 µm tolerance and multiplicity.",
         "On ulx3s, earlier runs differed by up to four KiCad findings on identical copper because KiCad selects different witnesses.",
         "A reported position difference between matching sessions describes witness selection. Hosted wall time is excluded.",
         "",
         "| Board | A1 | A2 | B1 | B2 | A2 − A1 | B2 − B1 |",
         "| --- | --- | --- | --- | --- | --- | --- |"]
totals = {a: [[0, 0], [0, 0], 0] for a in labels}
comparisons = {}
for board in arms["a1"]:
    runs = [arms[a][board] for a in labels]
    values = [measurements(*r) for r in runs]
    for arm, (n, d, e) in zip(labels, values):
        target = totals[arm]
        for i in range(2):
            target[0][i] += n[i]
            target[1][i] += d[i]
        target[2] += e
    pairwise = []
    for x, y in [(0, 1), (2, 3)]:
        changes = [unmatched(a, b) for a, b in zip(runs[x], runs[y])]
        same = runs[x][0]["ses_sha256"] == runs[y][0]["ses_sha256"]
        pairwise.append(dict(positions=changes, same_session=same))
    comparisons[board] = dict(a2_minus_a1=pairwise[0], b2_minus_b1=pairwise[1])
    if any(v != values[0] for v in values[1:]) or any(
            r[0]["ses_sha256"] != runs[0][0]["ses_sha256"] for r in runs[1:]) or any(
            p["added"] or p["removed"] for item in pairwise for p in item["positions"]):
        cells = [arm_text(v) for v in values]
        for (x, y), pair in zip([(0, 1), (2, 3)], pairwise):
            cells.append(delta_text(values[x], values[y], pair["positions"], pair["same_session"]))
        lines.append(f"| {board} | " + " | ".join(cells) + " |")
cells = [arm_text(totals[a]) for a in labels]
for a, b, key in [("a1", "a2", "a2_minus_a1"), ("b1", "b2", "b2_minus_b1")]:
    changes = [{"added": [], "removed": []}, {"added": [], "removed": []}]
    for row in comparisons.values():
        for acc, value in zip(changes, row[key]["positions"]):
            acc["added"].extend(value["added"])
            acc["removed"].extend(value["removed"])
    cells.append(delta_text(totals[a], totals[b], changes, all(r[key]["same_session"] for r in comparisons.values())))
lines.append("| **Total (29)** | " + " | ".join(cells) + " |")
lines += ["", f"Repeat determinism failures: {unstable}.", "",
          "Pinned sources: " + ", ".join(f"{a.upper()} {pins[a]}" for a in labels) + "."]
report = "\n".join(lines) + "\n"
(out / "report.md").write_text(report)
(out / "verdict.json").write_text(json.dumps(dict(pins=pins, arms=arms, comparisons=comparisons,
                                                totals=totals, determinism_failures=unstable), indent=2) + "\n")
with open(os.environ["GITHUB_STEP_SUMMARY"], "a") as summary:
    summary.write(report)
