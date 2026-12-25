#!/usr/bin/env python3
"""Make the test boards of item 388 with the footprints of KiCad 10.0.9.

Run it with the Python of KiCad: python3 make_boards.py OUT_DIR [CORPUS_DIR]
Each board has one IC that is fixed near the center. The supporting parts are outside the board, thus
`--place missing` places them. The nets are the usual circuit of the part. Two through-hole pads are on the ground
zone. With one pad only, KiCad calls the zone an isolated island if no track or via reaches it.
With CORPUS_DIR (bench/corpus/krt), also make two public boards without tracks. The supporting parts of one IC
are outside the board there. All other parts stay.
"""
import sys
from pathlib import Path

import pcbnew

LIB = Path("/usr/share/kicad/footprints")
C, R = ("Capacitor_SMD", "C_0603_1608Metric"), ("Resistor_SMD", "R_0603_1608Metric")
L = ("Inductor_SMD", "L_1210_3225Metric")
CIRCUITS = {
    "tps54302": {
        "ic": ("Package_TO_SOT_SMD", "SOT-23-6", "TPS54302DDCR"),
        "pins": {"1": "GND", "2": "SW", "3": "VIN", "4": "FB", "5": "EN", "6": "BOOT"},
        "parts": [("C1", C, "VIN", "GND"), ("L1", L, "SW", "VOUT"), ("C2", C, "VOUT", "GND"),
                  ("C3", C, "BOOT", "SW"), ("R1", R, "VOUT", "FB"), ("R2", R, "FB", "GND")],
        "header": ["VIN", "GND", "VOUT", "EN", "GND"]},
    "tlv75533": {
        "ic": ("Package_SON", "WSON-6-1EP_2x2mm_P0.65mm_EP1x1.6mm", "TLV75533PDRVR"),
        "pins": {"1": "VOUT", "3": "GND", "4": "EN", "6": "VIN", "7": "GND"},
        "parts": [("C1", C, "VIN", "GND"), ("C2", C, "VOUT", "GND")],
        "header": ["VIN", "GND", "VOUT", "EN", "GND"]},
    "tps62162": {
        "ic": ("Package_SON", "Texas_DSG0008A_WSON-8-1EP_2x2mm_P0.5mm_EP0.9x1.6mm", "TPS62162DSGR"),
        "pins": {"1": "GND", "2": "VIN", "3": "VIN", "4": "GND", "5": "GND", "6": "VOUT", "7": "SW", "9": "GND"},
        "parts": [("C1", C, "VIN", "GND"), ("L1", L, "SW", "VOUT"), ("C2", C, "VOUT", "GND")],
        "header": ["VIN", "GND", "VOUT", "GND"]},
}


def mm(x, y):
    return pcbnew.VECTOR2I(pcbnew.FromMM(x), pcbnew.FromMM(y))


