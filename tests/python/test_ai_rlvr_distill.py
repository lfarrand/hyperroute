# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline Item 968 fixtures. No model, board or real owner panel required."""
from contextlib import redirect_stderr, redirect_stdout
import io
import json
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import ai_rlvr_distill as rl
import ai_model_qualify as qualify


SOURCE = rl._sha(b"training source")
TEACHER = rl._sha(b"teacher")
ANCESTOR = rl._sha(b"ancestor")


def trace(response="VCC", **changes):
    row = dict(case_id="pin", owner="alice", split="train", source_sha256=SOURCE,
               prompt="R1.1?", parent_correct=False, missing_fact=False, anchor=True,
               teacher="Pro", teacher_sha256=TEACHER, response=response)
    row.update(changes)
    row["verifier"] = dict(exact=True, citations=True, rollback=True, auto_fix=True,
                           abstention=True, spice=True, delimiter_safe=True, new_drc=0,
                           invented_citations=0, trace_sha256=rl._hash(row))
    return row


def loser(response="GND", **changes):
    row = trace(response, **changes)
    row["verifier"]["exact"] = False
    return row


def gguf(kind):
    # Tiny metadata only. Include scalar and variable-length array before precision.
    def field(key, tag):
        return struct.pack("<Q", len(key)) + key + struct.pack("<I", tag)

    return (struct.pack("<4sIQQ", b"GGUF", 3, 1, 3) + field(b"tokens", 9)
            + struct.pack("<IQQ", 8, 1, 3) + b"abc" + field(b"count", 4)
            + struct.pack("<I", 2) + field(b"general.file_type", 4)
            + struct.pack("<I", kind) + b"mock tensor")


