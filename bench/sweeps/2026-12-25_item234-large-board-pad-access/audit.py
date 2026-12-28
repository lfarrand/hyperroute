#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check pad access on the six large boards. See README.md for the commands."""
from __future__ import annotations

import argparse
from collections import Counter, defaultdict
import csv
from functools import cache
import hashlib
import json
import math
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools"))
import corpus
import gap_report as gap
import kicad_roundtrip as rt

SERIES = {"strict": "0002", "original": "0003"}
OPTIONS = ["--threads", "16", "--time-limit-s", "15"]
CLASSES = ("grid-only", "walled", "neck-down", "other")
FIELDS = ("clearance_um width_um narrow_um access evidence layer stub_um "
          "x0_um y0_um x1_um y1_um").split()
VERSION = "10.0.9"


def load(path):
    return json.loads(path.read_text(encoding="utf-8"))


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


@cache
def records(label):
    path, = (ROOT / "bench/history/large-boards").glob(SERIES[label] + "_*.json")
    return {b["board"]: b for b in load(path)["routers"]["hyperroute"]}


def options(label, name):
    rules = records(label)[name]["rule_arguments"]
    if rules == records("original")[name]["rule_arguments"]:
        return OPTIONS
    return OPTIONS + ["--min-clearance-um", rules[rules.index("--min-clearance-um") + 1]]


def route(router, work):
    folder = ROOT / "bench/corpus/large"
    for entry in corpus.for_bench(str(folder))["boards"]:
        source = folder / entry["file"]
        for label in SERIES:
            args = options(label, source.stem)
            if label == "strict" and args == OPTIONS:
                continue
            print(label, source.stem, flush=True)
            with corpus.bench_input(str(source), entry) as board:
                cmd = [sys.executable, ROOT / "tools/kicad_roundtrip.py", "run", board,
                       work / label, router, "--route-timeout", "120", *args]
                result = rt.run_hidden(cmd, stdout=subprocess.PIPE, text=True, check=True)
                row = json.loads(result.stdout.splitlines()[-1])
                if "error" in row or row["new_violations"]:
                    raise ValueError(row.get("error") or row["new_violations"])


def reasons(report):
    why = {}
    for detail in report["unrouted_details"]:
        net = rt.plain_net_name(detail["net"])
        for text in detail["reasons"]:
            if text.startswith("removed by the exact clearance verifier"):
                continue  # This reason applies to the net.
            reason, pins = text.rsplit(": ", 1)
            for pin in pins.split():
                if (net, pin) in why:
                    raise ValueError(f"Duplicate pad reason for {net} {pin}")
                why[net, pin] = "no terminal" if reason.startswith("no legal grid terminal") else reason
    for note in report.get("notes", []):
        match = re.match(r"pad (.+) \(net (.+)\) has no legal grid terminal", note)
        if match:
            why[rt.plain_net_name(match[2]), match[1]] = "no terminal"
    return why


def groups_on_board(board, pads):
    """Get each group of connected pads once. KiCad can limit the DRC list to 499 rows."""
    graph = board.GetConnectivity()
    groups = defaultdict(list)
    seen = set()
    for pad in board.GetPads():
        uid = pad.m_Uuid.AsString()
        if uid in seen or uid not in pads or pad.GetNetCode() <= 0:
            continue
        net, _ = pads[uid][0]
        members = {uid}
        for peer in graph.GetConnectedItems(pad):
            other = peer.m_Uuid.AsString()
            if peer.GetNetCode() == pad.GetNetCode():
                seen.add(other)
                if other in pads:
                    members.add(other)
        seen.add(uid)
        groups[net].append(sorted(pads[m][0][1] for m in members))

    # KiCad also counts a group of tracks or vias that touches no pad.
    isolated = []
    for track in board.GetTracks():
        uid = track.m_Uuid.AsString()
        if track.GetNetCode() <= 0 or uid in seen:
            continue
        peers = {p.m_Uuid.AsString() for p in graph.GetConnectedItems(track)}
        seen.update(peers)
        if peers.isdisjoint(pads):
            net = rt.plain_net_name(track.GetNetname())
            if not groups[net]:
                raise ValueError(f"No reference pad on {net}")
            isolated.append((net, min(peers)))
    return groups, sorted(isolated)


