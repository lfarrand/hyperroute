# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check a routed StickHub board against its KiCad 10.0.8 fresh-fill reference."""
import sys
from itertools import combinations
from pathlib import Path


def check(board_path, reference):
    import pcbnew

    groups = [line.split() for line in reference.splitlines()
              if line.strip() and not line.startswith("#")]
    expected = {uid for group in groups for uid in group}
    if len(expected) != 87 or sum(map(len, groups)) != len(expected):
        raise ValueError("Expected 87 distinct GND pads in the reference")

    board = pcbnew.LoadBoard(str(board_path))
    zones = [z for z in board.Zones() if z.GetNetname() == "GND"
             and z.GetLayerSet().Contains(pcbnew.B_Cu)]
    if len(zones) != 1:
        raise ValueError("Expected one retained B.Cu GND zone")
    if not pcbnew.ZONE_FILLER(board).Fill(board.Zones()):
        raise RuntimeError("KiCad could not refill the zones")
    if not board.BuildConnectivity():
        raise RuntimeError("KiCad could not build connectivity")
    pads = {p.m_Uuid.AsString(): p for p in board.GetPads() if p.GetNetname() == "GND"}
    if expected != pads.keys():
        raise ValueError("GND pad IDs differ from the reference")

    connectivity = board.GetConnectivity()
    peers = {uid: {item.m_Uuid.AsString() for item in connectivity.GetConnectedItems(pad)}
             for uid, pad in pads.items()}
    lost = [(a, b) for group in groups for a, b in combinations(group, 2)
            if b not in peers[a]]
    print(f"{len(lost)} previously connected GND pad pairs lost")
    for pair in lost[:5]:
        print(" / ".join(f"{pads[u].GetParentFootprint().GetReference()}-"
                         f"{pads[u].GetNumber()} ({u})" for u in pair))
    return not lost


if __name__ == "__main__":
    fixture = Path(__file__).with_name("stickhub-gnd-groups.txt")
    sys.exit(0 if check(sys.argv[1], fixture.read_text(encoding="ascii")) else 1)
