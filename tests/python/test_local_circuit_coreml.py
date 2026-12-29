# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Exercise the item 589 comparison without an Apple SDK or a network connection."""
from concurrent.futures import ThreadPoolExecutor
import io
import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import threading
from types import SimpleNamespace as NS
import unittest
from unittest import mock

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import test_local_circuit_llm as fixture
from test_circuit_memory import cm, divider, snapshot, write_project
import local_circuit_coreml as ml


class Tensor(list):
    def __init__(self, rows):
        super().__init__(rows)
        self.shape = (len(rows), len(rows[0]))

    def __setitem__(self, index, value):
        i, j = index
        self[i][j] = value


class Builder:
    """Test the actual context-to-count mapping with ordinary Python lists."""
    TensorSpec = NS

    @staticmethod
    def program(input_specs, opset_version):
        return lambda func: func(input_specs[0])

    @staticmethod
    def cast(x, dtype):
        return x

    @staticmethod
    def linear(x, weight):
        assert len(weight[0]) == x.shape[1]
        return weight


def fake_modules():
    def convert(program, **options):
        def save(path):
            Path(path).mkdir()
            (Path(path) / "weights").write_text(json.dumps(program), encoding="ascii")
        return NS(save=save)

    def compile_model(path, destination_path):
        Path(destination_path).mkdir()
        (Path(destination_path) / "data").write_bytes((Path(path) / "weights").read_bytes())

    def load(path, compute_units):
        weights = json.loads((Path(path) / "data").read_bytes())

        def predict(inputs):
            column = inputs["context"][0].index(1)
            return {"scores": Tensor([[row[column] for row in weights]])}
        return NS(predict=predict)

    def plan(path, compute_units):
        operations = [NS(operator_name="linear"), NS(operator_name="cast")]
        program = NS(functions={"main": NS(block=NS(operations=operations))})
        usage = NS(preferred_compute_device=Builder(), supported_compute_devices=[Builder()])
        return NS(model_structure=NS(program=program),
                  get_compute_device_usage_for_mlprogram_operation=lambda op:
                  usage if op.operator_name == "linear" else None)

    ct = NS(__version__=ml.CONVERTER, converters=NS(mil=NS(Builder=Builder)),
            precision=NS(FLOAT32="float32"), target=NS(macOS15=15),
            ComputeUnit=NS(**{unit: unit for unit in ml.UNITS}), convert=convert,
            models=NS(utils=NS(compile_model=compile_model), CompiledMLModel=load,
                      MLModel=NS(get_available_compute_devices=lambda: [Builder()])))
    def asarray(rows, dtype):
        fmt = {"float16": "e", "float32": "f"}[dtype]
        return [[struct.unpack(fmt, struct.pack(fmt, x))[0] for x in row] for row in rows]

    np = NS(asarray=asarray, zeros=lambda shape, dtype: Tensor([[0] * shape[1]]))
    return {"coremltools": ct, "numpy": np,
            "coremltools.models.compute_plan": NS(MLComputePlan=NS(load_from_path=plan))}


def simulated(folder, **job):
    # Use the same stream format as the interpreter boundary.
    return dict(ml._native(json.loads(ml._json(job)), Path(folder)),
                peak_rss_bytes=12345, network_attempts=0)


