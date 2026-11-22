"""What KiCad counts once the off-board pads are taken off their nets (in a counting copy only).
usage: offscore.py OFFBOARD.json BOARD.kicad_pcb [BOARD...]"""
import sys, json, pcbnew
off = json.load(open(sys.argv[1]))
offset = {(r["board"].replace(".kicad_pcb", ""), x["ref"], x["pad"]) for r in off for x in r["wholly_outside"] + r["straddling"]}
for path in sys.argv[2:]:
    name = path.split("/")[-1].replace(".routed", "").replace(".kicad_pcb", "")
    b = pcbnew.LoadBoard(path)
    b.BuildConnectivity(); before = b.GetConnectivity().GetUnconnectedCount(False)
    n = 0
    for fp in b.GetFootprints():
        for pad in fp.Pads():
            if (name, fp.GetReference(), pad.GetNumber()) in offset:
                pad.SetNetCode(0); n += 1
    b.BuildConnectivity(); after = b.GetConnectivity().GetUnconnectedCount(False)
    print(path.split("/")[-1], "open connections as KiCad counts them:", before, "| with the", n, "off-board pads off their nets:", after, flush=True)
import os; os._exit(0)
