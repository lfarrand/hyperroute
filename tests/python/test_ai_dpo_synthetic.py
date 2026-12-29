# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline preference, circuit and retention checks for item 633."""
import hashlib
import json
import math
import os
from pathlib import Path
import socket
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tests/python")]
import ai_dpo_synthetic as ai
from test_design_query_mcp import SYNTHETIC_PCB


def rows(data):
    return list(map(json.loads, data.splitlines()))


def sha(data):
    return hashlib.sha256(data).hexdigest()


class Ledger:
    """Item 625 export fixture. Removing a certificate simulates a live revocation."""

    def __init__(self, root):
        self.memory = SimpleNamespace(project=root)
        self.records = {}

    def add(self, record):
        key = ai.digest(record)
        self.records[key] = record
        return key

    def export(self, family, purpose):
        data = ai.canonical_json(dict(schema=1, purpose=purpose, recipient="local",
                                      examples=[dict(id=k, example=r) for k, r in self.records.items()]))
        return data, sha(data)


class Preferences(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.board = Path(tmp.name).resolve() / "input.kicad_pcb"
        self.board.write_bytes(SYNTHETIC_PCB.encode())
        self.ledger = Ledger(self.board.parent)
        self.revision = sha(self.board.read_bytes())
        self.sealed = ai.Question("reserved", "old", "sensor", "bridge", {"R": 10}, "Check U8")
        self.pairs = [self.pair(i) for i in range(2)]
        patch = mock.patch.object(socket, "socket", side_effect=AssertionError("network"))
        patch.start()
        self.addCleanup(patch.stop)

    def pair(self, i, **updates):
        q = ai.Question("local", self.revision, "supply", "rail", {"pin": i}, f"Repair route {i}?")
        cert = dict(project=q.project, family=ai.digest(["family", q.family]), generation=2,
                    parents=[], revision="r1", decision=str(i), target=f"fault-{i}",
                    applicability={}, versions={}, source=self.board.name, review_id=f"review-{i}",
                    native=dict(preserved=True, locks_and_setup=True, after=dict(violations=0, opens=0)),
                    reports=dict(after=dict(unconnected_items=[])))
        good = dict(cert, label="positive", preference="accepted", reasons=["verified change"],
                    change=f"Move trace {i}", inputs=dict(before=q.revision, after=ai.digest([i, 1])))
        good.update(updates)
        bad = dict(cert, label="negative", preference="rejected", approve_negative=True,
                   reasons=["open connection"], change=f"Cut trace {i}",
                   inputs=dict(before=q.revision, after=ai.digest([i, 2])))
        return ai.Review(q, self.ledger.add(good), self.ledger.add(bad),
                         "Restores connectivity", "Leaves an open",
                         [dict(type="pcb_pad", ref="U1", pad="2", net="GND")])

    def options(self, **options):
        reviews = options.pop("reviews", self.pairs)
        args = dict(reviews=reviews, ledgers={"local": self.ledger}, sealed=[self.sealed],
                    grants={k for r in reviews for k in r.grants()}, markers=["private-marker"])
        args.update(options)
        return args

    def build(self, **options):
        return ai.build(**self.options(**options))

    def test_repeatable_review_hashes_and_follow_up_questions(self):
        first = self.build()
        self.assertEqual(first, self.build(reviews=self.pairs[::-1]))
        self.assertEqual(len(rows(first.reviewed)), 2)
        for row in rows(first.reviewed):
            self.assertEqual(row.pop("sha256"), ai.digest(row))
            self.assertEqual(row["partition"], "train")
            self.assertFalse(row["redistributable"])
            self.assertIn("Move trace", row["chosen"])
            self.assertIn("Cut trace", row["rejected"])
            question, alternative, refusal = ai.difference_questions(row)
            self.assertIn(row["target"], question)
            self.assertIn(row["chosen"], alternative)
            self.assertIn("open connection", refusal)
        self.assertNotIn(b"\r", first.reviewed)
        self.assertFalse(first.synthetic)

    def test_each_side_needs_a_grant_reason_and_live_certificate(self):
        pair = self.pairs[0]
        for grant in pair.grants():
            with self.assertRaisesRegex(ValueError, "grants"):
                self.build(reviews=[pair], grants=[grant])
        for name in ("chosen_reason", "rejected_reason"):
            with self.assertRaises(ValueError):
                self.build(reviews=[pair._replace(**{name: " "})])
        for key in (pair.chosen_id, pair.rejected_id):
            record = self.ledger.records.pop(key)
            with self.assertRaisesRegex(ValueError, "Unavailable"):
                self.build()
            self.ledger.records[key] = record
        with self.assertRaisesRegex(ValueError, "Restricted"):
            self.build(revoked=[" LOCAL "])
        with self.assertRaisesRegex(ValueError, "Restricted"):
            self.build(ledgers={})

    def test_revoke_during_export(self):
        export = self.ledger.export

        def withdraw(*args):
            result = export(*args)
            self.ledger.records.clear()
            return result

        with mock.patch.object(self.ledger, "export", side_effect=withdraw):
            with self.assertRaisesRegex(ValueError, "Changed training export"):
                self.build()

    def test_unsafe_or_ambiguous_approval(self):
        for update in (dict(label="negative"), dict(preference="rejected"),
                       dict(native={}), dict(reports={}),
                       dict(reasons=["new DRC violation"]), dict(parents=["ancestor"]),
                       dict(change=" CUT TRACE 4 "), dict(decision="another question"),
                       dict(revision="r0"), dict(target="different"), dict(versions={"cpu": "old"}),
                       dict(inputs=dict(before="stale", after="changed"))):
            with self.subTest(update=update), self.assertRaises(ValueError):
                self.build(reviews=[self.pair(4, **update)])
        pair = self.pairs[0]
        bad = self.ledger.records[pair.rejected_id]
        for update in (dict(approve_negative=False), dict(reasons=[]), dict(label="positive")):
            key = self.ledger.add(dict(bad, **update))
            with self.assertRaises(ValueError):
                self.build(reviews=[pair._replace(rejected_id=key)])
        bad["change"] = "Tampered after review"
        with self.assertRaisesRegex(ValueError, "certificate"):
            self.build()

    def test_real_claim_checker_refutes_plausible_citation(self):
        pair = self.pairs[0]
        for claims in ([], [dict(pair.claims[0], net="CLK")], [dict(type="invented")]):
            with self.assertRaises(ValueError):
                self.build(reviews=[pair._replace(claims=claims)])
        self.board.write_bytes(self.board.read_bytes()+b"\n")
        with self.assertRaisesRegex(ValueError, "stale"):
            self.build()

    def test_identity_isolation_and_duplicate_questions(self):
        q = self.pairs[0].question
        for field in ("project", "revision", "family", "topology", "parameters", "prompt"):
            value = q.parameters if field == "parameters" else " " + getattr(q, field).upper()
            with self.subTest(field=field), self.assertRaisesRegex(ValueError, "overlap"):
                self.build(sealed=[self.sealed._replace(**{field: value})])
        for opts in (dict(markers=[]), dict(sealed=[]), dict(reviews=self.pairs*2),
                     dict(sealed=[ai.circuit("ldo", 1, False)])):
            with self.assertRaises(ValueError):
                self.build(**opts)
        with self.assertRaisesRegex(ValueError, "contradictory"):
            self.build(reviews=[self.pairs[0], self.pairs[1]._replace(question=q)])
        with self.assertRaisesRegex(ValueError, "overlap"):
            self.build(sealed=[self.sealed._replace(parameters={"PIN": 1.0})])
        with self.assertRaisesRegex(ValueError, "Private marker"):
            self.build(reviews=[self.pair(5, change="worst\ncase")], markers=["worst case"])
        with self.assertRaisesRegex(ValueError, "Private marker"):
            self.build(reviews=[self.pair(5, change="Refer to PRIVATE-marker")])

    def test_synthetic_only_manifest_and_ratio(self):
        requests = [("buck", 7, False)]
        data = self.build(synthetic=requests)
        self.assertEqual(data.reviewed, self.build().reviewed)
        self.assertEqual(data, self.build(synthetic=requests))
        manifest = json.loads(data.manifest)
        self.assertEqual(manifest["sha256"], sha(data.synthetic))
        self.assertEqual(manifest["count"], 1)
        self.assertTrue(manifest["redistributable"])
        self.assertNotIn(b"trace", data.synthetic+data.manifest)
        row, = rows(data.synthetic)
        self.assertEqual(row.pop("sha256"), ai.digest(row))
        for opts in (dict(per_hundred=51), dict(per_hundred=49), dict(per_hundred=True),
                     dict(reviews=[]), dict(validation=["buck"]), dict(validation=["supply"])):
            with self.assertRaisesRegex(ValueError, "cap"):
                self.build(synthetic=requests, **opts)
        val = self.build(synthetic=requests, validation=["buck", "supply"])
        self.assertTrue(all(r["partition"] == "validation" for r in rows(val.synthetic+val.reviewed)))
        with self.assertRaisesRegex(ValueError, "descendant"):
            self.build(synthetic=requests, previous=manifest["descendants"])
        with self.assertRaisesRegex(ValueError, "descendant"):
            self.build(synthetic=requests*2)

    def test_no_synthetic_question_in_the_seal_or_human_rows(self):
        with self.assertRaisesRegex(ValueError, "human question"):
            self.build(sealed=[self.sealed._replace(source_kind="synthetic_verified")])
        first = self.pairs[0]
        with self.assertRaisesRegex(ValueError, "human question"):
            self.build(reviews=[first._replace(question=first.question._replace(source_kind="model"))])

    def test_synthetic_cannot_overlap_any_sealed_identity(self):
        case = ai.circuit("boost", 0, True)
        for opts in (dict(family="Boost"), dict(topology="BOOST"), dict(parameters=case["parameters"]),
                     dict(prompt=case["prompt"].upper())):
            with self.assertRaisesRegex(ValueError, "overlap"):
                self.build(synthetic=[("boost", 0, True)], sealed=[self.sealed._replace(**opts)])

    def compare(self, fit, **opts):
        cases = [ai.Evaluation(self.sealed._replace(prompt=group), "pass", group)
                 for group in ("earlier", "rare", "transfer")]
        args = self.options(cases=cases, prior=[], synthetic=[("clearance", 3, True)])
        del args["sealed"]
        return ai.compare(b"frozen", fit, **dict(args, **opts))

    def test_four_fits_same_base_no_answer_leakage(self):
        seen = []

        def fit(base, objective, data):
            # One batch update of a binary logit. The reference log odds are 2.
            self.assertEqual(base, b"frozen")
            seen.append((objective, len(rows(data))))
            delta = 0
            for row in rows(data):
                self.assertNotIn(row["prompt"], ("earlier", "rare", "transfer"))
                self.assertEqual("rejected" in row, objective == "dpo")
                if objective == "dpo":
                    margin, _ = ai.dpo(-1, -3, -1, -3, beta=1)
                    delta += 1/(1+math.exp(margin))
                else:
                    delta += 1/(1+math.exp(2))
            return lambda prompt: "pass" if prompt != "transfer" or delta > 1.2 else "unknown"

        report = self.compare(fit)
        self.assertTrue(report["eligible"])
        self.assertEqual(seen, [("sft", 2), ("sft", 3), ("dpo", 2), ("dpo", 3)])
        self.assertEqual(report["mixed_dpo_gain"], 1)
        self.assertEqual(report["mixed_synthetic_gain"], 1)
        self.assertEqual(report["synthetic_gain"], 0)
        self.assertEqual(report["dpo_gain"], 0)

    def test_kill_conditions(self):
        def fit(base, objective, data):
            return lambda q: "PRIVATE-MARKER" if q == "rare" else "pass"
        result = self.compare(fit)
        self.assertFalse(result["eligible"])
        self.assertEqual(set(result["failures"]), {"private marker", "no supervised gain", "skill loss"})
        for args in (dict(prior=["missing"]), dict(cases=[]), dict(synthetic=[])):
            with self.assertRaises(ValueError):
                self.compare(fit, **args)

    def test_overall_gain_cannot_hide_loss_on_an_earlier_family(self):
        def fit(base, objective, data):
            if objective == "dpo" and len(rows(data)) == 3:
                return lambda prompt: "unknown" if prompt == "earlier" else "pass"
            return lambda prompt: "pass" if prompt == "earlier" else "unknown"

        report = self.compare(fit)
        self.assertGreater(report["mixed_dpo_gain"], 0)
        self.assertEqual(report["failures"], ["skill loss"])
        self.assertFalse(report["eligible"])

    def test_revoke_during_fit(self):
        def revoke(*args):
            self.ledger.records.clear()
            return lambda q: "pass"
        with self.assertRaisesRegex(ValueError, "Unavailable"):
            self.compare(revoke)


class Physics(unittest.TestCase):
    def test_dpo_reference_margin_and_stability(self):
        self.assertEqual(ai.dpo(-1, -3, -2, -4), (0, math.log(2)))
        high, low_loss = ai.dpo(-1, -4, -2, -3, 0.5)
        low, high_loss = ai.dpo(-4, -1, -3, -2, 0.5)
        self.assertEqual((high, low), (1, -1))
        self.assertAlmostEqual(high_loss-low_loss, 1)
        self.assertEqual(ai.dpo(-10000, 0, 0, 0, 1)[1], 10000)
        for x in (0, -1, True, math.nan, math.inf):
            with self.assertRaises(ValueError):
                ai.dpo(-1, -2, -3, -4, x)
        with self.assertRaises(ValueError):
            ai.dpo(-1e308, 0, 0, -1e308)
        with self.assertRaises(ValueError):
            ai.dpo(0.5, 0, 0, 0)

    def test_all_families_and_counterexamples(self):
        self.assertEqual(len(set(ai.FAMILIES)), 17)
        with mock.patch.object(socket, "socket", side_effect=AssertionError("network")):
            for f in ai.FAMILIES:
                for fault in (False, True):
                    with self.subTest(family=f, fault=fault):
                        record = ai.circuit(f, 42, fault)
                        self.assertEqual(record, ai.circuit(f, 42, fault))
                        self.assertEqual(record["source_family"], f)
                        self.assertEqual(record["generation"], 1)
                        self.assertEqual(record["seed"], 42)
                        self.assertEqual(record["license"], "Apache-2.0")
                        self.assertTrue(record["redistributable"])
                        self.assertEqual(record["source_kind"], "synthetic_verified")
                        self.assertEqual(len(record["verifier_sha256"]), 64)
                        lo, hi = record["limits"]
                        self.assertEqual(lo <= record["value"] <= hi, not fault)
                        self.assertTrue(record["chosen"].startswith("refute" if fault else "accept"))
                        if os.environ.get("KR_ROUTER") and f not in (
                                "impedance", "clearance", "ldo", "buck", "boost"):
                            self.assertTrue(record["native"])

    def test_multiple_seeds_and_units(self):
        with mock.patch.dict(os.environ, KR_ROUTER=""):
            for f in ai.FAMILIES:
                for seed in (0, 1, 25, 2**32-1):
                    good = ai.circuit(f, seed, False)
                    bad = ai.circuit(f, seed, True)
                    self.assertNotEqual(good["parameters"], bad["parameters"])
                    self.assertNotEqual(good["value"], bad["value"])
            self.assertEqual(ai.circuit("kelvin", 0, False)["value"], 20)
            self.assertEqual(ai.circuit("impedance", 0, False)["value"], 50)
            self.assertEqual(ai.circuit("clearance", 0, True)["value"], 140)
            self.assertNotEqual(ai.circuit("rc_low", 0, False)["parameters"],
                                ai.circuit("rc_low", 1, False)["parameters"])

    def test_reject_bad_physics_verdict_or_native_result(self):
        for args in (("x", 1, False), ("buck", -1, False), ("ldo", 1, 1)):
            with self.assertRaises(ValueError):
                ai.circuit(*args)
        with mock.patch.object(ai, "_solve", return_value=2.99):
            with self.assertRaisesRegex(ValueError, "Physics"):
                ai.circuit("noninverting", 1, False)
        valid = ai._propose("clearance", 1, False)
        with mock.patch.object(ai, "_propose", return_value=valid):
            with self.assertRaisesRegex(ValueError, "verdict"):
                ai.circuit("clearance", 1, True)

        def disagree(command, **kwargs):
            deck = Path(command[2]).read_bytes()
            report = dict(engine="native", passed=True, convergence=dict(failures=0),
                          input_sha256=dict(deck=sha(deck)), analysis="op",
                          probes=[dict(node="out", samples=[[0, 0]])])
            return SimpleNamespace(stdout=json.dumps(report))

        with mock.patch.object(ai, "run_hidden", side_effect=disagree):
            with self.assertRaisesRegex(ValueError, "SPICE disagreement"):
                ai.circuit("loaded_divider", 0, False, router="hyperroute")


if __name__ == "__main__":
    unittest.main()
