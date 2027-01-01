# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
import contextlib
import hashlib
import http.client
import json
import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import unittest
from unittest import mock
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import studio_render_hub as hub  # noqa: E402


def photo(width, height):
    def chunk(tag, payload):
        return (struct.pack(">I", len(payload)) + tag + payload +
                struct.pack(">I", zlib.crc32(tag + payload)))
    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    data = (b"\0" + b"\x30\x90\x50" * width) * height
    return hub.PNG + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(data)) + chunk(b"IEND", b"")


class StudioHubTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.project = Path(temp.name) / "demo"
        (self.project / "boards").mkdir(parents=True)
        (self.project / "boards" / "a.kicad_pcb").write_bytes(b"example")
        (self.project / "ignore.txt").write_bytes(b"ignored")
        self.data = {"board": "boards/a.kicad_pcb", "width": 42, "height": 32, "spp": 4}
        self.render = "/api/render"
        self.runner = mock.Mock(return_value=photo(42, 32))

    @contextlib.contextmanager
    def local(self):
        with hub.Hub(self.project, port=0, runner=self.runner) as server:
            self.address = server.server_address
            self.auth = "Bearer " + server.token
            self.assertEqual(self.address[0], "127.0.0.1")
            thread = threading.Thread(target=server.serve_forever, args=(0.01,))
            thread.start()
            try:
                yield server
            finally:
                server.shutdown()
                thread.join()

    def request(self, route, data=None, timeout=5, **headers):
        conn = http.client.HTTPConnection(*self.address, timeout=timeout)
        try:
            defaults = {"Authorization": self.auth, "Content-Type": "application/json"}
            body = data if isinstance(data, bytes) or data is None else json.dumps(data)
            conn.request("GET" if data is None else "POST", route, body, defaults | headers)
            response = conn.getresponse()
            return response.status, response.headers, response.read()
        finally:
            conn.close()

    def test_binding_and_authentication(self):
        for options in ({"bind_lan": True}, {"token": ""}, {"concurrency": 5}, {"token": "a\nb"}):
            with self.assertRaises(ValueError):
                hub.Hub(self.project, port=0, **options)
        with self.local() as server:
            self.assertFalse(server.verify_request(None, ("203.0.113.1", 1)))
            self.assertTrue(server.verify_request(None, ("192.168.1.1", 1)))
            code, headers, page = self.request("/", Authorization="")
            self.assertEqual(code, 200)
            self.assertEqual(self.request("/favicon.ico", Authorization="")[0], 204)
            self.assertIn(b"prefers-color-scheme:light", page)
            self.assertNotIn(server.token.encode(), page)
            self.assertNotIn(b"a.kicad_pcb", page)
            self.assertIn("connect-src 'self'", headers["Content-Security-Policy"])
            for preset in hub.CAMERAS:
                self.assertIn(preset.encode(), page)
            for route, data in (("/health", None), ("/api/boards", None), (self.render, self.data)):
                self.assertEqual(self.request(route, data, Authorization="Bearer wrong")[0], 401)
            self.assertEqual(self.request("/health")[0], 200)
            self.assertEqual(self.request("/other")[0], 404)
            self.assertEqual(self.request("/other", {})[0], 404)
            for bad in ({"Origin": "null"}, {"Host": "bad.invalid"}, {"Sec-Fetch-Site": "cross-site"}):
                self.assertEqual(self.request(self.render, self.data, **bad)[0], 403)
            self.runner.assert_not_called()

    @unittest.skipUnless(shutil.which("node"), "Node runs the inline client without a browser")
    def test_client_disconnects_after_failed_reconnect(self):
        script = hub.PAGE.split("<script>", 1)[1].split("</script>", 1)[0]
        # Run the shipped handlers with just the DOM methods they need.
        harness = """
        const assert = require('assert').strict;
        const fields = {board:{replaceChildren(...options){this.options=options}}};
        const document = {getElementById(id){return fields[id] ||= {}}};
        function Option(name,value){this.value=value}
        let requests=0;
        async function fetch(path,{headers}){
          ++requests;
          assert.equal(path,'/api/boards');
          const ok=headers.Authorization==='Bearer valid';
          return {ok,json:async()=>ok?{boards:['a.kicad_pcb']}:{error:'Unauthorized'}};
        }
        """
        checks = """
        (async()=>{
          assert.equal(requests,0);
          fields.token.value='valid';
          await fields.connect.onclick();
          assert.equal(fields.board.options[0].value,'a.kicad_pcb');
          assert.equal(fields.render.disabled,false);
          fields.token.value='invalid';
          await fields.connect.onclick();
          assert.equal(fields.board.options.length,0);
          assert.equal(fields.render.disabled,true);
          assert.equal(fields.status.textContent,'Unauthorized');
          assert.equal(requests,2);
        })().catch(error=>{console.error(error);process.exitCode=1});
        """
        subprocess.run(["node", "-"], input=(harness + script + checks).encode(), check=True, timeout=10)

    def test_real_requests_without_server_dns_or_outbound_connections(self):
        connect = socket.socket.connect
        caller = threading.current_thread()
        attempts = []

        def checked(sock, address):
            if threading.current_thread() is not caller or address != self.address:
                attempts.append(address)
                raise AssertionError("Outbound request")
            return connect(sock, address)

        with mock.patch.object(socket.socket, "connect", checked), \
                mock.patch.object(socket, "getfqdn", side_effect=AssertionError), self.local():
            self.assertEqual(json.loads(self.request("/api/boards")[2]), {"boards": [self.data["board"]]})
            for camera in hub.CAMERAS:
                request = dict(self.data, camera=camera, id="preview")
                code, headers, png = self.request(self.render, request)
                self.assertEqual((code, headers["Content-Type"], png), (200, "image/png", photo(42, 32)))
                digest = hashlib.sha256(png).hexdigest()
                self.assertEqual(headers["X-Content-SHA256"], digest)
                self.assertEqual(json.loads(headers["X-Studio-Metadata"]),
                                 dict(self.data, camera=camera, sha256=digest))
                self.assertEqual(self.request(self.render, request)[1]["X-Studio-Metadata"],
                                 headers["X-Studio-Metadata"])
                self.assertFalse(self.runner.call_args.args[0].exists())
        self.assertFalse(attempts)

    def test_project_confinement(self):
        outside = self.project.parent / "outside.kicad_pcb"
        outside.write_bytes(b"private")
        try:
            (self.project / "link.kicad_pcb").symlink_to(outside)
            (self.project / "directory").symlink_to(self.project.parent, target_is_directory=True)
        except OSError:
            pass
        with self.local():
            self.assertEqual(json.loads(self.request("/api/boards")[2])["boards"], [self.data["board"]])
            for path in ("../outside.kicad_pcb", str(outside), "directory/outside.kicad_pcb",
                         "link.kicad_pcb", "boards/../../outside.kicad_pcb", "ignore.txt",
                         "C:\\outside.kicad_pcb", "bad\x00.kicad_pcb", "missing.kicad_pcb"):
                self.assertEqual(self.request(self.render, dict(self.data, board=path))[0], 400)
            with mock.patch.object(hub, "MAX_INPUT", 2):
                self.assertEqual(self.request(self.render, self.data)[0], 400)
        self.runner.assert_not_called()

    def test_limits_and_bad_input(self):
        with self.local():
            for samples in (0, 257, 1.5):
                code, _, message = self.request(self.render, self.data | {"spp": samples})
                self.assertEqual(code, 400)
                self.assertIn("Samples must be a whole number from 1 to 256", json.loads(message)["error"])
            for fields in ({"width": True}, {"height": -1}, {"spp": 257}, {"spp": 1.5},
                           {"width": 4097}, {"camera": "Other"}, {"id": "."}, {"option": 3},
                           {"width": 4096, "height": 4096}):
                self.assertEqual(self.request(self.render, self.data | fields)[0], 400)
            for body in (b"[", b"[]", b"\xff"):
                self.assertEqual(self.request(self.render, body)[0], 400)
            self.assertEqual(self.request(self.render, self.data, **{"Content-Type": "text/plain"})[0], 400)
            self.assertEqual(self.request(self.render, b"x"*4097)[0], 413)
            self.runner.assert_not_called()
            self.runner.return_value = photo(4, 5)
            self.assertEqual(self.request(self.render, self.data)[0], 502)
            self.runner.side_effect = RuntimeError("sensitive detail")
            status, _, body = self.request(self.render, self.data)
            self.assertEqual(status, 502)
            self.assertNotIn(b"sensitive", body)

    def test_concurrent_cancel_and_slot_reuse(self):
        started = threading.Event()

        def wait(board, options, cancel):
            if board.read_bytes() != b"example":
                raise ValueError
            started.set()
            cancel.wait(5)
            raise RuntimeError

        self.runner.side_effect = wait
        result = []
        with self.local():
            thread = threading.Thread(target=lambda: result.append(self.request(self.render, self.data)[0]))
            thread.start()
            self.assertTrue(started.wait(5))
            self.assertEqual(self.request(self.render, dict(self.data, id="second"))[0], 429)
            self.assertEqual(self.request("/api/cancel", {"id": "missing"})[0], 404)
            self.assertEqual(self.request("/api/cancel", {}, Authorization="")[0], 401)
            self.assertEqual(self.request("/api/cancel", {})[0], 200)
            thread.join(5)
            self.assertEqual(result, [409])
            self.runner.side_effect = None
            self.assertEqual(self.request(self.render, self.data)[0], 200)

    @unittest.skipUnless(os.environ.get("KR_STUDIO_EXECUTABLE") and os.environ.get("KR_STUDIO_BOARD"),
                         "Optional standalone studio smoke test")
    def test_standalone_render(self):
        board = Path(os.environ["KR_STUDIO_BOARD"])
        (self.project / self.data["board"]).write_bytes(board.read_bytes())
        self.runner = hub.command_runner(os.environ["KR_STUDIO_EXECUTABLE"])
        with self.local():
            data = dict(self.data, camera="Iso", width=450, height=320, spp=8)
            status, headers, image = self.request(self.render, data, timeout=30)
            self.assertEqual(status, 200)
            self.assertEqual(headers["X-Content-SHA256"], hashlib.sha256(image).hexdigest())
            self.assertEqual(image, self.request(self.render, data, timeout=30)[2])

    def test_command_and_cli(self):
        board = self.project / self.data["board"]
        board.with_suffix(".png").write_bytes(photo(42, 32))
        runner = hub.command_runner("hyperroute")
        event = threading.Event()
        with mock.patch.object(hub.subprocess, "Popen") as popen:
            process = popen.return_value.__enter__.return_value
            process.returncode = 0
            self.assertEqual(runner(board, hub.settings(self.data), event), photo(42, 32))
            self.assertIn("--studio-render", popen.call_args.args[0])
            process.returncode = 1
            with self.assertRaises(RuntimeError):
                runner(board, hub.settings(self.data), event)
            event.set()
            process.poll.return_value = None
            with self.assertRaises(RuntimeError):
                runner(board, hub.settings(self.data), event)
            process.kill.assert_called_once()
        args = ["hub", "--project", str(self.project), "--port", "0"]
        with mock.patch.object(sys, "argv", args), mock.patch.object(sys, "stderr"), \
                mock.patch.object(hub.Hub, "serve_forever", side_effect=KeyboardInterrupt):
            hub.main()
            args.append("--bind-lan")
            with self.assertRaises(SystemExit):
                hub.main()


if __name__ == "__main__":
    unittest.main()
