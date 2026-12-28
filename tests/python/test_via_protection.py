#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan items 267 and 327: via protection and version-aware KiCad via-tenting defaults."""
import contextlib
import importlib.util
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import kicad_noswig as ns  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402

FIXTURES = os.path.join(ROOT, "tests", "fixtures", "via_protection")
NAMES = ("tented_only", "filled_capped", "not_stated")
FIELDS = ("tenting", "covering", "plugging", "capping", "filling")
VERSIONS = (20171130, 20211014, 20221018, 20230121, 20240108, 20241229, 20250227, 20250228, 20260206)


def read(name):
    with open(os.path.join(FIXTURES, name + ".kicad_pcb"), encoding="utf-8") as f:
        return f.read()


def session(x_mm):
    x = round(x_mm * 10000)
    return f"""(session a.ses (base_design a.dsn) (routes (resolution um 10) (parser (host_cad "test"))
      (library_out (padstack "Via[0-1]_600:300_um" (shape (circle F.Cu 6000 0 0))
        (shape (circle B.Cu 6000 0 0)) (attach off)))
      (network_out (net SIG (wire (path F.Cu 2500 50000 -50000 {x} -50000))
        (wire (path B.Cu 2500 {x} -50000 150000 -50000)) (via "Via[0-1]_600:300_um" {x} -50000)))))"""


def fields(text):
    """The protection fields of the one via, without white space."""
    via, = ns.parse_board(text)["vias"]
    return ["".join(text[n.start:n.end].split()) for n in via["node"].items[1:] if n.is_list and n.head in FIELDS]


def defaults(setup, version=20260206):
    text = f'(kicad_pcb (version {version}) (layers (0 "F.Cu" signal) (2 "B.Cu" signal)) {setup})'
    state = ns._default_via_protection(ns.parse_board(text))
    return sorted(k if isinstance(k, str) else " ".join(k) for k, on in state.items() if on)


def tenting_board(version, setup="", via_extra="", *, include_mask_graphic=False, side="F"):
    """Minimal valid KiCad 5..10 board for comparing board-level and per-via tenting."""
    cu = side + ".Cu"
    mask = side + ".Mask"
    if version >= 20260000:
        layers = ('(layers (0 "F.Cu" signal) (2 "B.Cu" signal) (1 "F.Mask" user) (3 "B.Mask" user) '
                  '(5 "F.SilkS" user) (25 "Edge.Cuts" user))')
        nets = ""
        ref_a = '(property "Reference" "J1" (at 0 -2 0) (layer "F.SilkS"))'
        ref_b = '(property "Reference" "J2" (at 0 -2 0) (layer "F.SilkS"))'
        net_a, net_b, via_net = '(net "A")', '(net "B")', '(net "B")'
    else:
        layers = ('(layers (0 "F.Cu" signal) (31 "B.Cu" signal) (38 "B.Mask" user) (39 "F.Mask" user) '
                  '(37 "F.SilkS" user) (44 "Edge.Cuts" user))')
        nets = '(net 0 "") (net 1 "A") (net 2 "B")'
        ref_a = '(fp_text reference "J1" (at 0 -2) (layer "F.SilkS"))'
        ref_b = '(fp_text reference "J2" (at 0 -2) (layer "F.SilkS"))'
        net_a, net_b, via_net = '(net 1 "A")', '(net 2 "B")', '(net 2)'
    graphic = ""
    if include_mask_graphic:
        graphic = (f'(gr_rect (start 95 97) (end 100 99) (stroke (width 0) (type solid)) '
                   f'(fill yes) (layer "{mask}"))')
    return (
        f'(kicad_pcb (version {version}) (generator "pcbnew") {layers} {setup} {nets}\n'
        f'  (gr_rect (start 90 90) (end 115 110) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts"))\n'
        f'  {graphic}\n'
        f'  (footprint "T:J1" (layer "{cu}") (at 96 98) {ref_a}\n'
        f'    (pad "1" smd rect (at 0 0) (size 1 1) (layers "{cu}" "{mask}") {net_a}))\n'
        f'  (footprint "T:J2" (layer "{cu}") (at 108 98) {ref_b}\n'
        f'    (pad "1" smd rect (at 0 0) (size 1 1) (layers "{cu}" "{mask}") {net_b}))\n'
        f'  (via (at 100.55 98) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") {via_extra} {via_net})\n'
        f')\n'
    )


