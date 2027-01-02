# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 225 selection, live harness contract and checked-in evidence. No KiCad needed."""

import contextlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import select_v03_defaults as study  # noqa: E402

RECORD = ROOT / "bench/sweeps/2026-12-30_item225-v03-defaults-ablation-ub2/results.json"
DIGEST = "a" * 64


def rows(gain=0, loss=0, drc=0):
    def board(routed, errors):
        return {"connections": 100, "routed": routed, "vias": 3, "expansions": 42,
                "recovery_expansions": 0, "total_expansions": 42, "new_drc": errors, "ses_sha256": DIGEST}
    return {"a": board(50 + gain, 0), "b": board(25 - loss, drc)}


def replay(keys):
    return {"a": DIGEST, "b": DIGEST}


class SelectionTests(unittest.TestCase):
    def test_singleton_loss_or_drc_excludes_option_even_with_large_gain(self):
        data = {"C": rows(25, loss=1), "R": rows(25, drc=1)}
        result = study.select(lambda ks: data.get("".join(ks), rows()), replay)
        self.assertEqual(result["eligible"], ["T", "P"])
        self.assertEqual(result["arms"]["C"]["losses"], ["b"])
        self.assertEqual(result["arms"]["R"]["totals"]["new_drc"], 1)
        self.assertEqual(result["winner"], "TP")
        self.assertEqual(result["leave_one_out"], {"T": "P", "P": "T"})

    def test_size_precedes_gain_and_kill_threshold_is_inclusive(self):
        for gain, verdict in [(9, "KEEP_CURRENT_DEFAULTS"), (10, "CANDIDATE_READY_FOR_SEALED_CHECK")]:
            with self.subTest(gain=gain):
                measure = mock.Mock(side_effect=lambda ks: rows(gain if len(ks) == 4 else 20 if ks else 0))
                verify = mock.Mock(side_effect=replay)
                result = study.select(measure, verify)
                self.assertEqual(result["winner"], "CRTP")
                self.assertEqual(measure.call_count, 10)
                verify.assert_called_once_with(tuple("CRTP"))
                self.assertEqual(result["net_clean_connections"], gain)
                self.assertEqual(result["verdict"], verdict)
                self.assertFalse(result["sealed_opened"])

    def test_omit_one_fails_per_board_then_break_ties_in_option_order(self):
        data = {"CRTP": rows(40, drc=1), "RTP": rows(30, loss=1),
                "CTP": rows(11), "CRP": rows(12), "CRT": rows(12)}
        result = study.select(lambda ks: data.get("".join(ks), rows()), replay)
        self.assertEqual(result["leave_one_out"], {"C": "RTP", "R": "CTP", "T": "CRP", "P": "CRT"})
        self.assertEqual(result["winner"], "CRT")
        self.assertEqual(result["net_clean_connections"], 12)

    def test_fall_back_to_pairs_then_to_empty_set(self):
        def measure(keys):
            return rows(11 if keys == ("R", "P") else 0, loss=int(len(keys) > 2))

        result = study.select(measure, replay)
        self.assertEqual(len(result["arms"]), 16)
        self.assertEqual(result["winner"], "RP")
        empty = study.select(lambda ks: rows(drc=int(bool(ks))), replay)
        self.assertEqual(empty["winner"], "default")
        self.assertEqual(empty["leave_one_out"], {})
        self.assertEqual(empty["verdict"], "KEEP_CURRENT_DEFAULTS")

    def test_refuse_bad_baseline_measurements_and_replays(self):
        with self.assertRaisesRegex(ValueError, "default"):
            study.select(lambda ks: rows(drc=1), replay)
        with self.assertRaisesRegex(ValueError, "incomplete board"):
            study.summarize({"a": rows()["a"]}, rows())
        for field, value in (("connections", 101), ("routed", 120), ("new_drc", False),
                             ("vias", -1), ("expansions", None), ("total_expansions", 41),
                             ("ses_sha256", "bad")):
            bad = rows()
            bad["a"][field] = value
            with self.subTest(field=field), self.assertRaisesRegex(ValueError, "invalid"):
                study.summarize(bad, rows())
        for bad, message in [({"a": DIGEST}, "incomplete"), ({"a": DIGEST, "b": "b" * 64}, "1t != Nt")]:
            with self.assertRaisesRegex(ValueError, message):
                study.select(lambda ks: rows(), lambda ks: bad)


