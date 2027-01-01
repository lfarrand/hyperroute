# SPDX-License-Identifier: AGPL-3.0-or-later
"""Regressions for interpreting ulx3s's native reports on equal or changed copper."""
from copy import deepcopy
import gzip
import hashlib
from io import BytesIO
from zipfile import ZipFile
import json
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

import pcbnew as p

from matched_native import classify, connectivity_ok
from native_inputs import rule_inputs, validate_inputs
from matched_native import rt
from retrieve_hosted import unpack
from replay_hosted import MAIN, PR98, PR100, RUN, TREES, WORKFLOW, adjudicate, check_receipt, compare_arms, replay_board
from native_contacts import ULX3S_GRAPHICS, assess, copper, graphic_contacts, key, report_views


class TestPhysicalControls(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.controls = json.loads(Path(__file__).with_name("ulx3s-controls.json").read_text())["controls"]

    def test_equal_copper_can_gain_and_lose_report_multiplicities(self):
        windows = self.controls["windows"]
        for name, added, gone, physical, aperture in (
                ("windows", 20, 0, (0, 0), (0, 0)),
                ("reimport-1", 24, 1, (6, 9), (6, 9)),
                ("reimport-2", 20, 0, (2, 2), (2, 2)),
                ("reimport-3", 24, 1, (7, 10), (6, 9))):
            with self.subTest(name=name):
                sample = self.controls[name]
                counts = sample["stripped_to_routed_uuid"]
                self.assertEqual((added, gone), (sum(counts["only_right"].values()), sum(counts["only_left"].values())))
                self.assertEqual(added - gone, sample["routed_total"] - sample["stripped_total"])
                result = assess(sample, {"windows": windows})["compared_with_controls"]["windows"]
                self.assertTrue(result["same_routed_copper"])
                self.assertEqual(len(windows["graphic_contacts"]), 2)
                self.assertEqual(result["graphic_contacts"], {"only_left": {}, "only_right": {}})
                for view, expected in (("physical", physical), ("aperture_net", aperture)):
                    self.assertEqual(expected, tuple(sum(result["views"][view][side].values())
                                                     for side in ("only_left", "only_right")))

    def test_matched_workflow_accepts_all_four_equal_copper_controls(self):
        for name, sample in self.controls.items():
            with self.subTest(name=name):
                self.assertEqual(classify(sample, self.controls)["review"], [])
        sample = deepcopy(self.controls["windows"])
        masks = sample["views"]["aperture_net"]["only_right"]
        original = next(k for k in masks if json.loads(k)[0] == "solder_mask_bridge")
        del masks[original]
        masks[key(["solder_mask_bridge", ["new-aperture"], [["Track", "+3V3"]]])] = 1
        self.assertTrue(classify(sample, self.controls)["review"])

    def test_restored_stripped_rp3_mask_witness_exceeds_every_signed_control(self):
        sample = deepcopy(self.controls["reimport-1"])
        self.assertIn("reimport-1", classify(sample, self.controls)["matching_controls"])
        for view in sample["views"].values():
            restored, = view["only_left"]
            self.assertIn("8e50c73c-3a09-42e0-b53a-c02f4723abaf", restored)
            self.assertIn("/power/P3V3", restored)
            self.assertEqual(view["only_left"].pop(restored), 1)
        result = classify(sample, self.controls)
        self.assertTrue(result["review"])
        self.assertFalse(result["matching_controls"])
        excess = {k: sum(n for witness, n in v["views"]["aperture_net"]["only_right"].items()
                         if json.loads(witness)[0] == "solder_mask_bridge")
                  for k, v in result["compared_with_controls"].items()}
        self.assertEqual(excess, {"windows": 9, "reimport-1": 1, "reimport-2": 9, "reimport-3": 1})

    def test_same_copper_zero_clearance_can_replace_one_short_on_the_exact_overlap(self):
        ref = self.controls["windows"]
        sample = deepcopy(ref)
        pair = next(k for k in sample["shorts"] if "PCB_TRACK" in k and "8cfecd9d" in k)
        old = next(k for k in sample["views"]["physical"]["only_right"]
                   if json.loads(k)[0] == "shorting_items" and key(json.loads(k)[2]) == pair)
        clearance = key(["clearance", "Clearance violation ( clearance 0.2000 mm; actual 0.0000 mm)", json.loads(pair)])
        del sample["shorts"][pair]
        for view in sample["views"].values():
            del view["only_right"][old]
            view["only_right"][clearance] = 1
        self.assertFalse(classify(sample, {"windows": ref})["review"])
        changed_copper = dict(sample, copper_multiset_sha256="different")
        self.assertTrue(classify(changed_copper, {"windows": ref})["review"])
        for view in sample["views"].values():
            view["only_right"][clearance] += 1
        self.assertTrue(classify(sample, {"windows": ref})["review"])

    def test_esp_fiducial_repairs_cannot_pay_for_a_third_physical_short(self):
        controls = json.loads(Path(__file__).with_name("esp_prog-controls.json").read_text())["controls"]
        repaired = deepcopy(controls["windows"])
        self.assertFalse(classify(repaired, controls)["review"])
        for view in repaired["views"].values():
            entries = view["only_right"]
            targets = [k for k in entries if "a66154ca-f352-4c46-85cc-f8f40e022877" in k]
            self.assertEqual(len(targets), 2)
            for k in targets:
                del entries[k]
            self.assertEqual(sum(entries.values()), 4)
        repaired["copper_multiset_sha256"] = "changed candidate copper"
        self.assertFalse(classify(repaired, controls)["review"])
        witness = next(k for k in repaired["views"]["physical"]["only_right"]
                       if json.loads(k)[0] == "shorting_items" and '"via"' in k)
        pair = key(json.loads(witness)[2])
        repaired["shorts"][pair] += 1
        for view in repaired["views"].values():
            view["only_right"][witness] += 1
        self.assertEqual(sum(repaired["views"]["physical"]["only_right"].values()), 5)
        result = classify(repaired, controls)
        self.assertEqual(result["unseen_physical_shorts"], {pair: 1})
        self.assertFalse(result["matching_controls"])
        self.assertTrue(result["review"])

    def test_matched_workflow_requires_both_routed_floors_and_totals(self):
        for native, native_total, routed, total, expected in (
                (609, 827, 645, 867, True), (610, 827, 646, 867, True),
                (608, 827, 645, 867, False), (609, 827, 644, 867, False),
                (609, 826, 645, 867, False), (609, 827, 645, 866, False)):
            self.assertEqual(connectivity_ok("ulx3s", dict(routed=native, connections=native_total),
                                             dict(connections_routed=routed, connections=total)), expected)

    def test_lower_count_still_flags_new_geometry_and_repeated_short(self):
        candidate = deepcopy(self.controls["windows"])
        original = next(pair for pair in candidate["shorts"] if "PCB_TRACK" in pair and "Polygon" in pair)
        pair = json.loads(original)
        track = next(item for item in pair if item[0] == "PCB_TRACK")
        track[4][0][0] += 1  # Same net, layer, width and graphic, changed endpoint by one nm.
        novel = key(sorted(pair, key=key))
        candidate["shorts"] = {novel: 1}
        self.assertLess(sum(candidate["shorts"].values()), sum(self.controls["windows"]["shorts"].values()))
        self.assertEqual(assess(candidate, self.controls)["unseen_physical_shorts"], {novel: 1})
        self.assertIn("unseen physical short or increased multiplicity", classify(candidate, self.controls)["review"])
        peak = max(s["shorts"].get(original, 0) for s in self.controls.values())
        candidate["shorts"] = {original: peak + 1}
        self.assertEqual(assess(candidate, self.controls)["unseen_physical_shorts"], {original: 1})

    def test_combined_comparison_uses_the_alias_arm_as_its_reference(self):
        def arm(sample, native, routed, expansions):
            return dict(samples={"original": dict(snapshot=sample, score={"routed": native})},
                        router_routed=routed, expansions=expansions, ses_sha256=str(expansions))
        main = arm(self.controls["windows"], 609, 645, 100)
        alias_only = arm(self.controls["reimport-1"], 611, 648, 97)
        integrated = arm(self.controls["reimport-1"], 610, 647, 101)
        contrasts = [compare_arms(base, integrated) for base in (main, alias_only)]
        self.assertEqual([(c["native_routed_delta"], c["router_routed_delta"], c["expansion_delta"])
                          for c in contrasts], [(1, 2, 1), (-1, -1, 4)])
        self.assertFalse(contrasts[1]["samples"]["original"]["review"])

    def test_replay_refuses_a_different_hosted_run(self):
        with TemporaryDirectory() as td:
            directory = Path(td) / "pr100-conditional-land-main"
            directory.mkdir()
            (directory / "workflow-run.txt").write_text("other run")
            with self.assertRaisesRegex(ValueError, "wrong workflow-run"):
                check_receipt(directory, "main")

    def test_stripped_pad_uuid_and_effective_rules_are_authenticated(self):
        with TemporaryDirectory() as temp:
            td = Path(temp)
            source = Path("bench/corpus/krt/esp_prog.kicad_pcb")
            path, _ = rt.prepare(str(source), str(td))
            stripped = Path(path)
            report = td / "esp_prog.unrouted.drc.json"
            rt.drc(path, str(report))
            # The pinned Nov-23 Windows control was captured on KiCad 10.0.8 with
            # --severity-error; verify the live report is from 10.0.8 or 10.0.9 and
            # covers errors, then project kicad_version and warning rows to
            # the pinned error-only control so every error violation witness, unconnected
            # count, pad UUID, and DRC setting is still authenticated identically.
            doc = json.loads(report.read_text(encoding="utf-8"))
            self.assertIn(doc.get("kicad_version"), ("10.0.8", "10.0.9"))
            self.assertIn("error", doc.get("included_severities", []))
            changed = False
            if doc["kicad_version"] != "10.0.8":
                doc["kicad_version"] = "10.0.8"
                changed = True
            if doc.get("included_severities") != ["error"]:
                doc["included_severities"] = ["error"]
                doc["violations"] = [v for v in doc.get("violations", []) if v.get("severity") == "error"]
                changed = True
            if changed:
                report.write_text(json.dumps(doc), encoding="utf-8")
            def validate(saved=None):
                return validate_inputs("esp_prog", stripped, report, [], saved, graphic_export=True)

            good = validate()
            self.assertEqual(validate(good), good)
            # The original producer did not record the stripped byte hashes. A new
            # receipt also authenticates the exact report bytes, including whitespace.
            report.write_bytes(report.read_bytes() + b"\n")
            with self.assertRaisesRegex(ValueError, "stripped_report_sha256"):
                validate(good)
            uuid = "a66154ca-f352-4c46-85cc-f8f40e022877"
            text = stripped.read_text(encoding="utf-8")
            tagged = rt.TMP_KEEPOUT + ":"
            self.assertIn(tagged, text)
            stripped.write_text(text.replace(tagged, tagged + "mismatched-", 1), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "stripped board differs"):
                validate()
            stripped.write_text(text, encoding="utf-8")
            index = text.rindex("(clearance 1.016)", 0, text.index(uuid))
            self.assertLess(text.index(uuid) - index, 250)
            stripped.write_text(text[:index] + text[index:].replace("(clearance 1.016)", "(clearance 0.100)", 1),
                                encoding="utf-8")
            with self.assertRaisesRegex(ValueError, uuid):
                validate()
            stripped.write_text(text, encoding="utf-8")
            for ext in (".kicad_pro", ".kicad_dru"):
                rule = stripped.with_suffix(ext)
                rule.write_text("untrusted")
                with self.assertRaisesRegex(ValueError, ext):
                    validate()
                rule.unlink()
            with self.assertRaisesRegex(ValueError, ".kicad_dru"):
                rule_inputs(stripped, {".kicad_pro": None, ".kicad_dru": "expected-present"})

    def test_incomplete_artifacts_publish_failing_json_and_summary(self):
        script = Path(__file__).with_name("replay_hosted.py")
        with TemporaryDirectory() as temp:
            td = Path(temp)
            for side in ("alias", "candidate", "integrated"):
                directory = td / ("pr100-conditional-land-" + side)
                directory.mkdir()
                receipt = {"workflow-run": RUN, "workflow-commit": WORKFLOW, "scorer-commit": PR100,
                           "tested-tree": TREES[side], "checkout": MAIN if side == "alias" else PR100}
                if side != "candidate":
                    receipt["integrated-source"] = PR98
                if side == "candidate":
                    receipt["tested-tree"] = "wrong"
                for field, value in receipt.items():
                    (directory / (field + ".txt")).write_text(value)
            board = td / "pr100-conditional-land-alias" / "ulx3s"
            board.mkdir()
            for stub in ("result.json", "round-trip.json", "ulx3s.route.json", "ulx3s.dsn", "ulx3s.ses",
                         "ulx3s.kicad_pcb", "ulx3s.unrouted.drc.json", "ulx3s.routed.kicad_pcb",
                         "ulx3s.routed.drc.json", "reimport-1.kicad_pcb", "reimport-1.drc.json", "reimport-2.kicad_pcb"):
                (board / stub).touch()
            output = td / "published" / "result.json"
            # Run replay_hosted.main() in a subprocess with pcbnew.Version pinned to the archived
            # Nov-23 capture version (10.0.8) so this test still exercises incomplete-artifact
            # publication when CI runs a newer KiCad 10.0.x patch release.
            runner = (
                "import sys; from unittest.mock import patch; "
                "sys.path.insert(0, sys.argv[1]); "
                "import replay_hosted; "
                "sys.argv = sys.argv[2:]; "
                "p = patch('replay_hosted.pcbnew.Version', return_value='10.0.8'); "
                "p.start(); "
                "raise SystemExit(replay_hosted.main())"
            )
            run = subprocess.run([sys.executable, "-c", runner, str(script.parent), str(script), str(td), str(output)],
                                 capture_output=True, text=True)
            self.assertEqual(run.returncode, 1)
            result = json.loads(output.read_text())
            self.assertEqual(result["status"], "incomplete_evidence")
            for arm, board_name, filename in (("main", None, "pr100-conditional-land-main"),
                                              ("candidate", None, "tested-tree.txt"),
                                              ("alias", "ulx3s", "reimport-2.drc.json")):
                self.assertTrue(any(e["arm"] == arm and e["board"] == board_name and e["file"].endswith(filename)
                                    for e in result["evidence_errors"]))
                self.assertIn(filename, run.stdout)
            self.assertEqual(run.stdout, output.with_name("summary.txt").read_text())
            self.assertEqual(result["contrasts"]["main_to_candidate"]["esp_prog"]["unavailable_arms"],
                             ["main", "candidate"])

    def test_bad_fourth_archive_keeps_six_valid_board_rows(self):
        saved = json.loads(gzip.decompress(Path(__file__).with_name("hosted-45246251063.json.gz").read_bytes()))
        with TemporaryDirectory() as temp:
            root = Path(temp)
            for side, arm in saved["arms"].items():
                folder = root / ("pr100-conditional-land-" + side)
                folder.mkdir()
                files = {}
                for key, value in arm["receipt"].items():
                    file = folder / (key + ".txt")
                    file.write_bytes(value.encode())
                    files[file.name] = hashlib.sha256(file.read_bytes()).hexdigest()
                manifest = dict(arm["github_archive"], run=RUN, commit=WORKFLOW, name=folder.name, files=files)
                folder.with_suffix(".json").write_text(json.dumps(manifest))
            path = root / "pr100-conditional-land-integrated.json"
            original = json.loads(path.read_text())

            # Use the real admitted rows so valid contrasts are computed normally.
            def saved_board(folder, side, name, archive):
                return saved["arms"][side]["boards"][name]

            with patch("replay_hosted.pcbnew.Version", return_value="10.0.8"), \
                    patch("replay_hosted.replay_board", side_effect=saved_board):
                valid = adjudicate(root, PR100, verified_archives=True)
                self.assertFalse(valid["evidence_errors"])
                for key, replacement in (("digest", None), ("id", None), ("digest", "malformed"),
                                         ("digest", "sha256:" + "0" * 64), ("id", original["id"] + 1)):
                    with self.subTest(key=key, replacement=replacement):
                        damaged = dict(original)
                        if key == "digest" and replacement is None:
                            del damaged[key]
                        else:
                            damaged[key] = replacement
                        path.write_text(json.dumps(damaged))
                        result = adjudicate(root, PR100, verified_archives=True)
                        error, = result["evidence_errors"]
                        self.assertEqual((error["arm"], Path(error["file"])), ("integrated", path))
                        self.assertEqual(set(result["arms"]), {"main", "alias", "candidate"})
                        for side, arm in result["arms"].items():
                            self.assertEqual(arm["boards"], saved["arms"][side]["boards"])
                        self.assertEqual(result["contrasts"]["main_to_candidate"], valid["contrasts"]["main_to_candidate"])
                        for board in ("esp_prog", "ulx3s"):
                            self.assertEqual(result["contrasts"]["alias_to_integrated"][board],
                                             {"unavailable_arms": ["integrated"]})

    def test_downloaded_archive_is_bound_to_the_original_run_and_digest(self):
        blob = BytesIO()
        with ZipFile(blob, "w") as archive:
            archive.writestr("main.txt", b"receipt")
        body = blob.getvalue()
        digest = hashlib.sha256(body).hexdigest()
        meta = dict(id=42, name="pr100-conditional-land-main", expired=False, digest="sha256:" + digest,
                    workflow_run={"id": int(RUN), "head_sha": WORKFLOW})
        with TemporaryDirectory() as td:
            self.assertEqual(unpack(Path(td), "main", meta, body)["files"]["main.txt"],
                             hashlib.sha256(b"receipt").hexdigest())
            for invalid in (dict(meta, expired=True), dict(meta, digest=digest),
                            dict(meta, name="pr100-conditional-land-candidate"),
                            dict(meta, workflow_run={"id": 1, "head_sha": WORKFLOW})):
                with self.assertRaises(ValueError):
                    unpack(Path(td), "main", invalid, body)

    def test_missing_extracted_rule_cannot_hide_an_unexpected_archived_rule(self):
        with TemporaryDirectory() as td:
            folder = Path(td)
            out = folder / "esp_prog"
            out.mkdir()
            files = {}
            for filename in ("result.json", "round-trip.json", "esp_prog.route.json", "esp_prog.dsn",
                             "esp_prog.ses", "esp_prog.kicad_pcb", "esp_prog.unrouted.drc.json",
                             "esp_prog.routed.kicad_pcb", "esp_prog.routed.drc.json"):
                (out / filename).touch()
                files["esp_prog/" + filename] = hashlib.sha256(b"").hexdigest()
            files["esp_prog/esp_prog.routed.kicad_dru"] = hashlib.sha256(b"untrusted").hexdigest()
            with self.assertRaisesRegex(ValueError, "esp_prog.routed.kicad_dru"):
                replay_board(folder, "main", "esp_prog", {"files": files})

    def test_retrieval_failure_publishes_even_before_native_setup(self):
        with TemporaryDirectory() as temp:
            td = Path(temp)
            (td / "retrieval.log").write_text("HTTP 403 retrieving original four-arm artifacts")
            output = td / "absent" / "result.json"
            run = subprocess.run([sys.executable, str(Path(__file__).with_name("replay_status.py")), str(output),
                                  "--source-run", RUN, "--scorer", PR100, "--logs", str(td),
                                  "--step", "retrieval", "failure"], capture_output=True, text=True)
            self.assertEqual(run.returncode, 1)
            doc = json.loads(output.read_text())
            self.assertEqual(doc["status"], "incomplete_evidence")
            self.assertEqual(doc["evidence_errors"][-1]["stage"], "retrieval")
            self.assertIn("HTTP 403", run.stdout)
            self.assertIn("HTTP 403", output.with_name("summary.txt").read_text())

    def test_mask_group_pairs_net_and_aperture_but_keeps_full_track_shape(self):
        mask = dict(uuid="aperture", description="Polygon of RP3 on B.Mask", pos=dict(x=3, y=4))
        track = dict(uuid="track-1", description="Track [+3V3] on B.Cu, length 1.0000 mm")
        report = dict(type="solder_mask_bridge", description="Bridge", items=[mask, track])
        shape = ["PCB_TRACK", "+3V3", "B.Cu", 200000, [[0, 0], [1000000, 0]]]
        left, _ = report_views([report], {"track-1": shape})
        track["uuid"] = "track-2"
        right, _ = report_views([report], {"track-2": shape})
        self.assertEqual(left, right)
        shape[-1][1][0] += 1
        moved, _ = report_views([report], {"track-2": shape})
        self.assertNotEqual(left["physical"], moved["physical"])
        self.assertEqual(left["aperture_net"], moved["aperture_net"])
        track["description"] = track["description"].replace("+3V3", "+1V1")
        shape[1] = "+1V1"
        changed, _ = report_views([report], {"track-2": shape})
        self.assertNotEqual(left["aperture_net"], changed["aperture_net"])
        with self.assertRaisesRegex(ValueError, "missing"):
            report_views([report], {})

    def test_graphic_overlap_uses_native_copper_layers_and_shapes_without_drc_labels(self):
        board = p.BOARD()
        for index, uuid in enumerate(sorted(ULX3S_GRAPHICS)):
            fp = p.FOOTPRINT(board)
            board.Add(fp)
            rectangle = p.PCB_SHAPE(fp)
            rectangle.SetUuid(p.KIID(uuid))
            rectangle.SetShape(p.SHAPE_T_RECT)
            rectangle.SetFilled(True)
            rectangle.SetLayer(p.B_Cu)
            rectangle.SetStart(p.VECTOR2I(index * 10000000, 0))
            rectangle.SetEnd(p.VECTOR2I(index * 10000000 + 2000000, 2000000))
            fp.Add(rectangle)
        track = p.PCB_TRACK(board)
        track.SetWidth(200000)
        track.SetStart(p.VECTOR2I(-1000000, 1000000))
        track.SetEnd(p.VECTOR2I(3000000, 1000000))
        track.SetLayer(p.F_Cu)
        board.Add(track)
        self.assertFalse(graphic_contacts(board, copper(board)))
        track.SetLayer(p.B_Cu)
        found = graphic_contacts(board, copper(board))
        self.assertEqual(sum(found.values()), 1)
        self.assertEqual(json.loads(next(iter(found)))[0], sorted(ULX3S_GRAPHICS)[0])
        track.Move(p.VECTOR2I(0, 5000000))
        self.assertFalse(graphic_contacts(board, copper(board)))


if __name__ == "__main__":
    unittest.main()
