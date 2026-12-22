"""Offline regressions for the pinned capture reader. No router or KiCad installation needed."""
import copy
import json
from pathlib import Path
import tempfile
import unittest

import check_capture as audit
from check_reserve import former_clear_pads


def unit(net, state, used, spent=0, pass_number=3):
    return {"net": net, "pass": pass_number, "state": state, "used_before": used, "spent": spent, "inner_denials": 0}


def phase(name, before, after, units, expansions):
    return dict(phase=name, expansions=expansions, coarse_expansions=0, searches=len(units),
                budget=dict(limit=65_000_000, used_before=before, used_after=after, units=units))


class BudgetLedger(unittest.TestCase):
    def setUp(self):
        limit = 65_000_000
        self.report = dict(notes=["rip-up repair stopped at its work budget"], phases=[
            phase("second chance", 0, 10, [unit("GND", "admitted", 0, 10)], 42),
            phase("repair", 10, limit + 1, [unit("A", "admitted", 10, limit - 9, 0),
                                           unit("B", "unvisited", limit + 1, pass_number=0)], limit - 9),
            phase("cleanup second chance", limit + 1, limit + 1, [unit("GND", "denied", limit + 1)], 0),
        ])

    def test_large_pre_endgame_work_and_round_cutoff(self):
        phases = self.report["phases"]
        phases.insert(0, dict(phase="negotiate 1", expansions=800_000_000, coarse_expansions=0))
        self.assertEqual(audit.initial_limit(phases), 80_000_000)
        with self.assertRaisesRegex(ValueError, "opening balance"):
            audit.ledger(self.report)
        phases[0]["coarse_expansions"] = 30_000_000
        with self.assertRaisesRegex(ValueError, "independently resolved"):
            audit.ledger(self.report)
        phases.pop(0)
        phases[1]["budget"]["units"].append(unit("C", "denied", 65_000_001, pass_number=0))
        with self.assertRaisesRegex(ValueError, "after the round stopped"):
            audit.ledger(self.report)
        phases[1]["budget"]["units"][-1]["pass"] = 1
        audit.ledger(self.report)

    def test_shared_charge_and_unentered_work(self):
        summary, by_net = audit.ledger(self.report)
        self.assertEqual(summary["second chance"]["charged"], 10)
        self.assertEqual(summary["repair"]["available"], 64_999_990)
        self.assertEqual(summary["repair"]["requests"], 1)
        self.assertEqual(summary["repair"]["unvisited"], 1)
        self.assertEqual(summary["repair"]["overrun"], 1)
        self.assertEqual(summary["cleanup second chance"]["denials"], 1)
        self.assertEqual(summary["cleanup second chance"]["grants"], 0)
        self.assertEqual(by_net["GND"]["cleanup second chance"][0]["spent"], 0)

    def test_reject_missing_phase_or_unfunded_admission(self):
        for change in ("missing", "duplicate", "admitted", "charge", "balance"):
            with self.subTest(change=change):
                report = copy.deepcopy(self.report)
                last = report["phases"][-1]["budget"]
                if change == "missing":
                    report["phases"].pop()
                elif change == "duplicate":
                    report["phases"].append(report["phases"][-1])
                elif change == "admitted":
                    last["units"][0]["state"] = "admitted"
                elif change == "charge":
                    last["units"][0]["spent"] = 1
                else:
                    last["used_before"] -= 1
                with self.assertRaises(ValueError):
                    audit.ledger(report)

    def test_empty_traces_cannot_explain_saved_video_exhaustion(self):
        sweeps = Path(__file__).resolve().parents[1]
        saved = sweeps / "2026-11-22_completeness-gaps" / "runs" / "default_video.route.json"
        report = json.loads(saved.read_text(encoding="utf-8"))
        for p in report["phases"]:
            if p["phase"] in audit.PHASES:
                p["budget"] = dict(limit=65_000_000, used_before=0, used_after=0, units=[])
        with self.assertRaisesRegex(ValueError, "repair.*exhaustion"):
            audit.ledger(report)

    def test_exhausted_repair_must_report_its_note(self):
        self.report["notes"] = []
        with self.assertRaisesRegex(ValueError, "repair.*exhaustion"):
            audit.ledger(self.report)

    def test_inner_denial_requires_an_admitted_exhausting_repair(self):
        self.report["phases"][1]["budget"]["units"][0]["inner_denials"] = 2
        summary, _ = audit.ledger(self.report)
        self.assertEqual(summary["repair"]["inner_denials"], 2)
        report = dict(notes=[], phases=[
            phase("second chance", 0, 0, [], 0),
            phase("repair", 0, 10, [unit("GND", "admitted", 0, 10, 0)], 10),
            phase("cleanup second chance", 10, 10, [], 0),
        ])
        report["phases"][1]["budget"]["units"][0]["inner_denials"] = 1
        with self.assertRaisesRegex(ValueError, "inner denial"):
            audit.ledger(report)

    def test_reserved_balance_does_not_hide_an_overrun_in_the_original_pool(self):
        limit = 65_000_000
        phases = [
            phase("second chance", 0, limit + 1, [unit("A", "admitted", 0, limit + 1)], limit + 1),
            phase("repair", limit + 1, limit + 11, [unit("B", "admitted", limit + 1, 10, 0)], 10),
            phase("cleanup second chance", limit + 11, limit + 11, [], 0),
        ]
        phases[1]["budget"]["limit"] = limit + 1 + 20_000_000
        phases[2]["budget"]["limit"] = limit + 11 + 16_000_000
        report = dict(notes=[], phases=phases)
        with self.assertRaisesRegex(ValueError, "opening balance"):
            audit.ledger(report)
        summary, _ = audit.ledger(report, {"repair": 20_000_000, "cleanup second chance": 16_000_000})
        self.assertEqual(summary["second chance"]["overrun"], 1)
        self.assertEqual(summary["repair"]["available"], 20_000_000)
        self.assertEqual(summary["cleanup second chance"]["available"], 16_000_000)

    def test_exact_limit_and_phase_specific_passes(self):
        limit = 65_000_000
        self.report["phases"] = [
            phase("second chance", 0, limit, [unit("A", "admitted", 0, limit, 2)], limit),
            phase("repair", limit, limit, [unit("GND", "denied", limit, pass_number=0)], 0),
            phase("cleanup second chance", limit, limit, [unit("GND", "denied", limit, pass_number=2)], 0),
        ]
        summary, _ = audit.ledger(self.report)
        self.assertEqual(summary["repair"]["remaining"], 0)
        self.assertEqual(summary["repair"]["overrun"], 0)
        self.report["phases"][0]["budget"]["units"][0]["inner_denials"] = 1
        with self.assertRaisesRegex(ValueError, "inner denial"):
            audit.ledger(self.report)

    def test_phase_specific_unit_fields(self):
        for i, at, key, value in ((2, 0, "state", "unvisited"), (2, 0, "pass", 99),
                                  (0, 0, "pass", 1), (1, 0, "pass", -1), (1, 0, "pass", 3),
                                  (0, 0, "inner_denials", -1), (0, 0, "inner_denials", 1),
                                  (1, 0, "inner_denials", -1), (1, 1, "inner_denials", 1)):
            with self.subTest(phase=i, key=key, value=value):
                report = copy.deepcopy(self.report)
                report["phases"][i]["budget"]["units"][at][key] = value
                with self.assertRaises(ValueError):
                    audit.ledger(report)

    def test_only_unique_endpoint_supports_a_pad_join(self):
        detail = dict(explanations=[dict(net="GND", pad="C115-2")], connections=[
            dict(cause="no-blocker", match="endpoint", explanation=0),
            dict(cause="indeterminate", match="ambiguous", candidates=[0]),
            dict(cause="off-board", match="off-board endpoint"),
        ], additional_on_board_connections=[dict(net="GND", cause="indeterminate")])
        self.assertEqual(audit.matched_pads(detail), [("GND", "C115-2")])


