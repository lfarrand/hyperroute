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

# Four-layer board with explicit dielectric stackup, through/blind/buried vias,
# a copper pour zone with a filled polygon, and a multi-layer keepout zone.
STACKUP_VIAS_ZONES = [
    "copper F.Cu In1.Cu In2.Cu B.Cu",
    "net SIG",
    "net GND",
    "property Stackup=4L-FR4",
    "stackup_meta 1600 ENIG yes",
    "stackup_copper F.Cu copper 35",
    "stackup_copper In1.Cu copper 17.5",
    "stackup_copper In2.Cu copper 17.5",
    "stackup_copper B.Cu copper 35",
    "stackup_dielectric dielectric 1 0 prepreg FR4 150 4.2 0.018 F.Cu In1.Cu",
    "stackup_dielectric dielectric 2 0 core FR4 1200 4.4 0.02 In1.Cu In2.Cu",
    "stackup_dielectric dielectric 3 0 prepreg FR4 150 4.2 0.018 In2.Cu B.Cu",
    "stackup_mask F.Mask Top Solder Mask LPI 15 3.8 0.02",
    "stackup_mask B.Mask Bottom Solder Mask LPI 15 3.8 0.02",
    "part J1 F.Cu 5000 7000 0",
    "pad J1 1 SIG 5000 7000 1500 1500 0 circle 800 F.Cu In1.Cu In2.Cu B.Cu",
    "pad J1 2 GND 5000 12000 1500 1500 0 circle 800 F.Cu In1.Cu In2.Cu B.Cu",
    "part U1 B.Cu 14000 7000 0",
    "pad U1 1 SIG 14000 7000 1200 600 0 rect 0 B.Cu",
    "pad U1 2 GND 14000 12000 1200 600 0 rect 0 B.Cu",
    "segment SIG F.Cu 5000 7000 10000 7000 250",
    "arc SIG In2.Cu 10000 7000 12000 5000 14000 7000 250",
    "segment GND B.Cu 5000 12000 14000 12000 300",
    "via GND through F.Cu B.Cu 8000 12000 800 400 F.Cu In1.Cu In2.Cu B.Cu",
    "via SIG blind F.Cu In1.Cu 10000 7000 600 300 F.Cu In1.Cu",
    "via SIG blind In1.Cu In2.Cu 14000 7000 500 250 In1.Cu In2.Cu",
    "zone copper GND 1 200 250 In1.Cu outline 3000,10000 19000,10000 19000,17000 3000,17000 "
    "filled 1 In1.Cu 4000,11000 18000,11000 18000,16000 4000,16000",
    "zone keepout none 0 0 250 F.Cu,In2.Cu outline 15000,12000 18000,12000 18000,15000 15000,15000 filled 0",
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

    def poly_pts(poly_set, outline_idx):
        return " ".join(
            f"{um(poly_set.CVertex(vi, outline_idx, -1).x)},{um(poly_set.CVertex(vi, outline_idx, -1).y)}"
            for vi in range(poly_set.VertexCount(outline_idx))
        )

    outlines = [(d.GetLayerName(), d.GetShape(), xy(d.GetStart()), xy(d.GetEnd()), um(d.GetWidth()))
                for d in board.GetDrawings()]
    if outlines != [("Edge.Cuts", pcbnew.SHAPE_T_RECT, "2000 3000", "20000 18000", 50)]:
        raise ValueError(f"Unexpected board outline {outlines}")
    shapes = {pcbnew.PAD_SHAPE_CIRCLE: "circle", pcbnew.PAD_SHAPE_RECT: "rect"}
    via_types = {
        pcbnew.VIATYPE_THROUGH: "through",
        pcbnew.VIATYPE_BLIND: "blind",
        pcbnew.VIATYPE_BURIED: "blind",
        pcbnew.VIATYPE_MICROVIA: "micro",
    }
    copper = list(board.GetEnabledLayers().CuStack())
    copper_names = [board.GetLayerName(layer) for layer in copper]
    yield "copper " + " ".join(copper_names)
    for name in board.GetNetsByName().keys():
        if str(name):
            yield f"net {name}"
    for key, value in board.GetProperties().items():
        yield f"property {key}={value}"
    ds = board.GetDesignSettings()
    if ds.m_HasStackup:
        yield f"stackup_present {um(ds.GetBoardThickness())}"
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
        if isinstance(track, pcbnew.PCB_VIA):
            top = track.TopLayer()
            bot = track.BottomLayer()
            top_name = board.GetLayerName(top)
            bot_name = board.GetLayerName(bot)
            ia, ib = copper_names.index(top_name), copper_names.index(bot_name)
            lo, hi = min(ia, ib), max(ia, ib)
            span = " ".join(copper_names[lo:hi + 1])
            vtype = via_types.get(track.GetViaType(), str(track.GetViaType()))
            yield (f"via {track.GetNetname()} {vtype} {top_name} {bot_name} "
                   f"{xy(track.GetPosition())} {um(track.GetWidth(top))} "
                   f"{um(track.GetDrillValue())} {span}")
            continue
        if track.GetClass() != "PCB_TRACK":
            raise ValueError(f"Unexpected copper item {track.GetClass()}")
        yield (f"segment {track.GetNetname()} {track.GetLayerName()} {xy(track.GetStart())} "
               f"{xy(track.GetEnd())} {um(track.GetWidth())}")
    for zone in board.Zones():
        is_keepout = zone.GetIsRuleArea()
        kind = "keepout" if is_keepout else "copper"
        net = zone.GetNetname() or "none"
        zlayers = [board.GetLayerName(l) for l in zone.GetLayerSet().CuStack()]
        outline = zone.Outline()
        opts = poly_pts(outline, 0) if outline.OutlineCount() else ""
        clearance = um(zone.GetLocalClearance())
        min_thick = um(zone.GetMinThickness())
        filled_parts = []
        if not is_keepout:
            for layer_id in zone.GetLayerSet().CuStack():
                fp = zone.GetFilledPolysList(layer_id)
                if fp and fp.OutlineCount():
                    lname = board.GetLayerName(layer_id)
                    for oi in range(fp.OutlineCount()):
                        filled_parts.append(f"{lname} {poly_pts(fp, oi)}")
        row = (f"zone {kind} {net} {zone.GetAssignedPriority()} {clearance} {min_thick} "
               f"{','.join(zlayers)} outline {opts} filled {len(filled_parts)}")
        if filled_parts:
            row += " " + " ".join(filled_parts)
        yield row


def native(driver, *args):
    result = subprocess.run([driver, *args], capture_output=True, text=True, timeout=30)
    if result.returncode:
        raise ValueError(f"{args}: exit {result.returncode}: {result.stderr}")
    return result.stdout.splitlines()


def kicad_expected(expected):
    has_stackup = any(r.startswith("stackup_meta ") for r in expected)
    out = [r for r in expected if not r.startswith("stackup_")]
    if has_stackup:
        meta = next(r for r in expected if r.startswith("stackup_meta ")).split()
        out.append(f"stackup_present {meta[1]}")
    return out


def check_file(driver, pcbnew, path, expected):
    compare(f"native {path.name}", expected, native(driver, "--geometry", path))
    if pcbnew is not None:
        board = pcbnew.LoadBoard(str(path))
        if board is None:
            raise ValueError(f"KiCad could not load {path}")
        compare(f"KiCad {path.name}", kicad_expected(expected), kicad_rows(pcbnew, board))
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


def check_stackup_vias_zones(driver, pcbnew=None):
    from test_native_board_checks import READBACKS

    with tempfile.TemporaryDirectory() as temp:
        source = Path(temp) / "stackup-vias-zones.kicad_pcb"
        original = (FIXTURES / "native-stackup-vias-zones.kicad_pcb").read_bytes()
        source.write_bytes(original)
        check_file(driver, pcbnew, source, STACKUP_VIAS_ZONES + ["property Revision=Initial"])
        folder = Path(temp) / "edit"
        events = native(driver, "--copies", source, folder)
        if events != READBACKS:
            raise ValueError(f"Unexpected stackup/via/zone readback report: {events}")
        if source.read_bytes() != original:
            raise ValueError("The stackup/via/zone check changed the input")
        for mode, value in enumerate(("A", "B (rev 2)", 'Label "C" \\ test')):
            expected = STACKUP_VIAS_ZONES + [f"property Revision={value}", f"zone_connect J1 1 {mode}"]
            edited = folder / f"{mode}.kicad_pcb"
            board = check_file(driver, pcbnew, edited, expected)
            if pcbnew is not None:
                # PCB_IO_KICAD_SEXPR().SaveBoard preserves properties and full stackup without a project.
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
    from test_native_board_checks import supported_kicad

    if len(sys.argv) != 2 or not supported_kicad(pcbnew.GetBuildVersion()):
        sys.exit("Use KiCad 10.0.9 and supply the path to fuzz_kicad_pcb.")
    for side in ("front", "back"):
        check_geometry(Path(sys.argv[1]).resolve(), side, pcbnew)
        print(f"{side}: native and KiCad 10.0.9 input, movement and saved file OK")
    check_layers(Path(sys.argv[1]).resolve(), pcbnew)
    print("layers: native and KiCad 10.0.9 input, three edits and saved files OK")
    check_stackup_vias_zones(Path(sys.argv[1]).resolve(), pcbnew)
    print("stackup-vias-zones: native and KiCad 10.0.9 input, three edits and saved files OK")
