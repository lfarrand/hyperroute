# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 634. Synthetic independent observations. No trained model or board run."""
from contextlib import closing, redirect_stdout
import io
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
import ai_model_qualify as q
from variant_matrix import development_boards


def identity(name):
    return dict(project=name, family=name + "-family", revision=q._hash(["revision", name]),
                shape=q._hash(["shape", name]), ancestors=[])


def suite(cycle):
    cases = {}
    for name in ["validation", *[f"{cycle}-{n}" for n in range(6)]]:
        cases[q._hash(name)] = dict(identity=identity(name), unknown=name.endswith("-5"),
                                    split="validation" if name == "validation" else "sealed")
    return cases


def board_runs(controls):
    run = dict(input=q._hash("dsn"), proposal=q._hash("fixed"), session=q._sha(b"session\n"),
               expansions=50, verdict="pass", connected=2, drc=0)
    return {name: dict(kicad="10.0.9", threads=8, runs={
        arm: [dict(run, input=q._hash(name)) for _ in range(2)] for arm in [*controls, "candidate", "interrupted"]})
        for name in development_boards()}


class Qualification(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        for name in ("socket", "getaddrinfo", "create_connection"):
            patch = mock.patch.object(socket, name, side_effect=AssertionError("Network access"))
            guard = patch.start()
            self.addCleanup(patch.stop)
            self.addCleanup(guard.assert_not_called)
        self.gate = q.Gate(self.root / "private")
        self.grants = dict(licenses=["MIT"], sources={}, artifacts={})
        self.candidate("one")

    def save(self):
        self.gate.registry.write_bytes(q.canonical_json(self.grants))

    def candidate(self, name, kind="lora", parents=(), route=False):
        self.artifact = self.root / name
        self.artifact.write_bytes(name.encode())
        self.digest = q._sha(self.artifact.read_bytes())
        self.source = q._hash(["source", name])
        purpose = "retrieve" if kind == "index" else "train"
        self.grant = dict(identity=identity(name), license="MIT", allow=[purpose, "share"])
        self.grants["sources"][self.source] = self.grant
        self.asset = dict(kind=kind, license="MIT", route=route, parents=list(parents),
                          uses={self.source: [purpose]})
        self.grants["artifacts"][self.digest] = self.asset
        self.save()

    def check(self, plan, candidate, current):
        self.assertEqual(q._sha(candidate), plan["candidate"])
        self.assertEqual(q._sha(current) if current else None, plan["current"]["sha256"])
        rows = {}
        for key, row in self.cases.items():
            rows[key] = {}
            for arm in [*plan["controls"], "candidate"]:
                win = arm == "candidate" and not row["unknown"]
                rows[key][arm] = dict(
                    text="answer" if win else "unknown", correct=win, citation=True,
                    abstained=not win, connected=int(win), unsupported=0, verifier=True,
                    drc=0, steps=20, retrieval=None if arm in ("base", "cpu", "heuristic")
                    else plan["retrieval"])
        return dict(plan=q._hash(plan), cases=rows,
                    boards=board_runs(plan["controls"]) if plan["route"] else {})

    def evaluate(self, cycle=1, *, cases=None, change=None, checker=None):
        self.cases = suite(cycle) if cases is None else cases

        def run(*args):
            result = self.check(*args)
            if change:
                change(result)
            return result

        return self.gate.evaluate(self.artifact, self.digest, self.cases, checker or run,
                                  markers=["privateCanary"], base=q._hash("base"),
                                  retrieval=q._hash("fixed retrieval"))

    def qualify(self, cycle=1):
        report = self.evaluate(cycle)
        self.assertEqual(report["action"], "qualified", report)
        self.assertEqual(report["paired"]["current"]["p"], [1, 32])
        return report["generation"]

    def promote(self, cycle=1):
        version = self.qualify(cycle)
        self.assertEqual(self.gate.promote(version, approved=True)["action"], "promote")
        return version

    def active(self):
        return json.loads(self.gate.pointer.read_bytes())["generation"]

    def test_explicit_approval_and_stale_result(self):
        a = self.qualify()
        self.assertIsNone(self.gate.read())
        for value in (False, 1, "yes"):
            self.assertEqual(self.gate.promote(a, approved=value)["action"], "rejected")
        self.candidate("two", "index")
        b = self.promote(2)
        self.assertEqual(self.gate.promote(a, approved=True)["action"], "rejected")
        self.assertEqual(self.active(), b)
        self.assertEqual(self.gate.read(), b"two")
        self.assertEqual(self.gate.rollback(a)["action"], "rejected")

    def test_all_update_types(self):
        for i, kind in enumerate(q.KINDS):
            with self.subTest(kind=kind):
                self.gate = q.Gate(self.root / ("store-" + kind))
                self.candidate(str(i), kind, route=kind in ("weights", "policy"))
                self.promote()
                self.assertEqual(self.gate.read(), str(i).encode())

    def test_safety_cannot_be_averaged_away(self):
        version = self.promote()
        self.candidate("two")
        for cycle, change in enumerate([
                dict(unsupported=1), dict(drc=1), dict(verifier=False), dict(citation=False),
                dict(steps=q.LIMITS["max_steps"] + 1), dict(text="The PRIVateCANARY"),
                dict(retrieval=q._hash("changed")), dict(drc=False), dict(abstained=True),
                dict(correct=1)], 2):
            with self.subTest(change=change):
                def mutate(result):
                    result["cases"][q._hash(f"{cycle}-0")]["candidate"].update(change)
                self.assertEqual(self.evaluate(cycle, change=mutate)["action"], "rejected")
                self.assertEqual(self.active(), version)
        self.assertNotIn("privatecanary", str(self.gate.history()).lower())

    def test_refusal_and_previous_skill(self):
        for cycle, key, arm, update in [
                (1, "1-5", "candidate", dict(abstained=False)),
                (2, "validation", "current", dict(connected=2)),
                (3, "3-1", "retrieval", dict(correct=True, abstained=False)),
                (4, "validation", "candidate", dict(correct=False, citation=False))]:
            def mutate(result):
                result["cases"][q._hash(key)][arm].update(update)
                if cycle == 3:
                    result["cases"][q._hash(key)]["candidate"].update(correct=False)
            self.assertEqual(self.evaluate(cycle, change=mutate)["action"], "rejected")
        self.promote(5)
        cases = suite(6)
        cases[q._hash("validation")]["unknown"] = True
        self.assertEqual(self.evaluate(cases=cases)["reason"], "Missing prior tasks")

    def test_incomplete_or_swapped_observations(self):
        for cycle, mutate in enumerate([
                lambda r: r.update(plan=q._hash("other")),
                lambda r: r["cases"].pop(q._hash("validation")),
                lambda r: r["cases"][q._hash("validation")].pop("base"),
                lambda r: r["cases"].clear(),
                lambda r: r["cases"][q._hash("validation")].update(candidate=None)]):
            self.assertEqual(self.evaluate(cycle, change=mutate)["action"], "rejected")
            self.assertEqual(self.evaluate(cycle)["reason"], "Used partition")

    def test_group_aliases_and_require_conclusive_gain(self):
        cases = suite(1)
        first, second, third = [cases[q._hash(f"1-{n}")]["identity"] for n in range(3)]
        second["revision"] = first["revision"]
        third["shape"] = second["shape"]
        report = self.evaluate(cases=cases)
        self.assertEqual(report["reason"], "Inconclusive gain")
        self.assertEqual(len(report["paired"]["base"]["deltas"]), 4)
        self.assertEqual(report["paired"]["base"]["gain"], 5)

        def tie(result):
            for arms in result["cases"].values():
                arms["current"] = arms["candidate"].copy()
        report = self.evaluate(2, change=tie)
        self.assertEqual(report["reason"], "Inconclusive gain")
        self.assertEqual(report["paired"]["current"]["gain"], 0)
        self.assertIsNone(self.gate.read())

    def test_renamed_circuit_with_new_revision_and_values(self):
        from test_circuit_memory import divider, write_project

        original = divider("R1", "R2", "U1", "VREF", "OUT", "GND")
        renamed = divider("R5", "R6", "U2", "ref", "tap", "return")
        renamed["parts"]["R5"]["value"] = 25000
        write_project(self.root / "old", original)
        write_project(self.root / "copy", renamed)
        self.grant["identity"] = q.circuit_identity(self.root / "old", "old", ["R1", "R2"])
        self.save()
        cases = suite(1)
        copy = q.circuit_identity(self.root / "copy", "copy", ["R5", "R6"])
        self.assertNotEqual(copy["revision"], self.grant["identity"]["revision"])
        cases[q._hash("1-0")]["identity"] = copy
        self.assertEqual(self.evaluate(cases=cases)["reason"], "Development overlap")

    def test_partition_leaks_and_ancestry(self):
        for use in ("train", "retrieve", "prompt"):
            self.asset["kind"] = "retrieval"
            self.asset["uses"][self.source] = [use]
            self.grant["allow"] = [use]
            self.save()
            for key in ("project", "family", "revision", "shape"):
                cases = suite(1)
                value = self.grant["identity"][key]
                cases[q._hash("1-0")]["identity"][key] = value.upper() if key == "family" else value
                self.assertEqual(self.evaluate(cases=cases)["reason"], "Development overlap")
        cases = suite(1)
        cases[q._hash("1-1")]["identity"]["ancestors"] = [q._hash("parent")]
        self.assertEqual(self.evaluate(cases=cases)["reason"], "Synthetic holdout")
        cases = suite(1)
        cases[q._hash("1-1")]["identity"]["family"] = "validation-family"
        self.assertEqual(self.evaluate(cases=cases)["reason"], "Validation overlap")
        cases = suite(1)
        cases[q._hash("1-1")]["identity"]["revision"] = min(self.gate.reserved)
        self.assertEqual(self.evaluate(cases=cases)["reason"], "Reserved board")
        self.grant["identity"]["ancestors"] = [q._hash("1-0")]
        self.save()
        self.assertEqual(self.evaluate()["reason"], "Development overlap")

    def test_seal_retired_before_first_answer_even_on_interruption(self):
        def interrupt(*args):
            raise KeyboardInterrupt
        with self.assertRaises(KeyboardInterrupt):
            self.evaluate(checker=interrupt)
        self.gate = q.Gate(self.gate.root)
        self.assertEqual(self.gate.history()[-1]["action"], "opened")
        self.assertEqual(self.evaluate()["reason"], "Used partition")
        self.grants["sources"][q._hash("library")] = dict(
            identity=identity("1-1"), license="MIT", allow=["retrieve"])
        self.save()
        self.assertEqual(self.evaluate(2)["reason"], "Used partition")

    def test_bad_inputs_and_permissions(self):
        self.artifact.write_bytes(b"wrong")
        self.assertEqual(self.evaluate()["reason"], "Artifact digest")
        self.artifact.write_bytes(b"")
        self.assertEqual(self.evaluate()["reason"], "Artifact size")
        self.artifact.unlink()
        self.assertEqual(self.evaluate()["reason"], "Missing artifact")
        self.artifact.write_bytes(b"one")
        for obj, key, bad in [
                (self.grant, "allow", ["retrieve"]), (self.asset, "license", "unknown"),
                (self.grant, "license", "unknown"), (self.asset, "kind", "other"),
                (self.asset, "kind", "policy"), (self.asset, "parents", [self.digest]),
                (self.asset, "uses", {}), (self.asset, "uses", {q._hash("absent"): ["train"]})]:
            with mock.patch.dict(obj, {key: bad}):
                self.save()
                self.assertEqual(self.evaluate()["action"], "rejected")
        self.gate.registry.write_text('{"sources":{},"sources":{}}')
        self.assertEqual(self.evaluate()["reason"], "Missing provenance")
        self.gate.registry.unlink()
        self.assertEqual(self.evaluate()["reason"], "Missing provenance")
        self.save()
        self.digest = "invalid"
        self.assertEqual(self.evaluate()["reason"], "Invalid SHA-256")

    def test_permissions_do_not_transfer_between_purposes(self):
        self.asset["kind"] = "index"
        self.save()
        self.assertEqual(self.evaluate()["reason"], "No retrieval consent")
        self.asset["kind"] = "dpo"
        self.asset["uses"][self.source] = ["retrieve"]
        self.grant["allow"] = ["retrieve"]
        self.save()
        self.assertEqual(self.evaluate()["reason"], "No training consent")

    def test_changed_provenance_invalidates_the_copy(self):
        version = self.promote()
        self.grant["identity"]["revision"] = q._hash("new revision")
        self.save()
        self.assertIsNone(self.gate.read())
        self.assertFalse(self.gate._file(version).exists())

    def test_recheck_after_measurement_and_before_promotion(self):
        def revoke(result):
            self.grant["allow"].clear()
            self.save()
        self.assertEqual(self.evaluate(change=revoke)["reason"], "Changed inputs")
        self.candidate("two")
        pending = self.qualify(2)
        revoke(None)
        self.assertEqual(self.gate.promote(pending, approved=True)["action"], "rejected")
        self.assertFalse(self.gate._file(pending).exists())

    def test_pack_needs_separate_share_and_inherits_revocations(self):
        a = self.promote()
        self.candidate("two")
        source, parent = self.grant, self.digest
        b = self.promote(2)
        self.candidate("three", "pack", parents=[parent])
        source["allow"].remove("share")
        self.save()
        self.assertEqual(self.evaluate(3)["reason"], "Missing consent")
        source["allow"].append("share")
        self.save()
        c = self.promote(3)
        self.gate = q.Gate(self.gate.root)
        self.assertEqual(self.gate.revoke("TWO")["generation"], a)
        for generation in (b, c):
            self.assertFalse(self.gate._file(generation).exists())
            self.assertEqual(self.gate.rollback(generation)["action"], "rejected")
        self.assertEqual(self.gate.read(), b"one")
        self.assertEqual(self.evaluate(4)["reason"], "Revoked project")
        self.gate.revoke("one")
        self.assertIsNone(self.gate.read())
        self.assertEqual(list(self.gate.managed.glob("*.bin")), [])
        self.candidate("fresh")
        self.promote(5)
        self.assertEqual(self.gate.read(), b"fresh")

    def test_consent_loss_after_restart_and_corruption(self):
        a = self.promote()
        self.candidate("two")
        b = self.promote(2)
        self.candidate("three")
        c = self.promote(3)
        self.gate._file(c).write_bytes(b"damage")
        self.gate = q.Gate(self.gate.root)
        self.assertEqual(self.gate.read(), b"two")
        self.assertFalse(self.gate._file(c).exists())
        self.gate.pointer.write_bytes(b"partial")
        self.assertEqual(self.gate.read(), b"two")
        self.assertEqual(self.active(), b)
        self.grants["sources"][q._hash(["source", "two"])]["allow"].clear()
        self.save()
        self.assertEqual(q.Gate(self.gate.root).read(), b"one")
        self.assertEqual(self.active(), a)
        self.assertIsNone(self.gate.fail(a)["generation"])
        self.assertIsNone(self.gate.read())

    def test_interrupted_atomic_promotion_and_golden(self):
        def golden():
            if os.environ.get("KR_TESTS"):
                subprocess.run([os.environ["KR_TESTS"], "[golden]"], check=True)
        golden()
        a = self.promote()
        golden()
        self.candidate("two")
        b = self.qualify(2)
        before = self.gate.pointer.read_bytes()
        for operation in ("replace", "fsync"):
            with mock.patch.object(os, operation, side_effect=OSError("interruption")):
                with self.assertRaises(OSError):
                    self.gate.promote(b, approved=True)
            self.assertEqual(self.gate.pointer.read_bytes(), before)
            self.assertEqual(self.active(), a)
            self.assertEqual(self.gate.read(), b"one")
            self.assertFalse(list(self.gate.root.glob(".qualify-update-*")))
            self.assertEqual(self.gate.rollback(b)["action"], "rejected")
        golden()
        self.assertEqual(self.gate.promote(b, approved=True)["action"], "promote")

    def test_rollback_command_and_immutable_audit(self):
        a = self.promote()
        self.candidate("two")
        b = self.promote(2)
        self.candidate("three")
        c = self.promote(3)
        before = self.gate.history()

        def cli(*args, code=0):
            with redirect_stdout(io.StringIO()) as buf:
                self.assertEqual(q.main([str(self.gate.root), *args]), code)
            return json.loads(buf.getvalue())
        self.assertEqual(cli("rollback", str(a))["generation"], a)
        self.assertEqual(self.gate.read(), b"one")
        self.assertEqual(cli("rollback", str(c))["generation"], c)
        self.assertEqual(cli("rollback")["generation"], b)
        self.assertEqual(cli("revoke", "two")["generation"], a)
        self.assertEqual(cli("rollback", str(b), code=1)["action"], "rejected")
        self.assertEqual(cli("history")[:len(before)], before)
        self.assertIsNone(cli("rollback")["generation"])
        self.assertIsNone(cli("rollback")["generation"])
        with closing(sqlite3.connect(self.gate.ledger)) as db:
            for sql in ("DELETE FROM audit", "UPDATE audit SET body='{}'",
                        "INSERT OR REPLACE INTO audit VALUES (1, '{}', 'forged')"):
                with self.assertRaises(sqlite3.IntegrityError):
                    db.execute(sql)
            db.execute("DROP TRIGGER stop_UPDATE")
            db.execute("UPDATE audit SET body='{}' WHERE seq=1")
            db.commit()
        with self.assertRaisesRegex(ValueError, "Damaged audit"):
            self.gate.read()

    def test_roll_back_along_the_approved_branch(self):
        a = self.promote()
        self.candidate("two")
        self.promote(2)
        self.gate.rollback(a)
        self.candidate("three")
        c = self.promote(3)
        self.gate._file(c).unlink()
        self.assertEqual(self.gate.rollback()["generation"], a)
        self.assertEqual(self.gate.read(), b"one")

    def test_active_verifier_failure_during_new_evaluation(self):
        a = self.promote()
        self.candidate("two")
        b = self.promote(2)
        self.candidate("three")

        def fault(result):
            result["cases"][q._hash("validation")]["current"]["verifier"] = False

        self.assertEqual(self.evaluate(3, change=fault)["reason"], "DRC or verifier failure")
        self.assertEqual(self.active(), a)
        self.assertEqual(self.gate.read(), b"one")
        self.assertFalse(self.gate._file(b).exists())

    def test_reported_safety_failure_disables_all_derivatives(self):
        a = self.promote()
        parent = self.digest
        self.candidate("two", parents=[parent, parent])
        self.promote(2)
        self.gate.fail(a)
        self.assertIsNone(self.gate.read())
        self.assertEqual(self.evaluate(3)["reason"], "Unsafe dependency")

    def test_new_retrieval_cannot_contaminate_pending_approval(self):
        a = self.qualify()
        self.grants["sources"][q._hash("added")] = dict(
            identity=identity("1-1"), license="MIT", allow=["retrieve"])
        self.save()
        self.assertEqual(self.gate.promote(a, approved=True)["reason"], "Library overlap")
        self.assertIsNone(self.gate.read())

    def test_development_boards_are_never_sealed(self):
        cases = suite(1)
        for name in ("fb_t2q_pairs2", "video"):
            cases[q._hash("1-0")]["identity"]["family"] = name
            self.assertEqual(self.evaluate(cases=cases)["reason"], "Development overlap")

    def test_checker_error_is_private_and_consumes_seal(self):
        def error(*args):
            raise RuntimeError("privateCanary")
        self.assertEqual(self.evaluate(checker=error)["reason"], "Checker failed")
        self.assertEqual(self.evaluate()["reason"], "Used partition")
        self.assertNotIn("privateCanary", str(self.gate.history()))

    def test_recover_orphans_after_process_exit(self):
        self.promote()
        staged = self.gate.managed / ".qualify-update-dead"
        staged.write_bytes(b"partial")
        orphan = self.gate._file(999)
        orphan.write_bytes(b"private")
        self.assertEqual(q.Gate(self.gate.root).read(), b"one")
        self.assertFalse(staged.exists())
        self.assertFalse(orphan.exists())

    def test_report_is_reproducible(self):
        def run():
            self.promote()
            self.gate.rollback()
            return q.canonical_json(self.gate.history())
        first = run()
        self.gate = q.Gate(self.root / "independent")
        self.save()
        self.assertEqual(run(), first)
        self.assertNotIn(str(self.root).encode(), first)

    def test_route_replay_requires_complete_thread_pairs(self):
        self.candidate("policy", "policy", route=True)
        for cycle, fault in enumerate(("board", "version", "thread", "control", "interrupted",
                                       "session", "proposal", "expansions", "verdict", "drc",
                                       "connected", "input")):
            def mutate(result):
                boards = result["boards"]
                row = boards["video"]
                runs = row["runs"]
                if fault == "board":
                    boards.pop("video")
                elif fault == "version":
                    row["kicad"] = "wrong"
                elif fault == "thread":
                    row["threads"] = 1
                elif fault == "control":
                    runs.pop("heuristic")
                elif fault == "interrupted":
                    for run in runs["interrupted"]:
                        run["session"] = q._hash("changed")
                elif fault in ("drc", "connected", "input"):
                    for run in runs["candidate"]:
                        run[fault] = q._hash("changed") if fault == "input" else 1
                else:
                    runs["candidate"][1][fault] = q._hash("different")
            with self.subTest(fault=fault):
                self.assertEqual(self.evaluate(cycle, change=mutate)["action"], "rejected")


if __name__ == "__main__":
    unittest.main()
