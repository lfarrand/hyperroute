#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 505. Prepare one public board, then check the operator's TopoR Lite export.

Use KiCad's Python. See bench/sweeps/2026-12-28_item505-topor-lite/README.md.
The operator confirms license and rule parity. No command runs TopoR.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

import connectivity_score as connectivity
import kicad_roundtrip as rt
import session_copper as specctra

KICAD = "10.0.9"
READER = rt.BoardReader(no_swig=False)
ROUTERS = ("hyperroute", "topor_lite")
ERRORS = (OSError, ValueError, RuntimeError, SystemExit, subprocess.SubprocessError)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def inputs(board):
    files = [board, board.with_suffix(".kicad_pro"), board.with_suffix(".kicad_dru")]
    return {p.name: digest(p) if p == board or p.exists() else None for p in files}


def save(path, data):
    # Never overwrite a prior run, selection or file supplied by the operator.
    with path.open("x", encoding="utf-8") as out:
        json.dump(data, out, indent=2, sort_keys=True)
        out.write("\n")


def run(cmd):
    result = rt.run_hidden(cmd, capture_output=True, text=True)
    if result.returncode:
        raise RuntimeError(f"{Path(cmd[0]).name} exit {result.returncode}: {result.stderr.strip()}")
    return result.stdout.strip()


def referee():
    cli = run(["kicad-cli", "version"])
    api = rt._pcbnew().GetBuildVersion()
    if cli.split("-")[0] != KICAD or api.split("-")[0] != KICAD:
        raise ValueError(f"Need KiCad {KICAD}. Found kicad-cli {cli}, pcbnew {api}.")


def children(node, name):
    return [x for x in node if isinstance(x, list) and x[:1] == [name]]


def dimensions(dsn):
    """Count pin references, nets and copper layers in the actual exchange file."""
    [pcb] = specctra.tree(dsn)
    [network] = children(pcb, "network")
    [structure] = children(pcb, "structure")
    nets = children(network, "net")
    pins = sum(len(p) - 1 for net in nets for p in children(net, "pins"))
    return {"pins": pins, "nets": len(nets), "layers": len(children(structure, "layer"))}


def verify(board, work, plan):
    if board.name != plan["board"] or inputs(board) != plan["source_sha256"]:
        raise ValueError("The source board or project rules changed.")
    for name in ROUTERS:
        copy = work / name / board.name
        actual = inputs(copy)
        actual[copy.with_suffix(".dsn").name] = digest(copy.with_suffix(".dsn"))
        if actual != plan["input_sha256"] or not rt.same_project_rules(board, copy):
            raise ValueError(f"{name} board, DSN or project rules changed.")


def prepare(args):
    board, work = args.board, args.work
    if board.suffix != ".kicad_pcb":
        raise ValueError("Supply a .kicad_pcb board.")
    work.mkdir(parents=True)
    plan = {"schema_version": 1, "board": board.name, "manual": True, "speed_claim": False,
            "source_sha256": inputs(board), "kicad_version": KICAD}

    def stop(status, reason):
        record = dict(plan, status=status, reason=reason)
        save(work / "plan.json", record)
        return record

    if args.exclude:
        return stop("excluded", args.exclude)
    if not args.license or not args.version:
        return stop("unavailable", "No confirmed TopoR Lite license and version.")
    if not args.rules_match:
        return stop("excluded", "The operator cannot confirm equivalent project rules.")
    if not all((args.options, args.stop_rule, args.selection_rule)):
        raise ValueError("Supply options, a stop rule and a variant selection rule.")
    limits = {k: v for k, v in vars(args).items() if k in ("pins", "nets", "layers") and v is not None}
    if any(v < 1 for v in limits.values()):
        raise ValueError("Each confirmed limit must be positive.")
    plan["topor_lite"] = {"version": args.version, "license": args.license, "limits": limits,
                          "options": args.options, "stop_rule": args.stop_rule,
                          "selection_rule": args.selection_rule, "rules_match": True}
    referee()
    # Even the first pcbnew.LoadBoard sees only a copy of the original project.
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / board.name
        shutil.copyfile(board, source)
        rt.copy_project_rules(board, source)
        stripped, dsn = rt.prepare(str(source), str(work / "hyperroute"), reader=READER)
    stripped, dsn = Path(stripped), Path(dsn)
    plan["input_sha256"] = {**inputs(stripped), dsn.name: digest(dsn)}
    plan["dimensions"] = dimensions(dsn.read_text(encoding="utf-8"))
    for kind, limit in limits.items():
        count = plan["dimensions"][kind]
        if count > limit:
            return stop("excluded", f"{kind}: {count} exceeds the confirmed limit of {limit}.")
    notes = []
    try:
        options = rt.project_rules(str(stripped), notes)
    except rt.UnsupportedDsnRule as exc:
        return stop("excluded", str(exc))
    if notes:
        return stop("excluded", "Project rule translation: " + str(notes))
    shutil.copytree(stripped.parent, work / "topor_lite")
    verify(board, work, plan)
    if not args.hyperroute or not args.hyperroute.is_file():
        return stop("unavailable", "Supply the HyperRoute executable.")
    exe = args.hyperroute.resolve()
    version = run([str(exe), "--version"])
    if not version.startswith("hyperroute ") or rt.router_kind(str(exe)) != "hyperroute":
        raise ValueError("Expected a HyperRoute executable.")
    plan["hyperroute"] = {"version": version, "binary_sha256": digest(exe),
                          "options": options, "stop_rule": "default", "selection_rule": "only session"}
    save(work / "plan.json", plan)
    session = dsn.with_suffix(".ses")
    _, cmd = rt.router_command(str(exe), str(dsn), str(session), str(dsn.with_suffix(".route.json")),
                               options, [])
    run(cmd)
    verify(board, work, plan)
    receipt = {"plan": plan, "hyperroute_sha256": digest(session), "manual": True, "speed_claim": False}
    save(work / "ready.json", receipt)
    return dict(receipt, status="prepared", receipt_sha256=digest(work / "ready.json"))


