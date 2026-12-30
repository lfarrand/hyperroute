"""Route disjoint board families. All feature coordinates come from initial pad placement."""
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import random
import re
import subprocess
import sys

import placement_eval as pe
import ai_model_qualify as gate
import ai_route_trace as trace
from scope import MIX, SRC, authorize, sha

PART = {"glasgow": "train", "usb-pd": "valid", "nxp-esc": "test"}
OUT = MIX / "routes"


def placement(file):
    text = file.read_text()
    root, = pe.parse_sexpr_spans(text)
    reject = {"segment", "arc", "via", "zone", "group", "gr_text", "gr_poly"}
    removed = [i for i in root.items if getattr(i, "head", "") in reject]
    removed.extend(z for fp in root.find_all("footprint") for z in fp.find_all("zone"))
    pieces, start = [], 0
    for node in sorted(removed, key=lambda x: x.start):
        pieces.append(text[start:node.start])
        start = node.end
    text = "".join(pieces) + text[start:]
    dummy = iter(range(10000))
    text = re.sub(r'"REF\*\*"', lambda m: f'"DUMMY{next(dummy)}"', text)
    board = pe.parse_kicad_pcb(text)
    assert not (board.segments or board.vias or board.zones)
    groups = defaultdict(list)
    for f in board.footprints:
        for p in f.pads:
            if f.ref and p.net and p.layers and p.pad_type != "np_thru_hole":
                groups[p.net].append(p)
    pairs = []
    for net, pins in sorted(groups.items()):
        if len(pins) != 2 or pins[0].ref == pins[1].ref:
            continue
        if not all(re.fullmatch(r"[a-zA-Z0-9_]+", p.ref+p.pad_number) and p.pad_number for p in pins):
            continue
        if not all(sum(q.pad_number == p.pad_number for q in board.footprints_by_ref[p.ref].pads) == 1
                   for p in pins):
            continue
        pairs.append([(p.ref+"-"+p.pad_number, p.board_x_mm, p.board_y_mm) for p in pins])
    dsn = pe.export_kicad_pcb_to_dsn(text, rules=dict(track_width_mm=.18, clearance_mm=.15,
        via_diameter_mm=.5, via_drill_mm=.25)).split("  (network\n")[0]
    assert "(wire " not in dsn and len(pairs) >= 14
    return dsn, pairs, board.outline_bbox


def route(job):
    key, prefix, pairs, bounds, seed, parent = job
    rng = random.Random(7700+seed)
    batch = rng.sample(pairs, 5+seed % 10)
    nets = "".join(f"(net N{i} (pins {p[0]} {q[0]}))\n" for i, (p, q) in enumerate(batch))
    dsn = prefix + "  (network\n" + nets + "  )\n  (wiring)\n)\n"
    directory = OUT / key / str(seed)
    directory.mkdir(exist_ok=True, parents=True)
    (directory / "board.dsn").write_text(dsn)
    geometry = dict(bounds=bounds, pairs=[[p[1:], q[1:]] for p, q in batch])
    (directory / "placement.json").write_bytes(trace.encode(geometry))
    args = [os.environ["KR_ROUTER"], "--input", "board.dsn", "--output", "board.ses", "--threads", "1",
            "--grid-um", "200", "--max-iterations", "4", "--profile-nets", "--report", "report.json",
            "--conflict-replay", "conflicts.json"]
    proc = subprocess.run(args, cwd=directory, capture_output=True, timeout=180)
    if not (directory / "report.json").exists():
        raise ValueError(proc.stderr.decode()[-1000:])
    report, conflicts = [trace.read((directory / f).read_bytes()) for f in ("report.json", "conflicts.json")]
    t = report["route_trace"]
    assert t and t["board_sha256"] == sha(directory / "board.dsn")
    assert t["session_sha256"] == sha(directory / "board.ses")
    assert report["connections"] == len(batch) and not report["stopped_early"]
    assert not report["verifier_violations"] and t["grid"]["nets"] == len(batch)
    rules = trace.digest(f"{t['options_sha256']}:{t['fingerprint']}".encode())
    frames, by_net = trace.graph(conflicts, dict(t, rules_sha256=rules))
    phases = {int(m[1]): p for p in report["phases"]
              if (m := re.fullmatch(r"negotiate ([1-9][0-9]*)", p["phase"]))}
    first = {f["net"]: lab["conflict_count"] for f, lab in trace.decisions(t, phases, frames, by_net)
             if f["pass_number"] == 1}
    assert set(first) == set(range(len(batch))) and None not in first.values()
    row = dict(sha256=t["board_sha256"], family=key, part=PART[key], parent=parent,
               geometry=geometry, conflicts=[first[i] for i in range(len(batch))],
               routed=report["connections_routed"])
    print(key, seed, len(batch), row["routed"], sum(row["conflicts"]), flush=True)
    return row


def main(count):
    inventory = authorize()
    gate.ROOT = Path(__file__).resolve().parents[3]
    reserved, _ = gate._exclusions()
    jobs = []
    for key in PART:
        rel, = [p for p in inventory[key]["files"] if p.endswith(".kicad_pcb")]
        file = SRC / key / rel
        assert sha(file) not in reserved
        prefix, pairs, bounds = placement(file)
        print(key, len(pairs), bounds, flush=True)
        jobs.extend((key, prefix, pairs, bounds, i, sha(file)) for i in range(count))
    with ThreadPoolExecutor(max_workers=3) as pool:
        rows = list(pool.map(route, jobs))
    assert len({r["sha256"] for r in rows}) == len(rows)
    assert reserved.isdisjoint(r["sha256"] for r in rows)
    (OUT / "real.json").write_bytes(trace.encode(rows))


if __name__ == "__main__":
    main(int(sys.argv[1]))
