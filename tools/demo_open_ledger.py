#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Account for the default demo opens. Run with KiCad Python, verify saved JSON with Python."""
import argparse
from collections import Counter
import json
from pathlib import Path
import re
import sys

import ci_regression
import gap_report
import kicad_roundtrip as rt
import session_copper

HERE = Path(__file__).resolve().parent
REFERENCE = HERE.parent / "bench/sweeps/2026-12-30_item41-demo-open-ledger/ledger.json"
NOTE = ("PC in use — deterministic functional, connectivity, expansion, SHA-256, "
        "and KiCad 10.0.9 DRC record only (no wall-clock speed claim)")
KICAD = "10.0.9"


def require(condition, message):
    if not condition:
        raise ValueError(message)


def read(path):
    def unique(pairs):
        obj = dict(pairs)
        require(len(obj) == len(pairs), f"{path}: duplicate key")
        return obj
    return json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=unique)


def canonical(data):
    return json.dumps(data, ensure_ascii=False, allow_nan=False, sort_keys=True, indent=2) + "\n"


def load_board(api, path):
    board = api.LoadBoard(str(path))
    board.BuildConnectivity()
    return board


def pin(pad):
    return f"{pad.GetParentFootprint().GetReference()}.{pad.GetNumber()}"


def peers(board, item):
    return {i.m_Uuid.AsString() for i in board.GetConnectivity().GetConnectedItems(item)}


def island(board, items, end, net):
    """KiCad can report either track at a junction. Identify the island by its pads."""
    item = items[end["uuid"]]
    require(item.GetNetname() == net, f"{net}: wrong DRC endpoint")
    ids = peers(board, item) | {end["uuid"]}
    pads = {pin(p): p for p in board.GetPads() if p.m_Uuid.AsString() in ids and p.GetNetname() == net}
    require(pads, f"{net}: no pad on DRC island")
    return pads


def distance(pad, other):
    pos, origin = other.GetPosition(), pad.GetPosition()
    return ((pos.x - origin.x)**2 + (pos.y - origin.y)**2, pin(other))


def geometry(board, pad, layer):
    pos, size = pad.GetPosition(), pad.GetSize(layer)
    return dict(pad=pin(pad), x_mm=pos.x / 1e6, y_mm=pos.y / 1e6,
                width_mm=size.x / 1e6, height_mm=size.y / 1e6,
                angle_deg=pad.GetOrientationDegrees(), shape=pad.GetShape(layer),
                layer=board.GetLayerName(layer))


def neck(board, pad, layer):
    """Bracket the exact KiCad shape collision threshold to 1 nm, including rotation."""
    other = min((p for p in pad.GetParentFootprint().Pads()
                 if p.IsOnLayer(layer) and p.GetNetname() != pad.GetNetname()), key=lambda p: distance(pad, p))
    a, b = pad.GetEffectiveShape(layer), other.GetEffectiveShape(layer)
    lo, hi = 0, 100_000_000
    require(a.Collide(b, hi), f"{pin(pad)}: cannot bracket neighbour clearance")
    while hi - lo > 1:
        mid = (lo + hi) // 2
        if a.Collide(b, mid):
            hi = mid
        else:
            lo = mid
    return dict(neighbour=geometry(board, other, layer), net=rt.plain_net_name(other.GetNetname()), gap_nm=lo)


def run_trial(router, folder, name, trial, flags, baseline):
    """Use exactly the default DSN and project rules. Score the imported trial in KiCad."""
    out = folder.parent / trial / name
    out.mkdir(parents=True, exist_ok=True)
    ses, pcb = out / (name + ".ses"), out / (name + ".kicad_pcb")
    stripped = str(folder / (name + ".kicad_pcb"))
    _, cmd = rt.router_command(str(router), str(folder / (name + ".dsn")), str(ses),
                               str(out / "route.json"), rt.project_rules(stripped), flags)
    ses.unlink(missing_ok=True)  # Never import a stale trial after an incomplete run.
    proc = rt.run_hidden(cmd, capture_output=True, text=True)
    require(proc.returncode in (0, 2) and ses.is_file(), f"{name} {trial}: missing session or router error {proc.stderr}")
    rt.import_ses(stripped, str(ses), str(pcb))
    drc = rt.drc(str(pcb), refill=True)
    new, _ = rt.drc_comparison({"drc": drc, "unrouted_baseline": baseline})
    require(drc["kicad_version"] == KICAD and new == []
            and not rt.class_width_issues(str(pcb)), f"{name} {trial}: trial DRC or width error")
    return pcb, ses


