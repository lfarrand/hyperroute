#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Tests of the release package manifest and the lost-intent check (plan item 270).

`tests/fixtures/release_package/special-features.kicad_pcb` has one of each special feature.
Its folder `exported` has the files that KiCad 10.0.9 made from it. The tests of the package
need no KiCad: a stand-in for `kicad-cli` copies these files. One live test runs KiCad.
"""
from __future__ import annotations

import contextlib
import hashlib
import io
import json
import os
import shutil
import sys
import tempfile
import unittest
from unittest import mock

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(REPO_ROOT, "tools"))

import fab_output_check as foc  # noqa: E402
import release_manifest as rm  # noqa: E402

FIXTURE = os.path.join(REPO_ROOT, "tests", "fixtures", "release_package")
BOARD = os.path.join(FIXTURE, "special-features.kicad_pcb")
EXPORTED = os.path.join(FIXTURE, "exported")
STEM = "special-features"
PTH = f"{STEM}-PTH.drl"
ROUTER = os.environ.get("HYPERROUTE_BIN") or os.environ.get("KR_ROUTER") or foc.find_hyperroute()
ALL_FORMATS = "gerber,excellon,ipcd356,position,via-protection"
# These are lost in all formats of the package.
ALWAYS_LOST = "assembly_variant_fields,backdrill,microvia,post_machining"
OUTLINE = [-50.0, -50.0, 40050.0, 30050.0]


def fake_kicad(cmd, cwd=None, timeout_s=300.0):
    """Copy the committed KiCad files in place of each `kicad-cli pcb export` command."""
    if "export" not in cmd:
        return REAL_RUN(cmd, cwd=cwd, timeout_s=timeout_s)
    out = cmd[cmd.index("--output") + 1]
    kind = cmd[cmd.index("export") + 1]
    if kind in ("ipcd356", "pos"):
        shutil.copyfile(os.path.join(EXPORTED, os.path.basename(out)), out)
        return mock.Mock(returncode=0, stdout="", stderr="")
    for name in os.listdir(EXPORTED):
        fmt = rm.describe_file(os.path.join(EXPORTED, name))[0]
        if kind == "gerbers":
            wanted = fmt in ("gerber", "gerber-job") and not name.endswith("-drl.gbr")
        elif "excellon" in cmd:
            wanted = fmt == "excellon"
        else:
            wanted = fmt == "via-protection" or name.endswith("-drl.gbr")
        if wanted:
            shutil.copyfile(os.path.join(EXPORTED, name), os.path.join(out, name))
    return mock.Mock(returncode=0, stdout="", stderr="")


REAL_RUN = foc._run_cmd


def exported_names(via_protection=True, position=True):
    names = [n for n in os.listdir(EXPORTED) if not n.endswith("-drl.gbr")]
    if not via_protection:
        names = [n for n in names if rm.describe_file(os.path.join(EXPORTED, n))[0] != "via-protection"]
    return [n for n in names if position or not n.endswith(".csv")]


def codes(items):
    return [item["code"] for item in items]


def edit(path, old, new):
    with open(path, encoding="utf-8") as f:
        text = f.read()
    assert text.count(old) == 1, (path, old, text.count(old))
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text.replace(old, new))


class LostIntent(unittest.TestCase):
    def intent(self, variant="Lite", **selection):
        board = rm.read_board(BOARD, variant)
        return rm.compare_intent(board, rm.read_package(EXPORTED, exported_names(**selection)))

    def lost(self, intent):
        return {e["code"]: [(o["object"], o["detail"]) for o in e["objects"]] for e in intent["lost"]}

    def test_default_formats_lose_the_via_protection(self):
        intent = self.intent(via_protection=False)
        self.assertEqual(self.lost(intent), {
            "assembly_variant_fields": [("R1", "MPN = R-1K-B")],
            "backdrill": [("J1-7", "1.1 mm, B.Cu to In2.Cu")],
            "microvia": [("via at 130, 55 mm", "")],
            "post_machining": [("J1-6", "back countersink"), ("via at 124, 55 mm", "front counterbore")],
            "via_capping": [("via at 118, 55 mm", "")],
            "via_covering": [("via at 109, 55 mm", "front")],
            "via_filling": [("via at 115, 55 mm", ""), ("via at 118, 55 mm", "")],
            "via_plugging": [("via at 112, 55 mm", "back")],
        })
        carried = {e["code"]: e["count"] for e in intent["carried"]}
        self.assertEqual(carried, {
            "assembly_dnp": 2, "assembly_variant": 1, "backdrill": 2, "castellated_edge": 1,
            "castellated_pad": 1, "copper_finish": 1, "edge_connector": 1, "edge_plating": 1,
            "impedance_control": 1, "press_fit_pad": 1, "stackup_color": 4, "stackup_material": 12,
            "stackup_thickness": 10,
        })
        self.assertEqual(set(carried) | set(self.lost(intent)), set(rm.LOST_REASONS))

    def test_via_protection_files_carry_the_vias(self):
        self.assertEqual(",".join(self.lost(self.intent())), ALWAYS_LOST)

    def test_no_position_file_loses_the_assembly_data(self):
        lost = self.lost(self.intent(position=False))
        self.assertEqual(lost["assembly_dnp"], [("R1", ""), ("R2", "")])
        self.assertEqual(lost["assembly_variant"], [("Lite", "")])

    def test_variant_controls_the_parts_to_leave_out(self):
        self.assertEqual(rm.read_board(BOARD)["dnp"], ["R2"])
        self.assertEqual(rm.read_board(BOARD, "Lite")["dnp"], ["R1", "R2"])
        # The position file of the variant has no R2, so the base board also carries its intent.
        self.assertNotIn("assembly_variant_fields", self.lost(self.intent(variant=None)))

    def test_feature_is_lost_when_the_file_does_not_have_it(self):
        changes = {
            "castellated_pad": (PTH, "PTH,CastelletedDrill", "PTH,ComponentDrill"),
            "press_fit_pad": (PTH, "ComponentDrill,PressFit", "ComponentDrill"),
            "copper_finish": (f"{STEM}-job.gbrjob", '"Finish": "ENIG"', '"Finish": "HAL"'),
            "impedance_control": (f"{STEM}-job.gbrjob", '"ImpedanceControlled": true', '"ImpedanceControlled": false'),
            "edge_plating": (f"{STEM}-job.gbrjob", '"EdgePlating": true', '"EdgePlating": false'),
            "edge_connector": (f"{STEM}-job.gbrjob", '"EdgeConnectorBevelled": true', '"EdgeConnectorBevelled": false'),
            "castellated_edge": (f"{STEM}-job.gbrjob", '"Castellated": true', '"Castellated": false'),
            "stackup_thickness": (f"{STEM}-job.gbrjob", '"Thickness": 1.075', '"Thickness": 1.0'),
            "stackup_material": (f"{STEM}-job.gbrjob", '"Material": "PP1080"', '"Material": "FR4"'),
            "via_plugging": (f"{STEM}-plugging-back.gbr", "X12000000Y25000000D03", "X12100000Y25000000D03"),
            "assembly_dnp": (f"{STEM}-positions.csv", "Ref,Val,Package,PosX,PosY,Rot,Side\n",
                             'Ref,Val,Package,PosX,PosY,Rot,Side\n"R2","1k","R",35,16,0,top\n'),
        }
        board = rm.read_board(BOARD, "Lite")
        for code, (name, old, new) in changes.items():
            with self.subTest(code=code), tempfile.TemporaryDirectory() as tmp:
                for item in exported_names():
                    shutil.copyfile(os.path.join(EXPORTED, item), os.path.join(tmp, item))
                edit(os.path.join(tmp, name), old, new)
                lost = codes(rm.compare_intent(board, rm.read_package(tmp, os.listdir(tmp)))["lost"])
                self.assertEqual(lost, sorted(set(ALWAYS_LOST.split(",")) | {code}))

    def test_board_defaults_apply_to_vias_without_their_own_value(self):
        text = """(kicad_pcb (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
          (setup (covering (front yes) (back no)) (plugging (front no) (back no)) (capping no) (filling yes))
          (via (at 1 2) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu"))
          (via (at 3 2) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu")
            (covering (front no) (back none)) (filling no)))"""
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "b.kicad_pcb")
            with open(path, "w", encoding="utf-8") as f:
                f.write(text)
            board = rm.read_board(path)
        self.assertEqual([(f["code"], f["object"]) for f in board["features"]],
                         [("via_covering", "via at 1, 2 mm"), ("via_filling", "via at 1, 2 mm")])
        self.assertEqual((board["revision"], board["thickness_mm"], board["stackup"]["layers"]), (None, None, []))

    def test_user_colour_has_two_spellings(self):
        layers = [{"name": "F.Mask", "type": "Top Solder Mask", "color": "#0A141EFF"}]
        for stated, carried in (("R10G20B30", True), ("Green", False)):
            job = {"MaterialStackup": [{"Type": "SolderMask", "Color": stated}]}
            stackup = {"layers": layers, "impedance_control": False}
            self.assertEqual([ok for _, ok in rm._stackup_features(stackup, job)], [carried])
        unreadable = {"MaterialStackup": [{"Type": "Copper", "Thickness": "thin"}]}
        copper = [{"name": "F.Cu", "type": "copper", "thickness_mm": 0.035}]
        stackup = {"layers": copper, "impedance_control": False}
        self.assertEqual([ok for _, ok in rm._stackup_features(stackup, unreadable)], [False])

    def test_dielectric_constant_is_a_requirement_only_with_impedance_control(self):
        layers = [{"name": "dielectric 1", "type": "core", "material": "FR4", "epsilon_r": 4.5, "loss_tangent": 0.02}]
        job = {"MaterialStackup": [{"Type": "Dielectric", "Material": "FR4"}]}
        for controlled, carried in ((False, [True]), (True, [True, False, False])):
            stackup = {"layers": layers, "impedance_control": controlled}
            self.assertEqual([ok for _, ok in rm._stackup_features(stackup, job)], carried)

    def test_function_names_of_the_job_file(self):
        for job, own, same in (
            ("SolderPaste,Top", "Paste,Top", True), ("Profile", "Profile,NP", True), ("Other,User", "Other,ECO1", True),
            ("Other,User", "OtherDrawing,Comment", True), ("Other,User", "Copper,L1,Top", False),
            ("SolderMask,Top", "Soldermask,Bot", False), ("Profile", "Paste,Top", False),
        ):
            self.assertIs(rm._same_function(job, own), same, (job, own))

    def test_bad_input_is_refused(self):
        with self.assertRaisesRegex(ValueError, "no variant 'Full'"):
            rm.read_board(BOARD, "Full")
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "x.kicad_pcb")
            with open(path, "w", encoding="utf-8") as f:
                f.write("(kicad_sch)")
            with self.assertRaisesRegex(ValueError, "not a KiCad board"):
                rm.read_board(path)
        with self.assertRaisesRegex(ValueError, "unknown package format"):
            rm.parse_formats("gerber,excellon,ipcd356,odb")
        with self.assertRaisesRegex(ValueError, "must have ipcd356"):
            rm.parse_formats("gerber,excellon")
        with self.assertRaisesRegex(ValueError, "unknown lost-intent code"):
            rm.parse_accepted("via_filing")
        self.assertEqual(rm.parse_formats(" position,ipcd356,excellon,gerber"), rm.DEFAULT_FORMATS)

    def test_excellon_reader_refuses_what_it_does_not_know(self):
        head = "M48\n; #@! TF.FileFunction,Plated,1,2,PTH\nMETRIC\nT1C0.3\n%\n"
        self.assertEqual(rm.parse_excellon(head + "T1\nX1Y2\nM30\n")["hits"][0]["x_um"], 1000.0)
        for text, message in (
            (head + "T2\n", "T2 has no diameter"),
            (head + "X1Y2\n", "before a tool"),
            (head + "T1\nR5X1\n", "unknown drill command"),
            (head.replace("METRIC\n", ""), "not METRIC"),
            (head.replace("; #@! TF", "; TF"), "no TF.FileFunction"),
        ):
            with self.subTest(message=message), self.assertRaisesRegex(ValueError, message):
                rm.parse_excellon(text)


class PackageCheck(unittest.TestCase):
    """Check a package that has a correct manifest, then break one thing at a time."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = os.path.join(tmp.name, "pkg")
        os.makedirs(self.dir)
        for name in exported_names():
            shutil.copyfile(os.path.join(EXPORTED, name), os.path.join(self.dir, name))
        self.write_manifest()

    def path(self, name):
        return os.path.join(self.dir, name)

    def write_manifest(self, accepted=frozenset(ALWAYS_LOST.split(",")), board_path=BOARD):
        names = [n for n in os.listdir(self.dir) if n != rm.MANIFEST_NAME]
        board = rm.read_board(board_path, "Lite")
        pkg = rm.read_package(self.dir, names)
        manifest = rm.build_manifest(self.dir, board, pkg, rm.compare_intent(board, pkg), accepted,
                                     rm.parse_formats(ALL_FORMATS), OUTLINE)
        with open(self.path(rm.MANIFEST_NAME), "w", encoding="utf-8", newline="\n") as f:
            f.write(rm.manifest_text(manifest))
        return manifest

    def change_manifest(self, change):
        with open(self.path(rm.MANIFEST_NAME), encoding="utf-8") as f:
            manifest = json.load(f)
        change(manifest)
        with open(self.path(rm.MANIFEST_NAME), "w", encoding="utf-8") as f:
            json.dump(manifest, f)

    def check(self):
        return rm.check_package(self.dir, foc.parse_ipcd356_netlist)["findings"]

    def test_correct_package_passes(self):
        self.assertEqual(self.check(), [])

    @unittest.skipUnless(ROUTER, "hyperroute is not built")
    def test_profile_matching_with_current_file_hashes(self):
        name = f"{STEM}-Edge_Cuts.gm1"
        with open(self.path(name), encoding="utf-8") as f:
            original = f.read()

        def slot(x, y=200):
            x, y = round(x * 1000), round(y * 1000)
            return (f"X{x}Y{y}D02*\nX{x+400}Y{y}D01*\nX{x+400}Y{y+3000}D01*\n"
                    f"X{x}Y{y+3000}D01*\nX{x}Y{y}D01*\n")

        def verify(text, positions, expected, version=2, circle=False):
            with open(self.path(name), "w", encoding="utf-8", newline="\n") as f:
                f.write(text)
            # Apply the fixture's drill origin (100, 80 mm) and invert Y.
            shapes = [f'(gr_rect (start {100+x/1000:.6f} 79.8) (end {100+(x+.4)/1000:.6f} 79.797)'
                      ' (layer "Edge.Cuts"))' for x in positions]
            if circle:
                shapes.append('(gr_circle (center 105 75) (end 106 75) (layer "Edge.Cuts"))')
            with tempfile.TemporaryDirectory() as work:
                source = os.path.join(work, os.path.basename(BOARD))
                shutil.copyfile(BOARD, source)
                edit(source, "(gr_rect", "\n".join(shapes) + "\n(gr_rect")
                manifest = self.write_manifest(board_path=source)
            self.assertEqual(manifest["schema_version"], 2)
            if version == 1:
                def old(manifest):
                    manifest["schema_version"] = 1
                    del manifest["board"]["outline_draws_um"]
                self.change_manifest(old)
            self.assertEqual(self.check(), [])
            report = foc.check_release_package(self.dir, hyperroute_bin=ROUTER, second_checker_mode="none")
            self.assertEqual(report["verdict"], "fail" if expected else "pass", report["findings"])
            self.assertEqual(codes(report["findings"]), [expected] if expected else [])
            self.assertEqual(report["connectivity"]["outline_reference_available"], version == 2)
            if expected:
                self.assertEqual(len(report["findings"][0]["position_um"]), 2)

        mismatch = "release.outline_mismatch"
        # The package fixture is 40 mm wide. Put the first slot beside the opposite edge.
        for draws, positions, expected in (
            (slot(39999.4), [.2], mismatch), (slot(.2, 7200), [.2], mismatch),
            (slot(5000, 7200), [.2], mismatch), ("", [.2], mismatch), (slot(.2), [], mismatch),
            (slot(1.2), [.2], None), (slot(1.201), [.2], mismatch),
            (slot(100.7) + slot(99.4), [100, 101.4], None),
            (slot(100.1) + slot(100.6) + slot(110.2), [100, 110, 110.5], mismatch),
        ):
            with self.subTest(draws=draws, positions=positions):
                verify(original.replace("M02*", draws + "M02*"), positions, expected)
        # Reverse and split the top edge. Plot the circle before the slot as two arcs.
        reverse = original.replace("X0Y30000000D02*\nX40000000Y30000000D01*",
                                   "X40000000Y30000000D02*\nX20000000Y30000000D01*\n"
                                   "X0Y30000000D01*\nX40000000Y30000000D02*")
        arcs = ("G75*\nG02*\nX6000000Y5000000D02*\nX4000000Y5000000I-1000000J0D01*\n"
                "X6000000Y5000000I1000000J0D01*\nG01*\n")
        verify(reverse.replace("M02*", arcs + slot(.2) + "M02*"), [.2], None, circle=True)
        verify(original, [], None, version=1)
        verify(original.replace("X0Y30000000D01*", "X0Y29995000D01*"), [], "release.outline_gap", version=1)

    def test_manifest_is_the_same_for_the_same_files(self):
        first = rm.manifest_text(self.write_manifest())
        with mock.patch.object(os, "listdir", return_value=sorted(os.listdir(self.dir), reverse=True)):
            second = rm.manifest_text(self.write_manifest())
        self.assertEqual(first, second)
        self.assertNotIn(os.path.dirname(self.dir), first)
        manifest = json.loads(first)
        self.assertEqual(manifest["board"]["revision"], "B")
        self.assertEqual(manifest["assembly"], {"variant": "Lite", "dnp": ["R1", "R2"]})
        self.assertEqual(manifest["stackup"]["copper_finish"], "ENIG")
        self.assertEqual(sum(1 for e in manifest["stackup"]["layers"] if e["name"] == "dielectric 1"), 2)
        listed = {e["path"]: e for e in manifest["files"]}
        self.assertEqual(set(listed), set(exported_names()))
        self.assertEqual(listed[PTH]["purpose"], "Plated,1,4,PTH")
        with open(self.path(PTH), "rb") as f:
            self.assertEqual(listed[PTH]["sha256"], hashlib.sha256(f.read()).hexdigest())

    def test_no_manifest(self):
        os.remove(self.path(rm.MANIFEST_NAME))
        self.assertEqual(codes(self.check()), ["release.manifest_missing"])

    def test_invalid_manifest(self):
        def set_path(value):
            return lambda m: m["files"][0].update(path=value)

        for change in (
            lambda m: m.update(kind="other"), lambda m: m.update(schema_version=3), lambda m: m.update(files=[]),
            lambda m: m["files"].append(dict(m["files"][0])), lambda m: m.update(intent={}),
            lambda m: m["board"].update(outline_bbox_um=[0, 0, True, 1]), lambda m: m["board"].update(revision=3),
            lambda m: m["board"].pop("outline_draws_um"),
            lambda m: m["board"].update(outline_draws_um=[[0, 0, 1, 1, 0, 0, 0]]),
            lambda m: m["board"].update(outline_draws_um=[[0, 0, 1, float("nan")]]),
            lambda m: m.update(drill_tools=None),
            lambda m: m.update(drill_tools=[{"file": [], "tool": 1}]),
            set_path("../x.gbr"), set_path("a\\b"), set_path(".."),
        ):
            with self.subTest():
                self.write_manifest()
                self.change_manifest(change)
                self.assertEqual(codes(self.check()), ["release.manifest_invalid"])
        with open(self.path(rm.MANIFEST_NAME), "w", encoding="utf-8") as f:
            f.write("{")
        self.assertEqual(codes(self.check()), ["release.manifest_invalid"])

    def test_old_manifest_has_no_board_edges(self):
        self.write_manifest()

        def old(manifest):
            manifest["schema_version"] = 1
            del manifest["board"]["outline_draws_um"]

        self.change_manifest(old)
        self.assertEqual(self.check(), [])

    def test_removed_file(self):
        os.remove(self.path(f"{STEM}-In1_Cu.g1"))
        found = self.check()
        self.assertEqual([f["file"] for f in found if f["code"] == "release.file_missing"], [f"{STEM}-In1_Cu.g1"])
        self.assertIn("release.layer_count_mismatch", codes(found))

    def test_changed_drill_tool(self):
        edit(self.path(PTH), "T1C0.300", "T1C0.350")
        found = self.check()
        self.assertEqual(set(codes(found)), {"release.file_changed", "release.drill_tool_mismatch"})
        self.assertIn("the manifest has 0.3 mm", " ".join(f["message"] for f in found))

    def test_changed_drill_tool_with_a_new_manifest(self):
        edit(self.path(PTH), "T1C0.300", "T1C0.350")
        self.write_manifest()
        found = self.check()
        self.assertEqual([(f["code"], f["file"]) for f in found], [("release.drill_tool_mismatch", PTH)])
        self.assertIn("8 hole(s), first: 0.350 mm drilled and 0.300 mm in the netlist", found[0]["message"])

    def test_moved_drill_hit_with_a_new_manifest(self):
        edit(self.path(PTH), "X10.0Y10.0", "X10.5Y10.0")
        self.write_manifest()
        self.assertEqual([(f["code"], f["file"]) for f in self.check()],
                         [("release.drill_hit_mismatch", PTH), ("release.drill_hit_mismatch", f"{STEM}.d356")])

    def test_unlisted_and_unreadable_files(self):
        with open(self.path("notes.txt"), "w", encoding="utf-8") as f:
            f.write("x")
        self.assertEqual([(f["code"], f["file"]) for f in self.check()], [("release.file_unlisted", "notes.txt")])
        os.remove(self.path("notes.txt"))
        for name, text in ((f"{STEM}-job.gbrjob", "{}"), (f"{STEM}-job.gbrjob", '{"GeneralSpecs": {}}'),
                           (f"{STEM}-positions.csv", "a,b\n"),
                           (f"{STEM}-F_Cu.gtl", "M02*\n"), (f"{STEM}.d356", "999\n"),
                           (f"{STEM}-plugging-back.gbr", "%TF,FileFunction,Other,Plugging-Back*%\n")):
            with self.subTest(name=name):
                with open(self.path(name), encoding="utf-8") as f:
                    before = f.read()
                with open(self.path(name), "w", encoding="utf-8", newline="\n") as f:
                    f.write(text)
                found = self.check()
                self.assertIn(("release.file_unreadable", name), [(f["code"], f["file"]) for f in found])
                self.assertIn(("release.file_changed", name), [(f["code"], f["file"]) for f in found])
                with open(self.path(name), "w", encoding="utf-8", newline="\n") as f:
                    f.write(before)
        self.assertEqual(self.check(), [])

    def test_second_job_or_netlist_is_refused(self):
        for name in (f"{STEM}-job.gbrjob", f"{STEM}.d356"):
            copy = "z-" + name
            shutil.copyfile(self.path(name), self.path(copy))
            pkg = rm.read_package(self.dir, [name, copy])
            self.assertEqual(codes(pkg["findings"]), ["release.file_unreadable"])

    def test_package_without_a_netlist_or_job(self):
        for name, code in ((f"{STEM}.d356", "release.drill_hit_mismatch"),
                           (f"{STEM}-job.gbrjob", "release.layer_count_mismatch")):
            os.remove(self.path(name))
            found = self.check()
            self.assertIn("release.file_missing", codes(found))
            self.assertIn(code, codes(found))
            shutil.copyfile(os.path.join(EXPORTED, name), self.path(name))

    def test_files_from_another_revision(self):
        name = f"{STEM}-B_Cu.gbl"
        with open(self.path(name), encoding="utf-8") as f:
            project = next(line for line in f if "TF.ProjectId" in line).strip()
        edit(self.path(name), project, project.replace(",B*%", ",A*%"))
        self.write_manifest()
        self.assertEqual([(f["code"], f["file"]) for f in self.check()], [("release.revision_mismatch", name)])
        guid = project.split(",")[2]
        edit(self.path(name), project.replace(",B*%", ",A*%"), project.replace(guid, "0" + guid[1:]))
        self.write_manifest()
        self.assertEqual([(f["code"], f["file"]) for f in self.check()], [("release.revision_mismatch", None)])

    def test_layer_count_and_purpose(self):
        edit(self.path(f"{STEM}-in1-in2.drl"), "FileFunction,Plated,2,3,Buried", "FileFunction,Plated,2,5,Buried")
        edit(self.path(f"{STEM}-job.gbrjob"), '"LayerNumber": 4', '"LayerNumber": 6')
        edit(self.path(f"{STEM}-In1_Cu.g1"), "Copper,L2,Inr", "Copper,L3,Inr")
        self.write_manifest()
        found = self.check()
        self.assertEqual(codes(found), ["release.file_purpose_mismatch"] + ["release.layer_count_mismatch"] * 3)
        self.change_manifest(lambda m: next(e for e in m["files"] if e["path"] == PTH).update(purpose="NonPlated"))
        self.assertIn(("release.file_purpose_mismatch", PTH), [(f["code"], f["file"]) for f in self.check()])

    def test_loss_that_is_not_accepted(self):
        self.write_manifest(accepted=frozenset({"backdrill"}))
        found = self.check()
        self.assertEqual(set(codes(found)), {"release.lost_intent"})
        self.assertEqual(len(found), len(ALWAYS_LOST.split(",")) - 1)

    def test_outline(self):
        checked = rm.check_package(self.dir, foc.parse_ipcd356_netlist)
        manifest, pkg = checked["manifest"], checked["package"]
        self.assertEqual(rm.check_outline(manifest, pkg, OUTLINE), [])
        self.assertEqual(rm.check_outline(manifest, pkg, [v + 1.0 for v in OUTLINE]), [])
        self.assertEqual(len(rm.check_outline(manifest, pkg, [-50.0, -50.0, 40060.0, 30050.0])), 2)
        self.assertEqual(len(rm.check_outline(manifest, pkg, [v + 10.0 for v in OUTLINE])), 1)
        self.assertEqual(len(rm.check_outline(manifest, pkg, None)), 1)
        nan = float("nan")
        self.assertEqual(len(rm.check_outline(manifest, pkg, [nan] * 4)), 2)
        del pkg["job"]["GeneralSpecs"]["Size"]
        self.assertIn("board size", rm.check_outline(manifest, pkg, OUTLINE)[0]["message"])


class CommandLine(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = tmp.name
        self.pkg = os.path.join(self.tmp, "pkg")

    def run_tool(self, *argv, run=fake_kicad):
        out, err = io.StringIO(), io.StringIO()
        with mock.patch.object(foc, "_run_cmd", side_effect=run), contextlib.redirect_stdout(out), \
             contextlib.redirect_stderr(err):
            rc = foc.main(["--second-checker", "none", "--kicad-cli", sys.executable,
                           *(["--hyperroute", ROUTER] if ROUTER else []), *argv])
        return rc, json.loads(out.getvalue()) if out.getvalue() else None, err.getvalue()

    def write(self, *argv, **kwargs):
        return self.run_tool("--pcb", BOARD, "--write-package", self.pkg, "--variant", "Lite", *argv, **kwargs)

    def test_lost_intent_stops_the_package(self):
        rc, report, err = self.write()
        self.assertEqual((rc, report["verdict"], report["refusal_code"]), (4, "refused", "release.lost_intent"))
        self.assertFalse(os.path.exists(self.pkg))
        self.assertIn("via_filling (2), first: via at 115, 55 mm.", err)
        # Part of the list is not the list.
        rc, _, err = self.write("--formats", ALL_FORMATS, "--accept-lost", "backdrill")
        self.assertEqual(rc, 4)
        self.assertIn(f"--accept-lost {ALWAYS_LOST}", err)
        self.assertFalse(os.path.exists(self.pkg))

    @unittest.skipUnless(ROUTER, "hyperroute is not built")
    def test_write_then_check_then_break(self):
        rc, report, err = self.write("--formats", ALL_FORMATS, "--accept-lost", ALWAYS_LOST)
        self.assertEqual((rc, report["verdict"], err), (0, "pass", ""))
        self.assertEqual(set(os.listdir(self.pkg)), set(exported_names()) | {rm.MANIFEST_NAME})
        with open(os.path.join(self.pkg, rm.MANIFEST_NAME), encoding="utf-8") as f:
            manifest = json.load(f)
        self.assertEqual(manifest["board"]["outline_bbox_um"], OUTLINE)
        self.assertTrue(all(e["accepted"] for e in manifest["intent"]["lost"]))
        self.assertEqual(self.write("--accept-lost", ALWAYS_LOST)[0], 64)  # The folder is not empty.

        rc, report, _ = self.run_tool("--package", self.pkg)
        self.assertEqual((rc, report["verdict"], report["connectivity"]["opens"]), (0, "pass", []))
        self.assertEqual(report["connectivity"]["summary"]["ipc_vias"], 11)  # Three are blind or buried.

        # A changed outline, with a manifest that states the new hashes, is found by the Gerber reader.
        outline = os.path.join(self.pkg, f"{STEM}-Edge_Cuts.gm1")
        with open(outline, encoding="utf-8") as f:
            text = f.read()
        with open(outline, "w", encoding="utf-8", newline="\n") as f:
            f.write(text.replace("X40000000", "X41000000"))
        with open(outline, "rb") as f:
            digest = hashlib.sha256(f.read()).hexdigest()
        next(e for e in manifest["files"] if e["path"] == os.path.basename(outline))["sha256"] = digest
        with open(os.path.join(self.pkg, rm.MANIFEST_NAME), "w", encoding="utf-8") as f:
            json.dump(manifest, f)
        rc, report, _ = self.run_tool("--package", self.pkg)
        self.assertEqual((rc, set(codes(report["findings"]))), (5, {"release.outline_mismatch"}))

        edit(os.path.join(self.pkg, PTH), "T1C0.300", "T1C0.350")
        # A Gerber folder with a manifest gets the same check.
        for argv in (["--package", self.pkg], ["--gerber-dir", self.pkg, "--ipcd356", "unused.d356"]):
            rc, report, err = self.run_tool(*argv)
            self.assertEqual((rc, report["verdict"], report["connectivity"]), (5, "fail", None))
            self.assertIn(f"release.file_changed: {PTH}:", err)

        os.remove(os.path.join(self.pkg, rm.MANIFEST_NAME))
        rc, report, _ = self.run_tool("--package", self.pkg)
        self.assertEqual((rc, codes(report["findings"])), (5, ["release.manifest_missing"]))

    @unittest.skipUnless(ROUTER, "hyperroute is not built")
    def test_open_profile_stops_the_write(self):
        def gap(cmd, **kwargs):
            done = fake_kicad(cmd, **kwargs)
            if "gerbers" in cmd:
                path = os.path.join(cmd[cmd.index("--output") + 1], f"{STEM}-Edge_Cuts.gm1")
                edit(path, "X0Y30000000D01*", "X0Y29995000D01*")
            return done

        rc, report, err = self.write("--formats", ALL_FORMATS, "--accept-lost", ALWAYS_LOST, run=gap)
        self.assertEqual((rc, codes(report["findings"])), (5, ["release.outline_gap"]))
        self.assertIn("[0.0, 29995.0] um", err)
        self.assertFalse(os.path.exists(self.pkg))

    @unittest.skipUnless(ROUTER, "hyperroute is not built")
    def test_cutout_with_unchanged_extent_and_updated_hash(self):
        rc, _, err = self.write("--formats", ALL_FORMATS, "--accept-lost", ALWAYS_LOST)
        self.assertEqual((rc, err), (0, ""))
        name = f"{STEM}-Edge_Cuts.gm1"
        outline = os.path.join(self.pkg, name)
        edit(outline, "M02*", "G75*\nX3000000Y2000000D02*\nG03*\nX3000000Y2000000I-1000000J0D01*\nM02*")
        path = os.path.join(self.pkg, rm.MANIFEST_NAME)
        with open(path, encoding="utf-8") as f:
            manifest = json.load(f)
        with open(outline, "rb") as f:
            data = f.read()
        entry = next(e for e in manifest["files"] if e["path"] == name)
        entry.update(sha256=hashlib.sha256(data).hexdigest(), bytes=len(data))
        with open(path, "w", encoding="utf-8") as f:
            json.dump(manifest, f)
        rc, report, _ = self.run_tool("--package", self.pkg)
        self.assertEqual((rc, codes(report["findings"])), (5, ["release.outline_mismatch"]))
        self.assertIn("position_um", report["findings"][0])
        self.assertEqual(report["connectivity"]["outline_bbox_um"], OUTLINE)

    @unittest.skipUnless(ROUTER, "hyperroute is not built")
    def test_moved_cutout_and_v1_manifest_exit_codes(self):
        rc, _, err = self.write("--formats", ALL_FORMATS, "--accept-lost", ALWAYS_LOST)
        self.assertEqual((rc, err), (0, ""))
        name = f"{STEM}-Edge_Cuts.gm1"
        outline = os.path.join(self.pkg, name)
        path = os.path.join(self.pkg, rm.MANIFEST_NAME)
        with open(path, encoding="utf-8") as f:
            manifest = json.load(f)
        with open(outline, encoding="utf-8") as f:
            base = f.read()

        def slot(x, y):
            x, y = round(x * 1000), round(y * 1000)
            return (f"X{x}Y{y}D02*\nX{x+400}Y{y}D01*\nX{x+400}Y{y+3000}D01*\n"
                    f"X{x}Y{y+3000}D01*\nX{x}Y{y}D01*\n")

        def run_with(text, updater):
            data = text.encode("utf-8")
            with open(outline, "wb") as f:
                f.write(data)
            updated = json.loads(json.dumps(manifest))
            next(e for e in updated["files"] if e["path"] == name).update(
                sha256=hashlib.sha256(data).hexdigest(), bytes=len(data))
            updater(updated)
            with open(path, "w", encoding="utf-8") as f:
                json.dump(updated, f)
            return self.run_tool("--package", self.pkg)

        board_slot = [[.2, 200, .6, 200], [.6, 200, .6, 203], [.6, 203, .2, 203], [.2, 203, .2, 200]]
        for case, x, y, expected_rc in (
            ("control", .2, 200, 0),
            ("far_edge", 39999.4, 200, 5),
            ("same_edge_7mm", .2, 7200, 5),
            ("interior", 20000, 7200, 5),
        ):
            with self.subTest(case=case):
                rc, report, _ = run_with(
                    base.replace("M02*", slot(x, y) + "M02*"),
                    lambda m: m["board"]["outline_draws_um"].extend(board_slot),
                )
                self.assertEqual(rc, expected_rc)
                self.assertEqual(report["verdict"], "pass" if expected_rc == 0 else "fail")
                self.assertEqual(codes(report["findings"]), [] if expected_rc == 0 else ["release.outline_mismatch"])

        def to_v1(m):
            m["schema_version"] = 1
            del m["board"]["outline_draws_um"]

        rc, report, _ = run_with(base, to_v1)
        self.assertEqual((rc, report["verdict"], report["findings"]), (0, "pass", []))
        self.assertFalse(report["connectivity"]["outline_reference_available"])
        rc, report, _ = run_with(base.replace("X0Y30000000D01*", "X0Y29995000D01*"), to_v1)
        self.assertEqual((rc, report["verdict"], codes(report["findings"])), (5, "fail", ["release.outline_gap"]))

    @unittest.skipUnless(ROUTER, "hyperroute is not built")
    def test_board_that_fails_a_check_gives_no_package(self):
        def missing_hit(cmd, **kwargs):
            done = fake_kicad(cmd, **kwargs)
            if "excellon" in cmd:
                edit(os.path.join(cmd[cmd.index("--output") + 1], PTH), "X10.0Y10.0\n", "")
            return done

        rc, report, _ = self.write("--formats", ALL_FORMATS, "--accept-lost", ALWAYS_LOST, run=missing_hit)
        self.assertEqual((rc, report["verdict"]), (5, "fail"))
        self.assertFalse(os.path.exists(self.pkg))

    @unittest.skipUnless(ROUTER, "hyperroute is not built")
    def test_open_net_gives_no_package(self):
        real = foc.check_fabrication_outputs

        def with_open(**kwargs):
            return {**real(**kwargs), "geometry_ok": False}

        with mock.patch.object(foc, "check_fabrication_outputs", side_effect=with_open):
            rc, report, _ = self.write("--formats", ALL_FORMATS, "--accept-lost", ALWAYS_LOST)
        self.assertEqual((rc, report["verdict"], report["findings"]), (2, "fail", []))
        self.assertFalse(os.path.exists(self.pkg))

    def test_usage_errors(self):
        for argv in (
            ["--pcb", BOARD, "--variant", "Lite"],
            ["--package", self.tmp, "--accept-lost", "backdrill"],
            ["--write-package", self.pkg],
            ["--pcb", BOARD, "--write-package", self.pkg, "--package", self.tmp],
            ["--pcb", BOARD, "--package", self.tmp],
            ["--package", self.tmp, "--ipcd356", "x"],
            ["--pcb", BOARD, "--write-package", self.pkg, "--formats", ""],
            ["--pcb", BOARD, "--write-package", self.pkg, "--variant", "Full"],
        ):
            with self.subTest(argv=argv):
                self.assertEqual(self.run_tool(*argv)[0], 64)
        self.assertEqual(self.run_tool("--package", os.path.join(self.tmp, "none"))[0], 1)
        self.assertEqual(self.write("--kicad-cli", os.path.join(self.tmp, "none"))[0], 1)

    def test_failed_exports(self):
        def fail_on(word):
            def run(cmd, **kwargs):
                if word in cmd and "excellon" not in cmd:
                    return mock.Mock(returncode=2, stdout="", stderr="no licence for " + word)
                return fake_kicad(cmd, **kwargs)
            return run

        for word in ("pos", "drill"):
            rc, _, err = self.write("--formats", ALL_FORMATS, run=fail_on(word))
            self.assertEqual(rc, 1)
            self.assertIn("no licence for " + word, err)

        def unknown_file(cmd, **kwargs):
            done = fake_kicad(cmd, **kwargs)
            if "gerbers" in cmd:
                with open(os.path.join(cmd[cmd.index("--output") + 1], "x.gbr"), "w", encoding="utf-8") as f:
                    f.write("M02*\n")
            return done

        rc, _, err = self.write(run=unknown_file)
        self.assertEqual(rc, 1)
        self.assertIn("cannot read the exported file x.gbr", err)

    def test_live_kicad(self):
        if not (ROUTER and shutil.which("kicad-cli")):
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("hyperroute or kicad-cli is not available")
            self.skipTest("hyperroute or kicad-cli is not available")
        board = os.path.join(self.tmp, os.path.basename(BOARD))  # kicad-cli writes a .kicad_prl beside the board.
        shutil.copyfile(BOARD, board)
        rc, report, err = self.run_tool(
            "--pcb", board, "--write-package", self.pkg, "--variant", "Lite", "--formats", ALL_FORMATS,
            "--accept-lost", ALWAYS_LOST, "--kicad-cli", shutil.which("kicad-cli"), run=REAL_RUN)
        self.assertEqual((rc, err), (0, ""), report)
        self.assertEqual(",".join(codes(report["intent"]["lost"])), ALWAYS_LOST)
        self.assertEqual(set(os.listdir(self.pkg)), set(exported_names()) | {rm.MANIFEST_NAME})


if __name__ == "__main__":
    unittest.main()
