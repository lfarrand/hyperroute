# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Get consent for one request. Only the child process opens a connection."""

from dataclasses import dataclass
import http.client
import ipaddress
import json
import os
from pathlib import Path
import re
import socket
import ssl
import subprocess
import sys
import threading
from urllib.parse import urlsplit


class ServiceError(RuntimeError):
    """A message that the caller can show to the user."""


class HttpError(ServiceError):
    def __init__(self, status):
        super().__init__(f"HTTP {status}")
        self.status = status


class SystemVault:
    """Select only the native store. Do not use a file backend."""

    @staticmethod
    def _backend():
        if sys.platform == "win32":
            from keyring.backends.Windows import WinVaultKeyring
            return WinVaultKeyring()
        if sys.platform == "darwin":
            from keyring.backends.macOS import Keyring
        else:
            from keyring.backends.SecretService import Keyring
        return Keyring()

    def read(self, origin):
        return self._backend().get_password("HyperRoute " + origin, "API")

    def write(self, origin, key):
        self._backend().set_password("HyperRoute " + origin, "API", key)

    def remove(self, origin):
        self._backend().delete_password("HyperRoute " + origin, "API")


@dataclass(frozen=True)
class Endpoint:
    url: str
    protocol: str
    model: str = ""
    local: bool = False
    keyed: bool = False

    def __post_init__(self):
        try:
            parts = urlsplit(self.url)
            host, port = parts.hostname, parts.port
        except ValueError:
            raise ServiceError("Invalid service address.") from None
        if (not host or parts.username is not None or port == 0 or parts.netloc.endswith(":")
                or re.search(r"[^\x21-\x7e]|[\\#]", self.url)
                or not re.fullmatch(r"[a-z0-9.:-]+", host)
                or ("?" in self.url and self.protocol != "pdf")):
            raise ServiceError("Use a plain service address without credentials.")
        if self.local:
            if host not in ("127.0.0.1", "::1") or parts.scheme not in ("http", "https"):
                raise ServiceError("Select a loopback address for a local service.")
        elif parts.scheme != "https" or host in ("127.0.0.1", "::1", "localhost"):
            raise ServiceError("Use HTTPS or select a local service.")
        if self.protocol not in ("mcp", "zenode", "pdf") or (self.model and self.protocol != "zenode"):
            raise ServiceError("Invalid protocol or model.")
        if self.protocol == "pdf" and (self.keyed or self.local or port not in (443, None)):
            raise ServiceError("Use a public HTTPS address for the PDF.")

    @property
    def origin(self):
        parts = urlsplit(self.url)
        host = f"[{parts.hostname}]" if ":" in parts.hostname else parts.hostname
        default = 443 if parts.scheme == "https" else 80
        suffix = f":{parts.port}" if parts.port and parts.port != default else ""
        return f"{parts.scheme}://{host}{suffix}"


def confirm(preview):
    if not sys.stdin.isatty() or not sys.stderr.isatty():
        return False
    print(preview, file=sys.stderr)
    print("Send this request once? Type yes to send.", file=sys.stderr, flush=True)
    return sys.stdin.readline().strip() == "yes"


class Service:
    """One endpoint per service. A change discards all pending approvals."""

    def __init__(self, endpoint, *, consent=None, vault=None):
        self._endpoint = endpoint
        self._consent = consent
        self._vault = vault if vault is not None else SystemVault()
        self._lock = threading.Lock()
        self._generation = 0
        self._active = None

    @property
    def endpoint(self):
        return self._endpoint

    def _cancel(self):
        self._generation += 1
        if self._active is not None:
            self._active.kill()

    def cancel(self):
        with self._lock:
            self._cancel()

    def disable(self):
        with self._lock:
            self._consent = None
            self._cancel()

    def change_endpoint(self, endpoint):
        with self._lock:
            self._cancel()
            self._endpoint = endpoint
            self._consent = None

    def _credential(self, operation, origin, *args):
        try:
            return operation(origin, *args)
        except Exception:
            raise ServiceError("The system credential store is locked or unavailable.") from None

    def set_key(self, key):
        with self._lock:
            self._cancel()
            if not key or not re.fullmatch(r"[!-~]+", key):
                raise ServiceError("Invalid service key.")
            self._credential(self._vault.write, self.endpoint.origin, key)

    def remove_key(self):
        with self._lock:
            self._cancel()
            self._credential(self._vault.remove, self.endpoint.origin)

    def request(self, fields, *, session=None, timeout=15, pdf=None):
        with self._lock:
            consent, generation = self._consent, self._generation
            endpoint = self.endpoint if pdf is None else Endpoint(pdf, "pdf")
            if consent is None or self._active is not None:
                raise ServiceError("The service is off or busy.")
        if endpoint.model:
            fields = dict(fields, model=endpoint.model)
        body = json.dumps(fields, allow_nan=False, sort_keys=True) if pdf is None else None
        headers = {"Accept": "application/json", "User-Agent": "HyperRoute-PartData/0.1"}
        if pdf is None:
            headers["Content-Type"] = "application/json"
        else:
            headers["Accept"] = "application/pdf"
        if endpoint.protocol == "mcp":
            headers["Accept"] += ", text/event-stream"
            if session:
                if not re.fullmatch(r"[!-~]+", session):
                    raise ServiceError("Invalid MCP session identifier.")
                headers["Mcp-Session-Id"] = session
        shown = dict(headers)
        if "Mcp-Session-Id" in shown:
            shown["Mcp-Session-Id"] = "[session]"
        if endpoint.keyed:
            shown["Authorization"] = "Bearer [system key]"
        preview = json.dumps(dict(origin=endpoint.origin, url=endpoint.url, protocol=endpoint.protocol,
                                  method="GET" if body is None else "POST", headers=shown,
                                  fields=json.loads(body) if body else None), sort_keys=True, indent=2)
        if consent(preview) is not True:
            raise ServiceError("The user did not approve this request.")
        with self._lock:
            if generation != self._generation:
                raise ServiceError("Request cancelled.")
        if endpoint.keyed:
            key = self._credential(self._vault.read, endpoint.origin)
            if not key or not re.fullmatch(r"[!-~]+", key):
                raise ServiceError("No valid key for this origin.")
            headers["Authorization"] = "Bearer " + key
        packet = json.dumps([vars(endpoint), headers, body, timeout]).encode()
        with self._lock:
            if generation != self._generation or self._active is not None:
                raise ServiceError("Request cancelled.")
            # Use a private pipe. Do not pass keys in the command or the environment.
            env = {k: os.environ[k] for k in ("SystemRoot", "WINDIR") if k in os.environ}
            child = subprocess.Popen([sys.executable, "-I", "-S", str(Path(__file__).resolve())],
                                     stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=subprocess.DEVNULL, env=env)
            self._active = child
        try:
            with child:
                try:
                    output, _ = child.communicate(packet, timeout=timeout + 2)
                except subprocess.TimeoutExpired:
                    raise ServiceError("Request timed out.") from None
                finally:
                    if child.poll() is None:
                        child.kill()
        finally:
            with self._lock:
                self._active = None
                if generation != self._generation:
                    raise ServiceError("Request cancelled.")
        if child.returncode or not output:
            raise ServiceError("The service request failed.")
        meta, data = output.split(b"\n", 1)
        status, response_headers = json.loads(meta)
        if 300 <= status < 400:
            raise ServiceError("The service tried to redirect the request.")
        if not 200 <= status < 300:
            raise HttpError(status)
        if endpoint.keyed and _contains_key(output, key):
            raise ServiceError("The service returned a credential.")
        return status, response_headers, data


