# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Exercise the resident worker with item 587 data, including abrupt owner loss."""
import ctypes
import hashlib
import os
from pathlib import Path
import re
import select
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import threading
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from ai_worker import Artifact, Client, Grant, Project
from test_local_circuit_llm import prepare_inspector, train
from circuit_memory import CircuitMemory
from local_circuit_llm import ResidentModel, explain_selection


BINARY = Path(os.environ.get("KR_AI_WORKER", "hyperroute-ai")).resolve()
BINDING = Path(os.environ.get("KR_AI_BINDING", "kr_ai_python")).resolve()


def approve(path):
    return Artifact(path, hashlib.sha256(path.read_bytes()).hexdigest())


def setup(root):
    (root / "board").mkdir()
    model = train(root)
    project = Project(root / "board", "a" * 64, "b" * 64, True)
    return project, (approve(BINARY), approve(model.model.path), approve(model.tokenizer.path))


def run_owner(mode, root):
    if mode == "--duplicate":
        with Client(approve(BINDING)) as client:
            project = Project(root / "board", "a" * 64, "b" * 64, True)
            files = [approve(path) for path in (BINARY, root / "trigrams.json", root / "words.json")]
            print(int(client.open(project, *files)))
        return
    project, manifest = setup(root)
    with Client(approve(BINDING)) as client:
        if not client.open(project, *manifest):
            raise RuntimeError("Could not start the worker")
        if mode == "--trace":
            for grant in Grant:
                if not client.predict(project, grant):
                    raise RuntimeError("No control reply")
            return
        # Stop a real worker, then issue a request. The grandparent reaps the
        # orphan and checks the death signal even with the request pipe open.
        pid = client.pid
        os.kill(pid, signal.SIGSTOP)
        os.waitpid(pid, os.WUNTRACED)
        thread = threading.Thread(target=client.predict, args=(project, Grant.SELECTION))
        thread.start()
        print(pid, flush=True)
        sys.stdin.readline()
        os._exit(0)


def packet(data):
    return struct.pack("<I", len(data)) + data


def frame(grant, seq, project=b"a", revision=b"b", body=b""):
    return b"HRA1Q" + grant + struct.pack("<Q", seq) + project * 64 + revision * 64 + body


