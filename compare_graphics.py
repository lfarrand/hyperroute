# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run the pinned export/router and verify complete native DRC witnesses for this arm."""
import hashlib
import json
import os
import subprocess
import sys
from collections import Counter
from pathlib import Path

import pcbnew
from graphics_verdict import adjudicate, geometry_hash, native_contacts_on_graphics
from native_contacts import copper, difference, key, report_views, sha

root = Path.cwd()
sys.path.insert(0, str(root / "tools"))
import kicad_roundtrip as rt

name, arm, source = (os.environ[k] for k in ("BOARD", "ARM", "SOURCE"))
if subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip() != source:
    raise SystemExit("checkout differs from pinned source")
if pcbnew.Version() != "10.0.8":
    raise SystemExit("native controls require KiCad 10.0.8")

out = root / "evidence" / name
src = root / "bench/corpus/krt" / (name + ".kicad_pcb")
exe = root / "build/hyperroute"
pc = json.loads(Path(__file__).with_name("windows-views.json").read_text())[name]
targets = set(pc["target_graphics"])
if sha(src) != pc["corpus_sha256"]:
    raise SystemExit("corpus differs from native controls")
row = rt.run(str(src), str(out), str(exe), ["--large-pages"], keep_pours=False)
(out / "roundtrip.json").write_text(json.dumps(row, indent=2))
if row.get("error") or row["timed_out"] or row["router_exit"] not in (0, 2) or row["router"]["stopped_early"]:
    raise SystemExit("incomplete round trip")
stripped = out / (name + ".kicad_pcb")
ses = out / (name + ".ses")
before = json.loads(Path(row["unrouted_baseline"]["report"]).read_text())["violations"]
left, _ = report_views(before, copper(pcbnew.LoadBoard(str(stripped))))
before_counts = Counter(map(rt.violation_signature, before))
if (hashlib.sha256(key(sorted(before_counts.elements())).encode()).hexdigest() != pc["stripped_signatures_sha256"]
        or hashlib.sha256(key(sorted(left["physical"].items())).encode()).hexdigest() != pc["stripped_physical_sha256"]
        or before_counts != Counter(row["unrouted_baseline"]["signatures"])):
    raise SystemExit("stripped native baseline differs from matched controls")

native_floor, native_total, router_floor, router_total = {
    "esp_prog": (46, 46, 52, 52), "watchy": (159, 192, 167, 200), "ulx3s": (609, 827, 645, 867)
}[name]
reasons, samples = [], {}
if row["router"]["connections"] != router_total or row["router"]["connections_routed"] < router_floor:
    reasons.append("router floor or denominator")
for index in range(3 if name == "ulx3s" else 1):
    tag = "original" if index == 0 else "reimport-" + str(index)
    if index == 0:
        board = out / (name + ".routed.kicad_pcb")
        report = row["drc"]["report"]
        score = row["score"]
    else:
        board = out / (tag + ".kicad_pcb")
        rt.import_ses(str(stripped), str(ses), str(board))
        report = rt.drc(str(board))["report"]
        score, _ = rt.scored(str(stripped), str(board), False, False, row["router"])
    after = json.loads(Path(report).read_text())["violations"]
    native = pcbnew.LoadBoard(str(board))
    geometry = copper(native)
    right, shorts = report_views(after, geometry)
    sample = dict(score=score, stripped_count=len(before), routed_count=len(after), report_sha=sha(report),
                  routed_board_sha=sha(board), copper_sha256=geometry_hash(geometry), shorts=dict(shorts),
                  identities=difference(before_counts, Counter(map(rt.violation_signature, after))),
                  views={k:difference(left[k], right[k]) for k in left},
                  native_graphic_contacts=native_contacts_on_graphics(native, targets, geometry))
    if index == 0 and Counter(sample["identities"]["only_right"]) != Counter(row["new_violations"]):
        raise SystemExit("native gained signatures differ from benchmark row")
    sample["verdict"] = adjudicate(sample, pc["profiles"], arm, targets, pc["pad"])
    if not sample["verdict"]["matching_controls"]:
        reasons.append(tag + ": unmatched physical identities, counts, aperture/nets or native contacts")
    if index and sample["copper_sha256"] != samples["original"]["copper_sha256"]:
        reasons.append(tag + ": identical SES produced different copper")
    if score["connections"] != native_total or score["routed"] < native_floor:
        reasons.append(tag + ": native connectivity floor or denominator")
    samples[tag] = sample
result = dict(board=name, arm=arm, source=source, scorer=os.environ["GITHUB_SHA"], version=pcbnew.Version(),
              binary_sha=sha(exe), board_sha=sha(src), dsn_sha=sha(out/(name+".dsn")), ses_sha=sha(ses),
              router=[row["router"]["connections_routed"],row["router"]["connections"]],
              expansions=row["router"]["expansions"],samples=samples,review=reasons)
(out / "result.json").write_text(json.dumps(result, indent=2))
print(name, arm, result["router"], row["score"], reasons)
if reasons:
    raise SystemExit(1)
