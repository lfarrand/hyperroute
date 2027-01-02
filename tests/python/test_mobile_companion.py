#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2027 Lee Farrand
"""Tests for Plan Item 1113: Mobile & Tablet Companion PWA Client + Server."""

from __future__ import annotations

import http.client
import json
import os
from pathlib import Path
import shutil
import ssl
import subprocess
import sys
import tempfile
import threading
import unittest
import urllib.parse

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
TOOLS = ROOT / "tools"
if str(TOOLS) not in sys.path:
    sys.path.insert(0, str(TOOLS))

import mobile_companion as mc  # noqa: E402

PCB_FIXTURE = ROOT / "tests" / "fixtures" / "cross_format" / "kicad" / "hr_crossfmt_4l.kicad_pcb"
SCH_FIXTURE = ROOT / "tests" / "fixtures" / "release_jobset" / "test.kicad_sch"

try:
    from playwright.sync_api import sync_playwright  # type: ignore
    HAS_PLAYWRIGHT = True
except ImportError:
    HAS_PLAYWRIGHT = False


def _init_git_repo(repo_dir: Path, pcb_src: Path, sch_src: Path) -> None:
    repo_dir.mkdir(parents=True, exist_ok=True)
    shutil.copy2(pcb_src, repo_dir / "board.kicad_pcb")
    shutil.copy2(sch_src, repo_dir / "sheet.kicad_sch")
    env = dict(os.environ)
    env.update({
        "GIT_AUTHOR_NAME": "Test",
        "GIT_AUTHOR_EMAIL": "test@example.com",
        "GIT_COMMITTER_NAME": "Test",
        "GIT_COMMITTER_EMAIL": "test@example.com",
    })
    subprocess.run(["git", "init", "-b", "main"], cwd=repo_dir, check=True, capture_output=True, env=env)
    subprocess.run(["git", "add", "."], cwd=repo_dir, check=True, capture_output=True, env=env)
    subprocess.run(["git", "commit", "-m", "initial"], cwd=repo_dir, check=True, capture_output=True, env=env)


class _ServerFixture:
    """Context manager running MobileCompanionServer on an ephemeral loopback port."""

    def __init__(self, workspace: Path, **kwargs) -> None:
        self.server = mc.MobileCompanionServer(workspace, port=0, **kwargs)
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)

    def __enter__(self) -> mc.MobileCompanionServer:
        self.thread.start()
        return self.server

    def __exit__(self, *exc) -> None:
        self.server.shutdown()
        self.server.server_close()
        self.thread.join(timeout=5)


