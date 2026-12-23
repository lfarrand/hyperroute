# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Exercise the matrix without a router, KiCad, a server or a clock."""
import copy
import itertools
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import route_identity as identity


def trace():
    return [{"stage": name, "pass": n, "copper": str(i), "airlines": "7"}
            for i, (name, n) in enumerate([("escape", 0), ("negotiate", 1), ("negotiate", 2),
                                           ("endgame", 0), ("repair", 1), ("cleanup", 0),
                                           ("verify", 2), ("done", 2)])]


def report():
    return {"test_hash_salt": 1, "stage_hashes": trace(), "seconds": 4.5, "stopped_early": False,
            "connections_routed": 3, "expansions": 11, "searches": 5, "iterations": 2,
            "connections": 3, "nets_dropped_by_verifier": 0, "existing_violations": [],
            "unrouted_details": [], "unrouted_nets": [], "off_board_pads": [], "removed_copper": [],
            "pins_not_found": [], "escalated_nets": [],
            "rule_checks": {"requested_tier": "none", "routing_rules": "strict",
                            "original_kicad_drc": "unchecked"}}


def row():
    return {"dsn": "a" * 64, "args": ["--stage-hashes", "--explain-unrouted"], "session": "b" * 64,
            "stages": trace(), "diagnostics": identity.diagnostics(report())}