def select_pads(groups, why):
    """Use one pad per open connection. Keep all extra pads without a terminal separate."""
    selected = []
    for net, parts in sorted(groups.items()):
        if len(parts) < 2:
            continue

        def rank(pin):
            return (why.get((net, pin)) != "no terminal", (net, pin) not in why, pin)

        # Use the largest group as the reference. Prefer a pad with no failure report.
        def root_order(group):
            return (-len(group), any(why.get((net, p)) == "no terminal" for p in group),
                    all((net, p) in why for p in group), group)

        root, *others = sorted((sorted(g) for g in parts), key=root_order)
        anchor = min(root, key=lambda p: ((net, p) in why, p))
        for group in [root, *others]:
            chosen = min(group, key=rank) if group is not root else None
            for pin in group:
                if pin == chosen or why.get((net, pin)) == "no terminal":
                    selected.append((net, pin, anchor, pin == chosen))
    return selected


def run_probe(exe, dsn, ses, rules, rows):
    requests = "".join(f"{r['raw_net']}\t{int(r['reason'] == 'no terminal')}\t{r['pad']}\n" for r in rows)
    result = rt.run_hidden([exe, dsn, ses, *rules], input=requests, stdout=subprocess.PIPE,
                           encoding="utf-8", check=True)
    for row, line in zip(rows, result.stdout.splitlines(), strict=True):
        row.update(zip(FIELDS, line.split("\t"), strict=True))


def audit_board(folder, label, name, probe):
    import pcbnew

    run = load(folder / (name + ".run.json"))
    rules = records(label)[name]["rule_arguments"]
    if (run["router_options"] != options(label, name)
            or rt.merge_board_options(run["rule_options"] + run["router_options"][len(OPTIONS):]) != rules
            or run["timed_out"] or run["refill_routed"] or run["refill_baseline"]):
        raise ValueError(f"{name} has incorrect options")

    def checked(suffix):
        path = folder / (name + suffix)
        if digest(path) != run["files"][path.name]:
            raise ValueError(f"File changed before the audit: {path.name}")
        return path

    dsn, ses = checked(".dsn"), checked(".ses")
    report = load(checked(".route.json"))
    drc = load(checked(".routed.drc.json"))
    baseline = load(checked(".unrouted.drc.json"))
    new = (Counter(map(rt.violation_signature, drc["violations"]))
           - Counter(map(rt.violation_signature, baseline["violations"])))
    if drc["kicad_version"] != VERSION or baseline["kicad_version"] != VERSION or new:
        raise ValueError(f"{name} has new violations or an incorrect KiCad version")
    if report["nets_skipped"] or report["used_fab_floor_escalation"]:
        raise ValueError(f"{name} has skipped nets or a different rule limit")

    board = pcbnew.LoadBoard(str(checked(".routed.kicad_pcb").resolve()))
    text = dsn.read_text(encoding="utf-8")
    pads, _, off = gap.pad_evidence(pcbnew, board, {}, None, text)
    count = rt.count_without_off_board(board, off)["unconnected"]
    score = run["score"]
    if count != score["unconnected"] or off:
        raise ValueError(f"{name} has a different KiCad score or pads outside the board")
    groups, isolated = groups_on_board(board, pads)
    by_net = Counter({net: len(g) - 1 for net, g in groups.items() if len(g) > 1})
    by_net.update(net for net, _ in isolated)
    listed = rt.open_nets(drc["unconnected_items"])
    if sum(by_net.values()) != count or Counter(listed) - Counter(by_net):
        raise ValueError(f"{name} has {count} open connections and {sum(by_net.values())} group gaps. "
                         f"Excess DRC rows by net: {Counter(listed) - Counter(by_net)}")

    kinds = {pcbnew.PAD_ATTRIB_SMD: "SMD", pcbnew.PAD_ATTRIB_PTH: "PTH",
             pcbnew.PAD_ATTRIB_CONN: "connector", pcbnew.PAD_ATTRIB_NPTH: "NPTH"}
    identity = {}
    for p in board.GetPads():
        uid = p.m_Uuid.AsString()
        if uid in pads:
            key = pads[uid][0]
            identity[key] = (p.GetParentFootprint().GetReference(), kinds[p.GetAttribute()])
    network, = [n for n in gap._dsn_sexpr_parse(text)[0] if isinstance(n, list) and n[0] == "network"]
    raw = {rt.plain_net_name(n[1]): n[1] for n in network[1:] if n[0] == "net"}
    why = reasons(report)
    rows = []
    edge = 0
    for net, pin, anchor, primary in select_pads(groups, why):
        ref, kind = identity[net, pin]
        edge += primary
        rows.append(dict(board=name, edge=str(edge) if primary else "", net=net, raw_net=raw[net],
                         pad=pin, ref=ref, kind=kind, anchor=anchor, reason=why.get((net, pin), "KiCad only")))
    run_probe(probe, dsn, ses, rules, rows)
    for net, uid in isolated:
        edge += 1
        row = dict(board=name, edge=str(edge), net=net, raw_net=raw[net], pad="", ref="", kind="track or via",
                   anchor=min(min(group) for group in groups[net]), reason="isolated copper", **dict.fromkeys(FIELDS, ""))
        row.update(access="non-pad", evidence=uid)
        rows.append(row)
    checked(".ses")
    print(label, name, count, Counter(r["access"] for r in rows), flush=True)
    return dict(board=name, connections=score["connections"], routed=score["routed"], kicad_open=count,
                drc_listed=len(drc["unconnected_items"]), new_violations=sum(new.values()), by_net=by_net,
                stopped_early=report["stopped_early"], rule_arguments=rules, router_sha256=run["router_sha256"],
                ses_sha256=digest(ses), dsn_sha256=digest(dsn)), rows


