#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check original board fixtures. Use KiCad only for the offline replay."""
from collections import Counter
from pathlib import Path
import subprocess
import sys
import tempfile

FIXTURES = Path(__file__).resolve().parents[1] / "fixtures"

# Board coordinates in micrometres. KiCad can save a pad angle of -90 as 270.
FIXED = [
    "copper F.Cu B.Cu",
    "net SENSE",
    "net RETURN",
    "part J1 F.Cu 5000 7000 0",
    "pad J1 1 SENSE 5000 7000 1500 1500 0 circle 800 F.Cu B.Cu",
    "pad J1 2 RETURN 5000 10000 1500 1500 0 circle 800 F.Cu B.Cu",
    "segment SENSE F.Cu 5000 7000 7000 7000 250",
]
BEFORE = {
    "front": FIXED + [
        "part U1 F.Cu 10000 8000 90",
        "pad U1 1 SENSE 10500 9000 1200 600 90 rect 0 F.Cu",
        "pad U1 2 RETURN 9500 7000 1200 600 90 rect 0 F.Cu",
    ],
    "back": FIXED + [
        "part U1 B.Cu 10000 8000 -90",
        "pad U1 1 SENSE 9500 7000 1200 600 270 rect 0 B.Cu",
        "pad U1 2 RETURN 10500 9000 1200 600 270 rect 0 B.Cu",
        "pad U1 2 RETURN 8500 9000 1200 600 270 rect 0 B.Cu",
    ],
}
AFTER = {
    "front": FIXED + [
        "part U1 F.Cu 14250 12500 90",
        "pad U1 1 SENSE 14750 13500 1200 600 90 rect 0 F.Cu",
        "pad U1 2 RETURN 13750 11500 1200 600 90 rect 0 F.Cu",
    ],
    "back": FIXED + [
        "part U1 B.Cu 14250 12500 -90",
        "pad U1 1 SENSE 13750 11500 1200 600 270 rect 0 B.Cu",
        "pad U1 2 RETURN 14750 13500 1200 600 270 rect 0 B.Cu",
        "pad U1 2 RETURN 12750 13500 1200 600 270 rect 0 B.Cu",
    ],
}

# Both arcs terminate on J1. The inner arc bends up and the back arc bends down.
LAYERS = [
    "copper F.Cu In1.Cu In2.Cu B.Cu",
    "net SENSE",
    "net RETURN",
    "property Assembly=Test (pair)",
    "part J1 F.Cu 5000 7000 0",
    "pad J1 1 SENSE 5000 7000 1500 1500 0 circle 800 F.Cu In1.Cu In2.Cu B.Cu",
    "pad J1 2 RETURN 5000 10000 1500 1500 0 circle 800 F.Cu In1.Cu In2.Cu B.Cu",
    "pad J1 3 SENSE 9000 7000 1500 1500 0 circle 800 F.Cu In1.Cu In2.Cu B.Cu",
    "pad J1 4 RETURN 9000 10000 1500 1500 0 circle 800 F.Cu In1.Cu In2.Cu B.Cu",
    "arc SENSE In1.Cu 5000 7000 7000 5000 9000 7000 250",
    "arc RETURN B.Cu 5000 10000 7000 12000 9000 10000 400",
]


def compare(stage, expected, rows):
    # A dictionary by pad number would lose one of the two U1.2 pads.
    want, got = Counter(expected), Counter(rows)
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
    copper = list(board.GetEnabledLayers().CuStack())
    yield "copper " + " ".join(board.GetLayerName(layer) for layer in copper)
    for name in board.GetNetsByName().keys():
        if str(name):
            yield f"net {name}"
    for key, value in board.GetProperties().items():
        yield f"property {key}={value}"
    for fp in board.GetFootprints():
        ref = fp.GetReference()
        yield (f"part {ref} {fp.GetLayerName()} {xy(fp.GetPosition())} "
               f"{fp.GetOrientationDegrees():g}")
        for pad in fp.Pads():
            layers = " ".join(board.GetLayerName(layer) for layer in copper
                              if pad.GetLayerSet().Contains(layer))
            mode = pad.GetLocalZoneConnection()
            if mode != pcbnew.ZONE_CONNECTION_INHERITED:
                yield f"zone_connect {ref} {pad.GetNumber()} {mode}"
            drill = pad.GetDrillSize()
            if drill.x != drill.y:
                raise ValueError(f"Unexpected slot on {ref}.{pad.GetNumber()}")
            yield (f"pad {ref} {pad.GetNumber()} {pad.GetNetname()} {xy(pad.GetPosition())} "
                   f"{xy(pad.GetSize())} {pad.GetOrientationDegrees() % 360:g} "
                   f"{shapes[pad.GetShape()]} {um(drill.x)} {layers}")
    for track in board.GetTracks():
        if isinstance(track, pcbnew.PCB_ARC):
            yield (f"arc {track.GetNetname()} {track.GetLayerName()} {xy(track.GetStart())} "
                   f"{xy(track.GetMid())} {xy(track.GetEnd())} {um(track.GetWidth())}")
            continue
        if track.GetClass() != "PCB_TRACK":
            raise ValueError(f"Unexpected copper item {track.GetClass()}")
        yield (f"segment {track.GetNetname()} {track.GetLayerName()} {xy(track.GetStart())} "
               f"{xy(track.GetEnd())} {um(track.GetWidth())}")


