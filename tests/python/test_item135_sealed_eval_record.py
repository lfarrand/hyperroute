# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the retired Item 135 record offline without loading or routing a board."""

import json
from pathlib import Path
import re
import unittest


RECORD = Path(__file__).resolve().parents[2] / "bench/sealed_eval/2026-12-30_item135-heldout/results.json"


class TestSealedRecord(unittest.TestCase):
    def test_frozen_pairs(self):
        data = json.loads(RECORD.read_text(encoding="utf-8"))
        self.assertEqual(data["schema_version"], 1)
        self.assertEqual(data["proposal_id"], "item135-variant-portfolio-heldout1-2026-12-30")
        self.assertEqual(data["frozen_commit"], "781b00cf1f837f46d9635caf2e2ea65081c12a5d")
        self.assertEqual(data["corpus_status"], "OPENED & RETIRED")
        self.assertEqual(data["kicad_version"], "10.0.9")
        self.assertEqual((data["threads"], data["determinism_threads"]), (12, 1))
        self.assertEqual(data["control_options"], [])
        self.assertEqual(data["candidate_options"], ["--variant-portfolio"])
        self.assertLess(data["utc_started_at"], data["utc_finished_at"])
        digest = re.compile(r"^[0-9a-f]{64}\Z")
        for key in ("router_binary_sha256", "corpus_manifest_sha256"):
            self.assertRegex(data[key], digest)
        rows = data["boards"]
        self.assertEqual(len(rows), 17)
        self.assertEqual(len({row["board"] for row in rows}), 17)
        self.assertEqual(data["overall"]["valid_pairs"], 17)
        for row in rows:
            with self.subTest(board=row["board"]):
                control, candidate, proof = (row[k] for k in ("control", "candidate_12t", "candidate_1t"))
                self.assertTrue(row["valid_pair"])
                self.assertEqual((control["threads"], candidate["threads"], proof["threads"]), (12, 12, 1))
                for run in (control, candidate, proof):
                    self.assertTrue(run["valid"])
                    self.assertEqual(run["new_drc_violations"], 0)
                    self.assertEqual(run["clean_conns"] + run["opens"], row["connections"])
                    self.assertEqual(run["clean_conns"], run["independent_clean_conns"])
                    self.assertRegex(run["session_sha256"], digest)
                self.assertEqual(candidate["session_sha256"], proof["session_sha256"])
                self.assertTrue(row["candidate_bytes_equal"])
                for run in (candidate, proof):
                    self.assertEqual(run["attempt_0"], control["router"])
                    if run["winner_index"] == 0:
                        self.assertEqual(run["session_sha256"], control["session_sha256"])
                self.assertEqual(row["delta"]["clean_conns"], candidate["clean_conns"] - control["clean_conns"])
        gain = sum(row["delta"]["clean_conns"] for row in rows)
        self.assertEqual(data["overall"]["delta"]["clean_conns"], gain)
        self.assertEqual(data["net_gain_positive"], gain > 0)
        no_loss = all(row["delta"]["clean_conns"] >= 0 for row in rows)
        self.assertEqual(data["verdict"], "PASS_KEEP_OPT_IN" if no_loss else "FAIL_REJECT")