class MobileCompanionAPITests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory(prefix="hr_mc_test_")
        self.base = Path(self._tmp.name)
        self.workspace = self.base / "ws"
        self.workspace.mkdir()
        self.clone_root = self.base / "allowed_repos"
        self.clone_root.mkdir()
        shutil.copy2(PCB_FIXTURE, self.workspace / "hr_crossfmt_4l.kicad_pcb")
        shutil.copy2(SCH_FIXTURE, self.workspace / "test.kicad_sch")

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def _req(
        self,
        server: mc.MobileCompanionServer,
        method: str,
        path: str,
        *,
        token: str | None = None,
        body: dict | None = None,
        extra_headers: dict[str, str] | None = None,
        ssl_context: ssl.SSLContext | None = None,
    ) -> tuple[int, dict | bytes, dict[str, str]]:
        host, port = server.server_address[:2]
        if server.tls_enabled:
            conn = http.client.HTTPSConnection(host, port, timeout=10, context=ssl_context)
        else:
            conn = http.client.HTTPConnection(host, port, timeout=10)
        headers = {"Host": f"{host}:{port}"}
        if token is not None:
            headers["Authorization"] = f"Bearer {token}"
        raw = None
        if body is not None:
            raw = json.dumps(body).encode("utf-8")
            headers["Content-Type"] = "application/json"
            headers["Content-Length"] = str(len(raw))
        elif method == "POST":
            raw = b"{}"
            headers["Content-Type"] = "application/json"
            headers["Content-Length"] = "2"
        if extra_headers:
            headers.update(extra_headers)
        try:
            conn.request(method, path, body=raw, headers=headers)
            resp = conn.getresponse()
            data = resp.read()
            resp_headers = {k.lower(): v for k, v in resp.getheaders()}
            if "application/json" in resp_headers.get("content-type", ""):
                return resp.status, json.loads(data.decode("utf-8")), resp_headers
            return resp.status, data, resp_headers
        finally:
            conn.close()

    def _pair(self, server: mc.MobileCompanionServer, ssl_context: ssl.SSLContext | None = None) -> str:
        status, data, _ = self._req(
            server, "POST", "/api/session", token=server.app.pairing_token, body={}, ssl_context=ssl_context
        )
        self.assertEqual(status, 200)
        self.assertFalse(data["edit_unlocked"])
        self.assertEqual(data["mode"], "view_only")
        return data["session_token"]

    def test_network_and_path_and_git_url_validation(self) -> None:
        self.assertEqual(mc.local_address("127.0.0.1"), "127.0.0.1")
        self.assertEqual(mc.local_address("192.168.1.42"), "192.168.1.42")
        self.assertEqual(mc.local_address("0.0.0.0", allow_lan_interface="10.0.0.8"), "10.0.0.8")
        for bad in ("0.0.0.0", "8.8.8.8", "1.1.1.1"):
            with self.assertRaises(ValueError):
                mc.local_address(bad)
        with self.assertRaises(ValueError):
            mc.local_address("192.168.1.5", allow_lan_interface="127.0.0.1")

        # Path traversal & symlink refusals
        for bad_path in ("", "../outside.kicad_pcb", "/etc/passwd", "a\\b.kicad_pcb", ".hidden/x.kicad_pcb", "x:y.kicad_pcb"):
            with self.assertRaises(mc.CompanionError):
                mc.safe_rel_path(self.workspace, bad_path)

        outside = self.base / "outside.kicad_pcb"
        outside.write_text("(kicad_pcb)", encoding="utf-8")
        link = self.workspace / "evil_link.kicad_pcb"
        link.symlink_to(outside)
        with self.assertRaises(mc.CompanionError) as ctx:
            mc.safe_rel_path(self.workspace, "evil_link.kicad_pcb")
        self.assertEqual(ctx.exception.status, 403)

        # Unsafe Git URLs refused
        unsafe_urls = [
            "",
            "-u/tmp/pwn",
            "ext::sh -c id",
            "fd::0",
            "javascript:alert(1)",
            "http://example.com/repo.git",
            "https://localhost/repo.git",
            "https://127.0.0.1/repo.git",
            "https://169.254.169.254/latest/meta-data",
            "https://192.168.1.1/repo.git",
            "https://example.com/a/../b.git",
            "file:///etc/passwd",
            "../escape",
            "ssh://example.com/repo.git",
        ]
        for u in unsafe_urls:
            with self.assertRaises(mc.CompanionError, msg=f"Should refuse {u}"):
                mc.validate_git_clone_url(u, [self.clone_root])

        # Valid HTTPS URL accepted
        norm, is_local = mc.validate_git_clone_url("https://github.com/example/board.git", [self.clone_root])
        self.assertEqual(norm, "https://github.com/example/board.git")
        self.assertFalse(is_local)

        # Valid local repo inside allowed root accepted; outside refused
        good_repo = self.clone_root / "sample_repo"
        _init_git_repo(good_repo, PCB_FIXTURE, SCH_FIXTURE)
        norm_local, is_local = mc.validate_git_clone_url(f"file://{good_repo}", [self.clone_root])
        self.assertTrue(is_local)
        self.assertEqual(Path(norm_local), good_repo.resolve())

        bad_repo = self.base / "disallowed_repo"
        _init_git_repo(bad_repo, PCB_FIXTURE, SCH_FIXTURE)
        with self.assertRaises(mc.CompanionError) as ctx2:
            mc.validate_git_clone_url(str(bad_repo), [self.clone_root])
        self.assertEqual(ctx2.exception.status, 403)

    def test_auth_origin_view_only_locks_and_clean_revocation(self) -> None:
        now = [1000.0]
        with _ServerFixture(self.workspace, pairing_token="pair-secret-1113", lock_lease_sec=60.0, clock=lambda: now[0]) as srv:
            # Static PWA assets are public and carry security headers
            for asset in ("/", "/manifest.webmanifest", "/sw.js", "/styles.css", "/app.js", "/icon.svg"):
                st, raw, hdrs = self._req(srv, "GET", asset)
                self.assertEqual(st, 200, asset)
                self.assertEqual(hdrs.get("x-content-type-options"), "nosniff")
                self.assertEqual(hdrs.get("x-frame-options"), "DENY")
                self.assertIn("default-src 'self'", hdrs.get("content-security-policy", ""))
                if asset == "/":
                    self.assertNotIn("hr_crossfmt_4l", raw.decode("utf-8"))

            # Health endpoint
            st, health, _ = self._req(srv, "GET", "/api/health")
            self.assertEqual(st, 200)
            self.assertTrue(health["ok"])
            self.assertFalse(health["tls"])

            # Strict Host / Origin / Sec-Fetch-Site validation
            st, _, _ = self._req(srv, "GET", "/api/health", extra_headers={"Host": "evil.example:8765"})
            self.assertEqual(st, 403)
            st, _, _ = self._req(srv, "GET", "/api/health", extra_headers={"Origin": "https://evil.example"})
            self.assertEqual(st, 403)
            st, _, _ = self._req(srv, "GET", "/api/health", extra_headers={"Sec-Fetch-Site": "cross-site"})
            self.assertEqual(st, 403)

            # Unauthenticated mutations & reads refused (401)
            for method, ep in (
                ("GET", "/api/workspace"),
                ("GET", "/api/doc?path=hr_crossfmt_4l.kicad_pcb"),
                ("POST", "/api/doc/edit"),
                ("POST", "/api/doc/undo"),
                ("POST", "/api/doc/redo"),
                ("POST", "/api/doc/save"),
                ("POST", "/api/projects/new"),
                ("POST", "/api/projects/clone"),
            ):
                st, _, _ = self._req(srv, method, ep)
                self.assertEqual(st, 401, f"{method} {ep} must require auth")

            # Wrong pairing token refused (401)
            st, _, _ = self._req(srv, "POST", "/api/session", token="wrong-token", body={})
            self.assertEqual(st, 401)

            # Pair Session A -> defaults to View Only
            tok_a = self._pair(srv)
            st, sess_info, _ = self._req(srv, "GET", "/api/session", token=tok_a)
            self.assertEqual(st, 200)
            self.assertFalse(sess_info["edit_unlocked"])

            # Authenticated View Only refuses ALL mutating endpoints with 403 view_only
            mutating_calls = [
                ("/api/doc/edit", {"path": "hr_crossfmt_4l.kicad_pcb", "op": {"action": "add_label", "text": "X", "x": 5, "y": -5}}),
                ("/api/doc/undo", {"path": "hr_crossfmt_4l.kicad_pcb"}),
                ("/api/doc/redo", {"path": "hr_crossfmt_4l.kicad_pcb"}),
                ("/api/doc/save", {"path": "hr_crossfmt_4l.kicad_pcb"}),
                ("/api/projects/new", {"name": "blocked_proj"}),
                ("/api/projects/clone", {"url": "https://github.com/example/board.git"}),
            ]
            for ep, payload in mutating_calls:
                st, data, _ = self._req(srv, "POST", ep, token=tok_a, body=payload)
                self.assertEqual(st, 403, f"View Only must refuse {ep}")
                self.assertEqual(data["code"], "view_only")

            # Unlock Session A and make an edit (acquires lock + pushes undo entry)
            st, data, _ = self._req(srv, "POST", "/api/session/mode", token=tok_a, body={"edit_unlocked": True})
            self.assertEqual(st, 200)
            self.assertTrue(data["edit_unlocked"])
            st, edited, _ = self._req(
                srv, "POST", "/api/doc/edit", token=tok_a,
                body={"path": "hr_crossfmt_4l.kicad_pcb", "op": {"action": "add_label", "text": "REV_A", "x": 8, "y": -3}},
            )
            self.assertEqual(st, 200)
            self.assertEqual(edited["undo_depth"], 1)
            self.assertEqual(len(srv.app.sessions.active_locks()), 1)

            # Session B unlocks editing, tries to edit same doc -> 409 lock_conflict
            tok_b = self._pair(srv)
            st, _, _ = self._req(srv, "POST", "/api/session/mode", token=tok_b, body={"edit_unlocked": True})
            self.assertEqual(st, 200)
            st, conflict, _ = self._req(
                srv, "POST", "/api/doc/edit", token=tok_b,
                body={"path": "hr_crossfmt_4l.kicad_pcb", "op": {"action": "add_label", "text": "REV_B", "x": 9, "y": -3}},
            )
            self.assertEqual(st, 409)
            self.assertEqual(conflict["code"], "lock_conflict")

            # Revoke Session A -> locks released AND undo stack cleared (zero dangling state!)
            st, rev, _ = self._req(srv, "POST", "/api/session/revoke", token=tok_a, body={})
            self.assertEqual(st, 200)
            self.assertTrue(rev["revoked"])
            self.assertEqual(rev["released_locks"], ["hr_crossfmt_4l.kicad_pcb"])
            self.assertEqual(rev["cleared_buffers"], 1)
            self.assertEqual(srv.app.sessions.active_locks(), [])

            # Revoked token immediately fails with 401
            st, _, _ = self._req(srv, "GET", "/api/session", token=tok_a)
            self.assertEqual(st, 401)

            # Session B can now acquire the lock and edit cleanly; switching back to View Only releases lock
            st, edited_b, _ = self._req(
                srv, "POST", "/api/doc/edit", token=tok_b,
                body={"path": "hr_crossfmt_4l.kicad_pcb", "op": {"action": "add_label", "text": "REV_B", "x": 9, "y": -3}},
            )
            self.assertEqual(st, 200)
            self.assertEqual(len(srv.app.sessions.active_locks()), 1)

            st, locked_b, _ = self._req(srv, "POST", "/api/session/mode", token=tok_b, body={"edit_unlocked": False})
            self.assertEqual(st, 200)
            self.assertFalse(locked_b["edit_unlocked"])
            self.assertEqual(srv.app.sessions.active_locks(), [])

            # Disconnect endpoint (sendBeacon style) also revokes cleanly
            st, disc, _ = self._req(srv, "POST", "/api/session/disconnect", body={"session_token": tok_b})
            self.assertEqual(st, 200)
            self.assertTrue(disc["revoked"])

            # Lease expiry automatic cleanup
            tok_c = self._pair(srv)
            self._req(srv, "POST", "/api/session/mode", token=tok_c, body={"edit_unlocked": True})
            self._req(
                srv, "POST", "/api/doc/edit", token=tok_c,
                body={"path": "hr_crossfmt_4l.kicad_pcb", "op": {"action": "add_label", "text": "LEASE", "x": 8, "y": -2}},
            )
            self.assertEqual(len(srv.app.sessions.active_locks()), 1)
            now[0] += 120.0  # past 60s lock lease
            self.assertEqual(srv.app.sessions.active_locks(), [])

    def test_optional_tls_transport(self) -> None:
        if not shutil.which("openssl"):
            # On runners without openssl CLI, verify TLS config validation directly.
            with self.assertRaises(FileNotFoundError):
                mc.ensure_tls_context(self.base / "missing.pem", self.base / "missing.key")
            return
        cert = self.base / "cert.pem"
        key = self.base / "key.pem"
        subprocess.run(
            [
                "openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
                "-keyout", str(key), "-out", str(cert), "-days", "1",
                "-subj", "/CN=127.0.0.1",
            ],
            check=True,
            capture_output=True,
        )
        client_ctx = ssl.create_default_context()
        client_ctx.check_hostname = False
        client_ctx.verify_mode = ssl.CERT_NONE
        with _ServerFixture(self.workspace, tls_cert=cert, tls_key=key) as srv:
            self.assertTrue(srv.tls_enabled)
            self.assertTrue(srv.base_url.startswith("https://"))
            st, health, _ = self._req(srv, "GET", "/api/health", ssl_context=client_ctx)
            self.assertEqual(st, 200)
            self.assertTrue(health["tls"])
            tok = self._pair(srv, ssl_context=client_ctx)
            st, ws, _ = self._req(srv, "GET", "/api/workspace", token=tok, ssl_context=client_ctx)
            self.assertEqual(st, 200)
            self.assertGreaterEqual(len(ws["designs"]), 2)

    def test_real_kicad_10_0_9_pcb_and_sch_roundtrip_undo_redo_save_and_drc_erc(self) -> None:
        kicad_cli = mc.discover_kicad_cli()
        if os.environ.get("HR_REQUIRE_KICAD") == "1":
            self.assertIsNotNone(kicad_cli, "Expected kicad-cli when HR_REQUIRE_KICAD=1")

        with _ServerFixture(self.workspace, kicad_cli=kicad_cli) as srv:
            tok = self._pair(srv)
            self._req(srv, "POST", "/api/session/mode", token=tok, body={"edit_unlocked": True})

            # 1) Create brand-new KiCad 10.0.9 project and verify 0 DRC & 0 ERC errors when kicad-cli is present
            st, created, _ = self._req(srv, "POST", "/api/projects/new", token=tok, body={"name": "touch_demo"})
            self.assertEqual(st, 201)
            pcb_rel = created["pcb"]
            sch_rel = created["schematic"]

            if kicad_cli:
                st, base_drc, _ = self._req(srv, "POST", "/api/drc", token=tok, body={"path": pcb_rel})
                self.assertEqual(st, 200)
                self.assertTrue(base_drc["complete"])
                self.assertEqual(base_drc["errors"], 0)

                st, base_erc, _ = self._req(srv, "POST", "/api/drc", token=tok, body={"path": sch_rel})
                self.assertEqual(st, 200)
                self.assertTrue(base_erc["complete"])
                self.assertEqual(base_erc["errors"], 0)

            # 2) Real PCB lossless edits: add_segment, add_via, add_label, add_part, move_footprint, delete_item
            orig_pcb = (self.workspace / pcb_rel).read_text(encoding="utf-8")
            orig_sha = mc.sha256_text(orig_pcb)

            # Add clean copper segment away from existing pads (no DRC violations)
            st, r1, _ = self._req(
                srv, "POST", "/api/doc/edit", token=tok,
                body={"path": pcb_rel, "op": {"action": "add_segment", "x1": 4, "y1": 4, "x2": 12, "y2": 4, "width": 0.25, "layer": "F.Cu", "net": "GND"}},
            )
            self.assertEqual(st, 200)
            self.assertEqual(len(r1["document"]["segments"]), 1)
            seg_id = r1["document"]["segments"][0]["id"]

            # Add via on GND
            st, r2, _ = self._req(
                srv, "POST", "/api/doc/edit", token=tok,
                body={"path": pcb_rel, "op": {"action": "add_via", "x": 12, "y": 4, "size": 0.6, "drill": 0.3, "net": "GND"}},
            )
            self.assertEqual(st, 200)
            self.assertEqual(len(r2["document"]["vias"]), 1)

            # Add silkscreen label well inside board
            st, r3, _ = self._req(
                srv, "POST", "/api/doc/edit", token=tok,
                body={"path": pcb_rel, "op": {"action": "add_label", "text": "MOBILE_V1", "x": 20, "y": 24, "layer": "F.SilkS"}},
            )
            self.assertEqual(st, 200)
            self.assertEqual(len(r3["document"]["labels"]), 1)

            # Place a new part away from R1
            st, r4, _ = self._req(
                srv, "POST", "/api/doc/edit", token=tok,
                body={"path": pcb_rel, "op": {"action": "add_part", "ref": "TP1", "value": "TestPoint", "x": 30, "y": 15}},
            )
            self.assertEqual(st, 200)
            self.assertEqual(len(r4["document"]["footprints"]), 2)

            # Move R1 cleanly
            st, r5, _ = self._req(
                srv, "POST", "/api/doc/edit", token=tok,
                body={"path": pcb_rel, "op": {"action": "move_footprint", "ref": "R1", "x": 18, "y": 15}},
            )
            self.assertEqual(st, 200)
            self.assertEqual(r5["undo_depth"], 5)

            # Undo all 5 edits -> exact byte-for-byte identity restored!
            for _ in range(5):
                st, ures, _ = self._req(srv, "POST", "/api/doc/undo", token=tok, body={"path": pcb_rel})
                self.assertEqual(st, 200)
            self.assertEqual(ures["working_sha256"], orig_sha)
            self.assertFalse(ures["dirty"])
            self.assertEqual(ures["redo_depth"], 5)

            # Redo all 5 edits -> save atomically -> verify live KiCad 10.0.9 DRC has 0 new errors!
            for _ in range(5):
                st, rres, _ = self._req(srv, "POST", "/api/doc/redo", token=tok, body={"path": pcb_rel})
                self.assertEqual(st, 200)
            self.assertEqual(rres["undo_depth"], 5)

            # Delete added segment cleanly
            st, rdel, _ = self._req(
                srv, "POST", "/api/doc/edit", token=tok,
                body={"path": pcb_rel, "op": {"action": "delete_item", "id": seg_id}},
            )
            self.assertEqual(st, 200)
            self.assertEqual(len(rdel["document"]["segments"]), 0)

            st, saved, _ = self._req(srv, "POST", "/api/doc/save", token=tok, body={"path": pcb_rel})
            self.assertEqual(st, 200)
            self.assertTrue(saved["saved"])
            self.assertFalse(saved["dirty"])

            if kicad_cli:
                st, post_drc, _ = self._req(srv, "POST", "/api/drc", token=tok, body={"path": pcb_rel})
                self.assertEqual(st, 200)
                self.assertTrue(post_drc["complete"])
                self.assertEqual(post_drc["errors"], 0, f"Unexpected DRC errors: {post_drc['findings']}")

            # Verify locked segment deletion is refused on hr_crossfmt_4l.kicad_pcb
            st, locked_del, _ = self._req(
                srv, "POST", "/api/doc/edit", token=tok,
                body={"path": "hr_crossfmt_4l.kicad_pcb", "op": {"action": "delete_item", "id": "40000000-0000-4000-8000-000000000001"}},
            )
            self.assertEqual(st, 409)
            self.assertEqual(locked_del["code"], "item_locked")

            # 3) Real Schematic lossless edits: add_part (C1 in parallel), move_symbol, add_wire connecting both pins, add_label on net, delete_item, undo/redo/save + KiCad 10.0.9 ERC
            orig_sch = (self.workspace / sch_rel).read_text(encoding="utf-8")
            orig_sch_sha = mc.sha256_text(orig_sch)

            st, s1, _ = self._req(
                srv, "POST", "/api/doc/edit", token=tok,
                body={"path": sch_rel, "op": {"action": "add_part", "ref": "C1", "value": "100nF", "lib_id": "Device:C", "x": 50.8, "y": 58.42}},
            )
            self.assertEqual(st, 200)
            self.assertEqual(len(s1["document"]["symbols"]), 3)

            st, s2, _ = self._req(
                srv, "POST", "/api/doc/edit", token=tok,
                body={"path": sch_rel, "op": {"action": "move_symbol", "ref": "C1", "x": 50.8, "y": 60.96}},
            )
            self.assertEqual(st, 200)

            # Wire C1 pins to the existing R1/R2 vertical rails (48.26 & 53.34)
            st, s3, _ = self._req(
                srv, "POST", "/api/doc/edit", token=tok,
                body={"path": sch_rel, "op": {"action": "add_wire", "x1": 48.26, "y1": 50.8, "x2": 48.26, "y2": 60.96}},
            )
            self.assertEqual(st, 200)
            st, s3b, _ = self._req(
                srv, "POST", "/api/doc/edit", token=tok,
                body={"path": sch_rel, "op": {"action": "add_wire", "x1": 53.34, "y1": 50.8, "x2": 53.34, "y2": 60.96}},
            )
            self.assertEqual(st, 200)
            self.assertEqual(len(s3b["document"]["wires"]), 4)

            # Net label right on the connected net at C1 pin 1 (48.26, 60.96)
            st, s4, _ = self._req(
                srv, "POST", "/api/doc/edit", token=tok,
                body={"path": sch_rel, "op": {"action": "add_label", "text": "SIG_TOUCH", "x": 48.26, "y": 60.96}},
            )
            self.assertEqual(st, 200)
            self.assertIn("SIG_TOUCH", [n["name"] for n in s4["document"]["nets"]])

            # Add & delete a temporary label to cover schematic delete_item
            st, s5, _ = self._req(
                srv, "POST", "/api/doc/edit", token=tok,
                body={"path": sch_rel, "op": {"action": "add_label", "text": "TMP_DEL", "x": 53.34, "y": 60.96}},
            )
            self.assertEqual(st, 200)
            tmp_lbl_id = [l["id"] for l in s5["document"]["labels"] if l["text"] == "TMP_DEL"][0]
            st, s6, _ = self._req(
                srv, "POST", "/api/doc/edit", token=tok,
                body={"path": sch_rel, "op": {"action": "delete_item", "id": tmp_lbl_id}},
            )
            self.assertEqual(st, 200)

            # Undo back to byte-identical schematic, then redo & save
            for _ in range(7):
                st, su, _ = self._req(srv, "POST", "/api/doc/undo", token=tok, body={"path": sch_rel})
                self.assertEqual(st, 200)
            self.assertEqual(su["working_sha256"], orig_sch_sha)
            for _ in range(7):
                st, _, _ = self._req(srv, "POST", "/api/doc/redo", token=tok, body={"path": sch_rel})
                self.assertEqual(st, 200)

            st, _, _ = self._req(srv, "POST", "/api/doc/save", token=tok, body={"path": sch_rel})
            self.assertEqual(st, 200)

            if kicad_cli:
                st, post_erc, _ = self._req(srv, "POST", "/api/drc", token=tok, body={"path": sch_rel})
                self.assertEqual(st, 200)
                self.assertTrue(post_erc["complete"])
                self.assertEqual(post_erc["errors"], 0, f"Unexpected ERC errors: {post_erc['findings']}")

    def test_drc_fail_closed_when_unavailable_or_capped(self) -> None:
        # Unavailable CLI -> fail-closed incomplete
        res = mc.run_kicad_check(self.workspace / "hr_crossfmt_4l.kicad_pcb", PCB_FIXTURE.read_text(), kicad_cli="/nonexistent/kicad-cli")
        # discover_kicad_cli falls back to system if explicit missing, so test with explicit fake script too
        fake_cli = self.base / "fake_kicad_cli.sh"
        fake_cli.write_text(
            "#!/bin/sh\n"
            "out=''\n"
            "while [ $# -gt 0 ]; do\n"
            "  if [ \"$1\" = '--output' ]; then out=\"$2\"; shift 2; else shift; fi\n"
            "done\n"
            "python3 -c 'import json,sys; json.dump({\"kicad_version\":\"10.0.9\",\"violations\":[],\"unconnected_items\":[{\"description\":\"u\"}]*499}, open(sys.argv[1],\"w\"))' \"$out\"\n",
            encoding="utf-8",
        )
        fake_cli.chmod(0o755)
        capped = mc.run_kicad_check(self.workspace / "hr_crossfmt_4l.kicad_pcb", PCB_FIXTURE.read_text(), kicad_cli=str(fake_cli))
        self.assertFalse(capped["complete"])
        self.assertEqual(capped["status"], "incomplete")
        self.assertEqual(capped["incomplete_reason"], "unconnected_cap_reached")
        self.assertEqual(capped["unconnected"], 499)

        # Simulate totally missing kicad-cli via monkeypatch
        orig_disc = mc.discover_kicad_cli
        mc.discover_kicad_cli = lambda explicit=None: None
        try:
            unavail = mc.run_kicad_check(self.workspace / "hr_crossfmt_4l.kicad_pcb", PCB_FIXTURE.read_text())
            self.assertFalse(unavail["available"])
            self.assertFalse(unavail["complete"])
            self.assertEqual(unavail["status"], "incomplete")
        finally:
            mc.discover_kicad_cli = orig_disc

    def test_git_clone_parts_ai_measure_and_item1109_3d_exploded_contract(self) -> None:
        repo = self.clone_root / "my_hw_repo"
        _init_git_repo(repo, PCB_FIXTURE, SCH_FIXTURE)

        with _ServerFixture(self.workspace, allowed_clone_roots=[self.clone_root]) as srv:
            tok = self._pair(srv)
            self._req(srv, "POST", "/api/session/mode", token=tok, body={"edit_unlocked": True})

            # Clone local Git repo & verify KiCad discovery
            st, cloned, _ = self._req(srv, "POST", "/api/projects/clone", token=tok, body={"url": str(repo)})
            self.assertEqual(st, 201)
            self.assertEqual(cloned["cloned_to"], "clones/my_hw_repo")
            self.assertEqual(cloned["source_kind"], "local")
            paths = [d["path"] for d in cloned["designs"]]
            self.assertIn("clones/my_hw_repo/board.kicad_pcb", paths)
            self.assertIn("clones/my_hw_repo/sheet.kicad_sch", paths)

            # My Parts catalog + search
            st, parts_all, _ = self._req(srv, "GET", "/api/parts", token=tok)
            self.assertEqual(st, 200)
            self.assertGreaterEqual(len(parts_all["parts"]), len(mc.BUILTIN_PARTS))
            st, parts_q, _ = self._req(srv, "GET", "/api/parts?q=0603", token=tok)
            self.assertEqual(st, 200)
            self.assertTrue(all("0603" in (p["name"] + p["package"] + p["footprint"]).lower() for p in parts_q["parts"]))

            # AI Agent query + Saved Conversations persistence
            st, ai1, _ = self._req(
                srv, "POST", "/api/ai/query", token=tok,
                body={"prompt": "Inspect the copper layers, nets, and DRC on this board", "path": "hr_crossfmt_4l.kicad_pcb"},
            )
            self.assertEqual(st, 200)
            self.assertIn("F.Cu", ai1["reply"])
            self.assertIn("SIG_A", ai1["reply"])
            conv_id = ai1["conversation"]["id"]

            st, ai2, _ = self._req(
                srv, "POST", "/api/ai/query", token=tok,
                body={"prompt": "How does the 3D exploded stackup work?", "path": "hr_crossfmt_4l.kicad_pcb", "conversation_id": conv_id},
            )
            self.assertEqual(st, 200)
            self.assertEqual(len(ai2["conversation"]["messages"]), 4)
            st, convs, _ = self._req(srv, "GET", "/api/conversations", token=tok)
            self.assertEqual(st, 200)
            self.assertEqual(len(convs["conversations"]), 1)

            # Exact ΔX / ΔY / dist measurement
            st, meas, _ = self._req(srv, "POST", "/api/doc/measure", token=tok, body={"x1": 2.0, "y1": 3.0, "x2": 5.0, "y2": 7.0})
            self.assertEqual(st, 200)
            self.assertEqual(meas["dx_mm"], 3.0)
            self.assertEqual(meas["dy_mm"], 4.0)
            self.assertEqual(meas["dist_mm"], 5.0)

            # Item 1109-compatible 3D & Exploded Layer Stackup payload at t=0.0 and t=1.0
            st, s0, _ = self._req(srv, "GET", "/api/doc/3d?path=hr_crossfmt_4l.kicad_pcb&explode_t=0.0", token=tok)
            self.assertEqual(st, 200)
            self.assertEqual(s0["schema"], "kr.exploded_turntable.v1")
            self.assertEqual(set(s0["camera_presets"].keys()), {"Top", "Bottom", "THT", "Perspective"})
            self.assertEqual([l["canonical_name"] for l in s0["layers"]], ["F.Cu", "In1.Cu", "In2.Cu", "B.Cu"])
            self.assertEqual(s0["layers"][0]["display_label"], "Front Copper")
            self.assertEqual(s0["layers"][0]["color"], [232, 82, 74, 240])
            self.assertEqual(s0["layers"][-1]["display_label"], "Back Copper")
            self.assertEqual(s0["layers"][-1]["color"], [66, 152, 245, 240])
            for lyr in s0["layers"]:
                self.assertAlmostEqual(lyr["z_mm"], lyr["assembled_z_mm"], places=4)

            st, s1, _ = self._req(srv, "GET", "/api/doc/3d?path=hr_crossfmt_4l.kicad_pcb&explode_t=1.0", token=tok)
            self.assertEqual(st, 200)
            zs = [l["z_mm"] for l in s1["layers"]]
            self.assertTrue(zs[0] > zs[1] > zs[2] > zs[3], f"Expected strict top-to-bottom Z ordering, got {zs}")
            self.assertGreater(zs[0] - zs[-1], s0["layers"][0]["z_mm"] - s0["layers"][-1]["z_mm"])
            # Spanning via barrels & THT pad barrels anchored strictly to layer Z planes
            self.assertTrue(any(v["is_thru_hole_pad"] for v in s1["via_barrels"]))
            self.assertTrue(any(not v["is_thru_hole_pad"] for v in s1["via_barrels"]))
            for vb in s1["via_barrels"]:
                self.assertAlmostEqual(vb["z_top_mm"], s1["layers"][vb["start_layer_idx"]]["z_mm"], places=4)
                self.assertAlmostEqual(vb["z_bot_mm"], s1["layers"][vb["end_layer_idx"]]["z_mm"], places=4)

            # Nets Filter on 3D payload
            st, s_net, _ = self._req(srv, "GET", "/api/doc/3d?path=hr_crossfmt_4l.kicad_pcb&explode_t=0.5&net=SIG_LOCKED", token=tok)
            self.assertEqual(st, 200)
            self.assertGreater(len(s_net["segments"]), 0)
            self.assertTrue(all(seg["net_name"] == "SIG_LOCKED" for seg in s_net["segments"]))

    def test_edge_cases_parsers_error_handlers_and_cli(self) -> None:
        # Exploded layer labels & Z-position edge cases (Item 1109 parity)
        self.assertEqual(mc.exploded_layer_display_label("In1.Cu", 1, 4, user_name="GND_PLANE"), "Ground")
        self.assertEqual(mc.exploded_layer_display_label("In2.Cu", 2, 4, user_name="VDD_3V3"), "Power")
        self.assertEqual(mc.exploded_layer_display_label("In1.Cu", 1, 4, user_name="SIG_FAST"), "SIG_FAST")
        self.assertEqual(mc.exploded_layer_display_label("In1.Cu", 1, 4, dominant_zone_net="GND"), "Ground")
        self.assertEqual(mc.exploded_layer_display_label("In2.Cu", 2, 4, dominant_zone_net="VCC_5V"), "Power")
        self.assertEqual(mc.exploded_layer_display_label("In1.Cu", 1, 4, raw_type="power"), "Ground")
        self.assertEqual(mc.exploded_layer_display_label("In2.Cu", 2, 4, raw_type="power"), "Power")
        self.assertEqual(mc.exploded_layer_color("In1.Cu", 1, 4, "Ground"), (64, 206, 134, 235))
        self.assertEqual(mc.exploded_layer_color("In2.Cu", 2, 4, "Power"), (240, 184, 56, 235))
        self.assertEqual(mc.exploded_layer_z_positions_mm(1, 1.6, 20.0, 20.0, 0.5), [0.8])
        # Duplicate assembled Z triggers monotonic fallback
        z_dup = mc.exploded_layer_z_positions_mm(3, 1.6, 20.0, 20.0, 0.0, assembled_z_mm=[0.8, 0.8, -0.8])
        self.assertTrue(z_dup[0] > z_dup[1] > z_dup[2])

        # Rich PCB parsing: gr_line, gr_poly, gr_circle, fp_text, zones, empty PCB fallback
        rich_pcb = (
            '(kicad_pcb (version 20241229) (generator "test")\n'
            '  (layers (0 "F.Cu" signal) (1 "In1.Cu" signal) (2 "In2.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))\n'
            '  (net 0 "") (net 1 "GND") (net 2 "PWR_5V")\n'
            '  (zone (net 1) (net_name "GND") (layer "In1.Cu"))\n'
            '  (zone (net 2) (net_name "PWR_5V") (layers "In2.Cu"))\n'
            '  (zone (net 0) (keepout (tracks not_allowed)) (layer "F.Cu"))\n'
            '  (gr_line (start 0 0) (end 10 0) (layer "Edge.Cuts"))\n'
            '  (gr_poly (pts (xy 0 0) (xy 10 0) (xy 10 10)) (layer "Edge.Cuts"))\n'
            '  (gr_circle (center 5 5) (end 8 5) (layer "Edge.Cuts"))\n'
            '  (footprint "Pkg:Old" (layer "F.Cu") (at 5 5 90)\n'
            '    (fp_text reference "U9" (at 0 0) (layer "F.SilkS"))\n'
            '    (fp_text value "OLD_IC" (at 0 1) (layer "F.Fab"))\n'
            '  )\n'
            ')\n'
        )
        parsed_rich = mc.parse_kicad_pcb(rich_pcb)
        self.assertEqual(parsed_rich["copper_layers"][1]["display_label"], "Ground")
        self.assertEqual(parsed_rich["copper_layers"][2]["display_label"], "Power")
        self.assertEqual(len(parsed_rich["outline"]), 3)
        self.assertEqual(parsed_rich["footprints"][0]["ref"], "U9")
        self.assertEqual(parsed_rich["footprints"][0]["value"], "OLD_IC")

        empty_pcb = mc.parse_kicad_pcb('(kicad_pcb (version 20241229))')
        self.assertEqual(len(empty_pcb["copper_layers"]), 2)
        self.assertEqual(empty_pcb["bounds_mm"]["width"], 40.0)

        # Rich schematic parsing: junctions + empty schematic fallback
        rich_sch = (
            '(kicad_sch (version 20250114) (uuid "11111111-1111-1111-1111-111111111111")\n'
            '  (junction (at 10 20) (diameter 0) (uuid "22222222-2222-2222-2222-222222222222"))\n'
            ')\n'
        )
        ps = mc.parse_kicad_sch(rich_sch)
        self.assertEqual(len(ps["junctions"]), 1)
        empty_sch = mc.parse_kicad_sch('(kicad_sch (version 20250114))')
        self.assertEqual(empty_sch["bounds_mm"]["width"], 120.0)

        # Invalid KiCad syntax + invalid edit operations
        with self.assertRaises(mc.CompanionError):
            mc.parse_kicad_pcb("(not_a_pcb)")
        for bad_op in (
            {"action": 123},
            {"action": "add_segment", "x1": 1, "y1": 1, "x2": 1, "y2": 1},
            {"action": "add_segment", "x1": 1, "y1": 1, "x2": 5, "y2": 1, "layer": "F.SilkS"},
            {"action": "add_label", "text": "", "x": 1, "y": 1},
            {"action": "move_footprint", "ref": "MISSING", "x": 1, "y": 1},
            {"action": "delete_item", "id": ""},
            {"action": "delete_item", "id": "missing-id"},
            {"action": "unknown_op"},
        ):
            with self.assertRaises(mc.CompanionError):
                mc.apply_pcb_edit(rich_pcb, bad_op)

        for bad_sch_op in (
            {"action": 123},
            {"action": "add_wire", "x1": 1, "y1": 1, "x2": 1, "y2": 1},
            {"action": "add_label", "text": "", "x": 1, "y": 1},
            {"action": "move_symbol", "ref": "MISSING", "x": 1, "y": 1},
            {"action": "delete_item", "id": ""},
            {"action": "delete_item", "id": "missing-id"},
            {"action": "unknown_op"},
        ):
            with self.assertRaises(mc.CompanionError):
                mc.apply_sch_edit(rich_sch, bad_sch_op)

        # Fail-closed kicad-cli error paths (missing output json & malformed json)
        bad_cli = self.base / "bad_cli.sh"
        bad_cli.write_text("#!/bin/sh\nexit 2\n", encoding="utf-8")
        bad_cli.chmod(0o755)
        r_miss = mc.run_kicad_check(self.workspace / "hr_crossfmt_4l.kicad_pcb", PCB_FIXTURE.read_text(), kicad_cli=str(bad_cli))
        self.assertFalse(r_miss["complete"])
        self.assertIn("missing_report", r_miss["incomplete_reason"])

        mal_cli = self.base / "mal_cli.sh"
        mal_cli.write_text(
            "#!/bin/sh\n"
            "while [ $# -gt 0 ]; do\n"
            "  if [ \"$1\" = '--output' ]; then printf '{broken' > \"$2\"; shift 2; else shift; fi\n"
            "done\n",
            encoding="utf-8",
        )
        mal_cli.chmod(0o755)
        r_mal = mc.run_kicad_check(self.workspace / "hr_crossfmt_4l.kicad_pcb", PCB_FIXTURE.read_text(), kicad_cli=str(mal_cli))
        self.assertFalse(r_mal["complete"])
        self.assertEqual(r_mal["incomplete_reason"], "malformed_report_json")

        # HTTP handler error branches & AI schematic/general prompts
        with self.assertRaises(ValueError):
            mc.MobileCompanionServer(self.workspace, port=0, tls_cert=self.base / "only_cert.pem")

        with _ServerFixture(self.workspace, allowed_clone_roots=[self.clone_root]) as srv:
            tok = self._pair(srv)
            self._req(srv, "POST", "/api/session/mode", token=tok, body={"edit_unlocked": True})

            # 404 endpoints & 3D on schematic refusal
            st, _, _ = self._req(srv, "GET", "/api/nonexistent", token=tok)
            self.assertEqual(st, 404)
            st, _, _ = self._req(srv, "POST", "/api/nonexistent", token=tok, body={})
            self.assertEqual(st, 404)
            st, err3d, _ = self._req(srv, "GET", "/api/doc/3d?path=test.kicad_sch", token=tok)
            self.assertEqual(st, 400)
            self.assertEqual(err3d["code"], "not_a_pcb")

            # Bad mode payload, empty undo/redo, duplicate project name, bad project name
            st, _, _ = self._req(srv, "POST", "/api/session/mode", token=tok, body={"edit_unlocked": "yes"})
            self.assertEqual(st, 400)
            st, _, _ = self._req(srv, "POST", "/api/doc/undo", token=tok, body={"path": "hr_crossfmt_4l.kicad_pcb"})
            self.assertEqual(st, 409)
            st, _, _ = self._req(srv, "POST", "/api/doc/redo", token=tok, body={"path": "hr_crossfmt_4l.kicad_pcb"})
            self.assertEqual(st, 409)
            st, _, _ = self._req(srv, "POST", "/api/projects/new", token=tok, body={"name": "../bad"})
            self.assertEqual(st, 400)
            st, _, _ = self._req(srv, "POST", "/api/projects/new", token=tok, body={"name": "dup_proj"})
            self.assertEqual(st, 201)
            st, _, _ = self._req(srv, "POST", "/api/projects/new", token=tok, body={"name": "dup_proj"})
            self.assertEqual(st, 409)

            # AI queries: workspace-only, schematic, and PCB general
            st, ai_ws, _ = self._req(srv, "POST", "/api/ai/query", token=tok, body={"prompt": "status"})
            self.assertEqual(st, 200)
            self.assertIn("HyperRoute Local AI Inspector", ai_ws["reply"])
            st, ai_sch, _ = self._req(srv, "POST", "/api/ai/query", token=tok, body={"prompt": "check", "path": "test.kicad_sch"})
            self.assertEqual(st, 200)
            self.assertIn("Schematic", ai_sch["reply"])
            st, ai_empty, _ = self._req(srv, "POST", "/api/ai/query", token=tok, body={"prompt": "   "})
            self.assertEqual(st, 400)

            # Raw HTTP malformed body checks (Transfer-Encoding, non-JSON, non-object JSON)
            host, port = srv.server_address[:2]
            for raw_body, extra_hdrs, expected in (
                (b"not-json", {}, 400),
                (b"[1,2,3]", {}, 400),
                (b"{}", {"Transfer-Encoding": "chunked"}, 400),
            ):
                conn = http.client.HTTPConnection(host, port, timeout=5)
                hdrs = {"Host": f"{host}:{port}", "Authorization": f"Bearer {tok}", "Content-Length": str(len(raw_body))}
                hdrs.update(extra_hdrs)
                conn.request("POST", "/api/doc/measure", body=raw_body, headers=hdrs)
                self.assertEqual(conn.getresponse().status, expected)
                conn.close()

        # CLI main() smoke test (serve_forever immediately raises KeyboardInterrupt)
        orig_serve = mc.MobileCompanionServer.serve_forever
        mc.MobileCompanionServer.serve_forever = lambda self: (_ for _ in ()).throw(KeyboardInterrupt())
        try:
            rc = mc.main([str(self.workspace), "--port", "0", "--token", "cli-test-tok"])
            self.assertEqual(rc, 0)
        finally:
            mc.MobileCompanionServer.serve_forever = orig_serve


