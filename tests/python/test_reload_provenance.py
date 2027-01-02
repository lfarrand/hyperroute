# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Tests for Item 320: identify copper from a previous job after a board reload.

Offline tests (no KiCad required) check all ten reload cases on saved .kicad_pcb files,
plus anchorless board fallback, missing or duplicate UUIDs, sidecar JSON I/O, and report text.

Live KiCad 10.0.9 tests (mandatory when KR_REQUIRE_LIVE=1) run real pcbnew save, reload,
edit, lock, split, recreate, undo, and Specctra .ses session import round-trips, plus
kicad-python (kipy) LiveBoard ID capture and provenance snapshots.
"""
import copy
import hashlib
import json
import os
import shutil
import sys
import tempfile
import types
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
PLUGIN = os.path.join(ROOT, "kicad_plugin", "hyperroute_ipc")
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, PLUGIN)

import hr_kicad  # noqa: E402
import route_preview as rp  # noqa: E402

try:
    import pcbnew  # noqa: F401
    HAVE_PCBNEW = True
except Exception:  # noqa: BLE001
    HAVE_PCBNEW = False

try:
    import kipy  # noqa: F401
    HAVE_KIPY = True
except ImportError:
    HAVE_KIPY = False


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
REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"


def _file_sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def _board_shell(nets, body, *, edge_uuid="a0000001-0000-4000-8000-000000000001", w=40, h=30, include_edge=True):
    net_lines = "\n".join('\t(net %d "%s")' % (i, name) for i, name in enumerate(nets))
    edge = ""
    if include_edge:
        edge = (
            '\t(gr_rect (start 0 0) (end %s %s)\n'
            '\t\t(stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts")\n'
            '\t\t(uuid "%s"))\n' % (w, h, edge_uuid)
        )
    return (
        "(kicad_pcb\n"
        "\t(version 20260206)\n"
        '\t(generator "pcbnew")\n'
        '\t(generator_version "10.0")\n'
        "\t(general (thickness 1.6) (legacy_teardrops no))\n"
        '\t(paper "A4")\n'
        "\t(layers\n"
        '\t\t(0 "F.Cu" signal)\n'
        '\t\t(2 "B.Cu" signal)\n'
        '\t\t(1 "F.Mask" user)\n'
        '\t\t(3 "B.Mask" user)\n'
        '\t\t(5 "F.SilkS" user "F.Silkscreen")\n'
        '\t\t(7 "B.SilkS" user "B.Silkscreen")\n'
        '\t\t(25 "Edge.Cuts" user)\n'
        '\t\t(31 "F.CrtYd" user "F.Courtyard")\n'
        '\t\t(29 "B.CrtYd" user "B.Courtyard")\n'
        "\t)\n"
        "\t(setup (pad_to_mask_clearance 0.05) (allow_soldermask_bridges_in_footprints no))\n"
        "%s\n"
        "%s"
        "%s\n"
        ")\n"
    ) % (net_lines, edge, body)


def _pad_fp(ref, x, y, net_id, net_name, uid_prefix, layer="F.Cu"):
    mask = "F.Mask" if layer == "F.Cu" else "B.Mask"
    silk = "F.SilkS" if layer == "F.Cu" else "B.SilkS"
    return (
        '\t(footprint "Synthetic:Pad1" (layer "%s") (at %s %s)\n'
        '\t\t(uuid "%s0")\n'
        '\t\t(property "Reference" "%s" (at 0 -1.5 0) (layer "%s") (hide yes)\n'
        '\t\t\t(uuid "%s1") (effects (font (size 1 1) (thickness 0.15))))\n'
        "\t\t(attr smd)\n"
        '\t\t(pad "1" smd rect (at 0 0) (size 1 1) (layers "%s" "%s")\n'
        '\t\t\t(net %d "%s") (uuid "%s2"))\n'
        "\t)"
        % (layer, x, y, uid_prefix, ref, silk, uid_prefix, layer, mask, net_id, net_name, uid_prefix)
    )


def _seg_sexpr(x0, y0, x1, y1, net_id, uid, *, width=0.25, layer="F.Cu", locked=False):
    lock_part = " (locked yes)" if locked else ""
    return (
        '\t(segment (start %s %s) (end %s %s) (width %s) (layer "%s")%s (net %d) (uuid "%s"))'
        % (x0, y0, x1, y1, width, layer, lock_part, net_id, uid)
    )


def _via_sexpr(x, y, net_id, uid, *, size=0.6, drill=0.3, layers=("F.Cu", "B.Cu"), via_type="", locked=False):
    vt = (" " + via_type) if via_type else ""
    lock_part = " (locked yes)" if locked else ""
    layer_str = " ".join('"%s"' % l for l in layers)
    return (
        '\t(via%s (at %s %s) (size %s) (drill %s) (layers %s)%s (net %d) (uuid "%s"))'
        % (vt, x, y, size, drill, layer_str, lock_part, net_id, uid)
    )


def _write_pro(board_path):
    pro_path = os.path.splitext(board_path)[0] + ".kicad_pro"
    data = {
        "board": {
            "design_settings": {
                "rules": {
                    "min_clearance": 0.2,
                    "min_track_width": 0.2,
                    "min_copper_edge_clearance": 0.3,
                }
            }
        },
        "net_settings": {
            "classes": [{
                "name": "Default",
                "clearance": 0.2,
                "track_width": 0.25,
                "via_diameter": 0.6,
                "via_drill": 0.3,
            }]
        },
    }
    with open(pro_path, "w", encoding="utf-8") as f:
        json.dump(data, f, indent=2)
    return pro_path


# Fixed UUIDs for the offline mixed-net fixture.
UID_USER_TRACK = "b0000001-0000-4000-8000-000000000001"
UID_HR_TRACK_1 = "b0000001-0000-4000-8000-000000000101"
UID_HR_VIA_1 = "b0000001-0000-4000-8000-000000000102"
UID_HR_TRACK_2 = "b0000001-0000-4000-8000-000000000103"


def _mixed_net_board_text(*, hr_copper_lines=None, fp_seed="a0000001-0000-4000-8000-0000000010",
                          edge_uuid="a0000001-0000-4000-8000-000000000001"):
    base_lines = [
        _pad_fp("R1", 5, 10, 1, "SIG", fp_seed + "1", layer="F.Cu"),
        _pad_fp("R2", 30, 10, 1, "SIG", fp_seed + "2", layer="B.Cu"),
        _pad_fp("R3", 5, 22, 2, "AUX", fp_seed + "3", layer="F.Cu"),
        _seg_sexpr(5, 10, 10, 10, 1, UID_USER_TRACK, width=0.25, layer="F.Cu"),
    ]
    if hr_copper_lines is None:
        hr_copper_lines = [
            _seg_sexpr(10, 10, 18, 10, 1, UID_HR_TRACK_1, width=0.25, layer="F.Cu"),
            _via_sexpr(18, 10, 1, UID_HR_VIA_1, size=0.6, drill=0.3, layers=("F.Cu", "B.Cu")),
            _seg_sexpr(18, 10, 30, 10, 1, UID_HR_TRACK_2, width=0.25, layer="B.Cu"),
        ]
    return _board_shell(["", "SIG", "AUX"], "\n".join(base_lines + list(hr_copper_lines)), edge_uuid=edge_uuid)


class OfflineReloadProvenanceTest(unittest.TestCase):
    """All ten Item 320 reload cases without requiring KiCad."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.d = self.tmp.name
        self.board_path = os.path.join(self.d, "mixed_net.kicad_pcb")
        with open(self.board_path, "w", encoding="utf-8") as f:
            f.write(_mixed_net_board_text())
        self.snap_after_apply = rp.read_provenance_snapshot_from_file(self.board_path)
        hr_ids = {UID_HR_TRACK_1, UID_HR_VIA_1, UID_HR_TRACK_2}
        created_items = [it for it in self.snap_after_apply["copper_items"] if it["id"] in hr_ids]
        self.record = rp.build_job_provenance_record(
            self.snap_after_apply["board_identity"],
            created_items,
            action="route_unrouted",
            board_revision_before="rev-0001",
            board_fingerprint_before="fp-before",
            commit_message="HyperRoute: Route unrouted",
            expected_added_count=3,
            id_source="kicad_pcb_file",
        )
        self.record_path = os.path.join(self.d, "mixed_net.provenance.json")
        rp.save_job_provenance_record(self.record, self.record_path)

    def _assert_read_only_and_byte_identical(self, path, sha_before, report):
        self.assertTrue(report["read_only"])
        self.assertFalse(report["grants_removal_right"])
        self.assertEqual(_file_sha256(path), sha_before)
        self.assertEqual(report["board_sha256"], sha_before)

    def test_01_unedited_reload_identifies_every_unchanged_addition_and_excludes_user_copper(self):
        sha_before = _file_sha256(self.board_path)
        report = rp.identify_previous_job_copper_on_file(self.record_path, self.board_path)
        self._assert_read_only_and_byte_identical(self.board_path, sha_before, report)

        self.assertEqual(report["status"], "ok")
        self.assertTrue(report["board_match"])
        self.assertTrue(report["provenance_available"])
        self.assertEqual(report["counts"]["tracked"], 3)
        self.assertEqual(report["counts"]["unchanged"], 3)
        self.assertEqual(report["counts"]["changed"], 0)
        self.assertEqual(report["counts"]["locked"], 0)
        self.assertEqual(report["counts"]["absent"], 0)
        self.assertEqual(report["counts"]["uncertain"], 0)
        self.assertEqual(report["counts"]["untracked_board_copper"], 1)
        self.assertEqual(report["untracked_board_copper_ids"], [UID_USER_TRACK])

        unchanged_ids = {e["id"] for e in report["buckets"]["unchanged"]}
        self.assertEqual(unchanged_ids, {UID_HR_TRACK_1, UID_HR_VIA_1, UID_HR_TRACK_2})
        self.assertNotIn(UID_USER_TRACK, unchanged_ids)
        for entry in report["buckets"]["unchanged"]:
            self.assertFalse(entry["locked"])
            self.assertTrue(entry["eligible_unchanged_unlocked"])
            self.assertFalse(entry["protected"])

        # Report formatter outputs read-only notice and counts.
        text = rp.format_reload_provenance_report(report)
        self.assertIn("read-only", text)
        self.assertIn("grants no right to remove copper", text)
        self.assertIn("Unchanged (unlocked): 3", text)

    def test_02_locked_via_is_classified_locked_never_unchanged(self):
        locked_path = os.path.join(self.d, "locked_via.kicad_pcb")
        with open(locked_path, "w", encoding="utf-8") as f:
            f.write(_mixed_net_board_text(hr_copper_lines=[
                _seg_sexpr(10, 10, 18, 10, 1, UID_HR_TRACK_1, width=0.25, layer="F.Cu"),
                _via_sexpr(18, 10, 1, UID_HR_VIA_1, size=0.6, drill=0.3, layers=("F.Cu", "B.Cu"), locked=True),
                _seg_sexpr(18, 10, 30, 10, 1, UID_HR_TRACK_2, width=0.25, layer="B.Cu"),
            ]))
        sha_before = _file_sha256(locked_path)
        report = rp.identify_previous_job_copper_on_file(self.record, locked_path)
        self._assert_read_only_and_byte_identical(locked_path, sha_before, report)

        self.assertEqual(report["counts"]["unchanged"], 2)
        self.assertEqual(report["counts"]["locked"], 1)
        locked_entry = report["buckets"]["locked"][0]
        self.assertEqual(locked_entry["id"], UID_HR_VIA_1)
        self.assertTrue(locked_entry["locked"])
        self.assertTrue(locked_entry["protected"])
        self.assertFalse(locked_entry["eligible_unchanged_unlocked"])
        self.assertEqual(locked_entry["differences"], [])

        # Locked AND edited still stays in locked (and records differences).
        locked_edit = os.path.join(self.d, "locked_edit.kicad_pcb")
        with open(locked_edit, "w", encoding="utf-8") as f:
            f.write(_mixed_net_board_text(hr_copper_lines=[
                _seg_sexpr(10, 10, 18, 10, 1, UID_HR_TRACK_1, width=0.4, layer="F.Cu", locked=True),
                _via_sexpr(18, 10, 1, UID_HR_VIA_1, size=0.6, drill=0.3, layers=("F.Cu", "B.Cu")),
                _seg_sexpr(18, 10, 30, 10, 1, UID_HR_TRACK_2, width=0.25, layer="B.Cu"),
            ]))
        rep2 = rp.identify_previous_job_copper_on_file(self.record, locked_edit)
        self.assertEqual(rep2["counts"]["locked"], 1)
        self.assertEqual(rep2["buckets"]["locked"][0]["differences"], ["width"])

    def test_03_edit_track_width_and_other_attributes_are_classified_changed(self):
        edited_path = os.path.join(self.d, "width_edited.kicad_pcb")
        with open(edited_path, "w", encoding="utf-8") as f:
            f.write(_mixed_net_board_text(hr_copper_lines=[
                _seg_sexpr(10, 10, 18, 10, 1, UID_HR_TRACK_1, width=0.35, layer="F.Cu"),
                _via_sexpr(18, 10, 1, UID_HR_VIA_1, size=0.6, drill=0.3, layers=("F.Cu", "B.Cu")),
                _seg_sexpr(18, 10, 30, 10, 1, UID_HR_TRACK_2, width=0.25, layer="B.Cu"),
            ]))
        sha_before = _file_sha256(edited_path)
        report = rp.identify_previous_job_copper_on_file(self.record, edited_path)
        self._assert_read_only_and_byte_identical(edited_path, sha_before, report)

        self.assertEqual(report["counts"]["unchanged"], 2)
        self.assertEqual(report["counts"]["changed"], 1)
        chg = report["buckets"]["changed"][0]
        self.assertEqual(chg["id"], UID_HR_TRACK_1)
        self.assertEqual(chg["differences"], ["width"])
        self.assertTrue(chg["protected"])
        self.assertFalse(chg["eligible_unchanged_unlocked"])

        # Also check layer, net, via pos, diameter, drill, span, and via type edits.
        multi_path = os.path.join(self.d, "multi_edited.kicad_pcb")
        with open(multi_path, "w", encoding="utf-8") as f:
            f.write(_mixed_net_board_text(hr_copper_lines=[
                _seg_sexpr(10, 10, 18, 10, 2, UID_HR_TRACK_1, width=0.25, layer="B.Cu"),
                _via_sexpr(18.5, 10, 1, UID_HR_VIA_1, size=0.8, drill=0.4, layers=("F.Cu", "F.Cu"), via_type="blind"),
                _seg_sexpr(18, 10, 30, 10, 1, UID_HR_TRACK_2, width=0.25, layer="B.Cu"),
            ]))
        rep_multi = rp.identify_previous_job_copper_on_file(self.record, multi_path)
        self.assertEqual(rep_multi["counts"]["changed"], 2)
        by_id = {e["id"]: e["differences"] for e in rep_multi["buckets"]["changed"]}
        self.assertEqual(by_id[UID_HR_TRACK_1], ["net", "layer"])
        self.assertEqual(by_id[UID_HR_VIA_1], ["pos", "diameter", "drill", "layer_span", "via_type"])

    def test_04_split_track_is_never_unchanged(self):
        # Subcase A: KiCad split keeps original UUID on the first half and creates a new UUID for the second half.
        split_keep = os.path.join(self.d, "split_keep_uuid.kicad_pcb")
        with open(split_keep, "w", encoding="utf-8") as f:
            f.write(_mixed_net_board_text(hr_copper_lines=[
                _seg_sexpr(10, 10, 18, 10, 1, UID_HR_TRACK_1, width=0.25, layer="F.Cu"),
                _via_sexpr(18, 10, 1, UID_HR_VIA_1, size=0.6, drill=0.3, layers=("F.Cu", "B.Cu")),
                _seg_sexpr(18, 10, 24, 10, 1, UID_HR_TRACK_2, width=0.25, layer="B.Cu"),
                _seg_sexpr(24, 10, 30, 10, 1, "b0000001-0000-4000-8000-000000000999", width=0.25, layer="B.Cu"),
            ]))
        sha_a = _file_sha256(split_keep)
        rep_a = rp.identify_previous_job_copper_on_file(self.record, split_keep)
        self._assert_read_only_and_byte_identical(split_keep, sha_a, rep_a)
        self.assertEqual(rep_a["counts"]["unchanged"], 2)
        self.assertEqual(rep_a["counts"]["changed"], 1)
        self.assertEqual(rep_a["buckets"]["changed"][0]["id"], UID_HR_TRACK_2)
        self.assertEqual(rep_a["buckets"]["changed"][0]["differences"], ["endpoints"])

        # Subcase B: destructive split gives both halves brand-new UUIDs -> uncertain (never unchanged).
        split_new = os.path.join(self.d, "split_new_uuids.kicad_pcb")
        with open(split_new, "w", encoding="utf-8") as f:
            f.write(_mixed_net_board_text(hr_copper_lines=[
                _seg_sexpr(10, 10, 18, 10, 1, UID_HR_TRACK_1, width=0.25, layer="F.Cu"),
                _via_sexpr(18, 10, 1, UID_HR_VIA_1, size=0.6, drill=0.3, layers=("F.Cu", "B.Cu")),
                _seg_sexpr(18, 10, 24, 10, 1, "b0000001-0000-4000-8000-000000000991", width=0.25, layer="B.Cu"),
                _seg_sexpr(24, 10, 30, 10, 1, "b0000001-0000-4000-8000-000000000992", width=0.25, layer="B.Cu"),
            ]))
        sha_b = _file_sha256(split_new)
        rep_b = rp.identify_previous_job_copper_on_file(self.record, split_new)
        self._assert_read_only_and_byte_identical(split_new, sha_b, rep_b)
        self.assertEqual(rep_b["counts"]["unchanged"], 2)
        self.assertEqual(rep_b["counts"]["uncertain"], 1)
        unc = rep_b["buckets"]["uncertain"][0]
        self.assertEqual(unc["id"], UID_HR_TRACK_2)
        self.assertTrue(unc["protected"])
        self.assertEqual(len(unc["different_uuid_candidates"]), 2)

    def test_05_recreated_track_with_identical_geometry_is_not_unchanged(self):
        recreated_uid = "c0000001-0000-4000-8000-000000000101"
        rec_path = os.path.join(self.d, "recreated.kicad_pcb")
        with open(rec_path, "w", encoding="utf-8") as f:
            f.write(_mixed_net_board_text(hr_copper_lines=[
                _seg_sexpr(10, 10, 18, 10, 1, recreated_uid, width=0.25, layer="F.Cu"),
                _via_sexpr(18, 10, 1, UID_HR_VIA_1, size=0.6, drill=0.3, layers=("F.Cu", "B.Cu")),
                _seg_sexpr(18, 10, 30, 10, 1, UID_HR_TRACK_2, width=0.25, layer="B.Cu"),
            ]))
        sha_before = _file_sha256(rec_path)
        report = rp.identify_previous_job_copper_on_file(self.record, rec_path)
        self._assert_read_only_and_byte_identical(rec_path, sha_before, report)

        self.assertEqual(report["counts"]["unchanged"], 2)
        self.assertEqual(report["counts"]["uncertain"], 1)
        unc = report["buckets"]["uncertain"][0]
        self.assertEqual(unc["id"], UID_HR_TRACK_1)
        self.assertTrue(unc["protected"])
        self.assertFalse(unc["eligible_unchanged_unlocked"])
        self.assertEqual([c["id"] for c in unc["different_uuid_candidates"]], [recreated_uid])
        self.assertIn("shape alone proves nothing", unc["reason"])

    def test_06_after_undo_all_additions_are_absent_and_touching_user_copper_does_not_confuse(self):
        undo_path = os.path.join(self.d, "after_undo.kicad_pcb")
        with open(undo_path, "w", encoding="utf-8") as f:
            f.write(_mixed_net_board_text(hr_copper_lines=[]))
        sha_before = _file_sha256(undo_path)
        report = rp.identify_previous_job_copper_on_file(self.record, undo_path)
        self._assert_read_only_and_byte_identical(undo_path, sha_before, report)

        self.assertEqual(report["status"], "ok")
        self.assertTrue(report["board_match"])
        self.assertEqual(report["counts"]["unchanged"], 0)
        self.assertEqual(report["counts"]["absent"], 3)
        self.assertEqual(report["counts"]["uncertain"], 0)
        self.assertEqual({e["id"] for e in report["buckets"]["absent"]},
                         {UID_HR_TRACK_1, UID_HR_VIA_1, UID_HR_TRACK_2})
        self.assertEqual(report["untracked_board_copper_ids"], [UID_USER_TRACK])

    def test_07_after_session_import_all_items_are_uncertain_shape_proves_nothing(self):
        # Specctra .ses import assigns fresh UUIDs to unlocked copper and can round coordinates by ~0.4 um.
        ses_path = os.path.join(self.d, "after_ses.kicad_pcb")
        with open(ses_path, "w", encoding="utf-8") as f:
            f.write(_mixed_net_board_text(hr_copper_lines=[
                _seg_sexpr(10.0002, 10, 18.0002, 10, 1, "d0000001-0000-4000-8000-000000000101", width=0.25, layer="F.Cu"),
                _via_sexpr(18.0002, 10, 1, "d0000001-0000-4000-8000-000000000102", size=0.6, drill=0.3, layers=("F.Cu", "B.Cu")),
                _seg_sexpr(18.0002, 10, 30, 10, 1, "d0000001-0000-4000-8000-000000000103", width=0.25, layer="B.Cu"),
            ]))
        sha_before = _file_sha256(ses_path)
        # Even without setting session_imported=True, different-UUID geometry collisions land in uncertain!
        report = rp.identify_previous_job_copper_on_file(self.record, ses_path)
        self._assert_read_only_and_byte_identical(ses_path, sha_before, report)
        self.assertEqual(report["counts"]["unchanged"], 0)
        self.assertEqual(report["counts"]["uncertain"], 3)

        # With explicit session_imported=True, even a surviving UUID is uncertain.
        rep_flag = rp.identify_previous_job_copper_on_file(self.record, self.board_path, session_imported=True)
        self.assertEqual(rep_flag["status"], "session_imported")
        self.assertEqual(rep_flag["counts"]["unchanged"], 0)
        self.assertEqual(rep_flag["counts"]["uncertain"], 3)

    def test_08_missing_or_corrupt_provenance_record_protects_all_copper_as_uncertain(self):
        sha_before = _file_sha256(self.board_path)
        missing_path = os.path.join(self.d, "does_not_exist.provenance.json")
        self.assertIsNone(rp.load_job_provenance_record(missing_path))

        for arg in (None, missing_path):
            report = rp.identify_previous_job_copper_on_file(arg, self.board_path)
            self._assert_read_only_and_byte_identical(self.board_path, sha_before, report)
            self.assertEqual(report["status"], "record_missing")
            self.assertFalse(report["provenance_available"])
            self.assertFalse(report["board_match"])
            self.assertEqual(report["counts"]["unchanged"], 0)
            self.assertEqual(report["counts"]["uncertain"], 4)
            self.assertEqual(report["counts"]["protected"], 4)

        corrupt_path = os.path.join(self.d, "corrupt.provenance.json")
        with open(corrupt_path, "w", encoding="utf-8") as f:
            f.write("{not valid json")
        rep_bad = rp.identify_previous_job_copper_on_file(corrupt_path, self.board_path)
        self.assertEqual(rep_bad["status"], "record_invalid")
        self.assertFalse(rep_bad["provenance_available"])
        self.assertEqual(rep_bad["counts"]["unchanged"], 0)
        self.assertEqual(rep_bad["counts"]["uncertain"], 4)

    def test_09_record_from_another_board_is_rejected_even_with_same_filename_and_geometry(self):
        other_dir = os.path.join(self.d, "other_project")
        os.makedirs(other_dir)
        other_path = os.path.join(other_dir, "mixed_net.kicad_pcb")
        # Different footprint/pad/edge UUIDs, identical filename and copper geometry.
        with open(other_path, "w", encoding="utf-8") as f:
            f.write(_mixed_net_board_text(
                fp_seed="f0000001-0000-4000-8000-0000000099",
                edge_uuid="f0000001-0000-4000-8000-000000000099",
            ))
        sha_before = _file_sha256(other_path)
        report = rp.identify_previous_job_copper_on_file(self.record, other_path)
        self._assert_read_only_and_byte_identical(other_path, sha_before, report)

        self.assertEqual(report["status"], "board_identity_mismatch")
        self.assertFalse(report["board_match"])
        self.assertEqual(report["counts"]["unchanged"], 0)
        self.assertEqual(report["counts"]["uncertain"], 3)
        for entry in report["buckets"]["uncertain"]:
            self.assertTrue(entry["protected"])
            self.assertIn("another board", entry["reason"])

    def test_10_kill_criterion_fallbacks_anchorless_missing_and_duplicate_uuids(self):
        # 1. Board with no persisted footprint/pad/edge UUIDs -> board_identity_unavailable.
        bare_path = os.path.join(self.d, "bare.kicad_pcb")
        with open(bare_path, "w", encoding="utf-8") as f:
            f.write(_board_shell(
                ["", "SIG"],
                _seg_sexpr(10, 10, 18, 10, 1, UID_HR_TRACK_1),
                include_edge=False,
            ))
        bare_snap = rp.read_provenance_snapshot_from_file(bare_path)
        self.assertFalse(bare_snap["board_identity"]["stable"])
        bare_rec = rp.build_job_provenance_record(bare_snap["board_identity"], bare_snap["copper_items"])
        rep_bare = rp.identify_previous_job_copper(bare_rec, bare_snap)
        self.assertEqual(rep_bare["status"], "board_identity_unavailable")
        self.assertFalse(rep_bare["board_match"])
        self.assertEqual(rep_bare["counts"]["unchanged"], 0)
        self.assertEqual(rep_bare["counts"]["uncertain"], 1)

        # 2. Item with empty UUID at Apply time -> uncertain (never matched by geometry).
        no_id_items = copy.deepcopy(self.record["added_items"])
        no_id_items[0]["id"] = ""
        rec_no_id = rp.build_job_provenance_record(
            self.snap_after_apply["board_identity"],
            no_id_items,
            expected_added_count=3,
        )
        self.assertFalse(rec_no_id["job"]["ids_complete"])
        rep_no_id = rp.identify_previous_job_copper(rec_no_id, self.snap_after_apply)
        self.assertEqual(rep_no_id["counts"]["unchanged"], 2)
        self.assertEqual(rep_no_id["counts"]["uncertain"], 1)
        self.assertIn("not supplied at Apply", rep_no_id["buckets"]["uncertain"][0]["reason"])

        # 3. Duplicate UUID in record or on reloaded board -> uncertain.
        dup_items = [copy.deepcopy(self.record["added_items"][0]), copy.deepcopy(self.record["added_items"][0])]
        rec_dup = rp.build_job_provenance_record(self.snap_after_apply["board_identity"], dup_items)
        rep_dup = rp.identify_previous_job_copper(rec_dup, self.snap_after_apply)
        self.assertEqual(rep_dup["counts"]["unchanged"], 0)
        self.assertEqual(rep_dup["counts"]["uncertain"], 2)

        dup_snap = copy.deepcopy(self.snap_after_apply)
        dup_snap["copper_items"].append(copy.deepcopy(self.record["added_items"][0]))
        rep_dup_board = rp.identify_previous_job_copper(self.record, dup_snap)
        self.assertEqual(rep_dup_board["counts"]["unchanged"], 2)
        self.assertEqual(rep_dup_board["counts"]["uncertain"], 1)
        self.assertIn("duplicate item UUID on reloaded board", rep_dup_board["buckets"]["uncertain"][0]["reason"])

        # 4. FileNotFoundError when board_path does not exist.
        with self.assertRaises(FileNotFoundError):
            rp.read_provenance_snapshot_from_file(os.path.join(self.d, "nope.kicad_pcb"))

        # 5. Kind mismatch on same UUID (track UUID reused by via) -> changed(["kind"]).
        kind_snap = copy.deepcopy(self.snap_after_apply)
        for it in kind_snap["copper_items"]:
            if it["id"] == UID_HR_TRACK_1:
                it.clear()
                it.update({
                    "kind": "via", "id": UID_HR_TRACK_1, "net": "SIG", "pos": [10_000_000, 10_000_000],
                    "diameter": 600_000, "drill": 300_000, "layer_span": ["F.Cu", "B.Cu"],
                    "via_type": "through", "locked": False,
                })
        rep_kind = rp.identify_previous_job_copper(self.record, kind_snap)
        self.assertEqual(rep_kind["counts"]["changed"], 1)
        self.assertEqual(rep_kind["buckets"]["changed"][0]["differences"], ["kind"])

        # 6. Helper edge cases: reversed endpoints/spans, zero-length track, removed items, unknown kind.
        self.assertEqual(rp._norm_via_span([]), [])
        self.assertEqual(rp._norm_via_span(["F.Cu"]), ["F.Cu", "F.Cu"])
        self.assertEqual(rp._norm_via_span(["B.Cu", "F.Cu"], ["F.Cu", "B.Cu"]), ["F.Cu", "B.Cu"])
        self.assertIsNone(rp._norm_provenance_item("bad"))
        self.assertIsNone(rp._norm_provenance_item({"kind": "zone"}))
        rev_t = rp._norm_provenance_item({
            "kind": "track", "id": "t-rev", "net": "SIG", "layer": "F.Cu",
            "start": [20_000_000, 10_000_000], "end": [10_000_000, 10_000_000], "width": 250_000,
        })
        self.assertEqual((rev_t["start"], rev_t["end"]), ([10_000_000, 10_000_000], [20_000_000, 10_000_000]))
        zero_a = {"kind": "track", "id": "z1", "net": "SIG", "layer": "F.Cu", "start": [1, 1], "end": [1, 1], "width": 250}
        zero_b = {"kind": "track", "id": "z2", "net": "SIG", "layer": "F.Cu", "start": [1, 1], "end": [1, 1], "width": 250}
        self.assertTrue(rp._track_collinear_overlap_match(zero_a, zero_b))
        self.assertFalse(rp._via_same_place_match(
            {"kind": "via", "id": "v1", "net": "SIG", "pos": [0, 0]},
            {"kind": "via", "id": "v2", "net": "AUX", "pos": [0, 0]},
        ))
        rec_with_rem = rp.build_job_provenance_record(
            self.snap_after_apply["board_identity"],
            [self.record["added_items"][0], {"kind": "unknown"}],
            removed_items=[{"kind": "track", "net": "SIG", "layer": "F.Cu", "width": 250_000,
                            "start": [1_000_000, 1_000_000], "end": [2_000_000, 1_000_000]}],
        )
        self.assertEqual(rec_with_rem["job"]["removed_count"], 1)


