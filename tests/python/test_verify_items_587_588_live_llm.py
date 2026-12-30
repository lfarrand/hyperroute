# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Portable checks of the live qualification harness. No weights or hardware needed."""
from contextlib import redirect_stdout
import io
import json
from pathlib import Path
import runpy
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import verify_items_587_588_live_llm as live

RESULTS = ROOT / "bench/sweeps/2026-12-30_items587-588-m4pro-live-llm/results.json"


class Qualification(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.exe = self.root / "worker"
        self.model = self.root / "tiny.gguf"
        self.exe.touch()
        self.model.touch()

    def request(self):
        a = live.project(self.root, "A", live.FAMILIES[0])
        b = live.project(self.root, "B", live.FAMILIES[0], offset=40)
        library = self.root / "library"
        key = live.save(live.memory(library, a), a, "test-only", "Use 20 kΩ above the tap")
        return live.selection(library, b, key)

    def test_grounding_and_fictitious_citations(self):
        request = self.request()
        proposal = dict(proposal="compare the upper resistor", sources=["B", "A"])
        answer = live.ground(request, json.dumps(proposal))
        self.assertEqual(answer["check"], live.DIVIDER)
        self.assertEqual(live.ground(request, '{"proposal":null,"sources":[]}'), {"status": "unknown"})
        for change in (dict(sources=["B", "fiction"]), dict(sources=["A", "B"]),
                       dict(proposal="review selected pins"), dict(proposal="The tap is 5 V"),
                       dict(physical_verdict="pass"), dict(objects=[["R41", "99"]])):
            with self.subTest(change=change), self.assertRaises(ValueError):
                live.ground(request, json.dumps(proposal | change))
        with self.assertRaises(ValueError):
            live.ground(request, '{"proposal":null,"sources":["A"],"sources":[]}')

    def test_verdict_and_copper_tampering(self):
        before = live.physical()
        for change in (dict(violations=1), dict(open_connections=False), dict(copper_sha256="0"*64),
                       dict(board_sha256="0"*64), dict(verdict_sha256="0"*64), dict(model_score=1)):
            with self.subTest(change=change), self.assertRaisesRegex(ValueError, "physical"):
                live.unchanged(before, before | change)

    def test_canary_rejected_in_channels_and_keys(self):
        for message in ("xCaNaRy", {"CANARY": []}, [dict(log="canary")], b"warning CANARY\xff",
                        "".join(["can", "ary"])):
            with self.subTest(message=message), self.assertRaisesRegex(ValueError, "Private marker"):
                live.private_check("canary", "ok", message)
        reader = live.CheckedReader(io.BytesIO(b'{"extra":"can\\u0061ry"}\n'), "canary")
        with self.assertRaisesRegex(ValueError, "Private marker"):
            reader.readline(100)

    def test_audit_blocks_and_counts(self):
        attempts = []
        hook = live.audit(attempts)
        hook("open", ())
        with self.assertRaises(PermissionError):
            hook("socket.connect", ())
        self.assertEqual(attempts, ["socket.connect"])
        with patch.object(live.subprocess, "check_output", return_value=b'{"eventMessage":"network"}\n'):
            self.assertEqual(live.network_log([41], "canary"), 1)

    def test_worker_must_be_real_and_sandboxed(self):
        for change in ({"fixture": True}, {"sandbox_enforced": 1}, {"devices": ["cpu"]},
                       {"llamacpp": False}):
            worker = Mock()
            worker.call.side_effect = [dict(fixture=False, sandbox_enforced=True, llamacpp=True,
                                            devices=["metal", "cpu"]) | change,
                                       dict(fixture=False, sandbox_enforced=True, runtime_ok=True,
                                            grounded_json=True, missing_input_refused=True)]
            with self.assertRaisesRegex(ValueError, "Unqualified"):
                live.capabilities(worker, self.model)
        with self.assertRaisesRegex(ValueError, "assets"):
            live.qualify(self.exe, self.model, [])

    def test_stream_protocol_and_stderr_leak(self):
        # Replay protocol frames only. The real worker is exercised by the recorded command.
        frames = (b'{"protocol_version":1,"id":"1","event":"token","token":"can"}\n'
                  b'{"protocol_version":1,"id":"1","event":"token","token":"ary"}\n'
                  b'{"protocol_version":1,"id":"1","event":"done","generated_tokens":2,"cancelled":false}\n')
        reader = live.CheckedReader(io.BytesIO(frames), "canary")
        worker = live.qa.Worker(io.BytesIO(), reader, 1, Mock(), Mock())
        response = worker.infer("1"*64, "prompt", "grammar")
        self.assertEqual(reader.read(1), b"")
        with self.assertRaisesRegex(ValueError, "Private marker"):
            live.private_check("canary", response["text"])
        with patch.object(live.subprocess, "Popen") as launch:
            child = launch.return_value.__enter__.return_value
            child.poll.return_value = None
            with self.assertRaisesRegex(ValueError, "Private marker"):
                with live.session(self.exe, "canary", []):
                    launch.call_args.kwargs["stderr"].write(b"Metal log: CANARY")
                    raise RuntimeError("interrupted")
            child.kill.assert_called_once()

    @staticmethod
    def response(revision, task, grammar, limit):
        choice, _ = json.JSONDecoder().raw_decode(grammar.split(" ::= ")[1])
        return dict(text=choice, generated_tokens=len(choice))

    def test_cli_replay_and_real_sqlite_lifecycle(self):
        real_sha = live.sha
        pins = {"worker": live.WORKER, "tiny.gguf": live.MODEL, "libllama.1.dylib": live.LLAMA,
                "libggml-metal.1.dylib": live.METAL}

        def sha(path):
            return pins[path.name] if path.name in pins else real_sha(path)

        def start(cmd, **kwargs):
            self.assertEqual(cmd, [self.exe, "--sandbox"])
            self.assertEqual(kwargs["env"], {})
            self.assertEqual((kwargs["stdin"], kwargs["stdout"]), (live.subprocess.PIPE,) * 2)
            kwargs["stderr"].write(b"Apple M4 Pro offloaded 6/6 layers to GPU")
            return child

        child = unittest.mock.MagicMock()
        child.__enter__.return_value = child
        child.pid = 41
        output = io.StringIO()
        with (patch.object(live, "sha", side_effect=sha),
              patch.object(live.sys, "addaudithook"),
              patch.object(live.sys, "argv", ["verify", "--worker", str(self.exe), "--model", str(self.model)]),
              patch.object(live.subprocess, "Popen", side_effect=start),
              patch.object(live.subprocess, "check_output", return_value=b""),
              patch.object(live.qa, "Worker") as client, redirect_stdout(output)):
            client.return_value.call.return_value = dict(
                sandbox_enforced=True, fixture=False, devices=["metal", "cpu"], llamacpp=True,
                grounded_json=True, runtime_ok=True, missing_input_refused=True, backend="metal")
            client.return_value.infer.side_effect = self.response
            live.main()
            self.assertEqual(client.return_value.infer.call_count, 20)
            self.assertEqual(client.return_value.shutdown.call_count, 10)
        result = json.loads(output.getvalue())
        self.assertFalse(result["release_approved"])
        self.assertEqual(result["item588"]["revoked_versions"], 3)
        self.assertEqual(result["item588"]["managed_copies_remaining"], 0)
        self.assertNotIn(str(self.root), output.getvalue())

    def test_stale_or_changed_stream_refused(self):
        with patch.object(live, "session") as start, patch.object(live, "capabilities", return_value={}):
            worker = start.return_value.__enter__.return_value
            worker.infer.side_effect = [dict(text='{"proposal":null,"sources":[]}', generated_tokens=n)
                                        for n in [10, 10, 11, 10]]
            with self.assertRaisesRegex(ValueError, "Restart"):
                live.replay(self.exe, self.model, self.root, "marker", [])

    def test_no_silent_resumption_after_revocation(self):
        original = live.ev.Evaluator.advise

        def broken(router, *args):
            if router.history()[-1]["state"] == "revoked":
                return {"status": "verified", "check": live.DIVIDER}
            return original(router, *args)

        with patch.object(live, "validation", return_value={}), patch.object(live.ev.Evaluator, "advise", broken):
            with self.assertRaisesRegex(ValueError, "Silent resumption after revocation"):
                live.updates(self.root, "canary", self.exe, self.model, [])

    def test_residual_managed_delta_refused(self):
        router = Mock()
        router.history.return_value = [dict(state="revoked")]
        router.path = self.model
        router._ledger.return_value = unittest.mock.MagicMock()
        db = router._ledger.return_value.__enter__.return_value
        db.execute.return_value.fetchall.return_value = [("revoked", b"old")]
        with self.assertRaisesRegex(ValueError, "managed adapter"):
            live.states(router, ["revoked"], "canary")
        with self.assertRaisesRegex(ValueError, "Expected refusal"):
            live.refused("No active adapter", lambda: True)

    def test_source_bytes_after_compaction_and_repeatability(self):
        runs = []
        with patch.object(live, "validation", return_value={}):
            for i in range(2):
                root = self.root / str(i)
                root.mkdir()
                marker = f"unique-private-{i}"
                runs.append(live.updates(root, marker, self.exe, self.model, []))
                for path in (root / "eval").iterdir():
                    self.assertNotIn(marker.encode(), path.read_bytes())
        self.assertEqual(runs[0], runs[1])

    def test_invalid_cli_inputs_suppress_errors_and_emit_no_ledger(self):
        output = io.StringIO()
        with (patch.object(sys, "addaudithook"), redirect_stdout(output),
              patch.object(sys, "argv", ["verify", "--worker", "private-canary", "--model", "missing"]),
              self.assertRaises(SystemExit) as stopped):
            runpy.run_path(live.__file__, run_name="__main__")
        self.assertNotIn("private-canary", str(stopped.exception))
        self.assertEqual(output.getvalue(), "")

    def test_recorded_results(self):
        report = live.qa.parse(RESULTS.read_bytes())
        self.assertIs(report["release_approved"], False)
        self.assertIs(report["sealed_opened"], False)
        self.assertEqual(report["model"]["sha256"], live.MODEL)
        self.assertEqual(report["worker_sha256"], live.WORKER)
        self.assertEqual(report["libllama_sha256"], live.LLAMA)
        self.assertEqual(report["libggml_metal_sha256"], live.METAL)
        self.assertEqual(report["worker_capabilities"], dict(backend="metal", devices=["metal", "cpu"],
                         fixture=False, llamacpp=True, runtime_ok=True, sandbox_enforced=True))
        for field in ("network_calls", "worker_network_log_events", "private_marker_leaks"):
            self.assertEqual(report[field], 0)
        self.assertEqual(report["physical_control"], dict(before=live.physical(), after=live.physical()))
        replay = report["item587"]
        self.assertEqual((replay["temperature"], replay["seed"], replay["worker_starts"]), (0, 0, 8))
        self.assertEqual(set(replay["families"]), set(live.FAMILIES))
        for i, family in enumerate(live.FAMILIES):
            row = replay["families"][family]
            self.assertIs(row["replay_identical"], True)
            check = live.DIVIDER if i == 0 else live.PINS
            a = live.project(self.root, f"A{i}", family)
            b = live.project(self.root, f"B{i}", family, offset=40)
            self.assertEqual(row["source_sha256"], live.sha(a.project / a.source))
            self.assertEqual(row["selection_sha256"], live.sha(b.project / b.source))
            writer = live.memory(self.root / f"library{i}", a)
            note = "Use 20 kΩ above the tap" if i == 0 else f"Check {a.refs[0]} pin 1"
            key = live.save(writer, a, "private", note)
            request = live.selection(writer.library, b, key)
            for index, arm in enumerate(("alone", "assisted")):
                answer = row[arm]
                self.assertEqual((answer["status"], answer["check"]), ("verified", check))
                expected = dict(proposal=live.ev.SENTENCES[check][index], sources=["B", "A"][:index+1])
                evidence = request if index else dict(request, example=None)
                checked = live.ground(evidence, json.dumps(expected))
                self.assertEqual(checked, {k: answer[k] for k in checked})
                self.assertEqual(answer["sources"], expected["sources"])
                self.assertEqual(answer["stream_sha256"], live.qa.digest(live.qa.canonical(expected)))
                self.assertTrue(0 < answer["generated_tokens"] <= 128)
        updates = report["item588"]
        self.assertEqual(updates["live_validation"], {
            live.DIVIDER: dict(base="rejected", retrieval="correct"),
            live.PINS: dict(base="correct", retrieval="correct")})
        self.assertEqual(updates["final_states"], ["obsolete"]*4 + ["revoked"]*3)
        self.assertIs(updates["obsolete_resumed"], False)
        self.assertEqual((updates["revoked_versions"], updates["managed_copies_remaining"]), (3, 0))
        for field in ("interruption_recovered", "rollback_to_previous_then_base",
                      "renamed_family_refused", "contradictory_feedback_refused"):
            self.assertIs(updates[field], True)
        self.assertIs(updates["source_compacted"], True)
        self.assertIs(updates["residual_marker_after_compaction"], False)
        self.assertEqual(set(updates["synthetic_holdouts"]), {"challenge1", "challenge2"})
        self.assertEqual(set(updates["validation"]), {"prior", "independent"})
        for family in (updates["synthetic_holdouts"] | updates["validation"]).values():
            self.assertEqual(family["candidate"]["correct"], 1)
            for counts in family.values():
                self.assertEqual((counts["false_claims"], counts["disclosures"]), (0, 0))


if __name__ == "__main__":
    unittest.main()
