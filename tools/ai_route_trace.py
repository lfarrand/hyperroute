#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Export certified local route decisions. See docs/ARCHITECTURE.md, item 626."""

import argparse
from collections import defaultdict
import hashlib
import json
import math
from pathlib import Path
import re

import conflict_replay

FILES = {"board": "board.dsn", "session": "board.ses",
         "report": "report.json", "conflicts": "conflicts.json"}
COUNTS = ["net", "searches", "expansions", "solo_searches", "solo_expansions"]
TABLES = ("placement", "features", "labels", "graph", "runs")


def require(ok, message):
    if not ok:
        raise ValueError(message)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def encode(value):
    return (json.dumps(value, sort_keys=True, separators=(",", ":"), allow_nan=False) + "\n").encode()


def unique(pairs):
    result = {}
    for key, value in pairs:
        require(key not in result, "Duplicate key.")
        result[key] = value
    return result


def read(data):
    return json.loads(data, object_pairs_hook=unique)


def fields(row, names):
    require(type(row) is dict and row.keys() == set(names.split()), "Unexpected or missing fields.")


def count(n, minimum=0):
    require(type(n) is int and minimum <= n <= 2**63 - 1, "Invalid count.")
    return n


def number(n):
    require(type(n) in (int, float) and math.isfinite(n), "Invalid measurement.")
    return n


def flag(value):
    require(type(value) is bool, "Invalid flag.")
    return value


def sha(value):
    require(isinstance(value, str) and re.fullmatch("[a-f0-9]{64}", value), "Invalid digest.")
    return value


def index(rows, name):
    require(type(rows) is list, "Expected rows.")
    return unique((count(row[name]), row) for row in rows)


def authorize(ledger, hashes):
    """The local checker supplies the current snapshot. No self-certification in the report."""
    fields(ledger, "schema grants certificates")
    require(ledger["schema"] == "kr.route-ledger.v1", "Wrong ledger version.")
    matches = [c for c in ledger["certificates"] if c["inputs"] == hashes]
    require(len(matches) == 1, "Need one certificate for these files.")
    cert = matches[0]
    fields(cert, "inputs project_sha256 family_sha256 verified connectivity drc_after_refill kicad revoked")
    project, family = sha(cert["project_sha256"]), sha(cert["family_sha256"])
    require(cert["verified"] is True and cert["connectivity"] is True and cert["revoked"] is False
            and cert["drc_after_refill"] is True and cert["kicad"] == "10.0.9", "Incomplete certification.")
    grants = [g for g in ledger["grants"] if g["project_sha256"] == project]
    require(len(grants) == 1, "Missing or ambiguous grant.")
    grant = grants[0]
    fields(grant, "project_sha256 family_sha256 capture training revoked")
    require(grant["family_sha256"] == family and grant["capture"] is True
            and grant["training"] is True and grant["revoked"] is False, "Consent required.")
    return project, family


def graph(record, identity):
    """An incidence list. Never turn a competitor count into a pair of net IDs."""
    replay = conflict_replay.replay(record, identity["board_sha256"], identity["rules_sha256"])
    grid = identity["grid"]
    rows, by_net = [], defaultdict(list)
    for step in replay["steps"]:
        p = step["pass_number"]
        edges = []
        for cell in step["cells"]:
            if not cell["after"]:  # A removal from the previous pass.
                continue
            layer, x, y, net = (cell[k] for k in ("layer", "x", "y", "net"))
            require(layer < grid["layers"] and x < grid["nx"] and y < grid["ny"]
                    and net < grid["nets"] and cell["after"] < grid["nets"], "Cell outside the grid.")
            by_net[p, net].append(len(edges))
            edges.append(dict(cell=[layer, x, y], net=net, via=cell["kind"] == "via",
                              competitors=cell["after"]))
        rows.append(dict(pass_number=p, through=step.get("through", p), status=step["source"],
                         complete=step["source"] == "complete", edges=edges))
    return rows, by_net


def search_detail(detail, grid, slots):
    """Keep fine searches in their recorded order within each net. Coarse work stays in slots."""
    grouped = defaultdict(list)
    for s in detail["searches"]:
        fields(s, "net window corridor found expansions")
        net = count(s["net"])
        require(net in slots and slots[net] is not None, "Search outside the wave.")
        x0, y0, x1, y1 = map(count, s["window"])
        require(x0 <= x1 < grid["nx"] and y0 <= y1 < grid["ny"], "Invalid search window.")
        grouped[net].append(dict(window=[x0, y0, x1, y1], corridor=flag(s["corridor"]),
                                 status="found" if flag(s["found"]) else "failed",
                                 expansions=count(s["expansions"])))
    for net, searches in grouped.items():
        slot = slots[net]
        require(len(searches) <= slot["searches"] and
                sum(s["expansions"] for s in searches) <= slot["expansions"], "Search exceeds its slot.")
    return grouped