def _seg_dist(ax: float, ay: float, bx: float, by: float, cx: float, cy: float, dx: float, dy: float) -> float:
    """Euclidean distance between two 2D line segments AB and CD."""
    def _pt_seg(px: float, py: float, x0: float, y0: float, x1: float, y1: float) -> float:
        vx, vy = x1 - x0, y1 - y0
        l2 = vx * vx + vy * vy
        if l2 <= 0.0:
            return math.hypot(px - x0, py - y0)
        t = max(0.0, min(1.0, ((px - x0) * vx + (py - y0) * vy) / l2))
        return math.hypot(px - (x0 + t * vx), py - (y0 + t * vy))

    def _orient(x0: float, y0: float, x1: float, y1: float, x2: float, y2: float) -> float:
        return (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0)

    o1 = _orient(ax, ay, bx, by, cx, cy)
    o2 = _orient(ax, ay, bx, by, dx, dy)
    o3 = _orient(cx, cy, dx, dy, ax, ay)
    o4 = _orient(cx, cy, dx, dy, bx, by)
    if (o1 * o2 < 0.0) and (o3 * o4 < 0.0):
        return 0.0
    return min(
        _pt_seg(ax, ay, cx, cy, dx, dy),
        _pt_seg(bx, by, cx, cy, dx, dy),
        _pt_seg(cx, cy, ax, ay, bx, by),
        _pt_seg(dx, dy, ax, ay, bx, by),
    )


def conflicts(rows):
    """Compare the first legal exits on different nets of the same part and layer."""
    groups = defaultdict(list)
    pairs = []
    for r in rows:
        if r["access"] != "grid-only":
            continue
        others = groups[r["board"], r["ref"], r["layer"]]
        for prev in others:
            if r["net"] == prev["net"]:
                continue
            required = ((float(r["stub_um"]) + float(prev["stub_um"])) / 2
                        + max(float(r["clearance_um"]), float(prev["clearance_um"])))
            points = [float(p[k]) for p in (prev, r) for k in ("x0_um", "y0_um", "x1_um", "y1_um")]
            if _seg_dist(*points) < required:
                pairs.append([r["board"], prev["pad"], r["pad"]])
        others.append(r)
    return pairs


def counts(rows):
    access = Counter(r["access"] for r in rows)
    return {"pads": len(rows) - access["non-pad"], "non_pad": access["non-pad"],
            "open": sum(bool(r["edge"]) for r in rows),
            "no_terminal": sum(r["reason"] == "no terminal" for r in rows),
            **{k: access[k] for k in CLASSES}}


def summary(rows):
    pairs = conflicts(rows)
    totals = counts(rows)
    return dict(totals=totals, by_kind={k: counts([r for r in rows if r["kind"] == k])
                                        for k in sorted({r["kind"] for r in rows})},
                conflicts=pairs, reopen_128=totals["grid-only"] >= 20 or bool(pairs))


def validate_board(b, rows, record):
    name = b["board"]
    edges = [r for r in rows if r["edge"]]
    if (b["connections"] != record["connections"] or b["rule_arguments"] != record["rule_arguments"]
            or not all(re.fullmatch(r"[a-f0-9]{64}", b[k]) for k in ("dsn_sha256", "ses_sha256", "router_sha256"))
            or b["new_violations"] != 0 or b["connections"] - b["routed"] != b["kicad_open"]
            or not 0 <= b["drc_listed"] <= b["kicad_open"]
            or [r["edge"] for r in edges] != [str(i + 1) for i in range(b["kicad_open"])]
            or Counter(r["net"] for r in edges) != b["by_net"]):
        raise ValueError(f"{name} does not agree with KiCad or the project limits")
    if len({(r["net"], r["pad"] or r["evidence"]) for r in rows}) != len(rows):
        raise ValueError(f"{name} has a duplicate pad")
    for r in rows:
        access, evidence = r["access"], r["evidence"]
        if access == "non-pad":
            if (not r["edge"] or r["pad"] or r["kind"] != "track or via" or r["layer"]
                    or r["reason"] != "isolated copper" or not re.fullmatch(r"[0-9a-f-]{36}", evidence)):
                raise ValueError(f"{name} has incorrect evidence for isolated copper")
            continue
        if (access not in CLASSES or not r["pad"] or (r["edge"] and r["anchor"] == r["pad"])
                or (not r["edge"] and r["reason"] != "no terminal")
                or (access == "grid-only") != (r["reason"] == "no terminal" and evidence == "full-width")
                or (access == "walled") != (evidence == "static wall")
                or (access == "neck-down") != (evidence == "full-width sealed")
                or bool(r["layer"]) != (evidence in {"full-width", "full-width sealed", "bare only", "rim"})
                or (r["layer"] and r["stub_um"] != r["narrow_um" if access == "neck-down" else "width_um"])):
            raise ValueError(f"{name} has incorrect evidence for {r['pad']}")
    if counts(rows) != b["counts"]:
        raise ValueError(f"{name} has incorrect pad counts")


