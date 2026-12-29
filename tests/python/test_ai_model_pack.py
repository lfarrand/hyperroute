# SPDX-License-Identifier: AGPL-3.0-or-later
import contextlib
import gzip
import io
from pathlib import Path
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import ai_model_pack as pack


class PackTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.public = self.root / "public"
        self.public.mkdir()
        self.base = pack.digest(b"frozen")
        self.store = pack.Store(self.root / "store", self.base)
        self.files = {"adapter_config.json": pack.encode(dict(peft_type="LORA",
                      base_model_name_or_path="frozen")), "adapter_model.safetensors": b"tensors",
                      "LICENSE.txt": b"license", "NOTICE.txt": b"credits"}
        self.meta = dict(pack_id="advisor", pack_version="1.0.0", tier=3, base_model_id="frozen",
                         base_model_sha256=self.base, runtime_targets=["CPU"], license="Apache-2.0",
                         notice_files=pack.NOTICES, source_provenance=["original"],
                         evaluation_summary=dict(release_approved=False, report="synthetic"),
                         verify_vectors=dict(inputs=[2], outputs=[4]))

    def create(self):
        for name, raw in self.files.items():
            (self.public/name).write_bytes(raw)
        self.meta["public_sha256"] = {k: pack.digest(v) for k, v in self.files.items()}
        return pack.create(self.meta, self.public)

    @staticmethod
    def replay(files, inputs):
        return [v*v for v in inputs]

    def test_inactive_replay_rollback_private_parents(self):
        raw = self.create()
        self.assertEqual(raw, self.create())
        first = pack.digest(raw)
        self.store.stage(raw, first)
        self.assertIsNone(self.store.layers())
        self.store.switch(first, self.replay)
        private = self.store.root/"private"/self.base/first/"delta.safetensors"
        private.parent.mkdir(parents=True)
        private.write_bytes(b"private")
        self.assertEqual(self.store.layers()[1], private)
        self.meta["pack_version"] = "1.1.0"
        new = self.create()
        self.assertNotIn(b"private", gzip.decompress(new))
        second = pack.digest(new)
        self.store.stage(new, second)
        with self.assertRaises(ValueError):
            self.store.switch(second, lambda *_: [5])
        with patch.object(pack.os, "replace", side_effect=OSError), self.assertRaises(OSError):
            self.store.switch(second, self.replay)
        self.assertEqual(self.store.current(), [first, None])
        self.store.switch(second, self.replay)
        self.assertIsNone(self.store.layers()[1])
        (self.store.root/first).write_bytes(b"changed")
        with self.assertRaises(ValueError):
            self.store.switch(None, self.replay)
        self.assertEqual(self.store.current(), [second, first])
        self.store.stage(raw, first)
        self.store.switch(None, self.replay)
        self.assertEqual(self.store.layers()[1].read_bytes(), b"private")

    def test_only_reviewed_shared_payload(self):
        self.create()
        (self.public/"adapter_model.safetensors").write_bytes(b"substitution")
        with self.assertRaises(ValueError):
            pack.create(self.meta, self.public)
        self.files["adapter_config.json"] = pack.encode(dict(
            scope="private", peft_type="LORA", base_model_name_or_path="frozen"))
        with self.assertRaises(ValueError):
            self.create()
        (self.root/"private").mkdir()
        with self.assertRaises(ValueError):
            pack.create(self.meta, self.root/"private")
        self.files["run.exe"] = b"unexpected"
        with self.assertRaises(ValueError):
            self.create()

    def test_strict_schema(self):
        raw = self.create()
        for key, bad in dict(tier=True, pack_version="v1", pack_id="../", base_model_sha256="xyz",
                             license="unknown", source_provenance=[], notice_files=[], verify_vectors={},
                             evaluation_summary={"report": True}, extra=1).items():
            with self.subTest(key=key), self.assertRaises(ValueError):
                pack.create(dict(self.meta, **{key: bad}), self.public)
        with self.assertRaises(ValueError):
            pack.verify(raw, pack.digest(raw), "0"*64)
        with self.assertRaises(ValueError):
            self.store.stage(raw[:-1], pack.digest(raw))
        with self.assertRaises(ValueError):
            self.store.switch("../", self.replay)

    def test_rehashed_malformed_archives(self):
        raw = self.create()
        data = gzip.decompress(raw)
        for bad in [b"invalid gzip", raw+raw, gzip.compress(data+b"hidden"),
                    gzip.compress(data.replace(b"tensors\0", b"changed\0", 1)),
                    gzip.compress(data.replace(b"license\0", b"changed\0"))]:
            with self.assertRaises(ValueError):
                pack.verify(bad, pack.digest(bad), self.base)
        for name, kind in [("../x", b"0"), ("C:/x", b"0"), ("run.cmd", b"0"),
                           ("NOTICE.txt", tarfile.SYMTYPE), ("NOTICE.txt", b"0")]:
            item = tarfile.TarInfo(name)
            item.type, item.size = kind, 1
            bad = gzip.compress(item.tobuf()+b"x".ljust(512, b"\0")+data)
            with self.subTest(name=name), self.assertRaises(ValueError):
                pack.verify(bad, pack.digest(bad), self.base)

    def test_cli_tier_two(self):
        self.files.pop("adapter_config.json")
        self.files.pop("adapter_model.safetensors")
        self.files.update({"guidance.onnx": b"graph", "features.json": b'{"scope":"shared"}'})
        self.meta["tier"] = 2
        expected = pack.digest(self.create())
        spec, output = self.root/"spec", self.root/"output"
        spec.write_bytes(pack.encode(self.meta))
        with contextlib.redirect_stdout(io.StringIO()) as stdout:
            pack.main(["create", str(spec), str(self.public), str(output)])
            pack.main(["verify", self.base, expected, str(output)])
        self.assertEqual(stdout.getvalue().splitlines()[0], expected)
        store = str(self.store.root)
        pack.main(["stage", self.base, expected, str(output), store])
        with patch.object(pack.subprocess, "check_output", return_value=b"[4]") as worker:
            pack.main(["activate", self.base, expected, store, sys.executable])
            self.assertEqual(worker.call_args.kwargs["input"], b"[2]")
        self.assertEqual(self.store.layers(), (self.store.root/expected, None))
        pack.main(["rollback", self.base, store, sys.executable])
        self.assertIsNone(self.store.layers())


if __name__ == "__main__":
    unittest.main()