class HarnessTests(unittest.TestCase):
    def test_include_separate_recovery_work_once(self):
        report = {"expansions": 700, "conflict_repair": {"expansions": 50},
                  "clear_path_recovery": {"expansions": 80}}
        self.assertEqual(study.work_counts(report), {"expansions": 700, "recovery_expansions": 80,
                                                     "total_expansions": 780})

    def test_version_and_option_checks(self):
        good = ["10.0.9\n", f"commit: {study.BASE}\n", "--threads --pass-rollback " + " ".join(study.OPTIONS.values())]
        pcbnew = mock.Mock()
        pcbnew.GetBuildVersion.return_value = "10.0.9-ubuntu"
        with (mock.patch.dict(sys.modules, pcbnew=pcbnew), mock.patch.object(study.kr, "use_no_swig", return_value=False),
              mock.patch.object(study.subprocess, "check_output") as command):
            command.side_effect = good
            study.check_tools("router")
            for index, wrong in enumerate(["10.0.8", "commit: other", "--no-pass-rollback"]):
                command.side_effect = good[:index] + [wrong]
                with self.assertRaises(ValueError):
                    study.check_tools("router")

    def test_require_both_suites_and_live_drc(self):
        with mock.patch.object(study.bench, "demo_boards", return_value=study.bench.DEMOS):
            self.assertEqual(len(study.public_boards()), 29)
        with mock.patch.object(study.bench, "demo_boards", return_value=[]), self.assertRaises(ValueError):
            study.public_boards()
        with mock.patch.object(study.kr, "drc", return_value={}), self.assertRaises(ValueError):
            study.drc("board")
        with self.assertRaises(ValueError):
            study.study("router", None, 1)

    def test_cli_routes_then_scores_and_replays_only_winner(self):
        calls = []

        def route(router, dsn, work, tag, threads, flags):
            (Path(work) / tag).mkdir()
            calls.append((threads, flags))
            return {"sha256": DIGEST, "report": {"connections_routed": 40, "expansions": 77,
                                                 "searches": 1, "stopped_early": False}}

        with (tempfile.TemporaryDirectory() as folder, contextlib.redirect_stdout(io.StringIO()),
              mock.patch.object(study, "check_tools"), mock.patch.object(study, "public_boards", return_value=["a"]),
              mock.patch.object(study.kr, "prepare", return_value=("stripped", "input.dsn")),
              mock.patch.object(study.kr, "canonical_dsn_sha256", return_value=DIGEST),
              mock.patch.object(study.kr, "project_rules", return_value=["--edge-clearance-um", "1"]),
              mock.patch.object(study.kr, "import_ses") as imported,
              mock.patch.object(study.kr, "scored", return_value=({"connections": 50, "routed": 39}, {})),
              mock.patch.object(study.kr, "copper_stats", return_value={"vias": 2}),
              mock.patch.object(study.kr, "drc", return_value={
                  "kicad_version": "10.0.9",
                  "violations": 1,
                  "signatures": ["existing"],
                  "physical_report": {
                      "kicad_version": "10.0.9",
                      "coordinate_units": "mm",
                      "included_severities": ["error", "warning"],
                      "violations": [{
                          "type": "clearance",
                          "severity": "error",
                          "items": [{"description": "Pad 1 [A]", "uuid": "u1", "pos": {"x": 1.0, "y": 1.0}}],
                      }],
                      "unconnected_items": [],
                  },
              }) as checked,
              mock.patch.object(study.determinism, "route_once", side_effect=route) as run):
            output = Path(folder) / "result.json"
            args = ["--router", "router", "--output", str(output), "--work", folder + "/run", "--threads", "4"]
            study.main(args)
            result = json.loads(output.read_text(encoding="utf-8"))
            self.assertEqual(result["arms"]["default"]["totals"]["routed"], 39)
            self.assertEqual(result["arms"]["CRTP"]["totals"]["new_drc"], 0)
            self.assertEqual(imported.call_count, 10)
            self.assertEqual(checked.call_count, 11)
            self.assertEqual([t for t, _ in calls], [4] * 10 + [1])
            for _, flags in calls:
                self.assertEqual(flags[:3], ["--edge-clearance-um", "1", "--pass-rollback"])
            self.assertEqual(calls[-1][1], calls[5][1])
            run.side_effect = lambda *a: {"error": "failed"}
            with self.assertRaisesRegex(ValueError, "failed"):
                study.study("router", Path(folder) / "failed", 4)