def check(path):
    data = load(path)
    if (data["item"] != 234 or data["kicad"] != VERSION or data["slot"] != "PC in use"
            or data["options"] != OPTIONS or not re.fullmatch(r"[a-f0-9]{40}", data["commit"])
            or set(data["runs"]) != set(SERIES)):
        raise ValueError("Incorrect audit data")
    shared = {}
    for label, run in data["runs"].items():
        ledger = path.parent / f"{label}.csv"
        with ledger.open(encoding="utf-8", newline="") as f:
            rows = list(csv.DictReader(f))
        expected = records(label)
        if ([b["board"] for b in run["boards"]] != list(expected)
                or {r["board"] for r in rows} - expected.keys()):
            raise ValueError(f"{label} has an incorrect board list")
        for b in run["boards"]:
            subset = [r for r in rows if r["board"] == b["board"]]
            validate_board(b, subset, expected[b["board"]])
            key = b["board"], tuple(b["rule_arguments"])
            if shared.setdefault(key, (b, subset)) != (b, subset):
                raise ValueError(f"{b['board']} has different results for the same session")
        if run["summary"] != summary(rows) or digest(ledger) != run["ledger_sha256"]:
            raise ValueError(f"{label} has an incorrect summary or ledger hash")
        print(label, run["summary"])


def run_live(args):
    import pcbnew

    cli = rt.run_hidden(["kicad-cli", "version"], capture_output=True, check=True, text=True)
    if cli.stdout.strip() != VERSION or pcbnew.GetBuildVersion().split("-", 1)[0] != VERSION:
        raise ValueError(f"Use KiCad {VERSION}. Found {cli.stdout.strip()} and {pcbnew.GetBuildVersion()}")
    if args.router:
        route(args.router.resolve(), args.work_dir.resolve())
    out = args.out_dir
    out.mkdir(parents=True, exist_ok=True)
    data = dict(item=234, commit=args.commit, kicad=VERSION, pcbnew=pcbnew.GetBuildVersion(),
                slot="PC in use", options=OPTIONS, runs={})
    audited = {}
    for label in SERIES:
        boards, rows = [], []
        for name in records(label):
            folder = args.work_dir / ("original" if options(label, name) == OPTIONS else label)
            if (folder, name) not in audited:
                audited[folder, name] = audit_board(folder, label, name, args.probe)
            board, pads = audited[folder, name]
            boards.append(dict(board, counts=counts(pads)))
            rows.extend(pads)
        ledger = out / f"{label}.csv"
        with ledger.open("w", encoding="utf-8", newline="") as stream:
            writer = csv.DictWriter(stream, fieldnames=list(rows[0]), lineterminator="\n")
            writer.writeheader()
            writer.writerows(rows)
        data["runs"][label] = dict(boards=boards, summary=summary(rows), ledger_sha256=digest(ledger))
    path = out / "results.json"
    path.write_text(json.dumps(data, indent=2, sort_keys=True) + "\n", encoding="utf-8", newline="\n")
    check(path)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--check", type=Path)
    mode.add_argument("--run", action="store_true")
    parser.add_argument("--probe", type=Path)
    parser.add_argument("--work-dir", type=Path)
    parser.add_argument("--out-dir", type=Path, default=Path(__file__).resolve().parent)
    parser.add_argument("--router", type=Path, help="Make new sessions before the audit.")
    parser.add_argument("--commit")
    args = parser.parse_args(argv)
    if args.check:
        check(args.check)
    elif not (args.probe and args.work_dir and args.commit):
        parser.error("--run needs --work-dir, --probe and --commit")
    else:
        run_live(args)


if __name__ == "__main__":
    main()
