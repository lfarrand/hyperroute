# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Make the small copies of the four large-board regions that KiCad rejected (plan item 231).

Each copy keeps the pads of the real parts of one region at their real places. The other parts,
the graphics, the zones and the tracks go away. A rectangle replaces the board outline. A probe
pad stands for the rest of a net that leaves the region. The board files in bench/corpus/large
do not change.

Usage (needs KiCad 10.0.9):
  python3 tests/python/large_board_regions.py [name ...]    write tests/fixtures/large_board_regions
"""
import fnmatch
import json
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import kicad_roundtrip as rt  # noqa: E402

LARGE = ROOT / "bench" / "corpus" / "large"
FIXTURES = ROOT / "tests" / "fixtures" / "large_board_regions"

# name: (corpus board, parts, box in mm, probe pads as (net, x mm, y mm))
REGIONS = {
    "jetson-j2": ("jetson-agx-thor-baseboard", ["J2"], (219.0, 56.0, 241.0, 74.0),
                  [("Net-(D65-C)", 237.0391, 65.0), ("Net-(D65-C)", 237.0391, 72.0)]),
    "lpddr4-j1": ("lpddr4-test-board", ["J1"], (130.0, 126.0, 142.5, 138.0),
                  [("Net-(J1-SHIELD)", 134.6, 131.2)]),
    "polarfire-y5": ("polarfire-som", ["Y5", "C171"], (196.0, 141.0, 203.0, 147.0),
                     [("/Bottom Connector/PCIE.TXD0_P", 198.3, 142.9),
                      ("/Bottom Connector/PCIE.TXD0_P", 199.7, 144.7)]),
    "kintex-vdc": ("kintex-410t-devboard", ["C314", "U44", "C206", "D17"], (180.0, 176.0, 193.0, 189.0), []),
}


def _probe(pcbnew, board, index, net, x, y):
    fp = pcbnew.FOOTPRINT(board)
    fp.SetReference("P%d" % index)
    fp.Reference().SetVisible(False)
    fp.Value().SetVisible(False)
    pad = pcbnew.PAD(fp)
    pad.SetNumber("1")
    pad.SetAttribute(pcbnew.PAD_ATTRIB_SMD)
    pad.SetShape(pcbnew.PAD_SHAPE_CIRCLE)
    pad.SetSize(pcbnew.VECTOR2I_MM(0.3, 0.3))
    layers = pcbnew.LSET()
    layers.AddLayer(pcbnew.F_Cu)
    pad.SetLayerSet(layers)
    pad.SetNet(board.FindNet(net))
    fp.Add(pad)
    fp.SetPosition(pcbnew.VECTOR2I_MM(x, y))
    board.Add(fp)


def crop(name, out_dir):
    """Write <name>.kicad_pcb and <name>.kicad_pro in out_dir. Return the board path."""
    import pcbnew
    source, parts, (x0, y0, x1, y1), probes = REGIONS[name]
    src, = (LARGE / source).glob("*.kicad_pcb")
    board = pcbnew.LoadBoard(str(src))
    for item in [*board.GetTracks(), *board.GetDrawings(), *board.Zones(),
                 *(fp for fp in board.GetFootprints() if fp.GetReference() not in parts)]:
        board.Delete(item)
    for fp in board.GetFootprints():
        fp.Models().clear()
        for item in list(fp.GraphicalItems()):
            fp.Delete(item)
    for index, probe in enumerate(probes, 1):
        _probe(pcbnew, board, index, *probe)
    edge = pcbnew.PCB_SHAPE(board, pcbnew.SHAPE_T_RECT)
    edge.SetLayer(pcbnew.Edge_Cuts)
    edge.SetWidth(pcbnew.FromMM(0.05))
    edge.SetStart(pcbnew.VECTOR2I_MM(x0, y0))
    edge.SetEnd(pcbnew.VECTOR2I_MM(x1, y1))
    board.Add(edge)
    used = {pad.GetNetname() for fp in board.GetFootprints() for pad in fp.Pads()}
    for net in list(board.GetNetsByName().values()):
        if net.GetNetCode() > 0 and net.GetNetname() not in used:
            board.Delete(net)
    path = Path(out_dir) / (name + ".kicad_pcb")
    if not pcbnew.SaveBoard(str(path), board):
        raise OSError("SaveBoard failed: %s" % path)
    path.with_suffix(".kicad_prl").unlink(missing_ok=True)
    # The rules of the original project and the classes of these nets, without its editor settings.
    project = json.loads(src.with_suffix(".kicad_pro").read_text(encoding="utf-8"))
    settings, nets = project["board"]["design_settings"], project["net_settings"]
    patterns = [p for p in nets.get("netclass_patterns") or []
                if any(fnmatch.fnmatchcase(net, p["pattern"]) for net in used)]
    assigned = {net: c for net, c in (nets.get("netclass_assignments") or {}).items() if net in used}
    names = {"Default"} | {p["netclass"] for p in patterns}
    for value in assigned.values():
        names.update(value if isinstance(value, list) else [value])
    # PolarFire's classes ask for a 100 um via drill, but its rules allow 150 um and more. The
    # large-board records also correct this on their temporary copy.
    least = settings["rules"]["min_through_hole_diameter"]
    classes = [dict(c, via_drill=max(c["via_drill"], least)) if "via_drill" in c else c
               for c in nets["classes"] if c["name"] in names]
    nets = {"classes": classes, "meta": nets["meta"],
            "netclass_assignments": assigned or None, "netclass_patterns": patterns}
    small = {"board": {"design_settings": {k: settings[k] for k in ("rules", "rule_severities") if k in settings}},
             "net_settings": nets, "meta": project["meta"]}
    small["meta"]["filename"] = name + ".kicad_pro"
    path.with_suffix(".kicad_pro").write_text(json.dumps(small, indent=2) + "\n", encoding="utf-8")
    return path


def main():
    FIXTURES.mkdir(parents=True, exist_ok=True)
    for name in sys.argv[1:] or REGIONS:
        board = crop(name, FIXTURES)
        with tempfile.TemporaryDirectory() as work:
            _, dsn = rt.prepare(str(board), work)
            (FIXTURES / (name + ".dsn")).write_bytes(Path(dsn).read_bytes())
        print(name, board.stat().st_size, " ".join(rt.project_rules(str(board))))


if __name__ == "__main__":
    main()