def net_windows(phase, order):
    if "nets" not in phase:
        return {}
    columns = phase["net_columns"]
    require(len(set(columns)) == len(columns), "Duplicate net columns.")
    tasks = index([dict(zip(columns, row, strict=True)) for row in phase["nets"]], "net")
    require(tasks.keys() == order.keys(), "Net profile does not match the pass.")
    for net, task in tasks.items():
        require(count(task["order"]) == order[net], "Net order changed.")
    return tasks


def slots_for(phase, wave, actions):
    require(phase["wave_columns"] == COUNTS, "Unsupported wave columns.")
    slots = {}
    for action, row in zip(actions, wave, strict=True):
        fields(action, "net seeded ripup_capped")
        net = count(action["net"])
        slot = dict(zip(COUNTS, row, strict=True))
        started = count(slot.pop("net"), -1)
        require(started in (-1, net), "Wrong wave slot.")
        for value in slot.values():
            count(value)
        if started == -1:
            require(not any(slot.values()), "Untried slot has work.")
            slot = None
        require(net not in slots, "Duplicate wave net.")
        slots[net] = slot
    return slots


def outcome(task, work, searches, frame, edges):
    complete, window = None, None
    if task is not None and work is not None:
        require(count(task["expansions"]) == work["expansions"] and
                count(task["solo_expansions"]) == work["solo_expansions"] and
                count(task["complete"]) <= 1, "Inconsistent net profile.")
        complete = bool(task["complete"])
        window = [number(task[k]) for k in ("x0", "y0", "x1", "y1")]
    status = "untried" if work is None else "failed" if complete is False else "measured"
    detail = "untried" if work is None else "omitted" if searches is None else "recorded"
    return dict(status=status, work=work, net_window=window, net_complete=complete,
                search_status=detail, searches=searches if work is not None else None,
                conflict_status=frame["status"], observed_edges=edges,
                conflict_count=len(edges) if frame["complete"] else None)


def decisions(trace, phases, frames, by_net):
    grid, detail = trace["grid"], trace["detail"]
    if detail is not None:
        fields(detail, "pass wave wide_index fingerprint via_cost searches")
        target = count(detail["pass"], 1), count(detail["wave"], 1)
    passes = index(trace["passes"], "pass")
    require(passes.keys() == phases.keys() and sorted(passes) == list(range(1, len(passes) + 1)),
            "Missing negotiation pass.")
    wide = 0
    for p, plan in sorted(passes.items()):
        fields(plan, "pass partial pressure via_cost corridor_factor order waves")
        order = unique((count(n), i) for i, n in enumerate(plan["order"]))
        require(order and max(order) < grid["nets"], "Unknown net.")
        phase = phases[p]
        frame = frames[min(p, conflict_replay.MAX_PASSES + 1) - 1]
        factor, via = count(plan["corridor_factor"]), number(plan["via_cost"])
        tasks = net_windows(phase, order)
        waves = index(plan["waves"], "wave")
        require(sorted(waves) == list(range(1, len(phase["waves"]) + 1)), "Missing wave.")
        seen = set()
        for w, wave in sorted(waves.items()):
            fields(wave, "wave wide_index actions")
            if count(wave["wide_index"]):
                wide += 1
                require(wide == wave["wide_index"], "Wrong wide dispatch.")
            slots = slots_for(phase, phase["waves"][w - 1], wave["actions"])
            require(slots and slots.keys() <= order.keys() and seen.isdisjoint(slots), "Ambiguous net.")
            seen.update(slots)
            searches = None
            if detail is not None and target == (p, w):
                require(count(detail["wide_index"], 1) == wave["wide_index"] and
                        detail["fingerprint"] == trace["fingerprint"] and
                        number(detail["via_cost"]) == plan["via_cost"], "Wrong recorded wave.")
                searches = search_detail(detail, grid, slots)
                detail = None
            for i, action in enumerate(wave["actions"]):
                net = action["net"]
                # Only the schedule and options are known at dispatch. In particular, the
                # window of a later fallback search cannot enter this decision.
                features = dict(pass_number=p, wave=w, slot=i, net=net, order=order[net],
                                partial=flag(plan["partial"]), seeded=flag(action["seeded"]),
                                ripup_capped=flag(action["ripup_capped"]), pressure=number(plan["pressure"]),
                                via_cost=via, corridor_factor=factor, corridor_via_cost=via / factor if factor else None,
                                max_expansions=count(trace["max_expansions"]), pass_budget=count(trace["pass_budget"]))
                fine = None if searches is None else searches[net]
                yield features, outcome(tasks.get(net), slots[net], fine, frame, by_net.get((p, net), []))
        require(seen == order.keys(), "Missing scheduled action.")
    require(detail is None, "Unmatched search wave.")


