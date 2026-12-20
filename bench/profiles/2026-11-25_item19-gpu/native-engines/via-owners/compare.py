# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reopen full four-arm screens and report whole-route, preparation and negotiation times."""
import argparse
import hashlib
import json
import math
from pathlib import Path
from statistics import median
import sys

here = Path(__file__).resolve().parent
sys.path.insert(0, str(here.parents[4] / "tools"))
from ab_bench import session_hash


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def summary(values):
    return dict(median=median(values), minimum=min(values), maximum=max(values))


MEASURES = (("wall_s", "Whole route"), ("static_build_s", "Static build"), ("negotiation_s", "Negotiation"),
            ("second_chance_s", "Second chance"), ("combined_s", "Negotiation plus second chance"))


def target_seconds(report, key):
    phases = report["phases"]
    passes = [p for p in phases if p["phase"].startswith("negotiate ")]
    if ([p["phase"] for p in passes] != [f"negotiate {n + 1}" for n in range(report["iterations"])]
            or any(not math.isfinite(p["seconds"]) or p["seconds"] < 0 for p in phases)):
        raise ValueError(f"invalid phase data in {key}")
    chance, = [p["seconds"] for p in phases if p["phase"] == "second chance"]
    return sum(p["seconds"] for p in passes), chance


def compare(timings, inputs, references, control, candidate):
    settings = read(timings / "settings.json")
    engine = settings["engine"]
    modes = ["cpu", engine, "candidate-cpu", "candidate-" + engine]
    if engine not in ("metal", "hip") or settings["modes"] != modes:
        raise ValueError("expected two CPUs and two native GPU arms")
    suffix = ".so" if engine == "metal" else ".dll"
    for image, key in ((control, "router"), (candidate, "candidate_router")):
        module = image.with_name(f"hr_gpu_{engine}{suffix}")
        if sha(image) != settings[key] or sha(module) != settings["module"]:
            raise ValueError(f"timing binary changed: {image}")
    manifest = read(inputs / "input-manifest.json")["boards"]
    packet = here.parent.parent / "neighbour-packets"
    canonical = {r["board"]: r for r in map(json.loads, (packet / "current-verify.jsonl").read_text().splitlines())
                 if r["mode"] == "trace-cpu" and r["round"] == 0}
    rules = read(packet / "current-verify-settings.json")["rules"]
    keys = ("connections", "connections_routed", "expansions", "searches")
    gold = {}
    for board, meta in settings["boards"].items():
        ref = canonical[board]
        digest = sha(inputs / "ab/dsns" / (board + ".dsn"))
        if (meta != manifest[board] or digest != ref["dsn_sha256"] or digest != meta["dsn_sha256"]
                or meta["project_rules"] != rules[board]):
            raise ValueError(f"input or project rules differ for {board}")
        base = references / f"{board}-1-cpu"
        report = read(base.with_suffix(".json"))
        if any(report[k] != ref[k] for k in keys) or session_hash(base.with_suffix(".ses")) != ref["session"]:
            raise ValueError(f"saved scalar reference differs for {board}")
        gold[board] = report
    remaining = {(b, r, m) for b in gold for r in range(1, 4) for m in modes}
    samples = []
    raw = (timings / "runs.jsonl").read_bytes()
    if not raw.endswith(b"\n"):
        raise ValueError("unfinished timing row")
    for row in map(json.loads, raw.splitlines()):
        board, trial, mode = key = (row["board"], row["round"], row["mode"])
        if key not in remaining:
            raise ValueError(f"unexpected or repeated row: {key}")
        remaining.remove(key)
        report = read(timings / f"{board}-{trial}-{mode}.json")
        copper = session_hash(timings / f"{board}-{trial}-{mode}.ses")
        ref = canonical[board]
        if (row["session"] != copper or copper != ref["session"] or row["dsn_sha256"] != ref["dsn_sha256"]
                or report["stopped_early"] or report["workers"] != 1
                or any(report[k] != ref[k] or row[k] != report[k] for k in keys)
                or report["work"]["via_checks"] != gold[board]["work"]["via_checks"]):
            raise ValueError(f"route or work differs: {key}")
        if (row["large_pages"] != report["large_pages"]["status"]
                or row["large_pages"] != ("ok" if engine == "hip" else "unsupported")
                or row["device_opened"] != mode.endswith(engine)):
            raise ValueError(f"unexpected route settings: {key}")
        phases = report["phases"]
        if [p["phase"] for p in phases] != [p["phase"] for p in gold[board]["phases"]]:
            raise ValueError(f"phase sequence differs: {key}")
        negotiation, chance = target_seconds(report, key)
        prep, = [p["seconds"] for p in phases if p["phase"] == "static build"]
        wall = row["wall_s"]
        if not math.isfinite(wall) or wall <= 0:
            raise ValueError(f"invalid whole-route time: {key}")
        samples.append(dict(board=board, round=trial, mode=mode, wall_s=wall,
                            static_build_s=prep, negotiation_s=negotiation, second_chance_s=chance,
                            combined_s=negotiation + chance))
    if remaining:
        raise ValueError(f"{len(remaining)} timing rows outstanding")
    groups = []
    for board in gold:
        for mode in modes:
            rows = [r for r in samples if r["board"] == board and r["mode"] == mode]
            groups.append(dict(board=board, mode=mode, **{
                k: summary([r[k] for r in rows]) for k, _ in MEASURES
            }))
    return dict(engine=engine, settings_sha256=sha(timings / "settings.json"),
                journal_sha256=sha(timings / "runs.jsonl"), trials=samples, groups=groups)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("timings", "inputs", "references", "control", "candidate", "output"):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    result = compare(args.timings, args.inputs, args.references, args.control, args.candidate)
    args.output.write_text(json.dumps(result, indent=2) + "\n")