def mask_keepout_signatures(dsn_text):
    """Extract normalized (name, layer, clearance_um, via_clearance_um) tuples for mask keepouts."""
    pat = re.compile(
        r'\(keepout "(kr_graphic\|mask\|[^"]+)" \(polygon (\S+) 0 [^)]+\)'
        r' \(rule \(clearance ([^)]+)\)(?: \(clearance ([^ ]+) \(type via_via\)\))?\)\)'
    )
    out = []
    for name, layer, clr, vclr in pat.findall(dsn_text):
        c = round(float(clr), 3)
        vc = round(float(vclr), 3) if vclr else c
        out.append((name, layer, c, vc))
    return sorted(out)


class TextImport(unittest.TestCase):
    def imported(self, name, x_mm):
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            out = ns.import_ses_text(read(name), session(x_mm))
        return out, err.getvalue()

    def test_fixtures_keep_the_type_of_a_via_that_stays(self):
        for name in NAMES:
            # A DSN export and a session can move a coordinate by less than 1 um.
            for x_mm in (10, 10.0006):
                with self.subTest(name=name, x_mm=x_mm):
                    out, err = self.imported(name, x_mm)
                    self.assertEqual(fields(out), fields(read(name)))
                    self.assertEqual(err, "")

    def test_only_a_type_that_differs_from_the_board_is_a_loss(self):
        for name in NAMES:
            with self.subTest(name=name):
                out, err = self.imported(name, 12)
                self.assertEqual(fields(out), [])
                self.assertEqual("via_protection_dropped: 1 via(s)" in err, name == "filled_capped")
        self.assertIn("SIG at (10, 5) mm", self.imported("filled_capped", 12)[1])

    def test_board_defaults_agree_with_kicad(self):
        both = ["tenting back", "tenting front"]
        self.assertEqual(defaults(""), both)
        self.assertEqual(defaults("(setup (tenting front))"), ["tenting front"])
        self.assertEqual(defaults("(setup (tenting (front no) (back yes)))"), ["tenting back"])
        self.assertEqual(defaults("(setup (tenting none))"), [])
        self.assertEqual(defaults("(setup (tenting front back) (pcbplotparams (viasonmask yes)))"), [])
        self.assertEqual(defaults("(setup (pcbplotparams (viasonmask yes)) (tenting front back))"), both)
        self.assertEqual(defaults("(setup (tenting none) (pcbplotparams (viasonmask no)))"), both)
        self.assertEqual(defaults("(setup (pcbplotparams (viasonmask no)) (tenting none))"), [])
        self.assertEqual(defaults("(setup (tenting (front yes) (back no)) (pcbplotparams (layerselection 0x1)))"),
                         ["tenting front"])
        self.assertEqual(defaults("(setup (plugging (front yes) (back no)) (capping yes) (filling yes))"),
                         ["capping", "filling", "plugging front"] + both)
        self.assertEqual(defaults("(setup (capping yes) (covering front))", version=20241229), both)

    def test_version_aware_tenting_defaults_and_via_overrides_in_parse_board(self):
        # Plan item 327: parse_board uses the KiCad 10.0.9 default (tented both faces) across
        # all file versions, ignores .kicad_pro tent_vias_front/back, obeys document order
        # between (tenting ...) and (pcbplotparams (viasonmask ...)), and resolves per-via overrides.
        with tempfile.TemporaryDirectory() as td:
            pro_path = os.path.join(td, "b.kicad_pro")
            with open(pro_path, "w", encoding="utf-8") as f:
                json.dump({"board": {"design_settings": {
                    "defaults": {"tent_vias_front": False, "tent_vias_back": False},
                }}}, f)
            pcb_path = os.path.join(td, "b.kicad_pcb")
            for ver in VERSIONS:
                with self.subTest(version=ver):
                    b_none = ns.parse_board(tenting_board(ver, ""), board_path=pcb_path)
                    self.assertTrue(b_none["design_settings"]["tent_vias_front"])
                    self.assertTrue(b_none["design_settings"]["tent_vias_back"])
                    self.assertTrue(b_none["vias"][0]["tent_front"])
                    self.assertTrue(b_none["vias"][0]["tent_back"])

                    b_setup = ns.parse_board(
                        tenting_board(ver, "(setup (pad_to_mask_clearance 0.05))", "(tenting (front no) (back none))"),
                        board_path=pcb_path,
                    )
                    self.assertTrue(b_setup["design_settings"]["tent_vias_front"])
                    self.assertTrue(b_setup["design_settings"]["tent_vias_back"])
                    self.assertFalse(b_setup["vias"][0]["tent_front"])
                    self.assertTrue(b_setup["vias"][0]["tent_back"])

                    b_exp = ns.parse_board(
                        tenting_board(ver, "(setup (tenting none))", "(tenting front)"),
                        board_path=pcb_path,
                    )
                    self.assertFalse(b_exp["design_settings"]["tent_vias_front"])
                    self.assertFalse(b_exp["design_settings"]["tent_vias_back"])
                    self.assertTrue(b_exp["vias"][0]["tent_front"])
                    self.assertFalse(b_exp["vias"][0]["tent_back"])

    def test_blind_via_only_affects_outer_layer_in_span(self):
        text = (
            '(kicad_pcb (version 20260206) (generator "pcbnew")\n'
            '  (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal)\n'
            '          (1 "F.Mask" user) (3 "B.Mask" user) (25 "Edge.Cuts" user))\n'
            '  (setup (pad_to_mask_clearance 0.05) (solder_mask_min_width 0.25) (tenting none))\n'
            '  (gr_rect (start 90 90) (end 115 110) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts"))\n'
            '  (gr_rect (start 95 97) (end 100 99) (stroke (width 0) (type solid)) (fill yes) (layer "B.Mask"))\n'
            '  (footprint "T:J1" (layer "B.Cu") (at 96 98) (property "Reference" "J1")\n'
            '    (pad "1" smd rect (at 0 0) (size 1 1) (layers "B.Cu" "B.Mask") (net "A")))\n'
            '  (via blind (at 100.5 98) (size 0.6) (drill 0.3) (layers "F.Cu" "In1.Cu") (net "B"))\n'
            ')\n'
        )
        dsn = ns.export_dsn_text(text, "blind.dsn", keep_tracks=True)
        # Blind via spans F.Cu..In1.Cu, so it cannot expose net B on B.Mask: A stays sole owner.
        self.assertIn('"kr_graphic|mask|board|B.Mask|net=41"', dsn)


