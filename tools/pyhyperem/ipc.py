# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Opt-in local service. One authenticated batch per connection, JSON bytes only.

Run python -m pyhyperem.cli_bridge --em-ipc-server ENDPOINT with a fresh
high-entropy PYHYPEREM_TOKEN in the environment. The client can cancel at
each progress boundary. No pickle deserialization or command execution.
"""
from __future__ import annotations

import hmac
from importlib import import_module
import json
from multiprocessing import connection
import os
from pathlib import Path
import re
import secrets
import sys
from typing import TYPE_CHECKING, Any, Callable, Iterator, Sequence

from .cli_bridge import canonical, execute
from .project import Document

_LIMIT = 8 * 1024 * 1024


def _address(endpoint: str) -> tuple[str, str | tuple[str, int]]:
    if endpoint.startswith("unix:") and os.name != "nt" and Path(endpoint[5:]).is_absolute():
        return "AF_UNIX", endpoint[5:]
    if os.name == "nt" and re.fullmatch(r"pipe:[a-zA-Z0-9_-]{1,128}", endpoint):
        return "AF_PIPE", "\\\\.\\pipe\\" + endpoint[5:]
    match = re.fullmatch(r"tcp:127\.0\.0\.1:([0-9]{1,5})", endpoint)
    if match and int(match[1]) <= 65535:
        return "AF_INET", ("127.0.0.1", int(match[1]))
    raise ValueError("expected local endpoint, TCP must bind to 127.0.0.1")


def _listener(family: str, address: str | tuple[str, int]) -> Any:
    if family != "AF_PIPE":
        return connection.Listener(address, family=family)
    # The stdlib pipe listener does not request PIPE_REJECT_REMOTE_CLIENTS.
    # Retain its overlapped I/O, first-instance protection and handle cleanup.
    win = import_module("_winapi")

    if TYPE_CHECKING:
        class PipeBase:
            def __init__(self, name: str | tuple[str, int]) -> None: ...
    else:
        PipeBase = getattr(connection, "PipeListener")

    class LocalPipe(PipeBase):
        def _new_handle(self, first: bool = False) -> int:
            flags = win.PIPE_ACCESS_DUPLEX | win.FILE_FLAG_OVERLAPPED
            if first:
                flags |= win.FILE_FLAG_FIRST_PIPE_INSTANCE
            reject_remote = 0x8
            mode = win.PIPE_TYPE_MESSAGE | win.PIPE_READMODE_MESSAGE | reject_remote
            return int(win.CreateNamedPipe(address, flags, mode, win.PIPE_UNLIMITED_INSTANCES,
                                           65536, 65536, win.NMPWAIT_WAIT_FOREVER, win.NULL))

    return LocalPipe(address)


def _key(token: str) -> bytes:
    if len(token) < 32:
        raise ValueError("set a random PYHYPEREM_TOKEN of at least 32 characters")
    return token.encode()


def _receive(conn: Any, limit: int = _LIMIT) -> bytes:
    if not conn.poll(30):
        raise TimeoutError("IPC peer did not respond")
    return bytes(conn.recv_bytes(limit))


def _batch(conn: Any, key: bytes) -> None:
    challenge = secrets.token_bytes(32)
    conn.send_bytes(challenge)
    proof = _receive(conn, 64)
    if len(proof) != 64 or not hmac.compare_digest(
            proof[32:], hmac.digest(key, b"client"+challenge+proof[:32], "sha256")):
        conn.send_bytes(b"denied")
        return
    conn.send_bytes(hmac.digest(key, b"server"+challenge+proof[:32], "sha256"))
    payload = json.loads(_receive(conn))
    if not isinstance(payload, list) or not 1 <= len(payload) <= 1024:
        raise ValueError("expected 1 to 1024 jobs")
    for index, job in enumerate(payload):
        conn.send_bytes(canonical(dict(event="progress", completed=index, total=len(payload))))
        command = _receive(conn, 16)
        if command == b"cancel":
            conn.send_bytes(canonical(dict(event="cancelled", completed=index)))
            return
        if command != b"continue":
            raise ValueError("expected continue or cancel")
        result = execute(job)
        conn.send_bytes(canonical(dict(event="result", index=index, result=result)))
    conn.send_bytes(canonical(dict(event="done", completed=len(payload))))


class Server:
    def __init__(self, endpoint: str, token: str) -> None:
        self.key = _key(token)
        family, address = _address(endpoint)
        self.listener = _listener(family, address)
        self.endpoint = endpoint
        if family == "AF_INET":
            self.endpoint = f"tcp:127.0.0.1:{self.listener.address[1]}"
        if family == "AF_UNIX":
            os.chmod(str(address), 0o600)

    def serve_one(self) -> None:
        with self.listener.accept() as conn:
            try:
                _batch(conn, self.key)
            except (ValueError, KeyError, TypeError, IndexError, ArithmeticError, RecursionError) as exc:
                conn.send_bytes(canonical(dict(event="error", reason=str(exc))))

    def close(self) -> None:
        self.listener.close()


def stream(endpoint: str, token: str, jobs: Sequence[Document],
           cancel: Callable[[], bool] | None = None) -> Iterator[Document]:
    family, address = _address(endpoint)
    key = _key(token)
    request = canonical_list(jobs)
    with connection.Client(address, family=family) as conn:
        challenge = _receive(conn, 32)
        nonce = secrets.token_bytes(32)
        conn.send_bytes(nonce+hmac.digest(key, b"client"+challenge+nonce, "sha256"))
        if not hmac.compare_digest(_receive(conn, 32),
                                   hmac.digest(key, b"server"+challenge+nonce, "sha256")):
            raise PermissionError("IPC authentication failed")
        conn.send_bytes(request)
        while True:
            event: Document = json.loads(_receive(conn))
            yield event
            if event["event"] == "progress":
                conn.send_bytes(b"cancel" if cancel and cancel() else b"continue")
            elif event["event"] in ("done", "cancelled", "error"):
                return


def canonical_list(jobs: Sequence[Document]) -> bytes:
    data = json.dumps(list(jobs), allow_nan=False, separators=(",", ":")).encode()
    if len(data) > _LIMIT:
        raise ValueError("IPC batch exceeds byte budget")
    return data


def serve(endpoint: str, *, once: bool = False) -> None:
    server = Server(endpoint, os.environ.get("PYHYPEREM_TOKEN", ""))
    try:
        print(server.endpoint, flush=True)
        while True:
            try:
                server.serve_one()
                if once:
                    return
            except (EOFError, OSError) as exc:
                print(f"IPC connection closed: {exc}", file=sys.stderr, flush=True)
    finally:
        server.close()