def make(name, back, angle, path):
    row = CIRCUITS[name]
    board = pcbnew.BOARD()
    board.GetDesignSettings().SetCopperLayerCount(2)
    edge = pcbnew.PCB_SHAPE(board, pcbnew.SHAPE_T_RECT)
    edge.SetStart(mm(100, 100))
    edge.SetEnd(mm(135, 125))
    edge.SetLayer(pcbnew.Edge_Cuts)
    edge.SetWidth(pcbnew.FromMM(0.1))
    board.Add(edge)
    nets = {}

    def net(text):
        if text not in nets:
            nets[text] = pcbnew.NETINFO_ITEM(board, text)
            board.Add(nets[text])
        return nets[text]

    def part(lib, ref, value, pads, at):
        fp = pcbnew.FootprintLoad(str(LIB / (lib[0] + ".pretty")), lib[1])
        fp.SetReference(ref)
        fp.SetValue(value)
        board.Add(fp)
        fp.SetPosition(mm(*at))
        for pad in fp.Pads():
            if pad.GetNumber() in pads:
                pad.SetNet(net(pads[pad.GetNumber()]))
        return fp

    ic = part(row["ic"], "U1", row["ic"][2], row["pins"], (118, 112))
    if back:
        ic.Flip(ic.GetPosition(), pcbnew.FLIP_DIRECTION_LEFT_RIGHT)
    ic.SetOrientationDegrees(angle)
    ic.SetLocked(True)
    header = row["header"]
    con = part(("Connector_PinHeader_2.54mm", f"PinHeader_1x{len(header):02d}_P2.54mm_Vertical"), "J1", "Header",
               {str(i + 1): n for i, n in enumerate(header)}, (103, 108))
    con.SetLocked(True)
    for i, (ref, lib, a, b) in enumerate(row["parts"]):
        fp = part(lib, ref, ref, {"1": a, "2": b}, (150, 100 + 6 * i))
        if back:
            fp.Flip(fp.GetPosition(), pcbnew.FLIP_DIRECTION_LEFT_RIGHT)
    zone = pcbnew.ZONE(board)
    zone.SetLayer(pcbnew.F_Cu if back else pcbnew.B_Cu)
    zone.SetNet(net("GND"))
    outline = zone.Outline()
    outline.NewOutline()
    for x, y in ((100.5, 100.5), (134.5, 100.5), (134.5, 124.5), (100.5, 124.5)):
        outline.Append(pcbnew.FromMM(x), pcbnew.FromMM(y))
    board.Add(zone)
    pcbnew.SaveBoard(str(path), board)


PUBLIC = {
    # board: (IC, [(prefix, net 1, net 2), ...]). The nearest part of each row moves.
    "glasgow_revC": ("U8", [("C", "+5V", "GND"), ("C", "+3V3", "GND")]),
    "rp2350_fpga_eensy_prePlane": ("U7", [("C", "Net-(D2-K)", "GND"), ("L", "Net-(U7-SW)", "+3V3"), ("C", "+3V3", "GND")]),
}


def make_public(name, source, path):
    board = pcbnew.LoadBoard(str(source))
    ic_ref, rows = PUBLIC[name]
    ic = board.FindFootprintByReference(ic_ref)
    box = board.GetBoardEdgesBoundingBox()
    for i, (prefix, *nets) in enumerate(rows):
        found = [fp for fp in board.GetFootprints() if fp.GetReference().rstrip("0123456789") == prefix
                 and {p.GetNetname() for p in fp.Pads()} == set(nets)]
        part = min(found, key=lambda fp: ((fp.GetPosition() - ic.GetPosition()).EuclideanNorm(), fp.GetReference()))
        print(name, "moves", part.GetReference())
        part.SetPosition(pcbnew.VECTOR2I(box.GetRight() + pcbnew.FromMM(20), box.GetTop() + pcbnew.FromMM(10 * i)))
    # The placer refuses two parts with one reference, for example two logos with REF**.
    seen = set()
    for i, fp in enumerate(board.GetFootprints()):
        if fp.GetReference() in seen:
            fp.SetReference(f"DUP{i}")
        seen.add(fp.GetReference())
    for track in list(board.GetTracks()):
        board.Delete(track)
    pcbnew.SaveBoard(str(path), board)
    pro = source.with_suffix(".kicad_pro")
    if pro.exists():
        path.with_suffix(".kicad_pro").write_bytes(pro.read_bytes())


if __name__ == "__main__":
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    for name in CIRCUITS:
        for back in (False, True):
            for angle in (0, 90):
                make(name, back, angle, out / f"{name}_{'back' if back else 'front'}_{angle}.kicad_pcb")
    if len(sys.argv) > 2:
        for name in PUBLIC:
            make_public(name, Path(sys.argv[2]) / f"{name}.kicad_pcb", out / f"{name}.kicad_pcb")
    print(len(list(out.glob("*.kicad_pcb"))), "boards")
