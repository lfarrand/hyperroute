#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Run the Item 232 sweep serially on Linux. Keep raw artifacts outside the checkout."""

import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
import re
import subprocess

import corpus
import gap_report as gap
import kicad_roundtrip as rt
from kicad_noswig import DRC_UNCONNECTED_CAP

ROOT = Path(__file__).resolve().parents[1]
LARGE = ROOT / "bench/corpus/large"
OUT = ROOT / "bench/sweeps/2026-12-30_item232-large-boards-uncapped-ub1"
BASE = "2829a362f608ff4308aba81e9cd347aa33ee9af8"
LABEL = ("ub-1 Linux — deterministic connectivity, expansion, memory, SHA-256, "
         "--explain-unrouted, and KiCad 10.0.9 DRC verification "
         "(no wall-clock speed claim; exclusive StudyPC timing to follow)")
BOARDS = ("jetson-agx-thor-baseboard", "kintex-410t-devboard", "lpddr4-test-board",
          "polarfire-som", "rdimm-ddr4-tester", "rdimm-ddr5-tester")
KICAD = "10.0.9"
RND = "--rnd-decompose"


def require(condition, message):
    if not condition:
        raise ValueError(message)


def read(path):
    return json.loads(path.read_text(encoding="utf-8"))


def write(path, data):
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2, allow_nan=False) + "\n",
                    encoding="utf-8", newline="\n")


def preflight(router):
    version = subprocess.check_output(["kicad-cli", "version"], text=True).strip()
    require(version == KICAD and not rt.use_no_swig()
            and corpus._is_kicad_10_0_9(rt._pcbnew().GetBuildVersion()), "need KiCad 10.0.9 and pcbnew")
    build = subprocess.check_output([router, "--version"], stderr=subprocess.STDOUT, text=True)
    require(f"commit: {BASE}" in build.splitlines(), "wrong routing commit")
    help_text = subprocess.check_output([router, "--help"], stderr=subprocess.STDOUT, text=True)
    require("--explain-unrouted" in help_text and RND in help_text, "wrong router options")
    entries = corpus.for_bench(str(LARGE))["boards"]
    require(sorted(Path(e["file"]).parent.name for e in entries) == list(BOARDS), "wrong board set")
    return entries


def route(router, folder, dsn, rules, name, options):
    print(folder.name, name, flush=True)
    # Session headers contain the output basename, so keep it identical.
    (folder / name).mkdir()
    ses = folder / name / Path(dsn).with_suffix(".ses").name
    report = folder / (name + ".json")
    _, args = rt.router_command(str(router), dsn, str(ses), str(report), rules, options)
    # GNU time reports KiB for this process alone. Exit 2 means a partial route.
    cmd = ["/usr/bin/time", "-q", "-f", "%M", "-o", folder / (name + ".rss"), *args]
    with (folder / (name + ".log")).open("wb") as log:
        proc = subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT)
    require(proc.returncode in (0, 2) and rt.session_usable(ses), f"route failed, see {name}.log")
    check_stop(read(report))
    return rt.file_sha256(ses)


def check_stop(report):
    require(report["stopped_early"] is False and report["time_limit_phase"] is None,
            "router stopped early")


def collect(router, work):
    entries = preflight(router)
    work.mkdir(parents=True, exist_ok=False)
    write(work / "router.json", {"router_sha256": rt.file_sha256(router), "commit": BASE})
    for entry in entries:
        source = LARGE / entry["file"]
        folder = work / source.parent.name
        with corpus.bench_input(str(source), entry) as board:
            _, dsn = rt.prepare(board, str(folder))
            rules = rt.project_rules(board)
        write(folder / "input.json", {"rules": rules, "dsn_sha256": rt.file_sha256(dsn)})
        first = route(router, folder, dsn, rules, "run1", [])
        second = route(router, folder, dsn, rules, "run2", ["--explain-unrouted"])
        require(first and first == second, f"{folder.name} session mismatch")
    for entry in entries:
        source = LARGE / entry["file"]
        folder = work / source.parent.name
        dsn = str(folder / source.with_suffix(".dsn").name)
        route(router, folder, dsn, read(folder / "input.json")["rules"], "rnd", [RND])