class Host(unittest.TestCase):
    def test_availability(self):
        with mock.patch.object(ml, "_run") as run, mock.patch.object(ml, "_system", return_value="test"):
            run.return_value = dict(status="available", units=ml.UNITS)
            for system, release, arch, status in [
                    ("Windows", "", "AMD64", "unavailable"), ("Linux", "", "arm64", "unavailable"),
                    ("Darwin", "14.6", "arm64", "unsupported_os"),
                    ("Darwin", "15.2", "x86_64", "unavailable"),
                    ("Darwin", "15.0", "arm64", "available"),
                    ("Darwin", "26.1", "arm64", "available")]:
                with self.subTest(system=system, release=release), \
                        mock.patch.object(ml.platform, "system", return_value=system), \
                        mock.patch.object(ml.platform, "mac_ver", return_value=(release,)), \
                        mock.patch.object(ml.platform, "machine", return_value=arch):
                    host = ml.availability()
                    self.assertEqual(host["status"], status)
                    if status == "available":
                        self.assertEqual(host["chip"], "test")
                        self.assertEqual(host["sdk"], "test")
            self.assertEqual(run.call_count, 2)
        self.assertEqual(ml._system(sys.executable, "-I", "-c", "print(26)"), "26")
        self.assertEqual(ml._system(sys.executable, "-I", "-c", "exit(1)"), "unknown")

    def test_package_and_compute_plan_requirements(self):
        with mock.patch.dict(sys.modules, fake_modules()):
            ct = sys.modules["coremltools"]
            self.assertEqual(ml._native(dict(task="probe"), None)["units"], list(ml.UNITS))
            ct.models.CompiledMLModel = None
            with self.assertRaisesRegex(ValueError, "compiled model"):
                ml._native(dict(task="probe"), None)
            ct.__version__ = "other"
            with self.assertRaisesRegex(ValueError, "Expected coremltools"):
                ml._native(dict(task="probe"), None)
        with mock.patch.dict(sys.modules, {"coremltools": None}):
            self.assertIn("coremltools", self.worker({"task": "probe"})["reason"])

    def test_probe_requires_native_devices_even_when_wrappers_import(self):
        with mock.patch.dict(sys.modules, fake_modules()):
            model = sys.modules["coremltools"].models.MLModel
            self.assertEqual(self.worker({"task": "probe"})["available_devices"], ["Builder"])
            model.get_available_compute_devices = mock.Mock(side_effect=AttributeError("missing proxy"))
            report = self.worker({"task": "probe"})
            self.assertEqual(report["status"], "unavailable")
            self.assertIn("Missing native", report["reason"])
            model.get_available_compute_devices = lambda: []
            self.assertEqual(self.worker({"task": "probe"})["status"], "unavailable")

    def test_failed_probe_and_network_attempt(self):
        with mock.patch.object(ml.platform, "system", return_value="Darwin"), \
                mock.patch.object(ml.platform, "mac_ver", return_value=("26.0",)), \
                mock.patch.object(ml.platform, "machine", return_value="arm64"), \
                mock.patch.object(ml, "_system", return_value="unknown"), \
                mock.patch.object(subprocess, "run") as run:
            for count in (1, False, 0.0, None):
                with self.subTest(count=count):
                    run.return_value = NS(stdout=ml._json(dict(network_attempts=count)))
                    host = ml.availability()
                    self.assertEqual(host["status"], "unavailable")
                    self.assertIn("network attempt", host["reason"])

    def worker(self, job):
        output = io.BytesIO()
        with mock.patch.object(sys, "addaudithook") as hook, \
                mock.patch.object(sys, "stdin", NS(buffer=io.BytesIO(ml._json(job)))), \
                mock.patch.object(sys, "stdout", NS(buffer=output)):
            ml._worker()
            with self.assertRaises(PermissionError):
                hook.call_args.args[0]("socket.connect", ())
        return json.loads(output.getvalue())

    def test_unsupported_operation_and_cache_refusal(self):
        with tempfile.TemporaryDirectory() as folder, mock.patch.dict(sys.modules, fake_modules()), \
                mock.patch.object(Path, "cwd", return_value=Path(folder)):
            ct = sys.modules["coremltools"]
            convert = ct.convert
            ct.convert = mock.Mock(side_effect=NotImplementedError("unsupported operation: linear"))
            job = dict(task="convert", precision="float32", weights=[[1]])
            failed = self.worker(job)
            self.assertEqual(failed["reason"], "unsupported operation: linear")
            self.assertEqual(ct.convert.call_count, 1)
            self.assertEqual(list(Path(folder).iterdir()), [])
            ct.convert = convert
            manifest = self.worker(job)["compiled"]
            cache = Path(folder) / "float32.mlmodelc"
            (cache / "data").write_bytes(b"stale")
            ct.models.CompiledMLModel = mock.Mock()
            refusal = self.worker(dict(task="predict", precision="float32", compiled=manifest))
            self.assertEqual(refusal["reason"], "Corrupt compiled cache")
            ct.models.CompiledMLModel.assert_not_called()
            with self.assertRaisesRegex(ValueError, "Missing"):
                ml._artifact(Path(folder) / "missing.mlpackage")
            with self.assertRaisesRegex(ValueError, "range"):
                simulated(folder, task="convert", precision="float16", weights=[[65505]])

    def test_invalid_scores_and_decoder_limits(self):
        model = mock.Mock()
        np = fake_modules()["numpy"]
        args = (model, np, ["a"], {("a", "a"): 0})
        self.assertEqual(ml._decode(*args, ("b", "a")), "unknown")
        model.predict.return_value = {"out": Tensor([[1]])}
        self.assertEqual(ml._decode(*args, ("a", "a")), "unknown")
        self.assertEqual(model.predict.call_count, ml.cpu.MAX_WORDS)
        model.predict.return_value = {"out": Tensor([[float("nan")]])}
        with self.assertRaisesRegex(ValueError, "scores"):
            ml._decode(*args, ("a", "a"))


