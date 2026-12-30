#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Opt-in studio viewer. Use LAN mode only on a trusted network (plain HTTP).

The public page contains no project data. All API calls require a bearer token.
POST /api/render returns image/png. X-Studio-Metadata holds compact JSON with
the request parameters and the PNG digest. POST /api/cancel takes the job ID.
A runner(board_snapshot, settings, cancel_event) returns complete PNG bytes.
Use --executable to select the HyperRoute CLI. A generated local token is shown once at startup.
"""

import argparse
import hashlib
import hmac
import ipaddress
import json
import os
from pathlib import Path
import re
import secrets
import socketserver
import stat
import struct
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, HTTPServer

MAX_INPUT = 64 << 20
MAX_PNG = 40 << 20
CAMERAS = ("Studio", "Iso", "Top", "Bottom")
PNG = b"\x89PNG\r\n\x1a\n"


def settings(data):
    if not isinstance(data, dict) or data.keys() - {"board", "camera", "width", "height", "spp", "id"}:
        raise ValueError
    name = data.get("board")
    if (not isinstance(name, str) or not name.endswith(".kicad_pcb") or
            any(c in name for c in ("\\", ":", "\x00")) or
            any(not p or p.startswith(".") for p in name.split("/"))):
        raise ValueError
    camera = data.get("camera", "Studio")
    if camera not in CAMERAS:
        raise ValueError
    result = {"camera": camera}
    for key, default, limit in (("width", 1024, 4096), ("height", 700, 4096), ("spp", 32, 256)):
        value = data.get(key, default)
        if type(value) is not int or not 1 <= value <= limit:
            raise ValueError
        result[key] = value
    if result["width"] * result["height"] > 8_388_608:
        raise ValueError
    return result


def snapshot(root, name):
    """Pin each directory during traversal and never pass a mutable project path to a process."""
    parts = name.split("/")
    if os.open in os.supports_dir_fd and hasattr(os, "O_NOFOLLOW"):
        flags = os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW
        parent = os.open(root, flags)
        try:
            for part in parts[:-1]:
                child = os.open(part, flags, dir_fd=parent)
                os.close(parent)
                parent = child
            fd = os.open(parts[-1], os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK, dir_fd=parent)
        finally:
            os.close(parent)
        stream = os.fdopen(fd, "rb")
    else:
        path = root
        for part in parts:
            path = path / part
            if path.is_symlink() or getattr(path, "is_junction", lambda: False)():
                raise ValueError
        if not path.resolve(strict=True).is_relative_to(root) or not path.is_file():
            raise ValueError
        stream = path.open("rb")
    with stream:
        info = os.fstat(stream.fileno())
        if not stat.S_ISREG(info.st_mode) or info.st_size > MAX_INPUT:
            raise ValueError
        data = stream.read(MAX_INPUT + 1)
        if len(data) > MAX_INPUT:
            raise ValueError
        return data


def command_runner(executable):
    def run(board, options, cancel):
        output = board.with_suffix(".png")
        command = [executable, "--studio-render", str(board), "--output", str(output),
                   "--camera", options["camera"], "--width", str(options["width"]),
                   "--height", str(options["height"]), "--spp", str(options["spp"])]
        deadline = time.monotonic() + 300
        with subprocess.Popen(command, cwd=board.parent, stdin=subprocess.DEVNULL,
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) as process:
            while process.poll() is None:
                if cancel.wait(0.05) or time.monotonic() >= deadline:
                    process.kill()
                    raise RuntimeError
            if process.returncode or output.is_symlink() or output.stat().st_size > MAX_PNG:
                raise RuntimeError
        return output.read_bytes()
    return run


class Hub(socketserver.ThreadingMixIn, HTTPServer):
    # Avoid hostname resolution during HTTPServer.server_bind.
    server_bind = socketserver.TCPServer.server_bind
    daemon_threads = False

    def __init__(self, project, *, token=None, port=8080, bind_lan=False, concurrency=1,
                 runner=None, executable="hyperroute"):
        self.root = Path(project).resolve(strict=True)
        if not self.root.is_dir() or not 1 <= concurrency <= 4:
            raise ValueError("Expected a project directory and 1 to 4 render slots")
        if bind_lan and not token:
            raise ValueError("--bind-lan requires --token")
        self.token = secrets.token_urlsafe(32) if token is None else token
        if not re.fullmatch(r"[!-~]{1,256}", self.token):
            raise ValueError("Invalid bearer token")
        if os.path.dirname(executable):
            executable = str(Path(executable).resolve())
        self.runner = runner or command_runner(executable)
        self.jobs = {}
        self.lock = threading.Lock()
        self.concurrency = concurrency
        self.clients = threading.BoundedSemaphore(concurrency + 8)
        super().__init__(("0.0.0.0" if bind_lan else "127.0.0.1", port), Handler)

    def verify_request(self, request, client_address):
        address = ipaddress.ip_address(client_address[0])
        return address.is_loopback or address.is_link_local or any(
            address in ipaddress.ip_network(net) for net in ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16"))

    def process_request(self, request, client_address):
        if not self.clients.acquire(blocking=False):
            self.shutdown_request(request)
            return
        try:
            request.settimeout(10)
            super().process_request(request, client_address)
        except BaseException:
            self.clients.release()
            raise

    def process_request_thread(self, request, client_address):
        try:
            super().process_request_thread(request, client_address)
        finally:
            self.clients.release()

    def server_close(self):
        with self.lock:
            for event in self.jobs.values():
                event.set()
        super().server_close()

    def boards(self):
        result = []
        for parent, dirs, files in os.walk(self.root):
            path = Path(parent)
            dirs[:] = [d for d in dirs if not d.startswith(".") and not (path/d).is_symlink()
                       and (path/d).resolve().is_relative_to(self.root)]
            for file in files:
                board = path / file
                if (file.endswith(".kicad_pcb") and not file.startswith(".") and
                        not board.is_symlink() and board.is_file() and board.stat().st_size <= MAX_INPUT):
                    result.append(board.relative_to(self.root).as_posix())
        return sorted(result)


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass  # Never log client data or tokens.

    def reply(self, status, body, mime="application/json", metadata=None):
        if not isinstance(body, bytes):
            body = json.dumps(body, sort_keys=True).encode()
        self.send_response(status)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Content-Type", mime)
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Content-Security-Policy", "default-src 'none'; connect-src 'self'; "
                         "style-src 'unsafe-inline'; script-src 'unsafe-inline'; img-src 'self' blob:; "
                         "frame-ancestors 'none'; base-uri 'none'; form-action 'none'")
        if metadata:
            self.send_header("X-Studio-Metadata", json.dumps(metadata, sort_keys=True, separators=(",", ":")))
            self.send_header("X-Content-SHA256", metadata["sha256"])
        self.end_headers()
        self.wfile.write(body)

    def authorized(self):
        ip, port = self.connection.getsockname()[:2]
        host = self.headers.get("Host", "")
        hosts = {f"{ip}:{port}"}
        if ip == "127.0.0.1":
            hosts.add(f"localhost:{port}")
        if port == 80:
            hosts.update(h.split(":")[0] for h in tuple(hosts))
        if (host not in hosts or self.headers.get("Origin", "http://" + host) != "http://" + host or
                self.headers.get("Sec-Fetch-Site", "same-origin") not in ("same-origin", "none")):
            self.reply(403, {"error": "Origin refused"})
            return False
        if self.command == "GET" and self.path in ("/", "/favicon.ico"):
            return True
        supplied = self.headers.get("Authorization", "").encode("latin-1")
        if not hmac.compare_digest(supplied, ("Bearer " + self.server.token).encode()):
            self.reply(401, {"error": "Bearer token required"})
            return False
        return True

    def do_GET(self):
        if not self.authorized():
            return
        if self.path == "/":
            self.reply(200, PAGE.encode(), "text/html; charset=utf-8")
        elif self.path == "/favicon.ico":
            self.reply(204, b"", "image/x-icon")
        elif self.path == "/health":
            self.reply(200, {"ok": True})
        elif self.path == "/api/boards":
            self.reply(200, {"boards": self.server.boards()})
        else:
            self.reply(404, {})

    def do_POST(self):
        if not self.authorized():
            return
        if self.path not in ("/api/render", "/api/cancel"):
            return self.reply(404, {})
        try:
            if (self.headers.get_content_type() != "application/json" or
                    "Transfer-Encoding" in self.headers or len(self.headers.get_all("Content-Length", [])) != 1):
                raise ValueError
            length = int(self.headers["Content-Length"])
            if not 0 < length <= 4096:
                return self.reply(413, {})
            body = self.rfile.read(length)
            if len(body) != length:
                raise ValueError
            data = json.loads(body)
            if not isinstance(data, dict):
                raise ValueError
            job = data.get("id", "default")
            if not isinstance(job, str) or not re.fullmatch(r"[a-zA-Z0-9_-]{1,64}", job):
                raise ValueError
            if self.path == "/api/cancel":
                with self.server.lock:
                    event = self.server.jobs.get(job)
                    if event:
                        event.set()
                return self.reply(200 if event else 404, {"cancelled": bool(event)})
            if isinstance(data, dict) and "spp" in data and (
                    type(data["spp"]) is not int or not 1 <= data["spp"] <= 256):
                return self.reply(400, {"error": "Samples must be a whole number from 1 to 256."})
            options = settings(data)
        except (ValueError, RecursionError):
            return self.reply(400, {"error": "Invalid request"})
        cancel = threading.Event()
        with self.server.lock:
            busy = job in self.server.jobs or len(self.server.jobs) >= self.server.concurrency
            if not busy:
                self.server.jobs[job] = cancel
        if busy:
            return self.reply(429, {"error": "Studio busy"})
        status, body_out, mime, meta = 502, {"error": "Renderer failed"}, "application/json", None
        try:
            try:
                source = snapshot(self.server.root, data["board"])
            except (OSError, ValueError):
                status, body_out = 400, {"error": "Board unavailable"}
            else:
                try:
                    with tempfile.TemporaryDirectory() as temp:
                        board = Path(temp) / "board.kicad_pcb"
                        board.write_bytes(source)
                        png = self.server.runner(board, options.copy(), cancel)
                    size = struct.pack(">II", options["width"], options["height"])
                    if (len(png) > MAX_PNG or not png.startswith(PNG + b"\0\0\0\rIHDR" + size)
                            or not png.endswith(b"IEND\xaeB\x60\x82")):
                        raise ValueError
                except Exception:
                    if cancel.is_set():
                        status, body_out = 409, {"error": "Cancelled"}
                else:
                    if cancel.is_set():
                        status, body_out = 409, {"error": "Cancelled"}
                    else:
                        meta = dict(options, board=data["board"], sha256=hashlib.sha256(png).hexdigest())
                        status, body_out, mime = 200, png, "image/png"
        finally:
            with self.server.lock:
                del self.server.jobs[job]
        return self.reply(status, body_out, mime, meta)


PAGE = """<!doctype html>
<html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>HyperRoute Studio</title>

