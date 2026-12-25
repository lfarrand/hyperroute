#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare frozen anchors with the read-only floorplan command. Never pass labels to it."""
import argparse
from collections import Counter, defaultdict
from hashlib import sha256
import json
from pathlib import Path
import tempfile
import xml.etree.ElementTree as ET

from kicad_roundtrip import run_hidden

ROOT = Path(__file__).resolve().parents[1]
LABELS = ROOT / "bench" / "region_labels"
MISSING = "unclassified"


def score(case, report):
    """Match region membership on labelled anchors only. Block names are arbitrary."""
    counts = Counter()
    errors = []
    expected = {}
    for block, (kind, members) in case["regions"].items():
        for ref in members.split():
            if ref in expected or ref in case["excluded"]:
                raise ValueError(f"Conflicting labels for {ref}")
            expected[ref] = (block, kind)

    assignments = defaultdict(list)
    for i, region in enumerate(report["regions"]):
        for ref in region["member_refs"]:
            assignments[ref].append(i)

    def compare(category, key, want, got):
        counts[category] += 1
        if got == want:
            counts[category + "_ok"] += 1
        else:
            counts[category + "_missing"] += got == MISSING
            errors.append(f"{category} {key} | {want} | {got}")

    # A duplicate reference cannot identify one footprint.
    counts["no_evidence"] = sum(len(r["member_refs"]) for r in report["regions"]
                                if not r["evidence"]["has_evidence"])
    counts["part_unlabelled"] = sum(ref not in expected and ref not in case["excluded"]
                                   for r in report["regions"] for ref in r["member_refs"])
    counts["net_unlabelled"] = sum(n["name"] not in case["nets"] for n in report["nets"])
    resolved = {}
    for ref, (_, want) in expected.items():
        got = MISSING
        if len(assignments[ref]) == 1:
            i = assignments[ref][0]
            region = report["regions"][i]
            if region["evidence"]["has_evidence"]:
                got = region["kind"]
                resolved[ref] = i
        compare("part", ref, want, got)

    for block, (kind, members) in case["regions"].items():
        refs = set(members.split())
        ids = {resolved.get(ref) for ref in refs}
        got = MISSING
        if None not in ids:
            groups = []
            for i in sorted(ids):
                region = report["regions"][i]
                anchors = set(region["member_refs"]).intersection(expected)
                groups.append(region["kind"] + " " + " ".join(sorted(anchors)))
            got = " / ".join(groups)
        compare("region", block, kind + " " + " ".join(sorted(refs)), got)

    nets = {net["name"]: net["role"] for net in report["nets"]}
    for name, role in case["nets"].items():
        if role not in ("unknown", "ambiguous"):
            compare("net", name, role, nets.get(name, MISSING))
    for category, labels, total in [
        ("part", case["excluded"], report["total_parts"]),
        ("net", case["nets"], report["total_nets"]),
    ]:
        for state in ("unknown", "ambiguous"):
            counts[category + "_" + state] = list(labels.values()).count(state)
        counts[category + "_total"] = total
    return counts, errors


def export(exe, board, dest):
    """Use separate files so that a stale export cannot pass the repeat check."""
    with tempfile.TemporaryDirectory() as tmp:
        pairs = []
        for n in (1, 2):
            svg = Path(tmp) / f"{n}.svg"
            report = Path(tmp) / f"{n}.json"
            # Compare the same region layer as the frozen item 175 pictures.
            proc = run_hidden([str(exe), "--pcb-in", str(board), "--floorplan-svg", str(svg),
                               "--no-floorplan-signals", "--report", str(report)], capture_output=True)
            if proc.returncode:
                raise RuntimeError(proc.stderr.decode(errors="replace").strip())
            pairs.append((svg.read_bytes(), report.read_bytes()))
        if pairs[0] != pairs[1]:
            raise ValueError("SVG or region report changed on the second export")
        image, data = pairs[0]
        if ET.fromstring(image).tag != "{http://www.w3.org/2000/svg}svg":
            raise ValueError("Expected an SVG document")
        dest.write_bytes(image)
        return json.loads(data), sha256(image).hexdigest()


def summary(name, split, c):
    def result(key):
        return f"{c[key + '_ok']}/{c[key]}" if c[key] else "n/a"

    def pair(suffix):
        return f"{c['part_' + suffix]}/{c['net_' + suffix]}"

    missing = "/".join(str(c[key + "_missing"]) for key in ("part", "region", "net"))
    return (f"| {name} | {split} | {result('part')} | {result('region')} | {result('net')} | "
            f"{pair('total')} | {pair('ambiguous')} | {pair('unknown')} | {missing} | "
            f"{pair('unlabelled')} | {c['no_evidence']} |")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--router", required=True, type=Path)
    parser.add_argument("--demos", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    cases = json.loads((LABELS / "labels.json").read_text(encoding="utf-8"))
    cases.append(dict(file="fixture/empty.kicad_pcb", split="fixture", regions={}, nets={},
                      excluded={"X1": "unknown"}))
    measure(args.router, args.demos, args.out, cases)


def measure(router, demos, out, cases):
    roots = {"demos": demos, "krt": ROOT / "bench/corpus/krt", "fixture": LABELS}
    totals = defaultdict(Counter)
    rows, details, hashes = [], [], []
    for case in cases:
        suite, filename = case["file"].split("/", 1)
        path = roots[suite] / filename
        dest = out / (path.stem + ".svg")
        try:
            report, digest = export(router, path, dest)
            counts, errors = score(case, report)
        except (ValueError, RuntimeError, OSError, ET.ParseError) as exc:
            raise SystemExit(f"{path}: {exc}") from exc
        hashes.append(f"{digest}  {dest.name}")
        split = case["split"]
        rows.append(summary(path.stem, split, counts))
        totals[split].update(counts)
        if errors:
            details.extend(["", "## " + path.stem, "", "| Label | Expected | Reported |", "|---|---|---|"])
            details.extend("| " + error + " |" for error in errors)

    for split in ("calibration", "verification"):
        rows.append(summary("Total", split, totals[split]))
    v = totals["verification"]
    target = "not evaluated"
    if v["part"]:
        target = "met" if 10 * v["part_ok"] >= 9 * v["part"] else "not met"
    lines = ["# Region agreement", "", f"Verification target of 90% on labelled parts is {target}.",
             "The first three scores show matches / labelled cases. The next three columns give part / net counts.",
             "Unclassified gives part / region / net misses that have no usable prediction.",
             "Unlabelled gives the other part / net counts. No evidence counts all parts in blocks without evidence.",
             "An unlabelled case has no score. Each slash in a reported region separates inferred blocks.", "",
             "| Board | Split | Parts | Regions | Nets | Total | Ambiguous | Unknown | Unclassified | Unlabelled | No evidence |",
             "|---|---|---|---|---|---|---|---|---|---|---|", *rows, *details]
    (out / "results.md").write_bytes(("\n".join(lines) + "\n").encode())
    (out / "svg.sha256").write_bytes(("\n".join(hashes) + "\n").encode())


if __name__ == "__main__":
    main()