def groups_on_board(board, pads):
    """Item 234's component method also covers opens beyond the CLI list limit."""
    graph = board.GetConnectivity()
    groups = defaultdict(list)
    seen = set()
    for item in [*board.GetPads(), *board.GetTracks()]:
        uid = item.m_Uuid.AsString()
        if uid in seen or item.GetNetCode() <= 0:
            continue
        members = {p.m_Uuid.AsString() for p in graph.GetConnectedItems(item)
                   if p.GetNetCode() == item.GetNetCode()} | {uid}
        seen.update(members)
        net = rt.plain_net_name(item.GetNetname())
        groups[net].append(sorted(pads[u][0][1] for u in members if u in pads))
    return groups


def explain(groups, report):
    """One connection per component beyond the anchor, never one per pad."""
    evidence = {}
    for detail in report["unrouted_details"]:
        net = rt.plain_net_name(detail["net"])
        for e in detail["explain"]:
            key = net, e["pad"]
            require(key not in evidence, f"ambiguous explanation for {key}")
            evidence[key] = e["kind"]
    rows = []
    for net, parts in sorted(groups.items()):
        if len(parts) < 2:
            continue

        def rank(pin):
            return (net, pin) not in evidence, evidence.get((net, pin)) != "no terminal", pin

        # Prefer the connected tree with an unreported pad. Keep isolated copper separate.
        def anchor_rank(group):
            return not group, all((net, p) in evidence for p in group), -len(group), group

        anchor, *rest = sorted(parts, key=anchor_rank)
        require(anchor, f"no pad on {net}")
        root = min(anchor, key=lambda pin: ((net, pin) in evidence, pin))
        for group in rest:
            pin = min(group, key=rank) if group else None
            cause = evidence.get((net, pin)) if pin else "isolated copper"
            require(cause, f"no explanation for {net} {group}")
            rows.append(dict(net=net, anchor=root, pad=pin, cause=cause))
    return rows


def check_drc(drc, exact):
    """Validate raw KiCad DRC JSON against measured KiCad 10.0.9 limits and exact connectivity."""
    raw = read(Path(drc["report"]))
    require(raw["kicad_version"] == KICAD and isinstance(raw["violations"], list)
            and isinstance(raw["unconnected_items"], list), "wrong KiCad DRC format")
    errors = [v for v in raw["violations"] if v.get("severity", "error") == "error"]
    require(len(errors) == drc["violations"]
            and drc["signatures"] == list(map(rt.violation_signature, errors))
            and all(n < rt.drc_limit(kind) for kind, n in Counter(v["type"] for v in raw["violations"]).items()),
            "incomplete DRC violation list")
    listed = len(raw["unconnected_items"])
    require(listed == min(exact, DRC_UNCONNECTED_CAP)
            and drc["unconnected_truncated"] == (listed == DRC_UNCONNECTED_CAP),
            "CLI list disagrees with exact connectivity")
    return listed


def measurement(folder, name, stem):
    report = read(folder / (name + ".json"))
    check_stop(report)
    require(report["large_pages"]["requested"] is False and report["nets_skipped"] == 0
            and not report["used_fab_floor_escalation"], "non-default routing policy")
    require(report.get("rnd_endgame", {}).get("rnd_decompose", False) is (name == "rnd"),
            "wrong region decomposition mode")
    ses = folder / name / (stem + ".ses")
    require(rt.session_usable(ses), "empty session")
    return dict(ses_sha256=rt.file_sha256(ses), expansions=report["expansions"],
                workers=report["workers"], stopped_early=report["stopped_early"],
                peak_rss_mib=round(int((folder / (name + ".rss")).read_text()) / 1024, 3))


