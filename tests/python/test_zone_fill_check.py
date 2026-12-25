#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan item 325: check saved zone fills before a DC result.

Offline cases test --dc-cases on synthetic boards (saved fill, old fill with track/via/pad,
and missing fill). Live cases (mandatory when KR_REQUIRE_LIVE=1) test ecc83-pp and StickHub
in four states with KiCad 10.0.9 zone refill: saved fill, old fill, refilled, and no fill.
"""
import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROUTER = os.environ.get("KR_ROUTER", "")
KICAD_CLI = shutil.which("kicad-cli")
REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"

DEMO_ROOTS = (
    "/usr/share/kicad/demos",
    "/usr/local/share/kicad/demos",
    "C:/Program Files/KiCad/10.0/share/kicad/demos",
    "/Applications/KiCad/KiCad.app/Contents/SharedSupport/demos",
)

TOKEN_RE = re.compile(r'\s*(\(|\)|"(?:\\.|[^"\\])*"|[^\s()"]+)')


def find_demo(rel_path):
    for root in DEMO_ROOTS:
        cand = os.path.join(root, rel_path)
        if os.path.exists(cand):
            return cand
    return None


def parse_sexpr(text):
    stack = [[]]
    for m in TOKEN_RE.finditer(text):
        tok = m.group(1)
        if tok == "(":
            lst = []
            stack[-1].append(lst)
            stack.append(lst)
        elif tok == ")":
            stack.pop()
        elif tok.startswith('"'):
            stack[-1].append(tok[1:-1].replace('\\"', '"').replace('\\\\', '\\'))
        else:
            stack[-1].append(tok)
    return stack[0][0]


def strip_filled_polygons(text):
    out = []
    i = 0
    n = len(text)
    while i < n:
        idx = text.find("(filled_polygon", i)
        if idx == -1:
            out.append(text[i:])
            break
        out.append(text[i:idx])
        depth = 0
        j = idx
        while j < n:
            ch = text[j]
            if ch == '"':
                j += 1
                while j < n and text[j] != '"':
                    if text[j] == '\\':
                        j += 1
                    j += 1
            elif ch == '(':
                depth += 1
            elif ch == ')':
                depth -= 1
                if depth == 0:
                    j += 1
                    break
            j += 1
        i = j
    return "".join(out)


def inspect_targets(text, ref_a, pin_a, ref_b, pin_b):
    root = parse_sexpr(text)
    other_net = None
    gnd_layers = []
    coords = {}
    for item in root[1:]:
        if not isinstance(item, list) or not item:
            continue
        head = item[0]
        if head == "net" and len(item) >= 3:
            nid, nname = int(item[1]), str(item[2])
            if nname and nname != "GND" and other_net is None:
                other_net = (nid, nname)
        elif head == "zone":
            net_name = ""
            layers = []
            has_fill = False
            for ch in item[1:]:
                if isinstance(ch, list) and ch:
                    if ch[0] == "net_name" and len(ch) >= 2:
                        net_name = str(ch[1])
                    elif ch[0] == "layer" and len(ch) >= 2:
                        layers.append(str(ch[1]))
                    elif ch[0] == "layers":
                        layers.extend(str(x) for x in ch[1:])
                    elif ch[0] == "filled_polygon":
                        has_fill = True
            if net_name == "GND" and has_fill:
                gnd_layers.extend(layers)
        elif head in ("footprint", "module"):
            ref = ""
            fx, fy, frot = 0.0, 0.0, 0.0
            pads = []
            for ch in item[1:]:
                if not isinstance(ch, list) or not ch:
                    continue
                if ch[0] == "at" and len(ch) >= 3:
                    fx, fy = float(ch[1]), float(ch[2])
                    if len(ch) >= 4:
                        frot = float(ch[3])
                elif ch[0] == "property" and len(ch) >= 3 and ch[1] == "Reference":
                    ref = str(ch[2])
                elif ch[0] == "fp_text" and len(ch) >= 3 and ch[1] == "reference":
                    ref = str(ch[2])
                elif ch[0] == "pad" and len(ch) >= 2:
                    pnum = str(ch[1])
                    px, py = 0.0, 0.0
                    for pch in ch[2:]:
                        if isinstance(pch, list) and pch and pch[0] == "at" and len(pch) >= 3:
                            px, py = float(pch[1]), float(pch[2])
                    pads.append((pnum, px, py))
            if ref in (ref_a, ref_b):
                rad = math.radians(frot)
                c, s = math.cos(rad), math.sin(rad)
                for pnum, px, py in pads:
                    if (ref == ref_a and pnum == pin_a) or (ref == ref_b and pnum == pin_b):
                        coords[(ref, pnum)] = (fx + px * c + py * s, fy - px * s + py * c)
    return coords, other_net, sorted(set(gnd_layers))


def inject_track(text, x0, y0, x1, y1, width, layer, net_id):
    seg = (
        f'  (segment (start {x0:.3f} {y0:.3f}) (end {x1:.3f} {y1:.3f}) '
        f'(width {width:.3f}) (layer "{layer}") (net {net_id}) '
        '(uuid "99999999-8888-4777-8666-555555555555"))\n'
    )
    pos = text.rfind(")")
    return text[:pos] + seg + text[pos:]


SYNTHETIC_BASE = """(kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
  (net 0 "")
  (net 1 "GND")
  (net 2 "SIG")
  (footprint "Pad" (layer "F.Cu") (at 2 5) (property "Reference" "J1")
    (pad "1" thru_hole circle (at 0 0) (size 1 1) (drill 0.5) (layers "*.Cu") (net 1 "GND")))
  (footprint "Pad" (layer "F.Cu") (at 18 5) (property "Reference" "J2")
    (pad "1" thru_hole circle (at 0 0) (size 1 1) (drill 0.5) (layers "*.Cu") (net 1 "GND")))
  (zone (net 1) (net_name "GND") (layer "B.Cu") (uuid "11111111-2222-3333-4444-555555555555")
    (name "GND_BACK")
    (connect_pads (clearance 0.2))
    (min_thickness 0.2)
    (polygon (pts (xy 0 0) (xy 20 0) (xy 20 10) (xy 0 10)))
    {fill}
  )
  {extra}
)
"""


class OfflineZoneFillCheckTest(unittest.TestCase):
    def setUp(self):
        if not ROUTER or not os.path.exists(ROUTER):
            self.skipTest("KR_ROUTER is not set")

    def run_dc(self, pcb_text, tmpdir, name="board"):
        pcb_path = os.path.join(tmpdir, f"{name}.kicad_pcb")
        cases_path = os.path.join(tmpdir, f"{name}_cases.json")
        report_path = os.path.join(tmpdir, f"{name}_report.json")
        with open(pcb_path, "w", encoding="utf-8", newline="\n") as f:
            f.write(pcb_text)
        cases = {
            "schema_version": 1,
            "grid_pitch_um": 250,
            "cases": [{
                "name": "gnd",
                "net": "GND",
                "reference": {"ref": "J1", "pin": "1"},
                "terminals": [{"ref": "J2", "pin": "1", "current_a": -1.0}],
            }],
        }
        with open(cases_path, "w", encoding="utf-8", newline="\n") as f:
            json.dump(cases, f)
        proc = subprocess.run(
            [ROUTER, "--pcb-in", pcb_path, "--dc-cases", cases_path, "--report", report_path],
            capture_output=True, text=True, check=False,
        )
        data = None
        if os.path.exists(report_path):
            with open(report_path, encoding="utf-8") as f:
                data = json.load(f)
        return proc.returncode, proc.stderr, data

    def test_synthetic_states(self):
        fill = '(filled_polygon (layer "B.Cu") (pts (xy 0 0) (xy 20 0) (xy 20 10) (xy 0 10)))'
        with tempfile.TemporaryDirectory(prefix="hr-325-off-") as tmp:
            rc, err, data = self.run_dc(SYNTHETIC_BASE.format(fill=fill, extra=""), tmp, "clean")
            self.assertEqual(rc, 0, err)
            zfc = data["cases"][0]["zone_fill_check"]
            self.assertEqual(zfc["status"], "ok")
            self.assertIn("too small", zfc["limitation"])

            for kind, extra, expect in (
                ("track", '(segment (start 10 -1) (end 10 11) (width 0.5) (layer "B.Cu") (net 2))', "track on net SIG"),
                ("via", '(via (at 10 5) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 2))', "via on net SIG"),
                ("pad", '(footprint "U" (layer "B.Cu") (at 10 5) (property "Reference" "U9") '
                        '(pad "3" smd rect (at 0 0) (size 1 1) (layers "B.Cu") (net 2 "SIG")))', "pad U9-3 on net SIG"),
            ):
                with self.subTest(kind=kind):
                    rc, err, data = self.run_dc(SYNTHETIC_BASE.format(fill=fill, extra=extra), tmp, kind)
                    self.assertEqual(rc, 4)
                    self.assertIsNone(data)
                    self.assertIn("GND_BACK", err)
                    self.assertIn("B.Cu", err)
                    self.assertIn(expect, err)
                    self.assertIn("Refill all zones in KiCad", err)

            rc, err, data = self.run_dc(SYNTHETIC_BASE.format(fill="", extra=""), tmp, "nofill")
            self.assertEqual(rc, 4)
            self.assertIn("no copper path", err)
            self.assertIn("GND_BACK", err)
            self.assertIn("B.Cu", err)


class LiveFourStateZoneFillTest(unittest.TestCase):
    def test_ecc83_and_stickhub_four_states(self):
        ecc83 = find_demo("ecc83/ecc83-pp.kicad_pcb")
        stickhub = find_demo("stickhub/StickHub.kicad_pcb")
        if not (ROUTER and os.path.exists(ROUTER) and KICAD_CLI and ecc83 and stickhub):
            if REQUIRE_LIVE:
                self.fail("KR_REQUIRE_LIVE=1 requires KR_ROUTER, kicad-cli, ecc83-pp, and StickHub")
            self.skipTest("live KiCad demos or KR_ROUTER not available")

        specs = [
            ("ecc83-pp", ecc83, "R4", "2", "P3", "2", 60.0, False),
            ("StickHub", stickhub, "J1", "4", "C38", "2", 40.0, True),
        ]
        with tempfile.TemporaryDirectory(prefix="hr-325-live-") as tmp:
            for name, src_pcb, ref_a, pin_a, ref_b, pin_b, span, refilled_passes in specs:
                with self.subTest(board=name):
                    with open(src_pcb, encoding="utf-8") as f:
                        orig = f.read()
                    coords, other_net, gnd_layers = inspect_targets(orig, ref_a, pin_a, ref_b, pin_b)
                    p1, p2 = coords[(ref_a, pin_a)], coords[(ref_b, pin_b)]
                    mx, my = (p1[0] + p2[0]) / 2.0, (p1[1] + p2[1]) / 2.0
                    dx, dy = p2[0] - p1[0], p2[1] - p1[1]
                    length = math.hypot(dx, dy)
                    nx, ny = -dy / length, dx / length
                    x0, y0 = mx - nx * span, my - ny * span
                    x1, y1 = mx + nx * span, my + ny * span

                    bdir = os.path.join(tmp, name)
                    os.makedirs(bdir, exist_ok=True)
                    cases_path = os.path.join(bdir, "cases.json")
                    with open(cases_path, "w", encoding="utf-8", newline="\n") as f:
                        json.dump({
                            "schema_version": 1,
                            "grid_pitch_um": 250,
                            "cases": [{
                                "name": f"{name}_gnd",
                                "net": "GND",
                                "reference": {"ref": ref_a, "pin": pin_a},
                                "terminals": [{"ref": ref_b, "pin": pin_b, "current_a": -1.0}],
                            }],
                        }, f)

                    def copy_proj(dst):
                        for ext in (".kicad_pro", ".kicad_dru"):
                            cand = os.path.splitext(src_pcb)[0] + ext
                            if os.path.exists(cand):
                                shutil.copyfile(cand, os.path.splitext(dst)[0] + ext)

                    def run_dc(pcb_path, tag):
                        rep = os.path.join(bdir, f"{tag}.json")
                        p = subprocess.run(
                            [ROUTER, "--pcb-in", pcb_path, "--dc-cases", cases_path, "--report", rep],
                            capture_output=True, text=True, check=False,
                        )
                        data = None
                        if os.path.exists(rep):
                            with open(rep, encoding="utf-8") as rf:
                                data = json.load(rf)
                        return p.returncode, p.stderr, data

                    # 1. Saved fill
                    p_saved = os.path.join(bdir, "saved.kicad_pcb")
                    shutil.copyfile(src_pcb, p_saved)
                    copy_proj(p_saved)
                    rc1, err1, d1 = run_dc(p_saved, "saved")
                    self.assertEqual(rc1, 0, err1)
                    self.assertEqual(d1["cases"][0]["zone_fill_check"]["status"], "ok")
                    saved_drop = d1["cases"][0]["drop_mv"]
                    self.assertGreater(saved_drop, 0.0)

                    # 2. Old fill (1 mm foreign track across ground pour, no refill)
                    old_text = orig
                    for layer in gnd_layers:
                        old_text = inject_track(old_text, x0, y0, x1, y1, 1.0, layer, other_net[0])
                    p_old = os.path.join(bdir, "old.kicad_pcb")
                    with open(p_old, "w", encoding="utf-8", newline="\n") as f:
                        f.write(old_text)
                    copy_proj(p_old)
                    rc2, err2, d2 = run_dc(p_old, "old")
                    self.assertEqual(rc2, 4)
                    self.assertIsNone(d2)
                    self.assertIn("old zone fill", err2)
                    self.assertIn("Refill all zones in KiCad", err2)

                    # 3. Refilled in KiCad 10.0.9
                    p_ref = os.path.join(bdir, "refilled.kicad_pcb")
                    shutil.copyfile(p_old, p_ref)
                    copy_proj(p_ref)
                    subprocess.run(
                        [KICAD_CLI, "pcb", "drc", "--format", "json", "--severity-error",
                         "--refill-zones", "--save-board", "--output", os.path.join(bdir, "drc.json"), p_ref],
                        capture_output=True, text=True, check=True,
                    )
                    rc3, err3, d3 = run_dc(p_ref, "refilled")
                    if refilled_passes:
                        self.assertEqual(rc3, 0, err3)
                        self.assertEqual(d3["cases"][0]["zone_fill_check"]["status"], "ok")
                        self.assertGreater(d3["cases"][0]["drop_mv"], saved_drop)
                    else:
                        self.assertEqual(rc3, 4)
                        self.assertIn("no copper path", err3)
                        self.assertNotIn("old zone fill", err3)

                    # 4. No fill
                    p_none = os.path.join(bdir, "nofill.kicad_pcb")
                    with open(p_none, "w", encoding="utf-8", newline="\n") as f:
                        f.write(strip_filled_polygons(orig))
                    copy_proj(p_none)
                    rc4, err4, d4 = run_dc(p_none, "nofill")
                    self.assertEqual(rc4, 4)
                    self.assertIn("no copper path", err4)
                    self.assertIn("has no saved fill on layer", err4)


if __name__ == "__main__":
    unittest.main()
