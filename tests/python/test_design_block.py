#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 604. Repeated routed filter channels and an existing hierarchical host."""
from contextlib import redirect_stderr, redirect_stdout
from copy import deepcopy
import errno
import io
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest.mock import DEFAULT, call, patch
from uuid import UUID

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from test_library_snapshot import fixture, PART, OTHER
from test_project_save_check import contents, replace, uid
import block_manifest as manifest
import design_block as sync
import library_snapshot as library
from library_snapshot import encode

EDGE = f'''(gr_rect (start 0 0) (end 85 40) (stroke (width 0.1) (type solid))
    (layer "Edge.Cuts") (uuid "{uid(301)}"))'''
HEADER = f'''(kicad_pcb (version 20260206) (generator "pcbnew") (general (thickness 1.6))
    (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (5 "F.SilkS" user) (7 "B.SilkS" user)
      (1 "F.Mask" user) (3 "B.Mask" user) (31 "F.CrtYd" user) (29 "B.CrtYd" user) (25 "Edge.Cuts" user)) {EDGE}'''
EMPTY = '(kicad_sch (version 20231120) (generator eeschema) (uuid "{}") (paper "A4") (lib_symbols))'
PRO = dict(net_settings=dict(meta=dict(version=5), classes=[dict(name="Default", clearance=0.2),
           dict(name="Analog", track_width=0.25, clearance=0.25)], netclass_assignments={"/IN": ["Analog"]}))


def master(folder):
    board, doc = fixture(folder)
    doc["instances"] = {f"/{uid(5)}/{uid(6)}": PART, f"/{uid(5)}/{uid(7)}": OTHER}
    (folder / library.MANIFEST).write_bytes(encode(doc))
    sheet = (folder / "sub/leaf.kicad_sch").read_text().replace(f"/{uid(1)}/{uid(2)}/{uid(4)}", "/" + uid(5))
    sheet = sheet.replace('''(property "Sim.Library"
        "${KIPRJMOD}/models/device.lib" (at 0 0 0))''', "")
    labels = f'''(hierarchical_label "IN" (shape input) (at 10 10 180) (effects (font (size 1 1)))
         (uuid "{uid(70)}"))
        (wire (pts (xy 10 10) (xy 20 10)) (stroke (width 0) (type default)) (uuid "{uid(71)}"))
        (label "SENSE" (at 10 7.46 0) (effects (font (size 1 1))) (uuid "{uid(72)}"))
        (wire (pts (xy 10 7.46) (xy 20 7.46)) (stroke (width 0) (type default)) (uuid "{uid(73)}"))'''
    board.with_suffix(".kicad_sch").write_text(sheet.rstrip()[:-1] + labels + ")")
    board.with_suffix(".kicad_pro").write_bytes(encode(PRO))
    board.with_suffix(".kicad_dru").write_text('''(version 1)
        (rule "sense" (condition "A.NetName == '/SENSE'") (constraint track_width (min 0.2mm)))''')
    replace(folder / "lib/parts.pretty/Case.kicad_mod", "(at 3 0)", "(at 0 3)")
    court = '''(fp_rect (start -1 -1) (end 1 4) (stroke (width 0.05) (type solid))
        (fill none) (layer "F.CrtYd"))'''
    replace(folder / "lib/parts.pretty/Case.kicad_mod", '(pad "1"', court + '(pad "1"')
    raw = HEADER
    for i in (1, 2):
        raw += f'''(footprint "Local:Case" (layer "F.Cu") (uuid "{uid(80+i)}") (at {i*10} 10)
          (property "Reference" "U{i}" (at 0 -2) (layer "F.SilkS") (hide yes))
          (property "Value" "Part" (at 0 5) (layer "F.SilkS") (hide yes))
          (path "/{uid(5+i)}") {court}
          (model "${{KIPRJMOD}}/models/body.wrl")
          (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu" "F.Mask")
              (net "/IN") (uuid "{uid(90+i)}"))
          (pad "2" smd rect (at 0 3) (size 1 1) (layers "F.Cu" "F.Mask")
              (net "/SENSE") (uuid "{uid(95+i)}")))'''
    for i, (a, b, layer) in enumerate([(10, 13, "F"), (13, 17, "B"), (17, 20, "F")]):
        raw += f'''(segment (start {a} 10) (end {b} 10) (width 0.25)
            (layer "{layer}.Cu") (net "/IN") (uuid "{uid(100+i)}"))'''
    for i, x in enumerate((13, 17)):
        raw += f'''(via (at {x} 10) (size 1.1) (drill 0.6) (layers "F.Cu" "B.Cu")
            (teardrops (enabled yes)) (net "/IN") (uuid "{uid(110+i)}"))'''
    raw += f'''(arc (start 10 13) (mid 15 14) (end 20 13) (width 0.25)
        (layer "F.Cu") (net "/SENSE") (uuid "{uid(120)}"))
      (zone (net "/IN") (layer "F.Cu") (uuid "{uid(121)}") (hatch edge 0.5)
        (connect_pads yes (clearance 0.3)) (min_thickness 0.2)
        (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.4))
        (polygon (pts (xy 9 9) (xy 12 9) (xy 12 11) (xy 9 11)))))'''
    board.write_text(raw)
    return board


