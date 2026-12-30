# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Exercise live attachment through MCP and a single-owner document adapter."""
from concurrent.futures import ThreadPoolExecutor
from http.client import HTTPConnection
import json
from pathlib import Path
import sys
import tempfile
import threading
import unittest
from types import SimpleNamespace
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import mcp_live_attach_bridge as live  # noqa: E402


class Window:
    def __init__(self):
        self.ui = ThreadPoolExecutor(max_workers=1)
        self.owner = self.dispatch(threading.get_ident)
        self.revision = 0
        self.last_edits = []
        self.user_is_dragging = False
        self.view = dict(viewport=[0, 0, 80, 40], active_layer="F.Cu", cursor_region="J1", selection=["a"])
        self.undo = []
        self.board = b"original"
        self.report = {"violations": [{"message": "clearance"}], "a/b": {"~1": 3}, "": True}

    def dispatch(self, callback):
        return self.ui.submit(callback).result(timeout=5)

    def apply(self, command, revision):
        assert threading.get_ident() == self.owner
        assert revision == self.revision and not self.user_is_dragging
        self.undo.append(self.board)
        self.board = json.dumps(command).encode()
        self.last_edits.append(command["action"])
        self.revision += 1

    def preview(self, command, revision):
        return dict(would_apply=command, revision=revision)

    def context(self):
        return self.view

    def overlay(self, marks, cursor, target):
        self.canvas = marks, cursor, target

    def prepare_job(self, name):
        assert threading.get_ident() == self.owner
        return lambda stop: self.report


def request(name, /, **args):
    return dict(jsonrpc="2.0", id=1, method="tools/call", params=dict(name=name, arguments=args))


