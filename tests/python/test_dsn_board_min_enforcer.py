# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Board-floor tests and opt-in KiCad verification of the frozen Item 300 check split."""
import contextlib
from decimal import Decimal
from fractions import Fraction
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import dsn_board_min_enforcer as floors
import net_weight_sweep as sweep


VIA = "Via[0-1]_600:300_um"
STACK = f"(padstack {VIA} (shape (circle F.Cu 600)) (shape (circle B.Cu 600)))"
DSN = f'''(pcb "test board"
 (parser (string_quote "))
 (unit um)
 (structure (via {VIA}) (rule (width 200) (clearance 100) (clearance 25 (type smd_smd))))
 (library (padstack Pad_1 (shape (circle B.Cu 600))) {STACK})
 (network (class "A (width 200)" "{VIA}" (circuit (use_via {VIA})) (rule (width 350))))
 (wiring))'''
RULES = dict(min_track_width=0.3, min_clearance=0.125, min_through_hole_diameter=0.4,
             min_via_annular_width=0.15, min_via_diameter=0.65)


class BoardMinimums(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.project = Path(tmp.name) / "test.kicad_pro"
        self.write_rules(RULES)
        self.limits = floors.project_floors(self.project)

    def write_rules(self, rules):
        self.project.write_text(json.dumps({"board": {"design_settings": {"rules": rules}}}))

    def test_cli_and_idempotence(self):
        src = self.project.with_suffix(".dsn")
        src.write_bytes(DSN.replace("\n", "\r\n").encode())
        with contextlib.redirect_stdout(io.StringIO()) as out:
            floors.main([str(src), str(self.project), str(src)])
        info = json.loads(out.getvalue())
        self.assertEqual(info["router_args"], ["--min-clearance-um", "125"])
        self.assertEqual(info["exporter_args"], ["--min-track-width-um", "300", "--min-via-diameter-um",
                                               "650", "--min-via-annular-width-um", "150",
                                               "--min-through-hole-diameter-um", "400"])
        new = "Via[0-1]_700:400_um"
        self.assertEqual(info["vias"], [dict(before=VIA, after=new, annular_um="150")])
        expected = DSN.replace(VIA, new).replace(f'"{new}"', f'"{VIA}"')
        expected = expected.replace(STACK.replace(VIA, new), STACK.replace(VIA, new).replace("600", "700"))
        expected = expected.replace("(width 200)", "(width 300)", 1).replace("(clearance 100)", "(clearance 125)")
        self.assertEqual(src.read_bytes(), expected.replace("\n", "\r\n").encode())
        self.assertEqual(floors.enforce(expected, self.limits)[0], expected)

    def test_coalesced_vias(self):
        other = VIA.replace("600", "650")
        text = DSN.replace(f"(via {VIA})", f"(via {VIA} {other})")
        text = text.replace(STACK, STACK + STACK.replace("600", "650"))
        text = text.replace(f"(use_via {VIA})", f"(use_via {other})")
        result, _ = floors.enforce(text, self.limits)
        self.assertEqual(result.count("Via[0-1]_700:400_um"), 3)
        self.assertNotIn(other, result)
        self.assertEqual(floors.enforce(result, self.limits)[0], result)

    def test_decimal_precision_and_absent_limits(self):
        self.write_rules(dict(min_track_width=0.200001, min_via_diameter=1.5, min_hole_clearance=0))
        result, info = floors.enforce(DSN, floors.project_floors(self.project))
        self.assertIn("(width 200.001)", result)
        self.assertIn("(use_via Via[0-1]_1500:300_um)", result)
        self.assertEqual(info["router_args"], ["--hole-clearance-um", "0"])
        self.assertEqual(floors.enforce(DSN, {})[0], DSN)
        self.assertEqual(self.limits["min_track_width"], Decimal("300"))

    def test_clearances_and_unchanged_export(self):
        self.write_rules(dict(min_hole_to_hole=0.25, min_hole_clearance=0.2, min_clearance=0.1,
                              min_copper_edge_clearance=0.5, min_track_width=0.2,
                              min_via_annular_width=0.15, min_via_diameter=0.6))
        text, info = floors.enforce(DSN, floors.project_floors(self.project))
        self.assertEqual(text, DSN)
        self.assertEqual(info["router_args"], ["--edge-clearance-um", "500", "--min-clearance-um", "100",
                                             "--hole-clearance-um", "200", "--hole-to-hole-um", "250"])
        self.assertEqual(info["rules"], [])
        self.assertEqual(info["vias"], [])

    def test_invalid_minima(self):
        for value in (-0.1, True, None, "0.1", float("nan")):
            self.write_rules(dict(min_track_width=value))
            with self.assertRaises(ValueError):
                floors.project_floors(self.project)

    def test_malformed_or_routed_input(self):
        for before, after in (("unit um", "unit mm"), ("structure", "other"),
                              (f"(via {VIA})", "(via Bad)"), (STACK, ""),
                              ("circle F.Cu", "rect F.Cu"), ("F.Cu 600", "F.Cu 500"),
                              ("use_via", "other"), ("width 350", "missing"),
                              ("(wiring)", f"(wiring (via {VIA} 10 20))")):
            with self.subTest(before=before), self.assertRaises(ValueError):
                floors.enforce(DSN.replace(before, after), self.limits)


def route_with_floors(router, project, placed):
    """Use the original route validator, capturing extra evidence before temporary files expire."""
    prepare, run = sweep.rt.prepare, sweep.rt.run
    extra = {}

    def export(*args, **kwargs):
        files = prepare(*args, **kwargs)
        path = Path(files[1])
        extra["dsn_before"] = sweep.digest(path)
        text, info = floors.enforce(path.read_bytes().decode(), floors.project_floors(project))
        path.write_bytes(text.encode())
        extra.update(dsn_after=sweep.digest(path), board_minimums=info)
        return files

    def roundtrip(*args, **kwargs):
        row = run(*args, **kwargs)
        if "error" not in row:
            audit = row["router"]["copper_audit"]
            extra.update(vias=audit["vias"], wirelength_mm=audit["track_mm"],
                         expansions=row["router"]["expansions"],
                         baseline_errors=row["unrouted_baseline"]["violation_types"],
                         routed_errors=row["drc"]["violation_types"], new_violations=row["new_violations"])
        return row

    with patch.object(sweep.rt, "prepare", export), patch.object(sweep.rt, "run", roundtrip):
        evidence = sweep.route(router, project, placed)
    return {**evidence, **extra}


def diagnostic_place(router, arm, trial):
    """Retain the actual exit-3 findings even when they invalidate the frozen comparison."""
    project, source, prepared, meta, mode = trial
    demo = sweep.demo
    fixed = meta["fixed_refs"]
    movable = meta["movable_refs"]
    checks = []
    for _ in range(2):
        run = demo.run_hyperroute_place_only(prepared, router=router, mode=mode, weights=arm,
                                             seed=sweep.PLAN["seed"], source_board_path=project, timeout=600)
        report = run["placer_report"]
        findings = report["legality"]["violations"]
        sweep.require(report["placed_parts"] == report["movable_parts"] == len(movable)
                      and report["unplaced_parts"] == [] and not report["error"]
                      and report["seed"] == sweep.PLAN["seed"] and f"weights={arm}," in run["stdout"]
                      and run["exit_code"] == (3 if findings else 0)
                      and report["ok"] is (not findings) and report["legality"]["ok"] is (not findings),
                      f"Incomplete placement {arm}: {run['stdout']}")
        if project.stem == "video":
            sweep.require(findings == sweep.FIXED["video"][:1], "Unexpected video finding")
        else:
            severity = json.loads(project.read_bytes())["board"]["design_settings"]["rule_severities"]
            pairs = [(v["part_a"], v["part_b"]) for v in findings]
            sweep.require(severity["courtyards_overlap"] == "ignore" and all(
                v["kind"] == "courtyard_overlap" and v["part_a"] in fixed and v["part_b"] in fixed
                for v in findings) and pairs == [("J1", "J2"), ("J1", "J6"), ("J2", "J3"), ("J3", "J4"),
                                                 ("J4", "J5"), ("J6", "J7"), ("J7", "J8")],
                          "Unexpected fixed-connector findings")
        placed = run["placed_pcb_text"]
        checks.append((demo.sha256_text(placed), findings))
    sweep.require(checks[0] == checks[1], "Placement did not repeat")
    final = demo.pe.parse_kicad_pcb(placed).footprints_by_ref
    initial = demo.pe.parse_kicad_pcb(prepared).footprints_by_ref
    sweep.require(set(movable) <= final.keys() and demo.check_fixed_parts(source, placed, fixed)["ok"]
                  and demo.check_on_board_parts(placed, refs=movable)["ok"]
                  and demo.check_zones_preserved(source, placed)["ok"], "Placement integrity failure")
    return placed, dict(prepared=meta["prepared_input_sha256"], reference=meta["reference_coords_sha256"],
                        movable=len(movable), placed=checks[0][0], repeat=checks[1][0],
                        movable_legal=True, fixed_findings=findings, placer_exit=run["exit_code"],
                        changed_side=[r for r in movable if initial[r].layer != final[r].layer])


def summarize(record):
    """Keep the raw arithmetic separate from the protocol's admission decision."""
    rows = record["rows"]
    selected = record["selected"]
    sweep.require([(r["board"], r["arm"]) for r in rows] == sweep.jobs(selected), "Incomplete check")
    scores = {}
    for row in rows:
        arm = row["arm"]
        scores[arm] = scores.get(arm, 0) + Fraction(row["routed"], row["connections"])
    record["diagnostic_means"] = {arm: str(score / 4) for arm, score in scores.items()}
    reasons = []
    if record["binary"] != record["calibration_binary"]:
        reasons.append("Different calibration and verification binaries")
    for row in rows:
        if row.get("changed_side"):
            reasons.append(f"{row['board']} {row['arm']} used two-sided placement")
        if row["fixed_findings"] not in ([], sweep.FIXED.get(Path(row["board"]).name, [])):
            reasons.append(f"{row['board']} {row['arm']} fixed findings outside frozen allowance")
    if reasons or record["rejected"]:
        record.update(decision="no decision", exclusions=reasons)
    else:
        record["decision"] = sweep.evaluate(rows, selected)["recommendation"]


class PublishedEvidence(unittest.TestCase):
    def test_diagnostic_record(self):
        folder = sweep.PROTOCOL.parent.parent / "2026-12-30_item300-ub2-holdout-closure"
        record = json.loads((folder / "results.json").read_bytes())
        self.assertEqual(record["protocol"], sweep.PIN)
        self.assertEqual(record["calibration"], sweep.digest(sweep.PROTOCOL.parent / "calibration.json"))
        self.assertEqual(record["selected"], "half:ground_rail")
        self.assertEqual(record["seed"], 1)
        self.assertEqual(record["decision"], "no decision")
        self.assertTrue(record["rejected"])
        with self.assertRaises(ValueError):
            sweep.validate(record["rows"], record["selected"])
        check = record.copy()
        summarize(check)
        self.assertEqual(record, check)
        for row in record["rows"]:
            if row["arm"] == "inferred":
                controls = record["inferred_thread_checks"][row["board"]]
                self.assertEqual({run["threads"] for run in controls if run["variant"] == "patched"}, {1, 4})
                self.assertEqual({run["placed"] for run in controls}, {row["placed"]})
                self.assertEqual(len({run["report"] for run in controls}), 1)
            sweep.check_attempt(row)
            self.assertEqual(row["inputs"], sweep.PLAN["inputs"][row["board"]])
            for key in ("prepared", "reference", "placed", "session", "dsn_before", "dsn_after"):
                self.assertTrue(sweep.valid_hash(row[key]))
            self.assertEqual(row["placed"], row["repeat"])
            self.assertTrue(row["movable_legal"] and row["complete"] and row["refill"])
            self.assertEqual(row["kicad"], sweep.PLAN["kicad"])
            self.assertEqual(row["routed"] + row["unconnected"], row["connections"])
            self.assertEqual(row["off_board"], 0)
            self.assertEqual(row["new_drc"], 0)
            self.assertEqual(row["new_violations"], [])
            self.assertEqual(row["dsn_before"] != row["dsn_after"], "multichannel" in row["board"])


@unittest.skipUnless(os.getenv("ITEM300_ROUTER"), "requires a verification build and KiCad demos")
class LiveHoldout(unittest.TestCase):
    def test_holdout(self):
        router = Path(os.environ["ITEM300_ROUTER"]).resolve()
        demos = Path(os.environ["ITEM300_DEMOS"])
        output = Path(os.environ["ITEM300_RESULTS"])
        calibration = sweep.stage(sweep.PROTOCOL.parent)
        selected = calibration["result"]["selected"]
        self.assertEqual(selected, "half:ground_rail")
        for board in sweep.PLAN["inputs"]:
            sweep.sources(demos, board)
        rows = []
        record = dict(binary=sweep.digest(router), calibration_binary=calibration["binary"],
                      protocol=sweep.PIN, calibration=sweep.digest(sweep.PROTOCOL.parent / "calibration.json"),
                      selected=selected, seed=sweep.PLAN["seed"], rows=rows,
                      scope="Linux ub-2, functional verification only, no PC speed claim",
                      rejected=[])
        current = None
        for board, arm in sweep.jobs(selected):
            print(board, arm, flush=True)
            if current != board:
                trial = sweep.prepare(demos, board)
                current = board
            self.assertEqual(record["binary"], sweep.digest(router))
            durations = []
            original = sweep.demo.run_hyperroute_place_only

            def timed(*args, **kwargs):
                start = time.monotonic()
                result = original(*args, **kwargs)
                durations.append(round(time.monotonic() - start, 3))
                return result

            diagnostic = trial[0].stem in ("StickHub", "video")
            policy = {"ITEM300_TWO_SIDED": "1" if trial[-1] == "missing" else "0"}
            with patch.dict(os.environ, policy), patch.object(sweep.demo, "run_hyperroute_place_only", timed):
                place = diagnostic_place if diagnostic else sweep.place
                placed, placement = place(router, arm, trial)
            print("placement", durations, placement["placed"], flush=True)
            row = dict(board=board, arm=arm, inputs=sweep.PLAN["inputs"][board], mode=trial[-1],
                       placement_seconds=durations, fixed_refs=trial[3]["fixed_refs"], **placement)
            row.update(route_with_floors(router, trial[0], placed))
            rows.append(row)
            print(row["routed"], row["connections"], row["new_drc"], flush=True)
            try:
                sweep.validate(rows, selected, partial=True)
            except ValueError as error:
                # The frozen experiment stops here. Preserve its exact first
                # rejection, then retain independently checked diagnostics.
                if not diagnostic:
                    raise
                if not record["rejected"]:
                    record["rejected"].append(str(error))
            totals = {r["connections"] for r in rows if r["board"] == board}
            if len(totals) > 1:
                record["rejected"].append(f"{board} {arm} inconsistent totals {sorted(totals)}")
            sweep.save(output, record)
            sweep.sources(demos, board)
            self.assertEqual(record["binary"], sweep.digest(router))
            self.assertEqual(row["dsn_before"] != row["dsn_after"], "multichannel" in board)
            self.assertEqual(row["off_board"], 0)
            self.assertEqual(row["routed"] + row["unconnected"], row["connections"])
            self.assertGreater(row["connections"], 0)
        summarize(record)
        sweep.save(output, record)
        self.assertEqual(len(rows), 12)
        self.assertTrue(all(row["new_drc"] == 0 for row in rows))


if __name__ == "__main__":
    unittest.main()