def host(folder, source, count=4, demo=None):
    if demo:
        shutil.copytree(demo, folder)
        board = folder / "complex_hierarchy.kicad_pcb"
    else:
        folder.mkdir()
        board = folder / "host.kicad_pcb"
        board.write_text(HEADER + ")")
        board.with_suffix(".kicad_sch").write_text(EMPTY.format(uid(200)))
        settings = deepcopy(PRO)
        settings["net_settings"]["netclass_assignments"] = {}
        board.with_suffix(".kicad_pro").write_bytes(encode(settings))
    for name in ("lib", "models"):
        shutil.copytree(source / name, folder / name)
    for name in ("sym-lib-table", "fp-lib-table"):
        table = folder / name
        data = (source / name).read_text()
        if table.exists():
            data = table.read_text().rstrip()[:-1] + data[data.index("(lib "):]
        table.write_text(data)
    blank = folder / "blank.kicad_sch"
    blank.write_text(EMPTY.format(uid(201)))
    root = board.with_suffix(".kicad_sch")
    text = root.read_text().rstrip()[:-1]
    root_id = manifest.key(manifest.root(text + ")", "kicad_sch"))
    targets = []
    for i in range(count):
        name = f"CH{i}"
        pin, sheet = uid(240+i), uid(220+i)
        x = 20 + 30*i
        text += f'''(sheet (at {x} 160) (size 20 20) (uuid "{sheet}")
            (property "Sheetname" "{name}" (at {x} 160 0))
            (property "Sheetfile" "blank.kicad_sch" (at {x} 180 0))
            (pin "IN" input (at {x} 170 180) (effects (font (size 1 1))) (uuid "{pin}"))
            (instances (project "{board.stem}" (path "/{root_id}" (page "{10+i}")))))
          (label "INPUT{i}" (at {x} 170 0) (effects (font (size 1 1))) (uuid "{uid(260+i)}"))'''
        targets.append(dict(path=f"/{root_id}/{sheet}", rotation=90 if i == 1 else 0, mirror=i == 2,
                            at=[5 + i*20, 20], references={"U1": f"U{701+10*i}", "U2": f"U{702+10*i}"},
                            ports={"IN": dict(name="IN", pin=pin, net=f"/INPUT{i}")}))
    root.write_text(text + ")")
    return board, targets


class PublishTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.output = self.root / "output"

    def test_windows_retries_the_same_complete_directory(self):
        denied = PermissionError(errno.EACCES, "Access denied")
        denied.winerror = 5
        with patch.object(os, "rename", wraps=os.rename, side_effect=[denied, DEFAULT]) as move, \
                patch("time.sleep") as sleep:
            token = sync.publish(self.output, {}, {"board": b"data"})
        self.assertEqual(move.call_count, 2)
        self.assertEqual(move.call_args_list[0], move.call_args_list[1])
        sleep.assert_called_once_with(0.025)
        self.assertEqual((self.output / "project/board").read_bytes(), b"data")
        self.assertEqual(token, sync.digest((self.output / "undo.json").read_bytes()))
        self.assertEqual(list(self.root.iterdir()), [self.output])

    def test_windows_stops_after_five_attempts_and_removes_the_stage(self):
        denied = PermissionError(errno.EACCES, "Access denied")
        with patch.object(sys, "platform", "win32"), patch.object(os, "rename", side_effect=denied) as move, \
                patch("time.sleep") as sleep:
            with self.assertRaises(PermissionError) as raised:
                sync.publish(self.output, {}, {"board": b"data"})
        self.assertIs(raised.exception, denied)
        self.assertEqual(move.call_count, 5)
        self.assertEqual(sleep.call_args_list, [call(0.025 * n) for n in range(1, 5)])
        self.assertEqual(list(self.root.iterdir()), [])

    def test_other_rename_errors_do_not_retry(self):
        for error in (PermissionError(errno.EACCES, "Access denied"), FileExistsError("File exists")):
            with self.subTest(error=error), patch.object(sys, "platform", "darwin"), \
                    patch.object(os, "rename", side_effect=error) as move, patch("time.sleep") as sleep:
                with self.assertRaises(type(error)) as raised:
                    sync.publish(self.output, {}, {"board": b"data"})
                self.assertIs(raised.exception, error)
                move.assert_called_once()
                sleep.assert_not_called()
                self.assertEqual(list(self.root.iterdir()), [])


class BlockTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.source = master(self.root / "channel0")
        self.store = self.root / "store"
        self.snapshot = library.collect(self.source)
        library.publish(self.store, self.snapshot, None)
        self.block = manifest.capture(self.snapshot, origin=[10, 10])
        self.board, self.targets = host(self.root / "host", self.source.parent)
        self.target = self.targets[0]

    def change_master(self):
        replace(self.source, "(at 20 10)", "(at 21 10)")
        replace(self.source, "(end 20 10)", "(end 21 10)")
        replace(self.source, "(end 20 13)", "(end 21 13)")
        replace(self.source, "(width 0.25)", "(width 0.35)")
        for file in (self.source, self.source.with_suffix(".kicad_sch")):
            replace(file, '"Value" "Part"', '"Value" "22k"')
        replace(self.source.with_suffix(".kicad_pro"), '"track_width": 0.25', '"track_width": 0.35')
        replace(self.source.with_suffix(".kicad_dru"), "0.2mm", "0.23mm")
        updated = library.collect(self.source)
        library.publish(self.store, updated, self.snapshot.revision)
        return manifest.capture(updated, self.block, [10, 10])

    def test_relative_layout_identity_and_ports(self):
        block = self.block
        self.assertEqual(block["parts"], {"U1": PART, "U2": OTHER})
        self.assertEqual(block["pins"]["U1"], {"1": "/IN", "2": "/SENSE"})
        self.assertIn("(at 0 0)", block["layout"][uid(81)])
        self.assertIn("(teardrops (enabled yes))", block["layout"][uid(110)])
        self.assertEqual(block, sync.read_json(encode(block)))
        self.assertEqual(sync.read_block(block, self.store).revision, self.snapshot.revision)
        self.assertEqual(manifest.transform(1, 2, [5, 4], 270, True), ("7", "5"))
        for value in ("nan", 1e6, 1e-7):
            with self.assertRaises(ValueError):
                manifest.number(value)
        with self.assertRaisesRegex(ValueError, "quarter"):
            manifest.transform(1, 2, [0, 0], 45, False)
        nets = {"/IN": "/INPUT0", "/SENSE": "/CH0/SENSE"}
        _, items, _ = manifest.instantiate(block, self.target, "host", nets, {"/INPUT0": 1, "/CH0/SENSE": 2})
        layout = "".join(items.values())
        self.assertIn('(net 1 "/INPUT0")', layout)
        self.assertIn('(net_name "/INPUT0")', layout)
        self.assertIn("(net 2)", layout)
        self.assertTrue(all(UUID(k).version == 5 for k in items))

    def test_refuse_stale_snapshot_and_partial_maps_before_check(self):
        def refusal(block, target, pattern):
            report, before, proposed = sync.preview(self.board, block, self.store, target)
            self.assertRegex(str(report["conflicts"]), pattern)
            self.assertIsNone(before)
            self.assertIsNone(proposed)
            self.assertNotIn("approval", report)
        refusal(self.block, dict(self.target, ports={}), "Partial")
        refusal(self.block, dict(self.target, path="/wrong"), "root")
        refusal(self.block, dict(self.target, references={}), "reference")
        refusal(dict(self.block, schema_version=2), self.target, "Manifest")
        refusal(dict(self.block, snapshot="../bad"), self.target, "snapshot")
        replace(self.board.parent / "lib/parts.kicad_sym", "Part", "Stale")
        refusal(self.block, self.target, "Stale|Part")
        replace(library.current(self.store) / self.source.name, "0.25", "0.26")
        refusal(self.block, self.target, "Digest mismatch")

    def test_failed_publish_and_stale_undo(self):
        result = self.root / "transaction"
        before, after = {"board": b"old"}, {"board": b"new", "sheet": b"sheet"}
        with patch.object(sync.os, "rename", side_effect=OSError("interrupted")):
            with self.assertRaisesRegex(OSError, "interrupted"):
                sync.publish(result, before, after)
        self.assertFalse(result.exists())
        token = sync.publish(result, before, after)
        with self.assertRaisesRegex(ValueError, "new output"):
            sync.publish(result, before, after)
        with self.assertRaisesRegex(ValueError, "token"):
            sync.undo(result, "wrong", self.root / "undo")
        (result / "project/board").write_bytes(b"manual")
        with self.assertRaisesRegex(ValueError, "Edited"):
            sync.undo(result, token, self.root / "undo")

    def test_legacy_net_table_local_override_and_repeated_preview(self):
        self.live()
        replace(self.board, "(version 20260206)", '(version 20241229) (net 0 "")')
        board, _ = self.accepted(self.board, self.target, "legacy")
        self.assertIn('(net 1 "/CH0/SENSE")', board.read_text())
        self.assertIn('(net 2 "/INPUT0")', board.read_text())
        # Edit an arc locally while the master changes a separate track.
        replace(board, "(mid 10 24)", "(mid 10 24.2)")
        replace(self.source, "(width 0.25)", "(width 0.35)")
        edited = library.collect(self.source)
        library.publish(self.store, edited, self.snapshot.revision)
        block = manifest.capture(edited, self.block, [10, 10])
        report, _, files = sync.preview(board, block, self.store, self.target)
        self.assertEqual(report["conflicts"], [])
        self.assertEqual({r["status"] for r in report["changes"]}, {"override", "update"})
        self.assertIn(b"(mid 10 24.2)", files[board.name])
        self.assertIn(b"(width 0.35)", files[board.name])
        self.assertEqual(files[board.with_suffix(".kicad_dru").name], board.with_suffix(".kicad_dru").read_bytes())

    def test_recapture_saved_master_without_generated_fill_or_sheet_metadata(self):
        self.live()
        sync._command("pcb", "drc", "--refill-zones", "--save-board", "--format", "json", "-o",
                      self.root / "drc.json", self.source)
        self.assertIn("(filled_polygon", self.source.read_text())
        self.source.with_suffix(".kicad_dru").unlink()
        block = manifest.capture(library.collect(self.source), origin=[10, 10])
        self.assertEqual(block["layout"].keys(), self.block["layout"].keys())
        self.assertNotIn("(filled_polygon", "".join(block["layout"].values()))
        self.assertEqual(block["constraints"], {})
        block["sheet"] = block["sheet"][:-1] + '(sheet_instances (path "/" (page "1"))))'
        block["layout"][uid(81)] = block["layout"][uid(81)][:-1] + '(sheetname "master"))'
        sheet, items, _ = manifest.instantiate(block, self.target, "host",
                                              {"/IN": "/INPUT0", "/SENSE": "/CH0/SENSE"}, {})
        self.assertNotIn("(sheet_instances", sheet)
        self.assertNotIn("(sheetname", "".join(items.values()))
        files = {}
        sync.custom_rules(files, self.board, {}, block, {}, UUID(block["id"]), {})
        self.assertEqual(files, {})

    def test_reject_shared_names_and_nonlocal_rules(self):
        second = deepcopy(self.targets[1])
        second["ports"]["IN"]["net"] = "/INPUT0"
        for invalid in ([], [None], [dict(self.target, ports=None)]):
            with self.assertRaises(ValueError):
                sync.check_targets(invalid)
        with self.assertRaisesRegex(ValueError, "Cross-channel net"):
            sync.check_targets([self.target, second])
        second = dict(self.targets[1], references=self.target["references"])
        with self.assertRaisesRegex(ValueError, "Cross-channel reference"):
            sync.check_targets([self.target, second])
        with self.assertRaisesRegex(ValueError, "unique local"):
            manifest.scoped_rules(b"""(version 1)
                (rule "global" (condition "A.NetName == '*'") (constraint clearance (min 1mm)))""", set())
        with self.assertRaisesRegex(ValueError, "Invalid coordinate"):
            manifest.number("bad")
        self.assertEqual(manifest.scoped_rules(None, set()), {})
        self.assertEqual(sync.refill_state('(kicad_pcb (segment (uuid "a") (net "X")))', {}, set()),
                         ({"a": "X"}, []))

    def test_cached_symbol_defaults_and_mirrored_text(self):
        block = deepcopy(self.block)
        block["sheet"] = block["sheet"].replace('(symbol "Local:Part"',
                                                '(symbol "Local:Part" (property "Reference" "U")')
        record = block["layout"][uid(81)].replace("(hide yes)", "(effects (font (size 1 1)))", 1)
        block["layout"][uid(81)] = record.replace("(hide yes)", "(effects (justify mirror))")
        nets = {"/IN": "/INPUT2", "/SENSE": "/CH2/SENSE"}
        sheet, layout, _ = manifest.instantiate(block, self.targets[2], "host", nets, {})
        self.assertIn('(property "Reference" "U")', sheet)
        self.assertIn('(property "Reference" "U721"', sheet)
        self.assertEqual("".join(layout.values()).count("(justify mirror)"), 1)
        block["layout"][uid(81)] = record.replace("(at 0 0)", "(at 0 0) (rect_delta 1 0)")
        with self.assertRaisesRegex(ValueError, "mirror geometry"):
            manifest.instantiate(block, self.targets[2], "host", nets, {})

    def test_three_way_decisions(self):
        report = dict(changes=[], conflicts=[])
        for values, status in [((1, 1, 1), None), ((1, 2, 2), "equal"), ((1, 2, 1), "override"),
                               ((1, 1, 2), "update"), ((1, 2, 3), "conflict")]:
            self.assertEqual(sync.compare(report, "placement", "R1", *values), status)
        self.assertEqual(report["conflicts"], ["placement R1"])
        self.assertEqual(sync.classify('(footprint P (pad 1 (net "A")))',
                                       '(footprint P (pad 1 (net "B")))'), "net")

    def live(self):
        if not (shutil.which(os.environ.get("KR_BLOCK_CHECK", "kr_block_check")) and
                shutil.which("kicad-cli")) and os.environ.get("KR_REQUIRE_LIVE") != "1":
            self.skipTest("Build kr_block_check and install KiCad 10.0.9")

    def accepted(self, board, target, name, block=None):
        block = block or self.block
        before = contents(board.parent)
        report, _, proposed = sync.preview(board, block, self.store, target)
        self.assertEqual(report["conflicts"], [])
        self.assertEqual(report["checks"], dict(new_violations=0, opens=0, parity=0, copper_connected=True))
        self.assertEqual(contents(board.parent), before)
        output = self.root / name
        token = sync.apply(board, block, self.store, target, report["approval"], output)
        self.assertEqual(contents(output / "project"), proposed)
        return output / "project" / board.name, token

    def test_repeated_channels_override_collision_ports_and_exact_undo(self):
        self.live()
        board = self.board
        for i, target in enumerate(self.targets):
            board, _ = self.accepted(board, target, f"install{i}")
        raw = board.read_text()
        self.assertIn("(at 25 10 90)", raw)
        self.assertIn('(arc (start 45 17) (mid 50 16) (end 55 17)', raw)
        self.assertEqual(raw.count("(teardrops (enabled yes))"), 8)
        self.assertEqual(raw.count("(zone "), 4)
        for i in range(4):
            self.assertIn(f'(net "/CH{i}/SENSE")', raw)
            self.assertIn(f'(net "/INPUT{i}")', raw)
        changed = self.change_master()
        board, _ = self.accepted(board, self.targets[0], "update0", changed)
        # A competing track edit and a keepout at the new location of U732.
        replace(board, "(start 45 20) (end 48 20) (width 0.25)", "(start 45 20) (end 48 20) (width 0.3)")
        keepout = f'''(zone (net "") (layer "F.Cu") (uuid "{uid(399)}") (hatch edge 0.5)
          (keepout (tracks not_allowed) (vias not_allowed) (pads not_allowed)
             (copperpour not_allowed) (footprints not_allowed))
          (polygon (pts (xy 76.2 19) (xy 77 19) (xy 77 21) (xy 76.2 21))))'''
        board.write_text(board.read_text().rstrip()[:-1] + keepout + ")")
        before = contents(board.parent)
        for i, expected in [(2, "copper"), (3, "DRC")]:
            result, _, proposed = sync.preview(board, changed, self.store, self.targets[i])
            self.assertRegex(str(result["conflicts"]), expected)
            self.assertIsNone(proposed)
        bad = deepcopy(self.targets[3])
        bad["ports"]["IN"]["net"] = "/INPUT1"
        self.assertIn("port", str(sync.preview(board, changed, self.store, bad)[0]["conflicts"]))
        applied, token = self.accepted(board, self.targets[1], "update1", changed)
        self.assertIn("(at 25 9 90)", applied.read_text())
        self.assertEqual(applied.with_suffix(".kicad_dru").read_text().count("0.23mm"), 2)
        self.assertIn('(start 45 20) (end 48 20) (width 0.3)', applied.read_text())
        self.assertEqual(applied.read_text().count('"Value" "22k"'), 2)
        sync.undo(applied.parent.parent, token, self.root / "restored")
        self.assertEqual(contents(self.root / "restored/project"), before)
        self.assertEqual(contents(board.parent), before)

    def test_real_hierarchical_host(self):
        self.live()
        demo = Path(os.environ.get("KICAD_DEMOS_DIR", "/usr/share/kicad/demos")) / "complex_hierarchy"
        if not demo.exists() and os.environ.get("KR_REQUIRE_LIVE") != "1":
            self.skipTest("Install KiCad demo projects")
        board, targets = host(self.root / "real", self.source.parent, 2, demo)
        targets[0]["at"], targets[1]["at"] = [161, 105], [180, 102]
        # The board has an unbroken ground pour on the back. The via pair would
        # change its fill, so use a front-only revision in the available space.
        result = sync.preview(board, self.block, self.store, targets[0])[0]
        self.assertIn("foreign copper", str(result["conflicts"]))
        text = self.source.read_text()
        vias = manifest.root(text, "kicad_pcb").find_all("via")
        for via in reversed(vias):
            text = text[:via.start] + text[via.end:]
        self.source.write_text(text.replace('(layer "B.Cu")', '(layer "F.Cu")'))
        top = library.collect(self.source)
        library.publish(self.store, top, self.snapshot.revision)
        self.snapshot = top
        self.block = manifest.capture(top, origin=[10, 10])
        original = (board.parent / "ampli_ht.kicad_sch").read_bytes()
        for i, target in enumerate(targets):
            board, _ = self.accepted(board, target, f"real{i}")
        before = contents(board.parent)
        updated, token = self.accepted(board, targets[1], "real-update", self.change_master())
        self.assertEqual((updated.parent / "ampli_ht.kicad_sch").read_bytes(), original)
        sync.undo(updated.parent.parent, token, self.root / "real-undo")
        self.assertEqual(contents(self.root / "real-undo/project"), before)


    def test_cli_roundtrip_determinism_and_stale_approval(self):
        self.live()
        folder = self.root / "cli-store"
        path = self.root / "kr_block.json"
        targets = self.root / "targets.json"
        targets.write_bytes(encode([self.target]))
        output = self.root / "applied"

        def cli(*args, code=0):
            stdout, stderr = io.StringIO(), io.StringIO()
            with redirect_stdout(stdout), redirect_stderr(stderr):
                self.assertEqual(sync.main(list(map(str, args))), code, stderr.getvalue())
            return json.loads(stdout.getvalue()) if not code else stderr.getvalue()

        cli("capture", folder, path, "--master", self.source, "--origin", 10, 10)
        args = (folder, path, self.board, targets)
        first = cli("preview", *args)
        self.assertEqual(first, cli("preview", *args))
        self.assertEqual(first[0]["conflicts"], [])
        apply = ("apply", *args, self.target["path"], first[0]["approval"], output)
        raw = self.board.read_bytes()
        self.board.write_bytes(raw + b" ")
        self.assertIn("stale", cli(*apply, code=1))
        self.assertFalse(output.exists())
        self.board.write_bytes(raw)
        token = cli(*apply)["undo"]
        cli("undo", output, token, self.root / "original")
        restored = contents(self.root / "original/project")
        for name, data in restored.items():
            self.assertEqual(data, (self.board.parent / name).read_bytes())
        self.change_master()
        next_block = self.root / "edited.json"
        cli("capture", folder, next_block, "--master", self.source, "--base", path, "--origin", 10, 10)
        self.assertEqual(json.loads(next_block.read_bytes())["base_revision"], first[0]["revision"])

    def test_linked_identity_lock_net_and_rule_guards(self):
        project = sync.inputs(self.board, self.snapshot)
        files = sync.candidate(self.board, project, self.block, self.snapshot, self.target,
                               dict(changes=[], conflicts=[]), self.store)
        folder = self.root / "installed"
        sync.write_files(folder, files)
        board = folder / self.board.name
        changed = self.change_master()

        def blocked(reason, target=None, block=None):
            result = sync.preview(board, block or changed, self.store, target or self.target)[0]
            self.assertIn(reason, str(result["conflicts"]))
            self.assertNotIn("approval", result)

        blocked("Stale block", block=dict(changed, base_revision="bad"))
        other = deepcopy(self.targets[1])
        other["ports"]["IN"]["net"] = "/INPUT0"
        blocked("Cross-channel net", other)
        replace(board, "(at 15 20 0)", "(at 16 21 0)")
        blocked("placement")
        board.write_bytes(files[board.name])
        replace(board, "(start 5 20)", "(locked yes) (start 5 20)")
        blocked("Locked object")
        board.write_bytes(files[board.name])
        replace(board, '(net "/INPUT0")', '(net "/CH0/SENSE")')
        pro = board.with_suffix(".kicad_pro")
        data = json.loads(pro.read_bytes())
        settings = data["net_settings"]
        entry = settings["netclass_assignments"]["/INPUT0"][0]
        next(c for c in settings["classes"] if c["name"] == entry)["track_width"] = 0.5
        pro.write_bytes(encode(data))
        blocked("rule")
        settings["netclass_assignments"]["/INPUT0"] = ["Default"]
        pro.write_bytes(encode(data))
        blocked("net class binding")
        pro.write_bytes(files[pro.name])
        links = folder / sync.LINKS
        record = json.loads(links.read_bytes())
        link = record[self.target["path"]]
        link["layout"].pop(next(iter(link["layout"])))
        links.write_bytes(encode(record))
        blocked("Stale instance")

    def test_live_edge_clearance_foreign_copper_and_port_mismatch(self):
        self.live()
        for at in ([0, 15], [15, 40]):
            result = sync.preview(self.board, self.block, self.store, dict(self.target, at=at))[0]
            self.assertIn("DRC", str(result["conflicts"]))
        bad = deepcopy(self.target)
        bad["ports"]["IN"]["net"] = "/WRONG"
        result = sync.preview(self.board, self.block, self.store, bad)[0]
        self.assertIn("Wrong boundary", str(result["conflicts"]))
        locked = f'''(segment (start 6 18) (end 6 22) (width 0.5) (locked yes)
                    (net "OBSTACLE") (layer "F.Cu") (uuid "{uid(392)}"))'''
        self.board.write_text(self.board.read_text()[:-1] + locked + ")")
        result = sync.preview(self.board, self.block, self.store, self.target)[0]
        self.assertIn("DRC", str(result["conflicts"]))

    def test_library_manifest_tracks_new_paths(self):
        self.live()
        board, _ = self.accepted(self.board, self.target, "first")
        doc = json.loads((self.source.parent / library.MANIFEST).read_bytes())
        link = json.loads((board.parent / sync.LINKS).read_bytes())[self.target["path"]]
        doc["instances"] = link["bindings"]
        (board.parent / library.MANIFEST).write_bytes(encode(doc))
        second, _ = self.accepted(board, self.targets[1], "second")
        self.assertEqual(len(library.collect(second).doc["instances"]), 4)


if __name__ == "__main__":
    unittest.main()