def validate_session(text, dsn):
    [root] = specctra.tree(text)
    if not isinstance(root, list) or root[:1] != ["session"] or len(root) < 2 or not isinstance(root[1], str):
        raise ValueError("Expected a Specctra session.")
    if children(root, "base_design") != [["base_design", dsn.name]]:
        raise ValueError("Wrong session base_design.")
    [routes] = children(root, "routes")
    [network] = children(routes, "network_out")
    specctra.resolution(text)
    known = specctra.dsn_nets(dsn.read_text(encoding="utf-8"))
    for net in network[1:]:
        if (not isinstance(net, list) or len(net) < 2 or net[0] != "net"
                or not isinstance(net[1], str) or net[1] not in known):
            raise ValueError("Invalid net in the exported session.")


def inspect_board(path):
    drc = rt.drc(str(path))
    raw = connectivity.load_drc_report(drc["report"])
    snapshot = connectivity.extract_kicad_board_snapshot(str(path), checked_drc=raw)
    return drc, raw, snapshot


def score_once(board, session, baseline):
    before, raw, snapshot = baseline
    with tempfile.TemporaryDirectory() as tmp:
        routed = Path(tmp) / board.name
        rt.import_ses(str(board), str(session), str(routed), reader=READER)
        if not rt.same_project_rules(board, routed):
            raise ValueError("KiCad import changed the project rules.")
        after, report, result = inspect_board(routed)
        score, _ = rt.scored(str(board), str(routed), False, False, reader=READER)
        copper = rt.copper_stats(str(routed), reader=READER)
        groups = connectivity.score_board_snapshot(board.stem, snapshot, result, baseline_drc=raw,
                                                   routed_drc=report, include_pads=False)
    raw_new, drc_audit = rt.drc_comparison({"drc": after, "unrouted_baseline": before})
    new = None if raw_new is None else sorted(raw_new)
    independent = groups["independent_connections"]
    row = {"score": score, "copper": copper, "new_violations": new, "drc_comparison": drc_audit,
           "pad_groups": independent}
    if new is None:
        return dict(row, status="failed", reason="Incomplete KiCad DRC evidence: " + " ".join(drc_audit["reasons"]))
    if new:
        return dict(row, status="failed", reason="New KiCad DRC violations.")
    if not groups["reconciliation"]["pad_identities_preserved"] or independent["split_from_baseline"]:
        return dict(row, status="failed", reason="Pad identities or existing connections changed.")
    if any(n >= rt.drc_limit(key)
           for drc in (before, after) for key, n in drc["violation_types"].items()):
        return dict(row, status="failed", reason="KiCad can truncate the DRC report at this count.")
    return dict(row, status="partial" if score["unconnected"] or independent["open"] else "ok")


