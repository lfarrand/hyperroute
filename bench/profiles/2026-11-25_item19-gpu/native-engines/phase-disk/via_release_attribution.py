# SPDX-License-Identifier: AGPL-3.0-or-later
"""Join checked StudyPC via-mask reports with the overlap-audited release journal."""
import argparse
from collections import defaultdict
import csv
from hashlib import sha256
import json
from math import isfinite
from pathlib import Path, PureWindowsPath
import sys
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT.parent / "via-owners"))
from all_boards import logical_report
from compare import summary, target_seconds
from ab_bench import rotate_variants

MODES = ["cpu", "hip", "candidate-cpu", "candidate-hip"]
# 20261126-gfx1201/install-pins.json, itself pinned by stage/native-pins.json.
CONTROL = "2433fcd66dff885b2fffdfe71db8949a50a565ed23fde0a12be54f29a9b8f887"
CHECKS = ROOT / "studypc-via-lanes-checks.zip"
BUILD_PHASES = ("negotiation", "endgame", "second chance", "cleanup")
COUNTERS = ("searches", "expansions", "coarse_expansions")
WHOLE = "whole process"
COMBINED = "negotiation plus second chance"
REMAINDER = "whole outside endgame, second chance and cleanup"


def phase_groups(report):
    negotiation, chance = target_seconds(report, report["output"])
    groups = {"negotiation": []}
    for phase in report["phases"]:
        name = phase["phase"]
        if name.startswith("negotiate "):
            groups["negotiation"].append(phase)
        elif name in groups:
            raise ValueError(f"duplicate phase {name}")
        else:
            groups[name] = [phase]
    clocks = {name: sum(p["seconds"] for p in phases) for name, phases in groups.items()}
    clocks[COMBINED] = negotiation + chance
    return groups, clocks


def video_diagnostic():
    with ZipFile(ROOT / "m4-activation-stages.zip") as z:
        stages = json.loads(z.read("stage-counts.json"))
    with (ROOT / "via_mask_attribution_builds.csv").open() as f:
        builds = list(csv.DictReader(f))
    result = {}
    for phase in BUILD_PHASES:
        group = [r for r in builds if r["phase"] == phase]
        result[phase] = dict(diag_builds=len(group),
                             diag_original_visits=sum(int(r["original_visits"]) for r in group),
                             diag_skipped_visits=sum(int(r["saved"]) for r in group))
        for stage in ("block", "fine"):
            result[phase]["diag_" + stage + "_calls"] = (
                0 if phase == "negotiation" else stages[phase][stage]["calls"])
    if sum(r["diag_builds"] for r in result.values()) != 1182:
        raise ValueError("incomplete video builds")
    return result


def load_checks():
    with ZipFile(CHECKS) as z:
        settings = json.loads(z.read("checks/settings.json"))
        gold = json.loads(z.read("stage/golden.json"))
        checks = [json.loads(line) for line in z.read("checks/runs.jsonl").splitlines()]
        boards = [r["board"] for r in checks]
        if len(gold) != 29 or boards != settings["boards"] or set(boards) != set(gold) or len(boards) != 29:
            raise ValueError("incomplete board manifest")
        profiles = []
        diag = video_diagnostic()
        for row in checks:
            board = row["board"]
            report = json.loads(z.read(f"checks/{board}-0-hip.json"))
            if logical_report(report) != gold[board]["report"] or row["session"] != gold[board]["session"]:
                raise ValueError(f"logical reference differs for {board}")
            imp = json.loads(z.read(f"imports/{board}.json"))
            if imp["board"] != board or imp["dsn_sha256"] != row["dsn_sha256"] or imp["session"] != row["session"]:
                raise ValueError(f"check identity differs for {board}")
            groups, clocks = phase_groups(report)
            for metric in [*clocks, WHOLE, REMAINDER]:
                phases = groups.get(metric)
                seconds = clocks.get(metric)
                profile = dict(board=board, suite=imp["suite"], metric=metric, iterations=report["iterations"],
                               check_router_s=report["seconds"], check_metric_s=seconds,
                               check_pct_router=100 * seconds / report["seconds"] if seconds is not None else None,
                               check_hip_batches=row["batches"], check_hip_consumed=row["consumed"],
                               route_via_checks=report["work"]["via_checks"])
                for key in COUNTERS:
                    profile["phase_" + key] = sum(p[key] for p in phases) if phases is not None else None
                counts = diag.get(metric, {}) if board == "video" else {}
                profile.update({key: counts.get(key) for key in diag["negotiation"]})
                profiles.append(profile)
    return settings, gold, {r["board"]: r for r in checks}, profiles


def audit_rows(path, digest):
    audit = {}
    with path.open(newline="") as f:
        for row in csv.DictReader(f):
            key = row["board"], int(row["round"]), row["mode"]
            status = row["status"]
            if (row["journal_sha256"] != digest or key in audit or status not in {"clean", "overlap", "unknown"}
                    or not row["evidence"].strip()):
                raise ValueError(f"invalid overlap audit at {key}")
            audit[key] = status
    return audit


