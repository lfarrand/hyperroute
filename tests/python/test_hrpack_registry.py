# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Synthetic payloads only. All HTTP requests go to one loopback socket."""
import contextlib
import hashlib
from http.server import BaseHTTPRequestHandler, HTTPServer
import io
import json
import os
from pathlib import Path
import re
import sys
import tempfile
import threading
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import hrpack_registry as hr


class Ed25519(unittest.TestCase):
    def test_rfc8032_section_7_1(self):
        for seed, public, message, sig in [
            ("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
             "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
             "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
             "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"),
            ("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
             "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
             "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
             "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00"),
        ]:
            seed, public, message, sig = map(bytes.fromhex, (seed, public, message, sig))
            self.assertEqual(hr.public_key(seed), public)
            self.assertEqual(hr.sign(seed, message), sig)
            self.assertTrue(hr.verify(public, message, sig))
            self.assertFalse(hr.verify(public, message, sig[:-1] + bytes([sig[-1] ^ 1])))
            self.assertFalse(hr.verify(public, message + b"x", sig))
            self.assertFalse(hr.verify(public, message, sig[1:]))
            self.assertFalse(hr.verify(public, message, sig[:32] + hr.L.to_bytes(32, "little")))
            for bad in (1, hr.P-1, hr.P, 2**255+1):
                self.assertFalse(hr.verify(bad.to_bytes(32, "little"), message, sig))