def score(args):
    board, work = args.board, args.work
    ready = work / "ready.json"
    if digest(ready) != args.receipt:
        raise ValueError("Wrong preparation receipt.")
    receipt = json.loads(ready.read_text(encoding="utf-8"))
    plan = receipt["plan"]
    if json.loads((work / "plan.json").read_text(encoding="utf-8")) != plan:
        raise ValueError("The run plan changed.")
    verify(board, work, plan)
    sessions = {name: work / name / board.with_suffix(".ses").name for name in ROUTERS}
    hashes = {name: digest(path) for name, path in sessions.items()}
    if hashes["hyperroute"] != receipt["hyperroute_sha256"]:
        raise ValueError("The HyperRoute session changed.")
    exports = {"receipt_sha256": args.receipt, "variant": args.variant, "session_sha256": hashes,
               "manual": True, "speed_claim": False}
    record = work / "exports.json"
    if not record.exists():
        save(record, exports)
    elif json.loads(record.read_text(encoding="utf-8")) != exports:
        raise ValueError("The selected variant or session changed.")
    referee()
    rows = {}
    # Use private snapshots. A write to the operator's files cannot affect either import.
    with tempfile.TemporaryDirectory() as tmp:
        stripped = Path(tmp) / board.name
        for filename, expected in plan["input_sha256"].items():
            if expected is not None:
                target = Path(tmp) / filename
                shutil.copyfile(work / "hyperroute" / filename, target)
                if digest(target) != expected:
                    raise ValueError(f"{filename} changed during the copy.")
        baseline = inspect_board(stripped)
        for name, path in sessions.items():
            session = Path(tmp) / (name + ".ses")
            shutil.copyfile(path, session)
            if digest(session) != hashes[name]:
                raise ValueError(f"{name} export changed during the copy.")
            try:
                validate_session(session.read_text(encoding="utf-8"), stripped.with_suffix(".dsn"))
                row = score_once(stripped, session, baseline)
                if row != score_once(stripped, session, baseline):
                    raise ValueError("The two KiCad scores differ.")
                row["repeatable"] = True
            except ERRORS as exc:
                row = {"status": "failed", "reason": str(exc)}
            provenance = dict(plan[name], output_sha256=hashes[name], manual=True, speed_claim=False)
            rows[name] = dict(row, session_sha256=hashes[name], router_kind=name, provenance=provenance)
    verify(board, work, plan)
    if any(digest(p) != hashes[k] for k, p in sessions.items()):
        raise ValueError("A session changed during the check.")
    status = next(s for s in ("failed", "partial", "ok") if any(r["status"] == s for r in rows.values()))
    return dict(exports, plan=plan, rows=rows, status=status)


def nonempty(value):
    if not value.strip():
        raise argparse.ArgumentTypeError("Supply a nonempty value.")
    return value.strip()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    start = commands.add_parser("prepare")
    check = commands.add_parser("score")
    for command in (start, check):
        command.add_argument("board", type=Path)
        command.add_argument("work", type=Path)
    start.add_argument("--exclude", type=nonempty, help="Reason the license or rules prohibit this run")
    start.add_argument("--license", type=nonempty, help="Evidence that the license permits this comparison")
    start.add_argument("--rules-match", action="store_true", help="Confirm equivalent project settings")
    start.add_argument("--hyperroute", type=Path)
    for field in ("version", "options", "stop-rule", "selection-rule"):
        start.add_argument("--" + field, type=nonempty)
    for field in ("pins", "nets", "layers"):
        start.add_argument("--max-" + field, type=int, dest=field)
    check.add_argument("--receipt", required=True, type=nonempty, help="receipt_sha256 from prepare")
    check.add_argument("--variant", required=True, type=nonempty)
    args = parser.parse_args(argv)
    try:
        result = prepare(args) if args.command == "prepare" else score(args)
    except (ImportError, FileNotFoundError) as exc:
        result = {"status": "unavailable" if isinstance(exc, ImportError) or exc.filename == "kicad-cli"
                  else "failed", "reason": str(exc), "manual": True, "speed_claim": False}
    except ERRORS as exc:
        result = {"status": "failed", "reason": str(exc), "manual": True, "speed_claim": False}
    print(json.dumps(result, indent=2, sort_keys=True))
    return int(result["status"] == "failed")


if __name__ == "__main__":
    sys.exit(main())
