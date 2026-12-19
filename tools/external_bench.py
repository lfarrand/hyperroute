# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Run one external test set. See docs/OTHER_ROUTERS.md for licences and limits."""
import argparse
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import urllib.request
import zipfile

import kicad_roundtrip as rt


ROOT = Path(__file__).resolve().parents[1]
KICAD = "10.0.9"
# Keep the D3 preparation scripts at the revision that the KiCad 10 patches target.
SOURCES = {
    "koppar": ("Koppar-AI/autorouter-bench", "ac4b16dadfe6750e19af892acbb10242c1d2c8e9"),
    "corpus": ("punkfab/pcb-corpus", "1e999b4eefd5fdfcc90dc376d2882390245a8e0d"),
    "world": ("LGAI-Research/PCBWorld", "b3d62f5c37e7528670d112e03d9a90029f23f4f3"),
    "pcbench": ("PCBench/PCBench", "dec3be75cbdef74787625f9043c7391cd473bb64"),
}
# The first two sets use different manifests in the same repository.
SETS = {
    "koppar": (8, 1200, ("koppar",)),
    "zap25": (25, 1200, ("koppar",)),
    "pcb-corpus": (235, 600, ("corpus",)),
    "pcbworld": (119, None, ("world", "pcbench", "koppar")),
}


def load(path):
    return json.loads(path.read_text(encoding="utf-8"))


def fetch(work, key):
    """Extract files from a pinned GitHub source archive into a fresh directory."""
    repo, rev = SOURCES[key]
    archive = work / (key + ".zip")
    with urllib.request.urlopen(f"https://codeload.github.com/{repo}/zip/{rev}", timeout=300) as src:
        with archive.open("xb") as dst:
            shutil.copyfileobj(src, dst)
    folder = work / key
    folder.mkdir()
    with zipfile.ZipFile(archive) as source:
        for entry in source.infolist():
            root, _, relative = entry.filename.partition("/")
            if root != repo.split("/")[1] + "-" + rev or "\\" in relative or ":" in relative:
                raise ValueError(f"Unexpected archive member {entry.filename}")
            dest = (folder / relative).resolve()
            if entry.is_dir():
                continue
            if folder not in dest.parents or ".." in relative.split("/"):
                raise ValueError(f"Invalid archive path {entry.filename}")
            dest.parent.mkdir(parents=True, exist_ok=True)
            with source.open(entry) as src, dest.open("xb") as dst:
                shutil.copyfileobj(src, dst)


def manifest(work, suite):
    if suite == "pcbworld":
        d3 = load(work / "world/configs/datasets/d3.json")
        rows = [{"id": name, "split": level, "source": "PCBench/PCBs/" + name.split("_", 1)[1],
                 "licence": "Check the original design terms in PCBench"}
                for level in ("easy", "medium", "hard") for name in d3[level]["test"]]
        if Counter(r["split"] for r in rows) != {"easy": 99, "medium": 10, "hard": 10}:
            raise ValueError("Unexpected D3 test split")
    elif suite == "pcb-corpus":
        rows = [{"id": b["id"], "source": f"{b['repo']}@{b['commit']}/{b['path']}",
                 "licence": b["licence"], "clean_reference": b["ref_drv"] == 0}
                for b in load(work / "corpus/manifest.json")]
    else:
        name = "manifest.json" if suite == "koppar" else "manifest-zap25.json"
        rows = [{"id": b["name"], "source": b["home"], "licence": b["licence"]}
                for b in load(work / "koppar/boards" / name)["boards"]]
    ids = [r["id"] for r in rows]
    if len(ids) != SETS[suite][0] or len(set(ids)) != len(ids):
        raise ValueError(f"Missing or duplicate {suite} board")
    for name in ids:
        if name.split("_", 1)[-1] in ("", ".", "..") or any(c in name for c in "/\\:"):
            raise ValueError(f"Invalid board name {name!r}")
    return rows


def command(args, **kwargs):
    return rt.run_hidden([str(x) for x in args], check=True, **kwargs)


def check_versions(python):
    checks = {"kicad-cli": ["kicad-cli", "version"]}
    if python:
        checks["pcbnew"] = [python, "-c", "import pcbnew; print(pcbnew.GetBuildVersion())"]
    versions = {}
    for name, cmd in checks.items():
        value = command(cmd, capture_output=True, text=True).stdout.strip()
        if value != KICAD:
            raise ValueError(f"Expected {name} {KICAD}, got {value!r}")
        versions[name] = value
    return versions