def _contains_key(output, key):
    # Check the wire text and JSON escapes before the caller can save any fields.
    if key.encode() in output:
        return True
    text = output.decode("utf-8", errors="replace")
    for token in re.finditer(r'"(?:[^"\\]|\\.)*"', text):
        try:
            if key in json.loads(token.group()):
                return True
        except ValueError:
            continue
    return False


class _Connection(http.client.HTTPConnection):
    """Check all addresses. Connect to one of these addresses without a second DNS query."""

    def __init__(self, endpoint, timeout):
        parts = urlsplit(endpoint.url)
        self.local = endpoint.local
        self.tls = parts.scheme == "https"
        self.default_port = 443 if self.tls else 80
        super().__init__(parts.hostname, parts.port or self.default_port, timeout=timeout)

    def connect(self):
        if self.local:
            address = self.host
        else:
            answers = socket.getaddrinfo(self.host, self.port, type=socket.SOCK_STREAM)
            addresses = [ipaddress.ip_address(a[4][0]) for a in answers]
            if not addresses or any(not a.is_global or a.is_multicast for a in addresses):
                raise ServiceError("The host does not have a public address.")
            address = str(addresses[0])
        self.sock = socket.create_connection((address, self.port), self.timeout)
        if self.tls:
            self.sock = ssl.create_default_context().wrap_socket(self.sock, server_hostname=self.host)


def _read_events(response, limit):
    # An MCP server can keep the stream open after the reply.
    data = bytearray()
    event = []
    while len(data) <= limit:
        line = response.readline(limit + 1 - len(data))
        if not line:
            break
        data.extend(line)
        if line.startswith(b"data:"):
            event.append(line[5:].strip())
        elif not line.strip() and event:
            message = json.loads(b"\n".join(event))
            if not isinstance(message, dict) or "id" in message or "method" not in message:
                break
            event.clear()
    return bytes(data)


def _send(endpoint, headers, body, timeout):
    parts = urlsplit(endpoint.url)
    target = (parts.path or "/") + ("?" + parts.query if parts.query else "")
    connection = _Connection(endpoint, timeout)
    try:
        connection.request("POST" if body else "GET", target, body=body, headers=headers)
        response = connection.getresponse()
        # Never read a redirect target or copy an error page into a report.
        if not 200 <= response.status < 300:
            return response.status, {}, b""
        allowed = ("content-type", "mcp-session-id", "x-zenode-records", "x-zenode-spend-cents")
        reply = {k.lower(): v for k, v in response.getheaders() if k.lower() in allowed}
        limit = (64 if endpoint.protocol == "pdf" else 8) * 1024 * 1024
        if endpoint.protocol == "mcp" and reply.get("content-type", "").startswith("text/event-stream"):
            data = _read_events(response, limit)
        else:
            data = response.read(limit + 1)
        if len(data) > limit:
            raise ServiceError("The service reply is too large.")
        return response.status, reply, data
    finally:
        connection.close()


if __name__ == "__main__":
    config, headers, body, timeout = json.load(sys.stdin.buffer)
    status, reply, data = _send(Endpoint(**config), headers, body, timeout)
    sys.stdout.buffer.write(json.dumps([status, reply]).encode() + b"\n" + data)
