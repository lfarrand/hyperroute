"""Measure interference on saved pad exits. Read the separate Glasgow explanation."""
import argparse
import csv
import json
from pathlib import Path
import subprocess

from inputs import BENCH, HERE, boards, digest, load
from ledger import pcbnew, reasons, rt
from replay import bench, check_rules, save_csv

# Second endpoint of the three pad-to-pad checks in the report.
PEERS = {("haasoscope_pro_max_test", "U3-C3"): "IC1-A9",
         ("orangecrab_ext_pll", "U3-B15"): "U4-F3", ("ulx3s", "AE1-1"): "U1-G1"}

GLASGOW = "glasgow_revC"
REPORT = "edf1085911c47deaf23e9ad4fef6720e1039bf39e0e7b387e3819b0377a3be07"


def glasgow(folder, default, result, why):
    """The diagnostic run has different work counts. Match copper, inputs and reasons."""
    name = result["board"]
    for ext in (".dsn", ".ses", ".kicad_pro"):
        a, b = [(root / (name + ext)).read_bytes() for root in (folder, default)]
        if ext == ".dsn":
            a, b = [v.split(b"\n", 1)[1] for v in (a, b)]
        if a != b:
            raise ValueError(f"Different Glasgow {ext}")
    data = (folder / (name + ".route.json")).read_bytes()
    if digest(data) != REPORT:
        raise ValueError("Different Glasgow explanation")
    report = json.loads(data)
    if reasons(report) != why:
        raise ValueError("Different Glasgow reasons")
    rows = []
    for detail in report["unrouted_details"]:
        for e in detail["explain"]:
            net = rt.plain_net_name(detail["net"])
            kind = why[net, e["pad"]][0]
            if e["kind"] != ("blocked by other nets" if kind == "no room" else kind):
                raise ValueError(f"Different explanation for {net}")
            rows.append(dict(net=net, pad=e["pad"], kind=e["kind"], forward=e["conflict_cells"],
                             reverse=e["reverse_cells"], blockers=json.dumps(e["blockers"], separators=(",", ":"))))
    if len(rows) != len(why) or {(r["net"], r["pad"]) for r in rows} != why.keys():
        raise ValueError("Incomplete Glasgow explanation")
    return rows


def parse(line, row):
    tested, blocked, layer, x0, y0, x1, y1, *values = line.split("\t")
    tested, blocked = int(tested), int(blocked)
    hits, first = {}, []
    if len(values) % 3:
        raise ValueError("Truncated interference record")
    for i in range(0, len(values), 3):
        name, count, flag = values[i:i + 3]
        name = rt.plain_net_name(name)
        if not name or name in hits or not 0 < int(count) <= blocked or flag not in ("0", "1"):
            raise ValueError("Bad interference count")
        hits[name] = int(count)
        if flag == "1":
            first.append(name)
    if any(bool(value) != bool(blocked) for value in (layer, x0, y0, x1, y1)):
        raise ValueError("Missing or unexpected witness")
    if not 0 <= blocked <= min(tested, sum(hits.values())) or bool(blocked) != bool(first):
        raise ValueError("Bad witness totals")
    if row["evidence"] == "bare only":
        if not tested or blocked != tested or layer != row["layer"] or any(
                float(row[k + "_um"]) != float(v) for k, v in zip(("x0", "y0", "x1", "y1"), (x0, y0, x1, y1))):
            raise ValueError(f"Cannot attribute the filed exit for {row['pad']}")
    return dict(board=row["board"], edge=row["edge"], net=row["net"], pad=row["pad"],
                tested=tested, blocked=blocked, hits=json.dumps(hits, separators=(",", ":")),
                first_layer=layer, x0_um=x0, y0_um=y0, x1_um=x1, y1_um=y1,
                first_nets=json.dumps(first, separators=(",", ":")))


def replay(saved, probe, diagnostic, output):
    cli = rt.run_hidden(["kicad-cli", "version"], capture_output=True, check=True, text=True)
    if pcbnew.GetBuildVersion() != "10.0.9" or cli.stdout.strip() != "10.0.9":
        raise ValueError("Use KiCad 10.0.9")
    sources = {p.stem: p for p in [*map(Path, bench.demo_boards()), *(BENCH / "corpus/krt").glob("*.kicad_pcb")]}
    with (HERE / "ledger.csv").open(encoding="utf-8", newline="") as stream:
        ledger = list(csv.DictReader(stream))
    survey, peers, explanations = [], [], []
    for folder, result, _, old in boards(saved):
        name = result["board"]
        rows = [r for r in ledger if r["board"] == name and (not old or r["evidence"] == "bare only")]
        if not rows:
            continue
        rules = check_rules(sources[name], folder / f"{name}.kicad_pcb")
        why = reasons(load(folder / f"{name}.route.json"))
        if any(why[r["net"], r["pad"]][0] != r["reason"] for r in rows):
            raise ValueError(f"{name} reason mismatch")
        if name == GLASGOW:
            explanations = glasgow(diagnostic, folder, result, why)
        keys = [(r["net"], r["pad"]) for r in rows]
        if len(set(keys)) != len(keys) or (not old and set(keys) != why.keys()):
            raise ValueError(f"{name} ledger mismatch")
        queries = "".join(f"{why[k][1]}\tB\t{k[1]}\n" for k in keys)
        extra = []
        for row, key in zip(rows, keys):
            peer = PEERS.get((name, row["pad"]))
            if peer:
                ref, pin = peer.split("-")
                if f"Pad {pin} [{row['net']}] of {ref} on " not in row["endpoints"]:
                    raise ValueError(f"Wrong endpoint {peer}")
                extra.append(dict(row, pad=peer, evidence="opposite end"))
                queries += f"{why[key][1]}\tB\t{peer}\n"
        session, dsn = folder / f"{name}.ses", folder / f"{name}.dsn"
        proc = rt.run_hidden([probe, dsn, session, *rules], input=queries,
                             stdout=subprocess.PIPE, encoding="utf-8", check=True)
        lines = proc.stdout.splitlines()
        if len(lines) != len(rows) + len(extra):
            raise ValueError(f"{name} incomplete probe results")
        survey.extend(parse(line, row) for line, row in zip(lines, rows))
        peers.extend(parse(line, row) for line, row in zip(lines[len(rows):], extra))
        if (digest(session.read_bytes()) != result["ses_sha256"]
                or digest(dsn.read_bytes().split(b"\n", 1)[1]) != result["dsn_body_sha256"]):
            raise ValueError(f"{name} session or DSN changed")
    if len(peers) != len(PEERS) or not explanations:
        raise ValueError("Incomplete checks")
    output.mkdir(parents=True, exist_ok=True)
    save_csv(output / "interference.csv", survey)
    save_csv(output / "opposite.csv", peers)
    save_csv(output / "glasgow.csv", explanations)
    print(f"{len(survey)} pads and {len(peers)} opposite pads tested, {len(explanations)} separate Glasgow explanations")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("saved", "probe", "diagnostic", "output"):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    replay(args.saved, args.probe.resolve(), args.diagnostic, args.output)
