# SPDX-License-Identifier: AGPL-3.0-or-later
import json
import os
import sys
from collections import Counter
from pathlib import Path

import pcbnew
from native_contacts import assess, copper, difference, signed, report_views, sha, snapshot

root = Path.cwd()
sys.path.insert(0, str(root / "tools"))
import kicad_roundtrip as rt

name = os.environ["BOARD"]
out = root / "evidence" / name
src = root / "bench/corpus/krt" / (name + ".kicad_pcb")
exe = root / "build/hyperroute"
row = rt.run(str(src), str(out), str(exe), ["--large-pages"], keep_pours=False)
(out / "roundtrip.json").write_text(json.dumps(row, indent=2))
if row.get("error") or row.get("timed_out") or row["router_exit"] not in (0, 2) or row["router"]["stopped_early"]:
    raise SystemExit("incomplete round trip")
stripped = out / (name + ".kicad_pcb")
ses = out / (name + ".ses")
before = json.loads(Path(row["unrouted_baseline"]["report"]).read_text())["violations"]
controls = json.loads(Path(__file__).with_name("ulx3s-controls.json").read_text())["controls"]
pc = json.loads(Path(__file__).with_name("windows-views.json").read_text())[name]
targets = set(pc["target_graphics"])
pad_id = pc["pad"]
pad_budget = Counter(pc["residual"])
floors = {"esp_prog":(46,46,52,52), "watchy":(159,192,167,200), "ulx3s":(609,827,645,867)}
reasons = []
samples = {}
snapshots = {}
for i in range(3 if name == "ulx3s" else 1):
    tag = "original" if i == 0 else "reimport-" + str(i)
    if i == 0:
        board = out / (name + ".routed.kicad_pcb")
        report = row["drc"]["report"]
        score = row["score"]
    else:
        board = out / (tag + ".kicad_pcb")
        rt.import_ses(str(stripped), str(ses), str(board))
        report = rt.drc(str(board))["report"]
        score, _ = rt.scored(str(stripped), str(board), False, False, row["router"])
    after = json.loads(Path(report).read_text())["violations"]
    left, _ = report_views(before, copper(pcbnew.LoadBoard(str(stripped))))
    right, _ = report_views(after, copper(pcbnew.LoadBoard(str(board))))
    sample = dict(score=score, stripped_count=len(before), routed_count=len(after),
                  report_sha=sha(report), identities=difference(Counter(map(rt.violation_signature,before)),
                                                               Counter(map(rt.violation_signature,after))),
                  views={k:difference(left[k], right[k]) for k in left})
    if name == "ulx3s":
        snap = snapshot(before, after, stripped, board)
        sample["windows"] = assess(snap, controls)
        sample["same_session"] = assess(snap, snapshots)
        sample["snapshot"] = snap
        snapshots[tag] = snap
    native = pcbnew.LoadBoard(str(board))
    routed_geometry = copper(native)
    contacts = {}
    for fp in native.GetFootprints():
        for item in fp.GraphicalItems():
            uuid = item.m_Uuid.AsString()
            if uuid not in targets:
                continue
            layer = item.GetLayer()
            side = {pcbnew.B_Mask: pcbnew.B_Cu, pcbnew.F_Mask: pcbnew.F_Cu}.get(layer, layer)
            shape = item.GetEffectiveShape(layer)
            contact = Counter()
            for track in native.GetTracks():
                if track.IsOnLayer(side) and shape.Collide(track.GetEffectiveShape(side), 0):
                    contact[json.dumps(routed_geometry[track.m_Uuid.AsString()], separators=(",", ":"))] += 1
            contacts[uuid] = dict(contact)
    if set(contacts) != targets:
        raise RuntimeError("unmatched reference graphics")
    sample["native_graphic_contacts"] = contacts
    sample["windows_view_differences"] = {
        k:difference(signed(pc["views"][k]), signed(view)) for k,view in sample["views"].items()}
    expected = floors[name]
    if score["connections"] != expected[1] or score["routed"] < expected[0]:
        reasons.append(tag + ": KiCad connectivity floor/denominator")
    if row["router"]["connections"] != expected[3] or row["router"]["connections_routed"] < expected[2]:
        reasons.append(tag + ": router connectivity floor/denominator")
    if os.environ["ARM"] != "control":
        if any(contacts.values()):
            reasons.append(tag + ": native track/via still contacts target graphic")
        residual = Counter()
        for sig,n in sample["identities"]["only_right"].items():
            kind,*ids = sig.split("|")
            if os.environ["ARM"] == "graphics" and pad_id in ids and kind in {"clearance","hole_clearance"}:
                residual[kind] += n
            else:
                reasons.append(tag + ": inspect gained identity " + sig)
        if residual - pad_budget:
            reasons.append(tag + ": per-pad floor residual exceeds matched control")
    if snapshots and tag != "original" and any(not v["same_routed_copper"] for v in
            sample["same_session"]["compared_with_controls"].values()):
        reasons.append(tag + ": reimport changed conductive geometry")
    samples[tag] = sample
result = dict(board=name, source=os.environ["SOURCE"], version=pcbnew.Version(), binary_sha=sha(exe),
              board_sha=sha(src), dsn_sha=sha(out/(name+".dsn")), ses_sha=sha(ses),
              router=[row["router"]["connections_routed"],row["router"]["connections"]],
              expansions=row["router"]["expansions"],samples=samples,review=reasons)
(out / "result.json").write_text(json.dumps(result, indent=2))
print(name, result["router"], row["score"], "gained/lost", [(sum(s["identities"]["only_right"].values()),sum(s["identities"]["only_left"].values())) for s in samples.values()])

if reasons:
    print("Review:", *reasons, sep="\n")
    raise SystemExit(1)
