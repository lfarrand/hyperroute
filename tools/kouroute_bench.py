#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compare KouRoute on copies of KiCad boards (item 547).

Update the external checkout and rebuild pfr before each block. Disable network
access for the block. Use KiCad's Python with NumPy. For example, run

  python3 tools/kouroute_bench.py --checkout ../KouRoute --build "gcc 13 -std=c99 -O2 -lm" \
      --suite krt --out ../results-krt

Use a new output directory for each suite. The complex suite requires local
Git LFS objects. Use --board for one input. A missing project excludes a board.
Use --require-dru if the input must have custom rules. The default policy
forbids new vias in pads. For a separate diagnostic after a timeout, use
--first-pass to limit route to one cycle and one iteration. Keep its results
separate from normal runs. The retry test uses a separate grid and no KiCad data.
"""
import argparse
from collections import Counter, defaultdict
import hashlib
import heapq
import importlib
import json
import math
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))
import connectivity_score as score  # noqa: E402
import kicad_roundtrip as rt  # noqa: E402

KICAD = "10.0.9"
RULES = (".kicad_pro", ".kicad_dru")
COPPER = {"segment", "arc", "via"}
ERRORS = (OSError, ValueError, TypeError, KeyError, RuntimeError, OverflowError, subprocess.SubprocessError, SystemExit)


class Unsupported(ValueError):
    """The input does not meet the conditions of the test."""


class TruncatedReport(ValueError):
    """A capped report excludes an input and invalidates an output."""


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def write(path, value):
    path.write_text(json.dumps(value, sort_keys=True, indent=2, allow_nan=False) + "\n", encoding="utf-8")


def digest(path):
    require(path.is_file() and not path.is_symlink(), f"Missing or indirect file {path.name}")
    value = rt.file_sha256(str(path))
    require(value, f"Cannot read {path.name}")
    return value


def hashes(board):
    return {ext: digest(board.with_suffix(ext)) for ext in (".kicad_pcb", *RULES)
            if ext == ".kicad_pcb" or board.with_suffix(ext).exists()}


def stage(src, dst):
    shutil.copyfile(src, dst)
    rt.copy_project_rules(str(src), str(dst))


def prepare(src, root, pcb, require_dru=False):
    required = RULES if require_dru else RULES[:1]
    for ext in (".kicad_pcb", *required):
        if not src.with_suffix(ext).is_file():
            raise Unsupported(f"Missing input {src.with_suffix(ext).name}")
    try:
        project = json.loads(src.with_suffix(".kicad_pro").read_bytes())
    except ValueError as exc:
        raise Unsupported(f"Invalid project file. {exc}") from exc
    if src.suffix != ".kicad_pcb" or not isinstance(project, dict) or not isinstance(project.get("board"), dict):
        raise Unsupported("Invalid board or project")
    dru = src.with_suffix(".kicad_dru")
    if dru.exists():
        # KiCad 10.0.9 can return success even for an unterminated rule.
        from native_roundtrip_check import parse_kicad_sexpr_list
        try:
            forms = parse_kicad_sexpr_list(dru.read_text(encoding="utf-8-sig"))
        except ValueError as exc:
            raise Unsupported(f"Invalid {dru.name}. {exc}") from exc
        if (not forms or forms[0].head() != "version" or forms[0].atom_at(1) != "1"
                or any(rule.head() != "rule" or not rule.atom_at(1) or not rule.find("constraint")
                       for rule in forms[1:])):
            raise Unsupported(f"Invalid or unsupported rules in {dru.name}")
    original = root / "original.kicad_pcb"
    stage(src, original)
    stripped = root / "stripped.kicad_pcb"
    with rt.seeded_uuids(pcb, str(original)):
        board = pcb.LoadBoard(str(original))
        # Keep locked copper outside the set that KiCad removes.
        locked = [t for t in board.GetTracks() if t.IsLocked()]
        locked.extend(t for t in board.GetDrawings() if t.IsLocked() and isinstance(t, pcb.PCB_SHAPE)
                      and pcb.IsCopperLayer(t.GetLayer()) and t.GetNetname())
        locked.extend(zone for zone in board.Zones() if zone.IsLocked() or zone.GetIsRuleArea())
        for item in locked:
            board.Remove(item)
        rt.strip_for_routing(pcb, board)
        for item in locked:
            board.Add(item)
        require(pcb.SaveBoard(str(stripped), board), "KiCad could not save the input")
    rt.copy_project_rules(str(original), str(stripped))
    return stripped


def inventory(path):
    """Keep all fixed data. Discard only the file writer and the zone fill cache."""
    roots = rt.sexpr_parse(path.read_text(encoding="utf-8"))
    require(len(roots) == 1 and roots[0][:1] == ["kicad_pcb"], "Invalid board file")
    fixed, copper = Counter(), {}
    for node in roots[0][1:]:
        require(isinstance(node, list) and node and isinstance(node[0], str), "Invalid board object")
        kind = node[0]
        if kind in COPPER:
            ids = [field[1] for field in node[1:] if isinstance(field, list) and field[:1] == ["uuid"]
                   and len(field) == 2]
            require(len(ids) == 1 and isinstance(ids[0], str) and ids[0] and ids[0] not in copper,
                    "Invalid copper UUID")
            copper[ids[0]] = node
        elif kind not in ("generator", "generator_version"):
            if kind == "zone":
                node = [v for v in node if not (isinstance(v, list) and v[:1] == ["filled_polygon"])]
            fixed[json.dumps(node)] += 1
    return fixed, copper


def normalized(node):
    """Ignore new UUIDs, object order and the direction of a track."""
    fields = [x for x in node[1:] if not (isinstance(x, list) and x[:1] == ["uuid"])]
    ends = [x for x in fields if isinstance(x, list) and x and x[0] in ("start", "end")]
    if len(ends) == 2 and ends[0][1:] > ends[1][1:]:
        fields = [[x[0], *ends[1 - ends.index(x)][1:]] if x in ends else x for x in fields]
    return json.dumps([node[0], *fields])


def audit(before, after, row):
    fixed, protected = before
    current, copper = after
    changes = Counter()
    for delta in (fixed - current, current - fixed):
        for key, count in delta.items():
            changes[json.loads(key)[0]] += count
    lost = sorted(uid for uid, node in protected.items() if copper.get(uid) != node)
    row.update(changed_objects=dict(changes), lost_or_changed_copper=lost)
    require(not changes and not lost, "Fixed objects or protected copper changed")
    for uid, node in copper.items():
        if uid not in protected and node[0] == "via":
            require(["layers", "F.Cu", "B.Cu"] in node and "blind" not in node and "micro" not in node,
                    "New via is not a through via")
    labels = {uid: normalized(node) for uid, node in copper.items() if uid not in protected}
    row["copper_sha256"] = hashlib.sha256(json.dumps(sorted(labels.values())).encode()).hexdigest()
    return labels


def check_report(report, board):
    require(isinstance(report, dict) and report["kicad_version"] == KICAD
            and Path(report["source"]).name == board.name,
            "Wrong KiCad version or board in the report")
    for key in ("violations", "unconnected_items"):
        items = report[key]
        require(isinstance(items, list) and all(
            isinstance(v, dict) and v.get("type") and v.get("severity") in ("error", "warning")
            and isinstance(v.get("items"), list) and all(isinstance(i, dict) for i in v["items"])
            for v in items), f"Invalid {key}")
    counts = Counter(v["type"] for v in report["violations"])
    require(isinstance(report.get("included_severities"), list) and "error" in report["included_severities"]
            and isinstance(report.get("ignored_checks"), list), "Missing DRC check settings")
    if report.get("truncated") or report.get("unconnected_truncated"):
        raise TruncatedReport("Truncated DRC report")
    for kind, count in counts.items():
        if count >= rt.drc_limit(kind):
            raise TruncatedReport(f"Truncated DRC report ({count} {kind} violations)")
    opens = report["unconnected_items"]
    if rt._noswig().open_count(opens) is None:
        raise TruncatedReport(f"Truncated DRC report ({len(opens)} unconnected items)")
    return report


def referee(path, pcb, components=None):
    """Refill a separate copy. Keep the raw output for inspection."""
    copy = path.with_name(path.stem + "_checked.kicad_pcb")
    stage(path, copy)
    out = copy.with_suffix(".json")
    require(not out.exists() and not out.is_symlink(), "Stale referee report")
    cmd = ["kicad-cli", "pcb", "drc", "--format", "json", "--severity-error", "--severity-warning",
           "--refill-zones", "--save-board", "--all-track-errors", "--output", str(out), str(copy)]
    code, stdout, stderr = rt.run_tree(cmd, 1200)
    write(copy.with_suffix(".log"), dict(command=cmd, exit=code, stdout=stdout, stderr=stderr))
    require(code == 0, f"KiCad DRC failed with exit {code}")
    report = check_report(json.loads(out.read_bytes()), copy)
    rules, original = hashes(copy), hashes(path)
    require(all(rules.get(ext) == original.get(ext) for ext in RULES), "Referee rules changed")
    require(set(report["included_severities"]) == {"error", "warning"}, "Unexpected referee severity filter")
    board = pcb.LoadBoard(str(copy))
    board.BuildConnectivity()
    pads = list(board.GetPads())
    nets, edges = defaultdict(list), defaultdict(list)
    conn = board.GetConnectivity()
    for pad in pads:
        net = pad.GetNetname()
        if net:
            uid = pad.m_Uuid.AsString()
            nets[net].append(uid)
            for item in conn.GetConnectedItems(pad):
                if item.GetNetname() != net:
                    continue
                other = item.m_Uuid.AsString()
                if item.GetClass() == "PAD":
                    edges[net].append((uid, other))
                if components is not None:
                    # The ratsnest can select a different track on the same copper
                    # after a refill. Identify that component by its lowest pad UUID.
                    components[other] = min(uid, components.get(other, uid))
    groups = {net: score.canonical_pad_groups(ids, edges[net]) for net, ids in nets.items()}
    vias, in_pad, lengths = set(), set(), []
    for item in board.GetTracks():
        if item.Type() == pcb.PCB_VIA_T:
            uid = item.m_Uuid.AsString()
            vias.add(uid)
            if via_in_pad(item, pads):
                in_pad.add(uid)
        else:
            lengths.append(item.GetLength())
    # KiCad can enumerate identical tracks in a different order when UUIDs change.
    return dict(report=report, groups=groups, open_connections=sum(len(g) - 1 for g in groups.values()),
                tracks=len(lengths), length_nm=math.fsum(lengths), vias=len(vias), vias_in_pads=len(in_pad),
                pad_via_ids=sorted(in_pad))


def via_in_pad(via, pads):
    """Count a via once if its centre is on a pad on a common copper layer."""
    layers = set(via.GetLayerSet().CuStack())
    return any(pad.HitTest(via.GetPosition()) and layers.intersection(pad.GetLayerSet().CuStack())
               for pad in pads)


def validate_result(result, report, code, version):
    def counts(data, keys):
        require(all(type(data[k]) is int and data[k] >= 0 for k in keys), "Invalid result count")

    require(isinstance(result, dict), "Invalid result")
    counts(result, ("tracks", "vias", "open_before", "unconnected", "routing_errors", "other_errors", "warnings"))
    require(result["version"] == version and result["kicad"] == KICAD, "Wrong result version")
    require(isinstance(result["cycles"], list) and result["cycles"], "Missing cycle data")
    for index, cycle in enumerate(result["cycles"], 1):
        require(isinstance(cycle, dict), "Invalid cycle")
        counts(cycle, ("cycle", "tracks", "vias", "unconnected", "routing_errors"))
        require(cycle["cycle"] == index, "Invalid cycle number")
    for data in [result, *result["cycles"]]:
        require(type(data["seconds"]) in (float, int) and math.isfinite(data["seconds"])
                and data["seconds"] >= 0, "Invalid time")
    require(code == int(bool(result["unconnected"] or result["routing_errors"])), "Exit and result disagree")
    violations = report["violations"]
    require(result["types"] == dict(Counter(v["type"] for v in violations))
            and result["unconnected"] == len(report["unconnected_items"])
            and result["warnings"] == sum(v["severity"] == "warning" for v in violations)
            and result["routing_errors"] + result["other_errors"] + result["warnings"] == len(violations),
            "Result and final DRC disagree")


def identities(items, labels):
    # KiCad can choose any endpoint on the same connected component.
    return sorted(v["type"] + "|" + "|".join(sorted(labels.get(i["uuid"], i["uuid"]) for i in v["items"]))
                  if v["type"] == "unconnected_items" else rt.violation_signature(v) for v in items)


def evaluate(row, result, baseline, final, labels, components=None):
    report = final["report"]

    def membership(groups):
        return {net: sorted(uid for group in parts for uid in group) for net, parts in groups.items()}

    require(membership(final["groups"]) == membership(baseline["groups"]), "Pad membership changed")
    require(report["ignored_checks"] == baseline["report"]["ignored_checks"], "Ignored checks changed")
    errors = sum(v["severity"] == "error" for v in report["violations"])
    require(result["routing_errors"] + result["other_errors"] == errors
            and all(result[k] == final[k] for k in ("tracks", "vias"))
            and result["unconnected"] == len(report["unconnected_items"])
            and result["open_before"] == len(baseline["report"]["unconnected_items"]),
            "Result and referee counts disagree")
    new, comparison = rt.drc_comparison({"drc": report, "unrouted_baseline": baseline["report"]}, records=True)
    require(new is not None, "Incomplete referee reports. " + " ".join(comparison["reasons"]))

    row.update({k: v for k, v in final.items() if k not in ("report", "pad_via_ids")})
    row.update(violations=identities(report["violations"], labels), new_violations=identities(new, labels),
               unconnected=identities(report["unconnected_items"], {**labels, **(components or {})}))
    require(not set(final["pad_via_ids"]).difference(baseline["pad_via_ids"]), "New via in a pad")
    incomplete = row["open_connections"] or row["unconnected"] or row["violations"] or row["exit"]
    row["status"] = "partial" if incomplete else "complete"


def score_output(out, row, result, report, baseline, fixed, pcb):
    components = {}
    final = referee(out, pcb, components)
    labels = audit(fixed, inventory(out), row)
    reported = Counter(rt.violation_signature(v) for v in report["violations"] if v["severity"] == "error")
    checked = Counter(rt.violation_signature(v) for v in final["report"]["violations"] if v["severity"] == "error")
    require(reported == checked, "Final DRC and referee violations disagree")
    require(identities(report["unconnected_items"], components) ==
            identities(final["report"]["unconnected_items"], components),
            "Final DRC and referee open connections disagree")
    evaluate(row, result, baseline, final, labels, components)


def attempt(root, stripped, baseline, fixed, tool, pcb, timeout):
    root.mkdir()
    src, out = root / "input.kicad_pcb", root / "final.kicad_pcb"
    config = root / "policy.json"
    cmd = [sys.executable, tool["driver"], "route", src.name, "-o", out.name,
           "--keep-tracks", "--no-render", "--work", "work", "-c", config.name]
    row = dict(command=cmd, timeout_s=timeout, status="tool_failure")
    try:
        stage(stripped, src)
        settings = {"via_in_pad": False, "net_rules": [], "planes": {}, "pours": []}
        if tool.get("first_pass"):
            settings.update(cycles=1, router={"iterations": 1})
        write(config, settings)
        policy = digest(config)
        expected = hashes(stripped)
        require(hashes(src) == expected, "Input copy differs")
        marker = config.stat().st_mtime_ns
        code, stdout, stderr = rt.run_tree(cmd, timeout, cwd=str(root))
        row["exit"] = code
        (root / "stdout.log").write_text(stdout, encoding="utf-8")
        (root / "stderr.log").write_text(stderr, encoding="utf-8")
        require(hashes(src) == expected and digest(config) == policy, "Input or policy changed")
        if code is None:
            row.update(status="timeout", reason=f"KouRoute exceeded {timeout} s")
            return row
        require(code in (0, 1), f"KouRoute failed with exit {code}")
        result_file = root / "final_result.json"
        drc_file = root / "final_drc.json"
        for path in (out, result_file, drc_file):
            require(path.is_file() and not path.is_symlink() and path.stat().st_mtime_ns >= marker,
                    f"Missing or stale {path.name}")
        returned = hashes(out)
        require(all(returned.get(ext) == expected.get(ext) for ext in RULES), "Output rules changed")
        result = json.loads(result_file.read_bytes())
        report = check_report(json.loads(drc_file.read_bytes()), out)
        validate_result(result, report, code, tool["version"])
        score_output(out, row, result, report, baseline, fixed, pcb)
    except ERRORS as exc:
        row["reason"] = str(exc)
    finally:
        row["files"] = {str(f.relative_to(root)): digest(f) for f in root.rglob("*")
                        if f.is_file() and not f.is_symlink()}
        write(root / "run.json", row)
    return row


def compare(rows):
    """A failed check cannot establish that two runs give the same result."""
    if len(rows) < 2 or any(r["status"] not in ("complete", "partial") for r in rows):
        return dict(deterministic=None, differences=[])
    keys = ("status", "exit", "copper_sha256", "groups", "open_connections", "unconnected",
            "tracks", "length_nm", "vias", "vias_in_pads", "violations", "new_violations")
    differences = [k for k in keys if any(r[k] != rows[0][k] for r in rows[1:])]
    return dict(deterministic=not differences, differences=differences)


def verify_complex(path, info):
    """Check the local board, project and ancillary files against sources.json."""
    if not info.get("licence") or path.name not in info.get("size_bytes", {}):
        raise Unsupported("Missing licence or Git LFS size")
    for name, expected in info["sha256"].items():
        item = path.with_name(name)
        if not item.is_file() or (name in info["size_bytes"] and item.stat().st_size != info["size_bytes"][name]):
            raise Unsupported(f"Missing file or wrong Git LFS size for {name}")
        if digest(item) != expected:
            raise Unsupported(f"Wrong SHA-256 for {name}")
    required = [".kicad_pcb", ".kicad_pro"]
    if path.with_suffix(".kicad_dru").exists():
        required.append(".kicad_dru")
    if any(path.with_suffix(ext).name not in info["sha256"] for ext in required):
        raise Unsupported("Missing board or project hash")


def benchmark(path, root, tool, pcb, repeats, timeout, require_dru=False, complex_info=None):
    root.mkdir()
    record = dict(board=path.name, status="tool_failure", runs=[], deterministic=None)
    try:
        require(repeats >= 2 and timeout > 0, "Invalid run limits")
        if complex_info is not None:
            verify_complex(path, complex_info)
        if path.is_file():
            record["input"] = hashes(path)
        stripped = prepare(path, root, pcb, require_dru)
        record["stripped"] = hashes(stripped)
        require(record["input"] == hashes(root / "original.kicad_pcb"), "Source copy differs")
        require(all(record["input"].get(ext) == record["stripped"].get(ext) for ext in RULES),
                "Stripped board rules changed")
        fixed = inventory(stripped)
        try:
            baseline = referee(stripped, pcb)
        except TruncatedReport as exc:
            raise Unsupported(f"Cannot certify stripped board. {exc}") from exc
        if not baseline["groups"]:
            raise Unsupported("No pads with a net")
        record["baseline"] = baseline
        for index in range(repeats):
            row = attempt(root / str(index + 1), stripped, baseline, fixed, tool, pcb, timeout)
            record["runs"].append(row)
        record.update(compare(record["runs"]))
        statuses = {row["status"] for row in record["runs"]}
        record["status"] = next(k for k in ("tool_failure", "timeout", "partial", "complete") if k in statuses)
        require(hashes(path) == record["input"] and hashes(stripped) == record["stripped"], "Input changed")
        if record["status"] in ("tool_failure", "timeout"):
            record["reason"] = next(r.get("reason", "Time limit") for r in record["runs"]
                                    if r["status"] == record["status"])
    except ERRORS as exc:
        record.update(status="unsupported_input" if isinstance(exc, Unsupported) else "tool_failure",
                      reason=str(exc), deterministic=None)
    write(root / "board.json", record)
    return record


def search(start, goals, size, wall, cost, limit):
    """Find one path to the connected tree. Count each cell expansion."""
    queue = [(0, start)]
    distance, parent = {start: 0}, {start: None}
    work = 0
    while queue and work < limit:
        weight, cell = heapq.heappop(queue)
        if weight != distance[cell]:
            continue
        work += 1
        if cell in goals:
            path = set()
            while cell is not None:
                path.add(cell)
                cell = parent[cell]
            return path, work
        x, y = cell
        for nxt in ((x - 1, y), (x, y - 1), (x, y + 1), (x + 1, y)):
            if nxt in wall or not (0 <= nxt[0] < size[0] and 0 <= nxt[1] < size[1]):
                continue
            new = weight + 1 + cost[nxt]
            if new < distance.get(nxt, math.inf):
                parent[nxt], distance[nxt] = cell, new
                heapq.heappush(queue, (new, nxt))
    return set(), work


def retry_test(size, nets, wall, passes, expansions):
    """Compare three retry orders on a four-neighbour grid with unit capacity."""
    require(len(size) == 2 and all(type(n) is int and n > 0 for n in (*size, passes, expansions)),
            "Invalid work limit")
    wall = {tuple(pt) for pt in wall}
    pins = {name: list(map(tuple, points)) for name, points in nets.items()}
    require(pins and all(len(v) >= 2 for v in pins.values()) and
            all(pt not in wall and 0 <= pt[0] < size[0] and 0 <= pt[1] < size[1]
                for points in pins.values() for pt in points), "Invalid terminal")
    result = dict(size=size, nets=nets, wall=sorted(wall), passes=passes, expansions=expansions, strategies={})
    for strategy in ("selective", "full", "restart_failed_first"):
        routes = {name: set() for name in pins}
        opens = {name: len(points) - 1 for name, points in pins.items()}
        history, failed, total = Counter(), set(pins), 0
        rows = result["strategies"][strategy] = []
        for index in range(passes):
            order = list(pins)
            if strategy == "selective":
                order = [n for n in pins if n in failed]
            elif strategy == "restart_failed_first":
                order.sort(key=lambda n: n not in failed)
                history.clear()
            for name in order:
                routes[name].clear()
                opens[name] = len(pins[name]) - 1
            used = Counter(pt for path in routes.values() for pt in path)
            start = total
            for name in order:
                tree = {pins[name][0]}
                for point in pins[name][1:]:
                    path, work = search(point, tree, size, wall, history + used, expansions - total)
                    total += work
                    if path:
                        tree.update(path)
                        opens[name] -= 1
                routes[name] = tree
                used.update(tree)
            conflicts = {pt for pt, count in used.items() if count > 1}
            failed = {n for n in pins if opens[n] or routes[n] & conflicts}
            history.update(conflicts)
            rows.append(dict(pass_number=index + 1, order=order, conflicts=len(conflicts),
                             expansions=total - start, total_expansions=total,
                             open_connections=sum(opens.values())))
            if not failed or total >= expansions:
                break
    return result


def identify(checkout, build, pcb):
    import numpy

    def output(*args):
        return subprocess.check_output(args, cwd=checkout, text=True).strip()

    driver = checkout / "kouroute"
    engine = checkout / "pfr"
    if not engine.is_file():
        engine = checkout / "pfr.exe"
    require(output("kicad-cli", "version") == KICAD and pcb.GetBuildVersion().split("-")[0] == KICAD,
            "Use KiCad 10.0.9 for the CLI and pcbnew")
    require(not output("git", "status", "--porcelain", "--untracked-files=no"), "Modified KouRoute checkout")
    return dict(driver=str(driver), version=output(sys.executable, str(driver), "--version"),
                commit=output("git", "rev-parse", "HEAD"), build=build, pfr_sha256=digest(engine),
                python=platform.python_version(), numpy=numpy.__version__, kicad=pcb.GetBuildVersion())


def inputs(args):
    if args.board:
        return [(args.board, None)]
    if args.suite == "demos":
        from bench import DEMOS
        root = Path(rt.find_demo_root() or "/usr/share/kicad/demos")
        return [(root / (name + ".kicad_pcb"), None) for name in DEMOS]
    root = HERE.parent / "bench" / "corpus" / args.suite
    sources = json.loads((root / "sources.json").read_bytes()) if args.suite == "complex" else None
    return [(root / row["file"], sources.get(row["file"], {}) if sources is not None else None)
            for row in json.loads((root / "corpus.json").read_bytes())["boards"]]


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--board", type=Path)
    mode.add_argument("--suite", choices=["demos", "krt", "complex"])
    mode.add_argument("--retry-grid", type=Path, help="JSON with size, nets, wall, passes and expansions")
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--checkout", type=Path)
    parser.add_argument("--build", help="Compiler, version and flags")
    parser.add_argument("--require-dru", action="store_true")
    parser.add_argument("--first-pass", action="store_true", help="Stop after one route cycle and iteration")
    parser.add_argument("--repeats", type=int, default=2)
    parser.add_argument("--timeout", type=int, default=1200)
    args = parser.parse_args(argv)
    if args.retry_grid:
        args.out.mkdir()
        write(args.out / "retries.json", retry_test(**json.loads(args.retry_grid.read_bytes())))
        return 0
    if not args.checkout or not args.build or args.repeats < 2 or args.timeout < 1:
        parser.error("Supply the checkout and build, at least two runs and a positive timeout")
    pcbnew = importlib.import_module("pcbnew")
    tool = identify(args.checkout.resolve(), args.build, pcbnew)
    tool["first_pass"] = args.first_pass
    args.out.mkdir()
    write(args.out / "tool.json", tool)
    rows = []
    for index, (path, info) in enumerate(inputs(args), 1):
        with tempfile.TemporaryDirectory(dir=args.out) as work:
            root = Path(work) / "data"
            row = benchmark(path.resolve(), root, tool, pcbnew, args.repeats, args.timeout, args.require_dru, info)
            name = f"{index:02d}-{path.stem}"
            root.rename(args.out / name)
            rows.append(dict(directory=name, board=path.name, status=row["status"],
                             deterministic=row["deterministic"], reason=row.get("reason")))
            write(args.out / "summary.json", dict(suite=args.suite or "single", boards=rows))
    return int(any(row["status"] != "complete" or not row["deterministic"] for row in rows))


if __name__ == "__main__":
    sys.exit(main())
