# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 645. Exercise the standalone pipeline even when the full catalog is installed."""
import hashlib
import io
import json
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from types import SimpleNamespace
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools import prompt_to_pcb as pipeline  # noqa: E402

PROMPT = "40x30 mm board with a 5 V status LED"
EDIT = "make board 5 mm narrower"


def read(path):
    return json.loads(path.read_bytes())


class Projects(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.out = self.root / "project one"
        modules = patch.object(pipeline, "_optional", return_value=None)
        modules.start()
        self.addCleanup(modules.stop)

    def generate(self, prompt=PROMPT, **kwargs):
        return pipeline.run_prompt_to_pcb(prompt, self.out, **kwargs)

    def test_refused_cli(self):
        output = io.StringIO()
        with redirect_stdout(output):
            code = pipeline.main(["--prompt", "230V AC mains", "--out-dir", str(self.out)])
        self.assertEqual(code, 2)
        self.assertIn("refused for safety", output.getvalue())
        self.assertNotIn("{", output.getvalue())
        result = read(self.out / "pipeline_report.json")
        self.assertEqual(result["status"], "refused")
        self.assertIn("Unsafe", result["warnings"][0])
        self.assertEqual(result, read(self.out / "pipeline_report.json"))
        self.assertEqual(result["sha256"], {})
        self.assertEqual(result["stages"][-1]["stage"], "spec")
        self.assertFalse((self.out / "bom.json").exists())

    def test_no_silent_substitution(self):
        for i, text in enumerate(("medical LED", "120 V LED", "flight control", "5V relay",
                                  "12 V LED", "battery LED", "LED 5A", "4 layer LED", "LED and MCU", "")):
            with self.subTest(text=text):
                result = pipeline.run_prompt_to_pcb(text, self.root / str(i))
                self.assertIn(result["status"], ("incomplete", "refused"))
                self.assertTrue(result["warnings"])
                self.assertFalse(result["sha256"])

    def test_bad_directory(self):
        self.out.mkdir()
        (self.out / "user").write_bytes(b"keep")
        with redirect_stdout(io.StringIO()) as output:
            self.assertEqual(pipeline.main(["--prompt", PROMPT, "--out-dir", str(self.out), "--json"]), 1)
        self.assertIn("empty", json.loads(output.getvalue())["warnings"][0])
        self.assertEqual((self.out / "user").read_bytes(), b"keep")
        with self.assertRaisesRegex(ValueError, "inside"):
            pipeline.run_prompt_to_pcb(EDIT, self.out / "nested", edit_from=self.out)
        result = self.generate(EDIT, edit_from=self.out)
        self.assertIn("spec.json", result["warnings"][0])

    def test_script_entry(self):
        argv = [pipeline.__file__, "--prompt", "230 V AC mains", "--out-dir", str(self.out), "--json"]
        with patch.object(sys, "argv", argv), patch.object(sys, "path", sys.path.copy()), redirect_stdout(io.StringIO()):
            with self.assertRaises(SystemExit) as stopped:
                runpy.run_path(pipeline.__file__, run_name="__main__")
        self.assertEqual(stopped.exception.code, 2)

    def test_missing_router_and_invalid_geometry(self):
        with patch("shutil.which", return_value=None):
            result = self.generate("LED", router_bin=self.root / "missing", run_spice=False)
        self.assertEqual(result["status"], "incomplete")
        self.assertEqual([s["stage"] for s in result["stages"]], ["setup"])
        self.assertIn(str(self.root / "missing"), result["warnings"][0])
        self.assertIn("KR_ROUTER", result["warnings"][0])
        self.assertFalse((self.out / "spec.json").exists())
        pipeline._json(self.out / "spec.json", pipeline._indicator_spec(PROMPT, None))
        result = self.generate("widen", edit_from=self.out)
        self.assertIn("Standalone edits", result["warnings"][0])
        result = self.generate("make board 30 mm narrower", edit_from=self.out)
        self.assertIn("outline", result["warnings"][0])
        self.assertEqual(read(self.out / "last_attempt.json"), result)
        self.assertEqual(read(self.out / "spec.json")["board"]["width_mm"], 40)

    def test_reject_links(self):
        self.out.mkdir()
        with patch.object(Path, "is_symlink", return_value=True):
            (self.out / "spec.json").write_bytes(b"{}")
            result = self.generate(EDIT, edit_from=self.out)
        self.assertIn("links", result["warnings"][0])

    def test_run_process(self):
        self.assertEqual(pipeline._run(sys.executable, "-c", "exit(2)", partial=True), 2)
        with self.assertRaisesRegex(RuntimeError, "root cause"):
            pipeline._run(sys.executable, "-c", "raise SystemExit('root cause')")


class Imports(unittest.TestCase):
    def test_imports(self):
        self.assertIsNone(pipeline._optional("no_such_prompt_module"))
        self.assertTrue(pipeline._optional("prompt_to_pcb").run_prompt_to_pcb)
        with patch.object(pipeline.importlib, "import_module", side_effect=ModuleNotFoundError(name="dependency")):
            with self.assertRaises(ModuleNotFoundError):
                pipeline._optional("prompt_spec")


class Evidence(unittest.TestCase):
    """Inject subprocess outputs to exercise every verification decision offline."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.out = self.root / "out"
        self.route = dict(connections=3, connections_routed=3, nets_to_route=3, nets_complete=3,
                          connections_not_attempted=0, connections_off_board=0, verifier_violations=[],
                          existing_violations=[], stopped_early=False)
        self.drc = dict(kicad_version="10.0.9", violations=[], unconnected_items=[])
        self.modules = {}
        for mock in (patch.object(pipeline, "_run", side_effect=self.command),
                     patch.object(pipeline, "_optional", side_effect=self.modules.get)):
            mock.start()
            self.addCleanup(mock.stop)

    def command(self, *args, partial=False):
        if "--pcb-in" in args:
            self.assertTrue(partial)
            board = args[args.index("--pcb-in") + 1]
            shutil.copyfile(board, args[args.index("--pcb-out") + 1])
            pipeline._json(args[-1], self.route)
        elif "erc" in args:
            pipeline._json(args[-2], {"sheets": [{"violations": []}]})
        elif "drc" in args:
            self.assertIn("--refill-zones", args)
            self.assertIn("--save-board", args)
            pipeline._json(args[-2], self.drc)
        else:
            self.assertIn("svg", args)
        return 0

    def generate(self, **kwargs):
        return pipeline.run_prompt_to_pcb(PROMPT, self.out, kicad_cli="kicad-cli", **kwargs)

    def test_progress_history_and_exact_undo(self):
        events = []
        result = self.generate(progress_cb=lambda *event: events.append(event))
        self.assertEqual(result["status"], "verified")
        self.assertEqual([e[1] for e in events], [0, 10, 25, 45, 65, 85, 100])
        self.assertEqual([e[0] for e in events[:-1]], [s["stage"] for s in result["stages"]])
        self.assertEqual(result, read(self.out / "pipeline_report.json"))
        (self.out / "note").write_bytes(b"untouched\r\n")
        before = {p.name: p.read_bytes() for p in self.out.iterdir()}
        fork = self.root / "branch"
        result = pipeline.run_prompt_to_pcb(EDIT, fork, edit_from=self.out, kicad_cli="kicad-cli")
        self.assertEqual(result["status"], "verified")
        self.assertEqual(read(fork / "spec.json")["board"]["width_mm"], 35)
        self.assertEqual(read(self.out / "spec.json")["board"]["width_mm"], 40)
        snapshot = fork / "history/rev-001"
        self.assertEqual(before, {p.name: p.read_bytes() for p in snapshot.iterdir()})
        pipeline.run_prompt_to_pcb("2 mm wider", fork, edit_from=fork, kicad_cli="kicad-cli")
        self.assertEqual(read(fork / "spec.json")["board"]["width_mm"], 37)
        self.assertEqual(read(fork / "history/rev-002/spec.json")["board"]["width_mm"], 35)
        self.assertFalse((fork / "history/rev-002/history").exists())
        result = pipeline.run_prompt_to_pcb("mains", fork, edit_from=fork)
        self.assertEqual(result["status"], "refused")
        self.assertEqual(result["artifacts"], [])
        self.assertEqual(read(fork / "spec.json")["board"]["width_mm"], 37)
        result = pipeline.run_prompt_to_pcb(EDIT, fork, edit_from=fork, run_drc=False, kicad_cli="kicad-cli")
        self.assertEqual(result["status"], "needs_review")
        self.assertFalse((fork / "drc.json").exists())
        self.assertTrue((fork / "history/rev-003/drc.json").exists())
        branch = self.root / "another"
        pipeline.run_prompt_to_pcb(EDIT, branch, edit_from=fork, kicad_cli="kicad-cli")
        self.assertEqual(read(branch / "history/rev-001/spec.json"), read(self.out / "spec.json"))

    def test_skip_or_missing_cli(self):
        with patch("shutil.which", return_value=None), redirect_stdout(io.StringIO()) as log:
            self.assertEqual(pipeline.main(["--prompt", PROMPT, "--out-dir", str(self.out), "--no-drc"]), 0)
        self.assertIn("needs_review", log.getvalue())
        self.assertIn("disabled", log.getvalue())
        with patch("shutil.which", return_value=None):
            result = pipeline.run_prompt_to_pcb(PROMPT, self.root / "other")
        self.assertEqual(result["status"], "needs_review")
        self.assertIsNone(result["drc_summary"]["violations"])
        self.assertIn("unavailable", result["warnings"][0])

    def test_native_verifier_and_connection_gates(self):
        for key, value in (("connections_routed", 2), ("verifier_violations", ["short"]),
                           ("connections_not_attempted", 1), ("nets_complete", 2), ("stopped_early", True)):
            with self.subTest(key=key), patch.dict(self.route, {key: value}):
                self.out = self.root / key
                result = self.generate()
                self.assertEqual(result["status"], "incomplete")
                self.assertEqual(result["stages"][-2]["status"], "incomplete")
                self.assertEqual(result["drc_summary"]["violations"], 0)

    def test_drc_and_version_gates(self):
        for key, value, expected in (("violations", [{}], "incomplete"), ("unconnected_items", [{}], "incomplete"),
                                     ("violations", None, "incomplete"), ("kicad_version", "9.0", "needs_review")):
            with self.subTest(key=key), patch.dict(self.drc, {key: value}):
                self.out = self.root / (key + str(value))
                result = self.generate()
                self.assertEqual(result["status"], expected)
                self.assertTrue(result["warnings"])

    def test_companion_contract_and_catalog(self):
        spec = pipeline._indicator_spec(PROMPT, None)
        checks = dict(verified_parts=[dict(part_id="R", sha256="digest")], passed=True, ready_to_fab=False)
        placement = {"legal": True}

        def schematic(s, folder):
            pipeline._indicator_schematic(s, folder, True)
            netlist = read(folder / "netlist.json")
            for part in netlist["components"]:
                part.pop("verified")
                part["part_id"] = "R"
            pipeline._json(folder / "netlist.json", netlist)

        def verify(folder, *, run_spice, run_erc):
            self.assertTrue(run_spice and run_erc)
            pipeline._json(folder / "schematic_report.json", checks)
            return checks

        def build(s, netlist, folder):
            pipeline._indicator_board(s, netlist, folder)
            pipeline._json(folder / "placement_report.json", placement)

        self.modules.update(prompt_spec=SimpleNamespace(compile_prompt_to_spec=lambda text: spec,
                                                        apply_prompt_edit=lambda prior, text: spec),
                            prompt_schematic=SimpleNamespace(synthesize_schematic=schematic, verify_schematic=verify),
                            prompt_board_build=SimpleNamespace(build_kicad_pcb=build))
        self.assertEqual(self.generate()["status"], "verified")
        checks["spice"] = {"status": "failed"}
        self.assertEqual(self.generate(edit_from=self.out)["status"], "needs_review")
        checks["spice"] = {"status": "passed"}
        spec["safety"]["status"] = "review_required"
        self.assertEqual(self.generate(edit_from=self.out)["status"], "needs_review")
        spec["safety"]["status"] = "ok"
        checks["verified_parts"] = []
        result = self.generate(edit_from=self.out)
        self.assertEqual(result["status"], "needs_review")
        self.assertEqual(result["bom_summary"]["unverified"], ["J1", "R1", "D1"])
        placement["legal"] = False
        self.assertEqual(self.generate(edit_from=self.out)["status"], "incomplete")
        spec["project_name"] = "../bad"
        self.assertIn("Unsafe", self.generate(edit_from=self.out)["warnings"][0])
        spec["safety"]["status"] = "refused"
        self.assertEqual(self.generate(edit_from=self.out)["status"], "refused")

    def test_partial_install_and_missing_artifacts(self):
        spec = pipeline._indicator_spec(PROMPT, None)
        spec.pop("standalone")
        self.modules["prompt_spec"] = SimpleNamespace(compile_prompt_to_spec=lambda text: spec)
        self.assertIn("prompt_schematic", self.generate()["warnings"][0])
        with self.assertRaisesRegex(ValueError, "prompt_board_build"):
            pipeline._indicator_board(spec, {}, self.root)
        self.modules.clear()
        self.out = self.root / "no_board"
        self.modules["prompt_board_build"] = SimpleNamespace(build_kicad_pcb=lambda *a: None)
        self.assertIn("preview missing", self.generate()["warnings"][0])

        def missing_sheet(s, folder):
            pipeline._json(folder / "netlist.json", {"components": []})
            pipeline._json(folder / "bom.json", [])

        self.out = self.root / "no_sheet"
        self.modules["prompt_schematic"] = SimpleNamespace(synthesize_schematic=missing_sheet,
                                                          verify_schematic=lambda *a, **k: {})
        self.assertIn("Missing project", self.generate()["warnings"][0])


class Live(unittest.TestCase):
    def test_native_cli_and_saved_copper(self):
        router = os.environ.get("KR_ROUTER") or shutil.which("hyperroute")
        cli = shutil.which("kicad-cli")
        if not router or not cli:
            if os.getenv("KR_REQUIRE_LIVE") == "1":
                self.fail("KR_ROUTER and kicad-cli are required")
            self.skipTest("set KR_ROUTER and install kicad-cli")
        with tempfile.TemporaryDirectory() as tmp, patch.object(pipeline, "_optional", return_value=None):
            root = Path(tmp)
            router = str(Path(router).resolve())
            args = dict(router_bin=router, kicad_cli=cli)
            first = pipeline.run_prompt_to_pcb(PROMPT, root / "one", **args)
            second = pipeline.run_prompt_to_pcb(PROMPT, root / "two", **args)
            self.assertEqual(first["status"], "verified", first["warnings"])
            self.assertEqual(first["sha256"], second["sha256"])
            self.assertEqual(len(first["sha256"]), 3)
            for name, digest in first["sha256"].items():
                self.assertEqual(hashlib.sha256((root / "one" / name).read_bytes()).hexdigest(), digest)
            self.assertIn(b"(filled_polygon", (root / "one/indicator.kicad_pcb").read_bytes())
            self.assertEqual(first["routing_summary"]["routed"], 3)
            self.assertGreater(first["routing_summary"]["length_mm"], 0)
            self.assertEqual(first["drc_summary"]["unconnected"], 0)
            self.assertEqual(first["drc_summary"]["violations"], 0)
            self.assertEqual(first["erc"]["errors"], 0)
            self.assertIn("<svg", (root / "one/preview.svg").read_text(encoding="utf-8"))
            for flags, code in [(["--prompt", '230V mains " & echo BAD > marker', "--prompt-out", "a b"], 2),
                                (["--prompt-edit", "old"], 64), (["--prompt"], 64),
                                (["--prompt", "text", "--prompt", "other"], 64)]:
                result = subprocess.run([router, *flags], cwd=root, capture_output=True,
                                        creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
                self.assertEqual(result.returncode, code, result.stdout + result.stderr)
            self.assertEqual(read(root / "a b/pipeline_report.json")["status"], "refused")
            self.assertFalse((root / "marker").exists())


if __name__ == "__main__":
    unittest.main()
