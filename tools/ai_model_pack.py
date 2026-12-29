# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline packs for a trusted local worker. Obtain both expected hashes independently.

This is an integrity check, not publisher authentication. Only supply reviewed,
public build outputs to create(). Use one private store per user, model and tier.
"""
import argparse
import gzip
import hashlib
import io
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tarfile
import tempfile
import zlib

LIMIT = 128 << 20
NOTICES = ["LICENSE.txt", "NOTICE.txt"]
PAYLOAD = {2: {"guidance.onnx", "features.json"}, 3: {"adapter_model.safetensors", "adapter_config.json"}}
KEYS = set("pack_id pack_version tier base_model_id base_model_sha256 runtime_targets license "
           "notice_files source_provenance evaluation_summary files verify_vectors".split())


def require(ok):
    if not ok:
        raise ValueError("Invalid model pack, parent or replay")


def digest(raw):
    return hashlib.sha256(raw).hexdigest()


def checked(value):
    require(isinstance(value, str) and re.fullmatch("[a-f0-9]{64}", value))
    return value


def encode(obj):
    return json.dumps(obj, sort_keys=True, separators=(",", ":"), allow_nan=False).encode()


def bounded(path):
    with path.open("rb") as stream:
        raw = stream.read(LIMIT + 1)
    require(len(raw) <= LIMIT)
    return raw


def hashes(files):
    return {name: dict(size=len(raw), sha256=digest(raw)) for name, raw in files.items()}


def validate(meta, files):
    require(type(meta) is dict and set(meta) == KEYS)
    tier = meta["tier"]
    require(type(tier) is int and tier in PAYLOAD and set(files) == PAYLOAD[tier] | set(NOTICES))
    require(meta["notice_files"] == NOTICES and all(files.values()))
    require(encode(meta["files"]) == encode(hashes(files)))
    checked(meta["base_model_sha256"])
    for key, pattern in [("pack_id", r"[a-z0-9][a-z0-9.-]{0,79}"),
                         ("pack_version", r"\d+\.\d+\.\d+"),
                         ("base_model_id", r"[A-Za-z0-9][A-Za-z0-9._/-]{0,159}")]:
        require(isinstance(meta[key], str) and re.fullmatch(pattern, meta[key], re.ASCII))
    require(".." not in meta["base_model_id"].split("/"))
    require(meta["license"] in ("Apache-2.0", "MIT", "BSD-3-Clause", "CC0-1.0", "0BSD"))
    for key in ("runtime_targets", "source_provenance"):
        values = meta[key]
        require(type(values) is list and values and all(type(v) is str and v.strip() for v in values))
    summary = meta["evaluation_summary"]
    require(type(summary) is dict and set(summary) == {"release_approved", "report"}
            and type(summary["release_approved"]) is bool and isinstance(summary["report"], str)
            and summary["report"].strip())
    vectors = meta["verify_vectors"]
    require(type(vectors) is dict and set(vectors) == {"inputs", "outputs"}
            and all(type(v) is list and v for v in vectors.values())
            and len(vectors["inputs"]) == len(vectors["outputs"]))
    for name, raw in files.items():
        if name in NOTICES:
            require(raw.decode().strip())
        if name.endswith(".json"):
            doc = json.loads(raw)
            require(type(doc) is dict and doc.get("scope", "shared") == "shared")
            if tier == 3:
                require(doc.get("peft_type") == "LORA" and doc.get("base_model_name_or_path")
                        == meta["base_model_id"])


def archive(meta, files):
    validate(meta, files)
    out = io.BytesIO()
    with tarfile.open(mode="w", fileobj=out, format=tarfile.USTAR_FORMAT) as tar:
        for name, raw in sorted({**files, "manifest.json": encode(meta)}.items()):
            item = tarfile.TarInfo(name)
            item.size = len(raw)
            tar.addfile(item, io.BytesIO(raw))
    require(out.tell() <= LIMIT)
    return out.getvalue()


def create(metadata, public):
    """Package a dedicated public directory. Never enumerate the installation or delta store."""
    require(set(metadata) == (KEYS - {"files"}) | {"public_sha256"})
    metadata = metadata.copy()
    approved = metadata.pop("public_sha256")
    files = {}
    public = Path(public).resolve(strict=True)
    parts = public.parts[2:] if sys.platform == "darwin" and public.parts[:2] == ("/", "private") else public.parts
    require("private" not in {part.casefold() for part in parts})
    for path in public.iterdir():
        require(path.is_file() and not path.is_symlink() and path.stat().st_nlink == 1
                and path.name in set(NOTICES).union(*PAYLOAD.values()) and path.stat().st_size <= LIMIT)
        files[path.name] = bounded(path)
    require(approved == {name: digest(raw) for name, raw in files.items()})
    raw = gzip.compress(archive(dict(metadata, files=hashes(files)), files), mtime=0)
    require(len(raw) <= LIMIT)
    return raw


def verify(raw, expected, base):
    """Return validated in-memory data only. Never extract paths or execute pack content."""
    require(len(raw) <= LIMIT and digest(raw) == checked(expected))
    stream = zlib.decompressobj(31)
    try:
        data = stream.decompress(raw, LIMIT + 1)
    except zlib.error as error:
        raise ValueError("Malformed gzip stream") from error
    require(stream.eof and not stream.unused_data and len(data) <= LIMIT)
    # Read only plain USTAR entries. Do not interpret PAX paths, sparse maps or links.
    files = {}
    offset = 0
    while data[offset:offset+1] not in (b"", b"\0"):
        try:
            item = tarfile.TarInfo.frombuf(data[offset:offset+512], "ascii", "strict")
        except tarfile.HeaderError as error:
            raise ValueError("Malformed pack header") from error
        require(item.type == tarfile.REGTYPE and item.name not in files and item.size > 0
                and item.name in {"manifest.json", *NOTICES}.union(*PAYLOAD.values()))
        files[item.name] = data[offset+512:offset+512+item.size]
        offset += 512 + (item.size + 511)//512*512
    require("manifest.json" in files)
    meta = json.loads(files.pop("manifest.json"))
    # Canonical bytes also reject duplicate JSON keys, hidden headers and trailing payloads.
    require(archive(meta, files) == data and meta["base_model_sha256"] == checked(base))
    return meta, files


def atomic(path, data):
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as file:
        temp = Path(file.name)
        file.write(data)
        file.flush()
        os.fsync(file.fileno())
    try:
        os.replace(temp, path)
    finally:
        temp.unlink(missing_ok=True)


class Store:
    """Single writer. Replay is supplied by the trusted offline host, never the archive."""

    def __init__(self, root, base):
        self.root = Path(root)
        self.root.mkdir(parents=True, exist_ok=True)
        self.base = checked(base)
        self.state = self.root / "active.json"

    def stage(self, raw, expected):
        verify(raw, expected, self.base)
        atomic(self.root / checked(expected), raw)

    def current(self):
        return json.loads(self.state.read_bytes()) if self.state.exists() else [None, None]

    def layers(self):
        active = self.current()[0]
        if active is None:
            return None
        shared = self.root / checked(active)
        meta, _ = verify(bounded(shared), active, self.base)
        delta = self.root / "private" / self.base / active / "delta.safetensors"
        return shared, delta if meta["tier"] == 3 and delta.is_file() else None

    def switch(self, expected, replay):
        active, previous = self.current()
        target = previous if expected is None else checked(expected)
        require(target != active)
        if target is not None:
            meta, files = verify(bounded(self.root / checked(target)), target, self.base)
            # Give the worker inputs only. It must compute the expected outputs itself.
            vectors = meta["verify_vectors"]
            actual = replay(files, vectors["inputs"])
            require(encode(actual) == encode(vectors["outputs"]))
        atomic(self.state, encode([target, active]))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    build = commands.add_parser("create")
    for field in ("metadata", "public", "output"):
        build.add_argument(field, type=Path)
    for name in ("verify", "stage", "activate", "rollback"):
        sub = commands.add_parser(name)
        sub.add_argument("base")
        if name != "rollback":
            sub.add_argument("expected")
        if name in ("verify", "stage"):
            sub.add_argument("pack", type=Path)
        if name != "verify":
            sub.add_argument("store", type=Path)
        if name in ("activate", "rollback"):
            sub.add_argument("worker", help="Trusted offline executable reading JSON stdin in a temporary directory")
    args = parser.parse_args(argv)
    if args.action == "create":
        raw = create(json.loads(bounded(args.metadata)), args.public)
        args.output.write_bytes(raw)
        print(digest(raw))
    elif args.action == "verify":
        print(encode(verify(bounded(args.pack), args.expected, args.base)[0]).decode())
    elif args.action == "stage":
        Store(args.store, args.base).stage(bounded(args.pack), args.expected)
    else:
        def replay(files, inputs):
            exe = Path(args.worker).resolve(strict=True)
            with tempfile.TemporaryDirectory() as tmp:
                for name, raw in files.items():
                    (Path(tmp) / name).write_bytes(raw)
                return json.loads(subprocess.check_output([str(exe)], input=encode(inputs), cwd=tmp))
        Store(args.store, args.base).switch(getattr(args, "expected", None), replay)


if __name__ == "__main__":
    main()