class PcbnewImport(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        require_live = os.environ.get("KR_REQUIRE_LIVE") == "1"
        try:
            import pcbnew
        except ImportError:
            if require_live:
                raise AssertionError("KR_REQUIRE_LIVE=1 but pcbnew is not installed")
            raise unittest.SkipTest("pcbnew is not installed")
        if not hasattr(pcbnew.PCB_VIA, "GetFillingMode"):
            if require_live:
                raise AssertionError("KR_REQUIRE_LIVE=1 but KiCad 10 is required")
            raise unittest.SkipTest("KiCad 10 is necessary")
        cls.pcbnew = pcbnew

    def modes(self, board):
        via, = [t for t in board.GetTracks() if t.Type() == self.pcbnew.PCB_VIA_T]
        return [getattr(via, f"Get{name}Mode")() for name, _ in kr.VIA_PROTECTION]

    def test_fixtures_return_from_kicad_without_change(self):
        with tempfile.TemporaryDirectory() as tmp:
            ses, out = os.path.join(tmp, "a.ses"), os.path.join(tmp, "a.kicad_pcb")
            for name in NAMES:
                before = self.modes(self.pcbnew.LoadBoard(os.path.join(FIXTURES, name + ".kicad_pcb")))
                for x_mm in (10, 12):
                    with self.subTest(name=name, x_mm=x_mm):
                        with open(ses, "w", encoding="utf-8") as f:
                            f.write(session(x_mm))
                        board = self.pcbnew.LoadBoard(os.path.join(FIXTURES, name + ".kicad_pcb"))
                        err = io.StringIO()
                        with contextlib.redirect_stderr(err):
                            self.assertTrue(kr.import_session(self.pcbnew, board, ses))
                        self.assertTrue(self.pcbnew.SaveBoard(out, board))
                        self.assertEqual(self.modes(self.pcbnew.LoadBoard(out)), before if x_mm == 10 else [0] * 8)
                        self.assertEqual("via_protection_dropped" in err.getvalue(),
                                         x_mm == 12 and name == "filled_capped")

    @unittest.skipUnless(sys.platform == "linux" and shutil.which("Xvfb") and shutil.which("pcbnew"),
                         "the IPC editor check needs Linux, Xvfb and pcbnew")
    def test_ipc_replacement_keeps_all_eight_modes_in_the_saved_board(self):
        from functools import partial
        from unittest import mock
        import ipc_headless_check as ipc
        if not os.environ.get("KR_REQUIRE_LIVE") and not importlib.util.find_spec("kipy"):
            self.skipTest("kicad-python is not installed")
        with mock.patch.object(sys, "path", [ipc.PLUGIN] + sys.path):
            import hr_kicad

        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "protected.kicad_pcb")
            protection = ("(tenting (front no) (back yes)) (covering (front yes) (back no)) "
                          "(plugging (front no) (back yes)) (capping yes) (filling yes)")
            with open(path, "w", encoding="utf-8") as f:
                f.write(tenting_board(20260206, via_extra=protection))
            before = self.modes(self.pcbnew.LoadBoard(path))
            self.assertEqual(before, [2, 1, 1, 2, 2, 1, 1, 1])
            editor = ipc.Editor(path, tmp)
            sockets = partial(ipc.socket_candidates, folder=os.path.join(tmp, "kicad"))
            try:
                with mock.patch.dict(os.environ, TMPDIR=tmp), mock.patch.object(ipc, "socket_candidates", sockets):
                    editor.start()
                live = hr_kicad.LiveBoard(editor.kicad)
                old = {"kind": "via", "net": "B", "pos": [100550000, 98000000],
                       "diameter": 600000, "drill": 300000}
                new = dict(old, diameter=800000, drill=400000)
                create, remove, _ = live.plan({"remove": [old], "add": [new]})
                self.assertEqual(live.apply(create, remove, "resize via"), (1, 1))
                editor.board.save()
            finally:
                editor.stop()
            saved = self.pcbnew.LoadBoard(path)
            self.assertEqual(self.modes(saved), before)
            via, = [t for t in saved.GetTracks() if t.Type() == self.pcbnew.PCB_VIA_T]
            self.assertEqual(via.GetDrillValue(), 400000)

    def test_live_kicad_tenting_defaults_and_dsn_parity_across_versions(self):
        # Plan item 327: compare board-level and per-via tenting AND exported DSNs between
        # live KiCad 10.0.9 (pcbnew) and the SWIG-free path across KiCad 6..10 file versions.
        pro = {
            "board": {"design_settings": {"rules": {
                "min_clearance": 0.1,
                "solder_mask_to_copper_clearance": 0.05,
            }, "rule_severities": {"solder_mask_bridge": "error"}}},
            "net_settings": {"classes": [{"name": "Default", "clearance": 0.1, "track_width": 0.2,
                                          "via_diameter": 0.6, "via_drill": 0.3}]},
        }
        sm = "(pad_to_mask_clearance 0.15) (solder_mask_min_width 0.25)"
        cases = [
            # 1. Boards without any tenting entry across KiCad 6..10 versions
            ("v6_no_setup", 20211014, "", "", "F"),
            ("v6_no_tenting", 20211014, f"(setup {sm})", "", "F"),
            ("v7_no_tenting", 20221018, f"(setup {sm})", "", "F"),
            ("v8_no_tenting", 20240108, f"(setup {sm})", "", "F"),
            ("v9_no_tenting", 20241229, f"(setup {sm})", "", "F"),
            ("v10_no_tenting", 20260206, f"(setup {sm})", "", "F"),
            # 2. Explicit board-level tenting and viasonmask document order
            ("v6_viasonmask_yes", 20211014, f"(setup {sm} (pcbplotparams (viasonmask yes)))", "", "F"),
            ("v6_viasonmask_no", 20211014, f"(setup {sm} (pcbplotparams (viasonmask no)))", "", "F"),
            ("v9_tenting_none", 20241229, f"(setup {sm} (tenting none))", "", "F"),
            ("v9_tenting_front_only", 20241229, f"(setup {sm} (tenting front))", "", "B"),
            ("v10_tenting_fn_by", 20260206, f"(setup {sm} (tenting (front no) (back yes)))", "", "F"),
            ("v10_viasonmask_after_tenting", 20260206,
             f"(setup {sm} (tenting front back) (pcbplotparams (viasonmask yes)))", "", "F"),
            ("v10_tenting_after_viasonmask", 20260206,
             f"(setup {sm} (pcbplotparams (viasonmask yes)) (tenting front back))", "", "F"),
            # 3. Per-via overrides differing from the board default
            ("v10_default_via_front_no", 20260206, f"(setup {sm})",
             "(tenting (front no) (back yes))", "F"),
            ("v10_board_none_via_front_yes", 20260206, f"(setup {sm} (tenting none))",
             "(tenting (front yes) (back no))", "F"),
            ("v9_board_none_via_back_yes", 20241229, f"(setup {sm} (tenting none))",
             "(tenting back)", "B"),
        ]
        with tempfile.TemporaryDirectory(prefix="hr-tent-live-") as td:
            for label, ver, setup, via_ex, side in cases:
                with self.subTest(case=label):
                    case_dir = os.path.join(td, label)
                    os.makedirs(case_dir)
                    pcb_path = os.path.join(case_dir, "b.kicad_pcb")
                    pro_path = os.path.join(case_dir, "b.kicad_pro")
                    text = tenting_board(ver, setup, via_ex, include_mask_graphic=True, side=side)
                    with open(pcb_path, "w", encoding="utf-8") as f:
                        f.write(text)
                    with open(pro_path, "w", encoding="utf-8") as f:
                        json.dump(pro, f)

                    # 1. Compare parsed board & via tenting with live pcbnew
                    kboard = self.pcbnew.LoadBoard(pcb_path)
                    self.assertIsNotNone(kboard)
                    kds = kboard.GetDesignSettings()
                    kvia, = [t for t in kboard.GetTracks() if t.Type() == self.pcbnew.PCB_VIA_T]
                    parsed = ns.parse_board(text, board_path=pcb_path)
                    self.assertEqual(parsed["design_settings"]["tent_vias_front"], bool(kds.m_TentViasFront))
                    self.assertEqual(parsed["design_settings"]["tent_vias_back"], bool(kds.m_TentViasBack))
                    self.assertEqual(parsed["vias"][0]["tent_front"], bool(kvia.IsTented(self.pcbnew.F_Cu)))
                    self.assertEqual(parsed["vias"][0]["tent_back"], bool(kvia.IsTented(self.pcbnew.B_Cu)))

                    # 2. Compare prepare (stripped) DSN mask keepouts between SWIG and SWIG-free
                    _, swig_prep = kr.prepare(pcb_path, os.path.join(case_dir, "swig_prep"),
                                              reader=kr.BoardReader(False))
                    _, free_prep = kr.prepare(pcb_path, os.path.join(case_dir, "free_prep"),
                                              reader=kr.BoardReader(True))
                    with open(swig_prep, encoding="utf-8") as f:
                        swig_prep_text = f.read()
                    with open(free_prep, encoding="utf-8") as f:
                        free_prep_text = f.read()
                    self.assertEqual(mask_keepout_signatures(free_prep_text), mask_keepout_signatures(swig_prep_text))

                    # 3. Compare export_for_routing (existing via kept) DSN mask keepouts
                    swig_inc = os.path.join(case_dir, "swig_inc.dsn")
                    free_inc = os.path.join(case_dir, "free_inc.dsn")
                    kr.export_for_routing(pcb_path, swig_inc, keep_pours=False, reader=kr.BoardReader(False))
                    kr.export_for_routing(pcb_path, free_inc, keep_pours=False, reader=kr.BoardReader(True))
                    with open(swig_inc, encoding="utf-8") as f:
                        swig_inc_text = f.read()
                    with open(free_inc, encoding="utf-8") as f:
                        free_inc_text = f.read()
                    self.assertEqual(mask_keepout_signatures(free_inc_text), mask_keepout_signatures(swig_inc_text))

    def test_live_kicad_drc_agrees_with_via_tenting(self):
        if not shutil.which("kicad-cli"):
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("KR_REQUIRE_LIVE=1 but kicad-cli is not installed")
            self.skipTest("kicad-cli not installed")
        # Pad at (96,98) 1x1 mm + via at (96,99.25) dia 0.6 mm -> copper gap = 0.45 mm.
        # With pad_to_mask_clearance = 0.25 mm: untented via -> 0.25+0.25 > 0.45 -> bridge; tented -> no bridge.
        pro = {"board": {"design_settings": {
            "rules": {"min_clearance": 0.1, "solder_mask_to_copper_clearance": 0.0, "solder_mask_min_width": 0.0},
            "rule_severities": {"solder_mask_bridge": "error"},
        }}}
        drc_cases = [
            ("v6_default_tented", 20211014, "(setup (pad_to_mask_clearance 0.25))", "", False),
            ("v6_viasonmask_yes", 20211014, "(setup (pad_to_mask_clearance 0.25) (pcbplotparams (viasonmask yes)))", "", True),
            ("v10_default_tented", 20260206, "(setup (pad_to_mask_clearance 0.25))", "", False),
            ("v10_board_untented", 20260206, "(setup (pad_to_mask_clearance 0.25) (tenting none))", "", True),
            ("v10_default_via_untented", 20260206, "(setup (pad_to_mask_clearance 0.25))", "(tenting (front no) (back yes))", True),
            ("v10_board_untented_via_tented", 20260206, "(setup (pad_to_mask_clearance 0.25) (tenting none))", "(tenting (front yes) (back no))", False),
        ]
        with tempfile.TemporaryDirectory(prefix="hr-tent-drc-") as td:
            for label, ver, setup, via_ex, expect_bridge in drc_cases:
                with self.subTest(case=label):
                    text = tenting_board(ver, setup, via_ex).replace("(at 100.55 98)", "(at 96 99.25)")
                    pcb_path = os.path.join(td, label + ".kicad_pcb")
                    pro_path = os.path.join(td, label + ".kicad_pro")
                    rep_path = os.path.join(td, label + ".drc.json")
                    with open(pcb_path, "w", encoding="utf-8") as f:
                        f.write(text)
                    with open(pro_path, "w", encoding="utf-8") as f:
                        json.dump(pro, f)
                    parsed = ns.parse_board(text, board_path=pcb_path)
                    self.assertEqual(parsed["vias"][0]["tent_front"], not expect_bridge)
                    proc = subprocess.run(
                        ["kicad-cli", "pcb", "drc", "--format", "json", "--severity-error",
                         "--output", rep_path, pcb_path],
                        capture_output=True, text=True, check=False,
                    )
                    self.assertEqual(proc.returncode, 0, proc.stderr)
                    with open(rep_path, encoding="utf-8") as f:
                        vtypes = {v["type"] for v in json.load(f).get("violations", [])}
                    self.assertEqual("solder_mask_bridge" in vtypes, expect_bridge, vtypes)


if __name__ == "__main__":
    unittest.main()
