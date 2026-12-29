#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Repeat the read-only item 264 audit. Write the count record to standard output."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools"))
from bench import DEMOS, corpus_boards  # noqa: E402


def counts(report):
    rows = report["nets"]
    selected = [t for row in rows.values() for t in row["targets"]]
    missing = sorted(net for net, row in rows.items() if not row["targets"])
    assert report["metric"] == "physical access only"
    assert report["net_count"] == len(rows)
    assert report["excluded_nets"] == 0 and not any(row["do_not_probe"] for row in rows.values())
    assert report["no_access"] == missing
    assert report["nets_with_access"] == len(rows) - len(missing)
    assert report["target_count"] == len(selected)
    profile = report["profile"]
    for i, t in enumerate(selected):
        assert t["diameter_um"] >= profile["min_diameter_um"]
        assert t["side"] in ("F.Cu", "B.Cu")
        for other in selected[:i]:
            gap = math.hypot(t["x_um"] - other["x_um"], t["y_um"] - other["y_um"])
            assert gap + 1e-9 >= profile["min_pitch_um"]
    result = dict(nets=len(rows), nets_with_access=report["nets_with_access"], no_access=len(missing),
                  targets=len(selected), pitch_conflicts=sum(len(r["pitch_conflicts"]) for r in rows.values()),
                  unknown_mask_faces=sum(len(r["unknown_mask"]) for r in rows.values()),
                  unknown_heights=len(report["unknown_height"]), missing_outlines=len(report["missing_body_outline"]))
    for kind in ("test_pad", "through_hole_pin", "via"):
        result[kind] = sum(t["kind"] == kind for t in selected)
    assert result["test_pad"] + result["through_hole_pin"] + result["via"] == len(selected)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("router", type=Path)
    parser.add_argument("demos", type=Path)
    args = parser.parse_args()
    version = subprocess.check_output(["kicad-cli", "version"], text=True).strip()
    assert version == "10.0.9"
    demos = [args.demos / (name + ".kicad_pcb") for name in DEMOS]
    _, corpus = corpus_boards(str(ROOT / "bench/corpus/krt"))
    assert len(demos) == 8 and len(corpus) == 21
    boards = [("demo", p) for p in demos] + [("krt", Path(p)) for p, _ in corpus]
    results = []
    profile = None
    with tempfile.TemporaryDirectory() as folder:
        fixture = Path(folder) / "fixture.json"
        fixture.write_text("{}\n", encoding="utf-8")
        for suite, path in boards:
            digest = hashlib.sha256(path.read_bytes()).hexdigest()
            command = [args.router.resolve(), "--pcb-in", path, "--test-access", fixture]
            raw = subprocess.check_output(command)
            assert raw == subprocess.check_output(command), path.name
            assert digest == hashlib.sha256(path.read_bytes()).hexdigest()
            report = json.loads(raw)
            if profile is None:
                profile = report["profile"]
            assert report["profile"] == profile
            results.append(dict(suite=suite, board=path.stem, input_sha256=digest, **counts(report)))
    totals = {key: sum(r[key] for r in results) for key in results[0] if isinstance(results[0][key], int)}
    print(json.dumps(dict(kicad=version, metric="physical access only", profile=profile,
                          totals=totals, boards=results), indent=2))


if __name__ == "__main__":
    main()