@unittest.skipUnless(HAVE_KICAD or REQUIRE_LIVE, "KiCad 10.0.9 pcbnew and kicad-cli are required")
class LiveKiCad10ReloadProvenanceTest(unittest.TestCase):
    """Live KiCad 10.0.9 verification across save, reload, edits, undo, and Specctra .ses import."""

    def setUp(self):
        if not HAVE_KICAD:
            self.fail("KR_REQUIRE_LIVE=1 but KiCad pcbnew or kicad-cli is missing")
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.d = self.tmp.name

    def _make_base_board(self, filename="mixed_live.kicad_pcb", fp_seed="a0000001-0000-4000-8000-0000000020",
                         edge_uuid="a0000001-0000-4000-8000-000000000020"):
        path = os.path.join(self.d, filename)
        with open(path, "w", encoding="utf-8") as f:
            f.write(_mixed_net_board_text(hr_copper_lines=[], fp_seed=fp_seed, edge_uuid=edge_uuid))
        _write_pro(path)
        return path

    def _apply_and_save(self, src_path, out_path):
        board = pcbnew.LoadBoard(src_path)
        changes = {
            "add": [
                {"kind": "track", "net": "SIG", "layer": "F.Cu", "width": 250_000,
                 "start": [10_000_000, 10_000_000], "end": [18_000_000, 10_000_000]},
                {"kind": "via", "net": "SIG", "pos": [18_000_000, 10_000_000],
                 "diameter": 600_000, "drill": 300_000, "layers": ["F.Cu", "B.Cu"]},
                {"kind": "track", "net": "SIG", "layer": "B.Cu", "width": 250_000,
                 "start": [18_000_000, 10_000_000], "end": [30_000_000, 10_000_000]},
            ],
            "remove": [],
        }
        created_records = []
        added, removed, errs = rp.apply_changes_to_pcbnew_board(pcbnew, board, changes, created_out=created_records)
        self.assertEqual((added, removed, errs), (3, 0, []))
        self.assertEqual(len(created_records), 3)
        snap_before_save = rp.read_provenance_snapshot_from_pcbnew(board, board_name=os.path.basename(out_path))
        record = rp.build_job_provenance_record(
            snap_before_save["board_identity"],
            created_records,
            action="route_unrouted",
            expected_added_count=3,
            id_source="kicad_pcbnew_apply",
        )
        self.assertTrue(record["job"]["ids_complete"])
        self.assertTrue(pcbnew.SaveBoard(out_path, board))
        _write_pro(out_path)
        return record, created_records, board.m_Uuid.AsString()

    def test_live_kicad_10_0_9_all_reload_cases_and_byte_identity(self):
        # Confirm KiCad 10.0.9 version.
        self.assertTrue(str(pcbnew.GetBuildVersion()).startswith("10.0.9"), pcbnew.GetBuildVersion())

        base_path = self._make_base_board("base_pre_job.kicad_pcb")
        applied_path = os.path.join(self.d, "applied_reload.kicad_pcb")
        record, created, first_board_uuid = self._apply_and_save(base_path, applied_path)
        rec_path = os.path.join(self.d, "applied.provenance.json")
        rp.save_job_provenance_record(record, rec_path)

        t1_uid = next(r["id"] for r in created if r["kind"] == "track" and r["layer"] == "F.Cu")
        t2_uid = next(r["id"] for r in created if r["kind"] == "track" and r["layer"] == "B.Cu")
        v1_uid = next(r["id"] for r in created if r["kind"] == "via")

        # 1. Unedited reload: verify both file reader and fresh pcbnew.LoadBoard agree 100%!
        sha_applied = _file_sha256(applied_path)
        reloaded_board = pcbnew.LoadBoard(applied_path)
        # Document Kill-criterion observation: KiCad 10.0.9 BOARD.m_Uuid changes on reload!
        self.assertNotEqual(reloaded_board.m_Uuid.AsString(), first_board_uuid)
        self.assertFalse(record["board_identity"]["native_board_uuid_stable"])

        snap_pcbnew = rp.read_provenance_snapshot_from_pcbnew(reloaded_board)
        snap_file = rp.read_provenance_snapshot_from_file(applied_path)
        self.assertEqual(snap_pcbnew["board_identity"]["anchor_digest"],
                         snap_file["board_identity"]["anchor_digest"])

        rep_file = rp.identify_previous_job_copper_on_file(rec_path, applied_path)
        rep_pcbnew = rp.identify_previous_job_copper(record, snap_pcbnew)
        for rep in (rep_file, rep_pcbnew):
            self.assertEqual(rep["status"], "ok")
            self.assertTrue(rep["board_match"])
            self.assertEqual(rep["counts"]["unchanged"], 3)
            self.assertEqual(rep["counts"]["changed"], 0)
            self.assertEqual(rep["counts"]["locked"], 0)
            self.assertEqual(rep["counts"]["absent"], 0)
            self.assertEqual(rep["counts"]["uncertain"], 0)
            self.assertEqual(rep["untracked_board_copper_ids"], [UID_USER_TRACK])
        self.assertEqual(_file_sha256(applied_path), sha_applied)

        # 2. Lock the via in pcbnew -> save -> reload -> classified locked!
        lock_path = os.path.join(self.d, "live_locked.kicad_pcb")
        b_lock = pcbnew.LoadBoard(applied_path)
        for tr in b_lock.GetTracks():
            if tr.m_Uuid.AsString() == v1_uid:
                tr.SetLocked(True)
        self.assertTrue(pcbnew.SaveBoard(lock_path, b_lock))
        sha_lock = _file_sha256(lock_path)
        rep_lock = rp.identify_previous_job_copper_on_file(record, lock_path)
        self.assertEqual(rep_lock["counts"]["unchanged"], 2)
        self.assertEqual(rep_lock["counts"]["locked"], 1)
        self.assertEqual(rep_lock["buckets"]["locked"][0]["id"], v1_uid)
        self.assertEqual(_file_sha256(lock_path), sha_lock)

        # 3. Edit track width in pcbnew -> save -> reload -> classified changed!
        width_path = os.path.join(self.d, "live_width.kicad_pcb")
        b_width = pcbnew.LoadBoard(applied_path)
        for tr in b_width.GetTracks():
            if tr.m_Uuid.AsString() == t1_uid:
                tr.SetWidth(350_000)
        self.assertTrue(pcbnew.SaveBoard(width_path, b_width))
        sha_width = _file_sha256(width_path)
        rep_width = rp.identify_previous_job_copper_on_file(record, width_path)
        self.assertEqual(rep_width["counts"]["unchanged"], 2)
        self.assertEqual(rep_width["counts"]["changed"], 1)
        self.assertEqual(rep_width["buckets"]["changed"][0]["id"], t1_uid)
        self.assertEqual(rep_width["buckets"]["changed"][0]["differences"], ["width"])
        self.assertEqual(_file_sha256(width_path), sha_width)

        # 4. Split track in pcbnew -> save -> reload -> classified changed (never unchanged)!
        split_path = os.path.join(self.d, "live_split.kicad_pcb")
        b_split = pcbnew.LoadBoard(applied_path)
        for tr in list(b_split.GetTracks()):
            if tr.m_Uuid.AsString() == t2_uid:
                tr.SetEnd(pcbnew.VECTOR2I(24_000_000, 10_000_000))
                t_extra = pcbnew.PCB_TRACK(b_split)
                t_extra.SetStart(pcbnew.VECTOR2I(24_000_000, 10_000_000))
                t_extra.SetEnd(pcbnew.VECTOR2I(30_000_000, 10_000_000))
                t_extra.SetWidth(250_000)
                t_extra.SetLayer(pcbnew.B_Cu)
                t_extra.SetNetCode(tr.GetNetCode())
                b_split.Add(t_extra)
        self.assertTrue(pcbnew.SaveBoard(split_path, b_split))
        sha_split = _file_sha256(split_path)
        rep_split = rp.identify_previous_job_copper_on_file(record, split_path)
        self.assertEqual(rep_split["counts"]["unchanged"], 2)
        self.assertEqual(rep_split["counts"]["changed"], 1)
        self.assertEqual(rep_split["buckets"]["changed"][0]["id"], t2_uid)
        self.assertEqual(_file_sha256(split_path), sha_split)

        # 5. Recreate track with identical geometry in pcbnew (new UUID) -> uncertain (never unchanged)!
        recreate_path = os.path.join(self.d, "live_recreate.kicad_pcb")
        b_rec = pcbnew.LoadBoard(applied_path)
        for tr in list(b_rec.GetTracks()):
            if tr.m_Uuid.AsString() == t1_uid:
                ncode = tr.GetNetCode()
                b_rec.Delete(tr)
                t_new = pcbnew.PCB_TRACK(b_rec)
                t_new.SetStart(pcbnew.VECTOR2I(10_000_000, 10_000_000))
                t_new.SetEnd(pcbnew.VECTOR2I(18_000_000, 10_000_000))
                t_new.SetWidth(250_000)
                t_new.SetLayer(pcbnew.F_Cu)
                t_new.SetNetCode(ncode)
                b_rec.Add(t_new)
        self.assertTrue(pcbnew.SaveBoard(recreate_path, b_rec))
        sha_rec = _file_sha256(recreate_path)
        rep_rec = rp.identify_previous_job_copper_on_file(record, recreate_path)
        self.assertEqual(rep_rec["counts"]["unchanged"], 2)
        self.assertEqual(rep_rec["counts"]["uncertain"], 1)
        self.assertEqual(rep_rec["buckets"]["uncertain"][0]["id"], t1_uid)
        self.assertEqual(_file_sha256(recreate_path), sha_rec)

        # 6. After Undo (pre-Apply board reloaded) -> all 3 additions absent!
        sha_base = _file_sha256(base_path)
        rep_undo = rp.identify_previous_job_copper_on_file(record, base_path)
        self.assertEqual(rep_undo["counts"]["unchanged"], 0)
        self.assertEqual(rep_undo["counts"]["absent"], 3)
        self.assertEqual(rep_undo["untracked_board_copper_ids"], [UID_USER_TRACK])
        self.assertEqual(_file_sha256(base_path), sha_base)

        # 7. After live KiCad 10.0.9 Specctra .ses import -> fresh UUIDs -> ALL 3 items uncertain!
        ses_file = os.path.join(self.d, "reimport.ses")
        with open(ses_file, "w", encoding="utf-8") as f:
            f.write(
                "(session reimport.ses\n"
                "  (base_design applied_reload.dsn)\n"
                "  (routes\n"
                "    (resolution um 10)\n"
                '    (parser (host_cad "hyperroute"))\n'
                "    (library_out\n"
                '      (padstack "Via[0-1]_600:300_um"\n'
                "        (shape (circle F.Cu 6000 0 0))\n"
                "        (shape (circle B.Cu 6000 0 0))\n"
                "        (attach off)\n"
                "      )\n"
                "    )\n"
                "    (network_out\n"
                "      (net SIG\n"
                "        (wire (path F.Cu 2500 50000 -100000 100000 -100000))\n"
                "        (wire (path F.Cu 2500 100000 -100000 180000 -100000))\n"
                '        (via "Via[0-1]_600:300_um" 180000 -100000)\n'
                "        (wire (path B.Cu 2500 180000 -100000 300000 -100000))\n"
                "      )\n"
                "    )\n"
                "  )\n"
                ")\n"
            )
        b_ses = pcbnew.LoadBoard(applied_path)
        self.assertTrue(pcbnew.ImportSpecctraSES(b_ses, ses_file))
        ses_board_path = os.path.join(self.d, "live_after_ses.kicad_pcb")
        self.assertTrue(pcbnew.SaveBoard(ses_board_path, b_ses))
        sha_ses = _file_sha256(ses_board_path)
        rep_ses = rp.identify_previous_job_copper_on_file(record, ses_board_path)
        self.assertEqual(rep_ses["counts"]["unchanged"], 0)
        self.assertEqual(rep_ses["counts"]["uncertain"], 3)
        self.assertEqual(_file_sha256(ses_board_path), sha_ses)

        # 8. Missing provenance record on reloaded KiCad board -> record_missing, all copper uncertain!
        rep_missing = rp.identify_previous_job_copper_on_file(None, applied_path)
        self.assertEqual(rep_missing["status"], "record_missing")
        self.assertEqual(rep_missing["counts"]["unchanged"], 0)
        self.assertEqual(rep_missing["counts"]["uncertain"], 4)

        # 9. Record from another KiCad board -> board_identity_mismatch!
        other_path = self._make_base_board(
            "other_board.kicad_pcb",
            fp_seed="f0000001-0000-4000-8000-0000000088",
            edge_uuid="f0000001-0000-4000-8000-000000000088",
        )
        sha_other = _file_sha256(other_path)
        rep_other = rp.identify_previous_job_copper_on_file(record, other_path)
        self.assertEqual(rep_other["status"], "board_identity_mismatch")
        self.assertEqual(rep_other["counts"]["unchanged"], 0)
        self.assertEqual(rep_other["counts"]["uncertain"], 3)
        self.assertEqual(_file_sha256(other_path), sha_other)

        # 10. Confirm live KiCad 10.0.9 DRC has zero errors on the applied board and bytes never moved.
        drc_out = os.path.join(self.d, "applied.drc.json")
        drc_res = rp._run_kicad_drc(applied_path, drc_out, refill=False, kicad_cli=KICAD_CLI)
        self.assertEqual([v for v in drc_res["violations"] if v.get("severity", "error") == "error"], [])
        self.assertEqual(_file_sha256(applied_path), sha_applied)


