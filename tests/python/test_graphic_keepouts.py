#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Regression tests for footprint copper and solder-mask graphic obstacles (step 15).

Offline tests cover real-geometry extraction, hollow polygon fracturing, solder-mask clearance
rules, AllowSolderMaskBridges and single-net mask ownership semantics, hidden/irrelevant layers,
and Specctra keepout injection without requiring KiCad.

Live tests (mandatory when KR_REQUIRE_LIVE=1) exercise full KiCad 10 + HyperRoute round trips
through both prepare() and the shared IPC/SWIG plugin export path (hr_bridge.py ->
export_for_routing(keep_pours=True)) on clean-room synthetic boards covering:
  - avoidable copper crossings / actual shorts on F.Cu and B.Cu (#92 case1a, #96 RP1-RP3),
  - valid outer-corner approaches on B.Cu/B.Mask and F.Cu/F.Mask NC jumpers (#96 RP1-RP3),
  - AllowSolderMaskBridges jumper and single-net mask opening semantics,
  - pad-enclosed <no net> copper graphics (#92 case1b: open with diagnostic when no legal layer
    exists vs routed on B.Cu when a legal through-hole alternative layer exists),
  - disconnected real-geometry graphics (L-shape/hollow, not bounding box) and via behavior,
  - irrelevant non-copper/non-mask layers.
"""
import collections
import contextlib
import hashlib
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "kicad_plugin", "hyperroute_ipc"))

import hr_bridge  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402

try:
    import pcbnew  # noqa: F401
    HAVE_PCBNEW = True
except Exception:  # noqa: BLE001
    HAVE_PCBNEW = False


def _find_kicad_cli():
    exe = shutil.which("kicad-cli")
    if exe:
        return exe
    for cand in (r"C:\Program Files\KiCad\10.0\bin\kicad-cli.exe", r"C:\Program Files\KiCad\bin\kicad-cli.exe"):
        if os.path.isfile(cand):
            return cand
    return None


KICAD_CLI = _find_kicad_cli()
HAVE_KICAD = HAVE_PCBNEW and KICAD_CLI is not None
ROUTER = os.environ.get("KR_ROUTER", "")
REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"


def _live_missing():
    if not HAVE_KICAD:
        return "KiCad pcbnew and kicad-cli are required"
    if not ROUTER or not os.path.exists(ROUTER):
        return "KR_ROUTER is not set to a router binary"
    return None


# ---- Minimal pcbnew stubs for offline coverage ----

class _Box:
    def __init__(self, x0, y0, x1, y1):
        self.x0, self.y0, self.x1, self.y1 = [n * 1000 for n in (x0, y0, x1, y1)]

    def GetLeft(self): return self.x0
    def GetRight(self): return self.x1
    def GetTop(self): return self.y0
    def GetBottom(self): return self.y1
    def Collide(self, other, clearance): return kr._boxes_overlap(self, other, clearance)
    def GetWidth(self): return self.x1 - self.x0
    def GetHeight(self): return self.y1 - self.y0


class _LayerSet:
    def __init__(self, layers, cu=None):
        self._layers = list(layers)
        self._cu = list(layers if cu is None else cu)

    def Seq(self): return list(self._layers)
    def CuStack(self): return list(self._cu)


class _Chain:
    def __init__(self, pts): self._pts = list(pts)
    def PointCount(self): return len(self._pts)
    def CPoint(self, i): return type("P", (), {"x": self._pts[i][0], "y": self._pts[i][1]})()


class _PolySet:
    def __init__(self):
        self.outlines = []  # [(outer, [holes])]
        self.fractured = False

    def OutlineCount(self): return len(self.outlines)
    def Outline(self, i): return _Chain(self.outlines[i][0])
    def HoleCount(self, i): return len(self.outlines[i][1])

    def Fracture(self):
        self.fractured = True
        self.outlines = [(o, []) for o, _ in self.outlines]


class _ShapeItem:
    def __init__(self, layers, box, polys=None, holes=(), visible=True, with_transform=True):
        self._layers = layers
        self._box = box
        self._polys = polys
        self._holes = holes
        self._visible = visible
        if with_transform:
            self.TransformShapeToPolygon = self._transform

    def GetLayerSet(self): return _LayerSet(self._layers)
    def GetEffectiveShape(self, layer): return self._box
    def GetBoundingBox(self): return self._box
    def IsVisible(self): return self._visible

    def GetSolderMaskExpansion(self): return self._expansion

    def _transform(self, ps, layer, clearance, err, mode):
        if self._polys is None:
            b = self._box
            pts = [(b.x0, b.y0), (b.x1, b.y0), (b.x1, b.y1), (b.x0, b.y1)]
            ps.outlines.append((pts, list(self._holes)))
        else:
            for p in self._polys:
                ps.outlines.append((list(p), list(self._holes)))


class _Pad:
    def __init__(self, layers, box, net_name, net_code=None):
        self._layers = layers
        self._box = box
        self._net = net_name
        self._code = (1 if net_name else 0) if net_code is None else net_code

    def GetLayerSet(self): return _LayerSet(self._layers, self._layers)
    def GetEffectiveShape(self, layer): return self._box
    def GetBoundingBox(self): return self._box
    def GetNetname(self): return self._net
    def GetNetCode(self): return self._code
    def GetLocalClearance(self): return None
    def HasHole(self): return False
    def GetAttribute(self): return 1  # an SMD pad


class _Footprint:
    def __init__(self, ref, pads=(), graphics=(), allow_smb=False, local_mask=None, ref_text=None, val_text=None):
        self._ref = ref
        self._pads = list(pads)
        self._graphics = list(graphics)
        self._allow_smb = allow_smb
        self._local_mask = local_mask
        self._ref_text = ref_text or _ShapeItem([], _Box(0, 0, 0, 0), visible=False)
        self._val_text = val_text or _ShapeItem([], _Box(0, 0, 0, 0), visible=False)

    def GetReference(self): return self._ref
    def Pads(self): return list(self._pads)
    def GraphicalItems(self): return list(self._graphics)
    def Reference(self): return self._ref_text
    def Value(self): return self._val_text
    def GetFields(self): return [self._ref_text, self._val_text]
    def AllowSolderMaskBridges(self): return self._allow_smb
    def GetLocalSolderMaskMargin(self): return self._local_mask


class _ZoneOutline:
    def __init__(self): self.rings = []
    def NewOutline(self): self.rings.append([])
    def Append(self, x, y): self.rings[-1].append((x, y))


class _Zone:
    def __init__(self, board):
        self.m_Uuid = type("Id", (), {"AsString": lambda obj: str(id(obj))})()
        self._board = board
        self._name = ""
        self._layer = 0
        self._rule = False
        self._no_tracks = False
        self._no_vias = False
        self._no_pads = False
        self._no_fps = False
        self._outline = _ZoneOutline()

    def SetIsRuleArea(self, v): self._rule = v
    def GetIsRuleArea(self): return self._rule
    def SetDoNotAllowTracks(self, v): self._no_tracks = v
    def GetDoNotAllowTracks(self): return self._no_tracks
    def SetDoNotAllowVias(self, v): self._no_vias = v
    def GetDoNotAllowVias(self): return self._no_vias
    def SetDoNotAllowPads(self, v): self._no_pads = v
    def SetDoNotAllowFootprints(self, v): self._no_fps = v
    def SetLayer(self, l): self._layer = l
    def SetZoneName(self, n): self._name = n
    def GetZoneName(self): return self._name
    def Outline(self): return self._outline


class _Board:
    LAYER_NAMES = {0: "F.Cu", 2: "B.Cu", 1: "F.Mask", 3: "B.Mask", 5: "F.SilkS", 25: "Edge.Cuts"}

    def __init__(self, drawings=(), footprints=(), mask_exp=50000, mask_to_cu=0, allow_fp_smb=False, copper_clearance=0):
        self._drawings = list(drawings)
        self._footprints = list(footprints)
        for item in self._drawings:
            item._expansion = mask_exp
        for fp in self._footprints:
            for item in fp.GraphicalItems() + [fp.Reference(), fp.Value()]:
                item._expansion = mask_exp if fp._local_mask is None else fp._local_mask
        self._zones = []
        self._ds = type("DS", (), {
            "m_MinClearance": copper_clearance,
            "GetSmallestClearanceValue": lambda self: copper_clearance,
            "m_SolderMaskExpansion": mask_exp,
            "m_HoleClearance": 250000,
            "m_TentViasFront": True, "m_TentViasBack": True,
            "m_SolderMaskMinWidth": 0,
            "m_SolderMaskToCopperClearance": mask_to_cu,
            "m_AllowSoldermaskBridgesInFPs": allow_fp_smb,
        })()

    def GetFileName(self): return ""
    def GetTracks(self): return []
    def GetDrawings(self): return list(self._drawings)
    def GetFootprints(self): return list(self._footprints)
    def GetPads(self): return [pad for footprint in self._footprints for pad in footprint.Pads()]
    def GetEnabledLayers(self): return _LayerSet([0, 2])
    def GetDesignSettings(self): return self._ds
    def GetLayerName(self, l): return self.LAYER_NAMES[l]
    def Zones(self): return list(self._zones)
    def Add(self, z): self._zones.append(z)
    def Delete(self, z): self._zones.remove(z)


class _Pcbnew:
    PAD_ATTRIB_NPTH = 3
    class PCB_TEXT:
        pass

    F_Cu = 0
    B_Cu = 2
    F_Mask = 1
    B_Mask = 3
    F_SilkS = 5
    ERROR_OUTSIDE = "outside"
    SHAPE_POLY_SET = _PolySet
    ZONE = _Zone

    @staticmethod
    def IsCopperLayer(l):
        return l in (0, 2)

    @staticmethod
    def ExportSpecctraDSN(board, path):
        with open(path, "w", encoding="utf-8") as f:
            f.write("(pcb test\n  (structure\n    (layer F.Cu)\n    (layer B.Cu)\n  )\n)\n")
        return True


class OfflineGraphicKeepouts(unittest.TestCase):
    def test_noswig_jumper_mask_line_uses_board_expansion(self):
        # Item 384. Both pads touch the line, so neither net can enter the opening.
        for side in ("F", "B"):
            for expansion, allowed in [(0.05, False), (0, False), (0.05, True)]:
                with self.subTest(side=side, expansion=expansion, allowed=allowed):
                    body = _nc_jumper_fp("RP1", 100, 98, side, (1, "A"), (2, "B"), allow_smb=allowed)
                    board = _board_shell(["", "A", "B"], body, pad_mask=expansion)
                    # Isolate the line from the change to via defaults in item 327.
                    board = board.replace("(setup", "(setup (tenting (front yes) (back yes))")
                    dsn = kr._noswig().export_dsn_text(board, "jumper.dsn")
                    self.assertIn(f'"kr_graphic|copper|RP1|{side}.Cu"', dsn)
                    masks = [line for line in dsn.splitlines() if "kr_graphic|mask|" in line]
                    if allowed:
                        self.assertEqual(masks, [])
                    else:
                        line, = masks
                        self.assertIn(f'"kr_graphic|mask|RP1|{side}.Mask" (polygon {side}.Cu ', line)
                        self.assertIn(f'(rule (clearance {expansion * 1000:g}))', line)

    def test_keepout_line_formatting_and_label_cleaning(self):
        self.assertEqual(kr._clean_label_part('R|1\n"A"'), "R_1_A_")
        pts = [(0, 0), (1000000, 0), (1000000, 500000)]
        self.assertEqual(
            kr.dsn_keepout_line("keepout", "B.Cu", pts, name="kr_graphic|mask|RP1|B.Mask", clearance_um=50.0),
            '    (keepout "kr_graphic|mask|RP1|B.Mask" (polygon B.Cu 0  0 0  1000 0  1000 -500  0 0) (rule (clearance 50)))',
        )
        self.assertEqual(
            kr.dsn_keepout_line("keepout", "F.Cu", pts, name="kr_graphic|copper|U2|F.Cu"),
            '    (keepout "kr_graphic|copper|U2|F.Cu" (polygon F.Cu 0  0 0  1000 0  1000 -500  0 0))',
        )

    def test_isolated_stickhub_logo_uses_a_copper_clearance_bounding_box(self):
        box = _Box(10, 20, 14, 23)
        logo = _ShapeItem([3], box, polys=[[(10000, 20000), (14000, 20000), (10000, 23000)]])
        board = _Board(footprints=[_Footprint("LOGO1", graphics=[logo])],
                       mask_exp=0, copper_clearance=200000)
        entry, = kr.graphic_keepouts(_Pcbnew, board)
        self.assertEqual(kr._graphic_keepout_id(entry), "kr_graphic|copper|LOGO1|B.Mask")
        self.assertEqual(entry["polygons"], [[(10000, 20000), (14000, 20000), (14000, 23000), (10000, 23000)]])
        self.assertIsNone(entry["clearance_um"])
        self.assertFalse(entry["claimable"])

    def test_mask_near_fixed_copper_keeps_exact_outline_and_mask_clearance(self):
        triangle = [(0, 0), (1000000, 0), (0, 1000000)]
        aperture = _ShapeItem([3], _Box(0, 0, 1000, 1000), polys=[triangle])
        # No net is exposed, but a fixed pad on this copper face is 100 µm away.
        pad = _Pad([2], _Box(1100, 0, 1300, 200), "")
        board = _Board(drawings=[aperture], footprints=[_Footprint("P1", pads=[pad])],
                       mask_exp=50000, copper_clearance=200000)
        entry, = kr.graphic_keepouts(_Pcbnew, board)
        self.assertEqual(kr._graphic_keepout_id(entry), "kr_graphic|mask|board|B.Mask|claim")
        self.assertEqual(entry["polygons"], [triangle])
        self.assertEqual(entry["clearance_um"], 50.0)

    def test_copper_and_mask_extraction_semantics(self):
        # 1) Jumper RP1 on B.Cu: pad-touching copper poly + B.Mask line across two nets -> both emitted,
        #    mask gets 50 um clearance and allowed_net=None (2 nets).
        rp1 = _Footprint(
            "RP1",
            pads=[_Pad([2], _Box(0, 0, 1000, 1000), "NET_A"), _Pad([2], _Box(1500, 0, 2500, 1000), "NET_B")],
            graphics=[
                _ShapeItem([2], _Box(800, 200, 1700, 800)),  # B.Cu fp_poly touching pads
                _ShapeItem([3], _Box(500, 100, 2000, 900)),  # B.Mask spanning both nets
                _ShapeItem([5], _Box(0, 0, 2500, 1000)),     # F.SilkS irrelevant layer
                _ShapeItem([2], _Box(0, 0, 500, 500), visible=False),  # hidden item skipped
            ],
        )
        # 2) Single-net F.Mask opening on U1 (touching only GND pad) -> allowed_net="GND",
        #    local mask margin 80 um > board 50 um -> tightened to 80 um.
        u1 = _Footprint(
            "U1",
            pads=[_Pad([0], _Box(5000, 5000, 7000, 7000), 'G"ND')],
            graphics=[_ShapeItem([1], _Box(5200, 5200, 6800, 6800))],
            local_mask=80000,
        )
        # 3) Single-net pad + overlapping <no net> copper graphic on F.Cu -> net-zero copper cannot form a mask bridge.
        u2 = _Footprint(
            "U2",
            pads=[_Pad([0], _Box(9000, 9000, 10000, 10000), "NET_X")],
            graphics=[
                _ShapeItem([0], _Box(8900, 8900, 10100, 10100)),
                _ShapeItem([1], _Box(8900, 8900, 10100, 10100)),
            ],
        )
        # 4) Single-net pad + <no net> pad in same mask opening -> net-zero pads cannot form a mask bridge.
        u3 = _Footprint(
            "U3",
            pads=[_Pad([0], _Box(12000, 12000, 13000, 13000), "NET_Y"),
                  _Pad([0], _Box(12500, 12500, 13500, 13500), "", net_code=0)],
            graphics=[_ShapeItem([1], _Box(12000, 12000, 13500, 13500))],
        )
        # 5) Footprint with AllowSolderMaskBridges=True: mask graphic skipped, copper graphic still kept!
        jp_allow = _Footprint(
            "JP_OK",
            pads=[_Pad([2], _Box(15000, 0, 16000, 1000), "A"), _Pad([2], _Box(16200, 0, 17200, 1000), "B")],
            graphics=[
                _ShapeItem([3], _Box(15000, 0, 17200, 1000)),
                _ShapeItem([2], _Box(15800, 200, 16400, 800)),
            ],
            allow_smb=True,
        )
        # 6) Hollow board drawing (with hole -> Fractured) + bbox-only stub fallback + empty bbox stub.
        board = _Board(
            drawings=[
                _ShapeItem([0], _Box(20000, 0, 22000, 2000), holes=[[(20500, 500), (21500, 500), (21500, 1500)]]),
                _ShapeItem([1], _Box(24000, 0, 25000, 1000), with_transform=False),
                _ShapeItem([0], _Box(0, 0, 0, 0), with_transform=False),
                _ShapeItem([0], _Box(0, 0, 1000, 1000), polys=[]),
            ],
            footprints=[rp1, u1, u2, u3, jp_allow],
            mask_exp=50000,
        )
        entries = kr.graphic_keepouts(_Pcbnew, board)
        summary = [(e["kind"], e["ref"], e["source_layer_name"], e["clearance_um"], e["allowed_net"]) for e in entries]
        self.assertEqual(summary, [
            ("copper", "", "F.Cu", None, None),
            ("copper", "", "F.Mask", None, None),
            ("mask", "", "F.Mask", 50.0, None),
            ("copper", "RP1", "B.Cu", None, None),
            ("mask", "RP1", "B.Mask", 50.0, None),
            ("mask", "U1", "F.Mask", 80.0, 'G"ND'),
            ("copper", "U2", "F.Cu", None, None),
            ("mask", "U2", "F.Mask", 50.0, "NET_X"),
            ("mask", "U3", "F.Mask", 50.0, "NET_Y"),
            ("copper", "JP_OK", "B.Cu", None, None),
        ])
        # The isolated F.Mask opening gets both the copper guard and its own mask clearance.
        # RP1 spans two nets and stays closed; an opening exposing one net belongs to it.
        self.assertEqual([e["claimable"] for e in entries],
                         [False] * 10)
        self.assertEqual(kr._graphic_keepout_id(entries[1]), "kr_graphic|copper|board|F.Mask")
        self.assertEqual(kr._graphic_keepout_id(entries[4]), "kr_graphic|mask|RP1|B.Mask")
        # Verify single-net hex encodes double-quote as two apostrophes to match ExportSpecctraDSN
        u1_id = kr._graphic_keepout_id(entries[5])
        self.assertEqual(u1_id, "kr_graphic|mask|U1|F.Mask|net=" + "G''ND".encode("utf-8").hex())

        # Verify add_graphic_keepouts adds TMP_KEEPOUT zones and export_dsn replaces them with exact DSN lines
        self.assertEqual(kr.add_graphic_keepouts(_Pcbnew, board), 10)
        self.assertEqual(len(board.Zones()), 10)
        with tempfile.TemporaryDirectory() as td:
            dsn = os.path.join(td, "out.dsn")
            kr.export_dsn(_Pcbnew, board, dsn)
            self.assertEqual(board.Zones(), [])
            with open(dsn, encoding="utf-8") as f:
                text = f.read()
            self.assertIn('(keepout "kr_graphic|copper|RP1|B.Cu"', text)
            self.assertIn('(keepout "kr_graphic|mask|RP1|B.Mask"', text)
            self.assertIn("(rule (clearance 50))", text)
            self.assertIn('(keepout "' + u1_id + '"', text)
            self.assertIn('(keepout "kr_graphic|mask|board|F.Mask"', text)
            self.assertIn('(keepout "kr_graphic|mask|RP1|B.Mask" ', text)
            self.assertIn("(rule (clearance 80))", text)
            self.assertNotIn("JP_OK|B.Mask", text)
            self.assertIn("JP_OK|B.Cu", text)
            # Calling export_dsn without TMP_KEEPOUT zones injects nothing extra
            dsn2 = os.path.join(td, "out2.dsn")
            kr.export_dsn(_Pcbnew, board, dsn2)
            with open(dsn2, encoding="utf-8") as f:
                self.assertNotIn("kr_graphic", f.read())

    def test_board_wide_bridge_permission_still_protects_against_routed_tracks(self):
        fp = _Footprint(
            "RP1",
            pads=[_Pad([2], _Box(0, 0, 1000, 1000), "A")],
            graphics=[_ShapeItem([3], _Box(0, 0, 1000, 1000)), _ShapeItem([2], _Box(0, 0, 1000, 1000))],
        )
        board = _Board(drawings=[_ShapeItem([1], _Box(5000, 0, 6000, 1000))], footprints=[fp], allow_fp_smb=True)
        entries = kr.graphic_keepouts(_Pcbnew, board)
        self.assertEqual([(e["kind"], e["ref"]) for e in entries], [("copper", ""), ("mask", ""), ("mask", "RP1"), ("copper", "RP1")])

    def test_visible_copper_text_remains_a_separate_no_net_obstacle(self):
        fp = _Footprint(
            "U1",
            pads=[_Pad([0], _Box(0, 0, 2000, 2000), "GND")],
            graphics=[_ShapeItem([1], _Box(0, 0, 2000, 2000))],
            ref_text=_ShapeItem([0], _Box(500, 500, 1000, 1000), visible=True),
        )
        board = _Board(footprints=[fp], mask_to_cu=60000, mask_exp=20000)
        entries = kr.graphic_keepouts(_Pcbnew, board)
        mask_entry = next(e for e in entries if e["kind"] == "mask")
        self.assertEqual(mask_entry["clearance_um"], 80.0)
        self.assertEqual(mask_entry["allowed_net"], "GND")
        self.assertTrue(any(e["kind"] == "copper" and e["allowed_net"] is None for e in entries))


# ---- Clean-room synthetic KiCad boards for live round-trip verification ----

def _board_shell(nets, body, pad_mask=0.05, min_w=0.25, allow_smb="no", w=20, h=16):
    net_lines = "\n".join(f'\t(net {i} "{name}")' for i, name in enumerate(nets))
    return f"""(kicad_pcb
\t(version 20260206)
\t(generator "pcbnew")
\t(generator_version "10.0")
\t(general (thickness 1.6) (legacy_teardrops no))
\t(paper "A4")
\t(layers
\t\t(0 "F.Cu" signal)
\t\t(2 "B.Cu" signal)
\t\t(1 "F.Mask" user)
\t\t(3 "B.Mask" user)
\t\t(13 "F.Paste" user)
\t\t(15 "B.Paste" user)
\t\t(5 "F.SilkS" user "F.Silkscreen")
\t\t(7 "B.SilkS" user "B.Silkscreen")
\t\t(25 "Edge.Cuts" user)
\t\t(31 "F.CrtYd" user "F.Courtyard")
\t\t(29 "B.CrtYd" user "B.Courtyard")
\t\t(35 "F.Fab" user)
\t\t(33 "B.Fab" user)
\t\t(17 "Dwgs.User" user "User.Drawings")
\t)
\t(setup
\t\t(pad_to_mask_clearance {pad_mask})
\t\t(solder_mask_min_width {min_w})
\t\t(allow_soldermask_bridges_in_footprints {allow_smb})
\t)
{net_lines}
\t(gr_rect (start 90 90) (end {90 + w} {90 + h})
\t\t(stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts")
\t\t(uuid "f0000001-0000-4000-8000-000000000001"))
{body}
)
"""


def _pad_fp(ref, x, y, net_id, net_name, side="F", kind="smd", uid="10"):
    cu = f"{side}.Cu"
    mk = f"{side}.Mask"
    if kind == "tht":
        pad = (f'\t\t(pad "1" thru_hole circle (at 0 0) (size 1.4 1.4) (drill 0.7) '
               f'(layers "*.Cu" "*.Mask") (net {net_id} "{net_name}") '
               f'(uuid "f0000001-0000-4000-8000-000000000{uid}2"))')
    else:
        pad = (f'\t\t(pad "1" smd rect (at 0 0) (size 1.0 1.0) '
               f'(layers "{cu}" "{mk}") (net {net_id} "{net_name}") '
               f'(uuid "f0000001-0000-4000-8000-000000000{uid}2"))')
    return f"""\t(footprint "Synthetic:Pad1" (layer "{cu}") (at {x} {y})
\t\t(uuid "f0000001-0000-4000-8000-000000000{uid}0")
\t\t(property "Reference" "{ref}" (at 0 -1.5 0) (layer "{side}.SilkS") (hide yes)
\t\t\t(uuid "f0000001-0000-4000-8000-000000000{uid}1") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr {kind if kind == "smd" else "through_hole"})
{pad}
\t)"""


def _nc_jumper_fp(ref, x, y, side, net1, net2, with_mask=True, allow_smb=False):
    cu = f"{side}.Cu"
    mk = f"{side}.Mask"
    attr = "smd allow_soldermask_bridges" if allow_smb else "smd"
    mask_line = ""
    if with_mask:
        mask_line = f"""\t\t(fp_line (start -1 0) (end 1 0) (stroke (width 1.2) (type solid)) (layer "{mk}")
\t\t\t(uuid "f0000002-0000-4000-8000-000000000014"))"""
    return f"""\t(footprint "Synthetic:NCJumper" (layer "{cu}") (at {x} {y} -90)
\t\t(uuid "f0000002-0000-4000-8000-000000000010")
\t\t(property "Reference" "{ref}" (at 0 2 270) (layer "{side}.SilkS") (hide yes)
\t\t\t(uuid "f0000002-0000-4000-8000-000000000011") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr {attr})
\t\t(fp_poly (pts (xy -0.4 0.5) (xy 0.4 0.5) (xy 0.4 -0.5) (xy -0.4 -0.5))
\t\t\t(stroke (width 0.1) (type solid)) (fill yes) (layer "{cu}")
\t\t\t(uuid "f0000002-0000-4000-8000-000000000013"))
{mask_line}
\t\t(pad "1" smd roundrect (at -0.9675 0 270) (size 1.295 1.4) (layers "{cu}" "{mk}") (roundrect_rratio 0.25)
\t\t\t(net {net1[0]} "{net1[1]}") (uuid "f0000002-0000-4000-8000-000000000015"))
\t\t(pad "2" smd roundrect (at 0.9675 0 270) (size 1.295 1.4) (layers "{cu}" "{mk}") (roundrect_rratio 0.25)
\t\t\t(net {net2[0]} "{net2[1]}") (uuid "f0000002-0000-4000-8000-000000000016"))
\t)"""


class NativeGraphicExport(unittest.TestCase):
    def setUp(self):
        if not HAVE_PCBNEW:
            if REQUIRE_LIVE:
                self.fail("KiCad Python is required")
            self.skipTest("requires KiCad Python")

    def _both_exports(self, src, folder):
        _, bench = kr.prepare(src, os.path.join(folder, "benchmark"))
        ipc = os.path.join(folder, "ipc.dsn")
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(hr_bridge.main(["export", src, ipc]), 0)
        texts = []
        for target in [bench, ipc]:
            with open(target, encoding="utf-8") as f:
                texts.append(f.read())
        return texts

    def test_back_mask_line_expansion_and_bridge_permissions(self):
        # After the -90 degree rotation the end cap reaches y = 100.2 mm.
        # The edge of the foreign track is 25 or 75 um beyond the cap.
        footprint = """(footprint "Synthetic:Mask" (layer "B.Cu") (at 100 98 -90)
            (property "Reference" "J1" (at 0 -2) (layer "B.SilkS") (hide yes))
            (attr smd {permission})
            (fp_line (start 0 0) (end 2 0) (stroke (width 0.4) (type solid)) (layer "B.Mask"))
            (pad "1" smd rect (at 0 0) (size 0.6 0.6) (layers "B.Cu") (net 1 "A")))"""
        track_a = '(segment (start 99 99) (end 101 99) (width 0.2) (layer "B.Cu") (net 1))'
        for y, board, local, extra, bridge in [
            (100.325, "no", False, "", True),
            (100.375, "no", False, "", False),
            (100.325, "yes", False, "", False),
            (100.325, "yes", False, track_a, True),
            (100.325, "no", True, track_a, False),
        ]:
            with self.subTest(y=y, board=board, local=local, extra=extra), tempfile.TemporaryDirectory() as td:
                body = footprint.format(permission="allow_soldermask_bridges" if local else "")
                body += f'\n(segment (start 99 {y}) (end 101 {y}) (width 0.2) (layer "B.Cu") (net 2))'
                src = os.path.join(td, "mask.kicad_pcb")
                with open(src, "w", encoding="utf-8") as f:
                    f.write(_board_shell(["", "A", "B"], body + "\n" + extra, allow_smb=board))
                self.assertEqual(kr.drc(src)["violation_types"], {"solder_mask_bridge": 1} if bridge else {})
                # prepare strips the tracks. Only the pad of net A remains at the opening.
                for no_swig in (False, True):
                    _, path = kr.prepare(src, os.path.join(td, str(no_swig)), reader=kr.BoardReader(no_swig))
                    with open(path, encoding="utf-8") as f:
                        masks = [line for line in f if "kr_graphic|mask|" in line]
                    if local:
                        self.assertEqual(masks, [])
                    else:
                        line, = masks
                        self.assertIn('"kr_graphic|mask|J1|B.Mask|net=41" (polygon B.Cu ', line)
                        self.assertIn("(rule (clearance 50))", line)
                        coords = line.split("(polygon B.Cu 0 ", 1)[1].split(")", 1)[0].split()
                        ys = [-float(v) for v in coords[1::2]]  # DSN uses um and positive Y up.
                        self.assertEqual((min(ys), max(ys)), (97800, 100200))

    def test_adjacent_foreign_aperture_web_on_both_faces_and_exports(self):
        for side in ["F", "B"]:
            cu, mask = side + ".Cu", side + ".Mask"
            for gap, exposed, bridge in [(0.20, True, True), (0.40, True, False), (0.20, False, False)]:
                with self.subTest(side=side, gap=gap, exposed=exposed), tempfile.TemporaryDirectory() as td:
                    foreign = _pad_fp("B1", 100.5 + gap, 98, 2, "B", side=side, uid="32")
                    if not exposed:
                        foreign = foreign.replace('"' + mask + '"', '"' + side + '.Paste"')
                    body = "\n".join([
                        f'(gr_rect (start 95 97) (end 100 99) (stroke (width 0) (type solid)) '
                        f'(fill yes) (layer "{mask}"))',
                        _pad_fp("A1", 96, 98, 1, "A", side=side, uid="31"), foreign])
                    src = os.path.join(td, "sample.kicad_pcb")
                    with open(src, "w", encoding="utf-8") as f:
                        f.write(_board_shell(["", "A", "B"], body))
                    for dsn in self._both_exports(src, td):
                        label = f'kr_graphic|mask|board|{mask}' + ('' if bridge else '|net=41')
                        self.assertIn(f'(keepout "{label}" (polygon {cu} ', dsn)
                    before = kr.drc(src)["signatures"]
                    track = f'(segment (start 96 98) (end 99 98) (width 0.2) (layer "{cu}") (net 1))'
                    with open(src, "w", encoding="utf-8") as f:
                        f.write(_board_shell(["", "A", "B"], body + "\n" + track))
                    after = kr.drc(src)["signatures"]
                    for signs, expected in [(before, int(bridge)), (after, 2 * int(bridge))]:
                        self.assertEqual(sum(s.startswith("solder_mask_bridge|") for s in signs), expected)

    def test_foreign_via_web_follows_face_tenting_in_incremental_export(self):
        for side in ["F", "B"]:
            mask = side + ".Mask"
            body = "\n".join([
                f'(gr_rect (start 95 97) (end 100 99) (stroke (width 0) (type solid)) '
                f'(fill yes) (layer "{mask}"))',
                _pad_fp("A1", 96, 98, 1, "A", side=side, uid="31"),
                _pad_fp("B1", 106, 98, 2, "B", side=side, uid="32"),
                '(via (at 100.5 98) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 2))'])
            with tempfile.TemporaryDirectory() as td:
                src = os.path.join(td, "sample.kicad_pcb")
                with open(src, "w", encoding="utf-8") as f:
                    f.write(_board_shell(["", "A", "B"], body))
                for tented in [True, False]:
                    board = pcbnew.LoadBoard(src)
                    via = next(iter(board.GetTracks()))
                    # KiCad stores the face-specific override in the board file.
                    mode = pcbnew.TENTING_MODE_TENTED if tented else pcbnew.TENTING_MODE_NOT_TENTED
                    setter = via.SetFrontTentingMode if side == "F" else via.SetBackTentingMode
                    setter(mode)
                    self.assertTrue(pcbnew.SaveBoard(src, board))
                    bench, ipc = self._both_exports(src, td)
                    label = f'kr_graphic|mask|board|{mask}'
                    self.assertIn(f'"{label}|net=41"', bench)
                    self.assertIn('"' + label + ('|net=41"' if tented else '"'), ipc)

    def test_rotated_mirrored_r27_glyphs_leave_the_review_track_clear(self):
        # U8 and both hand-placed tracks reproduce the independent R27 review.
        for side, angle, x, y in [("F", 37, 104.24, 95.89), ("B", -37, 97.84, 98.36)]:
            with self.subTest(side=side), tempfile.TemporaryDirectory() as td:
                cu = side + ".Cu"
                mirror = " mirror" if side == "B" else ""
                body = (f'(footprint "Synthetic:Offset" (layer "{cu}") (at 100 98 {angle}) '
                        f'(property "Reference" "U8" (at 0 -3 {angle}) (layer "{side}.SilkS") (hide yes) '
                        '(effects (font (size 1 1) (thickness 0.15)))) '
                        f'(property "Custom copper" "R27" (at 2 1 {angle}) (layer "{cu}") '
                        f'(effects (font (size 1.2 1.2) (thickness 0.22)) (justify left{mirror})))) '
                        f'(segment (start {x} {y}) (end {x + 0.1:.2f} {y}) (width 0.20) '
                        f'(layer "{cu}") (net 1))')
                src = os.path.join(td, "review.kicad_pcb")
                with open(src, "w", encoding="utf-8") as f:
                    f.write(_board_shell(["", "SIG"], body))
                self.assertEqual(kr.drc(src)["signatures"], [])
                board = pcbnew.LoadBoard(src)
                fp = next(iter(board.GetFootprints()))
                field = next(f for f in fp.GetFields() if f.GetName() == "Custom copper")
                self.assertEqual(field.IsMirrored(), side == "B")
                native = field.GetEffectiveShape(field.GetLayer())
                trace = next(iter(board.GetTracks())).GetEffectiveShape(field.GetLayer())
                self.assertFalse(native.Collide(trace, 210000))  # 0.20 mm rule + 10 µm margin
                bounds = field.GetBoundingBox()
                probes = []
                for px in range(bounds.GetLeft(), bounds.GetRight(), 130000):
                    for py in range(bounds.GetTop(), bounds.GetBottom(), 130000):
                        point = pcbnew.VECTOR2I(px, py)
                        inside = native.Collide(point, 0)
                        # Keep probes away from the 5 µm polygon approximation band.
                        if all(native.Collide(pcbnew.VECTOR2I(px + dx, py + dy), 0) == inside
                               for dx, dy in [(12000, 0), (-12000, 0), (0, 12000), (0, -12000)]):
                            probes.append((point, inside))
                self.assertGreater(sum(inside for _, inside in probes), 15)
                self.assertGreater(sum(not inside for _, inside in probes), 15)
                for dsn in self._both_exports(src, td):
                    prefix = f'(keepout "kr_graphic|copper|U8|{cu}" (polygon {cu} 0 '
                    polygons = []
                    for line in dsn.splitlines():
                        if not line.lstrip().startswith(prefix):
                            continue
                        coords = line.lstrip()[len(prefix):].split(")", 1)[0].split()
                        outline = pcbnew.SHAPE_POLY_SET()
                        outline.NewOutline()
                        for a, b in zip(coords[::2], coords[1::2]):
                            outline.Append(round(float(a) * 1000), -round(float(b) * 1000))
                        polygons.append(outline)
                    self.assertTrue(polygons)
                    self.assertFalse(any(poly.Collide(trace, 210000) for poly in polygons))
                    for point, inside in probes:
                        self.assertEqual(any(poly.Collide(point, 0) for poly in polygons), inside, str(point))

    def test_visible_custom_fields_emit_native_copper_and_mask_outlines_once(self):
        for side in ["F", "B"]:
            for visible in [True, False]:
                with self.subTest(side=side, visible=visible), tempfile.TemporaryDirectory() as td:
                    cu, mask = side + ".Cu", side + ".Mask"
                    hide = "" if visible else "(hide yes)"
                    fields = [
                        f'(property "Reference" "U1" (at 0 -3) (layer "{side}.SilkS") (hide yes)'
                        ' (effects (font (size 1 1) (thickness 0.15))))',
                        f'(property "Copper legend" "COPPER" (at 0 0) (layer "{cu}") {hide}'
                        ' (effects (font (size 1 1) (thickness 0.15))))',
                        f'(property "Mask legend" "OPEN" (at 0 0) (layer "{mask}") {hide}'
                        ' (effects (font (size 1 1) (thickness 0.15))))']
                    footprint = f'(footprint "Synthetic:Fields" (layer "{cu}") (at 100 98) ' + " ".join(fields) + ")"
                    track = f'(segment (start 94 98) (end 106 98) (width 0.2) (layer "{cu}") (net 1))'
                    src = os.path.join(td, "fields.kicad_pcb")
                    with open(src, "w", encoding="utf-8") as f:
                        f.write(_board_shell(["", "A"], footprint + "\n" + track))
                    board = pcbnew.LoadBoard(src)
                    fp = next(iter(board.GetFootprints()))
                    trace = next(iter(board.GetTracks()))
                    texts = self._both_exports(src, td)
                    for kind, name, layer in [("copper", "Copper legend", cu), ("mask", "Mask legend", mask)]:
                        field = next(x for x in fp.GetFields() if x.GetName() == name)
                        self.assertEqual(field.IsVisible(), visible)
                        count = 0
                        if visible:
                            self.assertTrue(field.GetEffectiveShape(field.GetLayer()).Collide(
                                trace.GetEffectiveShape(trace.GetLayer()), 0))
                            count = len(kr._item_polygons_nm(pcbnew, field, field.GetLayer()))
                            self.assertGreater(count, 0)
                        for dsn in texts:
                            self.assertEqual(dsn.count(f'(keepout "kr_graphic|{kind}|U1|{layer}'), count)

    def test_exact_mask_exposure_across_footprints_and_existing_tracks(self):
        # The foreign front pad overlaps the aperture's bounding box at a corner,
        # but its actual copper is outside the circle. The back pad sits directly below it.
        body = "\n".join([
            '(gr_circle (center 100 98) (end 102 98) (stroke (width 0) (type solid)) '
            '(fill yes) (layer "F.Mask"))',
            _pad_fp("A1", 100, 98, 1, "A", uid="31"),
            _pad_fp("B1", 102.3, 100.3, 2, "B", uid="32"),
            _pad_fp("B2", 100, 98, 2, "B", side="B", uid="33"),
            '(segment (start 99 99.3) (end 101 99.3) (width 0.25) (layer "F.Cu") (net 2))',
        ])
        with tempfile.TemporaryDirectory() as td:
            source = os.path.join(td, "board.kicad_pcb")
            with open(source, "w", encoding="utf-8") as f:
                f.write(_board_shell(["", "A", "B"], body))
            dsn = os.path.join(td, "ipc.dsn")
            kr.export_for_routing(source, dsn)
            with open(dsn, encoding="utf-8") as f:
                self.assertIn('"kr_graphic|mask|board|F.Mask"', f.read())
            _, dsn = kr.prepare(source, os.path.join(td, "bench"))
            with open(dsn, encoding="utf-8") as f:
                self.assertIn('"kr_graphic|mask|board|F.Mask|net=41"', f.read())

    def test_user_keepout_with_legacy_helper_name_survives_export(self):
        body = ('(gr_rect (start 99 97) (end 101 99) (stroke (width 0) (type solid)) '
                '(fill yes) (layer "F.Cu"))')
        with tempfile.TemporaryDirectory() as td:
            source = os.path.join(td, "source.kicad_pcb")
            with open(source, "w", encoding="utf-8") as f:
                f.write(_board_shell([""], body))
            board = pcbnew.LoadBoard(source)
            zone = pcbnew.ZONE(board)
            zone.SetZoneName(kr.TMP_KEEPOUT)
            zone.SetIsRuleArea(True)
            zone.SetDoNotAllowTracks(True)
            zone.SetDoNotAllowVias(True)
            zone.SetLayer(pcbnew.F_Cu)
            zone.Outline().NewOutline()
            for x, y in [(92, 92), (93, 92), (93, 93), (92, 93)]:
                zone.Outline().Append(x * 1000000, y * 1000000)
            board.Add(zone)
            uuid = zone.m_Uuid.AsString()
            kr.add_graphic_keepouts(pcbnew, board)
            self.assertEqual(len(list(board.Zones())), 2)
            kr.export_dsn(pcbnew, board, os.path.join(td, "routing.dsn"))
            self.assertEqual([z.m_Uuid.AsString() for z in board.Zones()], [uuid])

    def test_net_zero_copper_is_an_obstacle_but_cannot_form_a_mask_bridge(self):
        body = "\n".join([
            '(gr_rect (start 94 94) (end 106 96) (stroke (width 0) (type solid)) (fill yes) (layer "F.Mask"))',
            '(gr_rect (start 101 94.5) (end 102 95.2) (stroke (width 0) (type solid)) (fill yes) (layer "F.Cu"))',
            _pad_fp("A1", 96, 95, 1, "A", uid="31"),
            _pad_fp("B1", 108, 101, 2, "B", uid="32"),
        ])
        with tempfile.TemporaryDirectory() as td:
            src = os.path.join(td, "sample.kicad_pcb")
            for track, owner in [("", "A"), ('(segment (start 103 95) (end 105 95) (width 0.2) '
                                             '(layer "F.Cu") (net 2))', None)]:
                with open(src, "w", encoding="utf-8") as f:
                    f.write(_board_shell(["", "A", "B"], body + "\n" + track))
                entries = kr.graphic_keepouts(pcbnew, pcbnew.LoadBoard(src))
                self.assertEqual(next(e for e in entries if e["kind"] == "mask")["allowed_net"], owner)
                self.assertIsNone(next(e for e in entries if e["kind"] == "copper")["allowed_net"])
                signs = kr.drc(src)["signatures"]
                self.assertEqual(any(v.startswith("solder_mask_bridge|") for v in signs), bool(track))

    def test_item_margin_board_clearance_and_untented_via_web(self):
        body = ('(gr_rect (start 99 97) (end 101 99) (stroke (width 0) (type solid)) '
                '(fill yes) (layer "F.Mask"))')
        with tempfile.TemporaryDirectory() as td:
            source = os.path.join(td, "board.kicad_pcb")
            with open(source, "w", encoding="utf-8") as f:
                f.write(_board_shell([""], body))
            board = pcbnew.LoadBoard(source)
            ds = board.GetDesignSettings()
            ds.m_TentViasFront = False
            ds.m_SolderMaskToCopperClearance = 30000
            graphic = next(i for i in board.GetDrawings() if i.GetLayer() == pcbnew.F_Mask)
            graphic.SetLocalSolderMaskMargin(70000)
            entry, = (e for e in kr.graphic_keepouts(pcbnew, board) if e["kind"] == "mask")
            self.assertEqual(entry["clearance_um"], 100)
            self.assertEqual(entry["via_clearance_um"], 370)
            ds.m_TentViasFront = True
            entry, = (e for e in kr.graphic_keepouts(pcbnew, board) if e["kind"] == "mask")
            self.assertEqual(entry["via_clearance_um"], 100)


class LiveGraphicKeepouts(unittest.TestCase):
    def setUp(self):
        why = _live_missing()
        if why:
            if REQUIRE_LIVE:
                self.fail("KR_REQUIRE_LIVE=1 but live graphic-keepout tests cannot run: " + why)
            self.skipTest(why)

    def _route_board(self, td, name, pcb_text, extra_args=()):
        src = os.path.join(td, name + ".kicad_pcb")
        out = os.path.join(td, name + "_out")
        with open(src, "w", encoding="utf-8") as f:
            f.write(pcb_text)
        res = kr.run(src, out, ROUTER, list(extra_args))
        return src, out, res

    def _assert_no_route_induced_drc(self, base_drc_path, routed_drc_path, pre_existing_uuids, routed_board):
        """Assert zero route-induced violations, checking both directions with multiplicities.

        KiCad 10's parallel DRC can pick either symmetric pad of a pre-existing NC jumper for a
        single pad-vs-B.Mask-segment marker across runs. Confirm that:
        1) every violation in the routed report involves only pre-existing footprint UUIDs (no
           Track or Via),
        2) total and per-type violation counts did not grow, and
        3) any signature diff against baseline is a 1-for-1 swap among pre-existing UUIDs only.
        """
        with open(base_drc_path, encoding="utf-8") as f:
            base = json.load(f)
        with open(routed_drc_path, encoding="utf-8") as f:
            routed = json.load(f)
        base_vs = [v for v in base.get("violations", []) if v.get("severity", "error") == "error"]
        routed_vs = [v for v in routed.get("violations", []) if v.get("severity", "error") == "error"]
        for v in routed_vs:
            for item in v.get("items", []):
                desc = item.get("description", "")
                self.assertFalse(desc.startswith(("Track", "Via")), f"route-induced DRC violation: {v}")
                self.assertIn(item.get("uuid"), pre_existing_uuids, f"non-baseline item in DRC violation: {v}")
        self.assertEqual(len(routed_vs), len(base_vs), f"violation count changed: base={len(base_vs)} routed={len(routed_vs)}")
        base_types = collections.Counter(v.get("type") for v in base_vs)
        routed_types = collections.Counter(v.get("type") for v in routed_vs)
        self.assertEqual(routed_types, base_types)
        base_sigs = collections.Counter(kr.uuid_violation_signature(v) for v in base_vs)
        routed_sigs = collections.Counter(kr.uuid_violation_signature(v) for v in routed_vs)
        gained = routed_sigs - base_sigs
        lost = base_sigs - routed_sigs
        self.assertEqual(sum(gained.values()), sum(lost.values()), f"asymmetric DRC diff: gained={gained} lost={lost}")
        # Only the representative pad of this one aperture may change. All copper
        # clearance and short identities must match exactly, including multiplicity.
        aperture = "f0000002-0000-4000-8000-000000000014"
        pads = {"f0000002-0000-4000-8000-000000000015", "f0000002-0000-4000-8000-000000000016"}
        for sig in gained.keys() | lost.keys():
            kind, *uids = sig.split("|")
            self.assertEqual(kind, "solder_mask_bridge", sig)
            self.assertEqual(len(uids), 2, sig)
            self.assertIn(aperture, uids)
            self.assertTrue(pads.intersection(uids), sig)
        board = pcbnew.LoadBoard(routed_board)
        for fp in board.GetFootprints():
            for item in fp.GraphicalItems():
                if item.m_Uuid.AsString() not in pre_existing_uuids:
                    continue
                layer = item.GetLayer()
                copper = {pcbnew.F_Mask: pcbnew.F_Cu, pcbnew.B_Mask: pcbnew.B_Cu}.get(layer, layer)
                for track in board.GetTracks():
                    if track.IsOnLayer(copper):
                        self.assertFalse(item.GetEffectiveShape(layer).Collide(track.GetEffectiveShape(copper), 0),
                                         (item.m_Uuid.AsString(), track.GetNetname(), track.GetPosition()))

    def test_native_job_routes_around_the_copper_of_pads_without_a_net(self):
        # Each pad is in the straight path of the net. Its DSN pad has no copper, so only the native board shows it.
        # Each case has the pad of the net, the pad without a net and the layer of the route.
        thru = '(pad "1" thru_hole circle (at 0 0) (size 1.2 1.2) (drill 0.6) (layers "*.Cu" "*.Mask") (net 1 "SIG"))'
        smd = '(pad "1" smd circle (at 0 0) (size 1.2 1.2) (layers "F.Cu" "F.Mask") (net 1 "SIG"))'
        cases = {
            "inner": (thru, '(pad "1" smd circle (at 0 0) (size 1.4 1.4) (layers "*In.Cu"))', "In1.Cu"),
            "plated": (smd, '(pad "1" thru_hole circle (at 0 0) (size 1.4 1.4) (drill 0.4) (layers "*.Mask"))', "F.Cu"),
            "no_list": (smd, '(pad "1" smd circle (at 0 0) (size 1.4 1.4))', "F.Cu"),
        }
        with tempfile.TemporaryDirectory() as td:
            for name, (net_pad, pad, layer) in cases.items():
                with self.subTest(name):
                    # The hole of the plated pad is off the path, so only the copper of the pad is in the path.
                    parts = "".join(
                        '(footprint "T:P" (layer "F.Cu") (at %s) (property "Reference" "%s") %s)\n' % part
                        for part in (("5 10", "J1", net_pad), ("35 10", "J2", net_pad), ("20 10.55", "P1", pad)))
                    src = os.path.join(td, name + ".kicad_pcb")
                    with open(src, "w", encoding="utf-8") as f:
                        f.write('(kicad_pcb (version 20241229) (generator "pcbnew") (generator_version "9.0")\n'
                                '(general (thickness 1.6)) (paper "A4")\n'
                                '(layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal)\n'
                                ' (1 "F.Mask" user) (3 "B.Mask" user) (25 "Edge.Cuts" user))\n'
                                '(net 0 "") (net 1 "SIG")\n'
                                '(gr_rect (start 0 0) (end 40 20) (stroke (width 0.1) (type default)) (fill none)'
                                ' (layer "Edge.Cuts"))\n' + parts + ")\n")
                    with open(os.path.join(td, name + ".kicad_dru"), "w", encoding="utf-8") as f:
                        f.write("(version 1)\n")
                    with open(os.path.join(td, name + ".kicad_pro"), "w", encoding="utf-8") as f:
                        json.dump({"board": {"design_settings": {"rules": {"min_clearance": 0.2}}},
                                   "net_settings": {"classes": [{"name": "Default", "clearance": 0.2, "track_width": 0.2,
                                                                 "via_diameter": 0.6, "via_drill": 0.3}],
                                                    "meta": {"version": 4}}}, f)
                    reader = kr.BoardReader(True)
                    stripped, dsn = kr.prepare(src, os.path.join(td, name), reader=reader)
                    ses, routed = os.path.join(td, name + ".ses"), os.path.join(td, name + "_routed.kicad_pcb")
                    done = subprocess.run([ROUTER, "--input", dsn, "--output", ses, "--pcb-in", stripped, "--threads", "1",
                                           "--net-layers", "SIG:" + layer], capture_output=True, text=True, timeout=120)
                    self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
                    kr.import_ses(src, ses, routed, reader=reader)
                    kinds = set(kr.drc(routed)["violation_types"])
                    self.assertFalse(kinds & {"shorting_items", "clearance", "hole_clearance", "solder_mask_bridge"}, kinds)

    def test_avoidable_copper_tab_crossing_front_and_back(self):
        # Reuses #92 case1a geometry: F.Cu <no net> tab touching U1-1 (NetA1), with NetB crossing directly
        # across the tab's path; plus a B.Cu mirror on the opposite side. Router must detour cleanly.
        body = "\n".join([
            """\t(footprint "Synthetic:TabPolyF" (layer "F.Cu") (at 96 98)
\t\t(uuid "f1000001-0000-4000-8000-000000000010")
\t\t(property "Reference" "U1" (at 0 -2 0) (layer "F.SilkS") (hide yes)
\t\t\t(uuid "f1000001-0000-4000-8000-000000000011") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
\t\t(fp_poly (pts (xy -0.5 -0.5) (xy 4.0 -0.5) (xy 4.0 0.5) (xy -0.5 0.5))
\t\t\t(stroke (width 0.1) (type solid)) (fill yes) (layer "F.Cu")
\t\t\t(uuid "f1000001-0000-4000-8000-000000000013"))
\t\t(pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu" "F.Mask") (net 1 "NetA1")
\t\t\t(uuid "f1000001-0000-4000-8000-000000000014"))
\t)""",
            _pad_fp("J1", 98.5, 93, 2, "NetB", side="F", uid="21"),
            _pad_fp("J2", 98.5, 103, 2, "NetB", side="F", uid="22"),
            """\t(footprint "Synthetic:TabPolyB" (layer "B.Cu") (at 103 98)
\t\t(uuid "f1000001-0000-4000-8000-000000000030")
\t\t(property "Reference" "U2" (at 0 -2 0) (layer "B.SilkS") (hide yes)
\t\t\t(uuid "f1000001-0000-4000-8000-000000000031") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
\t\t(fp_poly (pts (xy -0.5 -0.5) (xy 4.0 -0.5) (xy 4.0 0.5) (xy -0.5 0.5))
\t\t\t(stroke (width 0.1) (type solid)) (fill yes) (layer "B.Cu")
\t\t\t(uuid "f1000001-0000-4000-8000-000000000033"))
\t\t(pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "B.Cu" "B.Mask") (net 4 "NetA2")
\t\t\t(uuid "f1000001-0000-4000-8000-000000000034"))
\t)""",
            _pad_fp("J3", 105.5, 93, 3, "NetC", side="B", uid="31"),
            _pad_fp("J4", 105.5, 103, 3, "NetC", side="B", uid="32"),
        ])
        with tempfile.TemporaryDirectory() as td:
            _, _, res = self._route_board(td, "tab_both_sides", _board_shell(["", "NetA1", "NetB", "NetC", "NetA2"], body, w=22))
            self.assertEqual(res["new_violations"], [], res)
            self.assertEqual(res["score"]["routed"], 2)
            self.assertEqual(res["score"]["unconnected"], 0)

    def test_native_pad_landing_between_grid_lines(self):
        footprint = """(footprint "Synthetic:EdgeLanding" (layer "F.Cu") (at 96 98)
          (property "Reference" "U1" (at 0 -3 0) (layer "F.SilkS") (hide yes)
            (effects (font (size 1 1) (thickness 0.15))))
          (fp_poly (pts (xy -2 -2) (xy {edge} -2) (xy {edge} 2) (xy -2 2))
            (stroke (width 0) (type solid)) (fill yes) (layer "F.Cu")
            (uuid "a9910000-0000-4000-8000-000000000001"))
          (pad "1" smd rect (at 0 0) (size {pad_width} 1.0) (layers "F.Cu" "F.Mask")
            (net 1 "SIG") (uuid "a9910000-0000-4000-8000-000000000002")))"""
        # At a -0.185 mm copper edge, the track centre must reach +0.125 mm
        # (0.10 radius + 0.20 clearance + 0.01 margin). The +0.10 grid line
        # is blocked; a pad ending at +0.16 has room for a tip, +0.12 does not.
        for name, edge, pad_width, routed in (
            ("overlap", 0.325, 1.36, 1),
            ("disjoint", -0.185, 0.32, 1),
            ("blocked", -0.185, 0.24, 0),
        ):
            with self.subTest(name=name), tempfile.TemporaryDirectory() as td:
                body = footprint.format(edge=edge, pad_width=pad_width) + "\n" + _pad_fp("J1", 105, 98, 1, "SIG", uid="45")
                _, _, row = self._route_board(td, name, _board_shell(["", "SIG"], body),
                                              extra_args=["--grid-um", "100"])
                self.assertEqual(row["new_violations"], [], row)
                self.assertEqual(row["router"]["connections_routed"], routed)
                self.assertEqual(row["score"]["routed"], routed)
                self.assertEqual(row["score"]["unconnected"], 1 - routed)
                self.assertEqual("off-grid pad access stubs used: 1" in row["router"]["notes"], bool(routed))

    def test_nc_jumper_outer_corner_approach_both_board_sides(self):
        # Reuses #96 RP1-RP3 NC jumper geometry (B.Cu fp_poly + B.Mask 1.2 mm capsule, pad_to_mask_clearance=0.05)
        # AND its front-side F.Cu/F.Mask counterpart. Both pads on each jumper must connect cleanly via
        # their outer corners with zero route-induced DRC violations (0 mask bridges, 0 clearance, 0 shorts).
        jumper_uuids = {
            "f0000002-0000-4000-8000-000000000013",
            "f0000002-0000-4000-8000-000000000014",
            "f0000002-0000-4000-8000-000000000015",
            "f0000002-0000-4000-8000-000000000016",
        }
        for side in ("B", "F"):
            body = "\n".join([
                _nc_jumper_fp("JP1", 100, 98, side, (1, "NET_A"), (2, "NET_B"), with_mask=True, allow_smb=False),
                _pad_fp("P1", 105, 94, 1, "NET_A", side=side, uid="41"),
                _pad_fp("P2", 105, 102, 2, "NET_B", side=side, uid="42"),
            ])
            with tempfile.TemporaryDirectory() as td:
                _, _, res = self._route_board(
                    td, f"jumper_{side}",
                    _board_shell(["", "NET_A", "NET_B"], body, pad_mask=0.05, min_w=0.25, allow_smb="no"),
                )
                # Pre-existing pad-vs-graphic baseline violations stay isolated from routed copper.
                self.assertGreater(res["unrouted_baseline"]["violations"], 0)
                self._assert_no_route_induced_drc(
                    res["unrouted_baseline"]["report"], res["drc"]["report"], jumper_uuids,
                    os.path.join(td, f"jumper_{side}_out", f"jumper_{side}.routed.kicad_pcb"),
                )
                self.assertEqual(res["score"]["connections"], 2)
                self.assertEqual(res["score"]["routed"], 2)
                self.assertEqual(res["score"]["unconnected"], 0)

    def test_allow_soldermask_bridges_and_single_net_mask_semantics(self):
        # 1) Footprint with allow_soldermask_bridges (pic_programmer JP1 / StickHub JP1 semantics):
        #    full-pad B.Mask rect must NOT block pad terminals; routes 2/2 with 0 new DRC.
        body_allow = "\n".join([
            """\t(footprint "Synthetic:OpenJumperAllowSMB" (layer "B.Cu") (at 100 98)
\t\t(uuid "f2000001-0000-4000-8000-000000000010")
\t\t(property "Reference" "JP1" (at 0 -2 0) (layer "B.SilkS") (hide yes)
\t\t\t(uuid "f2000001-0000-4000-8000-000000000011") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd allow_soldermask_bridges)
\t\t(fp_rect (start -1.5 -0.8) (end 1.5 0.8) (stroke (width 0) (type solid)) (fill yes) (layer "B.Mask")
\t\t\t(uuid "f2000001-0000-4000-8000-000000000013"))
\t\t(pad "1" smd rect (at -0.7 0) (size 1.0 1.4) (layers "B.Cu" "B.Mask") (net 1 "NET_A")
\t\t\t(uuid "f2000001-0000-4000-8000-000000000014"))
\t\t(pad "2" smd rect (at 0.7 0) (size 1.0 1.4) (layers "B.Cu" "B.Mask") (net 2 "NET_B")
\t\t\t(uuid "f2000001-0000-4000-8000-000000000015"))
\t)""",
            _pad_fp("P1", 94, 98, 1, "NET_A", side="B", uid="51"),
            _pad_fp("P2", 106, 98, 2, "NET_B", side="B", uid="52"),
        ])
        # 2) Single-net F.Mask opening (glasgow_revC U1 semantics): GND pad covered by F.Mask opening
        #    stays directly accessible to GND while foreign net SIG detours cleanly around the opening.
        body_single = "\n".join([
            """\t(footprint "Synthetic:SingleNetMask" (layer "F.Cu") (at 96 98)
\t\t(uuid "f2000002-0000-4000-8000-000000000010")
\t\t(property "Reference" "U1" (at 0 -2 0) (layer "F.SilkS") (hide yes)
\t\t\t(uuid "f2000002-0000-4000-8000-000000000011") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
\t\t(fp_rect (start -0.8 -0.8) (end 4.5 0.8) (stroke (width 0) (type solid)) (fill yes) (layer "F.Mask")
\t\t\t(uuid "f2000002-0000-4000-8000-000000000013"))
\t\t(pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu" "F.Mask") (net 1 "GND")
\t\t\t(uuid "f2000002-0000-4000-8000-000000000014"))
\t)""",
            _pad_fp("G2", 106, 98, 1, "GND", side="F", uid="61"),
            _pad_fp("S1", 99, 93, 2, "SIG", side="F", uid="62"),
            _pad_fp("S2", 99, 103, 2, "SIG", side="F", uid="63"),
        ])
        with tempfile.TemporaryDirectory() as td:
            _, _, r1 = self._route_board(td, "allow_smb", _board_shell(["", "NET_A", "NET_B"], body_allow))
            self.assertEqual(r1["new_violations"], [], r1)
            self.assertEqual(r1["score"]["routed"], 2)
            self.assertEqual(r1["score"]["unconnected"], 0)

            _, _, r2 = self._route_board(td, "single_net_mask", _board_shell(["", "GND", "SIG"], body_single))
            self.assertEqual(r2["new_violations"], [], r2)
            self.assertEqual(r2["score"]["routed"], 2)
            self.assertEqual(r2["score"]["unconnected"], 0)

    def test_pad_enclosed_no_net_copper_graphic_policy(self):
        # 1) SMD pad wholly enclosed by <no net> F.Cu fp_poly (reuses #92 case1b): no legal alternative
        #    layer -> zero new DRC, connection stays in denominator (0/1), obstructing graphic reported.
        body_smd = "\n".join([
            """\t(footprint "Synthetic:PadEnclosedByNoNetPoly" (layer "F.Cu") (at 96 97)
\t\t(uuid "f3000001-0000-4000-8000-000000000010")
\t\t(property "Reference" "AE1" (at 0 -4 0) (layer "F.SilkS") (hide yes)
\t\t\t(uuid "f3000001-0000-4000-8000-000000000011") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
\t\t(fp_poly (pts (xy -0.25 -3.0) (xy 0.25 -3.0) (xy 0.25 0.25) (xy -0.25 0.25))
\t\t\t(stroke (width 0) (type solid)) (fill yes) (layer "F.Cu")
\t\t\t(uuid "f3000001-0000-4000-8000-000000000013"))
\t\t(pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu" "F.Mask") (net 1 "NetA")
\t\t\t(uuid "f3000001-0000-4000-8000-000000000014"))
\t)""",
            _pad_fp("R1", 96, 102, 1, "NetA", side="F", uid="71"),
        ])
        # 2) Through-hole pad whose F.Cu side is enclosed by <no net> F.Cu fp_poly, with B.Cu legal ->
        #    router must find the legal B.Cu layer and route 1/1 cleanly with zero new DRC!
        body_tht = "\n".join([
            """\t(footprint "Synthetic:ThtEnclosedTopOnly" (layer "F.Cu") (at 96 97)
\t\t(uuid "f3000002-0000-4000-8000-000000000010")
\t\t(property "Reference" "TH1" (at 0 -4 0) (layer "F.SilkS") (hide yes)
\t\t\t(uuid "f3000002-0000-4000-8000-000000000011") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr through_hole)
\t\t(fp_poly (pts (xy -1.0 -1.0) (xy 1.0 -1.0) (xy 1.0 1.0) (xy -1.0 1.0))
\t\t\t(stroke (width 0) (type solid)) (fill yes) (layer "F.Cu")
\t\t\t(uuid "f3000002-0000-4000-8000-000000000013"))
\t\t(pad "1" thru_hole circle (at 0 0) (size 1.4 1.4) (drill 0.7) (layers "*.Cu" "*.Mask") (net 1 "NetA")
\t\t\t(uuid "f3000002-0000-4000-8000-000000000014"))
\t)""",
            _pad_fp("R2", 104, 97, 1, "NetA", side="F", kind="tht", uid="72"),
        ])
        with tempfile.TemporaryDirectory() as td:
            _, _, r_smd = self._route_board(
                td, "enclosed_smd", _board_shell(["", "NetA"], body_smd, pad_mask=0.0),
                extra_args=["--explain-unrouted"],
            )
            # Pre-existing pad-vs-graphic baseline violation is distinguished from route-induced ones.
            self.assertGreater(r_smd["unrouted_baseline"]["violations"], 0)
            self.assertEqual(r_smd["new_violations"], [], r_smd)
            self.assertEqual(r_smd["score"]["connections"], 1)
            self.assertEqual(r_smd["score"]["routed"], 0)
            self.assertEqual(r_smd["off_board"]["connections"], 0)
            notes = "\n".join(r_smd["router"].get("notes", []))
            self.assertIn("obstructed by footprint AE1 F.Cu copper graphic", notes)
            reasons = " ".join(r for d in r_smd["router"].get("unrouted_details", []) for r in d.get("reasons", []))
            self.assertIn("obstructed by footprint AE1 F.Cu copper graphic", reasons)

            _, _, r_tht = self._route_board(td, "enclosed_tht", _board_shell(["", "NetA"], body_tht, pad_mask=0.0))
            self.assertEqual(r_tht["new_violations"], [], r_tht)
            self.assertEqual(r_tht["score"]["connections"], 1)
            self.assertEqual(r_tht["score"]["routed"], 1)
            self.assertEqual(r_tht["score"]["unconnected"], 0)

    def test_disconnected_real_geometry_and_via_behavior(self):
        # 1) Disconnected L-shaped F.Cu graphic: pad P1 sits inside the graphic's AABB bounding box
        #    but clear of its actual L-shaped geometry -> real geometry keeps P1 accessible!
        # 2) Layer transition forced near a B.Mask opening and B.Cu copper bar -> through-via respects
        #    both copper/hole clearance and solder-mask clearance with zero new DRC.
        body = "\n".join([
            """\t(gr_poly (pts (xy 94 94) (xy 100 94) (xy 100 95) (xy 95 95) (xy 95 100) (xy 94 100))
\t\t(stroke (width 0) (type solid)) (fill yes) (layer "F.Cu")
\t\t(uuid "f4000001-0000-4000-8000-000000000001"))""",
            """\t(gr_line (start 102 95) (end 102 101) (stroke (width 1.0) (type solid)) (layer "B.Mask")
\t\t(uuid "f4000001-0000-4000-8000-000000000002"))""",
            """\t(gr_rect (start 104 95) (end 105 101) (stroke (width 0) (type solid)) (fill yes) (layer "B.Cu")
\t\t(uuid "f4000001-0000-4000-8000-000000000003"))""",
            _pad_fp("P1", 98, 98, 1, "NET_A", side="F", uid="81"),   # inside L-shape AABB, outside L-shape!
            _pad_fp("P2", 107, 98, 1, "NET_A", side="B", uid="82"),  # opposite side: forces via near B.Mask & B.Cu!
        ])
        with tempfile.TemporaryDirectory() as td:
            _, _, res = self._route_board(td, "real_geom_and_via", _board_shell(["", "NET_A"], body, pad_mask=0.05))
            self.assertEqual(res["new_violations"], [], res)
            self.assertEqual(res["score"]["routed"], 1)
            self.assertEqual(res["score"]["unconnected"], 0)
            self.assertGreaterEqual(res["copper"]["vias"], 1)

    def test_no_net_logo_aperture_is_claimed_by_one_net_as_kicad_allows(self):
        # A logo has only B.Mask graphics and lies near unnetted copper on that face. KiCad
        # 10.0.8 lets the first net to reach such an aperture claim it and reports a bridge for
        # a second (PR 104 evidence run 45344645741). A no-net F.Cu copper wall closes the front,
        # so every route between the left and right pads crosses the back apertures.
        def logo(ref, y0, y1, uid):
            return f"""\t(footprint "Synthetic:Logo" (layer "B.Cu") (at 100 98)
\t\t(uuid "f5000001-0000-4000-8000-0000000000{uid}0")
\t\t(property "Reference" "{ref}" (at 0 0 0) (layer "B.Fab") (hide yes)
\t\t\t(uuid "f5000001-0000-4000-8000-0000000000{uid}1") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr board_only exclude_from_pos_files exclude_from_bom)
\t\t(fp_poly (pts (xy -1 {y0}) (xy 1 {y0}) (xy 1 {y1}) (xy -1 {y1}))
\t\t\t(stroke (width 0) (type solid)) (fill yes) (layer "B.Mask")
\t\t\t(uuid "f5000001-0000-4000-8000-0000000000{uid}2"))
\t)"""
        wall = ('\t(gr_rect (start 99 90) (end 101 106) (stroke (width 0) (type solid)) (fill yes) (layer "F.Cu")\n'
                '\t\t(uuid "f5000001-0000-4000-8000-000000000001"))')
        nearby = [
            f'\t(gr_rect (start 98.8 {y}) (end 98.9 {y + 0.1}) (stroke (width 0) (type solid)) '
            f'(fill yes) (layer "B.Cu") (uuid "f5000002-0000-4000-8000-{i:012}"))'
            for i, y in enumerate((91, 105), 1)
        ]
        pads_a = [_pad_fp("P1", 93, 94, 1, "NET_A", side="B", uid="71"),
                  _pad_fp("P2", 107, 94, 1, "NET_A", side="B", uid="72")]
        pads_b = [_pad_fp("Q1", 93, 102, 2, "NET_B", side="B", uid="73"),
                  _pad_fp("Q2", 107, 102, 2, "NET_B", side="B", uid="74")]
        cases = [
            # One net crosses one aperture: routed, as KiCad allows (it was left open before).
            ("one_net", [logo("LOGO1", -9, 9, "1")] + pads_a, 1, 1),
            # Two nets must cross one aperture: one is rolled back, never a bridge.
            ("two_nets_one_logo", [logo("LOGO1", -9, 9, "1")] + pads_a + pads_b, 2, 1),
            # Abutting apertures are separate claims: one net each, both routed.
            ("two_nets_two_logos", [logo("LOGO1", -9, 0, "1"), logo("LOGO2", 0, 9, "2")] + pads_a + pads_b, 2, 2),
        ]
        for name, parts, connections, routed in cases:
            with self.subTest(case=name), tempfile.TemporaryDirectory() as td:
                src, out, res = self._route_board(td, name, _board_shell(["", "NET_A", "NET_B"], "\n".join([wall] + nearby + parts)))
                with open(os.path.join(out, name + ".dsn"), encoding="utf-8") as f:
                    dsn = f.read()
                self.assertIn('"kr_graphic|mask|LOGO1|B.Mask|claim"', dsn)
                self.assertEqual(res["new_violations"], [], res)
                self.assertEqual(res["score"]["connections"], connections)
                self.assertEqual(res["score"]["routed"], routed, res["router"]["notes"])
                if routed < connections:
                    self.assertTrue(any("already claimed by net" in n for n in res["router"]["notes"]),
                                    res["router"]["notes"])

    def test_irrelevant_layers_produce_zero_keepouts(self):
        irrelevant = ("F.SilkS", "B.SilkS", "F.Fab", "B.Fab", "F.CrtYd", "B.CrtYd", "F.Paste", "B.Paste", "Dwgs.User")
        gfx = "\n".join(
            f'\t\t(fp_rect (start -2 -2) (end 2 2) (stroke (width 0.1) (type solid)) (fill yes) (layer "{ly}") '
            f'(uuid "f5000001-0000-4000-8000-0000000000{i:02d}"))'
            for i, ly in enumerate(irrelevant, start=10)
        )
        body = "\n".join([
            f"""\t(footprint "Synthetic:IrrelevantOnly" (layer "F.Cu") (at 96 98)
\t\t(uuid "f5000001-0000-4000-8000-000000000001")
\t\t(property "Reference" "U1" (at 0 -3 0) (layer "F.SilkS")
\t\t\t(uuid "f5000001-0000-4000-8000-000000000002") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
{gfx}
\t\t(pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu" "F.Mask") (net 1 "NET_A")
\t\t\t(uuid "f5000001-0000-4000-8000-000000000003"))
\t)""",
            _pad_fp("P2", 104, 98, 1, "NET_A", side="F", uid="91"),
        ])
        with tempfile.TemporaryDirectory() as td:
            src = os.path.join(td, "irrelevant.kicad_pcb")
            with open(src, "w", encoding="utf-8") as f:
                f.write(_board_shell(["", "NET_A"], body))
            board = pcbnew.LoadBoard(src)
            self.assertEqual(kr.add_graphic_keepouts(pcbnew, board), 0)
            _, out, res = self._route_board(td, "irrelevant_run", _board_shell(["", "NET_A"], body))
            with open(os.path.join(out, "irrelevant_run.dsn"), encoding="utf-8") as f:
                dsn_text = f.read()
            self.assertNotIn("kr_graphic|", dsn_text)
            self.assertEqual(res["new_violations"], [], res)
            self.assertEqual(res["score"]["routed"], 1)

    def test_shared_plugin_export_bridge_preserves_graphics_and_native_rules(self):
        # Exercises the shared IPC/SWIG plugin export path (hr_bridge.py -> export_for_routing(keep_pours=True))
        # on a disposable board carrying an NC jumper (B.Cu fp_poly + B.Mask fp_line) and native setup rules.
        body = "\n".join([
            _nc_jumper_fp("RP1", 100, 98, "B", (1, "NET_A"), (2, "NET_B"), with_mask=True, allow_smb=False),
            _pad_fp("P1", 105, 94, 1, "NET_A", side="B", uid="95"),
            _pad_fp("P2", 105, 102, 2, "NET_B", side="B", uid="96"),
        ])
        pcb_text = _board_shell(["", "NET_A", "NET_B"], body, pad_mask=0.05, min_w=0.25, allow_smb="no")
        with tempfile.TemporaryDirectory() as td:
            src = os.path.join(td, "plugin_board.kicad_pcb")
            dsn = os.path.join(td, "plugin_board.dsn")
            ses = os.path.join(td, "plugin_board.ses")
            rep = os.path.join(td, "plugin_board.route.json")
            routed = os.path.join(td, "plugin_board.routed.kicad_pcb")
            with open(src, "w", encoding="utf-8") as f:
                f.write(pcb_text)
            with open(src, "rb") as f:
                before_sha = hashlib.sha256(f.read()).hexdigest()

            out_buf = io.StringIO()
            with contextlib.redirect_stdout(out_buf):
                code = hr_bridge.main(["export", src, dsn])
            self.assertEqual(code, 0)
            self.assertEqual(json.loads(out_buf.getvalue()), {"pour_nets": []})

            # Source board file (its footprint graphics and native setup rules) must remain untouched!
            with open(src, "rb") as f:
                self.assertEqual(hashlib.sha256(f.read()).hexdigest(), before_sha)
            with open(dsn, encoding="utf-8") as f:
                dsn_text = f.read()
            self.assertIn('(keepout "kr_graphic|copper|RP1|B.Cu"', dsn_text)
            self.assertIn('(keepout "kr_graphic|mask|RP1|B.Mask"', dsn_text)
            self.assertIn("(rule (clearance 50))", dsn_text)

            # Route the bridge-exported DSN, import into the board copy, verify KiCad DRC and connectivity.
            proc = subprocess.run([ROUTER, "--input", dsn, "--output", ses, "--report", rep],
                                  capture_output=True, text=True, check=False)
            self.assertEqual(proc.returncode, 0, proc.stderr)
            kr.import_ses(src, ses, routed)
            base_drc_path = os.path.join(td, "base.drc.json")
            rtd_drc_path = os.path.join(td, "routed.drc.json")
            kr.drc(src, base_drc_path)
            kr.drc(routed, rtd_drc_path)
            jumper_uuids = {
                "f0000002-0000-4000-8000-000000000013",
                "f0000002-0000-4000-8000-000000000014",
                "f0000002-0000-4000-8000-000000000015",
                "f0000002-0000-4000-8000-000000000016",
            }
            self._assert_no_route_induced_drc(base_drc_path, rtd_drc_path, jumper_uuids, routed)
            with open(rep, encoding="utf-8") as f:
                rep_data = json.load(f)
            sc, _ = kr.scored(src, routed, False, False, rep_data)
            self.assertEqual(sc["connections"], 2)
            self.assertEqual(sc["routed"], 2)
            self.assertEqual(sc["unconnected"], 0)
            def native_source(path):
                board = pcbnew.LoadBoard(path)
                ds = board.GetDesignSettings()
                geometry = {}
                for fp in board.GetFootprints():
                    for item in fp.GraphicalItems():
                        layer = item.GetLayer()
                        geometry[item.m_Uuid.AsString()] = (fp.GetReference(), layer, item.GetNetCode(),
                                                            kr._item_polygons_nm(pcbnew, item, layer))
                return geometry, (ds.m_SolderMaskExpansion, ds.m_SolderMaskMinWidth,
                                  ds.m_SolderMaskToCopperClearance, ds.m_AllowSoldermaskBridgesInFPs)

            source_geometry, source_rules = native_source(src)
            self.assertEqual(len(source_geometry), 2)
            self.assertEqual(source_rules, (50000, 250000, 0, False))
            self.assertEqual(native_source(routed), (source_geometry, source_rules))


if __name__ == "__main__":
    unittest.main()
