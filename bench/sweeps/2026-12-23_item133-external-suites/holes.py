"""List each new hole-clearance error of a saved external run, with the facts that show its origin.

Run: python3 -I holes.py SCRATCH OUTPUT.csv
For each error: the hole, the other item, the distances of KiCad, the rule that the router received,
and if the DSN has a record of the hole. No board is routed.
"""
from collections import Counter
import csv
import json
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools"))
import kicad_roundtrip as rt  # noqa: E402

FIELDS = "board required_mm actual_mm rule hole other hole_record router_hole_rule_um".split()


def load(path):
    return json.loads(path.read_text(encoding="utf-8"))


def main(work, output):
    results = work / "results.json"
    out = []
    for row in load(results if results.is_file() else work / "partial.json")["rows"]:
        new = Counter(s for s in row.get("hyperroute", {}).get("new_violations", []) if s.startswith("hole_clearance|"))
        if not new:
            continue
        route = work / row["artifact_dir"] / "route"
        dsn = (route / "board.dsn").read_text(encoding="utf-8")
        args = rt.project_rules(str(route / "board.kicad_pcb"))
        rule = args[args.index("--hole-clearance-um") + 1] if "--hole-clearance-um" in args else "none"
        for v in load(route / "board.routed.drc.json")["violations"]:
            key = rt.violation_signature(v)
            if not new[key]:
                continue
            new[key] -= 1
            # KiCad gives the item with the hole in either position. A pad is the fixed item.
            items = sorted(v["items"], key=lambda i: "pad" not in i["description"].lower())
            sizes = re.findall(r"([\d.]+) mm", v["description"])
            out.append(dict(
                board=row["id"], required_mm=sizes[0] if sizes else "", actual_mm=sizes[1] if len(sizes) > 1 else "",
                rule=v["description"], hole=items[0]["description"],
                other=" / ".join(i["description"] for i in items[1:]),
                hole_record=any("HR_PAD_V1_" + i["uuid"] in dsn for i in items), router_hole_rule_um=rule))
        if +new:
            raise ValueError(f"{row['id']}: {sum(new.values())} errors are not in the DRC report")
    with output.open("w", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=FIELDS, lineterminator="\n")
        writer.writeheader()
        writer.writerows(out)
    print(len(out), dict(Counter((r["board"], r["hole_record"]) for r in out)))


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]))
