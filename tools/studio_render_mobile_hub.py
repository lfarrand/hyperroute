#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Opt-in mobile Studio viewer. Use plain HTTP only on a trusted network.

Pair from the desktop SVG or paste the startup link. The fragment never goes
to the server. X-HR-Token carries timestamp.nonce.hex-HMAC over method, path,
timestamp, nonce and exact body joined with LF. Only the empty shell is public.
The desktop runner(board_snapshot, options, cancel) returns one PNG per poll.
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
import ssl
import struct
import sys
import tempfile
import threading
import time

if __package__:
    from . import studio_render_hub as studio
else:
    import studio_render_hub as studio


LOOPBACK = "127.0.0.1"
PRIVATE = tuple(map(ipaddress.IPv4Network, ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16")))
PASSES = (1, 4, 16)
WIDTHS = (320, 768, 2048)
STAGES = ("mat", "bench", "walnut", "sweep")
TONES = ("agx", "aces")
MASKS = ("Green", "MatteBlack", "White", "Blue", "Red", "Purple")
FINISHES = ("ENIG", "HASL", "Silver", "OSP")
CAMERAS = ("HeroMacro", *studio.CAMERAS)


def local_address(bind=LOOPBACK, allow_lan_interface=None):
    """Accept only loopback or one private IPv4 address."""
    if allow_lan_interface is not None:
        if bind not in (LOOPBACK, allow_lan_interface) or allow_lan_interface == LOOPBACK:
            raise ValueError("Expected a single private LAN interface")
        bind = allow_lan_interface
    address = ipaddress.IPv4Address(bind)
    if bind != str(address) or (bind != LOOPBACK and not any(address in net for net in PRIVATE)):
        raise ValueError("Expected 127.0.0.1 or a private LAN IPv4 address")
    return bind


def qr_svg(url):
    """QR Model 2, version 4-L, byte mode, one block, mask 0, four-module border."""
    payload = url.encode("ascii")
    if len(payload) > 78:
        raise ValueError("Pairing link too long")
    # Mode, byte count, data and four terminator bits are byte aligned together.
    bits = "0100" + f"{len(payload):08b}" + "".join(f"{b:08b}" for b in payload) + "0000"
    data = [int(bits[i:i+8], 2) for i in range(0, len(bits), 8)]
    data.extend([236, 17] * 40)
    data = data[:80]

    def multiply(a, b):
        result = 0
        while b:
            if b & 1:
                result ^= a
            a = (a << 1) ^ (0x11d if a & 128 else 0)
            b >>= 1
        return result

    # Reed-Solomon check symbols in GF(256).
    poly, root = [1], 1
    for _ in range(20):
        poly = [a ^ multiply(b, root) for a, b in zip(poly + [0], [0] + poly)]
        root = multiply(root, 2)
    check = [0] * 20
    for byte in data:
        factor = byte ^ check[0]
        check = [a ^ multiply(b, factor) for a, b in zip(check[1:] + [0], poly[1:])]
    stream = iter("".join(f"{b:08b}" for b in data + check) + "0000000")

    grid = [[None] * 33 for _ in range(33)]
    for i in range(33):
        grid[6][i] = grid[i][6] = i % 2 == 0
    for x, y in ((3, 3), (29, 3), (3, 29), (26, 26)):
        radius = 2 if x == y == 26 else 4
        for j in range(max(0, y-radius), min(33, y+radius+1)):
            for i in range(max(0, x-radius), min(33, x+radius+1)):
                distance = max(abs(i-x), abs(j-y))
                grid[j][i] = distance not in (2, 4) if radius == 4 else distance != 1
    positions = [0, 1, 2, 3, 4, 5, 7, 8]
    for i in range(15):
        dark = bool(0x77c4 & (1 << i))
        if i < 8:
            grid[positions[i]][8] = grid[8][32-i] = dark
        else:
            grid[8][positions[14-i]] = grid[18+i][8] = dark
    grid[25][8] = True
    for stripe, right in enumerate([*range(32, 6, -2), 5, 3, 1]):
        for y in (range(33) if stripe % 2 else reversed(range(33))):
            for x in (right, right-1):
                if grid[y][x] is None:
                    grid[y][x] = (next(stream) == "1") ^ ((x+y) % 2 == 0)
    path = "".join(f"M{x+4} {y+4}h1v1h-1z" for y, row in enumerate(grid)
                   for x, dark in enumerate(row) if dark)
    return ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 41 41" width="410" '
            'height="410" shape-rendering="crispEdges"><rect width="41" height="41" '
            f'fill="white"/><path d="{path}"/></svg>')


class Session:
    def __init__(self, lifetime=3600, idle=600):
        self.key = secrets.token_urlsafe(32)
        self.end = time.monotonic() + lifetime
        self.idle = idle
        self.last = time.monotonic()
        self.wall = time.time()
        self.seen = {}
        self.lock = threading.Lock()

    def expired(self):
        with self.lock:
            now = time.monotonic()
            return now >= self.end or now - self.last >= self.idle

    def accept(self, header, method, path, body):
        match = re.fullmatch(r"([0-9]{10})\.([0-9a-f]{32})\.([0-9a-f]{64})", header)
        if not match:
            return False
        stamp, nonce, signature = match.groups()
        message = f"{method}\n{path}\n{stamp}\n{nonce}\n".encode() + body
        expected = hmac.digest(self.key.encode(), message, "sha256").hex()
        if not hmac.compare_digest(expected, signature):
            return False
        with self.lock:
            now = time.monotonic()
            # A backwards clock correction must not revive discarded nonces.
            self.wall = wall = max(time.time(), self.wall)
            if now >= self.end or now - self.last >= self.idle or abs(wall - int(stamp)) >= 30:
                return False
            self.seen = {n: until for n, until in self.seen.items() if until > wall}
            if nonce in self.seen or len(self.seen) >= 4096:
                return False
            self.seen[nonce] = int(stamp) + 30
            self.last = now
            return True


def settings(data):
    extra = {"generation", "mask", "finish", "stage", "tone", "yaw", "pitch", "zoom", "panX", "panY", "focus"}
    core = {key: value for key, value in data.items() if key not in extra}
    camera = core.get("camera", "Studio")
    if camera == "HeroMacro":
        core["camera"] = "Studio"
    options = studio.settings(core)
    if camera != "HeroMacro" and not data.keys() & extra:
        return options
    generation = data.get("generation")
    if type(generation) is not int or not 0 < generation < 2**53:
        raise ValueError
    mask, finish = data.get("mask", "Green"), data.get("finish", "ENIG")
    stage, tone = data.get("stage", "mat"), data.get("tone", "agx")
    if mask not in MASKS or finish not in FINISHES or stage not in STAGES or tone not in TONES:
        raise ValueError
    options.update(camera=camera, mask=mask, finish=finish, stage=stage, tone=tone)
    for name, low, high in (("yaw", -360, 360), ("pitch", -180, 180), ("zoom", .25, 12),
                            ("panX", -2, 2), ("panY", -2, 2)):
        value = data.get(name, int(name == "zoom"))
        if type(value) not in (int, float) or not low <= value <= high:
            raise ValueError
        options[name] = value
    focus = data.get("focus")
    if focus is not None and (not isinstance(focus, list) or len(focus) != 2 or
                              any(type(v) not in (int, float) or not 0 <= v <= 1 for v in focus)):
        raise ValueError
    options["focus"] = focus
    return options


class Hub(studio.Hub):
    def __init__(self, project, *, port=8080, bind=LOOPBACK, allow_lan_interface=None,
                 runner=None, executable="hyperroute", device="auto", concurrency=1,
                 cert=None, key=None, idle=600):
        self.interface = local_address(bind, allow_lan_interface)
        if device not in ("auto", "cpu") or type(idle) is not int or not 1 <= idle <= 3600:
            raise ValueError("Invalid device or idle timeout")
        self.device = device
        if bool(cert) != bool(key):
            raise ValueError("Supply both --cert and --key")
        self.tls = None
        if cert:
            self.tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            self.tls.minimum_version = ssl.TLSVersion.TLSv1_2
            self.tls.load_cert_chain(cert, key)
        self.scheme = "https" if self.tls else "http"
        self.session = Session(idle=idle)
        self.latest = {}
        if type(concurrency) is not int or not 1 <= concurrency <= 4:
            raise ValueError("Expected one to four render slots")
        self.slots = threading.BoundedSemaphore(concurrency)
        super().__init__(project, port=port, runner=runner, executable=executable,
                         token=self.session.key, concurrency=concurrency)

    def server_bind(self):
        self.server_address = (self.interface, self.server_address[1])
        self.RequestHandlerClass = Handler
        super().server_bind()

    def get_request(self):
        sock, peer = super().get_request()
        if self.tls:
            # The worker has a timeout. Do not wait for TLS on the accept thread.
            sock = self.tls.wrap_socket(sock, server_side=True, do_handshake_on_connect=False)
        return sock, peer

    def service_actions(self):
        if self.session.expired():
            with self.lock:
                for cancel in self.jobs.values():
                    cancel.set()

    @property
    def pairing_url(self):
        host, port = self.server_address
        return f"{self.scheme}://{host}:{port}/#{self.session.key}"

    def verify_request(self, request, client_address):
        try:
            peer = local_address(client_address[0])
        except ValueError:
            return False
        return peer == LOOPBACK or self.interface != LOOPBACK

    def submit(self, job, generation):
        with self.lock:
            previous = self.latest.get(job, 0)
            if generation < previous:
                return 409
            if generation > previous:
                if not previous and len(self.latest) >= 256:
                    return 429
                self.latest[job] = generation
                if job in self.jobs:
                    self.jobs[job].set()
            elif job in self.jobs:
                return 429
            cancel = threading.Event()
            self.jobs[job] = cancel
            return cancel

    def render(self, job, generation, name, options):
        cancel = self.submit(job, generation)
        if isinstance(cancel, int):
            return cancel, {}
        try:
            with self.slots:
                if self.session.expired():
                    return 401, {}
                if cancel.is_set():
                    return 409, {}
                try:
                    source = studio.snapshot(self.root, name)
                except (OSError, ValueError):
                    return 400, {}
                with tempfile.TemporaryDirectory() as temp:
                    board = Path(temp) / "board.kicad_pcb"
                    board.write_bytes(source)
                    if "mask" in options or self.device != "auto":
                        options["device"] = self.device
                    png = self.runner(board, options.copy(), cancel)
                    record = board.with_suffix(".json")
                    if record.is_file():
                        options["backend"] = json.loads(record.read_bytes())["backend"]
                size = struct.pack(">II", options["width"], options["height"])
                if (len(png) > studio.MAX_PNG or not png.startswith(studio.PNG + b"\0\0\0\rIHDR" + size)
                        or not png.endswith(b"IEND\xaeB\x60\x82")):
                    raise ValueError
        except Exception:
            if self.session.expired():
                return 401, {}
            return (409 if cancel.is_set() else 502), {}
        finally:
            with self.lock:
                if self.jobs.get(job) is cancel:
                    del self.jobs[job]
        if self.session.expired():
            return 401, {}
        if cancel.is_set():
            return 409, {}
        meta = dict(options, board=name, sha256=hashlib.sha256(png).hexdigest())
        if generation:
            meta["generation"] = generation
        return 200, png, "image/png", meta


class Handler(studio.Handler):
    def allowed_headers(self):
        host, port = self.server.server_address
        scheme = self.server.scheme
        expected = host if port == (443 if self.server.tls else 80) else f"{host}:{port}"
        origin = scheme + "://" + expected
        hosts = [[expected], [f"{host}:{port}"]]
        if (self.headers.get_all("Host") not in hosts or
                self.headers.get_all("Origin", [origin]) != [origin] or
                self.headers.get_all("Sec-Fetch-Site", ["none"]) not in (["same-origin"], ["none"])):
            self.reply(403, {})
            return False
        tokens = self.headers.get_all("X-HR-Token", [])
        if self.command == "GET" and self.path == "/" and not tokens:
            return True
        if len(tokens) != 1 or not tokens[0] or self.server.session.expired():
            self.reply(401, {})
            return False
        return True

    def signed(self, body):
        if not self.server.session.accept(self.headers["X-HR-Token"], self.command, self.path, body):
            self.reply(401, {})
            return False
        return True

    def do_GET(self):
        if not self.allowed_headers():
            return
        if ("Transfer-Encoding" in self.headers or
                self.headers.get_all("Content-Length", ["0"]) != ["0"]):
            return self.reply(403, {})
        if "X-HR-Token" in self.headers and not self.signed(b""):
            return
        if self.path == "/":
            self.reply(200, PAGE.encode(), "text/html; charset=utf-8")
        elif self.path == "/health":
            self.reply(200, {"ok": True})
        elif self.path == "/api/boards":
            self.reply(200, {"boards": self.server.boards(), "extended": True})
        else:
            self.reply(404, {})

    def do_POST(self):
        if not self.allowed_headers():
            return
        try:
            if ("Transfer-Encoding" in self.headers or len(self.headers.get_all("Content-Length", [])) != 1
                    or not re.fullmatch("[0-9]+", self.headers["Content-Length"])):
                raise ValueError
            length = int(self.headers["Content-Length"])
            if not 0 < length <= 4096:
                return self.reply(413, {})
            body = self.rfile.read(length)
            if len(body) != length:
                raise ValueError
            if not self.signed(body):
                return
            if self.headers.get_content_type() != "application/json":
                raise ValueError
            data = json.loads(body)
            if not isinstance(data, dict):
                raise ValueError
            job = data.get("id", "default")
            if not isinstance(job, str) or not re.fullmatch(r"[a-zA-Z0-9_-]{1,64}", job):
                raise ValueError
            if self.path == "/api/cancel":
                if "generation" in data and type(data["generation"]) is not int:
                    raise ValueError
                with self.server.lock:
                    event = self.server.jobs.get(job)
                    if "generation" in data and data["generation"] != self.server.latest.get(job):
                        event = None
                    if event:
                        event.set()
                return self.reply(200 if event else 404, {"cancelled": bool(event)})
            if self.path != "/api/render":
                return self.reply(404, {})
            options = settings(data)
        except (ValueError, RecursionError):
            return self.reply(400, {})
        reply = self.server.render(job, data.get("generation", 0), data["board"], options)
        try:
            self.reply(*reply)
        except ConnectionError:
            pass  # The browser aborted this poll.


PAGE = r"""<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<meta name="referrer" content="no-referrer">
<title>HyperRoute Studio</title>
<style>
:root{color-scheme:dark;--mint:#9ce8c4;--dim:#aabcbf;--line:#344348}
*{box-sizing:border-box}
body{margin:0;background:#101719;color:#f2f7f5;font:16px system-ui}
main{max-width:1360px;margin:auto;padding:clamp(14px,3vw,32px);padding-bottom:max(18px,env(safe-area-inset-bottom))}
header,footer,.row{display:flex;align-items:center;justify-content:space-between;gap:12px}
h1{font-size:20px;letter-spacing:-.7px;margin:0}h1 b{color:var(--mint);font-weight:500}
header{margin-bottom:20px}small,label,output{font-size:13px;color:var(--dim)}
select,input,button,a{min-height:46px;font:500 16px system-ui;border:1px solid var(--line);border-radius:10px;
 color:inherit;background:#202b2f;padding:10px 12px;max-width:100%;min-width:0}
select{display:block;width:100%;margin-top:6px;color:#f2f7f5}label{flex:1;min-width:0}
button,a{cursor:pointer}a,#connect{background:var(--mint);color:#10362c;text-decoration:none;border:0;text-align:center}
a:not([href]){opacity:.45;pointer-events:none}
#stage{position:relative;background:#192326;border-radius:14px;aspect-ratio:8/5;overflow:hidden;touch-action:none;
 user-select:none;-webkit-user-select:none;-webkit-touch-callout:none;display:grid;place-items:center}
img{width:100%;display:block;pointer-events:none}
#mark{position:absolute;pointer-events:none;width:28px;height:28px;border-radius:50%;transform:translate(-50%,-50%);
 border:2px solid var(--mint);box-shadow:0 0 0 1px #152820,inset 0 0 0 1px #152820}
#meter{height:3px;margin-top:12px;border-radius:3px;background:var(--line)}
#meter div{height:100%;width:0;background:var(--mint);transition:width .18s}
footer{margin-top:10px}aside{display:grid;gap:16px;align-content:start;min-width:0}
section{min-width:0}article{display:grid;gap:24px}p{line-height:1.5;margin:0;color:var(--dim);font-size:14px}
#pair{margin:0 0 18px;display:flex;gap:10px}input{flex:1}
[hidden]{display:none!important}
@media(min-width:880px),(orientation:landscape) and (min-width:680px){
 article{grid-template-columns:minmax(0,1fr) clamp(260px,28vw,340px)}
 #stage{max-width:calc(140vh - 140px);margin:auto} }
</style></head>
<body><main><header><h1>HyperRoute <b>Studio</b></h1><small>Local render</small></header>
<form id="pair"><input id="key" aria-label="Pairing token" type="password" autocomplete="off"
 placeholder="Desktop pairing token"><button id="connect">Pair</button></form>
<article><section><div id="stage"><small id="empty">Scan the desktop code to begin</small>
<img hidden id="photo" draggable="false" alt="Board render"><span id="mark" hidden></span></div>
<div id="meter"><div id="progress"></div></div>
<footer><output id="status" aria-live="polite">Waiting for pairing</output><button id="reset">Reset view</button></footer>
</section><aside>
<label>Board<select id="board"></select></label>
<label>Camera<select id="camera"></select></label>
<div class="row"><label>Solder mask<select id="mask"></select></label>
<label>Finish<select id="finish"></select></label></div>
<div class="row"><label>Stage<select id="table"></select></label>
<label>Tone map<select id="tone"></select></label></div>
<label>Samples per pixel for the 2K image<select id="samples"></select></label>
<a id="save" download="studio.png">Save 2K PNG</a>
<p id="guide">Drag to orbit. Pinch to zoom and move two fingers to pan. Tap a point to focus.</p>
</aside></article></main>
<script>
'use strict';
/* LAN HTTP has no secure-context guarantee. Sign without sending the secret. */
const encode = s => new TextEncoder().encode(s);
const hex = a => Array.from(a, x=>x.toString(16).padStart(2,'0')).join('');
const random = () => hex(crypto.getRandomValues(new Uint8Array(16)));
const K = new Uint32Array([
  0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
  0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
  0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
  0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
  0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
  0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
  0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
  0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2]);
function sha256(bytes){
  const state = new Uint32Array([0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
                                0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19]);
  const buf = new Uint8Array(Math.ceil((bytes.length+9)/64)*64);
  const view = new DataView(buf.buffer), w = new Uint32Array(64);
  buf.set(bytes); buf[bytes.length]=128; view.setUint32(buf.length-4,bytes.length*8);
  const rot = (x,n) => (x>>>n)|(x<<(32-n));
  for(let offset=0;offset<buf.length;offset+=64){
    for(let i=0;i<16;i++) w[i]=view.getUint32(offset+4*i);
    for(let i=16;i<64;i++){
      const x=w[i-15],y=w[i-2];
      w[i]=w[i-16]+(rot(x,7)^rot(x,18)^(x>>>3))+w[i-7]+(rot(y,17)^rot(y,19)^(y>>>10));
    }
    let [a,b,c,d,e,f,g,h]=state;
    for(let i=0;i<64;i++){
      const u=h+(rot(e,6)^rot(e,11)^rot(e,25))+((e&f)^(~e&g))+K[i]+w[i];
      const v=(rot(a,2)^rot(a,13)^rot(a,22))+((a&b)^(a&c)^(b&c));
      h=g;g=f;f=e;e=(d+u)|0;d=c;c=b;b=a;a=(u+v)|0;
    }
    [a,b,c,d,e,f,g,h].forEach((n,i)=>state[i]+=n);
  }
  state.forEach((n,i)=>view.setUint32(i*4,n));
  return buf.slice(0,32);
}
function sign(key,message){
  const block=new Uint8Array(64);
  block.set(encode(key));
  const pad=(n,bytes)=>sha256(Uint8Array.of(...block.map(x=>x^n),...bytes));
  return hex(pad(92,pad(54,encode(message))));
}
const el=id=>document.getElementById(id), say=s=>el('status').textContent=s;
const id=random(), stage=el('stage'), mark=el('mark'), points=new Map();
let key=location.hash.slice(1),generation=0,controller,timer,url,pose,start;
history.replaceState(null,'',location.pathname);
async function api(route,data,signal){
  const method=data?'POST':'GET',body=data?JSON.stringify(data):'',path='/api/'+route;
  const stamp=Math.floor(Date.now()/1000),nonce=random();
  const mac=sign(key,[method,path,stamp,nonce,body].join('\n'));
  const headers={'X-HR-Token':[stamp,nonce,mac].join('.'),'Content-Type':'application/json'};
  const r=await fetch(path,{method,headers,body:body||undefined,signal,redirect:'error',credentials:'omit'});
  if(r.status===401){el('pair').hidden=false;throw Error('Pair again or check device clocks.')}
  if(!r.ok)throw Error('Studio request failed ('+r.status+')');
  return r;
}
const passes=__PASSES__,widths=__WIDTHS__;
async function stream(g,signal){
  try{
    for(const [i,width] of widths.entries()){
      const height=width*5/8,spp=i===widths.length-1?Number(el('samples').value):passes[i];
      const data={board:el('board').value,camera:el('camera').value,id,generation:g,width,height,spp};
      Object.assign(data,pose,{mask:el('mask').value,finish:el('finish').value,
                              stage:el('table').value,tone:el('tone').value});
      const r=await api('render',data,signal);
      const bytes=new Uint8Array(await r.arrayBuffer());
      if(g!==generation)return;
      if(hex(sha256(bytes))!==r.headers.get('X-Content-SHA256'))throw Error('PNG checksum failed');
      if(url)URL.revokeObjectURL(url);
      url=URL.createObjectURL(new Blob([bytes],{type:'image/png'}));
      el('photo').src=url;el('photo').hidden=false;el('empty').hidden=true;
      el('progress').style.width=(i+1)*100/passes.length+'%';
      say(width+' × '+height+' · '+spp+' spp');
      if(i===passes.length-1)el('save').href=url;
    }
  }catch(e){if(g===generation)say(e.message)}
}
function change(){
  if(!el('board').value)return;
  const g=++generation;
  clearTimeout(timer);
  if(controller){
    controller.abort();controller=null;
    api('cancel',{id,generation:g-1}).catch(()=>{});
  }
  el('save').removeAttribute('href');el('progress').style.width='0%';say('Rendering…');
  mark.hidden=!pose.focus;
  if(pose.focus){mark.style.left=pose.focus[0]*100+'%';mark.style.top=pose.focus[1]*100+'%'}
  timer=setTimeout(()=>{
    controller=new AbortController();
    return stream(g,controller.signal).finally(()=>{if(g===generation)controller=null});
  },60);
}
function reset(){pose={yaw:0,pitch:0,zoom:1,panX:0,panY:0,focus:null};change()}
function choices(name,values){el(name).replaceChildren(...values.map(x=>new Option(x,x)))}
async function pair(){
  try{
    if(!/^[a-zA-Z0-9_-]{43}$/.test(key))throw Error('Check the pairing token.');
    const data=await (await api('boards')).json();
    choices('board',data.boards);choices('camera',__CAMERAS__);
    choices('mask',__MASKS__);choices('finish',__FINISHES__);
    choices('table',__STAGES__);choices('tone',__TONES__);
    choices('samples',[passes[passes.length-1],64,256]);
    el('pair').hidden=true;
    if(!data.boards.length){say('No boards in this project.');return}
    el('empty').textContent='Preparing first pass…';reset();
  }catch(e){say(e.message)}
}
el('pair').onsubmit=e=>{e.preventDefault();key=el('key').value;el('key').value='';pair()};
el('camera').onchange=el('board').onchange=el('reset').onclick=reset;
for(const field of ['finish','mask','table','tone','samples'])el(field).onchange=change;
const clamp=(v,min,max)=>Math.min(max,Math.max(min,v));
const point=e=>({x:e.clientX,y:e.clientY});
const dist=(a,b)=>Math.hypot(a.x-b.x,a.y-b.y);
stage.onpointerdown=e=>{
  if(!pose || points.size>=2)return;
  stage.setPointerCapture(e.pointerId);points.set(e.pointerId,point(e));
  start=points.size===1?point(e):null;
};
stage.onpointermove=e=>{
  const old=points.get(e.pointerId),p=point(e),r=stage.getBoundingClientRect();
  if(!old || (start && dist(start,p)<5))return;
  start=null;pose.focus=null;
  const dx=(p.x-old.x)/r.width,dy=(p.y-old.y)/r.height;
  if(points.size===1){
    pose.yaw=(pose.yaw+dx*180)%360;pose.pitch=clamp(pose.pitch+dy*180,-180,180);
  }else{
    const other=Array.from(points.values()).find(q=>q!==old);
    pose.zoom=clamp(pose.zoom*Math.max(1,dist(p,other))/Math.max(1,dist(old,other)),.25,12);
    pose.panX=clamp(pose.panX+dx/2,-2,2);pose.panY=clamp(pose.panY+dy/2,-2,2);
  }
  points.set(e.pointerId,p);change();
};
stage.onpointercancel=stage.onlostpointercapture=stage.onpointerup=e=>{
  if(!points.delete(e.pointerId))return;
  if(start && e.type==='pointerup' && dist(start,point(e))<5){
    const r=stage.getBoundingClientRect();
    pose.focus=[clamp((e.clientX-r.left)/r.width,0,1),clamp((e.clientY-r.top)/r.height,0,1)];
    change();
  }
  start=null;
};
if(key)pair();
</script></body></html>"""
for placeholder, values in (("PASSES", PASSES), ("CAMERAS", CAMERAS), ("WIDTHS", WIDTHS),
                            ("STAGES", STAGES), ("TONES", TONES),
                            ("MASKS", MASKS), ("FINISHES", FINISHES)):
    PAGE = PAGE.replace("__" + placeholder + "__", json.dumps(values))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--project", required=True, type=Path)
    parser.add_argument("--port", type=int, default=8080)
    parser.add_argument("--bind", default=LOOPBACK, help="Use loopback or one private IPv4 address")
    parser.add_argument("--allow-lan-interface", metavar="PRIVATE_IP", help="Use this address on a trusted LAN")
    parser.add_argument("--executable", default="hyperroute")
    parser.add_argument("--device", choices=("auto", "cpu"), default="auto")
    parser.add_argument("--cert", type=Path, help="Local TLS certificate chain in PEM format")
    parser.add_argument("--key", type=Path, help="Local TLS private key in PEM format")
    parser.add_argument("--idle", type=int, default=600, help="Idle timeout in seconds (1 to 3600)")
    parser.add_argument("--concurrency", type=int, choices=range(1, 5), default=1)
    parser.add_argument("--qr", type=Path, help="Create a private temporary SVG for this session")
    args = vars(parser.parse_args(argv))
    qr = args.pop("qr")
    try:
        server = Hub(**args)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    with server:
        if qr:
            with open(qr, "x", encoding="ascii", opener=lambda path, flags: os.open(path, flags, 0o600)) as file:
                file.write(qr_svg(server.pairing_url))
        if not server.tls and server.interface != LOOPBACK:
            print("HTTP exposes the page and images. Use --cert and --key for TLS.", file=sys.stderr)
        print("Private pairing link", server.pairing_url, file=sys.stderr)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass
        finally:
            if qr:
                qr.unlink(missing_ok=True)


if __name__ == "__main__":
    main()
