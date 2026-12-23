#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Make the USB-C board with a series protection switch (plan item 203).

Use the Python of KiCad 10:
  python3 make_board.py place OUT.kicad_pcb          write the placed board, without tracks
  python3 make_board.py pour ROUTED.kicad_pcb OUT    add and fill the ground pours of the routed board
README.md gives the full procedure.
"""
import json
import os
import sys

import pcbnew

FOOTPRINTS = os.environ.get("KICAD10_FOOTPRINT_DIR", "/usr/share/kicad/footprints")
R0402 = ("Resistor_SMD", "R_0402_1005Metric")
C0402 = ("Capacitor_SMD", "C_0402_1005Metric")
C0603 = ("Capacitor_SMD", "C_0603_1608Metric")

# The pin maps are from the TI data sheet SLVSEL8 (June 2018) and the onsemi data sheet FUSB302B/D.
U1 = {"1": "USB_DP_C", "2": "USB_DM_C", "3": "VBIAS", "4": "CC1_C", "5": "CC2_C", "6": "CC2_C", "7": "CC1_C",
      "8": "GND", "9": "FLT_N", "10": "+3V3", "11": "CC2", "12": "CC1", "13": "GND", "14": "USB_DM", "15": "USB_DP",
      "16": "GND", "17": "GND", "18": "GND", "19": "USB_DM_C", "20": "USB_DP_C", "21": "GND"}
U2 = {"1": "CC2", "2": "VBUS", "3": "+3V3", "4": "+3V3", "5": "INT_N", "6": "SCL", "7": "SDA", "8": "GND", "9": "GND",
      "10": "CC1", "11": "CC1", "12": "+3V3", "13": "+3V3", "14": "CC2", "15": "GND"}
J1 = {"A1": "GND", "A4": "VBUS", "A5": "CC1_C", "A6": "USB_DP_C", "A7": "USB_DM_C", "A9": "VBUS", "A12": "GND",
      "B1": "GND", "B4": "VBUS", "B5": "CC2_C", "B6": "USB_DP_C", "B7": "USB_DM_C", "B9": "VBUS", "B12": "GND", "SH": "GND"}
J2 = {"1": "VBUS", "2": "GND", "3": "+3V3", "4": "SDA", "5": "SCL", "6": "INT_N", "7": "FLT_N", "8": "USB_DP",
      "9": "USB_DM", "10": "GND"}

# Reference, footprint, value, x and y in mm, angle, nets, and the DNP attribute.
PARTS = [
    ("J1", ("Connector_USB", "USB_C_Receptacle_HRO_TYPE-C-31-M-12"), "TYPE-C-31-M-12", 103.65, 113.5, 270, J1, False),
    ("U1", ("Package_DFN_QFN", "WQFN-20-1EP_3x3mm_P0.4mm_EP1.7x1.7mm_ThermalVias"), "TPD6S300A", 115, 113.5, 0, U1, False),
    ("U2", ("Package_DFN_QFN", "WQFN-14-1EP_2.5x2.5mm_P0.5mm_EP1.45x1.45mm_ThermalVias"), "FUSB302BMPX", 124, 113.5, 0, U2,
     False),
    ("J2", ("Connector_PinHeader_2.54mm", "PinHeader_1x10_P2.54mm_Vertical"), "HOST", 134, 102.07, 0, J2, False),
    ("C1", C0402, "100n 50V", 111.5, 113.5, 180, {"1": "VBIAS", "2": "GND"}, False),
    ("C2", C0402, "1u 10V", 117.6, 116.6, 0, {"1": "+3V3", "2": "GND"}, False),
    ("C3", C0402, "100n 10V", 120.9, 113.2, 90, {"1": "+3V3", "2": "GND"}, False),
    ("C4", C0402, "1u 10V", 119.8, 110.6, 90, {"1": "+3V3", "2": "GND"}, False),
    ("C5", C0402, "330p 50V", 124.8, 109.2, 0, {"1": "CC1", "2": "GND"}, False),
    ("C6", C0402, "330p 50V", 119.2, 119.0, 0, {"1": "CC2", "2": "GND"}, False),
    ("C7", C0603, "1u 50V", 109.6, 104.2, 0, {"1": "VBUS", "2": "GND"}, False),
    ("C8", C0603, "10u 10V", 124.6, 106.8, 0, {"1": "+3V3", "2": "GND"}, False),
    ("R1", R0402, "4k7", 129.5, 109.7, 0, {"1": "SDA", "2": "+3V3"}, False),
    ("R2", R0402, "4k7", 129.5, 112.2, 0, {"1": "SCL", "2": "+3V3"}, False),
    ("R3", R0402, "4k7", 129.5, 114.8, 0, {"1": "INT_N", "2": "+3V3"}, False),
    ("R4", R0402, "10k", 129.5, 117.4, 0, {"1": "FLT_N", "2": "+3V3"}, False),
    # The two bypass parts. The correct assembly does not have them.
    ("R5", R0402, "0R", 115, 119.0, 0, {"1": "CC2_C", "2": "CC2"}, True),
    ("R6", R0402, "0R", 115, 108.6, 0, {"1": "USB_DP_C", "2": "USB_DP"}, True),
]
X0, Y0, X1, Y1 = 100.0, 100.0, 137.0, 127.0


def mm(x, y):
    return pcbnew.VECTOR2I_MM(x, y)


def place(path):
    board = pcbnew.CreateEmptyBoard()
    board.SetCopperLayerCount(2)
    nets = {}
    for name in sorted({n for p in PARTS for n in p[6].values()}):
        nets[name] = pcbnew.NETINFO_ITEM(board, name)
        board.Add(nets[name])
    for ref, (lib, name), value, x, y, angle, pins, dnp in PARTS:
        fp = pcbnew.FootprintLoad(os.path.join(FOOTPRINTS, lib + ".pretty"), name)
        if fp is None:
            sys.exit(f"error: no footprint {lib}:{name}")
        fp.SetFPID(pcbnew.LIB_ID(lib, name))
        fp.SetReference(ref)
        fp.SetValue(value)
        fp.SetPosition(mm(x, y))
        fp.SetOrientationDegrees(angle)
        fp.SetDNP(dnp)
        if ref == "J2":
            fp.Reference().SetPosition(mm(x - 2.6, y))
        unused = set(pins)
        for pad in fp.Pads():
            if pad.GetNumber() in pins:
                pad.SetNet(nets[pins[pad.GetNumber()]])
                unused.discard(pad.GetNumber())
        if unused:
            sys.exit(f"error: {ref} has no pad {sorted(unused)}")
        board.Add(fp)
    edge = pcbnew.PCB_SHAPE(board, pcbnew.SHAPE_T_RECT)
    edge.SetStart(mm(X0, Y0))
    edge.SetEnd(mm(X1, Y1))
    edge.SetLayer(pcbnew.Edge_Cuts)
    edge.SetWidth(pcbnew.FromMM(0.1))
    board.Add(edge)
    if not pcbnew.SaveBoard(path, board):
        sys.exit(f"error: cannot write {path}")
    base = {"clearance": 0.15, "via_diameter": 0.5, "via_drill": 0.25, "diff_pair_width": 0.2, "diff_pair_gap": 0.2}
    project = {
        "board": {"design_settings": {"rules": {"min_clearance": 0.15, "min_track_width": 0.15, "min_via_diameter": 0.5,
                                                "min_through_hole_diameter": 0.2, "min_hole_clearance": 0.2,
                                                "min_copper_edge_clearance": 0.3}}},
        "net_settings": {
            "classes": [dict(base, name="Default", track_width=0.15), dict(base, name="Power", track_width=0.25)],
            "netclass_patterns": [{"netclass": "Power", "pattern": "VBUS"}, {"netclass": "Power", "pattern": "+3V3"}],
        },
    }
    with open(os.path.splitext(path)[0] + ".kicad_pro", "w", encoding="utf-8", newline="\n") as f:
        json.dump(project, f, indent=2)
        f.write("\n")


def pour(routed, path):
    board = pcbnew.LoadBoard(routed)
    for layer in (pcbnew.F_Cu, pcbnew.B_Cu):
        zone = pcbnew.ZONE(board)
        zone.SetLayer(layer)
        zone.SetNet(board.FindNet("GND"))
        zone.SetLocalClearance(pcbnew.FromMM(0.2))
        zone.SetMinThickness(pcbnew.FromMM(0.2))
        zone.SetPadConnection(pcbnew.ZONE_CONNECTION_FULL)
        outline = zone.Outline()
        outline.NewOutline()
        for x, y in ((X0, Y0), (X1, Y0), (X1, Y1), (X0, Y1)):
            outline.Append(mm(x, y))
        board.Add(zone)
    board.BuildConnectivity()
    if not pcbnew.ZONE_FILLER(board).Fill(board.Zones()):
        sys.exit("error: KiCad did not fill the zones")
    if not pcbnew.SaveBoard(path, board):
        sys.exit(f"error: cannot write {path}")


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "place":
        place(sys.argv[2])
    elif len(sys.argv) == 4 and sys.argv[1] == "pour":
        pour(sys.argv[2], sys.argv[3])
    else:
        sys.exit(__doc__)
