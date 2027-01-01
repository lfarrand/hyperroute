# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Exercise the studio over real loopback HTTP, without a GUI, router, or external service."""
import hashlib
import html
from http.client import HTTPConnection
import json
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import tempfile
import threading
import types
import unittest
from unittest import mock
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))

from kicad_plugin.hyperroute_ipc import prompt_studio as bridge
from tools import prompt_studio_ui as ui
from tools import prompt_ai_translator as translator, prompt_schematic, prompt_spec


PCB = """(kicad_pcb
 (gr_rect (start 0 0) (end 25 15) (layer "Edge.Cuts"))
 (gr_text "A<&>" (at 12 2 90) (layer "F.SilkS") (effects (font (size 1 1))))
 (gr_line (start 5 4) (end 6 4) (layer "F.SilkS"))
 (footprint "Test:R" (layer "F.Cu") (at 5 6 90)
   (property "Reference" "R1" (at 0 -2) (layer "F.SilkS"))
   (property "Value" "Hidden" (at 0 2) (layer "F.SilkS") (hide yes))
   (fp_circle (center 0 0) (end 0 1) (layer "F.SilkS"))
   (pad "1" smd rect (at 0 0 90) (size 1 2) (layers "F.Cu") (net "IN")))
 (segment (start 5 6) (end 12 6) (width 0.25) (layer "F.Cu") (net "IN"))
 (via (at 12 6) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net "IN")))"""
PART = {"ref": "R1", "value": "10k", "pinout": ["IN", "OUT"], "verified": True, "footprint": "Test:R"}


def generate(prompt, out_dir, *, progress_cb, edit_from=None):
    for stage in ("history", "spec", "parts", "schematic", "placement", "routing", "verification", "complete"):
        progress_cb(stage, 50, stage)
    if edit_from:
        (out_dir / "history").mkdir()
        (out_dir / "history" / "before.kicad_pcb").write_bytes((edit_from / "test.kicad_pcb").read_bytes())
    (out_dir / "test.kicad_pcb").write_bytes(PCB.replace("25 15", "20 15" if edit_from else "25 15").encode())
    (out_dir / "test.kicad_pro").write_bytes(b"{}")
    (out_dir / "bom.json").write_text(json.dumps({"parts": [PART]}))
    (out_dir / "spec.json").write_text(json.dumps({"clarifying_questions": ["Which connector?"]}))
    return {"status": "verified", "assumptions": ["Two layers"], "warnings": [],
            "drc_summary": {"violations": 0, "unconnected": 0}, "routing_summary": {"routed": 2, "total": 2},
            "spice": {"status": "passed"}, "stages": [{"stage": "spice", "status": "passed"}]}


def circuit(prompt, out_dir, *, progress_cb, edit_from=None):
    """Use real compiler and catalog data with the fixture's routing proof."""
    result = generate(prompt, out_dir, progress_cb=progress_cb, edit_from=edit_from)
    if edit_from:
        spec = prompt_spec.apply_prompt_edit(json.loads((edit_from / "spec.json").read_bytes()), prompt)
    else:
        spec = prompt_spec.compile_prompt_to_spec(prompt)
    (out_dir / "spec.json").write_bytes(json.dumps(spec).encode())
    result["bom"] = [dict(part, verified=True) for part in prompt_schematic._Board(spec).components]
    return result


class ControllerTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.opened = []
        self.controller = bridge.PromptStudioController(self.root, generate, self.opened.append)

    def test_cancellation_survives_locked_staging_folder(self):
        previous = self.controller.submit_prompt("LED")

        def cancel(*_):
            raise bridge.CancelledError("cancelled by user")

        with mock.patch.object(os, "rmdir", side_effect=PermissionError("busy")) as remove:
            with self.assertRaisesRegex(bridge.CancelledError, "cancelled by user"):
                self.controller.submit_edit("move LED", cancel)
            remove.assert_called()
        self.assertEqual(self.controller.current, previous)

    def test_edit_undo_and_explicit_open_are_isolated(self):
        active = self.root / "open.kicad_pcb"
        active.write_bytes(b"original")
        c = self.controller
        self.assertEqual(len(c.list_templates()), 5)
        with self.assertRaises(ValueError):
            c.submit_edit("edit")
        with self.assertRaises(ValueError):
            c.submit_prompt(" ")
        with self.assertRaises(ValueError):
            c.open_generated_project()
        first = c.submit_prompt("LED")
        self.assertEqual(first["status"], "verified")
        second = c.submit_edit("5 mm narrower")
        self.assertNotEqual(first["folder"], second["folder"])
        self.assertIn("20 15", c.board_text())
        c.submit_edit("4 layers")
        second["edits"].clear()
        self.assertEqual(c.undo_last_edit()["edits"], ["5 mm narrower"])
        self.assertEqual(c.undo_last_edit(), first)
        self.assertEqual(c.board_text(), PCB)
        self.assertEqual(self.opened, [])
        self.assertEqual(c.open_generated_project(), Path(first["project"]))
        self.assertEqual(self.opened, [Path(first["folder"]) / "test.kicad_pro"])
        self.assertEqual(active.read_bytes(), b"original")

    def test_no_analog_checks_requires_an_explicit_empty_check_list(self):
        for checks, status in (([], "verified"), (["failed check"], "review")):
            def with_checks(*args, **kwargs):
                return dict(generate(*args, **kwargs), spice={"status": "not_applicable", "checks": checks})
            self.controller.runner = with_checks
            self.assertEqual(self.controller.submit_prompt("MCU breakout")["status"], status)

    def test_proof_requires_consistent_evidence(self):
        for overrides in ({"drc_summary": {}}, {"drc_summary": {"violations": False, "unconnected": 0}},
                          {"drc_summary": {"violations": 0, "unconnected": 1}},
                          {"routing_summary": {"routed": 1, "total": 2}},
                          {"routing_summary": {"routed": 0, "total": 0}},
                          {"status": "incomplete"}, {"stages": [{"status": "failed"}]},
                          {"sha256": {"test.kicad_pcb": "bad"}}, {"spice": {"status": "skipped"}},
                          {"spice": {"status": "failed", "passed": True}},
                          {"bom": [dict(PART, verified=False)]}):
            with self.subTest(overrides=overrides):
                def inconsistent(*args, **kwargs):
                    return dict(generate(*args, **kwargs), **overrides)
                self.controller.runner = inconsistent
                self.assertEqual(self.controller.submit_prompt("LED")["status"], "review")
        self.controller.runner = lambda *a, **kw: {"status": "verified"}
        self.assertIn("Expected one", self.controller.submit_prompt("LED")["warnings"][0])

    def test_default_pipeline_contract_and_missing_installation(self):
        module = types.ModuleType("tools.prompt_to_pcb")
        module.run_prompt_to_pcb = mock.Mock(side_effect=generate)
        c = bridge.PromptStudioController(self.root)
        with mock.patch.dict(sys.modules, {"tools.prompt_to_pcb": module}):
            first = c.submit_prompt("LED")
            c.submit_edit("Switch to 4 layers")
        args, kwargs = module.run_prompt_to_pcb.call_args
        self.assertEqual(args[0], "Switch to 4 layers")
        self.assertEqual(kwargs["edit_from"], Path(first["folder"]))
        self.assertNotEqual(args[1], kwargs["edit_from"])
        with mock.patch.dict(sys.modules, {"tools.prompt_to_pcb": None}):
            with self.assertRaisesRegex(RuntimeError, "unavailable"):
                c.submit_prompt("LED")

    def test_manual_plugin_uses_its_tools_and_binary(self):
        plugin = self.root / "hyperroute_ipc"
        (plugin / "tools").mkdir(parents=True)
        script = plugin / "tools/prompt_studio_ui.py"
        for name in ("prompt_studio_ui", "prompt_to_pcb", "prompt_spec", "prompt_schematic",
                     "prompt_board_build", "visual_report"):
            shutil.copy(ROOT / "tools" / (name + ".py"), plugin / "tools")
        for name in ("kicad_roundtrip", "kicad_noswig", "session_copper"):
            shutil.copy(ROOT / "tools" / (name + ".py"), plugin)
        shutil.copy(bridge.__file__, plugin)
        # Exercise the actual imports with only the installed files on the search path.
        result = subprocess.run([sys.executable, "-I", "-c",
            "import sys, runpy; sys.path.insert(0, '.'); "
            "from tools import prompt_to_pcb, prompt_schematic; "
            "sys.argv = ['studio', '--help']; runpy.run_path('tools/prompt_studio_ui.py', run_name='__main__')"],
            cwd=plugin, capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("--browser", result.stdout)
        (plugin / "bin").mkdir()
        binary = plugin / "bin" / ("hyperroute.exe" if os.name == "nt" else "hyperroute")
        binary.touch()
        with mock.patch.object(bridge, "__file__", str(plugin / "prompt_studio.py")), \
                mock.patch.dict(os.environ, {}, clear=True), mock.patch.object(bridge.subprocess, "Popen") as run:
            bridge.launch_studio()
            self.assertEqual(run.call_args.args[0][1], str(script))
            self.assertEqual(run.call_args.kwargs["env"]["KR_ROUTER"], str(binary))

            for value in ("", "  \t", "custom router"):
                with self.subTest(value=value), mock.patch.dict(os.environ, HYPERROUTE=value):
                    bridge.launch_studio()
                    expected = value if value.strip() else str(binary)
                    self.assertEqual(run.call_args.kwargs["env"]["KR_ROUTER"], expected)
            with mock.patch.dict(os.environ, KR_ROUTER="explicit", HYPERROUTE=""):
                bridge.launch_studio()
                self.assertEqual(run.call_args.kwargs["env"]["KR_ROUTER"], "explicit")

    def test_launcher_and_openers_use_argument_vectors(self):
        with mock.patch.dict(os.environ, HYPERROUTE_SOURCE=str(ROOT)), mock.patch.object(bridge.subprocess, "Popen") as run:
            bridge.launch_studio()
            self.assertEqual(run.call_args.args[0], [sys.executable, str(ROOT / "tools/prompt_studio_ui.py"),
                                                   "--port", "0", "--browser"])
            for platform, command in (("darwin", "open"), ("linux", "xdg-open")):
                with mock.patch.object(sys, "platform", platform):
                    bridge._open(self.root)
                    run.assert_called_with([command, str(self.root)])
        with mock.patch.dict(os.environ, HYPERROUTE_SOURCE=str(self.root)), self.assertRaises(FileNotFoundError):
            bridge.launch_studio()
        with mock.patch.object(sys, "platform", "win32"), mock.patch.object(os, "startfile", create=True) as start:
            bridge._open(self.root)
            start.assert_called_once_with(self.root)

    def test_links_cannot_select_an_external_project(self):
        external = self.root / "external.kicad_pro"
        external.write_bytes(b"{}")
        current = self.controller.submit_prompt("LED")
        project = Path(current["project"])
        project.unlink()
        os.link(external, project)
        with self.assertRaisesRegex(ValueError, "Unsafe"):
            self.controller.open_generated_project()
        self.assertFalse(self.opened)

    def test_edit_through_a_link_to_the_root(self):
        root = self.root / "revisions"
        root.mkdir()
        alias = self.root / "alias"
        try:
            alias.symlink_to(root, target_is_directory=True)
        except OSError as exc:
            self.skipTest(f"Cannot create a directory link. {exc}")
        c = bridge.PromptStudioController(alias, generate)
        # Return the path with the same alias that the caller used.
        revision = alias / "board-first"
        revision.mkdir()
        with mock.patch.object(tempfile, "mkdtemp", return_value=str(revision)):
            c.submit_prompt("LED")
        self.assertEqual(c.submit_edit("move left")["status"], "verified")
        c.undo_last_edit()
        revision.rename(self.root / "outside")
        revision.symlink_to(self.root / "outside", target_is_directory=True)
        with self.assertRaisesRegex(ValueError, "Unsafe edit source"):
            c.submit_edit("move left")

    def test_edit_rejects_a_resolved_folder_outside_the_root(self):
        c = bridge.PromptStudioController(self.root / "revisions", generate)
        folder = Path(c.submit_prompt("LED")["folder"])
        outside = folder.rename(self.root / folder.name)
        c._history[-1]["folder"] = str(outside)
        with self.assertRaisesRegex(ValueError, "Unsafe edit source"):
            c.submit_edit("move left")

    def test_replaced_edit_source(self):
        c = self.controller
        folder = Path(c.submit_prompt("LED")["folder"])
        with mock.patch.object(Path, "resolve", return_value=self.root):
            with self.assertRaisesRegex(ValueError, "Unsafe edit source"):
                c.submit_edit("move left")
        self.assertEqual(c.current["folder"], str(folder))

    def test_netlist_pins_catalog_and_board_only_opener(self):
        def board_only(prompt, folder, **kwargs):
            report = generate(prompt, folder, **kwargs)
            (folder / "test.kicad_pro").unlink()
            parts = [{"ref": "J1", "pins": ["GND"], "catalog_verified": True}]
            (folder / "netlist.json").write_text(json.dumps({"components": parts}))
            return report
        self.controller.runner = board_only
        job = self.controller.submit_prompt("LED")
        part = job["details"]["bom"][0]
        self.assertTrue(part["verified"])
        self.assertEqual(part["pinout"], ["GND"])
        self.assertEqual(self.controller.open_generated_project(), Path(job["board"]))

    def test_script_entrypoint(self):
        args = ["prompt_studio_ui.py", "--output", str(self.root), "--port", "0"]
        with mock.patch.object(sys, "argv", args), mock.patch("builtins.print"), \
                mock.patch.object(ui.ThreadingHTTPServer, "serve_forever") as serve:
            runpy.run_path(ui.__file__, run_name="__main__")
        serve.assert_called_once()

    def test_cli(self):
        with mock.patch.object(ui, "StudioServer") as server, mock.patch.object(ui.webbrowser, "open") as browser:
            session = server.return_value.__enter__.return_value
            session.serve_forever.side_effect = KeyboardInterrupt
            with mock.patch("builtins.print"):
                ui.main(["--output", str(self.root), "--browser"])
            server.assert_called_once_with(self.root, 8765)
            browser.assert_called_once_with(session.origin)


class HTTPTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.opener = mock.Mock()
        env = mock.patch.dict(os.environ, HYPERROUTE_AI_PACK_PATH="", HYPERROUTE_AI_PACK_SHA256="")
        env.start()
        self.addCleanup(env.stop)
        self.server = ui.StudioServer(self.root, 0, generate, self.opener)
        self.thread = threading.Thread(target=self.server.serve_forever, args=(0.01,))
        self.thread.start()
        self.addCleanup(self.close)

    def close(self):
        self.server.shutdown()
        self.thread.join(timeout=5)
        self.assertFalse(self.thread.is_alive())
        self.server.server_close()

    def request(self, path, data=None, status=200, **headers):
        client = HTTPConnection(*self.server.server_address, timeout=5)
        if data is not None:
            headers.setdefault("X-CSRF-Token", self.server.token)
            headers.setdefault("Content-Type", "application/json")
            if not isinstance(data, bytes):
                data = json.dumps(data).encode()
        try:
            client.request("GET" if data is None else "POST", path, body=data, headers=headers)
            response = client.getresponse()
            body = response.read().decode()
            self.assertEqual(response.status, status, body)
            self.assertEqual(response.getheader("Cache-Control"), "no-store")
            self.assertIn("frame-ancestors 'none'", response.getheader("Content-Security-Policy"))
            return json.loads(body) if response.headers.get_content_type() == "application/json" else body
        finally:
            client.close()

    def submit(self, prompt="LED", edit=False):
        action, field = ("edit", "edit") if edit else ("generate", "prompt")
        pending = self.request("/api/" + action, {field: prompt}, 202)
        self.assertEqual(pending["status"], "running")
        # Queue a barrier behind the generation instead of guessing how long a job takes.
        self.server.worker.submit(lambda: None).result(timeout=5)
        return self.request("/api/job/" + pending["id"])

    def translate(self, text, *, edit=False, enabled=True):
        action, field = ("refine", "edit") if edit else ("generate", "prompt")
        pending = self.request("/api/" + action, {field: text, "local_ai": enabled}, 202)
        self.server.worker.submit(lambda: None).result(timeout=180)
        return self.request("/api/job/" + pending["id"])

    def test_default_requires_sandbox_and_verified_model(self):
        with mock.patch.dict(os.environ, KR_AI_WORKER="native", HYPERROUTE_AI_PACK_PATH=__file__,
                             HYPERROUTE_AI_PACK_SHA256="a" * 64), mock.patch.object(ui, "_bridge") as factory:
            worker = factory.return_value.return_value
            caps = dict(sandbox_enforced=False, llamacpp=True)
            worker.probe_capabilities.return_value = caps
            self.assertNotIn('id="localAI" checked', ui.studio_html("token"))
            worker._prepare_model.assert_not_called()
            caps["sandbox_enforced"] = True
            worker._prepare_model.side_effect = RuntimeError("digest mismatch")
            self.assertNotIn('id="localAI" checked', ui.studio_html("token"))
            worker._prepare_model.side_effect = None
            self.assertIn('id="localAI" checked', ui.studio_html("token"))
            self.assertEqual(worker.shutdown.call_count, 3)

    def test_native_worker_without_pack_and_safety_gate(self):
        self.server.controller.runner = circuit
        with mock.patch.dict(os.environ, KR_AI_WORKER="hyperroute-ai-worker.exe",
                             HYPERROUTE_AI_PACK_PATH="", HYPERROUTE_AI_PACK_SHA256=""):
            self.assertNotIn('id="localAI" checked', ui.studio_html("token"))
            starter = next(t for t in self.request("/api/templates") if "Dual LED" in t["title"])
            self.assertEqual(self.translate(starter["prompt"])["status"], "verified")
            with mock.patch.object(ui, "_translate", side_effect=AssertionError):
                self.assertEqual(self.translate("240V AC mains dimmer")["status"], "refused")

    def test_local_ai_round_trip_and_generated_evidence(self):
        self.server.controller.runner = circuit
        with mock.patch.dict(os.environ, KR_AI_WORKER=""):
            self.assertIn('id="localAI">Local AI translator (offline)', self.request("/"))
        self.request("/api/generate", {"prompt": "LED", "local_ai": "false"}, 400)
        requests = []

        def stdio(worker, request):
            self.assertEqual(worker, "local-worker")
            self.assertTrue(request["grammar"].startswith("root ::= "))
            requests.append(request)
            spec = request["spec"]
            if not request["edits"]:
                spec["board"]["width_mm"] = 48
                spec["blocks"][0]["edge"] = "bottom"
            return json.dumps(spec)

        prompt = "5 V LED with a 330 ohm resistor"
        with mock.patch.dict(os.environ, KR_AI_WORKER="local-worker"), mock.patch.object(translator, "_stdio", stdio):
            page = self.request("/")
            for text in ('id="localAI">', 'local_ai:$("localAI").checked', 'run("refine"',
                         'job.provenance', 'job.translator_note', '$("localAI").checked = job.local_ai'):
                self.assertIn(text, page)
            off = self.translate(prompt, enabled=False)
            self.assertFalse(off["local_ai"])
            self.assertFalse(requests)
            first = self.translate(prompt)
            self.assertEqual(first["status"], "verified", first["warnings"])
            self.assertEqual(first["prompt"], prompt)
            self.assertEqual(first["provenance"], "Local AI (offline)")
            self.assertTrue(first["local_ai"])
            spec = first["details"]["spec"]
            self.assertEqual(spec["board"]["width_mm"], 48)
            self.assertIn("board.width_mm", [a["field"] for a in first["details"]["suggestions"]])
            self.assertEqual(spec["blocks"][0]["edge"], "bottom")
            self.assertEqual(spec["blocks"][0]["params"]["resistance_ohm"], 330)
            edited = self.translate("make board 5 mm narrower", edit=True)
            self.assertEqual(edited["status"], "verified", edited["warnings"])
            self.assertEqual(edited["details"]["spec"]["board"]["width_mm"], 43)
            self.assertEqual(requests[-1]["edits"], edited["edits"])
            self.assertEqual(self.request("/api/undo", {}), first)
            self.assertEqual(self.request("/api/undo", {}), off)

    def test_native_transport_passes_grammar_and_closes_even_on_cancellation(self):
        self.server.controller.runner = circuit
        with mock.patch.dict(os.environ, KR_AI_WORKER="native", HYPERROUTE_AI_PACK_PATH="model.gguf",
                             HYPERROUTE_AI_PACK_SHA256="a" * 64), mock.patch(
                "kicad_plugin.hyperroute_ipc.ai_copilot.NativeWorkerBridge") as bridge:
            def stream(request, emit):
                seed = request["prompt"].split("\n", 1)[1]
                self.assertTrue(request["grammar"].startswith("root ::= "))
                self.assertEqual(request["board_sha256"], hashlib.sha256(seed.encode()).hexdigest())
                emit(seed[:20])
                emit(seed[20:])
                return {"cancelled": False}
            bridge.return_value.infer_stream.side_effect = stream
            job = self.translate("5 V LED")
            self.assertEqual(job["provenance"], "Local AI (offline)")
            self.assertEqual(job["status"], "verified", job["warnings"])
            self.assertEqual(bridge.call_args.args[0], ["native", "--sandbox"])
            self.assertEqual(bridge.call_args.kwargs["model"]["sha256"], "a" * 64)
            bridge.return_value.infer_stream.side_effect = None
            bridge.return_value.infer_stream.return_value = {"cancelled": True}
            self.assertEqual(self.translate("5 V LED")["status"], "review")
            self.assertEqual(bridge.return_value.shutdown.call_count, 2)

    def test_unsupported_or_unfulfilled_never_reaches_verified_runner(self):
        self.server.controller.runner = mock.Mock(side_effect=circuit)
        with mock.patch.dict(os.environ, KR_AI_WORKER=""), mock.patch.object(translator.shutil, "which", return_value=None):
            for prompt in ("5V LED with RF transceiver", "LED and Wi‑Fi", "LED with Bluetooth",
                           "LED <svg onload=x>",
                           "three LEDs", "LED with two 330 ohm resistors", "3.3V I2C with 1k pull-ups",
                           "5V LED with a 100nF capacitor", "2xLEDs"):
                with self.subTest(prompt=prompt):
                    job = self.translate(prompt)
                    self.assertEqual(job["status"], "error", job)
                    self.assertFalse(job["preview"])
            for prompt in ("LED high voltage", "LED with 90V supply"):
                job = self.translate(prompt)
                self.assertEqual(job["status"], "refused", job)
                self.assertFalse(job["preview"])
            self.server.controller.runner.assert_not_called()
            first = self.translate("5V LED")
            self.assertEqual(first["provenance"], "Deterministic Fallback")
            self.assertEqual(first["status"], "verified")
            self.assertIn("unavailable", first["translator_note"])
            for edit in ("add wireless", "add three LEDs", "move LED to interior",
                         "change to 2 layers", "make it fly", "add <img>"):
                self.assertEqual(self.translate(edit, edit=True)["status"], "error")
                self.assertEqual(self.request("/api/job/current"), first)

            self.assertEqual(self.translate("add 230V", edit=True)["status"], "refused")

    def test_rejected_proposal_and_substituted_bom(self):
        def substitute(worker, request):
            request["spec"]["blocks"][0]["params"]["resistance_ohm"] = 470
            return request["spec"]

        self.server.controller.runner = circuit
        prompt = "5 V LED with 330 ohm resistor"
        with mock.patch.dict(os.environ, KR_AI_WORKER="worker"), mock.patch.object(translator, "_stdio", substitute):
            job = self.translate(prompt)
            self.assertEqual(job["status"], "review")
            self.assertEqual(job["provenance"], "Deterministic Fallback")
            self.assertEqual(job["details"]["bom"][0]["nominal"], 330)

        def wrong_parts(*args, **kwargs):
            result = circuit(*args, **kwargs)
            result["bom"][0]["nominal"] = 470
            return result

        self.server.controller.runner = wrong_parts
        with mock.patch.dict(os.environ, KR_AI_WORKER="worker"), mock.patch.object(
                translator, "_stdio", side_effect=FileNotFoundError):
            job = self.translate(prompt)
            self.assertEqual(job["status"], "review")
            self.assertIn("differ", job["warnings"][0])
        with mock.patch.object(ui, "_translate", side_effect=ImportError):
            self.assertEqual(self.translate(prompt)["status"], "review")

    def test_five_catalog_starters_with_worker(self):
        self.server.controller.runner = circuit
        with mock.patch.dict(os.environ, KR_AI_WORKER="worker"), mock.patch.object(
                translator, "_stdio", side_effect=lambda worker, req: req["spec"]):
            for item in self.request("/api/templates"):
                job = self.translate(item["prompt"])
                self.assertEqual(job["status"], "verified", job["warnings"])
                self.assertEqual(job["provenance"], "Local AI (offline)")
                expected = prompt_spec.compile_prompt_to_spec(item["prompt"])
                self.assertEqual(prompt_schematic._Board(expected).components,
                                 prompt_schematic._Board(job["details"]["spec"]).components)

    def test_local_page_and_templates(self):
        host, port = self.server.server_address
        self.assertEqual(host, "127.0.0.1")
        self.assertGreater(port, 0)
        page = self.request("/")
        self.assertNotRegex(page, r'https?://|(?:src|href)=(?!"/favicon.ico")|@import')
        self.assertIn("<svg", self.request("/favicon.ico"))
        header = page.split("<header>", 1)[1].split("</header>", 1)[0]
        self.assertLess(header.index("HyperRoute"), header.index('id="theme"'))
        form = page.split("</form>", 1)[0]
        self.assertIn('role="alert" id="error"', form)
        self.assertIn('id="cancel"', form)
        self.assertNotIn("GBNF", form)
        for token in ('id="theme"', 'data-theme=dark', '#prompt,#edit', 'Showing the previous revision',
                      'proof.erc', 'proof.spice', '#bom tbody'):
            self.assertIn(token, page)
        for label in ("Describe Your Board", "Generate PCB", "Follow-Up Refinement", "Undo Previous Revision",
                      'role="status"', 'aria-label="Zoom out"', 'for="prompt"', 'role="tabpanel"',
                      "prefers-color-scheme", "REFUSED · Safety Gate", "REVIEW REQUIRED", self.server.token):
            self.assertIn(label, page)
        for item in self.request("/api/templates"):
            self.assertIn(html.escape(item["title"]), page)
        for stage in ui.STAGES:
            self.assertIn(html.escape(stage), page)
        self.assertEqual(self.request("/api/job/current"), {})
        self.request("/api/stop", {"id": "stale-tab"})
        self.thread.join(5)
        self.assertFalse(self.thread.is_alive())

    def test_generate_inspect_edit_and_restore_exact_snapshot(self):
        first = self.submit()
        self.assertEqual(first["status"], "verified")
        self.assertEqual(first["stage"], 6)
        self.assertEqual(first["details"]["bom"], [PART])
        self.assertEqual(first["details"]["questions"], ["Which connector?"])
        self.assertEqual(first["details"]["assumptions"], ["Two layers"])
        files = {f["path"]: f["sha256"] for f in first["files"]}
        self.assertEqual(files[first["board"]], hashlib.sha256(PCB.encode()).hexdigest())
        url = "/api/preview/" + first["id"] + "/board.svg"
        preview = self.request(url)
        ET.fromstring(preview)
        for tag in ("<rect", "<line", "<circle", "<polyline", "A&lt;&amp;&gt;", "R1"):
            self.assertIn(tag, preview)
        self.assertNotIn("Hidden", preview)
        second = self.submit("5 mm narrower", edit=True)
        self.assertNotEqual(self.request(url.replace(first["id"], second["id"])), preview)
        self.request("/api/open", {"id": first["id"]}, 409)
        self.assertFalse(self.opener.called)
        self.assertEqual(self.request("/api/undo", {"id": second["id"]}), first)
        self.assertEqual(self.request("/api/job/current"), first)
        self.assertEqual(self.request(url), preview)
        self.request("/api/folder", {})
        self.opener.assert_called_with(Path(first["folder"]))
        self.request("/api/open", {"path": "bogus"})
        self.opener.assert_called_with(Path(first["project"]))
        self.opener.side_effect = OSError("No local opener")
        self.request("/api/open", {}, 500)

    def test_schematic_download_uses_the_checked_revision(self):
        def generate_sheet(prompt, out_dir, **kwargs):
            result = generate(prompt, out_dir, **kwargs)
            (out_dir / "test.kicad_sch").write_bytes(b"(kicad_sch)")
            return result

        self.server.controller.runner = generate_sheet
        job = self.submit()
        self.assertTrue(job["schematic"])
        url = "/api/preview/" + job["id"] + "/design.kicad_sch"
        Path(job["folder"], "test.kicad_sch").write_bytes(b"changed")
        self.assertEqual(self.request(url), "(kicad_sch)")
        with self.assertRaisesRegex(ValueError, "changed"):
            self.server.controller.schematic_text()

    def test_local_aliases_and_failed_edits(self):
        for host in ("localhost", "[::1]", "127.0.0.1"):
            address = f"{host}:{self.server.server_port}"
            self.request("/", Host=address, Origin="http://" + address)
            self.request("/", status=403, Host=address, Origin="http://localhost:1")
        first = self.submit()
        folders = set(self.root.iterdir())
        self.server.controller.runner = bridge._run
        for text in ("asdfghjkl qwerty 12345 !!!", "24 V input to 5 V buck"):
            job = self.submit(text)
            self.assertEqual(job["status"], "error")
            self.assertIn("17 V" if "24" in text else text, job["warnings"][0])
            self.assertEqual(self.request("/api/job/current"), first)
            self.assertEqual(set(self.root.iterdir()), folders)

    def test_running_and_single_writer(self):
        started, finish = threading.Event(), threading.Event()
        def run(prompt, out_dir, **kwargs):
            kwargs["progress_cb"]("placement", 61, "Placing C1")
            started.set()
            self.assertTrue(finish.wait(5))
            return generate(prompt, out_dir, **kwargs)
        self.server.controller.runner = run
        try:
            job = self.request("/api/generate", {"prompt": "LED"}, 202)
            self.assertTrue(started.wait(5))
            state = self.request("/api/job/" + job["id"])
            self.assertEqual((state["stage"], state["percent"], state["message"]), (4, 61, "Placing C1"))
            self.request("/api/undo", {}, 409)
            self.request("/api/generate", {"prompt": "other"}, 409)
            self.request("/api/cancel", {"id": "stale"}, 409)
            self.request("/api/cancel", {"id": job["id"]})
        finally:
            finish.set()
        self.server.worker.submit(lambda: None).result(5)
        self.assertEqual(self.request("/api/job/" + job["id"])["status"], "cancelled")
        self.assertIsNone(self.server.controller.current)

    def test_json_size_boundary(self):
        body = b'{"prompt":"LED"}'.ljust(64 * 1024)
        error = self.request("/api/generate", body + b" ", 400)
        self.assertIn("64 KiB", error["error"])
        self.assertFalse(self.server.jobs)
        self.request("/api/generate", body, 202)

    def test_errors_invalid_json_and_security(self):
        for data in (b"[", b"[]", b"\xff", {}, {"prompt": " "}, {"prompt": 123}, b"x"*65537):
            self.request("/api/generate", data, 400)
        self.request("/api/edit", {"edit": "move"}, 400)
        self.request("/api/undo", {}, 400)
        self.request("/api/not-a-route", {}, 404)
        self.request("/", status=403, Host="elsewhere.invalid")
        for headers in ({"X-CSRF-Token": "wrong"}, {"Origin": "null"}, {"Host": "localhost"}):
            self.request("/api/generate", {"prompt": "LED"}, 403, **headers)
        for path in ("/api/job/"+"0"*32, "/api/preview/../board.svg", "/api/preview/%2e%2e/board.svg",
                     "/api/preview/"+"0"*32+"/../../private", "/../test.kicad_pro", "/api/job/%2f"):
            self.request(path, status=404)
        self.assertIsNone(self.server.controller.current)

    def test_safety_and_runner_refusals(self):
        runner = self.server.controller.runner = mock.Mock(return_value={"status": "refused", "warnings": ["Unsafe"]})
        for prompt in ("AC mains", "230 VAC", "medical controller"):
            job = self.submit(prompt)
            self.assertEqual(job["status"], "refused")
            self.assertFalse(job["board"])
            self.request("/api/preview/"+job["id"]+"/board.svg", status=404)
            self.request("/api/open", {}, 400)
        runner.assert_not_called()
        runner.return_value = {"safety": {"status": "refused", "warnings": ["Unsafe"]}}
        self.assertEqual(self.submit()["warnings"], ["Unsafe"])

    def test_review_and_generation_failure(self):
        def warn(*args, **kwargs):
            result = generate(*args, **kwargs)
            result["warnings"] = ["Check thermal limits"]
            result["stages"][0]["warnings"] = ["SPICE missing"]
            return result
        self.server.controller.runner = warn
        first = self.submit()
        self.assertEqual(first["status"], "review")
        self.assertEqual(first["warnings"], ["Check thermal limits", "SPICE missing"])
        self.server.controller.runner = mock.Mock(side_effect=RuntimeError("Routing failed"))
        failed = self.submit("move", edit=True)
        self.assertEqual(failed["status"], "error")
        self.assertEqual(failed["warnings"], ["Routing failed"])
        self.assertEqual(self.request("/api/job/current"), first)

    def test_refuse_destructive_rebuild_and_unverified_turn(self):
        first = self.submit()
        rejected = self.submit("move connector J1 to left edge", edit=True)
        self.assertIn("verified Prompt-to-PCB", rejected["warnings"][0])
        path = Path(first["folder"], "bom.json")
        saved = path.read_bytes()
        path.write_bytes(saved + b" ")
        rejected = self.submit("make board 5 mm narrower", edit=True)
        self.assertIn("manual diff", rejected["warnings"][0])
        path.write_bytes(saved)
        for bad in (dict(erc={"status": "failed", "errors": 1}),
                    dict(drc_summary={"violations": 1, "unconnected": 0})):
            self.server.controller.runner = lambda *a, **kw: dict(generate(*a, **kw), **bad)
            self.assertEqual(self.submit("4 layers", edit=True)["status"], "error")
            self.assertEqual(self.request("/api/job/current"), first)

    def test_stale_source_during_edit_cannot_publish(self):
        first = self.submit()

        def concurrent(*args, **kwargs):
            result = generate(*args, **kwargs)
            (kwargs["edit_from"] / "bom.json").write_bytes(b"manual")
            return result

        self.server.controller.runner = concurrent
        failed = self.submit("make board 5 mm narrower", edit=True)
        self.assertIn("source changed", failed["warnings"][0])
        self.assertEqual(self.request("/api/job/current"), first)

    def test_patch_replaces_scalar_tokens_only(self):
        path = self.root / "parts.json"
        path.write_bytes(b' { "manual": [1.00000, "R\\/1" ], "height":14 }\n')
        old = json.loads(path.read_bytes())
        ui._json_leaves(path, old, dict(old, height=12))
        self.assertEqual(path.read_bytes(), b' { "manual": [1.00000, "R\\/1" ], "height":12 }\n')
        with self.assertRaisesRegex(ValueError, "Duplicate"):
            json.loads('{"ref":"U1","ref":"U2"}', object_pairs_hook=ui._unique)
        with self.assertRaisesRegex(ValueError, "candidate"):
            ui._json_leaves(path, old, dict(old, other=1))
        with self.assertRaisesRegex(ValueError, "Ambiguous"):
            ui._json_leaves(path, {"different": 2}, {})

    @unittest.skipUnless(os.getenv("KR_ROUTER") and os.getenv("KR_STUDIO_PATCH")
                         and shutil.which("kicad-cli") and shutil.which("ngspice"),
                         "Set KR_ROUTER and KR_STUDIO_PATCH. Install KiCad 10 and ngspice.")
    def test_live_incremental_project_and_manual_conflict(self):
        self.server.controller.runner = bridge._run
        first = self.translate("9 V input, 3.3 V LDO with a screw terminal on the right edge", enabled=False)
        self.assertEqual(first["status"], "verified", first["warnings"])
        folder = Path(first["folder"])
        board = Path(first["board"])
        sheet = board.with_suffix(".kicad_sch")
        project = board.with_suffix(".kicad_pro")
        # Include insignificant whitespace. A parse and rewrite of a complete
        # artifact would fail these byte comparisons.
        def insert(path, marker, extra):
            data = path.read_bytes()
            self.assertIn(marker, data)
            path.write_bytes(data.replace(marker, extra + marker, 1))

        insert(folder / "netlist.json", b'"name": "VCC"', b'"note" :  "manual net",  ')
        insert(folder / "netlist.json", b'"ref": "C1"', b'"note" :  "manual part",  ')
        insert(folder / "bom.json", b'"part_id": "Bulk"', b'"note" :  "manual row",  ')
        project.write_bytes(project.read_bytes().replace(b'"min_clearance": 0.2', b'"min_clearance" : 0.201'))
        insert(sheet, b'(property "Reference" "C1"', b'     ')
        insert(board, b'(property "Reference" "C1"', b'     ')
        from tools.prompt_to_pcb import pcb
        source = board.read_bytes().decode()
        root, = pcb.parse_sexpr(source)
        track = next(t for t in root.find_all("segment") if t.find("net").atom(1) == "VCC")
        before = source[track.start:track.end]
        manual_track = before.replace("(width 0.25)", "(width 0.24)")
        self.assertNotEqual(before, manual_track)
        board.write_bytes(source.replace(before, manual_track).encode())
        constraints = project.read_bytes()
        self.assertIn(b'"min_clearance" : 0.201', constraints)
        feature = b"\n# Manual vent\ncut cylinder(10,10,-1,0.7,4)\n"
        turns = ("Move connector J1 to the left edge", "Tighten enclosure height to 12 mm",
                 "Swap regulator U1 to AMS1117-2.5")
        jobs = []
        for i, text in enumerate(turns):
            job = self.translate(text, edit=True, enabled=False)
            self.assertEqual(job["status"], "verified", job["warnings"])
            result = job["result"]
            patch = result["patch"]
            self.assertEqual(patch["base_revision"], i)
            self.assertEqual(len(patch["operations"]), (1, 1, 3)[i])
            self.assertEqual(patch["conflicts"], [])
            self.assertTrue(all(op["op"] == "replace" and op["before"] != op["value"]
                                for op in patch["operations"]))
            if jobs:
                self.assertEqual(patch["base_digest"], jobs[-1]["result"]["patch"]["candidate_digest"])
            jobs.append(job)
            self.assertEqual(result["erc"]["errors"], 0)
            self.assertEqual(result["drc_summary"]["violations"], 0)
            self.assertEqual(result["drc_summary"]["unconnected"], 0)
            self.assertEqual(result["spice"]["engine"], "ngspice")
            self.assertEqual(result["spice"]["status"], "passed")
            self.assertEqual(len(result["enclosure_stl_sha256"]), 64)
            folder = Path(job["folder"])
            self.assertIn(b'"note" :  "manual net",  ', (folder / "netlist.json").read_bytes())
            self.assertIn(b'"note" :  "manual part",  ', (folder / "netlist.json").read_bytes())
            self.assertIn(b'"note" :  "manual row",  ', (folder / "bom.json").read_bytes())
            for name in (sheet.name, board.name):
                self.assertIn(b'     (property "Reference" "C1"', (folder / name).read_bytes())
            self.assertIn(manual_track.encode(), (folder / board.name).read_bytes())
            self.assertEqual((folder / project.name).read_bytes(), constraints)
            code = folder / "enclosure.hr"
            if i == 0:
                self.assertIn(b"(at 6.75 17.5 270)", (folder / board.name).read_bytes())
                code.write_bytes(code.read_bytes() + feature)
            else:
                self.assertIn(b"let head = 12\n", code.read_bytes())
                self.assertTrue(code.read_bytes().endswith(feature))
        self.assertEqual(result["spice"]["checks"][0]["measured"], 2.5)
        for name in (sheet.name, board.name, "netlist.json", "bom.json", "HR.kicad_sym"):
            self.assertIn(b"AMS1117-2.5", (folder / name).read_bytes())
        self.assertEqual(self.request("/api/undo", {}), jobs[1])
        folder = Path(jobs[1]["folder"])
        path = folder / "bom.json"
        path.write_bytes(path.read_bytes().replace(b'"value": "AMS1117-3.3"', b'"value": "Hand selected"'))
        manual = path.read_bytes()
        conflict = self.translate(turns[2], edit=True)
        self.assertEqual(conflict["status"], "error")
        self.assertIn("/bom/parts/U1", conflict["patch"]["conflicts"])
        for fragment in ('"conflicts"', '"/bom/parts/U1"', '"before": "AMS1117-3.3"', '"value": "AMS1117-2.5"'):
            self.assertIn(fragment, conflict["warnings"][0])
        self.assertEqual(path.read_bytes(), manual)
        self.assertEqual(self.request("/api/job/current"), jobs[1])
        for text in ("tighten enclosure height to 12 mm", "tighten enclosure height to 1 mm",
                     "move connector J1 to unknown edge"):
            self.assertEqual(self.translate(text, edit=True)["status"], "error")
            self.assertEqual(self.request("/api/job/current"), jobs[1])

        # The manual BOM change must stay protected after a successful
        # independent turn. A failed check cannot advance the history.
        next_job = self.translate("tighten enclosure height to 11 mm", edit=True)
        self.assertEqual(next_job["status"], "verified", next_job["warnings"])
        self.assertEqual(Path(next_job["folder"], "bom.json").read_bytes(), manual)
        self.assertIn("/bom/parts/U1", self.translate(turns[2], edit=True)["patch"]["conflicts"])
        with mock.patch.object(prompt_schematic, "_erc", return_value={"status": "failed", "errors": 1}):
            failed = self.translate("tighten enclosure height to 10 mm", edit=True)
            self.assertIn("ERC or SPICE failed", failed["warnings"][0])
        with mock.patch.object(prompt_schematic, "_spice", return_value={"status": "failed"}):
            failed = self.translate("tighten enclosure height to 10 mm", edit=True)
            self.assertIn("ERC or SPICE failed", failed["warnings"][0])
        pcb = Path(next_job["board"])
        data = pcb.read_bytes()
        insert(pcb, b'(property "Reference" "U1"', b'(locked yes) ')
        self.assertIn("/bom/parts/U1", self.translate(turns[2], edit=True)["patch"]["conflicts"])
        pcb.write_bytes(data.replace(b"(at 25 17.5)", b"(at 17.65 17.5)"))
        failed = self.translate("tighten enclosure height to 10 mm", edit=True)
        self.assertIn("KiCad DRC failed", failed["warnings"][0])
        code = Path(next_job["folder"], "enclosure.hr")
        code.write_bytes(code.read_bytes() + b"let head = 8\n")
        self.assertIn("one numeric", self.translate(turns[2], edit=True)["warnings"][0])
        code.unlink()
        self.assertIn("removed", self.translate(turns[2], edit=True)["warnings"][0])
        self.assertEqual(self.request("/api/job/current"), next_job)

    def test_bad_preview_and_external_symlink(self):
        def bad(prompt, folder, **kwargs):
            result = generate(prompt, folder, **kwargs)
            (folder / "test.kicad_pcb").write_bytes(b"not a board")
            return result
        self.server.controller.runner = bad
        job = self.submit()
        self.assertEqual(job["status"], "review")
        self.assertIn("Preview unavailable", job["warnings"][-1])
        def escape(prompt, folder, **kwargs):
            (folder / "outside.kicad_pcb").symlink_to(ROOT / "README.md")
            return {}
        self.server.controller.runner = escape
        job = self.submit()
        if os.name != "nt":
            self.assertEqual(job["warnings"], ["Unsafe generated file"])
        self.assertEqual(job["status"], "error")
        self.assertFalse(job.get("files"))


if __name__ == "__main__":
    unittest.main()
