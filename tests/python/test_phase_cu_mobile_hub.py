# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 874. Optional live Metal test uses KR_MOBILE_METAL (see the sweep)."""

from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager, redirect_stderr
import hashlib
import hmac
import http.client
import io
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest import mock
import xml.etree.ElementTree as ET
import zlib

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import studio_render_mobile_hub as hub  # noqa: E402


def photo(width, height, colour):
    def chunk(kind, payload):
        return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload))
    pixels = (b"\0" + bytes([colour % 256, 90, 50]) * width) * height
    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    return hub.studio.PNG + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(pixels)) + chunk(b"IEND", b"")


def sign(key, path, body=None, stamp=None, nonce=None):
    stamp = int(time.time()) if stamp is None else stamp
    nonce = nonce or secrets.token_hex(16)
    method = "GET" if body is None else "POST"
    msg = f"{method}\n{path}\n{stamp}\n{nonce}\n".encode() + (body or b"")
    return f"{stamp}.{nonce}." + hmac.new(key.encode(), msg, hashlib.sha256).hexdigest()


class MobileHubTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.project = Path(temp.name)
        self.board = self.project / "a.kicad_pcb"
        self.board.write_bytes(b"immutable")
        self.data = dict(board=self.board.name, generation=1, id="phone", camera="HeroMacro",
                         mask="Purple", finish="Silver", focus=[.4, .6], width=64, height=40, spp=1)

    @contextmanager
    def local(self, runner=None, **kwargs):
        with hub.Hub(self.project, port=0, runner=runner, **kwargs) as server:
            self.key = server.session.key
            self.address = server.server_address
            thread = threading.Thread(target=server.serve_forever, args=(.01,))
            thread.start()
            try:
                yield server
            finally:
                server.shutdown()
                thread.join()

    def request(self, path, data=None, token=None, **headers):
        body = json.dumps(data).encode() if data is not None and not isinstance(data, bytes) else data
        if token is None:
            token = sign(self.key, path, body)
        fields = {"Content-Type": "application/json", **headers}
        if token:
            fields["X-HR-Token"] = token
        conn = http.client.HTTPConnection(*self.address, timeout=300)
        try:
            conn.request("GET" if body is None else "POST", path, body, fields)
            response = conn.getresponse()
            return response.status, response.headers, response.read()
        finally:
            conn.close()

    def test_opt_in_bind_and_peer_policy(self):
        with mock.patch.object(socket.socket, "bind") as bind, redirect_stderr(io.StringIO()):
            with self.assertRaises(SystemExit):
                hub.main([])
            with self.assertRaises(ValueError):
                hub.Hub(self.project, concurrency=0)
            for ip in ("0.0.0.0", "127.0.0.2", "localhost", "::1", "::", "169.254.1.2",
                       "172.15.0.1", "172.32.1.2", "192.0.2.1", "100.64.0.1", "224.0.0.1"):
                with self.assertRaises(ValueError):
                    hub.Hub(self.project, bind=ip)
            for address in ("127.0.0.1", "0.0.0.0", "192.0.2.1"):
                with self.assertRaises(ValueError):
                    hub.Hub(self.project, allow_lan_interface=address)
            with self.assertRaises(ValueError):
                hub.local_address("10.0.1.1", "10.0.1.2")
            bind.assert_not_called()
        for ip in ("10.1.2.3", "172.16.0.1", "172.31.255.254", "192.168.2.3"):
            self.assertEqual(hub.local_address(ip), ip)
            self.assertEqual(hub.local_address("0.0.0.0", ip), ip)
        with self.local() as server:
            self.assertEqual(self.address[0], "127.0.0.1")
            self.assertTrue(server.verify_request(None, self.address))
            self.assertFalse(server.verify_request(None, ("10.0.0.2", 1)))
            self.assertFalse(server.verify_request(None, ("203.0.113.1", 1)))
            self.assertRegex(server.pairing_url, r"^http://127\.0\.0\.1:\d+/#[-\w]{43}$")

    def test_auth_origin_replay_expiry(self):
        with self.local() as server:
            for path in ("/health", "/api/boards", "/api/render", "/api/cancel"):
                body = self.data if path.endswith(("render", "cancel")) else None
                self.assertEqual(self.request(path, body, token="")[0], 401)
            for headers in ({"Origin": "null"}, {"Origin": "http://example.invalid"},
                            {"Sec-Fetch-Site": "cross-site"}, {"Host": "bad.invalid"}):
                self.assertEqual(self.request("/api/render", self.data, **headers)[0], 403)
            for headers, status in (({}, 401), ({"Origin": "null"}, 403)):
                malformed = {"Content-Type": "text/plain", **headers}
                self.assertEqual(self.request("/api/render", b"", token="", **malformed)[0], status)
            token = sign(self.key, "/health")
            self.assertEqual(self.request("/api/boards", token=token)[0], 401)
            self.assertEqual(self.request("/health", token=token)[0], 200)
            self.assertEqual(self.request("/health", token=token)[0], 401)
            for delta in (-31, 31):
                expired = sign(self.key, "/health", stamp=int(time.time())+delta)
                self.assertEqual(self.request("/health", token=expired)[0], 401)
            body = json.dumps(self.data).encode()
            good = sign(self.key, "/api/render", body)
            self.assertEqual(self.request("/api/render", body+b" ", good)[0], 401)
            self.assertEqual(self.request("/api/render", body, sign("wrong", "/api/render", body))[0], 401)
            self.assertEqual(self.request("/other")[0], 404)
            self.assertEqual(self.request("/other", self.data)[0], 404)
            # Even when wall time is adjusted backwards, the old nonce stays dead.
            now = int(time.time())
            with mock.patch.object(time, "time", return_value=now+40):
                self.assertEqual(self.request("/health")[0], 200)
            self.assertEqual(self.request("/health", token=token)[0], 401)
            server.session.wall = now
            server.session.last -= server.session.idle
            self.assertEqual(self.request("/health")[0], 401)
            server.session.last = time.monotonic()
            server.session.end = time.monotonic()
            self.assertEqual(self.request("/health")[0], 401)
        with self.local():
            self.assertEqual(self.request("/health", token=token)[0], 401)

    def test_offline_page(self):
        with self.local() as server:
            code, headers, raw = self.request("/", token="")
            self.assertEqual(code, 200)
            self.assertIn("connect-src 'self'", headers["Content-Security-Policy"])
            self.assertEqual(headers["Cache-Control"], "no-store")
            page = raw.decode()
            self.assertNotIn(server.token, page)
            self.assertNotIn(self.board.name, page)
            self.assertNotRegex(page.lower(), r"https?:|//[a-z0-9]|@import|\burl\s*\(|<link\b|<(script|img)\b[^>]*\bsrc=")
            self.assertEqual(page.count("fetch("), 1)
            self.assertIn("path='/api/'+route", page)
            for item in (*hub.CAMERAS, *hub.MASKS, *hub.FINISHES, "onpointermove", "setPointerCapture",
                         "pose.focus", "pose.zoom", "Save 2K PNG", "X-Content-SHA256", "controller.abort"):
                self.assertIn(item, page)

    @unittest.skipUnless(shutil.which("node"), "JavaScript runtime")
    def test_served_client_signs_touches_and_downloads(self):
        # Run the served JS with a small DOM substitute. Use real HTTP, blobs,
        # digests and the actual gesture handlers, including a non-ASCII board.
        self.board.rename(self.project / "café.kicad_pcb")
        frames = []

        def run(board, opts, cancel):
            frames.append(opts)
            return photo(opts["width"], opts["height"], opts["spp"])

        with self.local(run) as server:
            script = self.request("/", token="")[2].decode().split("<script>")[1].split("</script>")[0]
            harness = r"""
(() => {
'use strict';
const assert=require('node:assert/strict'), crypto=require('node:crypto').webcrypto;
const location=new URL(PAIRING),history={replaceState(){}},Option=class{constructor(x){this.value=x}};
const elements=new Map();
const document={getElementById(id){
  if(!elements.has(id))elements.set(id,{
    style:{},setPointerCapture(){},getBoundingClientRect(){return {width:320,height:200,left:0,top:0}},
    replaceChildren(...options){this.value=options[0].value},removeAttribute(k){delete this[k]}
  });
  return elements.get(id);
}};
const fetch=(path,opts)=>{
  assert.match(path,/^\/api\/(render|boards|cancel)$/);
  return globalThis.fetch(new URL(path,location),opts).catch(e=>{
    console.error('fetch_err:',path,e.message,e.cause);
    throw e;
  });
};
let poll;
const setTimeout=fn=>{poll=fn},clearTimeout=()=>{poll=null};
async function test(){
  await pair();
  assert(poll,el('status').textContent);
  const touch=(type,pointerId,clientX,clientY)=>stage['on'+type]({type,pointerId,clientX,clientY});
  touch('pointerdown',1,20,20);touch('pointermove',1,60,40);
  touch('pointerdown',2,120,40);touch('pointermove',2,180,60);
  touch('pointerup',1,60,40);touch('pointerup',2,180,60);
  assert.equal(pose.focus,null);
  touch('pointerdown',1,160,50);touch('pointerup',1,160,50);
  el('mask').value='Red';el('mask').onchange();
  await poll();
  assert(el('save').href,el('status').textContent);
  const png=await (await globalThis.fetch(el('save').href)).arrayBuffer();
  console.log(require('node:crypto').createHash('sha256').update(Buffer.from(png)).digest('hex'));
  el('camera').value='Top';el('camera').onchange();
  assert.equal(pose.zoom,1);assert.equal(pose.focus,null);assert(!el('save').href);
}
"""
            source = harness.replace("PAIRING", json.dumps(server.pairing_url)) + script.replace(
                "if(key)pair();",
                "test().catch(e=>{console.error(e);console.error('diag:',JSON.stringify({node:process.version,"
                "status:el('status').textContent,board:el('board').value,extended,pose:typeof pose,"
                "poll:typeof poll}));process.exitCode=1});") + "\n})();\n"
            output = subprocess.run(["node", "--input-type=commonjs"], input=source, text=True,
                                    capture_output=True, timeout=30)
            self.assertEqual(output.returncode, 0, output.stderr)
            self.assertEqual(output.stdout.strip(), hashlib.sha256(photo(2048, 1280, 256)).hexdigest())
            self.assertEqual([f["spp"] for f in frames], list(hub.PASSES))
            self.assertEqual(frames[-1]["focus"], [.5, .25])
            self.assertEqual(frames[-1]["mask"], "Red")
            for name in ("yaw", "pitch", "panX", "panY", "zoom"):
                self.assertGreater(frames[-1][name], int(name == "zoom"))

    def test_metal_adapter_contract(self):
        def run(board, options, cancel):
            self.assertEqual(board.with_suffix(".view").read_text().split(),
                             ["5", "2", "1", "0", "0", "1", "0", "0", "0.4", "0.6"])
            self.assertEqual(options["camera"], "Studio")
            return photo(64, 40, 1)

        with mock.patch.object(hub.studio, "command_runner", return_value=run), self.local(metal=True):
            code, headers, _ = self.request("/api/render", self.data)
            self.assertEqual(code, 200)
            self.assertEqual(json.loads(headers["X-Studio-Metadata"])["camera"], "HeroMacro")

    def test_qr_and_cli(self):
        with self.assertRaises(ValueError):
            hub.qr_svg("a"*79)
        qr = self.project / "pair.svg"
        output = io.StringIO()

        def serve(server):
            svg = qr.read_text()
            self.assertEqual(svg, hub.qr_svg(server.pairing_url))
            self.assertEqual(ET.fromstring(svg).get("viewBox"), "0 0 41 41")
            self.assertNotIn(server.token, svg)
            if os.name == "posix":
                self.assertEqual(qr.stat().st_mode & 0o077, 0)
            raise KeyboardInterrupt

        with mock.patch.object(hub.Hub, "serve_forever", serve), redirect_stderr(output):
            hub.main(["--port", "0", "--project", str(self.project), "--qr", str(qr)])
        self.assertFalse(qr.exists())
        self.assertIn("Private pairing link", output.getvalue())

    @unittest.skipUnless(sys.platform == "darwin" and shutil.which("swift"), "Core Image decoder")
    def test_independent_qr_decode(self):
        url = "http://192.168.255.254:65535/#" + secrets.token_urlsafe(32)
        svg = hub.qr_svg(url)
        pixels = bytearray([255]) * (410 * 410)
        for x, y in re.findall(r"M(\d+) (\d+)h1v1h-1z", svg):
            for row in range(10):
                offset = (10*int(y)+row)*410 + 10*int(x)
                pixels[offset:offset+10] = bytes(10)
        swift = """
import CoreImage
import Foundation
let data = FileHandle.standardInput.readDataToEndOfFile()
let image = CIImage(bitmapData:data, bytesPerRow:410, size:CGSize(width:410,height:410),
                    format:.L8, colorSpace:CGColorSpaceCreateDeviceGray())
let reader = CIDetector(ofType:CIDetectorTypeQRCode,context:nil,options:nil)!
let code = reader.features(in:image).first as? CIQRCodeFeature
print(code?.messageString ?? "")
"""
        result = subprocess.run(["swift", "-e", swift], input=bytes(pixels), capture_output=True, timeout=90)
        self.assertEqual(result.returncode, 0, result.stderr.decode())
        self.assertEqual(result.stdout.decode().strip(), url)

    def test_invalid_options_and_input(self):
        with self.local(lambda *_: b"not a PNG"):
            for edit in ({"generation": True}, {"generation": -1}, {"zoom": float("nan")},
                         {"pitch": 181}, {"yaw": False}, {"mask": []}, {"finish": "?"}, {"focus": [0, 2]},
                         {"id": 0}, {"camera": "Other"}, {"board": "../a.kicad_pcb"},
                         {"width": 5000}, {"spp": 257}, {"unknown": 0}, {"board": "missing.kicad_pcb"}):
                self.assertEqual(self.request("/api/render", self.data | edit)[0], 400, edit)
            for raw in (b"null", b"{", b"[]"):
                self.assertEqual(self.request("/api/render", raw)[0], 400)
            self.assertEqual(self.request("/api/render", self.data, **{"Content-Type":"text/plain"})[0], 400)
            self.assertEqual(self.request("/api/render", b"a"*4097)[0], 413)
            self.assertEqual(self.request("/api/render", self.data)[0], 502)
            self.assertEqual(self.request("/api/cancel", {"id": "phone"})[0], 404)
        with self.local() as server:
            server.runner = mock.Mock(return_value=photo(1024, 700, 3))
            self.assertEqual(self.request("/api/render", self.data)[0], 400)
            self.assertEqual(self.request("/api/render", {"board": self.board.name, "generation": 1})[0], 200)
            self.assertEqual(self.request("/api/render", {"board": self.board.name, "id": "base"})[0], 200)
            self.assertEqual(server.runner.call_args.args[1], dict(camera="Studio", width=1024, height=700, spp=32))

    def test_supersede_while_rendering(self):
        started, stopped = threading.Event(), threading.Event()

        def run(board, options, cancel):
            if options["yaw"] == 0:
                started.set()
                if cancel.wait(5):
                    stopped.set()
                raise RuntimeError
            return photo(64, 40, 4)

        with self.local(run), ThreadPoolExecutor(1) as pool:
            old = pool.submit(self.request, "/api/render", self.data)
            self.assertTrue(started.wait(5))
            self.assertEqual(self.request("/api/render", self.data)[0], 429)
            next_view = self.data | dict(generation=2, yaw=18, zoom=2, panX=.25)
            self.assertEqual(self.request("/api/render", next_view)[0], 200)
            self.assertEqual(old.result()[0], 409)
            self.assertTrue(stopped.is_set())
            self.assertEqual(self.request("/api/render", self.data)[0], 409)

    def test_cancel_ignores_stale_drag(self):
        started = threading.Event()

        def run(board, options, cancel):
            started.set()
            cancel.wait(5)
            return photo(64, 40, 1)

        with self.local(run), ThreadPoolExecutor(1) as pool:
            render = pool.submit(self.request, "/api/render", self.data)
            self.assertTrue(started.wait(5))
            self.assertEqual(self.request("/api/cancel", {"id":"phone", "generation":0})[0], 404)
            self.assertEqual(self.request("/api/cancel", {"id":"phone", "generation":1})[0], 200)
            self.assertEqual(render.result()[0], 409)

    def test_loopback_frames(self):
        seen = []

        def run(board, options, cancel):
            self.assertEqual(board.read_bytes(), b"immutable")
            self.assertNotEqual(board, self.board)
            self.assertEqual(options["focus"], [.4, .6])
            seen.append(options["spp"])
            return photo(options["width"], options["height"], options["spp"])

        with self.local(run):
            listing = json.loads(self.request("/api/boards")[2])
            self.assertEqual(listing, {"boards": [self.board.name], "extended": True})
            for spp in hub.PASSES:
                width = 2048 if spp == 256 else 64
                data = self.data | dict(width=width, height=width*5//8, spp=spp)
                code, headers, png = self.request("/api/render", data)
                self.assertEqual(code, 200)
                self.assertEqual(headers["Content-Type"], "image/png")
                self.assertEqual(hashlib.sha256(png).hexdigest(), headers["X-Content-SHA256"])
                self.assertEqual(json.loads(headers["X-Studio-Metadata"])["spp"], spp)
            self.assertEqual(png, photo(2048, 1280, 256))
            self.assertEqual(tuple(seen), (1, 4, 16, 64, 256))

    @unittest.skipUnless(sys.platform == "darwin", "macOS sandbox")
    def test_sandbox_loopback(self):
        policy = ('(version 1)(allow default)(deny network*)'
                  '(allow network-bind network-inbound (local ip "localhost:*"))'
                  '(allow network-outbound (remote ip "localhost:*"))')
        cases = ["MobileHubTests.test_loopback_frames", "MobileHubTests.test_supersede_while_rendering"]
        if shutil.which("node"):
            cases.append("MobileHubTests.test_served_client_signs_touches_and_downloads")
        if os.environ.get("KR_MOBILE_METAL"):
            cases.append("MobileHubTests.test_metal")
        result = subprocess.run(["sandbox-exec", "-p", policy, sys.executable, "-B", __file__, *cases],
                                capture_output=True, timeout=320)
        self.assertEqual(result.returncode, 0, result.stderr.decode())

    @unittest.skipUnless(os.environ.get("KR_MOBILE_METAL"), "set KR_MOBILE_METAL to the compiled bridge")
    def test_live_metal_cancel(self):
        shutil.copy(ROOT / "examples/tutorial/01_simple_board/simple_board.kicad_pcb", self.board)
        started, children = threading.Event(), []
        spawn = subprocess.Popen

        def launch(*args, **kwargs):
            children.append(spawn(*args, **kwargs))
            started.set()
            return children[-1]

        with self.local(metal=True, executable=os.environ["KR_MOBILE_METAL"]), ThreadPoolExecutor(1) as pool:
            with mock.patch.object(subprocess, "Popen", launch):
                expensive = self.data | dict(width=2048, height=1280, spp=256)
                previous = pool.submit(self.request, "/api/render", expensive)
                self.assertTrue(started.wait(5))
                self.assertEqual(self.request("/api/render", self.data | dict(generation=2, pitch=10))[0], 200)
                self.assertEqual(previous.result()[0], 409)
                self.assertLess(children[0].returncode, 0)
                self.assertEqual(children[1].returncode, 0)

    @unittest.skipUnless(os.environ.get("KR_MOBILE_METAL"), "set KR_MOBILE_METAL to the compiled bridge")
    def test_metal(self):
        shutil.copy(ROOT / "examples/tutorial/01_simple_board/simple_board.kicad_pcb", self.board)
        with self.local(metal=True, executable=os.environ["KR_MOBILE_METAL"]):
            digests = set()
            for edit in ({}, {"mask": "Blue"}, {"finish": "HASL"}, {"yaw": 18},
                         {"focus": [.75, .35]}, {"zoom": 1.25}, {"panX": .1}):
                code, headers, _ = self.request("/api/render", self.data | edit | dict(spp=4))
                self.assertEqual(code, 200)
                self.assertNotIn(headers["X-Content-SHA256"], digests, edit)
                digests.add(headers["X-Content-SHA256"])
            for width, spp in zip((512, 768, 1024, 1280, 2048), hub.PASSES):
                data = self.data | dict(width=width, height=width*5//8, spp=spp, yaw=12, pitch=5, zoom=1.1)
                code, headers, png = self.request("/api/render", data)
                self.assertEqual(code, 200)
                self.assertEqual(struct.unpack(">II", png[16:24]), (width, width*5//8))
                self.assertEqual(headers["X-Content-SHA256"], hashlib.sha256(png).hexdigest())
                print("Metal", width, spp, headers["X-Content-SHA256"], flush=True)


if __name__ == "__main__":
    unittest.main()