def prepare(work, suite, rows, python):
    """Run only the pinned upstream preparation scripts. No engine or policy is needed."""
    if suite == "pcb-corpus":
        return
    env = dict(os.environ, KICAD_PYTHON=str(python), PCBNEW_PYTHON=str(python),
               KICAD_CLI=shutil.which("kicad-cli"), PYTHONUTF8="1")
    if suite != "pcbworld":
        env.update(BENCH_WORK=str(work), BOARD_SET="zap25" if suite == "zap25" else "")
        command([sys.executable, work / "koppar/scripts/fetch_boards.py"], cwd=work, env=env)
        return

    world = work / "world"
    patches = work / "koppar/pcbworld/patches"
    command(["git", "apply", "--no-index", patches / "drc_fix-kicad10.patch",
             patches / "make_guide-kicad10.patch"], cwd=world)
    prep = world / "tools/datagen/pcbench_prep"
    guide = prep / "make_guide.py"
    # The upstream helper uses a fixed /tmp path. Keep it in this run on Windows too.
    code = guide.read_text(encoding="utf-8")
    helper = "Path('/tmp/_make_guide_refill_helper.py')"
    if code.count(helper) != 1:
        raise ValueError("Unexpected guide helper location")
    guide.write_text(code.replace(helper, "Path(__file__).with_name('_refill.py')"), encoding="utf-8")
    for row in rows:
        name = row["id"].split("_", 1)[1]
        shutil.copytree(work / "pcbench/PCBs" / name, work / "selected" / name)
    env.update(PCBENCH_PCBS_ROOT=str(work / "selected"), PCBENCH_V9_ROOT=str(work / "converted"),
               PCBENCH_NEWDRC_OUT=str(work / "guides"))
    for script in ("convert_v9.py", "drc_fix_v9.py"):
        command([sys.executable, prep / script, "--workers", "1"], cwd=work, env=env)
    command([sys.executable, guide, "--workers", "1", "--base-dir", work / "guides",
             "--stem", "processed_v9", "--suffix", "_guide_v3", "--log", work / "guide.json"],
            cwd=work, env=env)


def stage(work, suite, name, dest):
    """Pair the board and rules under one stem. Never write into the source tree."""
    if suite == "pcb-corpus":
        folder = work / "corpus/boards" / name
        source, rules = folder / "unrouted.kicad_pcb", folder / "board.kicad_pcb"
    elif suite == "pcbworld":
        folder = work / "guides" / name.split("_", 1)[1]
        source = rules = folder / "processed_v9_guide_v3.kicad_pcb"
    else:
        folder = work / "boards" / name
        source, rules = folder / "circuit.reference.kicad_pcb", folder / "circuit.kicad_pcb"
    dest.mkdir()
    board = dest / "board.kicad_pcb"
    shutil.copyfile(source, board)
    rt.copy_project_rules(str(rules), str(board))
    if not board.with_suffix(".kicad_pro").is_file():
        raise FileNotFoundError(f"Missing project for {name}")
    return board


def pad_groups(board):
    """Count components that contain pads, by net. Ignore isolated copper."""
    groups = Counter()
    seen = set()
    board.BuildConnectivity()
    conn = board.GetConnectivity()
    for pad in board.GetPads():
        net = pad.GetNetname()
        if not net or pad.m_Uuid.AsString() in seen:
            continue
        groups[net] += 1
        seen.add(pad.m_Uuid.AsString())
        for other in conn.GetConnectedItems(pad):
            if other.GetClass() == "PAD" and other.GetNetname() == net:
                seen.add(other.m_Uuid.AsString())
    return dict(groups)


def read_groups(python, board):
    # Keep PCBWorld's checker separate from the SWIG-free export and import.
    code = ("import pcbnew, sys, json; from external_bench import pad_groups; "
            "b = pcbnew.LoadBoard(sys.argv[1]); "
            "pcbnew.ZONE_FILLER(b).Fill(b.Zones()); "
            "print(json.dumps(pad_groups(b)), flush=True)")
    out = command([python, "-c", code, board], cwd=ROOT / "tools", capture_output=True, text=True)
    return json.loads(out.stdout)


def koppar_open(work, python, board):
    out = command([python, work / "koppar/scripts/kicad_board.py", "measure", board],
                  capture_output=True, text=True)
    for line in out.stdout.splitlines():
        if "__RESULT__" in line:
            return json.loads(line.split("__RESULT__", 1)[1])["unconnected"]
    raise ValueError("Koppar did not return a ratsnest count")


def errors(report):
    return Counter(v["type"] for v in load(Path(report["report"]))["violations"]
                   if v["severity"] == "error" and not v.get("excluded"))


def suite_score(suite, before, after, violations, reference=None):
    """Use upstream units and denominators. PCBWorld takes per-net group counts."""
    if suite == "pcbworld":
        if not before or before.keys() != after.keys() or any(not 1 <= after[n] <= before[n] for n in before):
            raise ValueError("D3 nets changed or pad groups split")
        required = sum(g - 1 for g in before.values())
        made = sum(g - after[n] for n, g in before.items())
        return {"required": required, "made": made, "routability": made / required if required else 1.,
                "errors": violations, "pass": made == required and violations == 0}
    if suite == "pcb-corpus":
        ratio = max(0., 1 - after / before) if before else 1.
        return {"connections": before, "open": after, "routed": round(ratio, 4),
                "errors": violations, "pass": after == 0 and violations == 0}
    added = violations - reference  # Counter subtraction drops non-positive counts.
    return {"connections": before, "open": after, "errors": sum(violations.values()),
            "completion_pct": round(100 * (1 - after / before), 2) if before else 100.,
            "added_by_type": dict(added), "net_new": sum(added.values()),
            "pass": after == 0 and not added}


