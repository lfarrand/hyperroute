# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline checks for the Item 283 M1 Max replay and the pinned StudyPC comparison."""
import hashlib
import json
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import bench_repeat  # noqa: E402
import check_local_paths  # noqa: E402

RECORD = ROOT / "bench/sweeps/2026-12-30_item283-m1max-29board-repeat/results.json"
FIELDS = ("connections", "routed", "router_routed", "expansions", "new_violations", "session_sha256")


def net_digest(nets):
    encoded = json.dumps(nets, sort_keys=True, separators=(",", ":")).encode()
    return hashlib.sha256(encoded).hexdigest()


class M1MaxRepeatRecord(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.record = json.loads(RECORD.read_text(encoding="utf-8"))
        cls.rows = cls.record["routers"]["hyperroute"]

    def test_portable_kicad_record(self):
        raw = RECORD.read_bytes()
        self.assertNotIn(b"/" + b"Users/", raw)
        self.assertEqual(check_local_paths.matches(raw), [])
        self.assertEqual(self.record["commit"], "2829a362f608ff4308aba81e9cd347aa33ee9af8")
        self.assertEqual(self.record["platform"], "darwin-arm64")
        self.assertFalse(self.record["speed_claim"])
        self.assertIn("-ffp-contract=off", self.record["flags"])
        for key in ("kicad", "kicad_cli", "pcbnew"):
            self.assertEqual(self.record[key], "10.0.9")
        self.assertEqual(self.record["KR_NO_SWIG"], 0)
        self.assertEqual(len(self.rows), 29)
        self.assertEqual(len({row["board"] for row in self.rows}), 29)
        summary = self.record["summary"]
        for key in ("inputs", "nets"):
            self.assertEqual(summary[key], sum(len(row[key]) for row in self.rows))
        for key in ("routed", "connections", "new_violations"):
            self.assertEqual(summary[key], sum(row[key] for row in self.rows))
        self.assertEqual(summary["boards"], 29)
        self.assertEqual(summary["byte_identical_sessions"], 29)
        self.assertEqual(summary["studypc_matches"], {**dict.fromkeys(FIELDS, 29), "expansions": 26,
                                                       "nets_sha256": 29})

    def test_strict_replay(self):
        self.assertEqual(self.record["repeat"], {"ok": True, "mode": "strict", "exit_code": 0})
        for row in self.rows:
            with self.subTest(board=row["board"]):
                self.assertEqual(bench_repeat.validate_row_schema(row), [])
                self.assertEqual(row["new_violations"], 0)
                self.assertEqual(row["kicad_version"], "10.0.9")
                self.assertEqual(row["dsn_host_version"], "10.0.9")
                repeat = row["repeat"]
                self.assertIs(repeat["ok"], True)
                self.assertIs(repeat["byte_identical"], True)
                for key in FIELDS + ("inputs", "kicad_version", "dsn_host_version"):
                    self.assertEqual(repeat[key], row[key], key)
                nets = row["nets"]
                self.assertEqual(list(nets), sorted(nets))
                self.assertEqual(repeat["net_diffs"], {})
                self.assertEqual(repeat["nets_sha256"], net_digest(nets))
                for key in ("connections", "routed"):
                    self.assertEqual(sum(net[key] for net in nets.values()), row[key])

    def test_studypc_inputs_and_outputs(self):
        later = ROOT / "bench/sweeps/2026-12-28_item553-conflict-replay/results.json"
        reference = {r["board"]: r["off"] for r in json.loads(later.read_text(encoding="utf-8"))}
        outlines = {"pic_programmer": 1, "StickHub": 2, "orangecrab_ext_pll": 24,
                    "rp2350_fpga_eensy_prePlane": 4, "tigard": 4}
        for series, prefix, count in (("pc", "0038_", 8), ("krt-boards", "0032_", 21)):
            meta = self.record["studypc"][series]
            path = ROOT / meta["record"]
            self.assertEqual(path.parent, ROOT / "bench/history" / series)
            self.assertTrue(path.name.startswith(prefix))
            pc = json.loads(path.read_text(encoding="utf-8"))
            self.assertEqual(meta["commit"], pc["commit"])
            self.assertEqual(meta["exit_code"], 1)
            self.assertFalse(meta["ok"])
            expected = {row["board"]: row for row in pc["routers"]["hyperroute"]}
            actual = {row["board"]: row for row in self.rows if row["studypc"]["series"] == series}
            self.assertEqual(len(actual), count)
            self.assertEqual(actual.keys(), expected.keys())
            for board, row in actual.items():
                with self.subTest(board=board):
                    ref, compared = expected[board], row["studypc"]
                    self.assertEqual(row["command"], ref["command"][:-1] + ["8"])
                    dsn = "{outdir}/" + board + ".dsn"
                    self.assertEqual(row["inputs"], {**ref["inputs"], dsn: row["inputs"][dsn]})
                    self.assertNotEqual(row["inputs"][dsn], ref["inputs"][dsn])
                    self.assertEqual(compared["dsn_sha256"], ref["inputs"][dsn])
                    self.assertEqual(compared.get("added_outline_constants", 0), outlines.get(board, 0))
                    self.assertEqual(compared["mac_dsn_with_studypc_version_sha256"] == ref["inputs"][dsn],
                                     board not in outlines)
                    self.assertEqual(compared["strict_failures"], [
                        f"{board}: exported DSN hash mismatch for {dsn} "
                        f"(expected {ref['inputs'][dsn]}, got {row['inputs'][dsn]})"
                    ])
                    for key in FIELDS:
                        self.assertEqual(compared[key], ref[key], key)
                        if key != "expansions":
                            self.assertEqual(row[key], ref[key], key)
                    self.assertEqual(row["expansions"], reference[board]["expansions"])
                    self.assertEqual(row["session_sha256"], reference[board]["sha256"])
                    self.assertEqual(compared["nets_sha256"], net_digest(ref["nets"]))
                    self.assertEqual(row["nets"], ref["nets"])

    def test_one_byte_rejected_before_routing(self):
        board = "ecc83-pp"
        row = next(r for r in self.rows if r["board"] == board)
        key = row["command"][3]
        original = row["inputs"][key]
        for kind in ("record", "source"):
            with self.subTest(kind=kind):
                proof = self.record["tamper"][kind]
                self.assertEqual(proof["board"], board)
                self.assertEqual(proof["input"], key)
                self.assertEqual(proof["changed_bytes"], 1)
                self.assertEqual(proof["before"] ^ proof["after"], 1)
                self.assertEqual(proof["exit_code"], 1)
                self.assertIs(proof["ok"], False)
                self.assertIs(proof["session_written"], False)
                expected, actual = proof["expected"], proof["actual"]
                self.assertNotEqual(expected, actual)
                if kind == "record":
                    self.assertEqual(actual, original)
                    self.assertEqual(expected, "1" + original[1:])
                else:
                    self.assertEqual(expected, original)
                self.assertEqual(proof["failure"],
                                 f"{board}: input hash mismatch for {key} (expected {expected}, got {actual})")


if __name__ == "__main__":
    unittest.main()