@unittest.skipUnless(BINARY.is_file() and BINDING.is_file(), "Set KR_AI_WORKER and KR_AI_BINDING")
class WorkerTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name).resolve()
        self.project, self.manifest = setup(self.root)
        self.client = Client(approve(BINDING))
        self.addCleanup(self.client.close)

    def test_second_process_cannot_own_the_same_project(self):
        def other_owner():
            return subprocess.check_output([sys.executable, "-B", __file__, "--duplicate", self.root],
                                           timeout=10).strip()

        self.assertTrue(self.client.open(self.project, *self.manifest))
        self.assertEqual(other_owner(), b"0")
        self.client.close()
        self.assertEqual(other_owner(), b"1")

    def test_native_binding_and_resident_model(self):
        with self.assertRaises(ValueError):
            Client(Artifact(BINDING, "0" * 64))
        with self.client as c:
            self.assertTrue(c.open(self.project, *self.manifest))
            pid = c.pid
            self.assertGreater(pid, 0)
            self.manifest[1].path.unlink()
            self.assertEqual([c.predict(self.project, grant) for grant in Grant], [
                "inspect selected pins", "review selected pins",
                "check the upper resistor", "compare the upper resistor"])
            self.assertIsNone(c.predict(self.project, "run"))
            self.assertIsNone(c.predict(self.project._replace(revision="\0"), Grant.SELECTION))
            self.assertIsNone(c.predict(self.project, Grant.SELECTION, 1 << 33))
            self.assertEqual(c.pid, pid)
        self.assertEqual(c.pid, 0)
        self.assertFalse(c.open(self.project, *self.manifest))

    def test_resident_advisor_rechecks_the_selection_and_preserves_evidence(self):
        prepare_inspector(self.root)
        reader = CircuitMemory(self.root / "library", self.root / "B", allow_read=["lab"])
        selection = ("facts.json", "design.sch", ["R99", "R10"])
        evidence = reader.query(*selection)
        p = self.project._replace(directory=reader.project, revision=evidence["current"]["revision_sha256"])
        with ResidentModel(approve(BINDING), p, *self.manifest) as model:
            view = explain_selection(reader, *selection, model=model)
            self.assertEqual(view["status"], "verified")
            self.assertEqual(view["without_example"]["proposal"], "check the upper resistor")
            self.assertEqual(view["with_example"]["proposal"], "compare the upper resistor")
            self.assertEqual(model.predict({"divider": None, "example": None, "current": "id",
                                            "pins": []})["check"], "selected_pin_map")
            model.close()
            failed = explain_selection(reader, *selection, model=model)
            self.assertEqual(failed["status"], "unknown")
            self.assertEqual(failed["evidence"], evidence)
        with ResidentModel(Artifact(BINDING, "0" * 64), p, *self.manifest) as missing:
            failed = explain_selection(reader, *selection, model=missing)
            self.assertEqual(failed["status"], "unknown")
            self.assertEqual(failed["evidence"], evidence)
        with ResidentModel(approve(BINDING), self.project, *self.manifest) as wrong:
            self.assertEqual(explain_selection(reader, *selection, model=wrong)["status"], "unknown")

    def test_grants_approval_and_project_boundaries(self):
        c, p = self.client, self.project
        self.assertFalse(c.open(p._replace(consent=False), *self.manifest))
        self.assertFalse(c.open(p._replace(consent=1), *self.manifest))
        self.assertFalse(c.open(p._replace(project=""), *self.manifest))
        self.assertFalse(c.open(p._replace(revision="b" * 64 + "\0"), *self.manifest))
        for index in range(3):
            files = list(self.manifest)
            files[index] = files[index]._replace(sha256="0" * 64)
            self.assertFalse(c.open(p, *files))
            self.assertEqual(c.pid, 0)
        binary, model, tokenizer = self.manifest
        inside = p.directory / "data"
        shutil.copyfile(model.path, inside)
        self.assertFalse(c.open(p, binary, approve(inside), tokenizer))
        if os.name == "posix":
            link = self.root / "alias"
            link.symlink_to(p.directory)
            self.assertFalse(c.open(p, binary, approve(link / "data"), tokenizer))
            hardlink = self.root / "linked"
            os.link(inside, hardlink)
            self.assertFalse(c.open(p, binary, approve(hardlink), tokenizer))
        self.assertTrue(c.open(p, *self.manifest))
        self.assertIsNone(c.predict(p._replace(project="c" * 64), Grant.SELECTION))
        self.assertIsNone(c.predict(p._replace(revision="c" * 64), Grant.SELECTION))
        self.assertIsNone(c.predict(p._replace(consent=False), Grant.SELECTION))
        pid = c.pid
        other = self.root / "other"
        other.mkdir()
        q = p._replace(directory=other, project="d" * 64)
        # Remove all selection contexts from B. A's model must not answer.
        model.path.write_text('{"version":1,"license":"MIT","trigrams":[[0,0,0,1]]}')
        self.assertTrue(c.open(q, binary, approve(model.path), tokenizer))
        self.assertNotEqual(c.pid, pid)
        self.assertIsNone(c.predict(p, Grant.SELECTION))
        self.assertEqual(c.predict(q, Grant.SELECTION), "unknown")
        self.assertFalse(c.open(p._replace(consent=False), *self.manifest))
        self.assertEqual(c.pid, 0)

    @unittest.skipUnless(os.name == "posix", "The Windows worker requires its job")
    def test_reject_raw_bad_lengths_replays_and_scope_changes(self):
        data = packet(self.manifest[1].path.read_bytes()) + self.manifest[2].path.read_bytes()
        start = packet(frame(b"L", 1, body=data))
        request = packet(frame(b"S", 2))
        good = start + request
        first = packet(frame(b"L", 1, body=b"ready").replace(b"HRA1Q", b"HRA1R"))
        second = packet(frame(b"S", 2, body=b"inspect selected pins").replace(b"HRA1Q", b"HRA1R"))
        for extra in (b"", b"\x01", b"\0" * 4, struct.pack("<I", 2**20 + 1),
                      struct.pack("<I", 5) + b"xyz", request, start,
                      packet(frame(b"S", 4)), packet(frame(b"S", 3, project=b"c")),
                      packet(frame(b"S", 3, revision=b"c")), packet(frame(b"S", 3, revision=b"z")),
                      packet(frame(b"!", 3)), packet(frame(b"S", 3, body=b"run")),
                      packet(frame(b"S", 3).replace(b"HRA1", b"HRA2"))):
            with self.subTest(extra=extra[:24]):
                run = subprocess.run([BINARY], input=good + extra, stdout=subprocess.PIPE,
                                     stderr=subprocess.PIPE, env={}, cwd=self.root, timeout=5)
                self.assertEqual(run.stdout, first + second)
                self.assertEqual(run.returncode, 1 if extra else 0)

    @unittest.skipUnless(sys.platform == "linux", "Linux process state")
    def test_no_editor_handles_service_keys_or_unbounded_memory(self):
        with (self.root / "editor").open("wb") as editor:
            os.set_inheritable(editor.fileno(), True)
            self.assertTrue(self.client.open(self.project, *self.manifest))
            proc = Path("/proc") / str(self.client.pid)
            self.assertEqual((proc / "environ").read_bytes(), b"")
            self.assertEqual({p.name for p in (proc / "fd").iterdir()}, {"0", "1", "2"})
            self.assertEqual(os.readlink(proc / "fd/2"), "/dev/null")
            for fd in ("0", "1"):
                self.assertTrue(os.readlink(proc / "fd" / fd).startswith("pipe:"))
            self.assertIn("Seccomp:\t2", (proc / "status").read_text())
            self.assertRegex((proc / "limits").read_text(), r"Max address space\s+268435456\s+268435456")
            os.kill(self.client.pid, signal.SIGKILL)
            self.assertIsNone(self.client.predict(self.project, Grant.SELECTION))
            self.assertEqual(self.client.pid, 0)
            self.assertTrue(self.client.open(self.project, *self.manifest))

    @unittest.skipUnless(sys.platform == "linux" and hasattr(os, "pidfd_open"), "Linux pidfd")
    def test_owner_exit_kills_and_reaps_stopped_child(self):
        libc = ctypes.CDLL(None)
        saved = ctypes.c_int()
        self.assertEqual(libc.prctl(37, ctypes.byref(saved), 0, 0, 0), 0)  # PR_GET_CHILD_SUBREAPER
        self.assertEqual(libc.prctl(36, 1, 0, 0, 0), 0)  # PR_SET_CHILD_SUBREAPER
        self.addCleanup(libc.prctl, 36, saved.value, 0, 0, 0)
        root = self.root / "owner"
        root.mkdir()
        with subprocess.Popen([sys.executable, "-B", __file__, "--exit", root],
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE) as owner:
            pid = int(owner.stdout.readline())
            fd = os.pidfd_open(pid)
            self.addCleanup(os.close, fd)
            owner.communicate(b"exit\n", timeout=5)
            self.assertEqual(owner.returncode, 0)
            ready, _, _ = select.select([fd], [], [], 5)
            if not ready:
                os.kill(pid, signal.SIGKILL)
            child, status = os.waitpid(pid, 0)
            self.assertEqual(ready, [fd])
            self.assertEqual(child, pid)
            self.assertEqual(os.waitstatus_to_exitcode(status), -signal.SIGKILL)
            with self.assertRaises(ChildProcessError):
                os.waitpid(-1, os.WNOHANG)

    @unittest.skipUnless(sys.platform == "linux" and shutil.which("strace"), "Linux strace")
    def test_empty_cache_process_tree_is_offline(self):
        cache = self.root / "cache"
        cache.mkdir()
        root = self.root / "trace"
        root.mkdir()
        log = self.root / "syscalls"
        env = dict(os.environ, HOME=str(cache), XDG_CACHE_HOME=str(cache), SERVICE_KEY="test")
        subprocess.run(["strace", "-f", "-qq", "-o", log, "-e", "trace=%network,%process",
                        sys.executable, "-B", __file__, "--trace", root], env=env, check=True, timeout=15)
        trace = log.read_text()
        self.assertNotRegex(trace, r"\b(socket|connect|sendto|sendmsg|sendmmsg|bind|listen)\(")
        self.assertEqual(len(re.findall(r"\bexecve(?:at)?\(", trace)), 2)
        self.assertIn('execve("/proc/self/fd/3"', trace)
        self.assertEqual(list(cache.iterdir()), [])


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] in ("--trace", "--exit", "--duplicate"):
        run_owner(sys.argv[1], Path(sys.argv[2]))
    else:
        unittest.main()
