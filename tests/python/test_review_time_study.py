#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 285. All responses here are synthetic unit-test inputs on temporary boards."""
from contextlib import redirect_stdout
from copy import deepcopy
import hashlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import review_time_study as study  # noqa: E402

PCB = '''# HyperRoute
(kicad_pcb (version 20260206) (generator "designer") (generator_version "10")
 (title_block (title "secret") (comment 1 "machine"))
 (property "author" "secret") (uuid "secret") (footprint "R" (uuid "secret") (path "secret")
 (descr "secret") (property "Origin" "secret") (property "Reference" "R1")
 (model "secret")) (segment (start 0 1) # secret
 (end 2 3) (uuid "secret") (net "S#1")))'''


def invoke(*args):
    out = io.StringIO()
    with redirect_stdout(out):
        study.main(list(map(str, args)))
    return out.getvalue().strip()


class Preparation(unittest.TestCase):
    def test_committed_files(self):
        boards = study.read(study.STUDY / "board_list.json")
        study.validate_boards(boards)
        blank = study.read(study.STUDY / "review_form_template.json")
        self.assertEqual(blank, study.template())
        self.assertEqual(len(blank["boards"]), 6)
        self.assertIsNone(blank["reviewer_id"])
        for row in blank["boards"]:
            self.assertIsNone(row["preference"])
            self.assertEqual([x["label"] for x in row["candidates"]], ["A", "B"])
            for entry in row["candidates"]:
                for name in ("seconds", "edits", "completed_at"):
                    self.assertIsNone(entry[name])
        for change in ({"new_drc": 1}, {"connections": False}, {"demo": "../secret.kicad_pcb"},
                       {"designer_open": 1}, {"hyperroute_open": 1}, {"source_sha256": "bad"},
                       {"demo": boards[1]["demo"]}):
            with self.subTest(change=change), self.assertRaises(ValueError):
                study.validate_boards([{**boards[0], **change}] + boards[1:])
        with self.assertRaises(ValueError):
            study.validate_boards(boards[:-1])

    def test_scrub(self):
        raw = study.scrub(PCB)
        self.assertNotRegex(raw, rb"(?i)hyperroute|designer|machine|generator|secret|author|comment|uuid")
        self.assertIn(b'(property "Reference" "R1")', raw)
        self.assertIn(b'(segment (start 0 1) (end 2 3) (net "S#1"))', raw)
        self.assertEqual(raw, study.scrub(raw.decode()))
        with self.assertRaisesRegex(ValueError, "label"):
            study.scrub(PCB.replace("S#1", "HyperRoute"))
        with self.assertRaises(ValueError):
            study.scrub("(kicad_pcb)")

    def test_normalize(self):
        with tempfile.TemporaryDirectory() as tmp, patch.dict(sys.modules) as modules:
            pcb = modules["pcbnew"] = Mock()
            pcb.GetBuildVersion.return_value = "10.0.9"
            pcb.SaveBoard.side_effect = lambda dest, board: Path(dest).write_text(PCB)
            source = Path(tmp) / "source"
            source.write_text(PCB)
            self.assertEqual(study.normalize(source), PCB)
            pcb.GetBuildVersion.return_value = "9"
            with self.assertRaisesRegex(ValueError, "10.0.9"):
                study.normalize(source)