class Offline(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        for name in ("socket", "getaddrinfo", "create_connection"):
            guard = mock.patch.object(socket, name, side_effect=AssertionError("Network access"))
            self.addCleanup(guard.stop)
            self.addCleanup(guard.start().assert_not_called)
        self.root = Path(tmp.name).resolve()
        self.locks = self.root / "locks"
        self.locks.mkdir()
        self.lock = self.locks / "sealed_panel_test_lock.json"
        self.lock.write_bytes(b'{"owners":["held"]}')
        self.input = self.root / "input"
        self.out = self.root / "out"
        self.input.write_bytes(rl.jsonl([trace()]))

    def cli(self, command, *args, error=None):
        stdout, stderr = io.StringIO(), io.StringIO()
        with redirect_stdout(stdout), redirect_stderr(stderr):
            code = rl.main([command, "--input", str(self.input), "--out", str(self.out),
                            "--locks", str(self.locks), *map(str, args)])
        if error:
            self.assertEqual(code, 1)
            self.assertIn(error, stderr.getvalue())
            self.assertFalse(stdout.getvalue())
            return
        self.assertEqual(code, 0, stderr.getvalue())
        return json.loads(stdout.getvalue())

    def test_every_gate_and_delimiters(self):
        rows = []
        for key in rl.GATES.split() + ["new_drc", "invented_citations"]:
            row = trace(key, case_id=key)
            row["verifier"][key] = False if key in rl.GATES.split() else 1
            rows.append(row)
        for token in ["<|im_end|>", "< |role", "[INST]", "x\x00", "a\u202eb", "＜｜user"]:
            rows.append(trace(token))
        rows.append(trace())
        self.input.write_bytes(rl.jsonl(rows))
        self.cli("filter")
        self.assertEqual(rl.records(self.out / "winners.jsonl"), [trace()])

    def test_best_of_n_is_order_independent(self):
        rows = [trace("first"), trace("second"), loser(), trace("µ", case_id="other")]
        self.input.write_bytes(rl.jsonl(rows))
        first = self.cli("filter")
        data = (self.out / "winners.jsonl").read_bytes()
        self.assertEqual(first["winners.jsonl"], rl._sha(data))
        self.assertNotIn(b"\r", data)
        self.assertEqual(len(data.splitlines()), 2)
        self.out = self.root / "reverse"
        self.input.write_bytes(rl.jsonl(reversed(rows)))
        self.assertEqual(self.cli("filter"), first)

    def test_rewards_and_pairs(self):
        other = dict(case_id="other", parent_correct=True)
        unknown = dict(missing_fact=True, case_id="unknown")
        guess = trace("guess", **unknown)
        guess["verifier"]["abstention"] = False
        rows = [trace(), loser(), trace(**other), loser(**other), guess,
                trace("unknown", **unknown), trace("<|escape|>")]
        self.input.write_bytes(rl.jsonl(rows))
        first = self.cli("grpo-pairs")
        rewards = rl.records(self.out / "rewards.jsonl")
        by_trace = {r["trace_sha256"]: r["reward"] for r in rewards}
        self.assertEqual([by_trace[r["verifier"]["trace_sha256"]] for r in rows],
                         [1, 0, 0, -10, -10, 1, 0])
        pairs = rl.records(self.out / "dpo.jsonl")
        self.assertEqual([(p["chosen"], p["rejected"]) for p in pairs],
                         [("VCC", "GND"), ("VCC", "GND"), ("unknown", "guess")])
        self.out = self.root / "again"
        self.input.write_bytes(rl.jsonl(reversed(rows)))
        self.assertEqual(self.cli("grpo-pairs"), first)
        self.out = self.root / "custom"
        self.cli("grpo-pairs", "--penalty", "-20")
        self.assertEqual(min(r["reward"] for r in rl.records(self.out / "rewards.jsonl")), -20)

    def test_no_winner_never_fabricates_a_pair(self):
        self.input.write_bytes(rl.jsonl([loser()]))
        self.cli("grpo-pairs")
        self.assertEqual((self.out / "dpo.jsonl").read_bytes(), b"")
        self.assertEqual(rl.records(self.out / "rewards.jsonl")[0]["reward"], 0)
        self.out = self.root / "no-winners"
        self.cli("filter")
        self.assertEqual((self.out / "winners.jsonl").read_bytes(), b"")

    def test_invalid_penalty(self):
        for value in ("nan", "inf", "0", "1"):
            self.cli("grpo-pairs", "--penalty", value, error="penalty")

    def test_all_locks_even_for_rejected_rows(self):
        retired = self.locks / "retired"
        retired.mkdir()
        (retired / "sealed_panel_old_lock.json").write_bytes(b'{"sealed_owners":[{"owner":"old"}]}')
        for name in ["Held", "  OLD  "]:
            self.input.write_bytes(rl.jsonl([trace(), loser(case_id="other", owner=name)]))
            for command in ["filter", "grpo-pairs"]:
                self.cli(command, error="Excluded owner")
                self.assertFalse(self.out.exists())

    def test_invalid_locks(self):
        for data in [b"{}", b"[]", b'{"owners":[]}', b'{"owners":[""]}',
                     b'{"owners":["old"],"owners":["new"]}']:
            self.lock.write_bytes(data)
            self.cli("filter", error="Refused")
        self.lock.unlink()
        self.cli("filter", error="No owner locks")
        self.locks.rmdir()
        self.cli("filter", error="Refused")

    def test_reject_malformed_logs(self):
        bad = trace()
        bad["verifier"]["new_drc"] = False
        incomplete = trace()
        del incomplete["verifier"]["citations"]
        for rows in [[], [bad], [incomplete], [trace(split="dev")], [trace(prompt="[INST]")],
                     [trace(parent_correct=1)], [dict(trace(), response="forged")],
                     [trace(), trace()], [trace(), loser(parent_correct=True)],
                     [trace(teacher_sha256="bad")], [trace(response="")]]:
            self.input.write_bytes(rl.jsonl(rows))
            self.cli("filter", error="Refused")
            self.assertFalse(self.out.exists())

    def registry(self):
        identity = dict(project="p", family="f", revision=rl._sha(b"r"),
                        shape=rl._sha(b"s"), ancestors=[])
        grant = dict(identity=identity, license="MIT", allow=["train"])
        teacher = dict(kind="model", license="MIT", route=False, uses={ANCESTOR: ["train"]},
                       parents=[])
        self.registry_path = self.root / "registry"
        self.owner_path = self.root / "owners"
        self.registry_path.write_bytes(rl.canonical_json(dict(licenses=["MIT"],
                                       sources={SOURCE: grant, ANCESTOR: grant},
                                       artifacts={TEACHER: teacher})))
        self.owner_path.write_bytes(rl.canonical_json({SOURCE: "alice", ANCESTOR: "origin"}))
        return ["--grants", self.registry_path, "--owners", self.owner_path, "--license", "MIT"]

    def test_cross_tier_qualification_lineage(self):
        args = self.registry()
        self.input.write_bytes(rl.jsonl([trace(), loser(), trace(teacher="MoE", case_id="two")]))
        digests = set()
        for student in ["Lite", "Fast"]:
            self.out = self.root / student
            result = self.cli("distill-pack", *args, "--student", student)
            grants = rl.load((self.out / "grants.json").read_bytes())
            manifest = rl.load((self.out / "manifest.json").read_bytes())
            digest = result["traces.jsonl"]
            digests.add(digest)
            self.assertEqual(rl.file_sha(self.out / "traces.jsonl"), digest)
            self.assertEqual(len(rl.records(self.out / "traces.jsonl")), 2)
            evidence = qualify._provenance(grants, digest, set(), set())
            self.assertEqual(manifest["lineage"], evidence["lineage"])
            self.assertEqual(manifest["sha256"], digest)
            self.assertFalse(manifest["release_approved"])
            self.assertEqual(grants["artifacts"][digest]["parents"], [TEACHER])
            self.assertNotIn(digest, rl.load(self.registry_path.read_bytes())["artifacts"])
        self.assertEqual(len(digests), 2)

    def test_packet_rejections(self):
        args = [*self.registry(), "--student", "Fast"]
        for row, reason in [(trace(anchor=False), "Anchor"), (trace(teacher="Lite"), "MoE"),
                            (trace(owner="other"), "Owner mismatch"),
                            (trace(teacher_sha256=rl._sha(b"unknown")), "provenance")]:
            self.input.write_bytes(rl.jsonl([row]))
            self.cli("distill-pack", *args, error=reason)
        self.input.write_bytes(rl.jsonl([trace()]))
        self.owner_path.write_bytes(rl.canonical_json({SOURCE: "alice", ANCESTOR: "held"}))
        self.cli("distill-pack", *args, error="Excluded source")
        self.registry()
        grants = rl.load(self.registry_path.read_bytes())
        grants["sources"][SOURCE]["allow"] = ["prompt"]
        self.registry_path.write_bytes(rl.canonical_json(grants))
        self.cli("distill-pack", *args, error="Missing consent")

    def test_dormant_grants_cannot_carry_excluded_owners(self):
        args = [*self.registry(), "--student", "Fast"]
        grants = rl.load(self.registry_path.read_bytes())
        extra = rl._sha(b"dormant")
        grants["sources"][extra] = grants["sources"][SOURCE]
        self.registry_path.write_bytes(rl.canonical_json(grants))
        self.cli("distill-pack", *args, error="Refused")
        owners = rl.load(self.owner_path.read_bytes())
        owners[extra] = "Held"
        self.owner_path.write_bytes(rl.canonical_json(owners))
        self.cli("distill-pack", *args, error="Excluded source")
        self.assertFalse(self.out.exists())

    def test_anchor_boundary(self):
        args = [*self.registry(), "--student", "Lite"]
        for anchors in [2, 3]:
            self.input.write_bytes(rl.jsonl(trace(case_id=str(i), anchor=i < anchors) for i in range(10)))
            self.cli("distill-pack", *args, error="Anchor" if anchors == 2 else None)

    def prepare(self, quant="Q8_0"):
        self.input.write_bytes(rl.jsonl([dict(owner="alice", split="train", text="calibration µ")]))
        self.model = self.root / "parent.gguf"
        self.model.write_bytes(gguf(32))
        self.dev = self.root / "dev.json"
        self.quant = quant
        return ["--bf16", self.model, "--quant", quant]

    def fake_run(self, command, *, cwd, check, stdout, env):
        self.assertTrue(check)
        self.assertIs(stdout, sys.stderr)
        self.assertFalse(any(k.startswith("LLAMA_ARG_") for k in env))
        self.assertEqual((cwd / "calibration.txt").read_bytes(), "calibration µ\n".encode())
        self.assertEqual(Path(command[0]).parent, self.root)
        if "imatrix" in Path(command[0]).name:
            self.assertEqual(command[1:], ["-m", str(self.model), "-f", "calibration.txt",
                                           "-o", "imatrix.dat", "--output-format", "dat", "--offline"])
            (cwd / "imatrix.dat").write_bytes(b"matrix")
        else:
            self.assertEqual(command[1:], ["--imatrix", "imatrix.dat", str(self.model),
                                           self.quant + ".gguf", self.quant])
            (cwd / command[-2]).write_bytes(gguf(7 if self.quant == "Q8_0" else 18))

    def build(self, quant="Q8_0"):
        args = self.prepare(quant)
        with mock.patch.object(subprocess, "run", side_effect=self.fake_run) as run:
            build = self.cli("quantize-gate", *args, "--bin-dir", self.root)
            self.assertFalse(build["eligible_for_sealed_evaluation"])
            self.assertEqual(run.call_count, 2)
        case = dict(case_id="pin", owner="bob", split="dev", correct=True)
        other = dict(case, case_id="fix", correct=False)
        self.report = dict(parent_sha256=rl.file_sha(self.model),
                           candidate_sha256=rl.file_sha(self.out / (quant + ".gguf")),
                           parent=[case, other], candidate=[dict(case), dict(other, correct=True)])
        self.dev.write_bytes(rl.canonical_json(self.report))
        return [*args, "--dev", self.dev]

    def test_build_and_gate(self):
        for quant in ["Q8_0", "Q6_K"]:
            self.out = self.root / quant
            args = self.build(quant)
            passed = self.cli("quantize-gate", *args)
            self.assertTrue(passed["eligible_for_sealed_evaluation"])
            self.assertEqual(passed["parent_correct_losses"], 0)
            self.assertFalse(passed["release_approved"])
            self.assertEqual(passed["dev_sha256"], rl.file_sha(self.dev))
            self.report["candidate"][0]["correct"] = False
            self.dev.write_bytes(rl.canonical_json(self.report))
            self.cli("quantize-gate", *args, error="Dev regression")

    def test_report_and_artifact_binding(self):
        args = self.build()
        a, b = self.report["candidate"]
        for changes in [dict(parent_sha256=TEACHER), dict(candidate_sha256=SOURCE),
                        dict(parent=[]), dict(candidate=[a]), dict(candidate=[a, a]),
                        dict(candidate=[a, dict(b, correct=1)]),
                        dict(candidate=[a, dict(b, owner="other")]),
                        dict(candidate=[a, dict(b, owner="held")]),
                        dict(candidate=[a, dict(b, owner="alice")]),
                        dict(parent=[dict(a, correct=False), dict(b, correct=False)])]:
            self.dev.write_bytes(rl.canonical_json(dict(self.report, **changes)))
            self.cli("quantize-gate", *args, error="Refused")
        self.dev.write_bytes(rl.canonical_json(self.report))
        (self.out / "imatrix.dat").write_bytes(b"swapped")
        self.cli("quantize-gate", *args, error="Changed build")
        (self.out / "calibration.txt").write_bytes(b"swapped")
        self.cli("quantize-gate", *args, error="Changed calibration")

    def test_bad_calibration_or_model_never_runs(self):
        args = [*self.prepare(), "--bin-dir", self.root]
        with mock.patch.object(subprocess, "run") as run:
            valid = self.input.read_bytes()
            for row in [dict(owner="held", split="train", text="test"),
                        dict(owner="bob", split="dev", text="test"),
                        dict(owner="bob", split="train", text="<|user|>")]:
                self.input.write_bytes(rl.jsonl([row]))
                self.cli("quantize-gate", *args, error="Refused")
            self.input.write_bytes(valid)
            for data in [b"bad", b"GGUF", gguf(7), gguf(32)[:-11]]:
                self.model.write_bytes(data)
                self.cli("quantize-gate", *args, error="Refused")
            run.assert_not_called()

    def test_calibration_owner_swap_during_build(self):
        args = [*self.prepare(), "--bin-dir", self.root]

        def swap(*argv, **kwargs):
            self.fake_run(*argv, **kwargs)
            self.input.write_bytes(self.input.read_bytes().replace(b"alice", b"held"))

        with mock.patch.object(subprocess, "run", side_effect=swap):
            self.cli("quantize-gate", *args, error="Changed training log")
        self.assertFalse(self.out.exists())

    def test_command_failures_publish_nothing(self):
        args = [*self.prepare(), "--bin-dir", self.root]
        for failure in [None, subprocess.CalledProcessError(1, "imatrix"), FileNotFoundError()]:
            with mock.patch.object(subprocess, "run", side_effect=failure):
                self.cli("quantize-gate", *args, error="Refused")
                self.assertFalse(self.out.exists())


if __name__ == "__main__":
    unittest.main()
