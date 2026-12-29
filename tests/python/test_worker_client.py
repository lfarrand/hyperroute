# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Live protocol 1 tests. Use the same CLI for the worker and each reference run."""
import json
import os
from pathlib import Path
import queue
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "kicad_plugin/hyperroute_ipc"))
import worker_client as worker  # noqa: E402
import hr_core  # noqa: E402

ROUTER = Path(os.environ["KR_ROUTER"]).resolve()


def crossings():
    # A single layer forces conflicts after pass one. Use those counters
    # instead of a time delay to select the cancellation point.
    parts, nets = [], []
    for i in range(12):
        parts.append(f"(component P (place L{i} 2000 {3000 + 2000*i} front 0))")
        parts.append(f"(component P (place R{i} 28000 {25000 - 2000*i} front 0))")
        nets.append(f"(net N{i} (pins L{i}-1 R{i}-1))")
    return f"""(pcb test.dsn (resolution um 10) (unit um)
      (structure (layer F.Cu (type signal) (property (index 0)))
        (boundary (path pcb 0 0 0 30000 0 30000 30000 0 30000 0 0))
        (rule (width 200) (clearance 200)))
      (placement {' '.join(parts)})
      (library (image P (pin pad 1 0 0))
        (padstack pad (shape (rect F.Cu -400 -500 400 500)) (attach off)))
      (network {' '.join(nets)}) (wiring))"""


class WorkerTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.directory = Path(tmp.name) / "板 jobs"
        self.directory.mkdir()
        self.dsn = self.directory / "入力 board.dsn"
        self.ses = self.directory / "結果.ses"
        self.report = self.directory / "report.json"
        shutil.copyfile(ROOT / "tests/fixtures/bypass/alternate.dsn", self.dsn)
        self.args = ["--input", str(self.dsn), "--output", str(self.ses),
                     "--report", str(self.report), "--threads", "1"]
        self.client = worker.WorkerClient(ROUTER)
        self.addCleanup(self.client.shutdown)

    def test_warm_routes(self):
        with self.client as client:
            client.start()
            pid = client.pid
            self.assertTrue(client.is_alive())
            self.assertEqual(client.ping()["exit_code"], 0)
            document = client.open_document(self.dsn)
            self.assertEqual(document["status"], "ok", document)
            self.assertFalse(document["board_cache_hit"])
            first = client.route_document(document, self.ses, self.report)
            self.assertFalse(first["grid_cache_hit"])
            for i in range(5):
                nets = ["/SIG"] if i % 2 else []
                extra = ["--only-nets", "/SIG"] if nets else []
                self.ses.unlink()
                self.report.unlink()
                subprocess.run([ROUTER, *self.args, *extra], check=True, capture_output=True, timeout=15)
                reference = self.ses.read_bytes()
                expansions = json.loads(self.report.read_bytes())["expansions"]
                self.assertGreater(expansions, 0)
                self.ses.unlink()
                self.report.unlink()
                events = []
                result = client.route_document(document, self.ses, self.report, only_nets=nets, progress=events.append)
                self.assertEqual(result["status"], "ok", result)
                self.assertTrue(result["board_cache_hit"])
                self.assertTrue(result["grid_cache_hit"])
                self.assertEqual(self.ses.read_bytes(), reference)
                self.assertEqual(result["expansions"], expansions)
                self.assertEqual(json.loads(self.report.read_bytes()), result)
                self.assertTrue(any(0 < len(e.get("regions", [])) <= 32 for e in events))
                self.assertEqual(client.pid, pid)
            stale = dict(document, revision=document["revision"] + 1)
            self.assertIn("Stale", client.close_document(stale)["error"])
            self.assertEqual(client.close_document(document)["status"], "ok")
            self.assertEqual(client.route_document(document, self.ses, self.report)["status"], "error")
            proc = client._proc
        self.assertEqual(proc.poll(), 0)
        self.assertIsNone(client.pid)
        if os.name == "posix":
            with self.assertRaises(ProcessLookupError):
                os.killpg(pid, 0)

    def test_noisy_job_and_large_request(self):
        with self.client as client:
            events = []
            for _ in range(3):
                self.assertEqual(client.run_job(["--help"], progress=events.append)["exit_code"], 0)
            self.assertEqual(events[0]["event"], "progress")
            nets = "/SIG" + ",unselected_long_signal" * 2000
            self.assertGreater(len(nets), 40000)
            result = client.run_job(self.args + ["--only-nets", nets], request_id="job-板", revision=3)
            self.assertEqual(result["request_id"], "job-板")
            self.assertEqual(result["status"], "ok", result)
            self.assertIn(b"/SIG", self.ses.read_bytes())
            bad = '--bad-{"type":"result"}' + "z" * 80000 + "end-marker"
            self.assertEqual(client.run_job([bad])["status"], "usage_error")
            with self.assertRaises(ValueError):
                client.run_job(["x" * (1 << 20)])
            client.ping()
        self.assertIn(b"hyperroute", client.stdout_tail)
        self.assertIn(b"end-marker", client.stderr_tail[-1000:])
        self.assertLessEqual(len(client.stderr_tail), 65536)

    def test_cancel_after_live_pass(self):
        self.dsn.write_text(crossings(), encoding="utf-8")
        with self.client as client:
            doc = client.open_document(self.dsn)
            pid = client.pid
            cancelled = []

            def cancel(event):
                if not cancelled and event.get("phase") == "negotiate":
                    self.assertGreater(event["pass"], 0)
                    self.assertGreater(event["nets_in_conflict"], 0)
                    self.assertGreater(event["expansions"], 0)
                    client.cancel(event["id"] + 1)
                    client.cancel(event["id"])
                    cancelled.append(event)

            result = client.route_document(doc, self.ses, self.report, progress=cancel)
            self.assertTrue(cancelled, result)
            self.assertEqual(result["status"], "cancelled")
            self.assertFalse(self.ses.exists())
            self.assertFalse(self.report.exists())
            result = client.route_document(doc, self.ses, self.report, only_nets=["N0"])
            self.assertEqual(result["status"], "ok", result)
            self.assertEqual(client.pid, pid)

    def test_crash_and_reconnect(self):
        self.dsn.write_text(crossings(), encoding="utf-8")
        client = self.client
        with self.assertRaises(worker.WorkerError):
            client.ping()
        client.start()
        doc = client.open_document(self.dsn)
        proc = client._proc
        with self.assertRaises(worker.WorkerError):
            client.route_document(doc, self.ses, self.report, progress=lambda event: proc.kill())
        self.assertIsNotNone(proc.poll())
        self.assertFalse(client.is_alive())
        client.start()
        self.assertIn("Unknown", client.close_document(doc)["error"])
        client.ping()

    def test_callback_failure_reaps_worker(self):
        def stop(event):
            raise RuntimeError("callback stopped")

        self.client.start()
        proc = self.client._proc
        with self.assertRaisesRegex(RuntimeError, "callback stopped"):
            self.client.run_job(["--help"], progress=stop)
        self.assertIsNotNone(proc.poll())

    def test_interpreter_exit_reaps_worker(self):
        # Register the observer first so it runs after the client's exit hook.
        script = """
import atexit, sys
from worker_client import WorkerClient
client = WorkerClient(sys.argv[1])
atexit.register(lambda: print(proc.poll(), flush=True))
client.start()
proc = client._proc
client.ping()
"""
        result = subprocess.run([sys.executable, "-c", script, ROUTER], cwd=ROOT / "kicad_plugin/hyperroute_ipc",
                                capture_output=True, check=True, timeout=15)
        self.assertNotEqual(result.stdout.strip(), b"None")
        self.assertNotEqual(result.stdout.strip(), b"")
        self.assertEqual(result.stderr, b"")

    def test_slow_reader_preserves_terminal_error(self):
        inbox = queue.Queue(maxsize=1)
        stop = threading.Event()
        r, w = os.pipe()
        event = {"v": 1, "type": "event", "id": 1}
        terminal = {"v": 1, "type": "result", "id": 1, "result": {"exit_code": 1}}
        os.write(w, worker._frame(event) + worker._frame(terminal))
        os.close(w)
        reader = threading.Thread(target=worker._events, args=(r, inbox, stop))
        reader.start()
        try:
            reader.join(timeout=0.25)
            self.assertTrue(reader.is_alive())
            self.assertEqual(inbox.get(timeout=2), event)
            self.assertEqual(inbox.get(timeout=2), terminal)
            self.assertIsInstance(inbox.get(timeout=2), worker.WorkerError)
        finally:
            stop.set()
            reader.join(timeout=2)
            os.close(r)
        self.assertFalse(reader.is_alive())

    def test_bad_reply_disposes_transport(self):
        client = self.client
        for reply in [{"id": 9}, {"id": 1, "type": "result"}, {"id": 1, "type": "event", "sequence": 0},
                      {"id": 1, "type": "result", "result": {"exit_code": 0}}]:
            client.start()
            with patch.object(client, "_next", return_value=reply), self.assertRaises(worker.WorkerError):
                client.ping()
            self.assertFalse(client.is_alive())
        with patch.object(client, "_next", return_value={}), self.assertRaises(worker.WorkerError):
            client.start()
        self.assertFalse(client.is_alive())

    def test_stale_frames_fail_before_callback(self):
        client = self.client
        stale = {"type": "event", "id": 1, "sequence": 1, "event": "progress", "revision": 2}
        replies = [stale, dict(stale, revision=1, regions=[[]] * 33),
                   {"type": "result", "id": 1, "result": {"exit_code": 0}},
                   {"type": "result", "id": 1, "result": {"exit_code": 0, "document_id": "doc", "revision": 2}}]
        for reply in replies:
            client.start()
            with patch.object(client, "_next", return_value=reply), self.assertRaises(worker.WorkerError):
                client.route_document({"document_id": "doc", "revision": 1}, self.ses, self.report,
                                      progress=lambda event: self.fail("stale progress"))
            self.assertFalse(client.is_alive())

    def test_idle_pump_and_timeout(self):
        client = self.client
        client.start()
        self.assertEqual(client._next(5, lambda: client._inbox.put("tick")), "tick")
        with self.assertRaisesRegex(worker.WorkerError, "timed out"):
            client._next(0)
        client.ping()
        with patch.object(worker.os, "write", return_value=0), self.assertRaises(worker.WorkerError):
            client.ping()
        self.assertFalse(client.is_alive())
        with patch.object(subprocess, "check_output", return_value=b"other 1"), self.assertRaises(worker.WorkerError):
            client.start()

    def test_plugin_opt_in_reuses_one_process(self):
        class Progress:
            def pump(self):
                return True

        cmd = [str(ROUTER), *self.args, "--progress"]
        cancel = str(self.directory / "cancel")
        self.addCleanup(setattr, hr_core, "_worker_client", None)
        with patch.object(hr_core.rt, "run_router", return_value=(0, "")) as once:
            hr_core._run_with_cancel(cmd, Progress(), cancel, 0.1, {}, "hyperroute")
            once.assert_called_once()
            hr_core._run_with_cancel(cmd, Progress(), cancel, 0.1, {"HYPERROUTE_WORKER": "1"}, "template")
            self.assertEqual(once.call_count, 2)
        for i in range(2):
            code, err = hr_core._run_with_cancel(cmd, Progress(), cancel, 0.1, {"HYPERROUTE_WORKER": "1"}, "hyperroute")
            self.assertEqual(code, 0, err)
            if i == 0:
                pid = hr_core._worker_client.pid
                self.addCleanup(hr_core._worker_client.shutdown)
            self.assertEqual(hr_core._worker_client.pid, pid)
            self.assertTrue(self.ses.exists())
            self.assertIn("expansions", json.loads(self.report.read_bytes()))
            self.ses.unlink()
            self.report.unlink()

    def test_invalid_frame(self):
        for frame in [struct.pack("<I", 0), struct.pack("<I", 1048577), worker._frame({"v": 2}), b"\x01"]:
            r, w = os.pipe()
            try:
                os.write(w, frame)
                os.close(w)
                with self.assertRaises(worker.WorkerError):
                    worker._receive(r)
            finally:
                os.close(r)


if __name__ == "__main__":
    unittest.main()