def native(driver, *args):
    result = subprocess.run([driver, *args], capture_output=True, text=True, timeout=30)
    if result.returncode:
        raise ValueError(f"{args}: exit {result.returncode}: {result.stderr}")
    return result.stdout.splitlines()


def check_file(driver, pcbnew, path, expected):
    compare(f"native {path.name}", expected, native(driver, "--geometry", path))
    if pcbnew is not None:
        board = pcbnew.LoadBoard(str(path))
        if board is None:
            raise ValueError(f"KiCad could not load {path}")
        compare(f"KiCad {path.name}", expected, kicad_rows(pcbnew, board))
        return board


def check_layers(driver, pcbnew=None):
    from test_native_board_checks import READBACKS

    with tempfile.TemporaryDirectory() as temp:
        source = Path(temp) / "layers.kicad_pcb"
        original = (FIXTURES / "native-layers.kicad_pcb").read_bytes()
        source.write_bytes(original)
        check_file(driver, pcbnew, source, LAYERS + ["property Revision=Initial"])
        folder = Path(temp) / "edit"
        events = native(driver, "--copies", source, folder)
        if events != READBACKS:
            raise ValueError(f"Unexpected layer readback report: {events}")
        if source.read_bytes() != original:
            raise ValueError("The layer check changed the input")
        for mode, value in enumerate(("A", "B (rev 2)", 'Label "C" \\ test')):
            expected = LAYERS + [f"property Revision={value}", f"zone_connect J1 1 {mode}"]
            edited = folder / f"{mode}.kicad_pcb"
            board = check_file(driver, pcbnew, edited, expected)
            if pcbnew is not None:
                # The project-level SaveBoard clears board properties without a project.
                saved = Path(temp) / f"saved-{mode}.kicad_pcb"
                pcbnew.PCB_IO_KICAD_SEXPR().SaveBoard(str(saved), board)
                check_file(driver, pcbnew, saved, expected)


def check_geometry(driver, side, pcbnew=None):
    with tempfile.TemporaryDirectory() as temp:
        source = Path(temp) / "original.kicad_pcb"
        original = (FIXTURES / f"native-{side}.kicad_pcb").read_bytes()
        source.write_bytes(original)
        check_file(driver, pcbnew, source, BEFORE[side])
        folder = Path(temp) / "edit"
        native(driver, "--move", source, folder)
        moved = folder / "moved.kicad_pcb"
        expected = original.replace(b"(at 10 8 ", b"(at 14.25 12.5 ", 1)
        if source.read_bytes() != original or moved.read_bytes() != expected:
            raise ValueError(f"{side}: unexpected bytes outside the U1 movement")
        board = check_file(driver, pcbnew, moved, AFTER[side])
        if pcbnew is not None:
            saved = Path(temp) / "saved.kicad_pcb"
            if not pcbnew.SaveBoard(str(saved), board, True):
                raise ValueError(f"KiCad could not save {saved}")
            check_file(driver, pcbnew, saved, AFTER[side])


if __name__ == "__main__":
    import pcbnew

    if len(sys.argv) != 2 or pcbnew.GetBuildVersion() != "10.0.9":
        sys.exit("Use KiCad 10.0.9 and supply the path to fuzz_kicad_pcb.")
    for side in ("front", "back"):
        check_geometry(Path(sys.argv[1]).resolve(), side, pcbnew)
        print(f"{side}: native and KiCad 10.0.9 input, movement and saved file OK")
    check_layers(Path(sys.argv[1]).resolve(), pcbnew)
    print("layers: native and KiCad 10.0.9 input, three edits and saved files OK")
