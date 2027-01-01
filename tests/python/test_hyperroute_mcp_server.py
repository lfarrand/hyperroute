# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""End-to-end wire, discovery, local engine and project boundary checks for item 785."""
import contextlib
import hashlib
import io
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
FIXTURES = ROOT / "tests" / "fixtures"
sys.path.insert(0, str(ROOT / "tools"))
import hyperroute_mcp_server as mcp  # noqa: E402

SCRIPT = Path(mcp.__file__)
BOARD = "test.kicad_pcb"


def request(method, params=None, ident=1):
    message = dict(jsonrpc="2.0", method=method)
    if ident is not None:
        message["id"] = ident
    if params is not None:
        message["params"] = params
    return mcp.canonical(message).encode() + b"\n"


def call(name, /, **args):
    return request("tools/call", dict(name=name, arguments=args))


def wire(project, data, *flags):
    output = io.BytesIO()
    mcp.main(["--project", str(project), *flags], io.BytesIO(data), output)
    return output.getvalue()


def list_tools(project, *flags):
    init = request("initialize", {"protocolVersion": "2025-06-18"})
    return wire(project, init + request("tools/list"), *flags).splitlines(keepends=True)[1]


def body(project, name, /, **args):
    packet = json.loads(wire(project, call(name, **args)))["result"]
    assert not packet["isError"], packet
    assert packet["content"] == [dict(type="text", text=mcp.canonical(packet["structuredContent"]))]
    return packet["structuredContent"]


def frame(data):
    return f"Content-Length: {len(data)}\r\nContent-Type: application/json\r\n\r\n".encode() + data


@contextlib.contextmanager
def without_fwalk():
    if hasattr(mcp.os, "fwalk"):
        orig = mcp.os.fwalk
        delattr(mcp.os, "fwalk")
        try:
            yield
        finally:
            mcp.os.fwalk = orig
    else:
        yield