class Registry(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.release = self.root / "release"
        self.usb = self.root / "usb"
        self.store = self.root / "store"
        self.payload = self.root / "payload"
        (self.payload / "nested").mkdir(parents=True)
        data = bytes(range(250))*40
        (self.payload / "a.txt").write_bytes(data[:17])
        (self.payload / "nested" / "fixture.bin").write_bytes(data[17:])
        self.seed = self.root / "seed"
        self.seed.write_text(bytes(range(32)).hex())
        self.trust = self.root / "trust.json"
        self.keys = self.cli("public-key", "--seed", self.seed)
        self.trust.write_bytes(hr.canonical(self.keys))
        self.meta = dict(pack_id="micro", version="1.0.0", tier="Micro", backend_formats=["ONNX"],
                         license="Apache-2.0", min_ram_gb=1, min_vram_gb=0,
                         release_approved=True, item634_qualified=True)
        self.archive = self.release / "micro.hrpack"
        self.index = self.release / "catalog.json"
        self.active = self.store / "installed" / "micro" / "1.0.0" / "pack.hrpack"
        self.state = self.store / "state.json"

    def test_verify_explains_missing_input_and_standalone_archive(self):
        self.read("verify", self.archive, error=f"Source does not exist: {self.archive}")
        self.release.mkdir()
        self.archive.write_bytes(b"standalone")
        self.read("verify", self.archive, error="Use inspect for a single .hrpack")

    def cli(self, *argv, error=None):
        stdout, stderr = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
            status = hr.main(list(map(str, argv)))
        if error:
            self.assertEqual(status, 1, stdout.getvalue()[:120])
            self.assertIn(error, stderr.getvalue())
        else:
            self.assertEqual(status, 0, stderr.getvalue())
            return json.loads(stdout.getvalue())

    def pack(self, *args, error=None):
        path = self.root / "metadata.json"
        path.write_bytes(hr.canonical(self.meta))
        return self.cli("pack", "--seed", self.seed, "--metadata", path, "--source", self.payload,
                        "--output", self.archive, "--chunk-size", 1000, *args, error=error)

    def catalog(self, seq=1, *args, error=None):
        return self.cli("build-catalog", "--seed", self.seed, "--source", self.release,
                        "--catalog-seq", seq, "--published-date", "2026-12-29", *args, error=error)

    def read(self, cmd, src, *args, error=None):
        return self.cli(cmd, "--trust", self.trust, "--source", src, *args, error=error)

    def install(self, *args, source=None, error=None):
        return self.read("install", source or self.release, "--store", self.store, *args, error=error)

    def test_deterministic_air_gap_multiple_packs_and_offline_install(self):
        with patch("socket.socket", side_effect=AssertionError("unexpected network")):
            manifest = self.pack()
            raw = self.archive.read_bytes()
            self.assertEqual(raw, hr.header(manifest) + bytes(range(250))*40)
            self.assertEqual(self.pack(), manifest)
            self.assertEqual(self.archive.read_bytes(), raw)
            inspected = self.read("inspect", self.archive)
            self.assertEqual(inspected["sha256"], hashlib.sha256(raw).hexdigest())
            self.meta.update(pack_id="pro-14b", tier="Pro", backend_formats=["GGUF", "MLX"])
            self.archive = self.release / "pro.hrpack"
            self.pack()
            cat = self.catalog()
            self.assertEqual(cat["packs"][0], inspected)
            self.assertEqual(self.catalog(), cat)
            for _ in range(2):
                self.assertEqual(self.read("mirror", self.release, "--dest", self.usb), cat)
            for file in self.release.iterdir():
                self.assertEqual((self.usb / file.name).read_bytes(), file.read_bytes())
            self.assertEqual(self.read("verify", self.usb), cat["packs"])
            self.assertEqual(self.read("verify", self.index, "--pack-id", "micro"), [inspected])
            self.install(error="select one")
            self.install("--pack-id", "micro", source=self.usb)
            self.assertEqual(self.install(source=self.usb / "micro.hrpack"), inspected)
            self.assertEqual(self.active.read_bytes(), raw)
            self.assertEqual(hr.read_json(self.state)["active"]["micro"]["version"], "1.0.0")

    def test_signature_manifest_catalog_and_archive_digest(self):
        m = self.pack()
        catalog = self.catalog()
        raw = self.archive.read_bytes()
        self.archive.write_bytes(raw.replace(b"Micro", b"Macro"))
        self.read("inspect", self.archive, error="signature")
        self.archive.write_bytes(raw + b"x")
        self.read("verify", self.release, error="trailing")
        self.archive.write_bytes(raw)
        self.index.write_bytes(hr.canonical(dict(catalog, signature="00"*64)))
        self.install(error="signature")
        self.assertFalse(self.state.exists())
        catalog.pop("signature")
        catalog["packs"][0]["sha256"] = "00"*32
        self.index.write_bytes(hr.canonical(hr.signed(catalog, bytes(range(32)))))
        self.install(error="differs from signed catalog")
        self.assertFalse(self.active.exists())
        self.trust.write_bytes(hr.canonical(dict(keys=[], revoked_ids=[])))
        self.read("inspect", self.archive, error="unknown signing key")
        self.trust.write_bytes(hr.canonical(dict(self.keys, revoked_ids=[m["key_id"]])))
        self.install(error="revoked signing key")

    def test_separate_catalog_signer_and_key_revocation(self):
        m = self.pack()
        self.seed.write_text("cd"*32)
        self.catalog(error="unknown signing key")
        keys = self.cli("public-key", "--seed", self.seed)
        keys["keys"].extend(self.keys["keys"])
        self.trust.write_bytes(hr.canonical(keys))
        self.catalog(1, "--trust", self.trust)
        self.install()
        self.catalog(2, "--trust", self.trust, "--revoke-key", m["key_id"],
                     error="revoked signing key")

    def test_approval_gates(self):
        allow = "--allow-experimental"
        for field in ("release_approved", "item634_qualified"):
            self.meta[field] = False
            self.pack(error=allow)
            self.pack(allow)
            self.catalog(1, error=allow)
            self.catalog(2 if field == "release_approved" else 3, allow)
            self.install(error=allow)
            self.read("mirror", self.release, "--dest", self.usb, error=allow)
            self.meta[field] = True
        self.install(allow)
        self.assertEqual(self.active.read_bytes(), self.archive.read_bytes())

    def test_paths_in_signed_metadata_and_catalog(self):
        self.pack()
        cat = self.catalog()
        for name in ("../escape", "/outside", "C:/device", "a\\b", "nul.txt", "A/../b", "a//b"):
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, "unsafe path"):
                hr.check_files([{"path": name, "size": 1}])
            self.meta["pack_id"] = name
            self.pack(error="unsafe path")
        cat.pop("signature")
        cat["packs"][0]["filename"] = "../micro.hrpack"
        self.index.write_bytes(hr.canonical(hr.signed(cat, bytes(range(32)))))
        self.install(error="unsafe path")
        self.assertFalse(self.store.exists())

    def test_links_refused(self):
        self.pack()
        self.catalog()
        try:
            (self.payload / "escape").symlink_to(self.seed)
        except OSError as exc:
            self.skipTest(str(exc))
        self.pack(error="symlink")
        self.store.mkdir()
        (self.store / "installed").symlink_to(self.payload, target_is_directory=True)
        self.install(error="symlink")
        self.assertFalse((self.payload / "micro").exists())

    def test_corruption_preserves_active_and_catalog_floor(self):
        self.pack()
        self.catalog()
        old_index = self.index.read_bytes()
        self.install()
        original = self.active.read_bytes()
        self.meta["version"] = "2.0.0"
        self.pack()
        self.catalog(2)
        good = self.archive.read_bytes()
        damaged = bytearray(good)
        damaged[-7000] ^= 1
        self.archive.write_bytes(damaged)
        self.install(error="bad chunk 3")
        self.read("mirror", self.release, "--dest", self.usb, error="bad chunk 3")
        self.assertFalse((self.usb / "catalog.json").exists())
        self.assertEqual(self.active.read_bytes(), original)
        self.assertEqual(hr.read_json(self.state)["active"]["micro"]["version"], "1.0.0")
        self.assertFalse((self.active.parent.parent / "2.0.0").exists())
        self.index.write_bytes(old_index)
        self.install(error="catalog rollback")
        self.archive.write_bytes(good)
        self.catalog(2)
        self.install()
        self.assertEqual(hr.read_json(self.state)["active"]["micro"]["version"], "2.0.0")
        self.assertEqual(self.active.read_bytes(), original)
        self.archive.write_bytes(original)
        self.catalog(3)
        self.install(error="version downgrade")
        self.catalog(4, "--revoke-pack", "micro")
        self.install(error="revoked pack")
        self.catalog(4)
        self.install(error="conflicting sequence")
        self.assertEqual(hr.read_json(self.state)["active"]["micro"]["version"], "2.0.0")

    def test_mirror_rejects_rollback_and_filename_reuse(self):
        self.pack()
        self.catalog(2)
        self.read("mirror", self.release, "--dest", self.usb)
        prior = (self.usb / "catalog.json").read_bytes()
        self.catalog(1)
        self.read("mirror", self.release, "--dest", self.usb, error="catalog rollback")
        self.meta["version"] = "2.0.0"
        self.pack()
        self.catalog(3)
        self.read("mirror", self.release, "--dest", self.usb, error="new filename")
        self.assertEqual(prior, (self.usb / "catalog.json").read_bytes())
        self.read("verify", self.usb)

    def test_withdraw_last_pack_on_air_gapped_mirror(self):
        self.pack()
        self.catalog()
        self.read("mirror", self.release, "--dest", self.usb)
        self.install(source=self.usb)
        self.archive.rename(self.root / "withdrawn.hrpack")
        self.catalog(2, "--revoke-pack", "micro")
        self.read("mirror", self.release, "--dest", self.usb)
        self.assertEqual((self.usb / "catalog.json").read_bytes(), self.index.read_bytes())
        self.assertEqual(self.read("verify", self.usb), [])
        self.install("--pack-id", "micro", source=self.usb, error="revoked pack")
        self.assertEqual(hr.read_json(self.state)["catalog_seq"], 2)
        self.install(source=self.usb / "micro.hrpack", error="pack not in catalog")

    def test_single_writer_and_atomic_activation_failure(self):
        self.pack()
        self.catalog()
        with hr.writer(self.store):
            with self.assertRaises(OSError), hr.writer(self.store):
                self.fail("two concurrent writers")
        self.install()
        original = self.active.read_bytes()
        self.meta["version"] = "2.0.0"
        self.pack()
        self.catalog(2)
        replace = os.replace

        def stop_activation(src, dst):
            if dst == self.state and hr.read_json(src)["active"]["micro"]["version"] == "2.0.0":
                raise OSError("simulated activation failure")
            replace(src, dst)

        with patch.object(os, "replace", side_effect=stop_activation):
            self.install(error="simulated activation failure")
        self.assertEqual(hr.read_json(self.state)["active"]["micro"]["version"], "1.0.0")
        self.assertEqual(self.active.read_bytes(), original)
        self.install()
        self.assertEqual(hr.read_json(self.state)["active"]["micro"]["version"], "2.0.0")
        self.archive.write_bytes(self.archive.read_bytes()[:-1])
        self.install(error="bad chunk 9")

    def test_short_final_chunk_and_packaging_boundaries(self):
        (self.payload / "z").write_bytes(b"last")
        m = self.pack()
        self.assertEqual(m["chunks"][-1], hr.digest(b"last"))
        self.catalog()
        self.install()
        self.assertEqual(self.active.read_bytes(), self.archive.read_bytes())
        self.meta["release_approved"] = 1
        self.pack(error="boolean approval")
        self.meta["release_approved"] = True
        self.meta["license"] = "NOASSERTION"
        self.pack(error="SPDX")
        self.meta["license"] = "MIT"
        try:
            os.link(self.seed, self.payload / "seed-copy")
        except OSError as exc:
            self.skipTest(str(exc))
        self.pack(error="hard-linked payload")

    def test_only_explicit_downloads_and_safe_redirects(self):
        with patch("socket.socket", side_effect=AssertionError("unexpected network")):
            self.read("verify", "http://127.0.0.1/", error="local only")
            redirect = hr.Redirects()
            req = hr.urllib.request.Request("https://127.0.0.1/a")
            with self.assertRaisesRegex(ValueError, "unsafe redirect"):
                redirect.redirect_request(req, None, 302, "", {}, "http://127.0.0.1/b")
            result = redirect.redirect_request(req, None, 302, "", {}, "https://127.0.0.1/b")
            self.assertEqual(result.full_url, "https://127.0.0.1/b")

    def serve(self):
        self.pack()
        self.catalog()
        archive = self.archive.read_bytes()
        catalog = self.index.read_bytes()

        class Ranges(BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_GET(self):
                if self.path == "/release/catalog.json":
                    self.send_response(200)
                    body = catalog
                else:
                    match = re.fullmatch(r"bytes=(\d+)-(\d+)", self.headers.get("Range", ""))
                    if self.path != "/release/micro.hrpack" or not match:
                        self.send_error(400)
                        return
                    start, end = map(int, match.groups())
                    self.server.starts.append(start)
                    body = archive[start:end+1]
                    self.send_response(206)
                    self.send_header("Content-Range", f"bytes {start}-{end}/{len(archive)}")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                if self.path.endswith(".hrpack"):
                    if start == self.server.disconnect:
                        self.close_connection = True
                        return
                    if start == self.server.corrupt and self.server.errors:
                        self.server.errors -= 1
                        body = bytes([body[0] ^ 1]) + body[1:]
                self.wfile.write(body)

        server = HTTPServer(("127.0.0.1", 0), Ranges)
        self.addCleanup(server.server_close)
        server.starts = []
        server.disconnect = server.corrupt = None
        server.errors = 0
        server.prefix = len(archive) - 10000
        server.url = f"http://127.0.0.1:{server.server_port}/release"
        worker = threading.Thread(target=server.serve_forever, args=(0.02,), daemon=True)
        worker.start()
        self.addCleanup(worker.join)
        self.addCleanup(server.shutdown)
        return server

    def test_http_resume_at_forty_percent_and_retry_corrupt_chunk(self):
        server = self.serve()
        server.disconnect = server.prefix + 4000
        self.install(source=server.url, error="incomplete range")
        self.assertFalse(self.active.exists())
        checkpoint, = self.store.glob("*.part.json")
        self.assertEqual(hr.read_json(checkpoint)["complete"], 4)
        server.disconnect = None
        server.corrupt = server.prefix + 6000
        server.errors = 1
        server.starts.clear()
        self.install(source=server.url)
        self.assertEqual(server.starts, [0] + [server.prefix + i*1000 for i in (4, 5, 6, 6, 7, 8, 9)])
        self.assertEqual(self.active.read_bytes(), self.archive.read_bytes())
        self.assertEqual(list(self.store.glob("*.part*")), [])
        self.read("mirror", server.url, "--dest", self.usb)
        self.read("verify", self.usb)

    def test_http_rechecks_partial_and_bounds_retries(self):
        server = self.serve()
        server.corrupt = server.prefix + 4000
        server.errors = 3
        self.install(source=server.url, error="bad chunk 4 after three attempts")
        self.assertEqual(server.starts.count(server.corrupt), 3)
        part, = self.store.glob("*.part")
        with part.open("r+b") as stream:
            stream.seek(server.prefix + 2050)
            stream.write(b"broken")
        server.starts.clear()
        self.install(source=server.url)
        self.assertEqual(server.starts[:2], [0, server.prefix + 2000])
        self.assertEqual(self.active.read_bytes(), self.archive.read_bytes())


if __name__ == "__main__":
    unittest.main()
