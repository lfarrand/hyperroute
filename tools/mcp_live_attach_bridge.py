# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Opt-in, single-agent MCP attachment to one open document.

The host calls attach(..., enabled=True) and runs serve_forever off the UI
thread. Pass server.token directly to the client, never via URLs or logs.
POST one MCP JSON-RPC message to /mcp with Authorization: Bearer <token>.
Stop the server and close the bridge before switching documents.

Use gui = DocumentSession(document, window) with a bound GuiDocument.
window.dispatch(callback) synchronously runs callback on the document thread.
There, document.revision(), window.user_is_dragging and window.last_edits (brief strings,
including human edits and undo) reflect live document state. window.context()
returns viewport, active_layer, cursor_region and selection. window.overlay()
replaces the temporary drawing, cursor and optional Follow target, outside
the document. Call set_follow and approve only from trusted UI actions.
window.preview(snapshot, command) is a pure dry run. window.command(snapshot,
command) translates the same validated action to one GuiCommand. Both reject
unsupported operations. window.prepare_job(snapshot, name) returns a read-only
function taking a cancellation Event. The window tracks accepted edits, human
commands and undo in last_edits. Close the bridge on the document thread.

.hr-agent-policy is {"capabilities": ["context", "canvas", "edit", "jobs"]}
or {"enabled_tools": ["context", "render_to_window"]}, or both. These lists
intersect the globally enabled groups and exact tool names. Removing the file
cannot restore permissions in a live session.
"""
from __future__ import annotations

from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
from http.server import BaseHTTPRequestHandler
import logging
from pathlib import Path
import re
import secrets
from socketserver import TCPServer
from threading import Event
from time import monotonic

if __package__:
    from . import hyperroute_mcp_server as mcp
else:
    import hyperroute_mcp_server as mcp

LOOPBACK = "127.0.0.1"
LIMIT = 8
MAX_SLICE = 32 * 1024
CAPABILITIES = frozenset({"context", "canvas", "edit", "jobs"})
REV = dict(type="integer", minimum=0)
TEXT = mcp.string()
POINT = dict(type="array", minItems=2, maxItems=2, items=dict(type="number"))
MARK = mcp.obj(dict(kind=mcp.string(enum=["highlight", "arrow", "callout"]), at=POINT,
                    to=POINT, text=TEXT), "kind", "at")
TARGETS = dict(type="array", items=TEXT, minItems=1, maxItems=1024)
COMMANDS = {
    "move": mcp.obj(dict(target=TEXT, at=POINT), "target", "at"),
    "delete": mcp.obj(dict(objects=TARGETS), "objects"),
    "ripup": mcp.obj(dict(nets=TARGETS), "nets"),
    "set_rule": mcp.obj(dict(rule=TEXT, value=dict(type="number")), "rule", "value"),
}


def mutation(**fields):
    return mcp.obj(dict(if_revision=REV, **fields), "if_revision", *fields)


TOOLS = {
    "context": ("context", "Read here: and person: deltas.", mcp.obj({})),
    "render_to_window": ("canvas", "Replace temporary marks. An empty list clears them.",
                         mutation(marks=dict(type="array", items=MARK, maxItems=128))),
    "agent_cursor": ("canvas", "Move the named agent cursor.", mutation(name=TEXT, at=POINT)),
    "edit": ("edit", "Arguments by action: move {target,at}, delete {objects}, ripup {nets}, "
             "set_rule {rule,value}. Only move applies immediately.",
             mutation(action=mcp.string(enum=list(COMMANDS)), arguments=dict(type="object"))),
    "commit": ("edit", "Commit the exact preview after local user approval.",
               mutation(preview_token=TEXT, confirmation_token=TEXT)),
    "start_job": ("jobs", "Run a read-only check on a snapshot.",
                  mutation(name=mcp.string(enum=["drc", "audit"]))),
    "poll_job": ("jobs", "Read job status.", mcp.obj(dict(job_id=TEXT), "job_id")),
    "cancel_job": ("jobs", "Cancel a pending or running check.", mutation(job_id=TEXT)),
    "result": ("jobs", "Read an RFC 6901 pointer. Omit path for root. Page arrays with offset and limit.",
               mcp.obj(dict(result_id=TEXT, path=dict(type="string"), offset=REV,
                            limit=dict(type="integer", minimum=1, maximum=256)), "result_id")),
}


def fail(code, **detail):
    return dict(error=code, **detail)


def pointer(value, path):
    if not path:
        return value
    if not path.startswith("/") or re.search(r"~(?![01])", path):
        raise ValueError
    for raw in path[1:].split("/"):
        key = raw.replace("~1", "/").replace("~0", "~")
        if isinstance(value, list) and re.fullmatch(r"0|[1-9][0-9]*", key):
            value = value[int(key)]
        elif isinstance(value, dict):
            value = value[key]
        else:
            raise ValueError
    return value


def capped(root, global_tools):
    """Resolve only explicitly enabled tools. Invalid preferences fail closed."""
    file = root / ".hr-agent-policy"
    try:
        if file.is_symlink():
            raise ValueError
        try:
            file.lstat()
        except FileNotFoundError:
            return global_tools
        if not file.is_file() or file.stat().st_size > MAX_SLICE:
            raise ValueError
        policy = mcp.jobset.decode(file.read_bytes())
        if not isinstance(policy, dict) or not policy or policy.keys() - {"capabilities", "enabled_tools"}:
            raise ValueError
        for field, known in (("capabilities", CAPABILITIES), ("enabled_tools", TOOLS)):
            names = policy.get(field, list(known))
            if not isinstance(names, list) or not all(isinstance(x, str) and x in known for x in names):
                raise ValueError
        caps = policy.get("capabilities", CAPABILITIES)
        return global_tools.intersection(name for name in policy.get("enabled_tools", TOOLS)
                                         if TOOLS[name][0] in caps)
    except (ValueError, OSError, RecursionError):
        logging.warning("Rejected invalid .hr-agent-policy. All capabilities disabled.")
        return frozenset()


class DocumentSession:
    """Bind one open GuiDocument and the UI that owns it. Never save from MCP."""

    def __init__(self, document, window):
        self.document = document
        self.window = window
        self.dispatch = window.dispatch
        self.context = window.context
        self.overlay = window.overlay

    @property
    def revision(self):
        return self.document.revision()

    @property
    def user_is_dragging(self):
        return self.window.user_is_dragging

    @property
    def last_edits(self):
        return self.window.last_edits

    def preview(self, command, revision):
        snapshot = self.document.snapshot()
        if snapshot.revision != revision:
            raise ValueError
        return self.window.preview(snapshot, command)

    def apply(self, command, revision):
        native = self.window.command(self.document.snapshot(), command)
        if native.base_revision != revision or self.user_is_dragging:
            raise ValueError
        # stage refuses a stale revision or an outstanding human preview.
        # Cancel only a preview we staged ourselves.
        self.document.stage(native)
        try:
            self.document.accept()
        except Exception:
            self.document.cancel()
            raise

    def prepare_job(self, name):
        return self.window.prepare_job(self.document.snapshot(), name)


def run_check(work, stop):
    # Serialize and release large reports on the worker, even if nobody polls.
    try:
        raw = mcp.canonical(work(stop)).encode()
        return raw if len(raw) <= mcp.MAX_FRAME else fail("result_too_large")
    except Exception:
        return fail("job_failed")


class LiveBridge(mcp.Server):
    """Only method/respond framing is shared. No offline file tools are exposed."""

    def __init__(self, root, gui, capabilities, *, enabled_tools=None):
        super().__init__(Path(root).resolve(strict=True))
        self.gui = gui
        groups = CAPABILITIES.intersection(capabilities)
        self.global_tools = frozenset(name for name, (group, _, _) in TOOLS.items() if group in groups)
        if enabled_tools is not None:
            self.global_tools &= frozenset(enabled_tools)
        self.enabled = capped(self.root, self.global_tools)
        self.previous = {}
        self.marks = []
        self.cursor = None
        self.follow = False
        self.pending = None
        self.jobs = {}
        self.results = {}
        self.pool = ThreadPoolExecutor(max_workers=2)
        self.closed = False

    def close(self):
        self.closed = True
        self.enabled = frozenset()
        self.pending = None
        for future, stop, _ in self.jobs.values():
            stop.set()
            future.cancel()
        self.pool.shutdown(wait=False, cancel_futures=True)
        self.jobs.clear()
        self.results.clear()
        self.gui.overlay([], None, None)

    def method(self, method, params):
        if method in ("initialize", "ping"):
            reply = super().method(method, params)
            if method == "initialize":
                reply["capabilities"] = dict(tools={})
            return reply
        if method == "tools/list":
            self.enabled &= capped(self.root, self.global_tools)
            return dict(tools=[dict(name=name, description=desc, inputSchema=schema)
                               for name, (_, desc, schema) in TOOLS.items() if name in self.enabled])
        if method != "tools/call":
            raise mcp.RpcError(-32601, "Unknown method")
        name, args = params.get("name"), params.get("arguments", {})
        return self.call(name, args)

    def call(self, name, args):
        if not isinstance(name, str) or name not in TOOLS or not isinstance(args, dict):
            raise mcp.RpcError(-32602, "Invalid tool call")
        try:
            data = self.gui.dispatch(lambda: self._call(name, args))
        except (mcp.Refusal, ValueError, TypeError, KeyError, IndexError, OverflowError):
            data = fail("invalid_arguments")
        except Exception:
            data = fail("gui_unavailable")
        return dict(isError="error" in data, structuredContent=data,
                    content=[dict(type="text", text=mcp.canonical(data))])

    def _call(self, name, args):
        cap, _, schema = TOOLS[name]
        self.enabled &= capped(self.root, self.global_tools)
        if self.closed or name not in self.enabled:
            return fail("permission_denied")
        if name == "result":
            return self._slice(args)
        mcp.validate(args, schema)
        rev = self.gui.revision
        if "if_revision" in schema["required"]:
            if args["if_revision"] != rev:
                return fail("stale_revision", revision=rev, diff=[s[:160] for s in self.gui.last_edits[-4:]])
            if self.gui.user_is_dragging:
                return fail("user_is_dragging", revision=rev)
        if name == "context":
            return self._context(rev)
        if cap == "canvas":
            if name == "render_to_window":
                for mark in args["marks"]:
                    required = "text" if mark["kind"] == "callout" else "to"
                    if required not in mark:
                        return fail("invalid_mark")
                self.marks = deepcopy(args["marks"])
            else:
                self.cursor = dict(name=args["name"], at=args["at"])
            self._draw()
            return dict(revision=rev, follow=self.follow)
        if cap == "edit":
            return self._edit(name, args, rev)
        return self._job(name, args, rev)

    def _context(self, rev):
        now = self.gui.context()
        here = {k: now[k] for k in ("viewport", "active_layer") if self.previous.get(k) != now[k]}
        person = {}
        if self.previous.get("cursor_region") != now["cursor_region"]:
            person["cursor_region"] = now["cursor_region"]
        old, new = set(self.previous.get("selection", [])), set(now["selection"])
        if old != new:
            person["selection"] = dict(added=sorted(new - old), removed=sorted(old - new))
        self.previous = {k: deepcopy(now[k]) for k in ("viewport", "active_layer", "cursor_region", "selection")}
        return {"revision": rev, "here:": here, "person:": person, "user_is_dragging": self.gui.user_is_dragging}

    def _draw(self):
        target = self.cursor["at"] if self.cursor and self.follow else None
        self.gui.overlay(self.marks, self.cursor, target)

    def set_follow(self, enabled):
        self.follow = bool(enabled)
        self._draw()

    def approve(self, preview_token):
        """UI only. Issue a one-use receipt for the preview the user inspected."""
        if (self.pending and self.pending["preview_token"] == preview_token
                and self._current() and not self.gui.user_is_dragging):
            self.pending["confirmation_token"] = secrets.token_urlsafe(32)
            return self.pending["confirmation_token"]
        return None

    def _current(self):
        return self.pending["revision"] == self.gui.revision and monotonic() < self.pending["expires"]

    def _edit(self, name, args, rev):
        if name == "commit":
            pending = self.pending
            if not pending or not self._current() or any(
                    pending.get(k) != args[k] for k in ("preview_token", "confirmation_token")):
                return fail("confirmation_required")
            command = pending["command"]
        else:
            action = args["action"]
            mcp.validate(args["arguments"], COMMANDS[action])
            command = dict(action=action, **deepcopy(args["arguments"]))
            # A rule's units and direction are domain-specific. Guard every rule change.
            if action != "move":
                summary = self.gui.preview(deepcopy(command), rev)
                token = secrets.token_urlsafe(32)
                self.pending = dict(preview_token=token, command=command, revision=rev, expires=monotonic() + 120)
                return dict(preview=summary, preview_token=token, revision=rev)
        self.pending = None
        self.gui.apply(command, rev)
        return dict(revision=self.gui.revision)

    def _job(self, name, args, rev):
        if name == "start_job":
            if len(self.jobs) >= LIMIT:
                return fail("job_limit")
            work = self.gui.prepare_job(args["name"])
            stop = Event()
            key = secrets.token_urlsafe(16)
            self.jobs[key] = (self.pool.submit(run_check, work, stop), stop, rev)
            return dict(job_id=key, revision=rev)
        key = args["job_id"]
        if key not in self.jobs:
            return fail("unknown_job")
        future, stop, source = self.jobs[key]
        if name == "cancel_job":
            stop.set()
            future.cancel()
        if not future.done():
            return dict(status="cancelling" if stop.is_set() else "running", revision=source)
        del self.jobs[key]
        if stop.is_set():
            return dict(status="cancelled", revision=source)
        raw = future.result()
        if isinstance(raw, dict):
            return raw
        if len(self.results) >= LIMIT:
            del self.results[next(iter(self.results))]
        result_id = secrets.token_urlsafe(16)
        self.results[result_id] = raw
        return dict(status="done", result_id=result_id, revision=source)

    def _slice(self, args):
        # An empty string and whitespace object keys are legal in JSON Pointer.
        path = args.get("path", "")
        if not isinstance(path, str) or args.keys() - {"result_id", "path", "offset", "limit"}:
            return fail("invalid_arguments")
        key = args.get("result_id")
        if not isinstance(key, str) or key not in self.results:
            return fail("unknown_result")
        try:
            part = pointer(mcp.jobset.decode(self.results[key]), path)
        except (KeyError, IndexError, ValueError, OverflowError):
            return fail("invalid_pointer")
        page = {}
        if "offset" in args or "limit" in args:
            offset, limit = args.get("offset", 0), args.get("limit", 64)
            if (not isinstance(part, list) or type(offset) is not int or offset < 0
                    or type(limit) is not int or not 1 <= limit <= 256):
                return fail("invalid_arguments")
            end = offset + limit
            page = dict(total=len(part), next_offset=end if end < len(part) else None)
            part = part[offset:end]
        if len(mcp.canonical(part).encode()) > MAX_SLICE:
            return fail("narrow_pointer")
        return dict(value=part, **page)


class _Handler(BaseHTTPRequestHandler):
    timeout = 5

    def log_message(self, *args):
        pass  # Never log request lines or authentication material.

    def do_POST(self):
        auth = self.headers.get_all("Authorization", [])
        if len(auth) != 1 or not secrets.compare_digest(auth[0].encode(), self.server.bearer):
            return self.send_error(401)
        hosts = self.headers.get_all("Host", [])
        if hosts not in ([LOOPBACK], [f"{LOOPBACK}:{self.server.server_address[1]}"]):
            return self.send_error(403)
        if self.path != "/mcp" or "Origin" in self.headers or "Transfer-Encoding" in self.headers:
            return self.send_error(403)
        sizes = self.headers.get_all("Content-Length", [])
        if len(sizes) != 1 or not re.fullmatch("[0-9]{1,8}", sizes[0]) or int(sizes[0]) > mcp.MAX_FRAME:
            return self.send_error(400)
        raw = self.rfile.read(int(sizes[0]))
        if len(raw) != int(sizes[0]):
            return self.send_error(400)
        reply = self.server.bridge.respond(raw)
        body = b"" if reply is None else mcp.canonical(reply).encode()
        self.send_response(202 if reply is None else 200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def attach(bridge, *, enabled=False, host=LOOPBACK):
    """Bind only by explicit request. TCPServer avoids hostname and DNS lookups."""
    if enabled is not True or host != LOOPBACK:
        raise PermissionError("Explicit IPv4 loopback attachment required")
    server = TCPServer((LOOPBACK, 0), _Handler)
    server.bridge = bridge
    server.token = secrets.token_urlsafe(32)
    server.bearer = ("Bearer " + server.token).encode()
    return server