def unchanged_copper(default, recovered):
    before, after = (path.read_text(encoding="utf-8") for path in (default, recovered))
    old, pads = session_copper.session_items(before)
    new, new_pads = session_copper.session_items(after)
    require(session_copper.resolution(before) == session_copper.resolution(after)
            and pads == new_pads and all(not (Counter(items) - Counter(new.get(net, [])))
                                         for net, items in old.items()), "recovery moved default copper")


def connected(board, net):
    pads = [p for p in board.GetPads() if p.GetNetname() == net]
    require(len(pads) >= 2, f"{net}: missing trial pads")
    ids = peers(board, pads[0])
    return all(p.m_Uuid.AsString() in ids for p in pads[1:])


def probes(api, router, folder, row, nets):
    """Check local additions with all default copper retained, and each net in isolation."""
    name, baseline = row["board"], row["unrouted_baseline"]
    pcb, ses = run_trial(router, folder, name, "local", ["--c10-pad-recovery"], baseline)
    unchanged_copper(folder / (name + ".ses"), ses)
    recovered = load_board(api, pcb)
    remaining = rt.open_nets(read(pcb.with_suffix(".drc.json"))["unconnected_items"])
    results = {}
    for index, net in enumerate(sorted(nets)):
        pcb, single = run_trial(router, folder, name, f"single-{index}", ["--only-nets", net], baseline)
        require(connected(load_board(api, pcb), net), f"{name} {net}: no isolated path verified")
        local = connected(recovered, net)
        require(remaining.get(net, 0) == (0 if local else row["drc"]["unconnected_nets"][net]),
                f"{net}: partial recovery requires individual pad checks")
        results[net] = dict(isolated_ses_sha256=rt.file_sha256(single), isolated_connected=True,
                            local_path="verified" if local else "not found")
    return dict(local_ses_sha256=rt.file_sha256(ses), new_drc=0, nets=results)


def cause(entry, space):
    """Describe the measured clearance and the actual conflict on this path only."""
    gap = entry["neck"]["gap_nm"]
    ex = entry["explain"]
    if not ex["blockers"]:
        return "no conflict on final diagnostic path, local addition verified"
    obstacle = max(ex["blockers"], key=lambda b: b["cells"])
    cells = obstacle["cells"]
    conflict = f"{obstacle['net']} blocks {cells} path cell" + ("s" if cells != 1 else "")
    if gap < space:
        return f"pad gap below default track plus two clearances, {conflict}"
    return f"shared routing corridor, {conflict}"


def connection(board, items, row, detail, space, trials):
    net = row["net"]
    require(row["match"] == "endpoint" and detail["net"] == net, f"{net}: unmatched explanation")
    source = ".".join(detail["pad"].rsplit("-", 1))
    first, last = (island(board, items, e, net) for e in row["endpoints"])
    if source in last:
        first, last = last, first
    require(source in first and first.keys().isdisjoint(last), f"{net}: wrong open pair")
    a = first[source]
    b = min(last.values(), key=lambda p: distance(a, p))
    layer = list(a.GetLayerSet().CuStack())[0]
    ex = {key: detail[key] for key in ("pad", "kind", "stage", "path_mm", "path_vias",
                                      "conflict_cells", "reverse_cells", "blockers")}
    core = detail["scoped_core"]
    ex["scope"] = core["statement"]
    entry = dict(net=net, source=geometry(board, a, layer),
                 target=geometry(board, b, list(b.GetLayerSet().CuStack())[0]),
                 ratsnest=[sorted(first), sorted(last)],
                 neck=neck(board, a, layer), explain=ex, category=row["cause"],
                 local_path=trials["nets"][net]["local_path"])
    entry["physical_cause"] = cause(entry, space)
    return entry