class RouteIdentity(unittest.TestCase):
    def test_first_difference_even_when_final_session_matches(self):
        a, b = row(), row()
        b["stages"][2]["copper"] = "99"
        b["stages"][3]["copper"] = "98"
        b["stages"][0]["airlines"] = "11"
        b["stages"][-1]["airlines"] = "10"
        self.assertEqual(identity.compare(a, b),
                         "copper=negotiate[2], airlines=escape[0], session=agree, diagnostics=agree")
        b["stages"] = trace()
        b["stages"][-1]["airlines"] = "10"
        b["session"] = "c" * 64
        self.assertIn("airlines=done[2], session=different", identity.compare(a, b))
        a["stages"].insert(5, {**a["stages"][4], "pass": 2})
        identity.validate(a)
        identity.validate(b)
        self.assertIn("repair[2] vs cleanup[0]", identity.compare(a, b))
        b["args"].append("--no-cleanup")
        self.assertIn("unverified", identity.compare(a, b))

    def test_diagnostics_retain_refusal_witness_and_location(self):
        x = report()
        x["diagnostics"] = {"refusal_code": "no_access", "chosen": {"net": "A", "x_mm": 1.5}}
        y = copy.deepcopy(x)
        y.update(seconds=99, workers=6, input="other/path", output="another/path")
        self.assertEqual(identity.diagnostics(x), identity.diagnostics(y))
        for change in ({"refusal_code": "blocked"}, {"chosen": {"net": "B", "x_mm": 1.5}},
                       {"chosen": {"net": "A", "x_mm": 1.6}}):
            y["diagnostics"] = dict(x["diagnostics"], **change)
            self.assertNotEqual(identity.diagnostics(x), identity.diagnostics(y))

    def test_canonicalize_before_selection_and_nontransitive_grouping(self):
        # A and B tie. At tolerance 1, A overlaps B and B overlaps C, but A and C do not.
        findings = [{"severity": sev, "object": name, "x_mm": x}
                    for name, sev, x in [("A", 2, 0), ("B", 2, 0.75), ("C", 1, 1.5)]]

        def reduce(items):
            groups = []
            for item in items:
                if all(abs(item["x_mm"] - x) > 1 for x in groups):
                    groups.append(item["x_mm"])
            return {"chosen": max(items, key=lambda f: f["severity"]), "groups": sorted(groups)}

        a = row()
        a["diagnostics"].update(identity.canonical({"findings": findings}))
        a["diagnostics"].update(reduce(a["diagnostics"]["findings"]))
        failures = []
        for order in itertools.permutations(findings):
            b = row()
            b["diagnostics"].update(identity.canonical({"findings": list(order)}))
            b["diagnostics"].update(reduce(b["diagnostics"]["findings"]))
            self.assertEqual(identity.compare(a, b), "agree")
            b["diagnostics"].update(reduce(order))  # Deliberate defect: select before sorting.
            failures.append(identity.compare(a, b))
        self.assertTrue(any("chosen,groups" in f for f in failures))

    def test_reject_empty_or_malformed_evidence(self):
        for field, value in (("session", "abc"), ("diagnostics", {}), ("stages", []),
                             ("stages", trace()[1:]), ("args", "--bad")):
            with self.assertRaises(ValueError):
                identity.validate(dict(row(), **{field: value}))
        bad = row()
        bad["stages"][0]["copper"] = str(2**64)
        with self.assertRaises(ValueError):
            identity.validate(bad)

    def test_reject_incomplete_gate_diagnostics_and_traces(self):
        for key in sorted(report().keys() & identity.FIELDS):
            bad = row()
            del bad["diagnostics"][key]
            with self.subTest(key=key), self.assertRaises((ValueError, KeyError)):
                identity.validate(bad)
        bad = row()
        bad["diagnostics"]["rule_checks"] = {}
        with self.assertRaises(ValueError):
            identity.validate(bad)
        stages = trace()
        with self.assertRaisesRegex(ValueError, r"expected negotiate\[1\]"):
            identity.validate(dict(row(), stages=stages[:1] + stages[2:]))
        for invalid in (stages[:2] + stages[1:], stages + stages[-1:],
                        stages[:1] + stages[1:3][::-1] + stages[3:], stages[:4] + stages[5:],
                        stages[:5] + [{**stages[4], "pass": n} for n in (2, 3, 4)] + stages[5:],
                        stages[:-1], [{**stages[0], "pass": False}] + stages[1:],
                        [{**stages[0], "pass": 0.0}] + stages[1:]):
            with self.subTest(stages=invalid), self.assertRaises(ValueError):
                identity.validate(dict(row(), stages=invalid))

    def test_duplicate_json_members_cannot_hide_a_difference(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder)
            data = {"system": "Linux", "salt": 1, "boards": {"sample": row()}}
            valid = json.dumps(data)
            for key, value in (("sample", "{}"), ("copper", '"99"'), ("salt", "2")):
                duplicate = valid.replace(f'"{key}":', f'"{key}": {value}, "{key}":', 1)
                (path / "Linux-1.json").write_text(duplicate, encoding="utf-8")
                with self.subTest(key=key):
                    self.assertIn(f"Linux-1 unverified (duplicate key: {key})",
                                  next(identity.matrix(path, ["sample"])))

    def test_missing_board_keeps_first_differences_on_other_boards(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder)
            for system, salt in itertools.product(identity.SYSTEMS, identity.SALTS):
                boards = {"a": row(), "b": row()}
                if (system, salt) == ("Linux", 1):
                    del boards["a"]
                    stages = boards["b"]["stages"]
                    stages[1]["copper"] = stages[-1]["copper"] = "33"
                    stages[2]["airlines"] = stages[-1]["airlines"] = "44"
                data = {"system": system, "salt": salt, "boards": boards}
                (path / f"{system}-{salt}.json").write_text(json.dumps(data), encoding="utf-8")
            lines = list(identity.matrix(path, ["a", "b"]))
            self.assertEqual(sum("unverified" in line for line in lines), 1)
            self.assertEqual(lines[0], "a Linux-1 unverified (missing board)")
            self.assertEqual(sum("copper=negotiate[1], airlines=negotiate[2]" in line for line in lines), 5)
            self.assertEqual(sum(line.endswith(" agree") for line in lines), 20)

    def test_capture_build_identity_and_failure(self):
        with tempfile.TemporaryDirectory() as temp:
            dsn = Path(temp) / "sample.dsn"
            dsn.write_bytes(b"(pcb sample)")
            result = {"report": report(), "sha256": "b" * 64}

            def offline(router, path, work, tag, threads, args, timeout):
                self.assertEqual((tag, threads), ("sample", 1))
                self.assertIn("--explain-unrouted", args)
                return result

            identity.validate(identity.record("router", dsn, 1, temp, offline))
            for change in ({"test_hash_salt": True}, {"test_hash_salt": 2},
                           {"expansions": False}, {"stopped_early": True}):
                result["report"] = dict(report(), **change)
                with self.assertRaises(ValueError):
                    identity.record("router", dsn, 1, temp, offline)
            result["error"] = "timeout"
            with self.assertRaisesRegex(ValueError, "timeout"):
                identity.record("router", dsn, 1, temp, offline)

    def test_record_command_keeps_other_boards_after_a_failure(self):
        argv = ["tool", "record", "router", "gate", "Linux", "1"]
        with patch.object(sys, "argv", argv), patch.object(identity, "BASELINES", ["a", "b"]), \
                patch.object(identity, "record", side_effect=[row(), ValueError("timeout")]), \
                patch.object(Path, "write_text") as save:
            self.assertEqual(identity.main(), 1)
        data = json.loads(save.call_args.args[0])
        self.assertEqual(data["boards"]["a"], row())
        self.assertEqual(data["boards"]["b"], {"error": "timeout"})

    def test_six_files_missing_platform_and_known_bad_pass(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder)
            for system, salt in itertools.product(identity.SYSTEMS, identity.SALTS):
                data = {"system": system, "salt": salt, "boards": {"sample": row()}}
                target = path / f"{system}-{salt}.json"
                target.write_text(json.dumps(data), encoding="utf-8")

            def compare():
                return list(identity.matrix(path, ["sample"]))

            self.assertEqual(len(compare()), 15)
            self.assertTrue(all(line.endswith(" agree") for line in compare()))
            data["boards"]["sample"]["stages"][2]["copper"] = "123"
            target.write_text(json.dumps(data), encoding="utf-8")
            self.assertEqual(sum("negotiate[2]" in line for line in compare()), 5)
            data["salt"] = 2.0
            target.write_text(json.dumps(data), encoding="utf-8")
            self.assertIn("wrong system", compare()[0])
            data["salt"] = 1
            target.write_text(json.dumps(data), encoding="utf-8")
            self.assertIn("wrong system", compare()[0])
            target.unlink()
            self.assertIn("macOS-2 unverified", compare()[0])
            with patch.object(sys, "argv", ["tool", "compare", folder]), patch("builtins.print"):
                self.assertEqual(identity.main(), 1)


if __name__ == "__main__":
    unittest.main()
