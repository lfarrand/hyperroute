# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline tests for item 300. No test starts a router."""
import contextlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import net_weight_sweep as sweep
from test_demo_placement_178 import _make_board


HASH = "a" * 64
HALF = "half:power_rail"


def attempted():
    return dict(stopped_early=False, connections_not_attempted=0, pins_not_found=[])


def roundtrip():
    drc = dict(kicad_version="10.0.9", signatures=[],
               physical_report=dict(coordinate_units="mm", included_severities=["error", "warning"],
                                    violations=[], unconnected_items=[]))
    return dict(timed_out=False, router_exit=2, router_kind="hyperroute", session_sha256=HASH,
                router=attempted(), off_board=dict(router_agrees=True), score=sweep.rt.score(10, 1, 0),
                refill_baseline=True, refill_routed=True, drc=drc, unrouted_baseline=drc,
                new_violations=[])


def evidence(board, arm, total=10, routed=5):
    return dict(board=board, arm=arm, connections=total, routed=routed, unconnected=total-routed,
                router_exit=2, router=attempted(),
                off_board=0, new_drc=0, movable=1, kicad="10.0.9", refill=True, complete=True,
                movable_legal=True, fixed_findings=[], reference=HASH, prepared=HASH, placed=HASH, repeat=HASH, session=HASH)


def rows(selected=None):
    return [evidence(*job) for job in sweep.jobs(selected)]


class ProtocolTests(unittest.TestCase):
    def test_recorded_selection_excludes_higher_scores_with_drc(self):
        calibration = sweep.stage(sweep.PROTOCOL.parent)
        result = calibration["result"]
        self.assertEqual(result["selected"], "half:ground_rail")
        self.assertEqual(result["new_drc"]["half:ground_rail"], 0)
        self.assertEqual(result["new_drc"]["equal"], 0)
        self.assertGreater(result["new_drc"][HALF], 0)
        scores = result["mean_routed_fraction"]
        self.assertGreater(sweep.Fraction(scores[HALF]), sweep.Fraction(scores["half:ground_rail"]))

    def test_recorded_holdout_cannot_authorize_a_default(self):
        out = sweep.PROTOCOL.parent
        calibration = sweep.stage(out)
        check = json.loads((out / "check.json").read_bytes())
        self.assertEqual(check["calibration"], sweep.digest(out / "calibration.json"))
        self.assertEqual(check["binary"], calibration["binary"])
        sweep.validate(check["rows"], calibration["result"]["selected"], partial=True)
        self.assertNotIn("result", check)
        with self.assertRaisesRegex(ValueError, "Incomplete"):
            sweep.stage(out, calibration=calibration)
        mixer = {r["arm"]: r for r in check["rows"] if r["board"] == sweep.PLAN["check"][1]}
        self.assertGreater(mixer["equal"]["new_drc"], 0)
        for replay in json.loads((out / "mixer-drc.json").read_bytes()):
            row = mixer[replay["arm"]]
            self.assertEqual(replay["placed"], row["placed"])
            self.assertEqual(replay["session"], row["session"])
            self.assertEqual(sum(replay["new"].values()), row["new_drc"])

    def test_split_and_roles(self):
        training, check = map(set, (sweep.PLAN["calibration"], sweep.PLAN["check"]))
        self.assertEqual((len(training), len(check)), (4, 4))
        self.assertFalse(training & check)
        self.assertEqual(training | check, set(sweep.demo.bench.DEMOS))
        self.assertEqual(list(sweep.PLAN["inputs"]), sweep.PLAN["calibration"] + sweep.PLAN["check"])
        self.assertEqual(len(set(sweep.jobs())), 64)
        self.assertEqual(len(sweep.jobs("inferred")), 8)
        self.assertEqual(len(sweep.jobs(HALF)), 12)
        self.assertEqual(sweep.ARMS[:4], ["inferred", "equal", HALF, "double:power_rail"])
        with self.assertRaises(ValueError):
            sweep.jobs("equal")

    def test_mean_is_per_board_and_ties_follow_the_manifest(self):
        self.assertEqual(sweep.evaluate(rows())["selected"], "inferred")
        data = []
        for board, arm in sweep.jobs():
            large = board == sweep.PLAN["calibration"][-1]
            change = arm in (HALF, "double:power_rail")
            if large:
                data.append(evidence(board, arm, 1000, 400 if change else 500))
            else:
                data.append(evidence(board, arm, 10, 6 if change else 5))
        result = sweep.evaluate(data)
        self.assertEqual(result["selected"], HALF)
        self.assertEqual(result["mean_routed_fraction"][HALF], "11/20")
        data[2]["new_drc"] = 1
        self.assertEqual(sweep.evaluate(data)["selected"], "double:power_rail")
        for row in data:
            row["new_drc"] = int(row["arm"] != "equal")
        with self.assertRaisesRegex(ValueError, "No clean"):
            sweep.evaluate(data)

    def test_no_reselection_or_win_on_tie(self):
        data = rows(HALF)
        data[0].update(routed=10, unconnected=0)
        self.assertEqual(sweep.evaluate(data, HALF)["recommendation"], "equal")
        data[2].update(routed=6, unconnected=4)
        self.assertEqual(sweep.evaluate(data, HALF)["recommendation"], HALF)
        data[2].update(routed=4, unconnected=6)
        self.assertFalse(sweep.evaluate(data, HALF)["beats_equal"])
        data[2].update(routed=6, unconnected=4, new_drc=1)
        self.assertFalse(sweep.evaluate(data, HALF)["beats_equal"])
        data[1]["new_drc"] = 1
        with self.assertRaisesRegex(ValueError, "Equal"):
            sweep.evaluate(data, HALF)

    def test_incomplete_invalid_or_mixed_evidence_cannot_score(self):
        for selected in (None, "inferred", HALF):
            data = rows(selected)
            for invalid in (data[:-1], data + data[:1], data[:1] + data[:-1], rows(HALF)[:1] + data[1:]
                            if selected is None else rows()[:1] + data[1:]):
                with self.assertRaises(ValueError):
                    sweep.evaluate(invalid, selected)
            for field in data[0]:
                broken = dict(data[0])
                del broken[field]
                with self.subTest(field=field), self.assertRaises(ValueError):
                    sweep.evaluate([broken] + data[1:], selected)
            for change in (dict(routed=True), dict(new_drc=-1), dict(off_board=1), dict(movable_legal=False),
                           dict(fixed_findings=[{"part_a": "J1"}]),
                           dict(routed=6), dict(complete=False), dict(repeat="b"*64), dict(prepared="b"*64),
                           dict(connections=11, unconnected=6), dict(connections=0, routed=0, unconnected=0),
                           dict(kicad="10.0.8"), dict(refill=False), dict(session="invalid")):
                with self.subTest(change=change), self.assertRaises(ValueError):
                    sweep.evaluate([dict(data[0], **change)] + data[1:], selected)


class RunnerTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.router = self.root / "router"
        self.router.write_bytes(b"binary")
        self.board = "multichannel/multichannel_mixer-unrouted"
        path = self.root / (self.board + ".kicad_pcb")
        path.parent.mkdir()
        self.source = _make_board(parts=[dict(ref="R1", x=10, y=15)], with_tracks=False)
        path.write_bytes(self.source.encode())
        self.project = path.with_name("multichannel_mixer.kicad_pro")
        self.project.write_bytes(b"{}")
        inputs = {self.board: dict(board=sweep.digest(path), project=sweep.digest(self.project))}
        pins = patch.dict(sweep.PLAN["inputs"], inputs)
        pins.start()
        self.addCleanup(pins.stop)

    def test_project_pin_and_unexpected_rules(self):
        self.assertEqual(sweep.sources(self.root, self.board)[1], self.project)
        self.project.with_suffix(".kicad_dru").touch()
        with self.assertRaisesRegex(ValueError, "custom rules"):
            sweep.sources(self.root, self.board)
        self.project.write_bytes(b'{"changed":true}')
        with self.assertRaisesRegex(ValueError, "differs"):
            sweep.sources(self.root, self.board)

    def test_replay_and_failed_placement(self):
        trial = sweep.prepare(self.root, self.board)
        self.assertNotEqual(trial[2], self.source)
        good = dict(exit_code=0, placed_pcb_text=self.source, stdout=f"weights={HALF},", stderr="",
                    placer_report=dict(ok=True, error="", seed=1, legality=dict(ok=True, violations=[]),
                                       movable_parts=1, placed_parts=1, unplaced_parts=[]))
        with patch.object(sweep.demo, "run_hyperroute_place_only", return_value=good) as run:
            text, proof = sweep.place(self.router, HALF, trial)
            self.assertEqual(text, self.source)
            self.assertEqual(proof["placed"], proof["repeat"])
            self.assertEqual(run.call_count, 2)
            self.assertEqual(*run.call_args_list)
            self.assertEqual(run.call_args.kwargs["weights"], HALF)
            self.assertEqual(run.call_args.kwargs["timeout"], 600)
            run.side_effect = [good, dict(good, placed_pcb_text=self.source + " ")]
            with self.assertRaisesRegex(ValueError, "repeat"):
                sweep.place(self.router, HALF, trial)
            run.side_effect = [dict(good, exit_code=3)]
            with self.assertRaisesRegex(ValueError, "placement failed"):
                sweep.place(self.router, HALF, trial)
            run.side_effect = [dict(good, stdout="weights=inferred,")]
            with self.assertRaisesRegex(ValueError, "placement failed"):
                sweep.place(self.router, HALF, trial)
            run.side_effect = [dict(good, placed_pcb_text=_make_board(parts=[]))] * 2
            with self.assertRaises(ValueError):
                sweep.place(self.router, HALF, trial)

    def test_interf_u_requires_clean_placement_and_replay(self):
        source = _make_board(parts=[dict(ref="R1", x=10, y=15),
                                    dict(ref="BUS1", x=0, y=5, locked=True),
                                    dict(ref="P1", x=0, y=10, locked=True)])
        prepared, _, meta = sweep.demo.prepare_withheld_trial_board(source, trial_mode="all")
        trial = (Path("interf_u.kicad_pro"), source, prepared, meta, "all")
        old = next(b for b in json.loads(sweep.PRIOR.read_bytes())["boards"] if b["board"] == "interf_u")
        legacy = old["trials"]["all"]["candidates"]["inferred_s1"]["placer_summary"]["preexisting_fixed_violations"]
        data = rows()
        first = next(row for row in data if row["board"] == "interf_u/interf_u")
        for findings in (legacy[:1], legacy):
            report = dict(ok=False, error="", seed=1, legality=dict(ok=False, violations=findings),
                          movable_parts=1, placed_parts=1, unplaced_parts=[])
            run = dict(exit_code=3, stdout=f"weights={HALF},", stderr="", placed_pcb_text=source, placer_report=report)
            with patch.object(sweep.demo, "run_hyperroute_place_only", return_value=run):
                with self.assertRaisesRegex(ValueError, "placement failed"):
                    sweep.place(self.router, HALF, trial)
            first["fixed_findings"] = findings
            with self.assertRaisesRegex(ValueError, "placement check"):
                sweep.validate(data)

    def test_only_unchanged_video_fixed_findings_can_survive_exit_three(self):
        findings = sweep.FIXED["video"]
        source = _make_board(parts=[dict(ref="R1", x=10, y=15)] + [
            dict(ref=v["part_a"], x=0, y=5 + i * 5, locked=True) for i, v in enumerate(findings)])
        prepared, _, meta = sweep.demo.prepare_withheld_trial_board(source, trial_mode="all")
        trial = (Path("video.kicad_pro"), source, prepared, meta, "all")
        report = dict(ok=False, error="", seed=1, legality=dict(ok=False, violations=findings),
                      movable_parts=1, placed_parts=1, unplaced_parts=[])
        run = dict(exit_code=3, stdout=f"weights={HALF},", stderr="", placed_pcb_text=source, placer_report=report)
        with patch.object(sweep.demo, "run_hyperroute_place_only", return_value=run):
            self.assertEqual(sweep.place(self.router, HALF, trial)[1]["fixed_findings"], findings)
            run["placed_pcb_text"] = source.replace("(at 0 5 0)", "(at 1 5 0)")
            with self.assertRaisesRegex(ValueError, "fixed parts"):
                sweep.place(self.router, HALF, trial)
            run["placed_pcb_text"] = source
            report["legality"]["violations"] = findings + [dict(findings[0], part_a="R1")]
            with self.assertRaisesRegex(ValueError, "placement failed"):
                sweep.place(self.router, HALF, trial)

    def test_raw_roundtrip_refuses_partial_session_and_missing_drc(self):
        raw = roundtrip()
        with patch.object(sweep.rt, "run", return_value=raw) as run:
            result = sweep.route(self.router, self.project, self.source)
            self.assertEqual(result["routed"], 9)
            self.assertEqual(result["unconnected"], 1)
            self.assertEqual(result["router"], attempted())
            self.assertEqual(result["router_exit"], 2)
            self.assertTrue(run.call_args.kwargs["reader"].no_swig)
            self.assertTrue(run.call_args.kwargs["refill"])
            for change in (dict(timed_out=True), dict(error="crash"), dict(new_violations=["unexpected"]),
                           dict(refill_baseline=False), dict(router_exit=3), dict(router_exit=False),
                           dict(score={}), dict(session_sha256=None), dict(off_board={}),
                           dict(drc=dict(raw["drc"], truncated=True), new_violations=None),
                           dict(drc={"kicad_version": "10.0.9", "signatures": []}),
                           dict(drc={"kicad_version": "10.0.9", "signatures": [{}]})):
                run.return_value = dict(raw, **change)
                with self.assertRaises(ValueError):
                    sweep.route(self.router, self.project, self.source)
            del raw["drc"]
            run.return_value = raw
            with self.assertRaisesRegex(ValueError, "DRC"):
                sweep.route(self.router, self.project, self.source)

    def test_partial_or_missing_attempt_proof_cannot_score(self):
        invalid = [None, {}, dict(attempted(), stopped_early=True), dict(attempted(), stopped_early=0),
                   dict(attempted(), connections_not_attempted=1), dict(attempted(), connections_not_attempted=False),
                   dict(attempted(), pins_not_found=[{"net": "SW", "pin": "L1-1"}]),
                   dict(attempted(), pins_not_found=None), dict(attempted(), verdict="drc-failed")]
        for field in attempted():
            invalid.append({k: v for k, v in attempted().items() if k != field})
        for report in invalid:
            with self.subTest(report=report):
                raw = roundtrip()
                raw["router"] = report
                with patch.object(sweep.rt, "run", return_value=raw), self.assertRaises(ValueError):
                    sweep.route(self.router, self.project, self.source)
                data = rows()
                data[0]["router"] = report
                with self.assertRaises(ValueError):
                    sweep.evaluate(data)

    def test_partial_route_rejection_survives_restart(self):
        for i, change in enumerate((dict(stopped_early=True), dict(connections_not_attempted=1),
                                    dict(pins_not_found=[{"net": "SW", "pin": "L1-1"}]), None)):
            with self.subTest(change=change), contextlib.redirect_stdout(io.StringIO()):
                out = self.root / str(i)
                args = ["--out", str(out), "--router", str(self.router)]
                raw = roundtrip()
                if change is None:
                    del raw["router"]
                else:
                    raw["router"].update(change)
                raw["drc"] = dict(raw["drc"], signatures=["clearance"])
                raw["new_violations"] = ["clearance"]
                proof = dict(movable=1, movable_legal=True, fixed_findings=[], prepared=HASH,
                             reference=HASH, placed=HASH, repeat=HASH)
                with (patch.object(sweep.subprocess, "check_output", return_value="10.0.9"),
                      patch.object(sweep, "sources"), patch.object(sweep, "prepare", return_value=(self.project,)),
                      patch.object(sweep, "place", return_value=(self.source, proof)),
                      patch.object(sweep.rt, "run", return_value=raw) as run):
                    reason = next(iter(change)) if change else "router"
                    with self.assertRaisesRegex(ValueError, reason):
                        sweep.main(["calibrate", *args])
                    path = out / "calibration.json"
                    saved = path.read_bytes()
                    record = json.loads(saved)
                    self.assertNotIn("result", record)
                    self.assertEqual(record["rejected"]["board"], sweep.PLAN["calibration"][0])
                    self.assertEqual(record["rejected"]["arm"], "inferred")
                    row, = record["rows"]
                    self.assertIs(row["complete"], False)
                    self.assertEqual(row["router"], raw.get("router"))
                    self.assertEqual((row["routed"], row["new_drc"], row["session"]), (9, 1, HASH))
                    for command in (["calibrate", *args], ["check", *args], ["report", "--out", str(out)]):
                        with self.assertRaisesRegex(ValueError, reason):
                            sweep.main(command)
                    self.assertEqual(path.read_bytes(), saved)
                    run.assert_called_once()

    def test_rejected_total_survives_resume_and_report(self):
        # Exercise an early calibration mismatch and the last held-out row on video.
        for action, selected, index in (("calibrate", None, 1), ("check", "inferred", 7)):
            with self.subTest(action=action), contextlib.redirect_stdout(io.StringIO()):
                out = self.root / action
                out.mkdir()
                args = ["--out", str(out), "--router", str(self.router)]
                header = dict(binary=sweep.digest(self.router), protocol=sweep.PIN, pc="in use", seed=1)
                path = out / "calibration.json"
                if selected:
                    sweep.save(path, dict(header, rows=rows(), result=sweep.evaluate(rows())))
                    header["calibration"] = sweep.digest(path)
                    path = out / "check.json"
                prior = rows(selected)[:index]
                sweep.save(path, dict(header, rows=prior))
                board, arm = sweep.jobs(selected)[index]
                rejected = evidence(board, arm, total=11, routed=6)
                rejected["new_drc"] = 2
                raw = {k: v for k, v in rejected.items() if k not in ("board", "arm")}
                with (patch.object(sweep.subprocess, "check_output", return_value="10.0.9"),
                      patch.object(sweep, "sources"), patch.object(sweep, "prepare", return_value=(self.project,)),
                      patch.object(sweep, "place", return_value=(self.source, {})) as place,
                      patch.object(sweep, "route", return_value=raw) as route):
                    message = f"{board} {arm}.*expected 10.*got 11"
                    with self.assertRaisesRegex(ValueError, message):
                        sweep.main([action, *args])
                    saved = path.read_bytes()
                    record = json.loads(saved)
                    self.assertEqual(record["rows"], prior + [rejected])
                    self.assertNotIn("result", record)
                    self.assertEqual(record["rejected"]["board"], board)
                    self.assertEqual(record["rejected"]["arm"], arm)
                    self.assertEqual(record["rejected"]["expected_connections"], 10)
                    self.assertEqual(record["rejected"]["actual_connections"], 11)
                    for command in ([action, *args], ["report", "--out", str(out)]):
                        with self.assertRaisesRegex(ValueError, message):
                            sweep.main(command)
                    self.assertEqual(path.read_bytes(), saved)
                    place.assert_called_once()
                    route.assert_called_once()

    def test_resume_then_check_binds_selection_and_binary(self):
        out = self.root / "out"
        args = ["--out", str(out), "--router", str(self.router)]
        proof = dict(movable=1, movable_legal=True, fixed_findings=[], prepared=HASH, reference=HASH, placed=HASH, repeat=HASH)
        raw = dict(connections=10, unconnected=5, off_board=0, routed=5, new_drc=0,
                   router_exit=2, router=attempted(),
                   session=HASH, complete=True, refill=True, kicad="10.0.9")
        with (patch.object(sweep.subprocess, "check_output", return_value="10.0.9"),
              patch.object(sweep, "sources"), patch.object(sweep, "prepare", return_value=(self.project,)),
              patch.object(sweep, "place", return_value=(self.source, proof)) as place,
              patch.object(sweep, "route", return_value=raw) as route, contextlib.redirect_stdout(io.StringIO())):
            sweep.main(["inputs"])
            route.side_effect = [raw, RuntimeError("stop")]
            with self.assertRaises(RuntimeError):
                sweep.main(["calibrate", *args])
            with self.assertRaises(ValueError):
                sweep.main(["check", *args])
            route.side_effect = None
            route.reset_mock()
            sweep.main(["calibrate", *args])
            self.assertEqual(route.call_count, 63)
            path = out / "calibration.json"
            record = json.loads(path.read_bytes())
            self.assertEqual(record["result"]["selected"], "inferred")
            self.assertEqual({row["board"] for row in record["rows"]}, set(sweep.PLAN["calibration"]))
            place.reset_mock()
            sweep.main(["check", *args])
            self.assertEqual(place.call_count, 8)
            sweep.main(["report", "--out", str(out)])
            self.assertEqual(place.call_count, 8)
            self.router.write_bytes(b"changed")
            with self.assertRaisesRegex(ValueError, "router changed"):
                sweep.main(["check", *args])
            record["result"]["selected"] = HALF
            sweep.save(path, record)
            with self.assertRaisesRegex(ValueError, "incorrect result"):
                sweep.main(["check", *args])


if __name__ == "__main__":
    unittest.main()