def board_record(api, router, folder, row):
    name = row["board"]
    require("error" not in row and not row["timed_out"] and row["router_exit"] in (0, 2),
            f"{name}: {row.get('error', 'incomplete run')}")
    report, score = row["router"], row["score"]
    require(not report["stopped_early"] and not row["class_width_issues"]
            and row["off_board"]["router_agrees"] and not row["pour_nets"]
            and row["command"][6:] == ["--explain-unrouted"]
            and not report["large_pages"]["requested"], f"{name}: check default settings")
    dsn = (folder / (name + ".dsn")).read_text(encoding="utf-8")
    require(f'(host_version "{KICAD}")' in dsn and row["drc"]["kicad_version"] == KICAD
            and row["unrouted_baseline"]["kicad_version"] == KICAD
            and score["count_method"] == dict(connections="pcbnew", unconnected="pcbnew"),
            f"{name}: check KiCad version or reader")
    require(row["new_violations"] == rt.drc_comparison(row)[0] == [],
            f"{name}: new DRC violations")
    require(row["session_sha256"] == rt.file_sha256(folder / (name + ".ses")),
            f"{name}: session mismatch")
    gaps = read(folder / (name + ".gaps.json"))
    opens = [r for r in gaps["connections"] if r["cause"] != "off-board"]
    require(not gaps["net_count_differences"] and not gaps["unmatched_explanations"]
            and len(opens) == gaps["kicad_on_board_open"] == score["unconnected"]
            and row["drc"]["unconnected"] == len(gaps["connections"])
            and report["connections"] == score["connections"], f"{name}: unaccounted opens")
    diagnostic = sum(p["expansions"] for p in report["phases"] if p["phase"] == "explain")
    result = dict(total=score["connections"], routed=score["routed"], router_routed=report["connections_routed"],
                  off_board=score["off_board"], new_drc=0, ses_sha256=row["session_sha256"],
                  expansions=report["expansions"] - diagnostic, explain_expansions=diagnostic, opens=[])
    if opens:
        board = load_board(api, folder / (name + ".routed.kicad_pcb"))
        items = {i.m_Uuid.AsString(): i for i in [*board.GetPads(), *board.GetTracks()]}
        space = result["track_space_nm"] = int(gap_report.track_space(dsn))
        trials = result["probes"] = probes(api, router, folder, row, {r["net"] for r in opens})
        for edge in opens:
            detail = gaps["explanations"][edge["explanation"]]
            result["opens"].append(connection(board, items, edge, detail, space, trials))
        result["opens"].sort(key=lambda e: (e["net"], e["source"]["pad"]))
    return result


def generate(api, router, work, commit):
    rows = read(work / "default.json")
    require(len(rows) == len(ci_regression.FULL_BASELINES), "incomplete demo run")
    boards = {r["board"]: board_record(api, router, work / "default", r) for r in rows}
    return dict(schema=1, note=NOTE, commit=commit, kicad=KICAD, pours="stripped", boards=boards,
                unaccounted_opens=sum(b["total"] - b["routed"] - len(b["opens"]) for b in boards.values()))


def live(router, work):
    api = rt._pcbnew()
    require(not rt.use_no_swig() and api.GetBuildVersion() == KICAD, "use KiCad 10.0.9 Python")
    version = rt.run_hidden([str(router), "--version"], check=True, capture_output=True, text=True)
    commit = re.search(r"^commit: ([a-f0-9]{40})$", version.stdout, re.M)
    require(commit, "expected a clean router build with commit")
    work.mkdir(parents=True, exist_ok=True)
    rt.run_hidden([sys.executable, str(HERE / "bench.py"), "--demos", "--router", str(router),
                   "--explain-unrouted", "--out", str(work / "default"), "--json", str(work / "default.json")],
                  check=True)
    return generate(api, router, work, commit[1])


def sha(value):
    return isinstance(value, str) and re.fullmatch("[a-f0-9]{64}", value)


