# SPDX-License-Identifier: AGPL-3.0-or-later
import json
import os
import sys
from collections import Counter
from pathlib import Path

import pcbnew
from native_contacts import assess, copper, difference, report_views, sha, snapshot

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
    samples[tag] = sample
result = dict(board=name, source=os.environ["SOURCE"], version=pcbnew.Version(), binary_sha=sha(exe),
              board_sha=sha(src), dsn_sha=sha(out/(name+".dsn")), ses_sha=sha(ses),
              router=[row["router"]["connections_routed"],row["router"]["connections"]],
              expansions=row["router"]["expansions"],samples=samples)
(out / "result.json").write_text(json.dumps(result, indent=2))
print(name, result["router"], row["score"], "gained/lost", [(sum(s["identities"]["only_right"].values()),sum(s["identities"]["only_left"].values())) for s in samples.values()])