class HyperRouteMcpServerTests(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.tmp_path = Path(self._tmp.name)
        self.project = shutil.copytree(FIXTURES / "release_jobset", self.tmp_path / "board")

    def test_wizard_discovery_refuses_sockets(self):
        mcp.deny_network("open", ())
        for event in ("socket.__new__", "socket.connect", "socket.getaddrinfo"):
            with self.assertRaises(PermissionError):
                mcp.deny_network(event, ())
        bridge = ROOT / "kicad_plugin/hyperroute_ipc/mcp_onboarding_bridge.py"
        command = [sys.executable, "-I", "-S", "-B", str(bridge), str(self.project)]
        checked = subprocess.run(command, capture_output=True, check=True, timeout=20)
        self.assertEqual(checked.stderr, b"")
        self.assertTrue(0 < int(checked.stdout) < 2000)
        # Exercise the installed hook in a separate interpreter. No connection is necessary.
        code = ("import runpy,sys; script=sys.argv.pop(1); "
                "runpy.run_path(script,run_name='__main__'); import socket; socket.socket()")
        refused = subprocess.run(command[:4] + ["-c", code, str(SCRIPT), "--project", str(self.project)],
                                 input=b"", capture_output=True, timeout=20)
        self.assertNotEqual(refused.returncode, 0)
        self.assertIn(b"PermissionError: MCP uses local", refused.stderr)

    def test_listing_requires_successful_initialization(self):
        data = request("tools/list") + request("initialize", {}) + request("tools/list")
        replies = wire(self.project, data).splitlines()
        self.assertEqual([json.loads(r)["error"]["code"] for r in replies], [-32002, -32602, -32002])

    def test_mixed_transport_and_utf8_lengths(self):
        project = self.project
        init = request("initialize", dict(protocolVersion="2025-06-18", clientInfo={"name": "µ"}, capabilities={}), "λ")
        notice = request("notifications/initialized", {}, None)
        data = b"\n" + frame(init) + frame(notice) + request("ping", ident=0) + request("initialize", {"protocolVersion": "future"})
        raw = wire(project, data, "--compact", "--read-only")
        header, rest = raw.split(b"\r\n\r\n", 1)
        length = int(header.removeprefix(b"Content-Length: "))
        packet = json.loads(rest[:length])
        self.assertEqual(packet["id"], "λ")
        self.assertEqual(packet["jsonrpc"], "2.0")
        self.assertEqual(packet["result"]["protocolVersion"], "2025-06-18")
        self.assertEqual(packet["result"]["serverInfo"]["name"], "hyperroute")
        self.assertEqual(packet["result"]["capabilities"], {"tools": {}, "resources": {}})
        ping, fallback = map(json.loads, rest[length:].splitlines())
        self.assertEqual(ping, dict(jsonrpc="2.0", id=0, result={}))
        self.assertEqual(fallback["result"]["protocolVersion"], mcp.VERSIONS[0])

    def test_protocol_errors_recover(self):
        project = self.project
        cases = [
            (b"garbage", -32700), (b"\xff", -32700), (b'{"id":0,"id":1}', -32700),
            (b'{"x":NaN}', -32700), (b'{"x":1e999}', -32700), (b'[]', -32600),
            (request("ping", ident=True), -32600), (request("no-such-method"), -32601),
            (request("initialize", {}), -32602), (request("ping", []), -32602),
            (request("tools/list", {"cursor": "bad"}), -32602), (request("tools/call", {}), -32602),
            (request("tools/call", dict(name="read_pcb", arguments=3)), -32602), (call("unknown"), -32602),
            (request("resources/read"), -32602), (request("resources/read", dict(uri="file:///etc/hosts")), -32002),
        ]
        for bad, code in cases:
            with self.subTest(bad=bad, code=code):
                err, ping = map(json.loads, wire(project, bad + b"\n" + request("ping")).splitlines())
                self.assertEqual(err["error"]["code"], code)
                self.assertEqual(err["jsonrpc"], "2.0")
                self.assertNotIn("result", err)
                self.assertEqual(ping["result"], {})

    def test_invalid_frame(self):
        project = self.project
        cases = [
            b"Content-Length: -1\r\n", b"Content-Length: 9000000\n",
            b"Content-Length: 10\n\n{}", b"Content-Length: 2\nContent-Length: 2\n",
            b"Content-Length: 2\n" + b"Content-Type: x\n" * 16,
        ]
        for raw in cases:
            with self.subTest(raw=raw):
                result = wire(project, raw)
                self.assertTrue(result.startswith(b"Content-Length: "))
                self.assertEqual(json.loads(result.split(b"\r\n\r\n")[1])["error"]["code"], -32700)

    def test_message_limit_and_missing_project(self):
        project = self.project
        self.assertEqual(json.loads(wire(project, b"x" * (mcp.MAX_FRAME + 1)))["error"]["code"], -32700)
        with self.assertRaises(SystemExit):
            wire(project / BOARD, b"")
        with self.assertRaises(SystemExit):
            wire(project, b"", "--allow-writes", "--read-only")

    def test_catalog_wire_budget_and_schema_identity(self):
        project = self.project
        compact, full = [list_tools(project, *flags).rstrip(b"\n")
                         for flags in ([], ["--full-tool-list"])]
        self.assertEqual(full, list_tools(project, "--full-catalog").rstrip(b"\n"))
        self.assertEqual(compact, mcp.canonical(json.loads(compact)).encode())
        # Conservative engineering guard for this ASCII catalog. Count punctuation separately.
        estimate = max((len(compact) + 2) // 3, len(re.findall(rb"\w+|[^\w\s]", compact)))
        self.assertLess(estimate, 2800)
        self.assertLess(len(compact), 9500)
        print("compact/full bytes", len(compact), len(full), "compact estimate", estimate)
        try:
            import tiktoken
        except ImportError:
            pass
        else:
            encoder = tiktoken.get_encoding("o200k_base")
            counts = [len(encoder.encode(x.decode())) for x in (compact, full)]
            print("o200k_base compact/full", counts)
            self.assertLess(counts[0], 2000)
            self.assertLess(counts[0], counts[1])
        visible, eager = [{t["name"]: t for t in json.loads(x)["result"]["tools"]} for x in (compact, full)]
        self.assertEqual(visible.keys(), {"read_pcb", "read_schematic", "get_checks", "verify_claims",
                                          "board_summary_md", "list_tool_groups", "describe_tool", "invoke_tool"})
        groups = body(project, "list_tool_groups")
        self.assertTrue(groups["read_only"])
        self.assertEqual(set(sum(groups["groups"].values(), [])), eager.keys())
        self.assertEqual(set(groups["write_tools"]), {"route", "place", "easyeda_import", "enclosure_code_mode", "release_jobset"})
        self.assertLessEqual({"query_design", "spice", "emc_audit", "rf_audit", "studio_render", "order_file_check",
                              "multiboard_check", "verify_jobset", "easyeda_inspect"}, eager.keys())
        for name, tool in eager.items():
            descriptor = body(project, "describe_tool", name=name)
            self.assertTrue(descriptor.pop("project_sha256")[BOARD])
            self.assertEqual(descriptor, tool)
            self.assertEqual(tool["annotations"]["readOnlyHint"], (name not in groups["write_tools"] and name != "invoke_tool"))
            self.assertIs(tool["inputSchema"]["additionalProperties"], False)
            if name in visible:
                self.assertEqual(tool, visible[name])

    def test_live_queries_resources_and_hashes(self):
        project = self.project
        digest = hashlib.sha256((project / BOARD).read_bytes()).hexdigest()
        (project / ".hidden").write_text("ignored", encoding="utf-8")
        (project / "reports").mkdir()
        (project / "reports" / "drc.json").write_text('{"violations":[]}', encoding="utf-8")
        read = body(project, "read_pcb", board=BOARD)
        self.assertEqual(read["counts"]["footprints"], 1)
        self.assertEqual(read["outline"]["width_mm"], 10)
        self.assertNotIn(".hidden", read["project_sha256"])
        self.assertEqual(read["project_sha256"][BOARD], digest)
        self.assertEqual(read["project_sha256"]["reports/drc.json"], hashlib.sha256(b'{"violations":[]}').hexdigest())
        self.assertEqual(read, body(project, "invoke_tool", name="read_pcb", arguments={"board": BOARD}))
        self.assertTrue(body(project, "get_checks", drc_file="reports/drc.json")["drc_ran"])
        claims = [dict(type="pcb_layer", layer="F.Cu"), dict(type="pcb_layer", layer="In2.Cu")]
        self.assertEqual(body(project, "verify_claims", claims=claims)["summary"], dict(total=2, confirmed=1, refuted=1, unknown=0))
        query = body(project, "invoke_tool", name="query_design", arguments=dict(path=["kicad_pcb", "footprint"]))
        self.assertEqual(query["operation"], "query_design")
        self.assertTrue(body(project, "studio_render")["svg"].startswith("<svg"))
        resources = json.loads(wire(project, request("resources/list")))["result"]["resources"]
        self.assertEqual(len(resources), 2)
        for resource in resources:
            payload = request("resources/read", {"uri": resource["uri"]})
            content, = json.loads(wire(project, payload))["result"]["contents"]
            self.assertEqual(content["uri"], resource["uri"])
            if content["mimeType"] == "application/json":
                self.assertEqual(json.loads(content["text"])["project_sha256"], read["project_sha256"])
            else:
                self.assertEqual(content["text"], body(project, "board_summary_md")["markdown"])
                self.assertIn(digest, content["text"])
        (project / BOARD).write_bytes((project / BOARD).read_bytes() + b"\n")
        self.assertNotEqual(body(project, "read_pcb")["project_sha256"][BOARD], digest)

    def test_schematic(self):
        project = self.project
        result = body(project, "read_schematic")
        if shutil.which("kicad-cli"):
            self.assertEqual(result["components"][0]["ref"], "R1")
        else:
            self.assertEqual(result["status"], "unavailable")
        (project / "test.kicad_sch").unlink()
        self.assertEqual(body(project, "read_schematic")["refusal_code"], "no_schematic")

    def test_reject_arguments(self):
        project = self.project
        cases = [
            ("read_pcb", {"limit": True}), ("get_checks", {"limit": 501}), ("read_pcb", {"ref": "R", "net": "N"}),
            ("read_pcb", {"other": "file"}), ("read_schematic", {"net": "b\x00c"}),
            ("verify_claims", {"claims": []}), ("verify_claims", {"claims": [dict(type="pcb_pad", unknown=True)]}),
            ("verify_claims", {"claims": [dict(type="pcb_via", tol_mm=-1)]}),
            ("invoke_tool", {"name": "invoke_tool"}), ("query_design", {"file": "../x", "path": ["pcb"]}),
            ("get_checks", {"drc_file": "../x.json"}), ("read_pcb", {"board": "/etc/hosts"}),
            ("read_pcb", {"board": "a/../" + BOARD}), ("read_pcb", {"board": "C:\\x"}),
            ("read_pcb", {"board": ".private"}), ("read_pcb", {"board": "no.kicad_pcb"}),
            ("easyeda_inspect", {"source": BOARD}), ("spice", {"deck": "folder//deck.cir"}),
        ]
        for name, args in cases:
            with self.subTest(name=name, args=args):
                result = mcp.Server(project).call(name, args)
                self.assertTrue(result["isError"])
                self.assertIn(result["structuredContent"]["error"]["code"], {"invalid_path", "invalid_arguments"})
                self.assertTrue(result["structuredContent"]["project_sha256"][BOARD])

    def test_view_only_overrides_exports_and_tracks_project_mode(self):
        project = self.project
        server = mcp.Server(project, writes=True)
        marker = project / ".hr-view-only"
        marker.mkdir()

        def files():
            return {p.relative_to(project): p.read_bytes() for p in project.rglob("*") if p.is_file()}

        original = files()
        groups = server.call("list_tool_groups", {})["structuredContent"]
        self.assertTrue(groups["read_only"])
        self.assertTrue(groups["write_tools"])
        for name in groups["write_tools"]:
            for key, args in [(name, {}), ("invoke_tool", {"name": name})]:
                failure = server.call(key, args)["structuredContent"]["error"]
                self.assertEqual(failure["code"], "read_only_blocked")
                self.assertIn("View Only", failure["message"])
                self.assertEqual(files(), original)
        self.assertEqual(server.call("read_pcb", {})["structuredContent"]["counts"]["footprints"], 1)
        marker.rmdir()
        self.assertFalse(server.call("list_tool_groups", {})["structuredContent"]["read_only"])
        locked = wire(project, call("place"), "--allow-writes", "--view-only")
        self.assertIn("View Only", json.loads(locked)["result"]["structuredContent"]["error"]["message"])
        self.assertEqual(files(), original)

    def test_unknown_and_read_only(self):
        project = self.project
        server = mcp.Server(project)
        for name, args in [("unknown", {}), ("describe_tool", {"name": "unknown"}), ("invoke_tool", {"name": "unknown"})]:
            self.assertEqual(server.call(name, args)["structuredContent"]["error"]["code"], "unknown_tool")
        for name in body(project, "list_tool_groups")["write_tools"]:
            for key, args in [(name, {}), ("invoke_tool", {"name": name})]:
                response = server.call(key, args)
                self.assertTrue(response["isError"])
                self.assertEqual(response["structuredContent"]["error"]["code"], "read_only_blocked")
        self.assertFalse(wire(project, request("tools/call", dict(name="place"), None), "--allow-writes"))

    def test_implicit_companions_and_symlinks(self):
        project = self.project
        outside = project.parent / "outside.json"
        outside.write_text('{"secret":42}', encoding="utf-8")
        for name, target in [("test.audit.json", outside), ("external", project.parent)]:
            link = project / name
            try:
                link.symlink_to(target, target_is_directory=target.is_dir())
            except OSError:
                continue
            try:
                reply = mcp.Server(project, writes=True).call("read_pcb", {})
                self.assertEqual(reply["structuredContent"]["error"]["code"], "invalid_path")
                self.assertNotIn("secret", str(reply))
            finally:
                link.unlink()
        (project / "test.kicad_sch").write_text('(kicad_sch (version 20241229) (sheet (property "Sheetfile" "../out.kicad_sch")))', encoding="utf-8")
        self.assertEqual(mcp.Server(project).call("read_pcb", {})["structuredContent"]["error"]["code"], "invalid_path")
        (project / BOARD).unlink()
        err = json.loads(wire(project, request("resources/read", dict(uri="hyperroute://project/board-summary"))))
        self.assertEqual(err["error"]["code"], -32002)

    def test_server_process_no_network(self):
        if not sys.platform.startswith("linux") or not shutil.which("strace"):
            self.skipTest("Linux strace is required for the socket trace")
        project = self.project
        trace = self.tmp_path / "network.log"
        data = [request("initialize", {"protocolVersion": "2025-11-25"}),
                request("notifications/initialized", {}, None), request("ping"), request("tools/list"),
                request("resources/list"), request("resources/read", dict(uri="hyperroute://project/board-summary")),
                call("list_tool_groups"), call("describe_tool", name="route"), call("read_pcb"),
                call("read_schematic"), call("get_checks"), call("board_summary_md"),
                call("verify_claims", claims=[dict(type="pcb_layer", layer="F.Cu")]),
                call("invoke_tool", name="studio_render"), call("route")]
        run = subprocess.run(["strace", "-qq", "-f", "-e", "trace=network", "-e", "signal=none", "-o", str(trace),
                              sys.executable, "-BS", str(SCRIPT), "--project", str(project)],
                             input=b"".join(data), capture_output=True, timeout=90, check=True)
        replies = [json.loads(line) for line in run.stdout.splitlines()]
        self.assertEqual(len(replies), len(data) - 1)
        self.assertTrue(all(not reply["result"].get("isError") for reply in replies[:-1]))
        self.assertEqual(replies[-1]["result"]["structuredContent"]["error"]["code"], "read_only_blocked")
        # Some versions of strace include local copyfile's sendfile in the network group.
        self.assertFalse([line for line in trace.read_text(encoding="utf-8").splitlines() if "sendfile(" not in line])

    def test_output_boundary_and_failures(self):
        project = self.project
        server = mcp.Server(project, writes=True)
        with mock.patch.dict(os.environ, {"PATH": ""}):
            for output in ["../move.kicad_pcb", BOARD, "sub/file.kicad_pcb", "x.txt", "C:\\a.kicad_pcb"]:
                self.assertEqual(server.call("place", dict(output=output))["structuredContent"]["error"]["code"], "invalid_path")
            args = dict(output="new.kicad_pcb")
            self.assertEqual(server.call("place", args)["structuredContent"]["error"]["code"], "engine_unavailable")
            self.assertFalse((project / args["output"]).exists())
            (project / "stack.json").write_text('{"boards":{"board":{"pcb":"../other.kicad_pcb"}}}', encoding="utf-8")
            result = server.call("multiboard_check", {"manifest": "stack.json"})
            self.assertEqual(result["structuredContent"]["error"]["code"], "invalid_path")
            (project / "bad.json").write_text("{}", encoding="utf-8")
            result = server.call("release_jobset", dict(jobset="bad.json", output="release"))
            self.assertEqual(result["structuredContent"]["error"]["code"], "engine_failed")
            self.assertFalse((project / "release").exists())
            with mock.patch.object(mcp, "HERE", project):
                result = server.call("easyeda_import", dict(source="bad.json", output="converted"))
                self.assertEqual(result["structuredContent"]["error"]["code"], "engine_unavailable")

    def test_native_adapters_and_new_artifacts(self):
        """Check argument mapping and publication even on hosts without a native build."""
        project = self.project
        calls = []

        def engine(argv, **kwargs):
            self.assertTrue(kwargs["check"])
            self.assertEqual(kwargs["stdin"], subprocess.DEVNULL)
            self.assertNotEqual(kwargs["cwd"], project)
            self.assertNotIn("shell", kwargs)
            calls.append(argv)
            output = Path(argv[-1])
            if "--out" in argv:
                output.mkdir()
                (output / "import_cleanup_report.json").write_bytes(b'{"review":true}')
            elif output.suffix == ".json":
                output.write_bytes(b'{"result":42}')
            else:
                output.write_bytes(b"artifact")

        with mock.patch.object(mcp.subprocess, "run", engine), \
                mock.patch.object(mcp.shutil, "which", lambda name: "/bin/" + name), \
                mock.patch.object(mcp, "HERE", project.parent):
            (project.parent / "easyeda_to_kicad.py").touch()
            for name in ("a.dsn", "a.cir", "a.json", "a.cad"):
                (project / name).touch()
            for name, args, option in [
                    ("spice", dict(deck="a.cir"), "--spice"), ("rf_audit", {}, "--audit-json"),
                    ("emc_audit", {}, "--emc-json"), ("easyeda_inspect", dict(source="a.json"), "--cross-format-report"),
                    ("route", dict(dsn="a.dsn", output="a.ses"), "--input"),
                    ("enclosure_code_mode", dict(script="a.cad", output="a.step"), "--script"),
                    ("easyeda_import", dict(source="a.json", output="converted"), "--out"),
                    ("place", dict(board=BOARD, output="placed.kicad_pcb"), "--place")]:
                packet = json.loads(wire(project, call("invoke_tool", name=name, arguments=args), "--allow-writes"))["result"]
                self.assertFalse(packet["isError"], packet)
                self.assertIn(option, calls[-1])
                result = packet["structuredContent"]
                if name == "easyeda_import":
                    self.assertTrue(result["report"]["review"])
                    self.assertTrue((project / "converted" / "import_cleanup_report.json").exists())
                elif "output" in args:
                    self.assertEqual((project / args["output"]).read_bytes(), b"artifact")
                    self.assertEqual(result["output_sha256"][args["output"]], hashlib.sha256(b"artifact").hexdigest())
                else:
                    self.assertEqual(result["result"], 42)

    def test_release_verification_and_assembly(self):
        import multiboard_check
        project = self.project
        with mock.patch.object(mcp, "program", lambda name: name):
            (project / "package").mkdir()
            self.assertEqual(body(project, "order_file_check", package="package")["verdict"], "fail")
            (project / "stack.json").write_text('{"boards":{}}', encoding="utf-8")
            with mock.patch.object(multiboard_check, "check", lambda data, root, router, checker: dict(status="unassessed")):
                self.assertEqual(body(project, "multiboard_check", manifest="stack.json")["status"], "unassessed")

            def release(file, output, *, verify_only):
                self.assertEqual(file.name, "kr_jobset.json")
                if not verify_only:
                    output.mkdir()
                    (output / "release.zip").write_bytes(b"release")
                return hashlib.sha256((output / "release.zip").read_bytes()).hexdigest()

            with mock.patch.object(mcp.jobset, "release", release):
                packet = mcp.Server(project, writes=True).call("release_jobset", dict(jobset="kr_jobset.json", output="out"))
                digest = packet["structuredContent"]["report"]["manifest_sha256"]
                self.assertEqual(body(project, "verify_jobset", jobset="kr_jobset.json", folder="out")["manifest_sha256"], digest)

    def test_empty_artifacts_are_refused(self):
        for directory in (True, False):
            with self.subTest(directory=directory), tempfile.TemporaryDirectory() as td:
                tmp_path = Path(td)
                source = tmp_path / "empty"
                source.mkdir() if directory else source.touch()
                with self.assertRaises(mcp.Refusal):
                    mcp.publish(source, tmp_path / "out")
                self.assertFalse((tmp_path / "out").exists())

    def test_live_native_engines(self):
        if not shutil.which("hyperroute"):
            self.skipTest("No native build on PATH")
        project = self.project
        (project / "op.cir").write_text("V1 x 0 1\nR1 x 0 1000\n.op\n.probe x\n", encoding="utf-8")
        source = "easyeda_std_review.json"
        shutil.copyfile(FIXTURES / "easyeda" / source, project / source)
        for name, args in [("spice", dict(deck="op.cir")), ("emc_audit", {}), ("rf_audit", {}),
                           ("easyeda_inspect", dict(source=source))]:
            result = body(project, name, **args)
            self.assertEqual(result, body(project, name, **args))
            self.assertNotIn("hr-mcp-", str(result))
        self.assertEqual(result["format"], "easyeda_std")
        shutil.copyfile(FIXTURES / "cross_format" / "dsn" / "hr_crossfmt_4l.dsn", project / "board.dsn")
        response = mcp.Server(project, writes=True).call("route", dict(dsn="board.dsn", output="routed.ses"))
        self.assertFalse(response["isError"])
        self.assertGreater((project / "routed.ses").stat().st_size, 0)

    def test_snapshot_and_export_refuse_links(self):
        project = self.project
        tmp_path = self.tmp_path
        expected = mcp.snapshot(project)
        with without_fwalk():
            self.assertEqual(mcp.snapshot(project, tmp_path / "portable"), expected)
        with self.assertRaises(mcp.Refusal):
            mcp.snapshot(project, project / "recursive")
        linked = tmp_path / "link"
        try:
            linked.symlink_to(project / BOARD)
        except OSError:
            pass
        else:
            with self.assertRaises(mcp.Refusal):
                mcp.publish(linked, tmp_path / "bad")
        result = mcp.Server(project, writes=True).call("route", dict(dsn=BOARD, output="new.ses"))
        self.assertEqual(result["structuredContent"]["error"]["code"], "invalid_path")

    def test_snapshot_rejects_project_change(self):
        project = self.project
        tmp_path = self.tmp_path
        original = mcp.os.walk

        def fail(path, onerror):
            return original(tmp_path / "missing", onerror=onerror)

        with without_fwalk(), mock.patch.object(mcp.os, "walk", fail):
            self.assertTrue(mcp.Server(project).call("read_pcb", {})["isError"])

    def test_live_place_and_verified_jobset(self):
        if not shutil.which("hyperroute"):
            self.skipTest("No native build on PATH")
        project = self.project
        server = mcp.Server(project, writes=True)
        result = server.call("place", dict(output="placed.kicad_pcb"))
        self.assertFalse(result["isError"])
        self.assertEqual(body(project, "read_pcb", board="placed.kicad_pcb")["counts"]["footprints"], 1)
        if not shutil.which("kicad-cli") or subprocess.check_output(["kicad-cli", "version"]).strip() != b"10.0.9":
            self.skipTest("The release fixture requires KiCad 10.0.9")
        result = server.call("release_jobset", dict(jobset="kr_jobset.json", output="out"))
        self.assertFalse(result["isError"], result)
        digest = result["structuredContent"]["report"]["manifest_sha256"]
        self.assertEqual(body(project, "verify_jobset", jobset="kr_jobset.json", folder="out")["manifest_sha256"], digest)
        (project / "out" / "R-1" / "release.zip").write_bytes(b"changed")
        failed = server.call("verify_jobset", dict(jobset="kr_jobset.json", folder="out"))
        self.assertTrue(failed["isError"])

    def test_digest_and_permission_stability_across_wire_modes(self):
        project = self.project
        args = call("list_tool_groups")
        reply = json.loads(wire(project, args, "--full-tool-list", "--allow-writes"))
        self.assertIs(reply["result"]["structuredContent"]["read_only"], False)
        raw = wire(project, frame(args), "--allow-writes")
        self.assertEqual(json.loads(raw.split(b"\r\n\r\n")[1]), reply)

    def test_view_only_before_publication(self):
        def lock_during_export(name, args, folder, output):
            output.write_bytes(b"candidate")
            (self.project / ".hr-view-only").mkdir()
            return {}

        original = mcp.snapshot(self.project)
        with mock.patch.object(mcp, "execute", lock_during_export):
            reply = mcp.Server(self.project, writes=True).call("place", dict(output="new.kicad_pcb"))
        self.assertIn("View Only", reply["structuredContent"]["error"]["message"])
        self.assertFalse((self.project / "new.kicad_pcb").exists())
        self.assertEqual(mcp.snapshot(self.project), original)

    def test_changed_inputs_block_publication(self):
        project = self.project

        def concurrent_edit(name, args, folder, output):
            output.write_bytes(b"old output")
            (project / BOARD).write_bytes(b"new revision")
            return {}

        with mock.patch.object(mcp, "execute", concurrent_edit):
            result = mcp.Server(project, writes=True).call("place", dict(output="new.kicad_pcb"))
            self.assertEqual(result["structuredContent"]["error"]["code"], "stale_project")
            self.assertFalse((project / "new.kicad_pcb").exists())


if __name__ == "__main__":
    unittest.main()