def check_entry(entry, board):
    net, src, dst = entry["net"], entry["source"], entry["target"]
    ex, neck_data = entry["explain"], entry["neck"]
    probe = board["probes"]["nets"][net]
    require(sha(probe["isolated_ses_sha256"]) and probe["isolated_connected"] is True
            and entry["local_path"] == probe["local_path"] in ("verified", "not found"),
            f"{net}: missing single-net check")
    for pad in (src, dst, neck_data["neighbour"]):
        require(re.fullmatch(r"[^. ]+\.[^. ]+", pad["pad"]) and pad["layer"]
                and pad["width_mm"] > 0 and pad["height_mm"] > 0
                and all(type(pad[k]) in (int, float) for k in ("x_mm", "y_mm", "angle_deg", "shape")),
                f"{net}: missing pad geometry")
    require(src["pad"] != dst["pad"] and ex["pad"] == src["pad"].replace(".", "-")
            and neck_data["net"] != net and neck_data["gap_nm"] >= 0 and board["track_space_nm"] > 0
            and len(entry["ratsnest"]) == 2 and src["pad"] in entry["ratsnest"][0]
            and dst["pad"] in entry["ratsnest"][1] and set(entry["ratsnest"][0]).isdisjoint(entry["ratsnest"][1]),
            f"{net}: bad physical evidence")
    require(ex["kind"] == "blocked by other nets" and ex["stage"] and ex["scope"]
            and ex["path_mm"] > 0 and ex["path_vias"] >= 0, f"{net}: missing diagnostic path")
    if ex["blockers"]:
        require(entry["category"] in ("fine-pitch", "congestion") and ex["conflict_cells"] > 0
                and ex["reverse_cells"] >= 0 and all(b["net"] and b["net"] != net and b["cells"] > 0
                and b["reverse_cells"] >= 0 for b in ex["blockers"]), f"{net}: invalid blockers")
    else:
        require(entry["category"] == "no-blocker" and ex["conflict_cells"] == ex["reverse_cells"] == 0
                and entry["local_path"] == "verified", f"{net}: unverified clear path")
    require(entry["physical_cause"] == cause(entry, board["track_space_nm"]), f"{net}: unverified cause")


def validate(data):
    require(data["schema"] == 1 and data["kicad"] == KICAD and data["pours"] == "stripped"
            and data["note"] == NOTE and re.fullmatch("[a-f0-9]{40}", data["commit"]), "bad provenance")
    require(type(data["unaccounted_opens"]) is int and data["unaccounted_opens"] == 0, "unaccounted opens")
    require(data["boards"].keys() == ci_regression.FULL_BASELINES.keys(), "wrong demo set")
    for name, floor in ci_regression.FULL_BASELINES.items():
        board = data["boards"][name]
        require(type(board["new_drc"]) is int and board["new_drc"] == 0, f"{name}: new DRC")
        require(board["routed"] >= floor["kicad"] and board["router_routed"] >= floor["routed"],
                f"{name}: below routed floor")
        require(board["routed"] == board["router_routed"] and sha(board["ses_sha256"])
                and board["expansions"] > 0 and board["explain_expansions"] >= 0, f"{name}: invalid run")
        entries = board["opens"]
        require(len(entries) == board["total"] - board["routed"] ==
                len({(e["net"], e["source"]["pad"]) for e in entries}), f"{name}: unaccounted opens")
        if entries:
            probes_data = board["probes"]
            require(probes_data["new_drc"] == 0 and sha(probes_data["local_ses_sha256"])
                    and probes_data["nets"].keys() == {e["net"] for e in entries}, f"{name}: bad probes")
            for entry in entries:
                check_entry(entry, board)


def verify(data, reference):
    validate(reference)
    validate(data)
    # A newer build can reproduce the same evidence. No other field may drift silently.
    for name, expected in reference["boards"].items():
        require(canonical(data["boards"][name]) == canonical(expected), f"{name}: ledger differs")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--saved", type=Path, help="canonical sweep JSON previously written with --output")
    source.add_argument("--router", type=Path, help="run all demos with this Release executable")
    parser.add_argument("--work", type=Path, help="scratch directory for live artifacts")
    parser.add_argument("--output", type=Path, help="write a new ledger")
    parser.add_argument("--verify", action="store_true", help="compare against the checked-in ledger")
    parser.add_argument("--reference", type=Path, default=REFERENCE)
    args = parser.parse_args(argv)
    if (args.router and not args.work) or (args.saved and not args.verify) or not (args.output or args.verify):
        parser.error("use --router EXE --work DIR with --output or --verify, or --saved FILE --verify")
    try:
        data = read(args.saved) if args.saved else live(args.router.resolve(), args.work.resolve())
        if args.verify:
            verify(data, read(args.reference))
        else:
            validate(data)
        if args.output:
            args.output.write_bytes(canonical(data).encode("utf-8"))
        count = sum(len(b["opens"]) for b in data["boards"].values())
        print(f"{len(data['boards'])} demos, {count}/{count} opens accounted for, 0 new DRC")
        return 0
    except (OSError, ValueError, TypeError, KeyError, AttributeError, ImportError) as exc:
        print(f"demo ledger failed: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
