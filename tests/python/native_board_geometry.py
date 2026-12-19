#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check two original placement fixtures. Use KiCad only for the offline replay."""
from collections import Counter
from pathlib import Path
import subprocess
import sys
import tempfile

FIXTURES = Path(__file__).resolve().parents[1] / "fixtures"

# Board coordinates in micrometres. KiCad can save a pad angle of -90 as 270.
FIXED = [
    "part J1 F.Cu 5000 7000 0",
    "pad J1 1 SENSE 5000 7000 1500 1500 0 circle 800 F.Cu B.Cu",
    "pad J1 2 RETURN 5000 10000 1500 1500 0 circle 800 F.Cu B.Cu",
    "segment SENSE F.Cu 5000 7000 7000 7000 250",
]
BEFORE = {
    "front": [
        "part U1 F.Cu 10000 8000 90",
        "pad U1 1 SENSE 10500 9000 1200 600 90 rect 0 F.Cu",
        "pad U1 2 RETURN 9500 7000 1200 600 90 rect 0 F.Cu",
    ],
    "back": [
        "part U1 B.Cu 10000 8000 -90",
        "pad U1 1 SENSE 9500 7000 1200 600 270 rect 0 B.Cu",
        "pad U1 2 RETURN 10500 9000 1200 600 270 rect 0 B.Cu",
        "pad U1 2 RETURN 8500 9000 1200 600 270 rect 0 B.Cu",
    ],
}
AFTER = {
    "front": [
        "part U1 F.Cu 14250 12500 90",
        "pad U1 1 SENSE 14750 13500 1200 600 90 rect 0 F.Cu",
        "pad U1 2 RETURN 13750 11500 1200 600 90 rect 0 F.Cu",
    ],
    "back": [
        "part U1 B.Cu 14250 12500 -90",
        "pad U1 1 SENSE 13750 11500 1200 600 270 rect 0 B.Cu",
        "pad U1 2 RETURN 14750 13500 1200 600 270 rect 0 B.Cu",
        "pad U1 2 RETURN 12750 13500 1200 600 270 rect 0 B.Cu",
    ],
}


def compare(stage, expected, rows):
    # A dictionary by pad number would lose one of the two U1.2 pads.
    want, got = Counter(FIXED + expected), Counter(rows)
    if want != got:
        raise ValueError(f"{stage}: missing {want - got}, unexpected {got - want}")


def kicad_rows(pcbnew, board):
    def um(nm):
        if nm % 1000:
            raise ValueError(f"Expected whole micrometres, got {nm} nm")
        return nm // 1000

    def xy(point):
        return f"{um(point.x)} {um(point.y)}"

    outlines = [(d.GetLayerName(), d.GetShape(), xy(d.GetStart()), xy(d.GetEnd()), um(d.GetWidth()))
                for d in board.GetDrawings()]
    if outlines != [("Edge.Cuts", pcbnew.SHAPE_T_RECT, "2000 3000", "20000 18000", 50)]:
        raise ValueError(f"Unexpected board outline {outlines}")
    shapes = {pcbnew.PAD_SHAPE_CIRCLE: "circle", pcbnew.PAD_SHAPE_RECT: "rect"}
    for fp in board.GetFootprints():
        ref = fp.GetReference()
        yield (f"part {ref} {fp.GetLayerName()} {xy(fp.GetPosition())} "
               f"{fp.GetOrientationDegrees():g}")
        for pad in fp.Pads():
            layers = " ".join(board.GetLayerName(layer) for layer in (pcbnew.F_Cu, pcbnew.B_Cu)
                              if pad.GetLayerSet().Contains(layer))
            drill = pad.GetDrillSize()
            if drill.x != drill.y:
                raise ValueError(f"Unexpected slot on {ref}.{pad.GetNumber()}")
            yield (f"pad {ref} {pad.GetNumber()} {pad.GetNetname()} {xy(pad.GetPosition())} "
                   f"{xy(pad.GetSize())} {pad.GetOrientationDegrees() % 360:g} "
                   f"{shapes[pad.GetShape()]} {um(drill.x)} {layers}")
    for track in board.GetTracks():
        if track.GetClass() != "PCB_TRACK":
            raise ValueError(f"Unexpected copper item {track.GetClass()}")
        yield (f"segment {track.GetNetname()} {track.GetLayerName()} {xy(track.GetStart())} "
               f"{xy(track.GetEnd())} {um(track.GetWidth())}")


def check_geometry(driver, side, pcbnew=None):
    def native(*args):
        result = subprocess.run([driver, *args], capture_output=True, text=True, timeout=30)
        if result.returncode:
            raise ValueError(f"{side} {args[0]}: exit {result.returncode}: {result.stderr}")
        return result.stdout.splitlines()

    def load(path, expected):
        board = pcbnew.LoadBoard(str(path))
        if board is None:
            raise ValueError(f"KiCad could not load {path}")
        compare(f"{side} KiCad {path.name}", expected, kicad_rows(pcbnew, board))
        return board

    with tempfile.TemporaryDirectory() as temp:
        source = Path(temp) / "original.kicad_pcb"
        original = (FIXTURES / f"native-{side}.kicad_pcb").read_bytes()
        source.write_bytes(original)
        compare(f"{side} native input", BEFORE[side], native("--geometry", source))
        folder = Path(temp) / "edit"
        native("--move", source, folder)
        moved = folder / "moved.kicad_pcb"
        expected = original.replace(b"(at 10 8 ", b"(at 14.25 12.5 ", 1)
        if source.read_bytes() != original or moved.read_bytes() != expected:
            raise ValueError(f"{side}: unexpected bytes outside the U1 movement")
        compare(f"{side} native edit", AFTER[side], native("--geometry", moved))
        if pcbnew is not None:
            load(source, BEFORE[side])
            board = load(moved, AFTER[side])
            saved = Path(temp) / "saved.kicad_pcb"
            if not pcbnew.SaveBoard(str(saved), board, True):
                raise ValueError(f"KiCad could not save {saved}")
            load(saved, AFTER[side])
            compare(f"{side} native after KiCad", AFTER[side], native("--geometry", saved))


if __name__ == "__main__":
    import pcbnew

    if len(sys.argv) != 2 or pcbnew.GetBuildVersion() != "10.0.9":
        sys.exit("Use KiCad 10.0.9 and supply the path to fuzz_kicad_pcb.")
    for side in ("front", "back"):
        check_geometry(Path(sys.argv[1]).resolve(), side, pcbnew)
        print(f"{side}: native and KiCad 10.0.9 input, movement and saved file OK")
