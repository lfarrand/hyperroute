"""Give each open connection of a saved external run a cause, with the tools of plan item 127.

Run with the KiCad Python: python3 -I causes.py SCRATCH PROBE OUTPUT.csv
SCRATCH is the folder of one tools/external_bench.py run. PROBE is the built item 127 probe.cpp.
The cause comes from tools/gap_report.py. The access comes from the probe. No board is routed.
The group keeps each known cause. It splits "indeterminate" with facts from the run record and the board:
"pour net" (the harness gave the net to its pour with --skip-net), "no reference" (the DSN omits
the pads of a footprint without a reference), "verifier" (the exact check of the router removed the net) and
"router connected" (the router counts fewer open connections on the net than KiCad).
Equal rows are one row with a count. "off-board" connections are in the count of the suite only.
"""
from collections import Counter
import csv
import json
from pathlib import Path
import subprocess
import sys

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE.parent / "2026-12-19_item127-pad-access"), str(HERE.parents[2] / "tools")]
import replay  # noqa: E402
import kicad_roundtrip as rt  # noqa: E402

FIELDS = "board connections net group cause how match pads kind access evidence blockers note".split()
KINDS = {"no terminal": "no terminal", "static": "static"}


def load(path):
    return json.loads(path.read_text(encoding="utf-8"))


def pad_reasons(report):
    """The pads that the router explains: {(net, pad): (kind, net name in the DSN)}."""
    why = {}
    for detail in report["unrouted_details"]:
        for e in detail.get("explain") or []:
            if e["pad"] == "*":  # the verifier removed the complete net: there is no pad to probe
                continue
            why[rt.plain_net_name(detail["net"]), e["pad"]] = KINDS.get(e["kind"], "no room"), detail["net"]
    return why


def probe(exe, folder, route, why):
    """Ask for all pads at once. If one request fails, ask for each pad and keep each error."""
    rules = replay.check_rules(folder / "board.kicad_pcb", route / "board.kicad_pcb")
    try:
        return {k: hit for k, (hit, _) in replay.run_probe(exe, route, "board", rules, why).items()}, {}
    except (ValueError, subprocess.CalledProcessError):
        hits, failed = {}, {}
        for key, value in why.items():
            try:
                hits[key] = replay.run_probe(exe, route, "board", rules, {key: value})[key][0]
            except (ValueError, subprocess.CalledProcessError) as exc:
                failed[key] = f"probe: {(getattr(exc, 'stderr', '') or str(exc)).strip()[-160:]}"
        return hits, failed


def group(connection, pour_nets, removed, differences):
    if connection["cause"] != "indeterminate":
        return connection["cause"]
    if connection.get("net") in pour_nets:
        return "pour net"
    # KiCad writes "PTH pad 1 [net] of U1". The text stops after "of " if there is no reference.
    if any(e["description"].endswith("] of ") for e in connection.get("endpoints", [])):
        return "no reference"
    if connection.get("net") in removed:
        return "verifier"
    count = differences.get(connection.get("net"), {})
    if connection["match"] in ("KiCad only", "unmatched") and (count.get("router_missing") or 0) < (count.get("kicad_comparable") or 0):
        return "router connected"
    return "indeterminate"


def connections(exe, work, row):
    """One output row for each open connection. A board without a result gets one row with its reason."""
    folder = work / row["artifact_dir"]
    route = folder / "route"
    if "error" in row or not (route / "board.gaps.json").is_file():
        reason = "limit" if row.get("timed_out") else "no result"
        return [dict(board=row["id"], connections=1, group=reason, cause=reason, note=row.get("error", "no gap report"))]
    options = load(route / "board.run.json")["router_options"]
    pour_nets = {rt.plain_net_name(n) for o, n in zip(options, options[1:]) if o == "--skip-net"}
    gaps = load(route / "board.gaps.json")
    report = route / "board.route.json"
    details = load(report) if report.is_file() else {"unrouted_details": []}
    why = pad_reasons(details)
    removed = {rt.plain_net_name(d["net"]): e["stage"] for d in details["unrouted_details"]
               for e in d.get("explain") or [] if e["kind"] == "verifier"}
    hits, failed = probe(exe, folder, route, why) if why else ({}, {})
    out = []
    for c in gaps["connections"] + gaps["additional_on_board_connections"]:
        indices = [c["explanation"]] if "explanation" in c else c.get("explanations", c.get("candidates", []))
        found = [gaps["explanations"][i] for i in indices]
        keys = [(e["net"], e["pad"]) for e in found]
        out.append(dict(
            board=row["id"], net=c.get("net", ""), group=group(c, pour_nets, removed, gaps["net_count_differences"]), cause=c["cause"], how=c["how"], match=c["match"],
            pads="|".join(pad for _, pad in keys),
            kind="|".join(sorted({e["kind"] for e in found if e.get("kind")})),
            access="|".join(hits[k]["access"] if k in hits else "not checked" for k in keys),
            evidence="|".join(hits[k]["evidence"] if k in hits else "" for k in keys),
            blockers="|".join(sorted({rt.plain_net_name(b["net"]) for e in found for b in e.get("blockers") or []})),
            note="; ".join([failed[k] for k in keys if k in failed] + [removed[n] for n in [c.get("net")] if n in removed])))
    if len(out) != gaps["kicad_all_open"]:
        raise ValueError(f"{row['id']}: {len(out)} rows, KiCad counts {gaps['kicad_all_open']}")
    same = Counter(tuple(r.items()) for r in out)
    return [dict(r, connections=n) for r, n in same.items()]


def main(work, exe, output):
    results = work / "results.json"
    rows = load(results if results.is_file() else work / "partial.json")["rows"]
    open_rows = [r for r in rows if "error" in r or r["hyperroute"]["unconnected"] or r["hyperroute"]["off_board"]]
    out = [c for r in open_rows for c in connections(exe, work, r)]
    with output.open("w", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=FIELDS, restval="", lineterminator="\n")
        writer.writeheader()
        writer.writerows(out)
    groups = Counter()
    for r in out:
        groups[r["group"]] += r["connections"]
    print(json.dumps({"boards": len(open_rows), "connections": sum(groups.values()), "groups": groups,
                      "access": Counter(a for r in out for a in r.get("access", "").split("|") if a)}))


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), Path(sys.argv[3]))