def hyperroute_score(row):
    fresh = rt.new_violations(row["drc"], row["unrouted_baseline"])
    score = row["score"]
    return {**score, "new_violations": fresh, "pass": score["unconnected"] == 0 and not fresh}


def one(work, suite, name, folder, router, python, cap):
    board = stage(work, suite, name, folder)
    out = folder / "route"
    keep = suite in ("pcb-corpus", "pcbworld")
    row = rt.run(str(board), str(out), str(router), [], keep_pours=keep, route_timeout=cap, refill=True)
    inputs = {f.name: hashlib.sha256(f.read_bytes()).hexdigest() for f in folder.glob("board.kicad_*")}
    result = {"timed_out": row["timed_out"], "router_exit": row["router_exit"], "input_sha256": inputs}
    if "error" in row:
        return dict(result, error=row["error"])
    stripped, routed = out / board.name, out / "board.routed.kicad_pcb"
    if suite == "pcbworld":
        external = suite_score(suite, read_groups(python, stripped), read_groups(python, routed),
                               row["drc"]["violations"])
    elif suite == "pcb-corpus":
        # The corpus baseline counts the supplied unfilled input, then refills the output.
        initial = rt.drc(str(board), refill=False)
        external = suite_score(suite, initial["unconnected"], row["drc"]["unconnected"],
                               row["drc"]["violations"])
    else:
        reference = rt.drc(str(board), refill=True)
        external = suite_score(suite, koppar_open(work, python, stripped), koppar_open(work, python, routed),
                               errors(row["drc"]), errors(reference))
    return dict(result, suite_score=external, hyperroute=hyperroute_score(row))


def run_set(report, work, rows, router, python):
    rt.set_no_swig(True)
    results = report["rows"] = []
    for index, entry in enumerate(rows):
        try:
            data = one(work, report["suite"], entry["id"], work / str(index), router, python,
                       report["cap_seconds"])
        except (OSError, ValueError, RuntimeError, subprocess.SubprocessError, SystemExit) as exc:
            data = {"error": f"{type(exc).__name__}: {exc}"}
        results.append({**entry, **data})
        # An interrupted set must not look like a complete run.
        (work / "partial.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    report["totals"] = {
        "attempts": len(results), "unscored": sum("error" in r for r in results),
        "suite_pass": sum(r.get("suite_score", {}).get("pass", False) for r in results),
        "identity_pass": sum(r.get("hyperroute", {}).get("pass", False) for r in results),
    }
    path = work / "results.json"
    path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(path)
    return int(report["totals"]["unscored"] != 0)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("suite", choices=SETS)
    parser.add_argument("--scratch", type=Path, required=True, help="new directory outside this repository")
    parser.add_argument("--router", type=Path, required=True, help="HyperRoute executable")
    parser.add_argument("--kicad-python", type=Path, help="KiCad Python for upstream preparation and checks")
    parser.add_argument("--cap", type=int, help="local router limit in seconds for PCBWorld only")
    args = parser.parse_args(argv)
    work = args.scratch.resolve()
    if work == ROOT or ROOT in work.parents or work.exists():
        parser.error("use a new scratch directory outside the repository")
    count, cap, sources = SETS[args.suite]
    if cap is None:
        if not args.cap or args.cap < 1:
            parser.error("PCBWorld requires a positive local --cap")
    elif args.cap is not None:
        parser.error("this set has a fixed timeout")
    if args.suite != "pcb-corpus" and not args.kicad_python:
        parser.error("this set requires --kicad-python")
    python = args.kicad_python.resolve(strict=True) if args.kicad_python else None
    router = args.router.resolve(strict=True)
    if not router.is_file() or rt.router_kind(str(router)) != "hyperroute":
        parser.error("expected a HyperRoute executable")
    versions = check_versions(python)
    report = {"suite": args.suite, "expected": count, "cap_seconds": cap or args.cap,
              "cap_source": "local" if cap is None else "upstream harness",
              "sources": {SOURCES[k][0]: SOURCES[k][1] for k in sources}, "checkers": versions,
              "rules": "suite project and custom rules", "attempts_per_board": 1,
              "router_sha256": hashlib.sha256(router.read_bytes()).hexdigest(),
              "adapter_sha256": hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
              "replay_argv": [sys.executable, str(Path(__file__).resolve()),
                              *(sys.argv[1:] if argv is None else argv)]}
    work.mkdir(parents=True)
    for key in sources:
        fetch(work, key)
    rows = manifest(work, args.suite)
    prepare(work, args.suite, rows, python)
    return run_set(report, work, rows, router, python)


if __name__ == "__main__":
    sys.exit(main())