class MobileCompanionBrowserTests(unittest.TestCase):
    """End-to-end headless Chromium mobile/tablet viewport tests (iPhone, iPad, Android)."""

    VIEWPORTS = (
        ("iphone_portrait", {"width": 390, "height": 844}, True),
        ("ipad_landscape", {"width": 1180, "height": 820}, True),
        ("android_portrait", {"width": 412, "height": 915}, True),
    )

    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory(prefix="hr_mc_pw_")
        self.base = Path(self._tmp.name)
        self.workspace = self.base / "ws"
        self.workspace.mkdir()
        self.clone_root = self.base / "repos"
        self.clone_root.mkdir()
        shutil.copy2(PCB_FIXTURE, self.workspace / "hr_crossfmt_4l.kicad_pcb")
        shutil.copy2(SCH_FIXTURE, self.workspace / "test.kicad_sch")
        _init_git_repo(self.clone_root / "cloned_demo", PCB_FIXTURE, SCH_FIXTURE)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def test_mobile_and_tablet_viewports_end_to_end(self) -> None:
        if not HAS_PLAYWRIGHT:
            if os.environ.get("HR_REQUIRE_PLAYWRIGHT") == "1":
                self.fail("Playwright required when HR_REQUIRE_PLAYWRIGHT=1")
            return
        with _ServerFixture(
            self.workspace,
            pairing_token="pw-mobile-token-1113",
            allowed_clone_roots=[self.clone_root],
            kicad_cli=mc.discover_kicad_cli(),
        ) as srv:
            with sync_playwright() as p:
                browser = p.chromium.launch(headless=True, channel="chromium")
                try:
                    for idx, (label, viewport, is_mobile) in enumerate(self.VIEWPORTS):
                        with self.subTest(viewport=label):
                            context = browser.new_context(
                                viewport=viewport,
                                has_touch=True,
                                is_mobile=is_mobile,
                                device_scale_factor=2,
                            )
                            page = context.new_page()
                            console_errors: list[str] = []
                            page_errors: list[str] = []
                            page.on("console", lambda m: console_errors.append(m.text) if m.type == "error" else None)
                            page.on("pageerror", lambda err: page_errors.append(str(err)))

                            # 1) Auto-pair via URL fragment; hash stripped; defaults to View Only
                            page.goto(srv.pairing_url, wait_until="networkidle")
                            page.wait_for_selector("#auth-overlay.hidden", state="attached", timeout=8000)
                            self.assertNotIn("token=", page.url)
                            self.assertEqual(page.locator("#btn-mode-toggle").inner_text().strip(), "View Only")

                            # 2) Home Workspace: AI Agent, My Parts, Saved Conversations, Recent Designs
                            page.fill("#ai-prompt", "Summarize the workspace and 3D stackup")
                            page.click("#ai-send")
                            page.wait_for_selector("#ai-messages .ai-msg.user", timeout=5000)
                            page.wait_for_selector("#saved-conversations .item-row:not(.empty-row)", timeout=5000)
                            self.assertGreaterEqual(page.locator("#ai-messages .ai-msg").count(), 2)

                            page.fill("#parts-search", "0603")
                            page.wait_for_timeout(150)
                            self.assertGreaterEqual(page.locator("#parts-list .part-tile").count(), 2)
                            page.locator("#parts-list .part-tile").first.click()

                            # 3) View Only mutation refusal in UI
                            page.fill("#new-project-name", f"denied_{idx}")
                            page.click("#btn-new-project")
                            page.locator("#toast-banner", has_text="View Only").wait_for(timeout=5000)

                            # Unlock editing -> Clone local repo & create new project
                            page.click("#btn-mode-toggle")
                            page.locator("#btn-mode-toggle", has_text="Edit Unlocked").wait_for(timeout=5000)

                            if idx == 0:
                                # Clone local repo on first viewport run
                                page.fill("#clone-url", str(self.clone_root / "cloned_demo"))
                                page.click("#btn-clone-repo")
                                page.locator("#workspace-designs", has_text="cloned_demo").wait_for(timeout=10000)

                            # 4) Open PCB in Touch Canvas: Bottom bar, Nets Filter, DRC badge, ΔX/ΔY/dist, Edit, Undo/Redo
                            page.locator("#workspace-designs .item-row", has_text="hr_crossfmt_4l.kicad_pcb").locator("button", has_text="Open").click()
                            page.wait_for_selector("#view-canvas.active", timeout=5000)
                            for tid in ("#tool-select", "#tool-wire", "#tool-part", "#tool-label", "#tool-more"):
                                self.assertTrue(page.locator(tid).is_visible(), f"{tid} visible on {label}")

                            # Nets Filter
                            page.select_option("#nets-filter", "SIG_A")
                            self.assertEqual(page.locator("#nets-filter").input_value(), "SIG_A")
                            page.select_option("#nets-filter", "")

                            # Live DRC badge + drawer
                            page.click("#drc-badge")
                            page.wait_for_selector("#drc-drawer:not(.hidden)", timeout=10000)
                            self.assertIn("DRC", page.locator("#drc-drawer-title").inner_text())
                            page.click("#btn-close-drc")

                            # Measure ΔX/ΔY/dist via More -> Measure + drag on canvas
                            page.click("#tool-more")
                            page.wait_for_selector("#more-sheet:not(.hidden)", timeout=3000)
                            page.click("#btn-toggle-measure")
                            box = page.locator("#cad-canvas").bounding_box()
                            self.assertIsNotNone(box)
                            page.mouse.move(box["x"] + box["width"] * 0.3, box["y"] + box["height"] * 0.4)
                            page.mouse.down()
                            page.mouse.move(box["x"] + box["width"] * 0.6, box["y"] + box["height"] * 0.6, steps=4)
                            page.mouse.up()
                            readout = page.locator("#measure-readout").inner_text()
                            self.assertIn("ΔX", readout)
                            self.assertIn("ΔY", readout)
                            self.assertIn("dist", readout)
                            self.assertNotIn("dist 0.00 mm", readout)
                            # Turn measure mode back off
                            page.click("#tool-more")
                            page.click("#btn-toggle-measure")

                            # Place a label via Label tool, then Undo and Redo
                            page.click("#tool-label")
                            page.fill("#label-input", f"TOUCH_{idx}")
                            page.mouse.click(box["x"] + box["width"] * 0.5, box["y"] + box["height"] * 0.5)
                            page.locator("#btn-undo", has_text="(1)").wait_for(timeout=5000)
                            page.click("#btn-undo")
                            page.locator("#btn-redo", has_text="(1)").wait_for(timeout=5000)
                            page.click("#btn-redo")
                            page.locator("#btn-undo", has_text="(1)").wait_for(timeout=5000)

                            # 5) 3D Viewer presets (Top / Bottom / THT / Perspective) & Exploded Layer Stackup
                            page.click("#tab-3d")
                            page.wait_for_selector("#view-3d.active", timeout=5000)
                            page.wait_for_selector("#layer-legend .layer-chip", timeout=5000)
                            legend_text = page.locator("#layer-legend").inner_text()
                            for layer_name in ("F.Cu", "In1.Cu", "In2.Cu", "B.Cu"):
                                self.assertIn(layer_name, legend_text)

                            for preset_id in ("#preset-top", "#preset-bottom", "#preset-tht", "#preset-perspective"):
                                page.click(preset_id)
                                page.wait_for_timeout(40)

                            # Exploded stackup slider & turntable animation toggle
                            page.locator("#explode-slider").fill("0.75")
                            page.locator("#explode-slider").dispatch_event("input")
                            self.assertEqual(page.locator("#explode-value").inner_text().strip(), "t = 0.75")

                            page.click("#btn-turntable-play")
                            self.assertEqual(page.locator("#btn-turntable-play").inner_text().strip(), "Pause Turntable")
                            page.wait_for_timeout(120)
                            page.click("#btn-turntable-play")
                            self.assertEqual(page.locator("#btn-turntable-play").inner_text().strip(), "Play Turntable")

                            # 6) Sign out -> revokes session & releases locks cleanly
                            page.click("#btn-disconnect")
                            page.wait_for_selector("#auth-overlay:not(.hidden)", timeout=5000)
                            self.assertEqual(srv.app.sessions.active_locks(), [])

                            self.assertEqual(console_errors, [], f"Console errors on {label}: {console_errors}")
                            self.assertEqual(page_errors, [], f"Page errors on {label}: {page_errors}")
                            context.close()
                finally:
                    browser.close()


if __name__ == "__main__":
    unittest.main()
