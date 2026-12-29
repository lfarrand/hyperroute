# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run with the Python interpreter of KiCad from the repository root."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

import pcbnew


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(*args):
    return subprocess.check_output(args, text=True).strip()


def check_board(board, work, cli, base, portable, metal):
    output = work / board.name
    project = board.with_suffix(".kicad_pro")
    if project.exists():
        shutil.copyfile(project, output.with_suffix(".kicad_pro"))
    report = work / "report.json"
    drc = work / "drc.json"
    results = {"input_sha256": digest(board)}
    for label, binary, grid, threads in [
        ("baseline", base, False, 1),
        ("portable_default", portable, False, 1),
        ("metal_build_default", metal, False, 1),
        ("portable_grid", portable, True, 1),
        ("metal_1", metal, True, 1),
        ("metal_2", metal, True, 1),
        ("metal_3", metal, True, 1),
        ("metal_four_threads", metal, True, 4),
    ]:
        run(binary, "--pcb-in", board, "--place", "all", "--place-rounds", "1",
            "--threads", str(threads), "--place-report", report, "--pcb-out", output,
            *(["--placer-gpu"] if grid else []))
        data = json.loads(report.read_text())
        row = data["rounds"][0]
        assert row["placement_legal"] and row["placement_violations"] == 0
        assert row["verifier_violations"] == 0
        result = {"pcb_sha256": digest(output), "report_sha256": digest(report)}
        if grid:
            device = data["gpu_placement"]
            assert device["variant"] == ("metal-grid-lse" if binary == metal else "cpu-grid-lse")
            assert bool(device["fallback_reason"]) == (binary == portable)
            assert device["starts"] == device["scored"] == 8
            result["gpu_placement"] = device
        else:
            assert "gpu_placement" not in data
        for key in ("placement_violations", "verifier_violations", "connections_routed",
                    "connections", "vias", "total_length_mm", "expansions"):
            result[key] = row[key]
        if label in ("baseline", "portable_grid", "metal_1"):
            run(cli, "pcb", "drc", "--refill-zones", "--severity-error", "--format", "json",
                "-o", drc, output)
            checks = json.loads(drc.read_text())
            for key in ("violations", "unconnected_items"):
                result["kicad_" + key] = len(checks[key])
                assert not checks[key], checks[key]
            results[label] = result
        else:
            reference = results["metal_1" if grid else "baseline"]
            assert all(v == reference[k] for k, v in result.items()), (label, result, reference)
            results[label] = {k: result[k] for k in ("pcb_sha256", "report_sha256")}
    return results


def main():
    base, portable, metal, cli, demo = map(Path, sys.argv[1:])
    assert pcbnew.GetBuildVersion() == run(cli, "version") == "10.0.9"
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        run(sys.executable, "tools/kicad_roundtrip.py", "prepare", demo, root / "prepared")
        refusal = subprocess.run([metal, "--pcb-in", demo, "--place", "all", "--placer-gpu",
                                  "--pcb-out", root / "refused.kicad_pcb"], text=True, capture_output=True)
        assert refusal.returncode != 0 and "cannot verify copper pours" in refusal.stderr
        assert not (root / "refused.kicad_pcb").exists()
        results = {"base": "2aabd609fec1310cdcc5c96ef9829025c93110ea",
                   "compiler": run("c++", "--version").splitlines()[0],
                   "kicad": pcbnew.GetBuildVersion(), "machine_state": "in use",
                   "unstripped_demo_refused": True}
        for board in (Path("tests/fixtures/reuse-target.kicad_pcb"), root / "prepared" / demo.name):
            results[board.stem] = check_board(board, root, cli, base, portable, metal)
        print(json.dumps(results, indent=2))


if __name__ == "__main__":
    main()