class Comparison(unittest.TestCase):
    def setUp(self):
        self.case = fixture.LocalAdvice()
        self.case.setUp()
        self.addCleanup(self.case.doCleanups)
        self.host = dict(status="available", units=ml.UNITS)
        self.reader = self.case.reader
        self.selection = self.case.selection

    def authority(self):
        return dict(route_hashes={p.name: ml.cpu._digest(p.read_bytes())
                                  for p in self.case.b.glob("default.*")},
                    verdicts=self.case.target["checks"])

    def compare(self, reader=None, selection=None, authority=None):
        return ml.compare(reader or self.reader, *(selection or self.selection),
                          model=self.case.model, authoritative=authority or self.authority)

    def matrix(self, run=simulated, **kwargs):
        with mock.patch.dict(sys.modules, fake_modules()), \
                mock.patch.object(ml, "availability", return_value=self.host), \
                mock.patch.object(ml, "_run", side_effect=run):
            return self.compare(**kwargs)

    def test_both_precisions_all_units_and_exact_cpu_parity(self):
        before = snapshot(self.case.b, self.case.library)
        control = self.case.explain()
        with mock.patch.object(socket, "socket", side_effect=AssertionError("network")):
            report = self.matrix()
        self.assertEqual(report["status"], "verified", report.get("reason"))
        for arm in ml.ARMS:
            self.assertEqual(report[arm], control[arm])
        self.assertEqual(len(report["variants"]), 8)
        for row in report["variants"]:
            self.assertEqual(row["verified"], 2)
            self.assertEqual(row["refusals"], 0)
            self.assertEqual(row["observed_devices"], "unknown")
            self.assertEqual(row["compute_plan"][0]["operation"], "linear")
            self.assertEqual(row["compute_plan"][1]["preferred"], "unknown")
            self.assertEqual(row["pins"]["weights"], self.case.model.model.sha256)
            self.assertEqual(row["pins"]["tokenizer"], self.case.model.tokenizer.sha256)
            self.assertEqual(row["peak_rss_bytes"], 12345)
            self.assertEqual(row["conversion_peak_rss_bytes"], 12345)
            self.assertEqual(row["conversion_network_attempts"], 0)
            self.assertEqual(row["prediction_network_attempts"], 0)
            self.assertGreater(row["package"]["bytes"], 0)
        self.assertEqual(snapshot(self.case.b, self.case.library), before)

    def test_cold_start_in_fresh_processes_and_pin_check(self):
        self.case.save("Check R2 pin 1", self.case.key)
        launch = subprocess.run
        jobs = []

        def run(args, **kwargs):
            if "local_circuit_coreml as helper" in args[4]:
                jobs.append(json.loads(kwargs["input"]))
                args[4] = (f"import sys; sys.path.insert(0, {str(HERE)!r}); "
                           "from test_local_circuit_coreml import fake_modules; "
                           "sys.modules.update(fake_modules()); " + args[4])
            return launch(args, **kwargs)

        with mock.patch.object(ml, "availability", return_value=self.host), \
                mock.patch.object(subprocess, "run", run):
            report = self.compare()
        self.assertEqual(report["status"], "verified", report.get("reason"))
        self.assertEqual(report["with_example"]["check"], "selected_pin_map")
        predictions = [job for job in jobs if job["task"] == "predict"]
        self.assertEqual(len(predictions), 8)
        for job in predictions:
            self.assertEqual(job["prompts"], [["divider", "alone"], ["selection", "example"]])
            self.assertNotIn("R99", str(job))
            self.assertNotIn("private note", str(job))

    def test_unverified_output_or_lost_answer_discards_both_replies(self):
        self.check_rounded_tie(self.matrix)

    @unittest.skipUnless(os.environ.get("KR_REQUIRE_COREML") == "1", "Needs native Apple silicon")
    def test_native_rounded_tie_discards_both_replies(self):
        self.check_rounded_tie(self.compare)

    def check_rounded_tie(self, compare):
        # A smaller index wins a rounded tie. The CPU and float32 still prefer "compare".
        words = self.case.model.tokenizer.read("words")
        triples = self.case.model.model.read("trigrams")
        pair = [words.index("divider"), words.index("example")]
        triples.extend([pair + [words.index("compare"), 2049], pair + [words.index("."), 2048]])
        path = self.case.model.model.path
        path.write_bytes(ml._json(dict(version=1, license=ml.cpu.LICENSE, trigrams=triples)))
        self.case.model = self.case.model._replace(model=fixture.approve(path))
        report = compare()
        self.assertEqual(report["status"], "unknown")
        self.assertEqual([r["refusals"] for r in report["variants"]], [0] * 4 + [1] * 4)
        self.assertEqual(report["evidence"], self.reader.query(*self.selection))
        for arm in ml.ARMS:
            self.assertNotIn(arm, report)
        self.assertNotIn("facts", report)

    def test_invented_claims_and_partial_reply(self):
        for field in ("objects", "divider", "sources", "command", "prerequisites", "check", "sentences"):
            with self.subTest(field=field):
                def inject(folder, **job):
                    result = simulated(folder, **job)
                    if job.get("unit") == "CPU_AND_GPU":
                        result[field] = ["invented claim"]
                    return result

                report = self.matrix(inject)
                self.assertEqual(report["status"], "unknown")
                self.assertNotIn("invented claim", str(report))
                self.assertNotIn("with_example", report)
                self.assertEqual(report["evidence"], self.reader.query(*self.selection))

    def test_failed_conversion_missing_control_and_unsupported_units(self):
        def refuse(folder, **job):
            if job["precision"] == "float16":
                self.assertEqual(job["task"], "convert")
                return {"reason": "unsupported operation: linear"}
            return simulated(folder, **job)

        self.host["units"] = ["CPU_ONLY"]
        report = self.matrix(refuse)
        self.assertEqual(report["variants"][1]["reason"], "Unsupported compute units")
        self.assertEqual(report["variants"][1]["prediction_network_attempts"], "unknown")
        self.assertEqual(report["variants"][-1]["reason"], "unsupported operation: linear")
        self.assertNotIn("with_example", report)
        self.case.model.tokenizer.path.write_bytes(b"changed")
        self.assertEqual(self.matrix()["reason"], "No verified portable control")
        self.host["status"] = "unavailable"
        self.assertEqual(self.matrix()["evidence"], self.reader.query(*self.selection))

    def test_route_or_reference_change_and_revocation(self):
        for change in ("route", "verdict", "permission", "timeout", "cache"):
            with self.subTest(change=change):
                def mutate(folder, **job):
                    result = simulated(folder, **job)
                    if job["task"] == "predict":
                        if change == "route":
                            (self.case.b / "default.ses").write_bytes(b"changed")
                        elif change == "verdict":
                            self.case.target["checks"]["new"] = "fail"
                        elif change == "permission":
                            self.reader.read = frozenset()
                        elif change == "timeout":
                            raise subprocess.TimeoutExpired("helper", 1)
                        else:
                            return {"reason": "Corrupt compiled cache"}
                    return result

                report = self.matrix(mutate)
                self.assertEqual(report["status"], "unknown")
                self.assertNotIn("with_example", report)
                if change in ("route", "verdict"):
                    self.assertEqual(report["reason"], "Route hashes or verdicts changed")
                if change == "permission":
                    self.assertNotIn("current", report["evidence"])
                    self.reader = self.case.restart()

    def test_two_projects_have_separate_process_state_and_artifacts(self):
        second = self.case.b.parent / "C"
        write_project(second, divider("R40", "R41", "U3", "high", "tap", "low"))
        other = cm.CircuitMemory(self.case.library, second, allow_read=["lab"])
        folders = set()
        barrier = threading.Barrier(2)

        def overlap(folder, **job):
            if job["task"] == "convert" and job["precision"] == "float32":
                folders.add(folder)
                barrier.wait(timeout=30)
            return simulated(folder, **job)

        with mock.patch.dict(sys.modules, fake_modules()), \
                mock.patch.object(ml, "availability", return_value=self.host), \
                mock.patch.object(ml, "_run", side_effect=overlap), ThreadPoolExecutor(2) as pool:
            first = pool.submit(self.compare)
            second = pool.submit(self.compare, other, ("facts.json", "design.sch", ["R40", "R41"]))
            for task, top, excluded in ((first, "R99", "R40"), (second, "R40", "R99")):
                report = task.result()
                self.assertEqual(report["with_example"]["facts"]["divider"]["upper"], top)
                self.assertNotIn(excluded, str(report))
        self.assertEqual(len(folders), 2)
        self.assertTrue(all(not Path(path).exists() for path in folders))

    @unittest.skipUnless(os.environ.get("KR_REQUIRE_COREML") == "1", "Needs native Apple silicon")
    def test_native_matrix(self):
        before = snapshot(self.case.b, self.case.library)
        control = self.case.explain()
        report = self.compare()
        self.assertEqual(report["status"], "verified", report)
        self.assertEqual(snapshot(self.case.b, self.case.library), before)
        self.assertTrue(report["host"]["available_devices"])
        self.assertEqual(report["host"]["network_attempts"], 0)
        for arm in ml.ARMS:
            self.assertEqual(report[arm], control[arm])
        self.assertCountEqual(
            [(r["pins"]["weight_precision"], r["requested_units"]) for r in report["variants"]],
            [(p, u) for p in ml.PRECISIONS for u in ml.UNITS])
        for row in report["variants"]:
            self.assertEqual((row["verified"], row["refusals"]), (2, 0))
            self.assertEqual(row["conversion_network_attempts"], 0)
            self.assertEqual(row["prediction_network_attempts"], 0)
            self.assertEqual(row["observed_devices"], "unknown")


if __name__ == "__main__":
    unittest.main()
