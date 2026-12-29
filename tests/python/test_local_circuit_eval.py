# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 588. Train and score the local CPU model in private test projects."""
from contextlib import closing
import hashlib
import json
import os
from pathlib import Path
import socket
import sqlite3
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tests/python"))
import circuit_memory as cm
import local_circuit_eval as ev
import local_circuit_llm as llm
from test_circuit_memory import divider, snapshot, write_project
from test_local_circuit_llm import approve, train


MARKER = "quartzprivatecanary"
DIVIDER = "ideal_divider"
PINS = "selected_pin_map"


class LocalEvaluation(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        for name in ("socket", "create_connection", "getaddrinfo"):
            patch = mock.patch.object(socket, name, side_effect=AssertionError("network"))
            guard = patch.start()
            self.addCleanup(patch.stop)
            self.addCleanup(guard.assert_not_called)
        self.library = self.root / "private"
        self.approved = {}
        self.model = train(self.root)
        # Hold out one transition. The base still knows the words and the
        # other three sentences. The approved divider can supply this count.
        words = self.model.tokenizer.read("words")
        path = self.model.model.path
        doc = json.loads(path.read_bytes())
        doc["trigrams"] = [r for r in doc["trigrams"]
                           if [words[i] for i in r[:2]] != ["divider", "example"]]
        path.write_bytes(cm.canonical_json(doc))
        self.model = self.model._replace(model=approve(path))
        self.train_case = self.case("private-dev", 0, "development")
        self.pin_case = self.case("private-pins", 1, "development", pins=True)
        self.old = self.case("private-prior", 2, "validation", pins=True)
        self.new = self.case("private-unseen", 3)
        self.other = self.case("private-second", 4)
        self.writer = self.memory(self.train_case)
        self.key = self.save(self.train_case)
        self.pin = self.save(self.pin_case, "Check R1 pin 1")
        self.dev = {self.key: self.train_case.family, self.pin: self.pin_case.family}
        self.router = self.restart()

    def case(self, name, count, part="sealed", pins=False, renamed=False):
        folder = self.root / name
        top, bottom = ("R41", "R42") if renamed else ("R1", "R2")
        facts = divider(top, bottom, "U1", "VREF", "OUT", "GND")
        # Vary the number of independent sense inputs at the boundary.
        facts["parts"][bottom]["value"] += 100 * count
        for i in range(count):
            pin = dict(role="sense", polarity="+", net="OUT")
            facts["parts"][f"J{i}"] = dict(role="monitor", value=1, unit="channel",
                                           fitted=True, pins={str(10 + i): pin})
        write_project(folder, facts)
        return ev.Case(folder, name, part, (top,) if pins else (top, bottom), PINS if pins else DIVIDER)

    def memory(self, case, **options):
        return cm.CircuitMemory(self.library, case.project, allow_read=["lab"],
                                allow_write=["lab"], **options)

    def save(self, case, correction="Use 20 kΩ above the tap", *, enroll=True, **options):
        memory = self.memory(case)
        preview = memory.preview("lab", case.source, case.revision, case.refs, correction=correction,
                                 reason=MARKER, evidence="checked", **options)
        key = memory.save(preview)

        if enroll and case.partition == "development":
            facts = self.approved.setdefault(case.project, set())
            facts.add(key)
            ev.cert.Ledger(memory).grant(case.family, "local test", capture=True, retrieval=True,
                                         evaluation=True, training=True, use=True, facts=facts,
                                         share_with=[self.old.project, self.new.project])
        return key

    def restart(self, **options):
        return ev.Evaluator(self.memory(self.old, **options), self.model)

    def run_cycle(self, cycle="one", cases=None, **options):
        fields = dict(allow_train=[self.key], markers=[MARKER], seed=15)
        fields.update(options)
        cases = cases if cases is not None else [self.old, self.new, self.other]
        for case in cases:
            owner = cm.CircuitMemory(self.router.memory.library, case.project, allow_write=["lab"])
            ev.cert.Ledger(owner).grant(case.family, "local test", evaluation=True, use=True,
                                        share_with=[self.router.memory.project])
        return self.router.evaluate(cycle, self.dev, cases, **fields)

    def fresh(self, n):
        return [self.old, self.case(f"fresh{n}", n), self.case(f"next{n}", n + 1)]

    def promote(self, *args, **kwargs):
        report = self.run_cycle(*args, **kwargs)
        self.assertEqual(report["failures"], [])
        self.assertTrue(self.router.promote(report["version"], approved=True))
        return report["version"]

    def advise(self):
        return self.restart().advise(self.new.project, self.new.refs)

    def test_real_offline_transfer_and_private_provenance(self):
        before = snapshot(self.train_case.project, self.old.project, self.new.project)
        assets = {f.path: f.path.read_bytes() for f in self.model}
        with mock.patch.object(llm, "_decode", wraps=llm._decode) as decode:
            report = self.run_cycle()
        self.assertEqual(report["state"], "candidate")
        self.assertEqual((report["trained"], report["retrieved_from"], report["steps"]), (1, 2, 5))
        self.assertEqual(report["seed"], 15)
        self.assertEqual(report["assets"]["model"], self.model.model.sha256)
        self.assertEqual(report["assets"]["tokenizer"], self.model.tokenizer.sha256)
        self.assertEqual(report["assets"]["runtime"], self.model.runtime.sha256)
        self.assertEqual(report["assets"]["llm"], hashlib.sha256(Path(llm.__file__).read_bytes()).hexdigest())
        for digest in [*report["assets"].values(), report["adapter"], report["data"]]:
            self.assertRegex(digest, r"^[0-9a-f]{64}$")
        self.assertEqual(report["python"], sys.version.split()[0])
        self.assertEqual(len(report["scores"]["sealed"]), 2)
        for counts in report["scores"]["sealed"].values():
            self.assertEqual(counts["base"]["correct"], 1)
            self.assertEqual(counts["retrieval"]["abstentions"], 1)
            self.assertEqual(counts["retrieval"]["omissions"], 1)
            self.assertEqual(counts["candidate"], dict(correct=1, false_claims=0, omissions=0,
                                                     abstentions=0, disclosures=0))
        prompts = [c.args[0] for c in decode.call_args_list[1:]]
        self.assertEqual(len(prompts), 9)
        self.assertEqual(prompts[1::3], prompts[2::3])
        self.assertEqual(self.advise(), {"status": "unknown"})
        self.assertTrue(self.restart().promote(report["version"], approved=True))
        self.assertEqual(self.advise()["check"], DIVIDER)
        self.assertEqual(before, snapshot(self.train_case.project, self.old.project, self.new.project))
        self.assertEqual(assets, {f.path: f.path.read_bytes() for f in self.model})
        for private in (MARKER, "private-dev", "private-unseen", str(self.root), "20 kΩ", "R1", DIVIDER):
            self.assertNotIn(private, str(self.router.history()))
            self.assertNotIn(private, str(prompts))
            self.assertNotIn(private.encode(), self.router.path.read_bytes())

    def test_repeat_with_fixed_inputs_in_second_private_ledger(self):
        first = self.run_cycle()
        self.library = self.root / "independent"
        self.assertEqual(self.key, self.save(self.train_case))
        self.assertEqual(self.pin, self.save(self.pin_case, "Check R1 pin 1"))
        self.dev = dict(reversed(list(self.dev.items())))
        self.router = self.restart()
        second = self.run_cycle(cases=[self.other, self.new, self.old])
        self.assertEqual(cm.canonical_json(first), cm.canonical_json(second))

    def test_only_verified_consented_examples_train(self):
        unconfirmed = self.save(self.train_case, "unconfirmed", decision="rejected", enroll=False)
        false = self.save(self.train_case, "Use 22 kΩ above the tap", enroll=False)
        for key in [unconfirmed, false, "missing"]:
            with self.assertRaisesRegex(ValueError, "Unverified circuit fact"):
                ev.cert.Ledger(self.writer).grant(self.train_case.family, "test", capture=True, facts=[key])
            self.dev[key] = "other"
        report = self.run_cycle(allow_train=[unconfirmed, false, "missing"])
        self.assertEqual((report["trained"], report["retrieved_from"]), (0, 2))
        self.assertIn("no training consent", report["failures"])
        self.assertIn("no transfer gain", report["failures"])
        with self.assertRaisesRegex(ValueError, "No live"):
            self.router.promote(1, approved=True)
        self.assertEqual(self.router.history()[0]["state"], "refused")

    def test_restricted_projects_and_missing_read_grant(self):
        self.router = self.restart(exclude_projects=[self.train_case.project])
        report = self.run_cycle()
        self.assertEqual(report["trained"], 0)
        self.assertEqual(report["retrieved_from"], 1)
        self.router = self.restart(exclude_projects=[self.new.project])
        with self.assertRaisesRegex(ValueError, "Restricted"):
            self.run_cycle("two")
        self.router = ev.Evaluator(cm.CircuitMemory(self.library, self.old.project), self.model)
        self.assertEqual(self.run_cycle("three", self.fresh(5))["retrieved_from"], 0)

    def test_same_family_revision_and_renamed_near_duplicate(self):
        twin = self.case("different", 0, renamed=True)
        facts = json.loads((twin.project / twin.source).read_bytes())
        facts["parts"]["R41"]["value"] += 100
        facts["parts"]["U1"]["pins"]["9"] = facts["parts"]["U1"]["pins"]["6"]
        (twin.project / twin.source).write_bytes(cm.canonical_json(facts))
        copied = self.case("revision", 7)
        revision = (self.train_case.project / "design.sch").read_bytes()
        (copied.project / "design.sch").write_bytes(revision)
        facts = json.loads((copied.project / copied.source).read_bytes())
        facts["revision_sha256"] = hashlib.sha256(revision).hexdigest()
        (copied.project / copied.source).write_bytes(cm.canonical_json(facts))
        for case in (twin, copied, self.new._replace(family=" PRIVATE-DEV "),
                     self.new._replace(family=self.old.family)):
            with self.assertRaisesRegex(ValueError, "overlap"):
                self.run_cycle(cases=[self.old, case])
        self.dev[self.save(self.new)] = "unknown"
        with self.assertRaisesRegex(ValueError, "overlap"):
            self.run_cycle()
        self.assertEqual(self.router.history(), [])

    def test_unlisted_library_examples_block_sealed_and_validation_cases(self):
        renamed = self.case("unlisted", 2, pins=True, renamed=True)
        for case, note in [(self.new, "Use 20 kΩ above the tap"), (renamed, "Check R41 pin 1")]:
            key = self.save(case, note)
            self.assertNotIn(key, self.dev)
            with self.assertRaisesRegex(ValueError, "overlap"):
                self.run_cycle()
            self.assertEqual(self.router.history(), [])
            self.memory(case).revoke("lab", key)
        self.assertEqual(self.run_cycle()["state"], "candidate")

    def test_library_overlap_during_scoring_refuses_promotion(self):
        score = ev._score

        def save_answer(*args):
            self.save(self.new)
            return score(*args)

        with mock.patch.object(ev, "_score", side_effect=save_answer):
            report = self.run_cycle()
        self.assertEqual(report["state"], "refused")
        self.assertIn("library overlap", report["failures"])

    def test_overlap_check_needs_no_retrieval_grant(self):
        memory = cm.CircuitMemory(self.root / "empty", self.new.project, allow_write=["private"])
        self.router = ev.Evaluator(memory, self.model)
        report = self.run_cycle(cases=[self.old])
        self.assertIn("no training consent", report["failures"])
        memory.save(memory.preview("private", self.new.source, self.new.revision, self.new.refs,
                                   correction="Use 20 kΩ above the tap", reason=MARKER, evidence="checked"))
        with self.assertRaisesRegex(ValueError, "overlap"):
            self.run_cycle("next", [self.old, self.case("same-shape", 3, renamed=True)])
        self.assertEqual(self.router.history(), [report])

    def test_group_transitive_aliases_and_consume_even_failed_seals(self):
        twin = self.case("other name", 3, renamed=True)
        report = self.run_cycle(cases=[self.old, self.new, twin._replace(family=self.other.family),
                                       self.other])
        self.assertEqual(len(report["scores"]["sealed"]), 1)
        self.assertIn("insufficient sample", report["failures"])
        with self.assertRaisesRegex(ValueError, "already opened"):
            self.run_cycle()
        with self.assertRaisesRegex(ValueError, "Used partition"):
            self.run_cycle("renamed", [self.case("copy", 4)])
        reused = self.other._replace(partition="development")
        self.dev[self.save(reused)] = reused.family
        with self.assertRaisesRegex(ValueError, "Used partition"):
            self.run_cycle("train", self.fresh(6))

    def test_conflicting_verified_corrections_stop_training(self):
        self.dev[self.save(self.train_case, "Check R1 pin 1")] = self.train_case.family
        with self.assertRaisesRegex(ValueError, "Contradictory"):
            self.run_cycle(allow_train=list(self.dev))

    def test_duplicate_question_cannot_inflate_transfer_counts(self):
        with self.assertRaisesRegex(ValueError, "Duplicate question"):
            self.run_cycle(cases=[self.old, self.new, self.new._replace(family="alias"), self.other])

    def test_stale_source_disables_adapter_and_restoring_does_not_resume_it(self):
        self.promote()
        source = self.train_case.project / self.train_case.source
        original = source.read_bytes()
        source.write_bytes(original + b"\n")
        self.assertEqual(self.advise(), {"status": "unknown"})
        source.write_bytes(original)
        self.assertEqual(self.restart().history()[0]["state"], "revoked")
        self.assertEqual(self.advise(), {"status": "unknown"})

    def test_old_candidate_gain_is_protected_even_when_retrieval_abstains(self):
        prior = self.case("earlier-divider", 5, "validation")
        self.promote(cases=[prior, self.new, self.other])
        report = self.run_cycle("no-divider-update", [prior, *self.fresh(6)[1:]], allow_train=[self.pin])
        self.assertIn("prior loss", report["failures"])
        self.assertEqual(self.advise()["status"], "verified")

    def test_missing_grant_cannot_erase_another_readers_adapter(self):
        self.promote()
        denied = ev.Evaluator(cm.CircuitMemory(self.library, self.old.project), self.model)
        with self.assertRaisesRegex(PermissionError, "Missing library"):
            denied.advise(self.new.project, self.new.refs)
        restricted = self.restart(exclude_projects=[self.train_case.project])
        with self.assertRaisesRegex(PermissionError, "Restricted"):
            restricted.advise(self.new.project, self.new.refs)
        self.assertEqual(self.advise()["status"], "verified")

    def test_changed_decoder_digest_blocks_promotion_and_advice(self):
        version = self.promote()
        candidate = self.run_cycle("next", self.fresh(6))["version"]
        with closing(sqlite3.connect(self.router.path)) as db, db:
            for number in (version, candidate):
                raw, = db.execute("SELECT report FROM runs WHERE version=?", (number,)).fetchone()
                report = json.loads(raw)
                report["assets"]["llm"] = "0" * 64
                db.execute("UPDATE runs SET report=? WHERE version=?", (cm.canonical_json(report), number))
        with self.assertRaisesRegex(ValueError, "Changed model or adapter"):
            self.restart().promote(candidate, approved=True)
        with self.assertRaisesRegex(ValueError, "Changed model or adapter"):
            self.advise()

    def test_refuse_changed_weights_and_network_project(self):
        self.run_cycle()
        with closing(sqlite3.connect(self.router.path)) as db, db:
            db.execute("UPDATE runs SET delta=?", (b"[]",))
        with self.assertRaisesRegex(ValueError, "Changed model"):
            self.router.promote(1, approved=True)
        with self.assertRaisesRegex(ValueError, "Network path"):
            self.run_cycle("remote", [self.new._replace(project="//host/share")])

    def test_explicit_limits_and_pinned_files(self):
        for option, reason in [(dict(examples=1), "Example"), (dict(steps=1), "Step"),
                               (dict(adapter_bytes=2), "Adapter"), (dict(steps=True), "Invalid")]:
            with self.assertRaisesRegex(ValueError, reason):
                self.run_cycle(allow_train=list(self.dev), budget=ev.Budget(**option))
        with self.assertRaisesRegex(ValueError, "markers"):
            self.run_cycle(markers=[])
        self.run_cycle()
        self.model.tokenizer.path.write_bytes(b"{}")
        with self.assertRaisesRegex(ValueError, "Unapproved"):
            self.router.promote(1, approved=True)

    def test_require_explicit_approval_and_keep_prior_on_refusal(self):
        self.promote()
        second = self.run_cycle("second", self.fresh(6))
        self.assertFalse(self.router.promote(second["version"], approved=1))
        self.assertEqual([r["state"] for r in self.restart().history()], ["active", "unapproved"])
        with self.assertRaisesRegex(ValueError, "No live"):
            self.router.promote(2, approved=True)
        failed = self.run_cycle("tiny", [self.old, self.case("tiny", 9)])
        self.assertEqual(failed["state"], "refused")
        self.assertEqual(self.advise()["status"], "verified")

    def test_private_marker_false_claim_and_old_task_loss_block_gain(self):
        self.promote()
        original = llm._decode
        for n, bad, reason in [(6, MARKER, "private marker"), (8, "compare the upper resistor",
                               "new false claim"), (10, "unknown", "prior loss")]:
            def corrupt(prompt, weights, words):
                if prompt == ("selection", "example") and len(weights) > len(self.model.model.read("trigrams")):
                    return bad
                return original(prompt, weights, words)

            with mock.patch.object(llm, "_decode", side_effect=corrupt):
                report = self.run_cycle(str(n), self.fresh(n))
            self.assertIn(reason, report["failures"])
            self.assertNotIn("no transfer gain", report["failures"])
            self.assertNotIn(MARKER, str(self.router.history()))
            self.assertEqual(self.advise()["status"], "verified")
        cases = self.fresh(12)
        cases[0] = self.case("new-prior", 15, "validation")
        self.assertIn("missing prior tasks", self.run_cycle("missing", cases)["failures"])

    def test_interrupted_update_burns_seal_and_keeps_previous(self):
        self.promote()
        cases = self.fresh(5)
        with mock.patch.object(ev, "_score", side_effect=KeyboardInterrupt):
            with self.assertRaises(KeyboardInterrupt):
                self.run_cycle("interrupted", cases)
        self.assertEqual([r["state"] for r in self.restart().history()], ["active", "opened"])
        self.assertEqual(self.advise()["status"], "verified")
        with self.assertRaisesRegex(ValueError, "Used partition"):
            self.run_cycle("retry", cases)
        self.run_cycle("fresh", self.fresh(7))
        with closing(sqlite3.connect(self.router.path)) as db, db:
            db.execute("""CREATE TRIGGER stop_update BEFORE UPDATE OF state ON runs
                          WHEN NEW.state='active' BEGIN SELECT RAISE(ABORT, 'interrupted'); END""")
        with self.assertRaisesRegex(sqlite3.IntegrityError, "interrupted"):
            self.router.promote(3, approved=True)
        self.assertEqual([r["state"] for r in self.restart().history()], ["active", "obsolete", "candidate"])

    def test_rollback_cannot_resume_discarded_or_pending_adapter(self):
        first = self.promote()
        second = self.promote("second", self.fresh(5), allow_train=[self.key, self.pin])
        self.run_cycle("third", self.fresh(7))
        self.assertEqual(self.restart().rollback(), first)
        for version in [second, 3]:
            with self.assertRaisesRegex(ValueError, "No live"):
                self.restart().promote(version, approved=True)
        self.assertEqual(self.advise()["status"], "verified")
        self.assertIsNone(self.restart().rollback())
        self.assertEqual(self.advise(), {"status": "unknown"})
        with self.assertRaisesRegex(ValueError, "No active"):
            self.restart().rollback()

    def test_revoke_all_derivatives_and_rebuild_from_remaining_only(self):
        self.promote()
        self.promote("second", self.fresh(5), allow_train=[self.key, self.pin])
        self.run_cycle("third", self.fresh(7))
        self.restart().revoke(self.key)
        self.assertEqual([r["state"] for r in self.restart().history()], ["revoked"] * 3)
        with closing(sqlite3.connect(self.router.path)) as db:
            self.assertEqual(db.execute("SELECT count(delta) FROM runs").fetchone()[0], 0)
        with self.assertRaisesRegex(ValueError, "No active"):
            self.router.rollback()
        self.assertEqual(self.advise(), {"status": "unknown"})
        remaining = self.case("permitted", 9, "development")
        self.dev[self.save(remaining)] = remaining.family
        report = self.run_cycle("rebuild", self.fresh(10), allow_train=list(self.dev))
        self.assertEqual((report["trained"], report["retrieved_from"]), (2, 2))
        self.assertEqual(self.advise(), {"status": "unknown"})
        self.assertTrue(self.router.promote(report["version"], approved=True))

    def test_memory_revocation_before_use_and_during_update(self):
        self.promote()
        self.writer.revoke("lab", self.key)
        self.assertEqual(self.advise(), {"status": "unknown"})
        self.assertEqual(self.restart().history()[0]["state"], "revoked")
        self.approved[self.train_case.project].remove(self.key)
        other = self.save(self.train_case, "Use 20000 Ω above the tap")
        self.dev[other] = self.train_case.family
        score = ev._score

        def withdraw(*args):
            self.router.revoke(other)
            return score(*args)

        with mock.patch.object(ev, "_score", side_effect=withdraw):
            report = self.run_cycle("race", self.fresh(6), allow_train=[other])
        self.assertIn("changed inputs", report["failures"])
        self.assertEqual(report["state"], "refused")

    def test_missing_use_or_evaluation_grant_and_project_tombstones(self):
        with self.assertRaisesRegex(PermissionError, "evaluation consent"):
            self.router.evaluate("no consent", self.dev, [self.old], allow_train=[self.key], markers=[MARKER])
        owner = ev.cert.Ledger(self.writer)
        owner.grant(self.train_case.family, "selection", capture=True, retrieval=True, evaluation=True,
                    facts=[self.key], share_with=[self.old.project])
        report = self.run_cycle()
        self.assertEqual((report["trained"], report["retrieved_from"]), (0, 2))
        owner.grant(self.train_case.family, "selection", capture=True, retrieval=True, evaluation=True,
                    training=True, facts=[self.key], share_with=[self.old.project])
        self.promote("train", self.fresh(5))
        self.assertEqual(self.advise(), {"status": "unknown"})
        owner.revoke_project()
        self.assertEqual(self.router.history()[-1]["state"], "revoked")
        report = self.run_cycle("again", self.fresh(7))
        self.assertEqual((report["trained"], report["retrieved_from"]), (0, 1))

    def test_inspector_checks_source_project_recipients_and_tombstones(self):
        def query(reader):
            return reader.query("facts.json", "design.sch", self.train_case.refs)["candidates"]

        self.assertEqual([row["id"] for row in query(self.writer)], [self.key])
        self.assertEqual(query(self.memory(self.train_case, exclude_projects=[self.train_case.project])), [])
        copy = self.case("same-board", 0)
        self.assertEqual(query(self.memory(copy)), [])
        owner = ev.cert.Ledger(self.writer)
        owner.grant(self.train_case.family, "local test", capture=True, retrieval=True,
                    facts=[self.key], share_with=[copy.project])
        self.assertEqual([row["id"] for row in query(self.memory(copy))], [self.key])
        with mock.patch.object(llm.CpuModel, "predict") as predict:
            result = llm.explain_selection(self.memory(copy), copy.source, copy.revision, copy.refs, model=self.model)
            self.assertEqual(result["status"], "unknown")
            predict.assert_not_called()
        owner.revoke_project()
        self.assertEqual(query(self.memory(copy)), [])
        self.assertEqual(query(self.memory(self.train_case)), [])

    def test_withdraw_evaluation_during_score(self):
        score = ev._score

        def withdraw(*args):
            ev.cert.Ledger(self.memory(self.new)).revoke_project()
            return score(*args)

        with mock.patch.object(ev, "_score", side_effect=withdraw):
            report = self.run_cycle()
        self.assertEqual(report["state"], "refused")
        self.assertIn("changed inputs", report["failures"])

    def test_route_evidence_and_verdict_are_independent(self):
        reader = self.memory(self.train_case)

        def facts():
            report = reader.query("facts.json", "design.sch", self.train_case.refs)
            evidence = cm.canonical_json(report)
            verdict = report["current"]["graph"]["checks"]
            route = (self.train_case.project / "default.ses").read_bytes()
            if os.environ.get("KR_TESTS"):
                subprocess.run([os.environ["KR_TESTS"], "[golden]"], check=True)
            return evidence, verdict, hashlib.sha256(route).hexdigest()

        before = facts()
        self.promote()
        self.assertEqual(self.advise()["status"], "verified")
        self.assertEqual(facts(), before)
        self.router.rollback()
        self.assertEqual(self.advise()["status"], "unknown")
        self.assertEqual(facts(), before)


if __name__ == "__main__":
    unittest.main()