<style>
*{box-sizing:border-box}body{margin:0 auto;padding:clamp(16px,4vw,48px);max-width:1300px;
background:#101a20;color:#f2f6f7;font:16px system-ui}h1{font-weight:500;letter-spacing:-.04em}
section,nav{display:flex;gap:12px;flex-wrap:wrap;align-items:end;margin:16px 0}
label{flex:1;min-width:125px;color:#bed2d8}input,select,button,a{display:block;max-width:100%;
font:inherit;padding:12px;border:1px solid #42565f;border-radius:8px;background:#1d3039;color:white}
input,select{margin-top:6px;width:100%}button,a{cursor:pointer;text-decoration:none}
#render,#connect{background:#8ae6ca;color:#0d2924}button:disabled{opacity:.5}
img{width:100%;border-radius:12px}output{display:block;overflow-wrap:anywhere}
[hidden]{display:none}#photo{min-height:25vh;background:#192931;border-radius:12px}
@media(prefers-color-scheme:light){
 body{background:#f5f9fa;color:#18323c}label{color:#264955}
 input,select,button,a{background:white;color:#162c34;border-color:#78939d}
 #photo{background:#e1ecef}#render,#connect{background:#006753;color:white}
}
</style>
<h1>HyperRoute Studio</h1>
<section><label>Access token<input id="token" type="password" autocomplete="off"></label>
<button id="connect">Connect</button></section>
<label>Board<select id="board"></select></label>
<section><label>Camera<select id="camera"><option>Studio</option><option>Iso</option>
<option>Top</option><option>Bottom</option></select></label>
<label>Resolution<select id="size"><option>1024x700</option><option>2048x1400</option>
<option>2560x1440</option><option>3840x2160</option></select></label>
<label>Samples<input id="spp" type="number" min="1" max="256" value="32"></label></section>
<nav><button id="render" disabled>Render</button><button id="cancel" disabled>Cancel</button>
<a id="save" hidden download="studio.png">Download PNG</a></nav>
<p><output id="status" aria-live="polite">Connect to load your boards.</output></p>
<div id="photo"><img id="preview" hidden alt="Rendered circuit board"></div>
<script>
const el=id=>document.getElementById(id), say=text=>el('status').textContent=text;
let job, url;
async function api(route,body){
 const headers={Authorization:'Bearer '+el('token').value};
 if(body) headers['Content-Type']='application/json';
 const r=await fetch('/api/'+route,{headers,method:body?'POST':'GET',body:JSON.stringify(body)});
 if(!r.ok)throw Error((await r.json()).error || 'Request failed');
 return r;
}
function disconnect(){
 el('board').replaceChildren();
 el('render').disabled=true;
 el('save').hidden=el('preview').hidden=true;
 say('Connect to load your boards.');
}
el('token').oninput=disconnect;
el('connect').onclick=async()=>{
 disconnect();
 if(!el('token').value){say('Bearer token required');return}
 el('token').disabled=el('connect').disabled=true;
 try{
  const {boards}=await (await api('boards')).json();
  el('board').replaceChildren(...boards.map(name=>new Option(name,name)));
  el('render').disabled=!boards.length || !!job;
  say(boards.length?'Choose a board and camera.':'No boards in this project.');
 }catch(e){say(e.message)}
 finally{el('token').disabled=el('connect').disabled=false}
};
el('render').onclick=async()=>{
 const samples=Number(el('spp').value);
 if(!Number.isInteger(samples)||samples<1||samples>256){
  say('Samples must be a whole number from 1 to 256.');el('spp').focus();return;
 }
 el('token').disabled=el('connect').disabled=true;
 const [width,height]=el('size').value.split('x').map(Number);
 job=Array.from(crypto.getRandomValues(new Uint32Array(4))).join('-');
 el('render').disabled=true;el('cancel').disabled=false;say('Rendering…');
 try{
  const r=await api('render',{id:job,board:el('board').value,camera:el('camera').value,
    width,height,spp:Number(el('spp').value)});
  const image=await r.blob();
  if(url)URL.revokeObjectURL(url);
  url=URL.createObjectURL(image);el('preview').src=url;el('save').href=url;
  el('save').hidden=el('preview').hidden=false;say('SHA-256 '+r.headers.get('X-Content-SHA256'));
 }catch(e){say(e.message)}
 finally{job=null;el('token').disabled=el('connect').disabled=el('render').disabled=false;el('cancel').disabled=true}
};
el('cancel').onclick=async()=>{try{await api('cancel',{id:job})}catch(e){say(e.message)}};
</script></html>"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--project", required=True, type=Path)
    parser.add_argument("--bind-lan", action="store_true", help="Trusted networks only, HTTP is unencrypted")
    parser.add_argument("--token")
    parser.add_argument("--port", type=int, default=8080)
    parser.add_argument("--concurrency", type=int, choices=range(1, 5), default=1)
    parser.add_argument("--executable", default="hyperroute")
    args = parser.parse_args()
    if args.bind_lan and not args.token:
        parser.error("--bind-lan requires --token")
    with Hub(**vars(args)) as server:
        if args.token is None:
            print("Local access token", server.token, file=sys.stderr)
        print("Listening on", *server.server_address, file=sys.stderr)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass


if __name__ == "__main__":
    main()