def read_trials(read, settings, gold, checks, audit, raw):
    """Read an item 1 verified timing directory, or the same members of a fixture ZIP."""
    timed = json.loads(read("settings.json"))
    boards = list(timed["boards"])
    if (timed["router"] != CONTROL or timed["candidate_router"] != settings["router"]
            or timed["module"] != settings["module"] or timed["engine"] != "hip" or timed["modes"] != MODES):
        raise ValueError("timing images or modes differ from the checked release")
    expected = [(b, r, mode) for r in range(1, 4) for b in (boards if r % 2 else reversed(boards))
                for mode in rotate_variants(MODES, r + boards.index(b))]
    rows = [json.loads(line) for line in raw.splitlines()]
    if (not raw.endswith(b"\n") or [(r["board"], r["round"], r["mode"]) for r in rows] != expected
            or set(expected) != set(audit)):
        raise ValueError("timing journal or overlap audit differs from ordered trials")
    samples = {}
    for row, key in zip(rows, expected, strict=True):
        board, rnd, mode = key
        ref = checks[board]
        report = json.loads(read(f"{board}-{rnd}-{mode}.json"))
        if (PureWindowsPath(report["input"]).name != board + ".dsn"
                or PureWindowsPath(report["output"]).name != f"{board}-{rnd}-{mode}.ses"
                or logical_report(report) != gold[board]["report"]
                or any(row[k] != ref[k] for k in ("dsn_sha256", "session", "connections",
                                                   "connections_routed", "searches", "expansions"))
                or timed["boards"][board]["dsn_sha256"] != ref["dsn_sha256"]
                or row["device_opened"] is not mode.endswith("hip")
                or row["large_pages"] != report["large_pages"]["status"] or row["large_pages"] != "ok"):
            raise ValueError(f"trial differs from checked release at {key}")
        _, clocks = phase_groups(report)
        wall = row["wall_s"]
        if not isfinite(wall) or wall <= 0:
            raise ValueError(f"invalid process time at {key}")
        clocks[WHOLE] = wall
        clocks[REMAINDER] = wall - sum(clocks[p] for p in ("endgame", "second chance", "cleanup"))
        samples[key] = clocks
    return samples


def joined_ranges(profiles, samples, audit):
    for profile in profiles:
        board, metric = profile["board"], profile["metric"]
        for engine in ("cpu", "hip"):
            values = defaultdict(list)
            for rnd in range(1, 4):
                keys = [(board, rnd, mode) for mode in (engine, "candidate-" + engine)]
                for key, role in zip(keys, ("control", "candidate"), strict=True):
                    if audit[key] == "clean":
                        seconds = samples[key][metric]
                        values[role].append(seconds)
                        values[role + "_pct"].append(100 * seconds / samples[key][WHOLE])
                if all(audit[k] == "clean" for k in keys):
                    values["paired_saving"].append(samples[keys[0]][metric] - samples[keys[1]][metric])
            result = dict(profile, engine=engine)
            for role in ("control", "candidate", "paired_saving"):
                vals = values[role]
                result[role + "_clean_n"] = len(vals)
                stats = summary(vals) if vals else {}
                for name in ("minimum", "median", "maximum"):
                    result[f"{role}_{name}_s"] = stats.get(name)
            for role in ("control", "candidate"):
                shares = values[role + "_pct"]
                stats = summary(shares) if shares else {}
                for name in ("minimum", "median", "maximum"):
                    result[f"{role}_{name}_pct_process"] = stats.get(name)
            if len(values["paired_saving"]) < 3:
                relation = "fewer than three clean pairs"
            elif max(values["candidate"]) < min(values["control"]):
                relation = "candidate lower"
            elif min(values["candidate"]) > max(values["control"]):
                relation = "candidate higher"
            else:
                relation = "ranges overlap"
            result["clean_range_relation"] = relation
            yield result


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--timings", type=Path, help="verified item 1 directory containing settings.json and runs.jsonl")
    p.add_argument("--audit", type=Path, help="complete per-trial overlap assessment CSV")
    args = p.parse_args()
    if bool(args.timings) != bool(args.audit):
        p.error("--timings and --audit go together")
    settings, gold, checks, rows = load_checks()
    if args.timings:
        def read(name):
            return (args.timings / name).read_bytes()
        config = json.loads(read("settings.json"))
        if list(config["boards"]) != list(checks):
            raise ValueError("expected all 29 boards in the checked order")
        raw = read("runs.jsonl")
        audit = audit_rows(args.audit, sha256(raw).hexdigest())
        if audit.get(("ulx3s", 2, "cpu")) != "overlap":
            raise ValueError("expected the documented ulx3s round-two CPU overlap")
        samples = read_trials(read, settings, gold, checks, audit, raw)
        rows = list(joined_ranges(rows, samples, audit))
    writer = csv.DictWriter(sys.stdout, fieldnames=list(rows[0]), lineterminator="\n")
    writer.writeheader()
    writer.writerows(rows)


if __name__ == "__main__":
    main()