class Attachment(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.policy = self.root / ".hr-agent-policy"
        self.gui = Window()
        self.addCleanup(self.gui.ui.shutdown)
        self.bridge = live.LiveBridge(self.root, self.gui, live.CAPABILITIES)
        self.addCleanup(self.gui.dispatch, self.bridge.close)

    def call(self, tool, **args):
        response = self.bridge.respond(json.dumps(request(tool, **args)).encode())
        result = response["result"]
        self.assertEqual(result["isError"], "error" in result["structuredContent"])
        return result["structuredContent"]

    def test_live_socket(self):
        with self.assertRaises(PermissionError):
            live.attach(self.bridge)
        for bad in ["0.0.0.0", "192.168.1.20", "localhost", "example.org", "::1", "127.0.0.2", ""]:
            with self.assertRaises(PermissionError):
                live.attach(self.bridge, enabled=True, host=bad)
        with live.attach(self.bridge, enabled=True) as server:
            with live.attach(self.bridge, enabled=True) as other:
                self.assertNotEqual(other.token, server.token)
            self.assertEqual(server.server_address[0], "127.0.0.1")
            thread = threading.Thread(target=server.serve_forever, args=(0.01,))
            thread.start()

            def post(message, token=server.token, body_bytes=None, **headers):
                conn = HTTPConnection(*server.server_address, timeout=3)
                try:
                    payload = json.dumps(message).encode() if body_bytes is None else body_bytes
                    conn.request("POST", "/mcp", payload,
                                 dict(Authorization="Bearer " + token, **headers))
                    response = conn.getresponse()
                    data = response.read()
                    return response.status, json.loads(data) if response.status == 200 else None
                finally:
                    conn.close()

            try:
                move = request("edit", action="move", arguments=dict(target="a", at=[1, 2]), if_revision=0)
                self.assertEqual(post(move, other.token, body_bytes=b"")[0], 401)
                self.assertEqual(post(move, body_bytes=b"", Origin="null")[0], 403)
                for host in ("localhost", "127.0.0.2", "example.org", "127.0.0.1:1"):
                    self.assertEqual(post(move, body_bytes=b"", Host=host)[0], 403)
                self.assertEqual(post(move, body_bytes=b"", **{"Content-Length": "123456789"})[0], 400)
                self.assertEqual(post({k: v for k, v in move.items() if k != "id"})[0], 202)
                self.assertEqual(self.gui.revision, 0)
                base = dict(jsonrpc="2.0", id=3)
                init = dict(base, method="initialize", params=dict(protocolVersion=live.mcp.VERSIONS[0]))
                self.assertEqual(post(init)[1]["result"]["capabilities"], dict(tools={}))
                tools = post(dict(base, method="tools/list"))[1]["result"]["tools"]
                self.assertEqual({t["name"] for t in tools}, set(live.TOOLS))
                self.assertIn("error", post(dict(base, method="resources/read"))[1])
                self.assertIn("error", post(request("route"))[1])
                self.assertEqual(post(move)[1]["result"]["structuredContent"], {"revision": 1})
                self.assertEqual(post(move)[1]["result"]["structuredContent"]["error"], "stale_revision")
                self.assertEqual(len(self.gui.undo), 1)
            finally:
                server.shutdown()
                thread.join()

    def test_bound_document_command_lifecycle(self):
        doc = Mock()
        doc.revision.side_effect = lambda: self.gui.revision
        doc.snapshot.side_effect = lambda: SimpleNamespace(revision=self.gui.revision)
        self.gui.command = lambda snap, cmd: SimpleNamespace(base_revision=snap.revision, command=cmd)
        self.gui.preview = lambda snap, cmd: dict(action=cmd["action"], revision=snap.revision)
        self.gui.prepare_job = lambda snap, name: lambda stop: dict(source=snap.revision)
        session = live.DocumentSession(doc, self.gui)
        self.bridge.gui = session
        self.assertIn("here:", self.call("context"))
        self.assertEqual(self.finish()["revision"], 0)
        dry = self.call("edit", action="delete", arguments=dict(objects=["a"]), if_revision=0)
        self.assertEqual(dry["preview"], dict(action="delete", revision=0))
        with self.assertRaises(ValueError):
            session.preview({}, 1)
        with self.assertRaises(ValueError):
            session.apply({}, 1)
        doc.stage.assert_not_called()
        move = dict(action="move", arguments=dict(target="a", at=[1, 2]), if_revision=0)
        doc.stage.side_effect = RuntimeError("human preview")
        self.assertEqual(self.call("edit", **move)["error"], "gui_unavailable")
        doc.cancel.assert_not_called()
        doc.stage.side_effect = None
        doc.accept.side_effect = RuntimeError("source changed")
        self.assertEqual(self.call("edit", **move)["error"], "gui_unavailable")
        doc.cancel.assert_called_once_with()
        doc.accept.side_effect = lambda: self.gui.apply(doc.stage.call_args.args[0].command, 0)
        self.assertEqual(self.call("edit", **move), dict(revision=1))
        self.assertEqual(self.call("edit", **move)["diff"], ["move"])
        self.assertEqual(len(self.gui.undo), 1)
        doc.save.assert_not_called()

    def test_revision_and_drag(self):
        for i in range(6):
            self.gui.dispatch(lambda: self.gui.apply(dict(action="user" + str(i)), self.gui.revision))
        move = dict(action="move", arguments=dict(target="a", at=[1, 2]))
        for bad in ({}, dict(if_revision=True), dict(if_revision=6.0)):
            self.assertEqual(self.call("edit", **move, **bad)["error"], "invalid_arguments")
        self.assertEqual(self.call("edit", **move, if_revision=1),
                         dict(error="stale_revision", revision=6, diff=["user2", "user3", "user4", "user5"]))
        self.gui.user_is_dragging = True
        self.assertTrue(self.call("context")["user_is_dragging"])
        for name, args in [("edit", move), ("render_to_window", dict(marks=[])),
                           ("agent_cursor", dict(name="one", at=[0, 0])), ("start_job", dict(name="drc")),
                           ("cancel_job", dict(job_id="j")),
                           ("commit", dict(preview_token="p", confirmation_token="c"))]:
            self.assertEqual(self.call(name, **args, if_revision=6)["error"], "user_is_dragging")
        self.assertEqual(len(self.gui.undo), 6)
        self.gui.user_is_dragging = False
        self.assertEqual(self.call("edit", **move, if_revision=6)["revision"], 7)
        with patch.object(self.gui, "apply", side_effect=RuntimeError("private")):
            self.assertEqual(self.call("edit", **move, if_revision=7), dict(error="gui_unavailable"))

    def test_context_and_temporary_canvas(self):
        path = self.root / "board.kicad_pcb"
        path.write_bytes(self.gui.board)
        first = self.call("context")
        self.assertEqual(first["here:"]["active_layer"], "F.Cu")
        self.assertEqual(first["person:"]["cursor_region"], "J1")
        self.gui.view["selection"][:] = ["c", "b"]
        self.gui.view["viewport"][0] = 1
        second = self.call("context")
        self.assertEqual(second["here:"], dict(viewport=[1, 0, 80, 40]))
        self.assertEqual(second["person:"], dict(selection=dict(added=["b", "c"], removed=["a"])))
        self.assertEqual(self.call("context")["person:"], {})
        marks = [dict(kind=kind, at=[1, 2], to=[3, 4]) for kind in ("highlight", "arrow")]
        marks.append(dict(kind="callout", at=[5, 6], text="Check clearance"))
        self.assertEqual(self.call("render_to_window", marks=[dict(kind="arrow", at=[1, 2])],
                                   if_revision=0)["error"], "invalid_mark")
        self.call("render_to_window", marks=marks, if_revision=0)
        self.call("agent_cursor", name="reviewer", at=[3, 4], if_revision=0)
        self.assertEqual(self.gui.canvas, (marks, dict(name="reviewer", at=[3, 4]), None))
        self.gui.dispatch(lambda: self.bridge.set_follow(True))
        self.assertEqual(self.gui.canvas[-1], [3, 4])
        self.call("agent_cursor", name="reviewer", at=[5, 6], if_revision=0)
        self.assertEqual(self.gui.canvas[-1], [5, 6])
        self.gui.dispatch(lambda: self.bridge.set_follow(False))
        self.call("render_to_window", marks=[], if_revision=0)
        self.assertEqual(self.gui.canvas[0], [])
        self.assertEqual((self.gui.undo, self.gui.board, path.read_bytes()), ([], b"original", b"original"))

    def test_risk_requires_trusted_second_step(self):
        for action, arguments in [("delete", {"objects": ["a", "b"]}), ("ripup", {"nets": ["x", "y"]}),
                                  ("set_rule", dict(rule="minimum_clearance", value=0))]:
            rev = self.gui.revision
            args = dict(action=action, arguments=arguments, if_revision=rev)
            dry = self.call("edit", **args)
            self.assertEqual(dry["preview"]["would_apply"]["action"], action)
            token = dry["preview_token"]
            self.assertIsNone(self.bridge.approve("no"))
            self.assertEqual(len(self.gui.undo), rev)
            commit = dict(preview_token=token, confirmation_token=token, if_revision=rev)
            self.assertEqual(self.call("commit", **commit)["error"], "confirmation_required")
            commit["confirmation_token"] = self.gui.dispatch(lambda: self.bridge.approve(token))
            self.assertEqual(self.call("commit", **commit, action="move")["error"], "invalid_arguments")
            self.assertEqual(self.call("commit", **commit)["revision"], rev + 1)
            commit["if_revision"] += 1
            self.assertEqual(self.call("commit", **commit)["error"], "confirmation_required")
        args["if_revision"] = self.gui.revision
        dry = self.call("edit", **args)
        with patch.object(live, "monotonic", return_value=float("inf")):
            self.assertIsNone(self.bridge.approve(dry["preview_token"]))
        self.gui.dispatch(lambda: self.gui.apply(dict(action="undo"), self.gui.revision))
        self.assertIsNone(self.bridge.approve(dry["preview_token"]))

    def finish(self):
        key = self.call("start_job", name="drc", if_revision=0)["job_id"]
        self.bridge.jobs[key][0].result(timeout=2)
        return self.call("poll_job", job_id=key)

    def test_bounded_results_and_json_pointer(self):
        self.gui.report["big"] = "x" * live.MAX_SLICE
        key = self.finish()["result_id"]
        read = lambda path: self.call("result", result_id=key, path=path)
        self.assertEqual(read("")["error"], "narrow_pointer")
        self.assertEqual(read("/violations/0"), dict(value={"message": "clearance"}))
        self.assertEqual(read("/a~1b/~01"), dict(value=3))
        self.assertEqual(read("/"), dict(value=True))
        for bad in ["a", "/~2", "/absent", "/violations/01", "/violations/-1", "/violations/9", "//a"]:
            self.assertEqual(read(bad)["error"], "invalid_pointer")
        self.assertEqual(read(False)["error"], "invalid_arguments")
        for _ in range(live.LIMIT):
            self.finish()
        self.assertEqual(read("")["error"], "unknown_result")
        self.gui.report = "x" * live.mcp.MAX_FRAME
        self.assertEqual(self.finish()["error"], "result_too_large")
        self.gui.report = object()
        self.assertEqual(self.finish()["error"], "job_failed")

    def test_array_pages(self):
        self.gui.report = {"items": list(range(300))}
        key = self.finish()["result_id"]
        def page(**kwargs):
            return self.call("result", result_id=key, path="/items", **kwargs)
        self.assertEqual(page(limit=2), dict(value=[0, 1], total=300, next_offset=2))
        self.assertEqual(page(offset=298), dict(value=[298, 299], total=300, next_offset=None))
        for args in (dict(limit=True), dict(offset=-1), dict(limit=0), dict(limit=257)):
            self.assertEqual(page(**args)["error"], "invalid_arguments")
        self.assertEqual(self.call("result", result_id=key, offset=0)["error"], "invalid_arguments")

    def test_cancellable_snapshot(self):
        started = threading.Event()
        def work(stop):
            started.set()
            stop.wait(timeout=3)
            return {}
        self.gui.prepare_job = lambda name: work
        key = self.call("start_job", name="audit", if_revision=0)["job_id"]
        self.assertTrue(started.wait(2))
        future = self.bridge.jobs[key][0]
        self.assertEqual(self.call("poll_job", job_id=key)["status"], "running")
        with patch.object(live, "LIMIT", 1):
            self.assertEqual(self.call("start_job", name="audit", if_revision=0)["error"], "job_limit")
        state = self.call("cancel_job", job_id=key, if_revision=0)["status"]
        future.result(timeout=2)
        if state == "cancelling":
            state = self.call("poll_job", job_id=key)["status"]
        self.assertEqual(state, "cancelled")
        self.assertEqual(self.call("poll_job", job_id=key)["error"], "unknown_job")
        self.call("start_job", name="audit", if_revision=0)

    def test_exact_tool_intersection(self):
        self.policy.write_text('{"enabled_tools":["edit","commit","context","agent_cursor"]}')
        bridge = live.LiveBridge(self.root, self.gui, {"context", "edit"},
                                 enabled_tools={"edit", "context", "agent_cursor"})
        self.addCleanup(self.gui.dispatch, bridge.close)
        def names():
            return {t["name"] for t in bridge.method("tools/list", {})["tools"]}
        self.assertEqual(names(), {"edit", "context"})
        self.assertEqual(bridge.call("commit", {})["structuredContent"]["error"], "permission_denied")
        self.policy.write_text('{"enabled_tools":["edit","context"],"capabilities":["context","canvas"]}')
        self.assertEqual(names(), {"context"})
        self.policy.unlink()
        self.assertEqual(names(), {"context"})
        self.assertEqual(bridge.call("edit", {})["structuredContent"]["error"], "permission_denied")

    def test_downward_only_cap(self):
        self.policy.write_text('{"capabilities":["context"]}')
        self.assertIn("here:", self.call("context"))
        self.policy.unlink()
        self.assertEqual(self.call("render_to_window", marks=[], if_revision=0)["error"], "permission_denied")
        self.policy.write_text('{"capabilities":["context","edit"]}')
        self.assertEqual(live.capped(self.root, {"context"}), {"context"})
        for invalid in ['{"enabled_tools":["unknown"]}', '{"capabilities":"edit"}',
                        '{"capabilities":[1]}', '{"capabilities":[],"capabilities":["context"]}', '{}', 'x']:
            self.policy.write_text(invalid)
            with self.assertLogs(level="WARNING"):
                self.assertFalse(live.capped(self.root, {"context"}))
        self.policy.unlink()
        self.policy.symlink_to("missing")
        with self.assertLogs(level="WARNING"):
            self.assertEqual(self.call("context")["error"], "permission_denied")


if __name__ == "__main__":
    unittest.main()