def extract(folder, ledger):
    data = {key: (folder / name).read_bytes() for key, name in FILES.items()}
    hashes = {key: digest(value) for key, value in data.items()}
    project, family = authorize(ledger, hashes)
    report, conflicts = read(data["report"]), read(data["conflicts"])
    trace = report["route_trace"]
    fields(trace, "schema board_sha256 options_sha256 session_sha256 fingerprint grid "
                  "max_expansions pass_budget passes detail")
    require(trace["schema"] == "kr.route-trace.v1" and trace["board_sha256"] == hashes["board"]
            and trace["session_sha256"] == hashes["session"], "Wrong trace, board or session.")
    require(report["verifier_violations"] == [] and report["stopped_early"] is False, "Unverified route.")
    grid = trace["grid"]
    fields(grid, "pitch_um nx ny layers nets")
    for key in ("nx", "ny", "layers", "nets"):
        count(grid[key], 1)
    # The report rounds to six significant digits. The observer keeps full precision.
    require(number(grid["pitch_um"]) > 0 and float(format(grid["pitch_um"], ".6g")) == number(report["grid_um"])
            and grid["nx"] == count(report["grid_nx"]) and grid["ny"] == count(report["grid_ny"]),
            "Wrong grid.")
    options = sha(trace["options_sha256"])
    fingerprint = trace["fingerprint"]
    require(isinstance(fingerprint, str) and re.fullmatch("[0-9]{1,20}", fingerprint), "Invalid fingerprint.")
    rules = digest(f"{options}:{fingerprint}".encode())
    identity = dict(board_sha256=hashes["board"], rules_sha256=rules, options_sha256=options, grid=grid)
    run = digest(encode(identity))
    frames, by_net = graph(conflicts, identity)
    phases = unique((int(m[1]), phase) for phase in report["phases"]
                    if (m := re.fullmatch(r"negotiate ([1-9][0-9]*)", phase["phase"])))
    require(phases and len(phases) == conflicts["last_pass"], "Wrong pass count.")
    tables = {name: [] for name in TABLES}
    # Placement clients resolve only the original board. They never open the route tables.
    tables["placement"].append(dict(board_sha256=hashes["board"]))
    tables["graph"] = [dict(run=run, **frame) for frame in frames]
    for features, labels in decisions(trace, phases, frames, by_net):
        key = dict(run=run, pass_number=features["pass_number"], wave=features["wave"], net=features["net"])
        tables["features"].append(dict(key=key, features=features))
        tables["labels"].append(dict(key=key, labels=labels))
    audit = report["copper_audit"]
    opens = count(report["connections"]) - count(report["connections_routed"])
    require(number(audit["track_mm"]) >= 0, "Invalid track length.")
    totals = dict(open_connections=count(opens), connections_routed=report["connections_routed"],
                  vias=count(audit["vias"]), wirelength_mm=audit["track_mm"],
                  verifier_pass=True, drc_after_refill=True, expansions=count(report["expansions"]),
                  waves=sum(len(phase["waves"]) for phase in phases.values()), truncated=conflicts["truncated"])
    tables["runs"].append(dict(run=run, labels=totals, session_sha256=hashes["session"]))
    # Do not hash host paths, elapsed times, worker loads or JSON object order into the dataset.
    bucket = int(family, 16) % 10
    meta = dict(run=run, project_sha256=project, family_sha256=family, session_sha256=hashes["session"],
                split="test" if bucket == 0 else "validation" if bucket == 1 else "train",
                graph_sha256=digest(encode(tables["graph"])), **identity)
    return meta, tables


def export(folders, ledger, output):
    runs = {}
    families = {}
    for folder in folders:
        meta, tables = extract(folder, ledger)
        for key in ("project_sha256", "board_sha256"):
            require(families.setdefault((key, meta[key]), meta["family_sha256"]) == meta["family_sha256"],
                    "A project or board belongs to two families.")
        require(meta["run"] not in runs, "Duplicate run.")
        runs[meta["run"]] = meta, tables
    ordered = [runs[key] for key in sorted(runs)]
    manifest = dict(schema="kr.route-dataset.v1", runs=[meta for meta, _ in ordered], tables={})
    output.mkdir(mode=0o700)
    for name in TABLES:
        h = hashlib.sha256()
        rows = 0
        with (output / (name + ".jsonl")).open("xb") as stream:
            for _, tables in ordered:
                for row in tables[name]:
                    line = encode(row)
                    stream.write(line)
                    h.update(line)
                    rows += 1
        manifest["tables"][name] = dict(rows=rows, sha256=h.hexdigest())
    # Publish the manifest last. A partial directory is never a dataset.
    with (output / "manifest.json").open("xb") as stream:
        stream.write(encode(manifest))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folders", type=Path, nargs="+")
    parser.add_argument("--ledger", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args(argv)
    try:
        export(args.folders, read(args.ledger.read_bytes()), args.output)
    except (OSError, ValueError, TypeError, KeyError, OverflowError, RecursionError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