@unittest.skipUnless(HAVE_KIPY or REQUIRE_LIVE, "kicad-python (kipy) is required")
class LiveKipyProvenanceAdapterTest(unittest.TestCase):
    """Exercise hr_kicad.LiveBoard UUID capture, board identity, and reload check with real kipy types."""

    def test_live_board_captures_created_uuids_and_reload_classifies_unchanged_and_locked(self):
        from google.protobuf.any_pb2 import Any
        from kipy.board_types import Net, Track, Via
        from kipy.geometry import Vector2
        from kipy.proto.board import board_types_pb2 as bt
        from kipy.proto.common.commands import editor_commands_pb2 as ec
        from kipy.proto.common.types import DocumentSpecifier, KiCadObjectType, LockedState

        def pack(msg):
            a = Any()
            a.Pack(msg)
            return a

        fp = bt.FootprintInstance()
        fp.id.value = "fp-uuid-1"
        fp.reference_field.text.text.text = "R1"
        pad = bt.Pad()
        pad.id.value = "pad-uuid-1"
        pad.number = "1"
        pad.net.name = "SIG"
        pad.pad_stack.layers.append(bt.BL_F_Cu)
        fp.definition.items.append(pack(pad))

        edge = bt.BoardGraphicShape()
        edge.id.value = "edge-uuid-1"
        edge.layer = bt.BL_Edge_Cuts

        other_shape = bt.BoardGraphicShape()
        other_shape.id.value = "silk-uuid-1"
        other_shape.layer = bt.BL_F_SilkS

        stored_tracks = []
        stored_vias = []
        return_none_on_create = [False]

        class Client:
            def send(self, command, response):
                r = response()
                if isinstance(command, ec.GetItems):
                    if KiCadObjectType.KOT_PCB_FOOTPRINT in command.types:
                        r.items.append(pack(fp))
                    if KiCadObjectType.KOT_PCB_SHAPE in command.types:
                        r.items.append(pack(edge))
                        r.items.append(pack(other_shape))
                        r.items.append(pack(bt.BoardText()))
                return r

        class Board:
            name = "kipy_prov.kicad_pcb"
            client = Client()
            document = DocumentSpecifier()

            def get_project(self):
                return types.SimpleNamespace(path="/proj")

            def get_enabled_layers(self):
                return [bt.BL_F_Cu, bt.BL_B_Cu]

            def get_layer_name(self, layer):
                return {bt.BL_F_Cu: "F.Cu", bt.BL_B_Cu: "B.Cu"}[layer]

            def get_nets(self):
                n = Net()
                n.name = "SIG"
                return [n]

            def get_tracks(self):
                return list(stored_tracks) + [type("ArcTrack", (), {})()]

            def get_vias(self):
                return list(stored_vias)

            def begin_commit(self):
                return "c1"

            def remove_items(self, items):
                pass

            def create_items(self, items):
                if return_none_on_create[0]:
                    return None
                out = []
                for idx, item in enumerate(items, 1):
                    item.id.value = "kicad-uuid-%d" % idx
                    out.append(item)
                    if type(item).__name__ == "Track":
                        stored_tracks.append(item)
                    else:
                        stored_vias.append(item)
                return out

            def push_commit(self, commit, msg):
                pass

            def drop_commit(self, commit):
                pass

        live = hr_kicad.LiveBoard(types.SimpleNamespace(get_board=lambda: Board()))
        changes = {
            "add": [
                {"kind": "track", "net": "SIG", "layer": "F.Cu", "width": 250_000,
                 "start": [10_000_000, 10_000_000], "end": [18_000_000, 10_000_000]},
                {"kind": "via", "net": "SIG", "pos": [18_000_000, 10_000_000],
                 "padstack": "Via[0-1]_600:300_um", "diameter": 600_000, "drill": 300_000, "layers": ["F.Cu", "B.Cu"]},
            ],
            "remove": [],
            "kept": 0,
            "skipped": [],
        }

        pads = [
            {"uuid": "pad-uuid-1", "ref": "R1", "pad_number": "1", "x_nm": 10_000_000, "y_nm": 10_000_000,
             "layers": ["F.Cu"], "net": "SIG", "off_board": False},
            {"uuid": "pad-uuid-2", "ref": "R2", "pad_number": "1", "x_nm": 18_000_000, "y_nm": 10_000_000,
             "layers": ["B.Cu"], "net": "SIG", "off_board": False},
        ]
        clean_drc = {
            "kicad_version": "10.0.9",
            "coordinate_units": "mm",
            "included_severities": ["error", "warning"],
            "violations": [],
            "unconnected_items": [],
        }
        prev = rp.build_route_preview(
            "kipy_prov", "route_unrouted",
            {"pads": pads, "pad_groups_by_net": {"SIG": [["pad-uuid-1"], ["pad-uuid-2"]]}, "copper_items": []},
            {"pads": pads, "pad_groups_by_net": {"SIG": [["pad-uuid-1", "pad-uuid-2"]]}, "copper_items": changes["add"]},
            before_drc=clean_drc, after_drc=clean_drc, reviewed_changes=changes,
        )
        init_state = rp.capture_board_state(live)
        ctrl = rp.RoutePreviewController(
            prev, live=live, action="route_unrouted", action_label="Route unrouted",
            initial_state=init_state, reviewed_changes=changes,
        )
        res = ctrl.apply()
        self.assertTrue(res["applied"])
        prov = res["job_provenance"]
        self.assertTrue(prov["job"]["ids_complete"])
        self.assertEqual(prov["board_identity"]["footprint_count"], 1)
        self.assertEqual(prov["board_identity"]["pad_count"], 1)
        self.assertEqual(prov["board_identity"]["edge_cut_count"], 1)
        self.assertEqual({it["id"] for it in prov["added_items"]}, {"kicad-uuid-1", "kicad-uuid-2"})

        # Check reload through LiveBoard: both items unchanged (unlocked).
        rep = rp.identify_previous_job_copper_on_live(prov, live)
        self.assertEqual(rep["counts"]["unchanged"], 2)

        # Lock the via on the live board -> classified locked!
        stored_vias[0]._proto.locked = LockedState.LS_LOCKED
        rep_locked = rp.identify_previous_job_copper_on_live(prov, live)
        self.assertEqual(rep_locked["counts"]["unchanged"], 1)
        self.assertEqual(rep_locked["counts"]["locked"], 1)
        self.assertEqual(rep_locked["buckets"]["locked"][0]["id"], "kicad-uuid-2")

        # When create_items returns None, ids_complete is False and reload marks them uncertain!
        return_none_on_create[0] = True
        create, remove, _ = live.plan(changes)
        live.apply(create, remove, "HyperRoute: fallback")
        rec_info = live.last_created_records()
        self.assertFalse(rec_info["ids_complete"])
        self.assertEqual([it["id"] for it in rec_info["items"]], ["", ""])

        # Reversed track endpoints, reversed via span, empty id, and non-track created items.
        t_rev = Track()
        t_rev.start = Vector2.from_xy(20_000_000, 10_000_000)
        t_rev.end = Vector2.from_xy(10_000_000, 10_000_000)
        t_rev.width = 250_000
        t_rev.layer = bt.BL_F_Cu
        v_rev = Via()
        v_rev.position = Vector2.from_xy(18_000_000, 10_000_000)
        v_rev.diameter = 600_000
        v_rev.drill_diameter = 300_000
        v_rev.padstack.drill.start_layer = bt.BL_B_Cu
        v_rev.padstack.drill.end_layer = bt.BL_F_Cu
        live._capture_created_items([t_rev, v_rev], [t_rev, v_rev, type("ArcTrack", (), {})()])
        info_inc = live.last_created_records()
        self.assertFalse(info_inc["ids_complete"])
        self.assertEqual(info_inc["items"][0]["start"], [10_000_000, 10_000_000])
        self.assertEqual(info_inc["items"][1]["layer_span"], ["F.Cu", "B.Cu"])
        live._capture_created_items([], [])
        self.assertTrue(live.last_created_records()["ids_complete"])


if __name__ == "__main__":
    unittest.main()