class CommittedRecordTests(unittest.TestCase):
    def test_public_matrix_and_verdict(self):
        record = json.loads(RECORD.read_text(encoding="utf-8"))
        self.assertEqual(record["label"], study.LABEL)
        self.assertEqual(record["commit"], study.BASE)
        self.assertEqual(record["kicad"], "10.0.9")
        self.assertEqual(record["options"], study.OPTIONS)
        self.assertEqual(record["threads"], 12)
        self.assertEqual(record["winner"], "CRTP")
        self.assertEqual(record["verdict"], "CANDIDATE_READY_FOR_SEALED_CHECK")
        self.assertEqual(record["net_clean_connections"], 27)
        gains = {"default": 0, "C": 2, "R": 25, "T": 0, "P": 0, "CRTP": 27,
                 "RTP": 25, "CTP": 2, "CRP": 27, "CRT": 27}
        self.assertEqual({k: a["gain"] for k, a in record["arms"].items()}, gains)
        self.assertEqual(record["arms"]["default"]["totals"]["routed"], 6729)
        names = {Path(d).name for d in study.bench.DEMOS}
        names.update(p.stem for p in (ROOT / "bench/corpus/krt").glob("*.kicad_pcb"))
        self.assertEqual(len(names), 29)
        self.assertEqual(set(record["inputs"]), names)
        for details in record["inputs"].values():
            self.assertRegex(details["dsn_sha256"], r"^[a-f0-9]{64}$")
        self.assertEqual(set(record["determinism"]), names)
        for arm in record["arms"].values():
            self.assertEqual(set(arm["boards"]), names)
            self.assertEqual(arm["totals"]["connections"], 7523)
            self.assertEqual(arm["flags"][0], "--pass-rollback")
            self.assertEqual(arm["totals"]["new_drc"], 0)
            self.assertFalse(arm["losses"])
        winner = record["arms"][record["winner"]]
        self.assertEqual(winner["totals"]["vias"], 3161)
        self.assertEqual(winner["totals"]["total_expansions"], 5025886754)
        self.assertEqual(sum(r["delta"]["routed"] > 0 for r in winner["boards"].values()), 10)
        for name, pair in record["determinism"].items():
            self.assertEqual(pair["sha256_1t"], pair["sha256_nt"])
            self.assertEqual(pair["sha256_nt"], winner["boards"][name]["ses_sha256"])

        def measure(keys):
            boards = record["arms"]["".join(keys) or "default"]["boards"]
            return {name: {k: v for k, v in row.items() if k != "delta"} for name, row in boards.items()}

        rebuilt = study.select(measure, lambda ks: {n: r["sha256_1t"] for n, r in record["determinism"].items()})
        for key, value in rebuilt.items():
            self.assertEqual(record[key], value, key)
        self.assertIs(record["sealed_opened"], False)
        self.assertEqual(record["min_gain"], 10)


if __name__ == "__main__":
    unittest.main()