def score(stripped, baseline, total, name):
    folder = stripped.parent / name
    routed = folder / stripped.name
    rt.import_ses(str(stripped), str(routed.with_suffix(".ses")), str(routed))
    require(rt.same_project_rules(stripped, routed), "project rules changed")
    drc = rt.drc(str(routed))
    counts = rt.connection_counts(str(routed))
    opened = counts["unconnected"]
    require(counts["unconnected_source"] == "pcbnew" and not counts["off_board_pads"],
            "need exact on-board connectivity")
    new_v, audit = rt.drc_comparison({"drc": drc, "unrouted_baseline": baseline})
    if new_v is None:
        # Item 232 large boards have >499 stripped baseline opens verified via exact pcbnew connectivity.
        # Only an input-side unconnected_items cap is permitted here; any output cap, missing severity,
        # violation-type cap, or malformed report still fails closed via the shared comparator.
        phys = rt._physical()
        comp = phys.compare_reports(baseline, drc)
        allowed_input_open_only = (
            total > DRC_UNCONNECTED_CAP
            and opened < DRC_UNCONNECTED_CAP
            and comp.capped_types == ["unconnected_items"]
            and comp.reasons
            and all(
                r in ("input report is incomplete", f"input reached the unconnected_items limit ({DRC_UNCONNECTED_CAP})")
                or r.startswith("The output has ")
                or r == "The UUIDs changed. The physical findings match."
                for r in comp.reasons
            )
            and comp.connectivity.get("after") is not None
            and comp.connectivity["after"].exact == opened
        )
        require(allowed_input_open_only, "incomplete DRC evidence: " + " ".join(audit["reasons"]))
        new_v = [phys.physical_signature(f.physical_key) for f in comp.new_violations]
    return dict(routed=total - opened, open=opened, vias=rt.copper_stats(str(routed))["vias"],
                routed_drc=drc["violations"], new_drc=len(new_v),
                routed_signatures=sorted(drc["signatures"]), listed_open=check_drc(drc, opened))


def board_result(folder, stem):
    stripped = folder / (stem + ".kicad_pcb")
    dsn = stripped.with_suffix(".dsn")
    inputs = read(folder / "input.json")
    require(inputs["dsn_sha256"] == rt.file_sha256(dsn)
            and inputs["rules"] == rt.project_rules(str(stripped)), "routing inputs changed")
    first, second, rnd = (measurement(folder, name, stem) for name in ("run1", "run2", "rnd"))
    require(first["ses_sha256"] == second["ses_sha256"], "session mismatch")
    baseline = rt.drc(str(stripped))
    counts = rt.connection_counts(str(stripped))
    require(counts["unconnected_source"] == "pcbnew" and not counts["off_board_pads"],
            "need exact baseline connectivity")
    total = counts["unconnected"]
    row = dict(**inputs, total=total, count_method="pcbnew", baseline_drc=baseline["violations"],
               baseline_signatures=sorted(baseline["signatures"]),
               baseline_listed=check_drc(baseline, total), run1=first, run2=second,
               **score(stripped, baseline, total, "run1"))
    decomposition = read(folder / "rnd.json")["rnd_endgame"]
    row["rnd"] = dict(**rnd, **score(stripped, baseline, total, "rnd"),
                      regions=decomposition["rnd_regions"], portals=decomposition["rnd_portals_placed"])
    pcbnew = rt._pcbnew()
    board = pcbnew.LoadBoard(str(folder / "run1" / stripped.name))
    board.BuildConnectivity()
    pads, _, _ = gap.pad_evidence(pcbnew, board, {}, None, dsn.read_text(encoding="utf-8"))
    diagnostic = read(folder / "run2.json")
    edges = explain(groups_on_board(board, pads), diagnostic)
    listed = rt.open_nets(read(folder / "run1" / (stem + ".drc.json"))["unconnected_items"])
    require(not (Counter(listed) - Counter(e["net"] for e in edges)), "DRC net missing from ledger")
    pad_counts = Counter(e["kind"] for d in diagnostic["unrouted_details"] for e in d["explain"])
    require(len(edges) == row["open"], f"{folder.name} connectivity and explanation counts differ")
    return row, dict(open=len(edges), causes=dict(Counter(e["cause"] for e in edges)),
                     pad_explanations=dict(pad_counts), connections=edges, ses_sha256=first["ses_sha256"])


def digest(value):
    return isinstance(value, str) and re.fullmatch("[0-9a-f]{64}", value) is not None


