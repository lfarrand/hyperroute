# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check offline operation and the boundary of the service process."""

import contextlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import io
import json
import os
from pathlib import Path
import socket
import sys
import tempfile
import threading
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import service_isolation as svc
import part_data_fetch as parts


class OfflineServices(unittest.TestCase):
    def test_start_search_reload_and_disable(self):
        with (mock.patch.object(socket, "getaddrinfo") as dns,
              mock.patch.object(socket, "socket") as sockets,
              mock.patch.object(svc.subprocess, "Popen") as start,
              mock.patch.dict(os.environ, {"ZENODE_API_KEY": "unused"}),
              contextlib.redirect_stdout(io.StringIO()),
              tempfile.TemporaryDirectory() as folder):
            query = Path(folder) / "query.json"
            query.write_text('[{"mpn":"X1"}]', encoding="utf-8")
            path = Path(folder) / "cache.json"
            cache = parts.PartDataCache()
            cache.save_to_file(path)
            args = ["--queries", str(query), "--cache", str(path)]
            self.assertEqual(parts.main(["--terms-summary"]), 0)
            self.assertEqual(parts.main(args), 1)
            self.assertEqual(parts.main(args + ["--offline", "--service", "mcp", "--refresh"]), 1)
            cache.load_from_file(path)
            self.assertFalse(parts.resolve_parts([{"mpn": "X1"}], cache).resolved)
            service = svc.Service(svc.Endpoint("https://example.org", "mcp"))
            with self.assertRaisesRegex(svc.ServiceError, "off"):
                service.request({})
            service.disable()
            with self.assertRaisesRegex(svc.ServiceError, "off"):
                service.request({})
            for call in (dns, sockets, start):
                call.assert_not_called()

    def test_disk_cache_is_read_once(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "cache.json"
            key = {"mpn": "X1"}
            cache = parts.PartDataCache()
            provider = mock.Mock(calls_made=0)
            provider.lookup.return_value = None
            parts.resolve_parts([key], cache, pcbparts=provider)
            cache.save_to_file(path)
            other = parts.PartDataCache()
            other.load_from_file(path)
            path.unlink()
            for _ in range(2):
                self.assertEqual(parts.resolve_parts([key], other, pcbparts=provider).cache_hits, 1)
            provider.lookup.assert_called_once()

    def test_address_policy(self):
        for url in ("http://example.org", "https://person:pass@example.org",
                    "https://example.org/?token=a", "https://example.org/#x", "https://localhost",
                    "https://[", "https://example.org:65536", "https://example.org:0",
                    "https://a\\b", "https://a\nb", "http://127.0.0.1", "https://[::1]"):
            with self.subTest(url=url), self.assertRaises(svc.ServiceError):
                svc.Endpoint(url, "mcp")
        for kwargs in (dict(local=True), dict(model="x")):
            with self.assertRaises(svc.ServiceError):
                svc.Endpoint("https://example.org", "mcp", **kwargs)
        for protocol in ("other", "pdf"):
            with self.assertRaises(svc.ServiceError):
                svc.Endpoint("https://example.org", protocol, keyed=True)
        self.assertEqual(svc.Endpoint("http://[::1]:81", "mcp", local=True).origin, "http://[::1]:81")

    def test_no_start_on_refusal_locked_store_or_stale_consent(self):
        vault = mock.Mock()
        endpoint = svc.Endpoint("https://EXAMPLE.org:443/test", "zenode", "model-A", keyed=True)
        with mock.patch.object(svc.subprocess, "Popen") as start:
            denied = svc.Service(endpoint, consent=lambda preview: False, vault=vault)
            with self.assertRaisesRegex(svc.ServiceError, "approve"):
                denied.request({})
            vault.read.assert_not_called()
            vault.read.side_effect = RuntimeError("private text")
            service = svc.Service(endpoint, consent=lambda preview: True, vault=vault)
            with self.assertRaisesRegex(svc.ServiceError, "locked") as exc:
                service.request({})
            self.assertNotIn("private text", str(exc.exception))
            vault.read.assert_called_once_with("https://example.org")
            vault.read.side_effect = None
            vault.read.return_value = "example-key"
            changed = svc.Endpoint("https://other.example", "zenode", keyed=True)

            def change(preview):
                service.change_endpoint(changed)
                return True

            service = svc.Service(endpoint, consent=change, vault=vault)
            with self.assertRaisesRegex(svc.ServiceError, "cancelled"):
                service.request({})
            with self.assertRaisesRegex(svc.ServiceError, "off"):
                service.request({})
            start.assert_not_called()

    def test_credential_commands(self):
        backend = mock.Mock()
        with (mock.patch.object(svc.SystemVault, "_backend", return_value=backend),
              mock.patch.object(sys.stdin, "isatty", return_value=True),
              mock.patch.object(parts.getpass, "getpass", return_value="example-key"),
              mock.patch.object(svc.subprocess, "Popen") as start):
            args = ["--zenode-url", "https://example.org:123/a"]
            self.assertEqual(parts.main(args + ["--store-key", "zenode"]), 0)
            backend.set_password.assert_called_once_with("HyperRoute https://example.org:123", "API", "example-key")
            self.assertEqual(parts.main(args + ["--remove-key", "zenode"]), 0)
            backend.delete_password.assert_called_once_with("HyperRoute https://example.org:123", "API")
            start.assert_not_called()

    def test_invalid_config_and_no_terminal(self):
        with (mock.patch.object(sys.stdin, "isatty", return_value=False),
              contextlib.redirect_stderr(io.StringIO()) as err,
              mock.patch.object(svc.subprocess, "Popen") as start):
            self.assertEqual(parts.main(["--store-key", "zenode"]), 2)
            self.assertEqual(parts.main(["--service", "mcp", "--pcbparts-url", "http://example.org"]), 2)
            self.assertIn("HTTPS", err.getvalue())
            start.assert_not_called()
        with self.assertRaisesRegex(svc.ServiceError, "Invalid service key"):
            svc.Service(svc.Endpoint("https://example.org", "mcp")).set_key("bad\nkey")

    def test_cancel_during_key_lookup(self):
        endpoint = svc.Endpoint("https://example.org", "zenode", keyed=True)
        backend = mock.Mock()
        service = svc.Service(endpoint, consent=lambda preview: True)

        def read(origin, account):
            service.disable()
            return "private-test-key"

        backend.get_password.side_effect = read
        with (mock.patch.object(svc.SystemVault, "_backend", return_value=backend),
              mock.patch.object(svc.subprocess, "Popen") as start):
            with self.assertRaisesRegex(svc.ServiceError, "cancelled"):
                service.request({})
            start.assert_not_called()
            backend.get_password.assert_called_once_with("HyperRoute https://example.org", "API")

    def test_pdf_has_no_key_and_needs_its_own_consent(self):
        with (mock.patch.object(svc.subprocess, "Popen") as start,
              mock.patch.object(parts.PcbPartsClient, "datasheet_url", return_value="https://a.example/file"),
              mock.patch.object(parts, "confirm", return_value=False) as prompt,
              tempfile.TemporaryDirectory() as folder, contextlib.redirect_stderr(io.StringIO()),
              contextlib.redirect_stdout(io.StringIO())):
            path = Path(folder) / "query.json"
            path.write_text('[{"mpn":"X1"}]', encoding="utf-8")
            self.assertEqual(parts.main(["--service", "mcp", "--mcp-key", "--fetch-datasheets", folder,
                                         "--layout-cache", str(Path(folder) / "layouts.json"),
                                         "--queries", str(path)]), 1)
            preview = json.loads(prompt.call_args.args[0])
            self.assertEqual(preview["method"], "GET")
            self.assertEqual(preview["origin"], "https://a.example")
            self.assertNotIn("Authorization", preview["headers"])
            start.assert_not_called()

    def test_timeout_stops_child_and_failure_does_not_return_data(self):
        service = svc.Service(svc.Endpoint("https://example.org", "mcp"), consent=lambda preview: True)
        with mock.patch.object(svc.subprocess, "Popen") as start:
            child = start.return_value
            child.communicate.side_effect = svc.subprocess.TimeoutExpired("helper", 1)
            child.poll.return_value = None
            with self.assertRaisesRegex(svc.ServiceError, "timed out"):
                service.request({}, session="test-session")
            child.kill.assert_called_once()
            child.communicate.side_effect = None
            child.communicate.return_value = (b"private", None)
            child.returncode = 1
            with self.assertRaisesRegex(svc.ServiceError, "failed"):
                service.request({})

    def test_terminal_consent(self):
        for text, expected in (("yes\n", True), ("y\n", False), ("", False)):
            with (mock.patch.object(sys, "stdin", io.StringIO(text)),
                  contextlib.redirect_stderr(io.StringIO()) as err,
                  mock.patch.object(sys.stdin, "isatty", return_value=True),
                  mock.patch.object(err, "isatty", return_value=True)):
                self.assertIs(svc.confirm("fields"), expected)
                self.assertIn("fields", err.getvalue())
        with mock.patch.object(sys.stdin, "isatty", return_value=False):
            self.assertFalse(svc.confirm("fields"))


class Transport(unittest.TestCase):
    def test_read_one_mcp_reply(self):
        stream = b'data: {"method":"progress"}\n\ndata: {"id":1}\n\n'
        with mock.patch.object(svc, "_Connection") as connection:
            reply = connection.return_value.getresponse.return_value
            reply.status = 200
            reply.getheaders.return_value = [("Content-Type", "text/event-stream")]
            reply.readline.side_effect = io.BytesIO(stream + b"extra").readline
            endpoint = svc.Endpoint("https://a.example", "mcp")
            self.assertEqual(svc._send(endpoint, {}, "{}", 5)[2], stream)

    def test_local_ipv6_default_port_and_session(self):
        endpoint = svc.Endpoint("http://[::1]", "mcp", local=True)
        with mock.patch.object(socket, "create_connection") as connect:
            svc._Connection(endpoint, 5).connect()
            connect.assert_called_once_with(("::1", 80), 5)
        service = svc.Service(endpoint, consent=lambda preview: True)
        with self.assertRaisesRegex(svc.ServiceError, "session"):
            service.request({}, session="x\r\n y")

    def test_public_address_and_certificate(self):
        endpoint = svc.Endpoint("https://a.example:8443/path", "mcp")
        for address in ("127.0.0.1", "10.0.0.1", "::1", "169.254.169.254"):
            with (mock.patch.object(socket, "getaddrinfo", return_value=[(0, 0, 0, "", (address, 8443))]),
                  mock.patch.object(socket, "create_connection") as connect,
                  self.assertRaisesRegex(svc.ServiceError, "public")):
                svc._Connection(endpoint, 5).connect()
            connect.assert_not_called()
        with (mock.patch.object(socket, "getaddrinfo", return_value=[(0, 0, 0, "", ("93.184.216.34", 8443))]),
              mock.patch.object(socket, "create_connection") as connect,
              mock.patch.object(svc.ssl, "create_default_context") as context):
            svc._Connection(endpoint, 5).connect()
            connect.assert_called_once_with(("93.184.216.34", 8443), 5)
            self.assertEqual(context.return_value.minimum_version, svc.ssl.TLSVersion.TLSv1_2)
            context.return_value.wrap_socket.assert_called_once_with(connect.return_value, server_hostname="a.example")

    def test_pdf_and_error_response(self):
        endpoint = svc.Endpoint("https://a.example/path?id=1", "pdf")
        with mock.patch.object(svc, "_Connection") as connection:
            client = connection.return_value
            reply = client.getresponse.return_value
            reply.status = 302
            self.assertEqual(svc._send(endpoint, {}, None, 5), (302, {}, b""))
            client.request.assert_called_once_with("GET", "/path?id=1", body=None, headers={})
            reply.read.assert_not_called()
            reply.status = 200
            reply.getheaders.return_value = [("Content-Type", "application/pdf"), ("Cookie", "private")]
            reply.read.return_value = b"%PDF-"
            self.assertEqual(svc._send(endpoint, {}, None, 5), (200, {"content-type": "application/pdf"}, b"%PDF-"))
            self.assertEqual(client.close.call_count, 2)


class LiveHelper(unittest.TestCase):
    """Use two loopback ports. The second server must get no requests."""

    def setUp(self):
        self.arrived = threading.Event()
        self.release = threading.Event()
        self.received = []
        self.status = 200
        self.body = b"{}"
        test = self

        class Handler(BaseHTTPRequestHandler):
            def do_POST(self):
                body = self.rfile.read(int(self.headers["Content-Length"]))
                test.received.append((self.server.server_port, self.path, self.headers["Authorization"], json.loads(body)))
                test.arrived.set()
                if test.status == 0:
                    test.release.wait(5)
                    return
                self.send_response(test.status)
                self.send_header("Location", test.other.url)
                self.end_headers()
                self.wfile.write(test.body)

            def log_message(self, *_):
                return

        def start():
            server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
            self.addCleanup(server.server_close)
            self.addCleanup(server.shutdown)
            threading.Thread(target=server.serve_forever, args=(0.02,), daemon=True).start()
            return svc.Endpoint(f"http://127.0.0.1:{server.server_port}/path", "zenode", "model-A", True, True)

        self.first, self.other = start(), start()
        self.addCleanup(self.release.set)
        self.previews = []
        self.store = {}
        self.vault = mock.Mock()
        self.vault.read.side_effect = self.store.get
        self.vault.write.side_effect = self.store.__setitem__
        self.vault.remove.side_effect = self.store.pop
        self.service = svc.Service(self.first, consent=self.approve, vault=self.vault)
        self.service.set_key("private-test-key")

    def approve(self, preview):
        self.previews.append(json.loads(preview))
        return True

    def test_exact_fields_and_removal(self):
        fields = {"mpn": "X1"}
        with mock.patch.object(svc.subprocess, "Popen", wraps=svc.subprocess.Popen) as start:
            self.service.request(fields)
            self.assertNotIn("private-test-key", str(start.call_args))
        self.assertNotIn("private-test-key", str(self.previews))
        self.assertEqual(self.previews[0]["origin"], self.first.origin)
        self.assertEqual(self.previews[0]["fields"], {"mpn": "X1", "model": "model-A"})
        self.assertEqual(self.received, [(svc.urlsplit(self.first.url).port, "/path", "Bearer private-test-key",
                                          self.previews[0]["fields"])])
        other = svc.Service(self.other, consent=self.approve, vault=self.vault)
        with self.assertRaisesRegex(svc.ServiceError, "No valid key"):
            other.request(fields)
        self.service.remove_key()
        with self.assertRaisesRegex(svc.ServiceError, "No valid key"):
            self.service.request(fields)
        self.assertEqual(len(self.received), 1)

    def test_redirects_and_echo(self):
        for status in (300, 301, 302, 303, 307, 308, 399):
            self.status = status
            with self.assertRaisesRegex(svc.ServiceError, "redirect"):
                self.service.request({})
        self.assertEqual(len(self.previews), 7)
        self.assertEqual(len(self.received), 7)
        self.assertEqual({row[0] for row in self.received}, {svc.urlsplit(self.first.url).port})
        self.status = 200
        self.body = br'{"rating":"private-\u0074est-key"}'
        with self.assertRaisesRegex(svc.ServiceError, "credential"):
            self.service.request({})
        self.body = b'{"rating":"private-test-key"}'
        with self.assertRaisesRegex(svc.ServiceError, "credential"):
            self.service.request({})

    def test_stop_during_response(self):
        self.status = 0
        for action in ("disable", "change", "cancel", "remove"):
            self.arrived.clear()
            service = svc.Service(self.first, consent=self.approve, vault=self.vault)
            errors = []

            def request():
                try:
                    service.request({})
                except svc.ServiceError as exc:
                    errors.append(str(exc))

            worker = threading.Thread(target=request)
            worker.start()
            self.assertTrue(self.arrived.wait(5))
            if action == "disable":
                service.disable()
            elif action == "change":
                service.change_endpoint(self.other)
            elif action == "cancel":
                service.cancel()
            else:
                service.remove_key()
            worker.join(2)
            self.assertFalse(worker.is_alive())
            self.assertEqual(errors, ["Request cancelled."])
        self.assertEqual(len(self.received), 4)


if __name__ == "__main__":
    unittest.main()
