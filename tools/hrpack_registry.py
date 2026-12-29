#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Publish and install signed HyperRoute model packs (item 759).

Keep the signing seed (32 bytes in hex) outside the payload and the release.
Run the variable-time Python signer on an isolated, trusted machine. Distribute
the public-key output independently. A trust file holds {"keys": [public hex,
...], "revoked_ids": [SHA-256 of raw public key, ...]}. Never trust a key
supplied by the download. Use a private store per release feed and one writer per mirror.
Give changed archives new filenames. Publish one version per pack id.

  public-key --seed secret.hex > trust.json
  pack --seed secret.hex --metadata meta.json --source payload --output release/micro-1.0.0.hrpack
  build-catalog --seed secret.hex --source release --catalog-seq 1 --published-date 2026-12-29
  mirror --trust trust.json --source release --dest usb
  inspect --trust trust.json --source usb/micro-1.0.0.hrpack
  verify --trust trust.json --source usb
  install --trust trust.json --source usb --pack-id micro --store models

Metadata example (the publisher attests to qualification and redistribution rights):
  {"pack_id":"micro","version":"1.0.0","tier":"Micro","backend_formats":["ONNX"],
   "license":"Apache-2.0","min_ram_gb":1,"min_vram_gb":0,"release_approved":true,
   "item634_qualified":true}