class ReserveAttribution(unittest.TestCase):
    def test_reclassified_and_unmatched_pads_keep_the_net_deficit(self):
        pads = [dict(net="N", pad=pad) for pad in ("A-1", "B-1", "C-1")]
        base, trial = [dict(router={"unrouted_details": [dict(net="N", missing=n)]}) for n in (3, 2)]
        gaps = dict(connections=[dict(match="endpoint", cause="reverse-only", explanation=0)],
                    explanations=pads[:2])
        results = former_clear_pads(pads, base, trial, gaps)
        self.assertEqual([r["observed"] for r in results], ["reverse-only", "open explanation without endpoint match",
                                                           "absent from open explanations"])
        self.assertEqual([(r["main_net_missing"], r["trial_net_missing"]) for r in results], [(3, 2)] * 3)


class CaptureCompletion(unittest.TestCase):
    def test_reject_scored_failed_runs_on_either_side(self):
        with tempfile.TemporaryDirectory() as temp:
            folders = [Path(temp) / side for side in ("control", "profile")]
            names = [Path(b).name for b in audit.DEMOS]
            for folder, head in zip(folders, audit.HEADS):
                capture = folder / "capture"
                capture.mkdir(parents=True)
                (folder / "router-head.txt").write_text(head)
                (folder / "classifier-head.txt").write_text(audit.CLASSIFIER)
                rows = []
                for name in names:
                    rows.append(dict(board=name, score={"routed": 1, "connections": 1, "unconnected": 0}, new_violations=[],
                                     router_exit=2, timed_out=False))
                    phases = [phase(p, 0, 0, [], 0) for p in audit.PHASES]
                    if folder == folders[0]:
                        for p in phases:
                            del p["budget"]
                    report = dict(stopped_early=False, connections=2, connections_routed=1, searches=0,
                                  expansions=0, unrouted_details=[], phases=phases, notes=[])
                    (capture / (name + ".route.json")).write_text(json.dumps(report))
                    (capture / (name + ".dsn")).write_bytes(b"header\nbody")
                    (capture / (name + ".ses")).write_bytes(b"session body")
                (folder / "bench.json").write_text(json.dumps(rows))
                gaps = {name: dict(connections=[], explanations=[], counts={}, kicad_all_open=0,
                                   kicad_on_board_open=0, excluded_connections=0) for name in names}
                (folder / "gaps.json").write_text(json.dumps(gaps))
            self.assertEqual(set(audit.compare(*folders)), set(names))
            gap_file = folders[1] / "gaps.json"
            original_gaps = gap_file.read_bytes()
            changed = json.loads(original_gaps)
            changed["video"]["counts"]["no-blocker"] = 1
            gap_file.write_text(json.dumps(changed))
            with self.assertRaisesRegex(ValueError, "classifier counts"):
                audit.compare(*folders)
            gap_file.write_bytes(original_gaps)
            for folder in folders:
                bench = folder / "bench.json"
                original = bench.read_bytes()
                for change in (dict(timed_out=True, router_exit=None), dict(timed_out=True),
                               dict(router_exit=None), dict(router_exit=1), dict(error="scoring failed")):
                    with self.subTest(side=folder.name, change=change):
                        rows = json.loads(original)
                        next(r for r in rows if r["board"] == "video").update(change)
                        bench.write_text(json.dumps(rows))
                        with self.assertRaisesRegex(ValueError, "video.*benchmark"):
                            audit.compare(*folders)
                bench.write_bytes(original)


if __name__ == "__main__":
    unittest.main()