def validate(results, summary):
    """Validate the portable evidence without a router, KiCad or scratch files."""
    for data in (results, summary):
        require(data["label"] == LABEL and data["commit"] == BASE, "wrong provenance")
        require(sorted(data["boards"]) == list(BOARDS), "wrong board set")
    require(results["kicad_version"] == KICAD and digest(results["router_sha256"])
            and results["uncapped"] is True and results["run2_option"] == "--explain-unrouted"
            and results["page_mode"] == "ordinary" and results["rnd_option"] == RND, "wrong environment")
    overall = Counter()
    for name, row in results["boards"].items():
        ledger = summary["boards"][name]
        first, second = row["run1"], row["run2"]
        require(first["ses_sha256"] == second["ses_sha256"] == ledger["ses_sha256"],
                f"{name} session mismatch")
        for run in (first, second, row["rnd"]):
            require(digest(run["ses_sha256"]) and run["stopped_early"] is False
                    and run["workers"] > 0 and run["expansions"] > 0
                    and 0 < run["peak_rss_mib"] < float("inf"), f"{name} invalid measurement")
        require(digest(row["dsn_sha256"]) and row["count_method"] == "pcbnew"
                and row["total"] > DRC_UNCONNECTED_CAP and row["baseline_listed"] == DRC_UNCONNECTED_CAP
                and 0 <= row["baseline_drc"] == len(row["baseline_signatures"]) < DRC_UNCONNECTED_CAP,
                f"{name} incomplete baseline")
        for arm in (row, row["rnd"]):
            new = Counter(arm["routed_signatures"]) - Counter(row["baseline_signatures"])
            require(arm["new_drc"] == 0 and not new and arm["routed_drc"] == len(arm["routed_signatures"]),
                    f"{name} new DRC violations")
            require(arm["open"] >= 0 and arm["routed"] > 0 and arm["vias"] > 0
                    and arm["routed"] + arm["open"] == row["total"]
                    and arm["listed_open"] == min(DRC_UNCONNECTED_CAP, arm["open"]),
                    f"{name} invalid connectivity")
        edges = ledger["connections"]
        counts = Counter(e["cause"] for e in edges)
        require(len(edges) == ledger["open"] == row["open"] and dict(counts) == ledger["causes"]
                and set(counts) <= {"no terminal", "static", "blocked by other nets", "isolated copper"},
                f"{name} incomplete cause ledger")
        missing = counts - Counter(ledger["pad_explanations"])
        require(set(missing) <= {"isolated copper"}, f"{name} insufficient pad evidence")
        keys = [(e["net"], e["pad"]) for e in edges if e["pad"]]
        require(len(set(keys)) == len(keys) and all(e["net"] and e["anchor"]
                and bool(e["pad"]) == (e["cause"] != "isolated copper") for e in edges),
                f"{name} duplicate or missing endpoint")
        overall.update(counts)
    require(summary["open"] == sum(overall.values()) and summary["causes"] == dict(overall),
            "incorrect aggregate causes")


def summarize(work, output):
    results = dict(**read(work / "router.json"), label=LABEL, kicad_version=KICAD,
                   uncapped=True, run2_option="--explain-unrouted", page_mode="ordinary", rnd_option=RND, boards={})
    summary = dict(label=LABEL, commit=BASE, boards={})
    counts = Counter()
    for entry in corpus.load(str(LARGE))["boards"]:
        source = Path(entry["file"])
        name = source.parent.name
        print("KiCad", name, flush=True)
        row, ledger = board_result(work / name, source.stem)
        results["boards"][name] = row
        summary["boards"][name] = ledger
        counts.update(ledger["causes"])
    summary.update(open=sum(counts.values()), causes=dict(counts))
    validate(results, summary)
    output.mkdir(exist_ok=True, parents=True)
    write(output / "results.json", results)
    write(output / "explain_unrouted_summary.json", summary)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--router", type=Path, required=True)
    parser.add_argument("--work", type=Path, required=True, help="new external scratch directory")
    parser.add_argument("--output", type=Path, default=OUT)
    parser.add_argument("--rescore", action="store_true", help="repeat live KiCad checks on saved sessions")
    args = parser.parse_args(argv)
    work = args.work.resolve()
    require(not work.is_relative_to(ROOT), "keep scratch files outside the checkout")
    if args.rescore:
        preflight(args.router)
        require(rt.file_sha256(args.router) == read(work / "router.json")["router_sha256"],
                "different router binary")
    else:
        collect(args.router, work)
    summarize(work, args.output)


if __name__ == "__main__":
    main()