Install requires catalog.json beside the archive. Only install and mirror accept
explicit HTTP(S) directory URLs. The server must support byte ranges. state.json
records the highest authenticated catalog and active versions. Each installed
archive is installed/<pack_id>/<version>/pack.hrpack. No extraction or execution.
"""
import argparse
import contextlib
import datetime
import hashlib
import http.client
import json
import os
from pathlib import Path
import re
import stat
import sys
import tempfile
import urllib.parse
import urllib.request


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(data):
    return hashlib.sha256(data).hexdigest()


# RFC 8032 sections 5.1 and 7.1. Extended Edwards coordinates (X,Y,Z,T)
# represent (X/Z,Y/Z), with XY = ZT. Python integers are not constant-time.
P = 2**255 - 19
L = 2**252 + 27742317777372353535851937790883648493
D = -121665 * pow(121666, P - 2, P) % P
IDENTITY = (0, 1, 1, 0)


def _add(a, b):
    x, y, z, t = a
    u, v, w, s = b
    m = (y - x) * (v - u) % P
    n = (y + x) * (v + u) % P
    c = 2 * D * t * s % P
    d = 2 * z * w % P
    return ((n - m) * (d - c) % P, (d + c) * (n + m) % P,
            (d - c) * (d + c) % P, (n - m) * (n + m) % P)


def _mul(k, point):
    result = IDENTITY
    while k:
        if k & 1:
            result = _add(result, point)
        point = _add(point, point)
        k >>= 1
    return result


def _encode(point):
    x, y, z, _ = point
    inv = pow(z, P - 2, P)
    return (y * inv % P | ((x * inv % P & 1) << 255)).to_bytes(32, "little")


def _decode(data):
    encoded = int.from_bytes(data, "little")
    sign = encoded >> 255
    y = encoded & (2**255 - 1)
    require(y < P, "invalid point")
    xx = (y*y - 1) * pow(D*y*y + 1, P - 2, P) % P
    x = pow(xx, (P + 3) // 8, P)
    if x*x % P != xx:
        x = x * pow(2, (P - 1) // 4, P) % P
    require(x*x % P == xx and (x or not sign), "invalid point")
    if x & 1 != sign:
        x = P - x
    return x, y, 1, x*y % P


BASE = _decode(bytes.fromhex("58" + "66"*31))


def _secret(seed):
    require(len(seed) == 32, "expected 32-byte Ed25519 seed")
    h = hashlib.sha512(seed).digest()
    scalar = (int.from_bytes(h[:32], "little") & (2**254 - 8)) | 2**254
    return scalar, h[32:]


def _hash_scalar(data):
    return int.from_bytes(hashlib.sha512(data).digest(), "little") % L


def public_key(seed):
    return _encode(_mul(_secret(seed)[0], BASE))


def sign(seed, message):
    scalar, prefix = _secret(seed)
    nonce = _hash_scalar(prefix + message)
    r = _encode(_mul(nonce, BASE))
    challenge = _hash_scalar(r + public_key(seed) + message)
    return r + ((nonce + challenge * scalar) % L).to_bytes(32, "little")


def verify(public, message, signature):
    """Strict RFC 8032 equation. Re-encoding also checks R is canonical."""
    if len(public) != 32 or len(signature) != 64:
        return False
    try:
        a = _decode(public)
    except ValueError:
        return False
    s = int.from_bytes(signature[32:], "little")
    identity = _encode(IDENTITY)
    if s >= L or public == identity or _encode(_mul(L, a)) != identity:
        return False
    h = _hash_scalar(signature[:32] + public + message)
    return _encode(_add(_mul(s, BASE), _mul((-h) % L, a))) == signature[:32]


MAGIC = b"HRPK0001"
MANIFEST_LIMIT = 16 << 20
CATALOG_LIMIT = 64 << 20
CHUNK_LIMIT = 16 << 20
META = set("pack_id version tier backend_formats license min_ram_gb min_vram_gb "
           "release_approved item634_qualified".split())


def canonical(obj):
    return json.dumps(obj, sort_keys=True, separators=(",", ":"), allow_nan=False).encode()


def bounded(stream, limit):
    raw = stream.read(limit + 1)
    require(len(raw) <= limit, "metadata too large")
    return raw


def read_json(path):
    with path.open("rb") as stream:
        return json.loads(bounded(stream, CATALOG_LIMIT))


def unhex(value, size=32):
    require(isinstance(value, str) and re.fullmatch("[0-9a-f]{%d}" % (size*2), value),
            "invalid hex value")
    return bytes.fromhex(value)


def keyring(trust):
    require(set(trust) == {"keys", "revoked_ids"} and isinstance(trust["keys"], list),
            "invalid trust file")
    keys = [unhex(k) for k in trust["keys"]]
    return {digest(k): k for k in keys}, revoked(trust["revoked_ids"])


def revoked(ids):
    require(isinstance(ids, list), "invalid revocation list")
    for key in ids:
        unhex(key)
    return set(ids)


def signed(fields, seed):
    obj = dict(fields, key_id=digest(public_key(seed)))
    return dict(obj, signature=sign(seed, canonical(obj)).hex())


def authenticate(obj, ring, denied=()):
    keys, blocked = ring
    key = obj["key_id"]
    require(key in keys, "unknown signing key")
    require(key not in blocked and key not in denied, "revoked signing key")
    body = dict(obj)
    signature = unhex(body.pop("signature"), 64)
    require(verify(keys[key], canonical(body), signature), "invalid Ed25519 signature")


def component(name):
    # Portable file names exclude alternate streams, devices and trailing dots.
    require(isinstance(name, str) and re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._+-]{0,159}", name)
            and not name.endswith(".") and ".." not in name
            and not re.fullmatch(r"(?i)con|prn|aux|nul|com\d|lpt\d", name.split(".")[0]),
            "unsafe path component")
    return name


def local(path):
    try:
        info = path.lstat()
    except FileNotFoundError:
        return path
    require(not stat.S_ISLNK(info.st_mode)
            and not getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT,
            "symlink or junction refused")
    require(stat.S_ISDIR(info.st_mode) or stat.S_ISREG(info.st_mode), "not a regular file or directory")
    return path


def version(text):
    require(isinstance(text, str) and re.fullmatch(r"(?:0|[1-9][0-9]{0,8})(?:\.(?:0|[1-9][0-9]{0,8})){2}", text),
            "expected numeric major.minor.patch version")
    return tuple(map(int, text.split(".")))


def check_meta(meta):
    require(set(meta) == META, "invalid metadata fields")
    component(meta["pack_id"])
    require(meta["pack_id"].islower() or meta["pack_id"].isdigit(), "use lowercase pack ids")
    version(meta["version"])
    component(meta["tier"])
    formats = meta["backend_formats"]
    require(isinstance(formats, list) and formats and all(component(f) for f in formats),
            "missing backend formats")
    require(isinstance(meta["license"], str) and re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9.+-]*", meta["license"])
            and meta["license"] not in ("NONE", "NOASSERTION"), "expected SPDX license identifier")
    for field in ("min_ram_gb", "min_vram_gb"):
        require(type(meta[field]) is int and meta[field] >= 0, "invalid hardware requirement")
    for field in ("release_approved", "item634_qualified"):
        require(type(meta[field]) is bool, "expected boolean approval")


def policy(manifest, experimental):
    require(experimental or (manifest["release_approved"] and manifest["item634_qualified"]),
            "release not approved or qualified; requires --allow-experimental")


def check_files(files):
    require(isinstance(files, list) and files, "no payload files")
    names = set()
    total = 0
    for f in files:
        name = "/".join(component(p) for p in f["path"].split("/")).lower()
        require(name not in names, "duplicate path")
        names.add(name)
        require(type(f["size"]) is int and f["size"] >= 0, "invalid file size")
        total += f["size"]
    require(total, "empty payload")
    return total


def header(manifest):
    raw = canonical(manifest)
    require(len(raw) <= MANIFEST_LIMIT, "manifest too large")
    return MAGIC + len(raw).to_bytes(4, "big") + raw


def check_manifest(m, ring, denied=()):
    authenticate(m, ring, denied)
    fields = {"schema_version", "key_id", "signature", "revoked_ids", "chunk_size", "chunks", "files"}
    require(set(m) == META | fields and type(m["schema_version"]) is int and m["schema_version"] == 1,
            "unsupported manifest")
    check_meta({k: m[k] for k in META})
    require(m["key_id"] not in revoked(m["revoked_ids"]), "revoked signing key")
    size = check_files(m["files"])
    step = m["chunk_size"]
    require(type(step) is int and 0 < step <= CHUNK_LIMIT and isinstance(m["chunks"], list)
            and len(m["chunks"]) == (size + step - 1) // step, "invalid chunk table")
    for sha in m["chunks"]:
        unhex(sha)
    return size


@contextlib.contextmanager
def atomic(path):
    local(path)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as stream:
        temp = Path(stream.name)
        try:
            yield stream
            stream.close()
            os.replace(temp, path)
        finally:
            stream.close()
            temp.unlink(missing_ok=True)


def save(path, raw):
    with atomic(path) as stream:
        stream.write(raw)


def payload(root, files, step):
    buf = bytearray()
    for f in files:
        with local(root / f["path"]).open("rb") as stream:
            remaining = f["size"]
            while remaining:
                block = stream.read(min(remaining, step - len(buf)))
                require(block, "payload changed during packaging")
                remaining -= len(block)
                buf.extend(block)
                if len(buf) == step:
                    yield bytes(buf)
                    buf.clear()
            require(not stream.read(1), "payload grew during packaging")
    if buf:
        yield bytes(buf)


def inventory(root):
    # Walk explicitly so a read error cannot silently omit a payload subtree.
    pending = [root]
    files = []
    while pending:
        for path in pending.pop().iterdir():
            if local(path).is_dir():
                pending.append(path)
            else:
                info = path.stat()
                require(info.st_nlink == 1, "hard-linked payload refused")
                files.append(dict(path=path.relative_to(root).as_posix(), size=info.st_size))
    return sorted(files, key=lambda f: f["path"])


def pack(root, output, meta, seed, step, denied, experimental=False):
    check_meta(meta)
    policy(meta, experimental)
    require(type(step) is int and 0 < step <= CHUNK_LIMIT, "invalid chunk size")
    require(digest(public_key(seed)) not in revoked(denied), "revoked signing key")
    require(local(root).is_dir() and root.resolve() not in output.resolve().parents,
            "keep the output outside the payload")
    files = inventory(root)
    size = check_files(files)
    require((size + step - 1) // step <= MANIFEST_LIMIT // 67, "increase chunk size")
    hashes = [digest(b) for b in payload(root, files, step)]
    m = signed(dict(meta, schema_version=1, files=files, chunk_size=step, chunks=hashes,
                    revoked_ids=sorted(set(denied))), seed)
    output.parent.mkdir(parents=True, exist_ok=True)
    with atomic(output) as stream:
        stream.write(header(m))
        for i, block in enumerate(payload(root, files, step)):
            require(digest(block) == hashes[i], "payload changed during packaging")
            stream.write(block)
    return m


def chunks(m):
    left = sum(f["size"] for f in m["files"])
    for index, expected in enumerate(m["chunks"]):
        length = min(left, m["chunk_size"])
        yield index, length, expected
        left -= length


def inspect_pack(path, ring, denied=(), copy=None):
    """Hash the exact archive while checking its signed payload, one chunk at a time."""
    with local(path).open("rb") as stream:
        prefix = stream.read(12)
        n = int.from_bytes(prefix[8:], "big")
        require(prefix[:8] == MAGIC and 0 < n <= MANIFEST_LIMIT, "invalid HRPK0001 header")
        raw = stream.read(n)
        m = json.loads(raw)
        require(header(m) == prefix + raw, "noncanonical manifest")
        size = check_manifest(m, ring, denied)
        sha = hashlib.sha256(prefix + raw)
        if copy:
            copy.write(prefix + raw)
        for index, length, expected in chunks(m):
            block = stream.read(length)
            require(len(block) == length and digest(block) == expected, f"bad chunk {index}")
            sha.update(block)
            if copy:
                copy.write(block)
        require(not stream.read(1), "trailing pack data")
    return dict(m, filename=path.name, size_bytes=12+n+size, sha256=sha.hexdigest())


def manifest(entry):
    return {k: v for k, v in entry.items() if k not in ("filename", "sha256", "size_bytes")}


def check_catalog(raw, ring):
    catalog = json.loads(raw)
    require(raw == canonical(catalog) and type(catalog["schema_version"]) is int
            and catalog["schema_version"] == 1, "invalid catalog encoding")
    denied = revoked(catalog["revoked_ids"])
    authenticate(catalog, ring, denied)
    seq = catalog["catalog_seq"]
    require(type(seq) is int and seq >= 0, "invalid catalog sequence")
    date = catalog["published_date"]
    require(datetime.date.fromisoformat(date).isoformat() == date, "invalid publication date")
    require(isinstance(catalog["revoked_packs"], list) and isinstance(catalog["packs"], list),
            "invalid pack list")
    for name in catalog["revoked_packs"]:
        component(name)
    names, ids = set(), set()
    for entry in catalog["packs"]:
        name = component(entry["filename"]).lower()
        m = manifest(entry)
        size = check_manifest(m, ring, denied)
        require(name.endswith(".hrpack") and name not in names and m["pack_id"] not in ids,
                "invalid or duplicate catalog entry")
        names.add(name)
        ids.add(m["pack_id"])
        require(entry["size_bytes"] == len(header(m)) + size, "inconsistent archive size")
        unhex(entry["sha256"])
    return catalog


def build_catalog(root, seq, date, seed, ring, denied, removed, experimental):
    entries = []
    paths = (p for p in local(root).iterdir() if p.name.endswith(".hrpack"))
    for path in sorted(paths, key=lambda p: p.name):
        entry = inspect_pack(path, ring, denied)
        policy(entry, experimental)
        entries.append(entry)
    catalog = signed(dict(schema_version=1, catalog_seq=seq, published_date=date,
                          revoked_ids=sorted(set(denied)), revoked_packs=sorted(set(removed)),
                          packs=entries), seed)
    raw = canonical(catalog)
    require(len(raw) <= CATALOG_LIMIT, "catalog too large")
    check_catalog(raw, ring)
    save(root / "catalog.json", raw)
    return catalog


def select(catalog, pack_id, filename, experimental):
    removed = catalog["revoked_packs"]
    require(pack_id not in removed, "revoked pack")
    entries = [e for e in catalog["packs"] if (not pack_id or e["pack_id"] == pack_id)
               and (not filename or e["filename"] == filename)]
    require(entries or (pack_id is None and filename is None and
                        (removed or catalog["revoked_ids"])), "pack not in catalog")
    for entry in entries:
        require(entry["pack_id"] not in removed, "revoked pack")
        policy(entry, experimental)
    return entries


class Redirects(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        scheme = urllib.parse.urlsplit(newurl).scheme
        require(scheme == "https" or scheme == req.type == "http", "unsafe redirect")
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def request(url, headers):
    # Bypass ambient proxy configuration, including for loopback tests.
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}), Redirects)
    return opener.open(urllib.request.Request(url, headers=headers), timeout=30)


def fetch(url, offset, length, total):
    span = f"{offset}-{offset+length-1}"
    with request(url, {"Range": "bytes=" + span, "Accept-Encoding": "identity"}) as response:
        require(response.status == 206 and response.getheader("Content-Range") == f"bytes {span}/{total}",
                "invalid HTTP range response")
        data = response.read(length + 1)
        require(len(data) == length, f"incomplete range at byte {offset}")
        return data


def download(url, entry, part, checkpoint):
    """Trust only the contiguous prefix rehashed from disk, even after a crash."""
    prefix = header(manifest(entry))
    total = entry["size_bytes"]
    require(fetch(url, 0, len(prefix), total) == prefix, "remote manifest mismatch")
    local(part)
    local(checkpoint)
    count = 0
    if part.exists():
        require(part.stat().st_nlink == 1, "hard-linked partial download refused")
    if part.exists() and checkpoint.exists():
        info = read_json(checkpoint)
        if info["sha256"] == entry["sha256"]:
            count = info["complete"]
    with part.open("r+b" if part.exists() else "w+b") as stream:
        stream.write(prefix)
        for index, length, expected in chunks(entry):
            offset = stream.tell()
            if index < count and digest(stream.read(length)) == expected:
                continue
            count = 0
            stream.seek(offset)
            stream.truncate()
            for _ in range(3):
                block = fetch(url, offset, length, total)
                if digest(block) == expected:
                    break
            else:
                raise ValueError(f"bad chunk {index} after three attempts")
            stream.write(block)
            stream.flush()
            save(checkpoint, canonical(dict(sha256=entry["sha256"], complete=index+1)))
        stream.truncate()


def matches(path, entry, ring, copy=None):
    actual = inspect_pack(path, ring, copy=copy)
    actual["filename"] = entry["filename"]
    require(canonical(actual) == canonical(entry), "archive differs from signed catalog")


def transfer(source, entry, ring, target, cache):
    if isinstance(source, Path):
        with atomic(target) as stream:
            matches(source / entry["filename"], entry, ring, stream)
    else:
        part = cache / (entry["sha256"] + ".part")
        checkpoint = part.with_suffix(".part.json")
        download(source + entry["filename"], entry, part, checkpoint)
        matches(part, entry, ring)
        os.replace(part, target)
        checkpoint.unlink(missing_ok=True)


def check_sequence(seq, sha, old_seq, old_sha):
    require(seq > old_seq or (seq == old_seq and sha == old_sha),
            "catalog rollback or conflicting sequence")


def mirror(source, dest, catalog, ring, experimental):
    local(dest).mkdir(parents=True, exist_ok=True)
    index = local(dest / "catalog.json")
    previous = {}
    if index.exists():
        with index.open("rb") as stream:
            old = check_catalog(bounded(stream, CATALOG_LIMIT), ring)
        check_sequence(catalog["catalog_seq"], digest(canonical(catalog)),
                       old["catalog_seq"], digest(canonical(old)))
        previous = {e["filename"].lower(): e["sha256"] for e in old["packs"]}
    entries = select(catalog, None, None, experimental)
    # Reused release filenames must stay immutable until the new index is live.
    with tempfile.TemporaryDirectory(dir=dest) as staging:
        for entry in entries:
            name = entry["filename"]
            require(previous.get(name.lower(), entry["sha256"]) == entry["sha256"],
                    "use a new filename for a changed mirror pack")
            local(dest / name)
            transfer(source, entry, ring, Path(staging) / name, dest)
        for entry in entries:
            name = entry["filename"]
            os.replace(Path(staging) / name, dest / name)
        save(index, canonical(catalog))
    return catalog


@contextlib.contextmanager
def writer(store):
    # An OS lock is released on exit, including a process killed mid-download.
    # Keep the inode so a second opener cannot lock a different file.
    local(store).mkdir(parents=True, exist_ok=True)
    with local(store / ".writer").open("a+b") as lock:
        lock.seek(0)
        if os.name == "nt":
            import msvcrt
            msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        yield


def install(source, store, catalog, ring, pack_id, filename, experimental):
    state = local(store / "state.json")
    seq, sha = catalog["catalog_seq"], digest(canonical(catalog))
    current = dict(active={})
    if state.exists():
        current = read_json(state)
        check_sequence(seq, sha, current["catalog_seq"], current["catalog_sha256"])
    current.update(catalog_seq=seq, catalog_sha256=sha)
    # Remember even a revocation-only catalog or a failed download. Keep the
    # previous active pointer until the complete archive is in place.
    save(state, canonical(current))
    entries = select(catalog, pack_id, filename, experimental)
    require(entries, "no available packs")
    require(len(entries) == 1, "select one pack with --pack-id")
    entry = entries[0]
    name, release = entry["pack_id"], entry["version"]
    prior = current["active"].get(name)
    if prior:
        require(version(release) > version(prior["version"]) or
                (release == prior["version"] and entry["sha256"] == prior["sha256"]),
                "pack version downgrade or conflicting release")
    parent = local(local(store / "installed") / name)
    parent.mkdir(parents=True, exist_ok=True)
    final = local(parent / release)
    if final.exists():
        if isinstance(source, Path):
            matches(source / entry["filename"], entry, ring)
        matches(final / "pack.hrpack", entry, ring)
    else:
        with tempfile.TemporaryDirectory(dir=parent) as staging:
            transfer(source, entry, ring, Path(staging) / "pack.hrpack", store)
            os.replace(staging, final)
    current["active"][name] = dict(version=release, sha256=entry["sha256"])
    save(state, canonical(current))
    return entry


def run(args):
    op = args.command
    if op in ("pack", "public-key", "build-catalog"):
        seed = unhex(args.seed.read_text(encoding="ascii").strip())
        trust = dict(keys=[public_key(seed).hex()], revoked_ids=[])
        if op == "public-key":
            return trust
        if op == "pack":
            require(args.source.resolve() not in args.seed.resolve().parents,
                    "keep the signing seed outside the payload")
            return pack(args.source, args.output, read_json(args.metadata), seed, args.chunk_size,
                        args.revoke_key, args.allow_experimental)
        ring = keyring(read_json(args.trust) if args.trust else trust)
        return build_catalog(args.source, args.catalog_seq, args.published_date, seed, ring,
                             args.revoke_key, args.revoke_pack, args.allow_experimental)

    ring = keyring(read_json(args.trust))
    experimental = args.allow_experimental
    filename = None
    if args.source.startswith(("https://", "http://")):
        require(op in ("install", "mirror"), "this command is local only")
        url = urllib.parse.urlsplit(args.source)
        require(url.hostname and not url.username and not url.query and not url.fragment,
                "expected HTTP(S) directory URL")
        source = args.source.rstrip("/") + "/"
        with request(source + "catalog.json", {}) as stream:
            raw = bounded(stream, CATALOG_LIMIT)
    else:
        source = local(Path(args.source))
        if op == "inspect":
            entry = inspect_pack(source, ring)
            policy(entry, experimental)
            return entry
        require(source.exists(), f"Source does not exist: {source}")
        if source.is_file():
            if op == "verify" and source.name != "catalog.json":
                require((source.parent / "catalog.json").is_file(),
                        "verify requires a signed catalog.json beside the archive. Use inspect for a single .hrpack.")
            require(op != "mirror", "mirror expects a directory")
            if source.name != "catalog.json":
                filename = source.name
            source = source.parent
        with local(source / "catalog.json").open("rb") as stream:
            raw = bounded(stream, CATALOG_LIMIT)
    catalog = check_catalog(raw, ring)
    if op == "mirror":
        return mirror(source, args.dest, catalog, ring, experimental)
    if op == "install":
        with writer(args.store):
            return install(source, args.store, catalog, ring, args.pack_id, filename, experimental)
    entries = select(catalog, args.pack_id, filename, experimental)
    for entry in entries:
        matches(source / entry["filename"], entry, ring)
    return entries


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    for op in ("public-key", "pack", "build-catalog", "inspect", "verify", "mirror", "install"):
        sub = commands.add_parser(op)
        publishing = op in ("public-key", "pack", "build-catalog")
        if publishing:
            sub.add_argument("--seed", required=True, type=Path, help="private hex seed file")
        if op == "public-key":
            continue
        sub.add_argument("--source", required=True, type=Path if publishing else str)
        sub.add_argument("--allow-experimental", action="store_true",
                         help="permit an unapproved or unqualified pack")
        if publishing:
            sub.add_argument("--revoke-key", action="append", default=[], help="public key SHA-256")
        if op != "pack":
            sub.add_argument("--trust", type=Path, required=not publishing,
                             help="independently trusted public keys and revocations")
        if op == "pack":
            sub.add_argument("--metadata", type=Path, required=True)
            sub.add_argument("--output", type=Path, required=True)
            sub.add_argument("--chunk-size", type=int, default=4 << 20, help="bytes per payload chunk")
        if op == "build-catalog":
            sub.add_argument("--catalog-seq", required=True, type=int)
            sub.add_argument("--published-date", required=True, help="YYYY-MM-DD")
            sub.add_argument("--revoke-pack", action="append", default=[], help="pack id")
        if op == "mirror":
            sub.add_argument("--dest", type=Path, required=True)
        if op in ("install", "verify"):
            sub.add_argument("--pack-id")
        if op == "install":
            sub.add_argument("--store", type=Path, required=True)
    args = parser.parse_args(argv)
    try:
        print(canonical(run(args)).decode())
        return 0
    except (OSError, ValueError, KeyError, TypeError, AttributeError, RecursionError,
            http.client.HTTPException) as error:
        print(f"hrpack: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
