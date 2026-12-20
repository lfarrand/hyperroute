"""Tabulate one item 11 screen's four artifacts (boards, per-net differences, interf_u conflicts).

Usage: python3 tabulate.py ARTIFACTS OUT, where ARTIFACTS holds the unzipped item11-<build>-<mode> folders.
"""
import csv
import hashlib
import json
import sys
from pathlib import Path

ARMS = ("reference-default", "reference-guided", "candidate-default", "candidate-guided")
TRIO = ("reference-default", "reference-guided", "candidate-guided")


def negotiate(router):
    return [p for p in router["phases"] if p["phase"].startswith("negotiate ")]


def writer(path):
    f = open(path, "w", newline="")
    return f, csv.writer(f, quoting=csv.QUOTE_ALL, lineterminator="\n")


def main(root, out):
    out.mkdir(parents=True, exist_ok=True)
    raw = {a: json.loads((root / f"item11-{a}/rows.json").read_text()) for a in ARMS}
    rows = {a: {r["board"]: r for r in raw[a]} for a in ARMS}
    boards = [r["board"] for r in raw["reference-default"]]
    hashes = {}
    for a in ARMS:
        lines = (root / f"item11-{a}/sessions.sha256").read_text().splitlines()
        hashes[a] = {Path(n).stem: d for d, n in (l.split(maxsplit=1) for l in lines)}

    f, w = writer(out / "boards.csv")
    w.writerow(["board", "arm", "kicad_routed", "kicad_total", "router_routed", "router_total", "expansions",
                "new_drc", "pass1_conflicts", "pass2_conflicts", "last_conflicts", "passes",
                "pass2_expansions", "ses_sha256"])
    for a in ARMS:
        for b in boards:
            r = rows[a][b]
            n = negotiate(r["router"])
            two = n[1] if len(n) > 1 else None
            w.writerow([b, a, r["score"]["routed"], r["score"]["connections"], r["router"]["connections_routed"],
                        r["router"]["connections"], r["router"]["expansions"], len(r["new_violations"]),
                        n[0]["conflict_nets"], two["conflict_nets"] if two else "", n[-1]["conflict_nets"],
                        len(n), two["expansions"] if two else "", hashes[a][b]])
    f.close()

    f, w = writer(out / "nets.csv")
    w.writerow(["board", "net", "default_missing", "default_reasons", "reference_guided_missing",
                "reference_guided_reasons", "candidate_guided_missing", "candidate_guided_reasons"])
    for b in boards:
        det = {a: {d["net"]: d for d in rows[a][b]["router"]["unrouted_details"]} for a in TRIO}
        for net in sorted(set().union(*det.values())):
            vals = [(det[a][net]["missing"], "; ".join(det[a][net]["reasons"])) if net in det[a] else (0, "")
                    for a in TRIO]
            if len(set(vals)) > 1:
                w.writerow([b, net] + [x for v in vals for x in v])
    f.close()

    traces = {a: json.loads((root / f"item11-{a}/interf-profile.json").read_text())[0]["router"] for a in TRIO}
    f, w = writer(out / "interf_u-early-conflicts.csv")
    w.writerow(["pass", "net", "default_vertices", "default_cells_hash", "reference_guided_vertices",
                "reference_guided_cells_hash", "candidate_guided_vertices", "candidate_guided_cells_hash"])
    for k in (1, 2, 3):
        per = {}
        for a in TRIO:
            p = negotiate(traces[a])[k - 1]
            cols = p["conflict_columns"]
            per[a] = {c[cols.index("name")]: (c[cols.index("vertices")], c[cols.index("cells_hash")])
                      for c in p["conflicts"]}
        for net in sorted(set().union(*per.values())):
            w.writerow([k, net] + [x for a in TRIO for x in per[a].get(net, (0, ""))])
    f.close()
    print(json.dumps({p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(out.glob("*.csv"))},
                     indent=1))


if __name__ == "__main__":
    main(Path(sys.argv[1]), Path(sys.argv[2]))