class Study(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.out = self.root / "study"
        self.folder = self.out / "reviewer"
        self.boards = []
        for ident in study.IDS:
            demo = "samples/" + ident + ".kicad_pcb"
            board = dict(board_id=ident, demo=demo, connections=1, designer_open=0, hyperroute_open=0,
                         new_drc=0, designer_drc=0, hyperroute_drc=0)
            for field, name, raw in (
                    ("source", demo, PCB.encode()),
                    ("project", "samples/" + ident + ".kicad_pro",
                     study.encode({"board": {"design_settings": {}}, "net_settings": {}, "secret": "machine"})),
                    ("session", ident + ".ses", b"secret"),
                    ("routed", ident + ".routed.kicad_pcb", PCB.replace("2 3", "4 5").encode())):
                path = self.root / name
                path.parent.mkdir(exist_ok=True)
                path.write_bytes(raw)
                board[field + "_sha256"] = hashlib.sha256(raw).hexdigest()
            self.boards.append(board)
        (self.root / "board_list.json").write_bytes(study.encode(self.boards))
        (self.root / "review_form_template.json").write_bytes(study.encode(study.template()))
        for mocker in (patch.object(study, "STUDY", self.root),
                       patch.object(study, "normalize", Path.read_text),
                       patch.object(study.secrets, "token_hex", return_value="1" * 64)):
            mocker.start()
            self.addCleanup(mocker.stop)
        self.token = invoke("packet", self.root, self.root, self.out)
        self.key = study.read(self.out / "key.json")

    def test_blind_reproducible_packet(self):
        repeat = self.root / "repeat"
        self.assertEqual(invoke("check", self.out), self.token)
        self.assertEqual(invoke("packet", self.root, self.root, repeat, "--repeat-key", self.out / "key.json"),
                         self.token)
        self.assertEqual(25, len(list(self.folder.iterdir())))
        for path in self.folder.iterdir():
            self.assertNotRegex(path.name, r"(?i)key|designer|hyperroute|secret")
            self.assertNotRegex(path.read_bytes(), rb"(?i)key|designer|hyperroute|secret|machine|generator")
            self.assertEqual(path.read_bytes(), (repeat / "reviewer" / path.name).read_bytes())
        routes = self.key["routes"]
        self.assertEqual(sum(x["A"] == "designer" for x in routes.values()), 3)
        self.assertNotEqual(routes, study.key_for(self.boards, "2" * 64, {})["routes"])
        for ident, pair in routes.items():
            for label, route in pair.items():
                raw = (self.folder / f"{ident}-Candidate {label}.kicad_pcb").read_bytes()
                self.assertIn(b"(end 2 3)" if route == "designer" else b"(end 4 5)", raw)

    def test_damaged_files(self):
        path = self.folder / "P01-Candidate A.kicad_pcb"
        path.write_bytes(b"changed")
        with self.assertRaisesRegex(ValueError, "candidate digest"):
            invoke("check", self.out)
        path.unlink()
        with self.assertRaisesRegex(ValueError, "Unexpected"):
            invoke("check", self.out)
        (self.root / "P01.ses").write_bytes(b"changed")
        with self.assertRaisesRegex(ValueError, "session digest"):
            invoke("packet", self.root, self.root, self.root / "changed")
        with self.assertRaises(FileExistsError):
            invoke("packet", self.root, self.root, self.out)
        with self.assertRaisesRegex(ValueError, "Duplicate JSON"):
            path.write_text('{"field":1, "field":2}')
            study.read(path)

    def test_refuse_mismatched_metadata_or_same_route(self):
        source = self.root / "samples/P01.kicad_pcb"
        for change, message in (("R2", "metadata"), ("R1", "Identical")):
            source.write_bytes(PCB.replace("2 3", "4 5").replace("R1", change).encode())
            board = dict(self.boards[0], source_sha256=hashlib.sha256(source.read_bytes()).hexdigest())
            with self.assertRaisesRegex(ValueError, message):
                study.candidates(board, self.root, self.root)

    def forms(self):
        forms = []
        for i in range(2):
            form = study.read(self.folder / "form.json")
            form["reviewer_id"] = f"TEST{i}"
            for j, row in enumerate(form["boards"]):
                row["preference"] = "tie" if j == 0 else "AB"[i]
                for entry in row["candidates"]:
                    route = self.key["routes"][row["board_id"]][entry["label"]]
                    entry.update(seconds=1 + i + j + 10 * (route == "hyperroute"), edits=[],
                                 completed_at="2020-01-01T00:00:00Z")
                    if route == "hyperroute" and j < 2:
                        entry["edits"].append({"category": "via", "text": "test via"})
                    if j == 0:
                        entry["edits"].append({"category": "width", "text": "test width"})
            forms.append(form)
        return forms

    def test_score_and_receipts(self):
        args = ["score", self.out / "key.json"]
        for form in self.forms():
            path = self.root / form["reviewer_id"]
            path.write_bytes(study.encode(form))
            args.extend([path, invoke("receipt", path)])
        result = json.loads(invoke(*args))
        self.assertEqual(result["n"], 6)
        self.assertIn("n = 6", result["scope"])
        self.assertEqual(result["reviewers"], 2)
        self.assertEqual(len(result["table"]), 12)
        self.assertEqual(result["median_seconds"], {"designer": 4, "hyperroute": 14})
        self.assertEqual(result["preferences"], {"designer": 5, "hyperroute": 5, "tie": 2})
        self.assertEqual(result["proposed_items"],
                         [{"route": "hyperroute", "category": "via", "board_count": 2,
                           "board_ids": ["P01", "P02"]}])
        self.assertEqual(result["table"][0]["hyperroute"]["edits"][0]["text"], "test via")
        path.write_bytes(path.read_bytes().replace(b"test via", b"changed"))
        with self.assertRaisesRegex(ValueError, "file digest"):
            invoke(*args)

    def test_invalid_submissions(self):
        forms = self.forms()
        with self.assertRaisesRegex(ValueError, "Two reviewers"):
            study.score(self.boards, self.key, forms[:1])
        wrong = deepcopy(self.key)
        wrong["routes"]["P01"]["A"] = wrong["routes"]["P01"]["B"]
        with self.assertRaisesRegex(ValueError, "Wrong key"):
            study.score(self.boards, wrong, forms)
        with self.assertRaisesRegex(ValueError, "Wrong key"):
            study.score(self.boards[::-1], self.key, forms)
        with self.assertRaisesRegex(ValueError, "Invalid file list"):
            study.score(self.boards, dict(self.key, files={}), forms)
        for change in ({"preference": "both"}, {"candidates": []}):
            bad = deepcopy(forms)
            bad[0]["boards"][0].update(change)
            with self.assertRaises(ValueError):
                study.score(self.boards, self.key, bad)
        for change in ({"reviewer_id": "test1"}, {"packet_sha256": "0" * 64}, {"boards": []},
                       {"reviewer_id": ""}, {"boards": forms[0]["boards"][::-1]}):
            with self.subTest(change=change), self.assertRaises(ValueError):
                study.score(self.boards, self.key, [{**forms[0], **change}, forms[1]])
        for change in ({"seconds": None}, {"seconds": 0}, {"seconds": True}, {"seconds": float("nan")},
                       {"seconds": float("inf")}, {"completed_at": "2021-02-29T12:00:00Z"},
                       {"completed_at": "missing"}, {"label": "B"}, {"edits": None},
                       {"edits": [{"category": "other", "text": " "}]},
                       {"edits": [{"category": "unknown", "text": "test"}]}):
            bad = deepcopy(forms)
            bad[0]["boards"][0]["candidates"][0].update(change)
            with self.subTest(change=change), self.assertRaises(ValueError):
                study.score(self.boards, self.key, bad)
        del forms[0]["boards"][1]["preference"]
        with self.assertRaisesRegex(ValueError, "Expected fields"):
            study.score(self.boards, self.key, forms)

    def test_archive_without_scores(self):
        archived = json.loads(invoke("archive", "--no-second-reviewer"))
        self.assertEqual(archived["blank_form"], study.template())
        self.assertIn("without a second reviewer", archived["status"])
        self.assertNotIn("median_seconds", archived)
        self.assertNotIn("table", archived)


if __name__ == "__main__":
    unittest.main()
