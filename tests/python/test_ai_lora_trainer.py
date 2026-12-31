# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 632. Exercise the full offline update with a private divider fixture."""
from dataclasses import replace
from io import BytesIO, StringIO
import json
import os
from pathlib import Path
import shutil
import sqlite3
import sys
import tempfile
import unittest
from unittest import mock
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import ai_lora_trainer as tr
import circuit_memory as cm
import local_circuit_eval as ev
import local_circuit_llm as llm
from test_circuit_memory import divider, write_project


class AdapterTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.project = self.root / "private-name"
        write_project(self.project, divider("R1", "R2", "U1", "VREF", "OUT", "GND"))
        self.memory = cm.CircuitMemory(self.root / "library", self.project,
                                       allow_read=["lab"], allow_write=["lab"])
        self.example = self.save("Use 20 kΩ above the tap")
        weights = dict(embedding=[[1.0, 0.4, 0.2, 0.1], [-1.0, 0.2, 0.4, 0.0],
                                  [0.2, 1.0, 0.3, 0.1]],
                       head=[[0.05, 0.1, -0.1, 0.0], [-0.1, 0.0, 0.25, 0.1]])
        self.job = tr.Job("one", self.asset("attention", weights),
                          self.asset("words", tr.TOKENS), (self.example,), seed=17, alpha=2,
                          limits=tr.Limits(steps=12))

    def save(self, correction, refs=("R1", "R2")):
        key = self.memory.save(self.memory.preview("lab", "facts.json", "design.sch", refs,
                               correction=correction, reason="private-canary", evidence="lab check"))
        return tr.Example(key, "secret-family", allow_training=True)

    def asset(self, kind, value):
        path = self.root / (kind + ".json")
        data = cm.canonical_json(dict(version=1, license="MIT", **{kind: value}))
        path.write_bytes(data)
        return llm.ApprovedFile(path, cm._digest(data), 1, "MIT")

    def slot(self, job, **changes):
        sample = tr.Slot(job.grant(self.memory), True, 100000000, 0, 40)
        return lambda pid: replace(sample, **changes)

    def fit(self, job=None, **params):
        job = job or self.job
        return tr.run(self.memory, job, self.slot(job), **params)

    def test_idle_item634_activation_and_single_regression_rollback(self):
        import ai_model_qualify as q
        from test_ai_model_qualify import identity, suite

        controller = tr.IdleAdapterController(self.memory, self.job.base)
        gate = controller.gate
        source = q._hash("local source")
        grants = dict(licenses=["MIT"], artifacts={}, sources={
            source: dict(identity=identity("lab"), license="MIT", allow=["train"])})
        cycle = 0

        def train(name):
            job = replace(self.job, name=name, limits=tr.Limits(steps=2))
            result = self.fit(job)
            digest = result["sha256"]
            grants["artifacts"][digest] = dict(kind="lora", license="MIT", route=False,
                                                parents=[], uses={source: ["train"]})
            gate.registry.write_bytes(cm.canonical_json(grants))
            return job, tr.AdapterChecks(digest, 0, 0, True), result["path"].read_bytes()

        def activate(job, checks, *, regression=False, **options):
            nonlocal cycle
            cycle += 1
            cases = suite(cycle)

            def checker(plan, candidate, current):
                rows = {}
                for key, case in cases.items():
                    arms = {}
                    for arm in (*plan["controls"], "candidate"):
                        win = arm == "candidate" and not case["unknown"]
                        arms[arm] = dict(text="ok", correct=win, citation=True,
                                         abstained=not win, connected=int(win), unsupported=0,
                                         verifier=True, drc=0, steps=1,
                                         retrieval=None if arm == "base" else plan["retrieval"])
                    rows[key] = arms
                if regression:
                    rows[q._hash("validation")]["candidate"]["citation"] = False
                return dict(plan=q._hash(plan), cases=rows, boards={}), checks

            params = dict(opt_in=True, approved_digest=checks.sha256, sample=self.slot(job))
            params.update(options)
            return controller.activate(job, checks.sha256, cases=cases, checker=checker,
                                       markers=["privateCanary"], retrieval=q._hash("fixed"), **params)

        first, ok, original = train("first")
        for options in (dict(opt_in=False), dict(opt_in=1), dict(approved_digest="wrong")):
            self.assertEqual(activate(first, ok, **options)["action"], "rejected")
        self.assertEqual(activate(first, ok, sample=self.slot(first, idle=False))["action"], "paused")
        busy = iter([self.slot(first)(None), self.slot(first, idle=False)(None)])
        self.assertEqual(activate(first, ok, sample=lambda _: next(busy))["action"], "paused")
        self.assertIsNone(gate.read())
        report = activate(first, ok)
        self.assertEqual(report["action"], "promote", report)
        self.assertEqual(gate.read(), original)
        second, clean, _ = train("candidate")
        self.assertEqual(activate(second, clean, regression=True)["action"], "rejected")
        for fields in (dict(lost=1), dict(unsupported_displayed=1), dict(safety_passed=False),
                       dict(lost=False), dict(unsupported_displayed=-1)):
            self.assertEqual(activate(second, replace(clean, **fields))["action"], "rejected")
            self.assertEqual(gate.read(), original)
        for i, fields in enumerate((dict(lost=1), dict(unsupported_displayed=1), dict(safety_passed=False))):
            job, clean, data = train("update-" + str(i))
            update = activate(job, clean)
            self.assertEqual(update["action"], "promote", update)
            restarted = tr.IdleAdapterController(self.memory, self.job.base)
            version = update["generation"]
            self.assertEqual(restarted.monitor(version, clean), data)
            self.assertEqual(restarted.monitor(version, replace(clean, **fields)), original)
            self.assertEqual(gate.read(), original)
            self.assertEqual(gate.history()[-1]["action"], "restore")
        with self.assertRaisesRegex(ValueError, "Unknown adapter"):
            controller.monitor(99999, ok)

    def test_exact_simultaneous_gradient(self):
        head = [[1, 0], [0, 1]]
        old = dict(a=[[1, 2]], b=[[1], [-1]])
        loss, updated = tr._reference(head, old, ([1, 0], 0), 2, 0.125)
        self.assertEqual(loss, 4)
        self.assertEqual(updated, dict(a=[[0, 2]], b=[[0.5], [-0.5]]))
        self.assertEqual(old, dict(a=[[1, 2]], b=[[1], [-1]]))
        self.assertEqual(head, [[1, 0], [0, 1]])
        packed = tr._pack4([[1, -1], [0, 0]])
        self.assertEqual(packed[0][1], "e0")
        self.assertEqual(tr._weights(packed), [[1, -1], [0, 0]])

    def test_real_update_repeat_and_frozen_base(self):
        before = self.job.base.path.read_bytes()
        first = self.fit()
        report = first["manifest"]
        self.assertEqual(first["status"], "inactive")
        self.assertLess(report["loss_history"][-1], report["loss_history"][0])
        self.assertEqual(report["steps"], self.job.limits.steps)
        self.assertEqual(report["resources"]["peaks"]["watts"], 40)
        self.assertEqual(report["base_model_sha256"], cm._digest(before))
        self.assertEqual(report["tokenizer_sha256"], self.job.tokenizer.sha256)
        self.assertEqual(report["code_sha256"], cm._digest(Path(tr.__file__).read_bytes()))
        self.assertEqual(self.job.base.path.read_bytes(), before)
        self.assertNotIn(b"secret-family", first["path"].read_bytes())
        saved, adapter = tr.verify(self.memory, self.job, first["sha256"])
        self.assertEqual(saved, report)
        self.assertNotEqual(adapter["a"], tr._initial(self.job, 4)["a"])
        again = self.fit(replace(self.job, name="again"))["manifest"]
        for key in ("loss_history", "adapter_sha256", "cpu_sha256", "dataset_sha256"):
            self.assertEqual(report[key], again[key])
        self.assertNotEqual(self.fit(replace(self.job, seed=3))["manifest"]["adapter_sha256"],
                            report["adapter_sha256"])
        with self.assertRaisesRegex(ValueError, "new job"):
            self.fit()
        with self.assertRaisesRegex(ValueError, "Changed manifest"):
            self.fit(resume=first["sha256"])

    def test_compare_quantized_and_full_precision(self):
        pins = self.save("Check R1 pin 1", ("R1",))
        job = replace(self.job, examples=(self.example, pins), rank=2)
        full = self.fit(job)["manifest"]
        quant = self.fit(replace(job, method="qlora"))["manifest"]
        for key in ("dataset_sha256", "split_families", "base_model_sha256", "steps"):
            self.assertEqual(full[key], quant[key])
        self.assertNotEqual(full["frozen_sha256"], quant["frozen_sha256"])
        self.assertNotEqual(full["loss_history"], quant["loss_history"])

    def test_consent_and_physical_evidence(self):
        for example in (replace(self.example, allow_training=False),
                        replace(self.example, allow_training=1),
                        self.save("Use 10 kΩ above the tap")):
            with self.assertRaises(ValueError), mock.patch.object(tr, "_session") as worker:
                self.fit(replace(self.job, examples=(example,)))
            worker.assert_not_called()
        with mock.patch.object(ev, "_check", return_value={}), self.assertRaisesRegex(
                ValueError, "physical"):
            self.fit()
        with self.assertRaises(PermissionError):
            tr.run(self.memory, self.job, self.slot(replace(self.job, name="other")))
        (self.project / "design.sch").write_bytes(b"obsolete")
        with self.assertRaisesRegex(ValueError, "unverified"):
            self.fit()

    def test_ledger_holdout_and_revocation(self):
        path = self.memory.library / "circuit-eval.sqlite3"
        with sqlite3.connect(path) as db:
            db.execute("CREATE TABLE partitions (key TEXT PRIMARY KEY, part TEXT)")
            family = ev._hash(["family", "secret-family"])
            db.execute("INSERT INTO partitions VALUES (?, 'sealed')", (family,))
        db.close()
        with self.assertRaisesRegex(ValueError, "partition"):
            self.fit(replace(self.job, examples=(replace(self.example, family=" SECRET-FAMILY "),)))
        with sqlite3.connect(path) as db:
            db.execute("DELETE FROM partitions")
            db.execute("CREATE TABLE revoked (key TEXT PRIMARY KEY)")
            db.execute("INSERT INTO revoked VALUES (?)", (self.example.key,))
        db.close()
        with self.assertRaisesRegex(ValueError, "Revoked"):
            self.fit()

    def test_unapproved_and_nonlocal_files(self):
        base = self.job.base
        for invalid in (base._replace(license="private"), base._replace(sha256="0" * 64),
                        *(base._replace(path=p) for p in
                          ("https://example.invalid/model", "//host/share", "file:///x", "model"))):
            with self.assertRaises(ValueError):
                self.fit(replace(self.job, base=invalid))
        with self.assertRaises(ValueError):
            self.fit(replace(self.job, tokenizer=base))
        for event in ("socket.connect", "socket.getaddrinfo", "socket.sendto"):
            with self.assertRaises(PermissionError):
                tr._network(event, ())
        tr._network("open", ())

    def test_budget_and_idle_gate_before_worker(self):
        for field, value in (("ram_bytes", 2**32), ("vram_bytes", 2**32), ("watts", 200),
                             ("watts", float("nan")), ("ram_bytes", 0)):
            with self.assertRaises(ValueError):
                tr.run(self.memory, self.job, self.slot(self.job, **{field: value}))
        for count in (0, True, 4097):
            with self.assertRaisesRegex(ValueError, "limits"):
                self.fit(replace(self.job, limits=tr.Limits(steps=count)))
        with mock.patch.object(tr.time, "monotonic", side_effect=[1, 999]), self.assertRaisesRegex(
                ValueError, "Wall time"):
            self.fit()
        with self.assertRaisesRegex(ValueError, "Disk"):
            self.fit(replace(self.job, limits=tr.Limits(disk_bytes=10)))
        result = tr.run(self.memory, self.job, self.slot(self.job, idle=False))
        self.assertEqual(result, dict(status="paused", checkpoint=None))
        self.assertFalse(tr._path(self.memory, self.job).exists())

    def pause(self):
        path = tr._path(self.memory, self.job)
        sample = self.slot(self.job)

        def monitor(pid):
            if path.exists() and json.loads(path.read_bytes())["manifest"]["steps"] == 2:
                return replace(sample(pid), idle=False)
            return sample(pid)

        result = tr.run(self.memory, self.job, monitor)
        self.assertEqual(result["status"], "paused")
        self.assertEqual(result["checkpoint"], cm._digest(path.read_bytes()))
        return result["checkpoint"]

    def test_pause_resume_matches_uninterrupted(self):
        digest = self.pause()
        with self.assertRaisesRegex(ValueError, "Changed manifest"):
            tr.verify(self.memory, self.job, digest)
        with self.assertRaises(PermissionError):
            tr.run(self.memory, self.job, self.slot(self.job, grant=""), resume=digest)
        with self.assertRaisesRegex(ValueError, "digest"):
            self.fit(resume="bad")
        done = self.fit(resume=digest)["manifest"]
        control = self.fit(replace(self.job, name="control"))["manifest"]
        self.assertEqual(done["adapter_sha256"], control["adapter_sha256"])
        self.assertEqual(done["loss_history"], control["loss_history"])

    def test_revoke_while_checkpoint_is_staged(self):
        digest = self.pause()
        path = tr._path(self.memory, self.job)
        original = tr.os.fsync

        def revoke(fd):
            original(fd)
            self.memory.revoke("lab", self.example.key)

        with mock.patch.object(tr.os, "fsync", revoke), self.assertRaisesRegex(ValueError, "revoked"):
            self.fit(resume=digest)
        self.assertEqual(cm._digest(path.read_bytes()), digest)
        with self.assertRaisesRegex(ValueError, "revoked"):
            self.fit(resume=digest)

    def test_interrupt_and_changed_base(self):
        digest = self.pause()
        path = tr._path(self.memory, self.job)
        with mock.patch.object(tr, "_agree", side_effect=KeyboardInterrupt), self.assertRaises(
                KeyboardInterrupt):
            self.fit(resume=digest)
        self.assertEqual(cm._digest(path.read_bytes()), digest)
        self.job.base.path.write_bytes(b"changed")
        with self.assertRaisesRegex(ValueError, "Unapproved"):
            self.fit(resume=digest)

    def test_bad_gradient_or_device_result(self):
        expected = (0.5, dict(a=[[1.0]], b=[[0.2], [0.3]]))
        for bad in ((float("nan"), expected[1]), (0.5, dict(expected[1], a=[[float("inf")]])),
                    (0.5, dict(expected[1], b=[[1], [1]]))):
            with self.assertRaises(ValueError):
                tr._agree(bad, expected)

    def test_share_only_with_separate_permission(self):
        private = self.fit()
        with self.assertRaisesRegex(ValueError, "redistribution"):
            tr.model_pack(self.memory, self.job, private["sha256"], license="MIT")
        job = replace(self.job, examples=(replace(self.example, redistributable=True),))
        result = self.fit(job)
        with self.assertRaisesRegex(ValueError, "license"):
            tr.model_pack(self.memory, job, result["sha256"], license="unknown")
        raw, digest = tr.model_pack(self.memory, job, result["sha256"], license="MIT")
        info = tr.verify_pack(raw, digest)
        self.assertEqual(info["adapter_sha256"], result["manifest"]["adapter_sha256"])
        for marker in (b"secret-family", b"private-name", b"private-canary", b"Check R1",
                       self.example.key.encode()):
            self.assertNotIn(marker, raw)
        with self.assertRaisesRegex(ValueError, "digest"):
            tr.verify_pack(raw + b"bad", digest)
        changed = BytesIO()
        with zipfile.ZipFile(changed, "w") as archive:
            archive.writestr("manifest.json", cm.canonical_json(info))
            archive.writestr("adapter.json", b"{}")
        with self.assertRaisesRegex(ValueError, "Invalid Model Pack"):
            tr.verify_pack(changed.getvalue(), cm._digest(changed.getvalue()))
        self.memory.revoke("lab", self.example.key)
        with self.assertRaisesRegex(ValueError, "revoked"):
            tr.model_pack(self.memory, job, result["sha256"], license="MIT")

    def test_tamper_with_artifact(self):
        result = self.fit()
        raw = result["path"].read_bytes()
        for key, value in (("adapter_sha256", "0" * 64), ("steps", -1),
                           ("extra_private_data", "private"), ("resources", {}),
                           ("cpu_sha256", "0" * 64), ("state", "active")):
            doc = json.loads(raw)
            doc["manifest"][key] = value
            altered = cm.canonical_json(doc)
            result["path"].write_bytes(altered)
            with self.assertRaises(ValueError):
                tr.verify(self.memory, self.job, cm._digest(altered))
        with self.assertRaisesRegex(ValueError, "digest"):
            tr.verify(self.memory, self.job, result["sha256"])

    def test_probe_device_routing_and_worker_errors(self):
        self.assertFalse(tr.probe("reference")["qualified"])
        self.assertIn("backward", tr.probe("vulkan")["reason"])
        created = []
        real_mkdtemp = tr.tempfile.mkdtemp
        def track_mkdtemp(*args, **kwargs):
            path = real_mkdtemp(*args, **kwargs)
            created.append(path)
            return path
        try:
            with mock.patch.object(tr.tempfile, "mkdtemp", side_effect=track_mkdtemp), \
                    mock.patch("os.rmdir", side_effect=PermissionError(32, "in use")) as rmdir:
                self.assertIn("backward", tr.probe("vulkan")["reason"])
            self.assertTrue(rmdir.called)
        finally:
            for path in created:
                shutil.rmtree(path, ignore_errors=True)
        self.assertEqual(tr.probe("reference", seconds=0)["status"], "unavailable")
        for backend in ("mlx", "hip", "cuda", "directml", "torch-cpu"):
            with mock.patch.object(tr.subprocess, "Popen", side_effect=OSError("missing")) as launch:
                self.assertEqual(tr.probe(backend)["status"], "unavailable")
                self.assertEqual(launch.call_args.args[0][-1], backend)
                self.assertEqual(launch.call_args.kwargs["env"]["HF_HUB_OFFLINE"], "1")
        hardware = mock.Mock()
        hardware.cuda.is_available.return_value = True
        hardware.version.hip = "7.2"
        self.assertEqual(tr._torch_device(hardware, "hip")[2], "7.2")
        with self.assertRaisesRegex(ValueError, "cuda"):
            tr._torch_device(hardware, "cuda")
        hardware.version.hip = None
        self.assertEqual(tr._torch_device(hardware, "cuda")[0], "cuda:0")
        with mock.patch.dict(sys.modules, {"torch_directml": mock.Mock()}):
            self.assertEqual(tr._torch_device(hardware, "directml")[2], "DirectML")

    def test_missing_metal_or_package_manifest(self):
        mlx = mock.Mock()
        mlx.core.metal.is_available.return_value = False
        modules = {"mlx": mlx, "mlx.core": mlx.core, "mlx.nn": mlx.nn,
                   "mlx.optimizers": mlx.optimizers, "mlx_lm.tuner.lora": mock.Mock()}
        with mock.patch.dict(sys.modules, modules), self.assertRaisesRegex(ValueError, "Metal"):
            tr._native("mlx")
        mlx.core.set_default_device.assert_not_called()
        for backend in ("mlx", "directml"):
            with mock.patch.object(tr.metadata, "distribution") as dist:
                dist.return_value.read_text.return_value = None
                with self.assertRaisesRegex(ValueError, "package manifest"):
                    tr._runtime(backend)

    def test_activity_and_memory_exhaustion_in_worker(self):
        digest = self.pause()
        path = tr._path(self.memory, self.job)
        idle = self.slot(self.job)

        def busy(pid):
            return replace(idle(pid), idle=pid is None)

        result = tr.run(self.memory, self.job, busy, resume=digest)
        self.assertEqual(result, dict(status="paused", checkpoint=digest))

        def full(pid):
            return replace(idle(pid), ram_bytes=2**32) if pid else idle(pid)

        with self.assertRaisesRegex(ValueError, "ram_bytes"):
            tr.run(self.memory, self.job, full, resume=digest)
        self.assertEqual(cm._digest(path.read_bytes()), digest)

    def test_worker_protocol(self):
        packet = [[[0, 0], [0, 0]], dict(a=[[1, 0]], b=[[0], [0]]), [[1, 0], 1], 1, 0.1]
        stdin = mock.Mock(buffer=BytesIO(cm.canonical_json(["step", packet]) + b"\n"))
        with mock.patch.object(sys, "addaudithook"), mock.patch.object(sys, "stdin", stdin), \
                mock.patch.object(sys, "stdout", StringIO()) as output:
            tr._worker("reference")
            tr._worker("vulkan")
        _, step, error = map(json.loads, output.getvalue().splitlines())
        self.assertEqual(step[1]["b"], [[0], [0.1]])
        self.assertIn("Vulkan", error["error"])

    @unittest.skipUnless(os.environ.get("KR_LORA_DEVICE"), "Optional local hardware")
    def test_native_training(self):
        import psutil
        backend = os.environ["KR_LORA_DEVICE"]
        with mock.patch.dict(os.environ, HF_HUB_OFFLINE="1", TRANSFORMERS_OFFLINE="1",
                             HF_HUB_DISABLE_TELEMETRY="1", HF_HOME=str(self.root)):
            info, step = tr._native(backend)
        info.update(tr._runtime(backend))
        args = [[[0.0, 0.0], [0.0, 0.0]], dict(a=[[1.0, 0.0]], b=[[0.0], [0.0]]),
                [[1.0, 0.0], 1], 1, 0.1]
        tr._agree(step(*args), tr._reference(*args))
        for method in ("lora", "qlora"):
            job = replace(self.job, backend=backend, method=method,
                          limits=tr.Limits(steps=12, seconds=300, ram_bytes=2**33))
            slot = self.slot(job)

            def sample(pid):
                # The test measures RAM. The power and VRAM signals are test inputs.
                rss = psutil.Process().memory_info().rss
                if pid:
                    rss += psutil.Process(pid).memory_info().rss
                return replace(slot(pid), ram_bytes=rss)

            result = tr.run(self.memory, job, sample)
            manifest, _ = tr.verify(self.memory, job, result["sha256"])
            self.assertEqual(manifest["hardware"], info)
            self.assertLess(manifest["loss_history"][-1], manifest["loss_history"][0])
            print(method, info["device"], manifest["steps"], manifest["loss_history"][0],
                  manifest["loss_history"][-1], result["path"].stat().st_size,
                  manifest["resources"]["peaks"]["ram_bytes"])


if __name__ == "__main__":
    unittest.main()
