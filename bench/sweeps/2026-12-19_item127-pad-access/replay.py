"""Replay the item 127 audit. No router executable is needed."""
import argparse
from collections import Counter
import csv
import json
from pathlib import Path
import subprocess

from inputs import BENCH, boards, digest
from ledger import ledger, pcbnew, rt
import bench

FIELDS = "width_um narrow_um access evidence layer stub_um x0_um y0_um x1_um y1_um".split()


def check_rules(source, saved):
    args = rt.project_rules(str(source))
    if args != rt.project_rules(str(saved)):
        raise ValueError(f"{saved} project rules differ")
    return args


def run_probe(exe, folder, name, rules, why):
    queries = "".join(f"{raw}\t{int(kind == 'no terminal')}\t{pin}\n"
                      for (_, pin), (kind, raw) in why.items())
    proc = rt.run_hidden([exe, folder / f"{name}.dsn", folder / f"{name}.ses", *rules],
                          input=queries, stdout=subprocess.PIPE, encoding="utf-8", check=True)
    lines = proc.stdout.splitlines()
    if len(lines) != len(why):
        raise ValueError(f"{name} incomplete geometry results")
    hits = {}
    for key, line in zip(why, lines):
        peers, sep, values = line.partition("|\t")
        parts = values.split("\t")
        if not sep or len(parts) != len(FIELDS):
            raise ValueError(f"Bad probe output for {key}")
        hits[key] = dict(zip(FIELDS, parts)), {rt.plain_net_name(x) for x in peers.split("\t") if x}
    return hits


def annotate(rows, why, kinds, hits, old):
    explanations = {}
    if old:
        explanations = {(rt.plain_net_name(d["net"]), e["pad"]): e
                        for d in old["router"]["unrouted_details"] for e in d["explain"]}
    matched = set()
    for row in rows:
        pin, = row.pop("pins")
        key = row["net"], pin
        geometry, peers = hits[key]
        if key in matched:
            raise ValueError(f"Repeated pad {key}")
        matched.add(key)
        row.update(pad=pin, kind=kinds[key], reason=why[key][0], **geometry)
        if row["board"].startswith("fb_t2q_"):
            blockers = explanations[key]["blockers"]
            same = [rt.plain_net_name(b["net"]) for b in blockers
                    if (b["cells"] or b["reverse_cells"]) and rt.plain_net_name(b["net"]) in peers]
            row["bus_peers"] = len(peers)
            row["bus_blockers"] = "|".join(sorted(same))
    if matched != why.keys():
        raise ValueError("Unmatched pads")


def save_csv(path, rows):
    with path.open("w", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=list(dict.fromkeys(k for r in rows for k in r)),
                                lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)


def totals(rows):
    counts = Counter(r["access"] for r in rows)
    return {"open": len(rows), **{k: counts[k] for k in ("grid-only", "walled", "neck-down", "other")},
            "bare_only": sum(r["evidence"] == "bare only" for r in rows),
            "same_bus": sum(bool(r.get("bus_blockers")) for r in rows)}


def replay(root, exe, output):
    cli = rt.run_hidden(["kicad-cli", "version"], capture_output=True, check=True, text=True)
    if pcbnew.GetBuildVersion() != "10.0.9" or cli.stdout.strip() != "10.0.9":
        raise ValueError("Use KiCad 10.0.9")
    sources = {p.stem: p for p in [*map(Path, bench.demo_boards()), *(BENCH / "corpus/krt").glob("*.kicad_pcb")]}
    all_rows, summary = [], []
    for folder, result, evidence, old in boards(root):
        name = result["board"]
        rules = check_rules(sources[name], folder / f"{name}.kicad_pcb")
        rows, why, kinds = ledger(folder, result, evidence, old)
        hits = run_probe(exe, folder, name, rules, why)
        annotate(rows, why, kinds, hits, old)
        if digest((folder / f"{name}.ses").read_bytes()) != result["ses_sha256"]:
            raise ValueError(f"{name} session changed")
        summary.append(dict(board=name, **totals(rows), same_as_263=bool(old), rules=" ".join(rules)))
        all_rows.extend(rows)
    output.mkdir(parents=True, exist_ok=True)
    save_csv(output / "ledger.csv", all_rows)
    save_csv(output / "boards.csv", summary)
    save_csv(output / "kinds.csv", [dict(kind=k, **totals([r for r in all_rows if r["kind"] == k]))
                                    for k in sorted({r["kind"] for r in all_rows})])
    print(json.dumps(totals(all_rows)))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("saved", type=Path)
    parser.add_argument("probe", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    replay(args.saved, args.probe.resolve(), args.output)
