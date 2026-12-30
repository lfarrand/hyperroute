# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Bundle trusted local build outputs. Only verify executes an existing archive.

Use an independently trusted archive digest for development or an Ed25519
public key for a release. Never obtain the trust anchor from the archive.
"""
import argparse
import hashlib
import io
import json
import math
import os
from pathlib import Path
import re
import subprocess
import tempfile
import zipfile

MAX_PACK = 16 << 20
MAX_ARCHIVE = 512 << 20
MODEL = "tier2_gnn_onnx.onnx"
DESCRIPTOR = "tier2_gnn_onnx.json"
MANIFEST = "manifest.json"
SIGNATURE = "manifest.ed25519"
WORKER = "hyperroute-ai-worker"
LOADER = {"Darwin": "@loader_path", "Linux": "$ORIGIN", "Windows": ""}
SUFFIX = {"Darwin": r"[.]dylib", "Linux": r"[.]so(?:[.][0-9]+)*", "Windows": r"[.]dll"}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def encode(data):
    return json.dumps(data, sort_keys=True, separators=(",", ":"), allow_nan=False).encode()


def digest(data):
    return hashlib.sha256(data).hexdigest()


def read(path, limit=MAX_ARCHIVE):
    with Path(path).open("rb") as stream:
        data = stream.read(limit + 1)
    require(0 < len(data) <= limit, f"empty or oversized file: {path}")
    return data


def worker_name(runtime):
    return WORKER + (".exe" if runtime["platform"] == "Windows" else "")


def components(runtime):
    require(set(runtime) == {"platform", "rpath", "libraries", "llama_cpp", "mtmd", "onnxruntime"}
            and all(type(runtime[k]) is bool for k in ("llama_cpp", "mtmd", "onnxruntime"))
            and (not runtime["mtmd"] or runtime["llama_cpp"]), "invalid backend flags")
    libs = runtime["libraries"]
    platform = runtime["platform"]
    require(platform in LOADER and runtime["rpath"] == (LOADER[platform] if libs else "")
            and isinstance(libs, list), "invalid loader manifest")
    require(runtime["onnxruntime"], "the bundled conflict model requires ONNX Runtime")
    families = ["onnxruntime"]
    if runtime["llama_cpp"]:
        families.extend(["llama", "ggml"])
    if runtime["mtmd"]:
        families.append("mtmd")
    pattern = r"(?:lib)?(?:" + "|".join(families) + r")(?:[-_.+][a-zA-Z0-9_.+-]+)?" + SUFFIX[platform]
    require(all(isinstance(name, str) and re.fullmatch(pattern, name) for name in libs)
            and libs == sorted(set(libs)) and len({name.casefold() for name in libs}) == len(libs),
            "invalid runtime library list")
    return ["model", "onnxruntime"] + (["llama_cpp"] if runtime["llama_cpp"] else [])


def license_id(raw):
    text = " ".join(raw.decode("utf-8-sig").lower().split())
    if all(term in text for term in ("permission is hereby granted, free of charge", "copyright notice",
                                     "substantial portions", "as is", "without warranty")):
        return "MIT"
    require("apache license version 2.0" in text and "end of terms and conditions" in text,
            "missing MIT or Apache-2.0 license text")
    return "Apache-2.0"


def descriptor(model, count):
    require(type(count) is int and 1 <= count <= 65536, "invalid feature count")
    return encode(dict(id="tier2_gnn_onnx", tier=2, task="conflict_heatmap", file=MODEL,
                       sha256=digest(model), size=len(model), input_shape=[1, count], dtype="float32"))


def metadata(runtime, files, approved):
    require(type(approved) is bool, "invalid release_approved")
    notices = {}
    for component in components(runtime):
        name = component + ".LICENSE.txt"
        require(name in files, f"missing license for {component}")
        notices[component] = license_id(files[name])
    expected = {worker_name(runtime), MODEL, DESCRIPTOR, *runtime["libraries"]}
    require(set(files) == expected | {c + ".LICENSE.txt" for c in notices}
            and all(files.values()), "missing or unexpected payload")
    count = json.loads(files[DESCRIPTOR])["input_shape"][1]
    require(files[DESCRIPTOR] == descriptor(files[MODEL], count), "invalid model descriptor")
    require(sum(len(files[n]) for n in (MODEL, DESCRIPTOR, "model.LICENSE.txt")) <= MAX_PACK,
            "Tier 2 micro-pack exceeds 16 MiB")
    return dict(schema=1, runtime=runtime, release_approved=approved, licenses=notices,
                micro_pack=DESCRIPTOR, files={n: digest(data) for n, data in files.items()})


def archive(files):
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w") as z:
        for name, data in sorted(files.items()):
            info = zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0))
            info.create_system = 3
            info.external_attr = (0o100755 if name in (WORKER, WORKER + ".exe") else 0o100644) << 16
            z.writestr(info, data)
    require(out.tell() <= MAX_ARCHIVE and len(files) <= 256, "archive too large")
    return out.getvalue()


def authenticate(body, signature, trusted_key):
    """Use the system verifier. Restrict SubjectPublicKeyInfo to Ed25519."""
    require(trusted_key and signature and len(signature) == 64, "need trusted key and Ed25519 signature")
    with tempfile.TemporaryDirectory() as tmp:
        data, sig = Path(tmp)/MANIFEST, Path(tmp)/SIGNATURE
        data.write_bytes(body)
        sig.write_bytes(signature)
        key = subprocess.run(["openssl", "pkey", "-pubin", "-in", str(trusted_key), "-outform", "DER"],
                             capture_output=True, check=True, timeout=10).stdout
        require(len(key) == 44 and key.startswith(bytes.fromhex("302a300506032b6570032100")),
                "expected an Ed25519 public key")
        public = Path(tmp)/"trusted.der"
        public.write_bytes(key)
        result = subprocess.run(["openssl", "pkeyutl", "-verify", "-rawin", "-pubin", "-keyform", "DER",
                                 "-inkey", str(public), "-sigfile", str(sig), "-in", str(data)],
                                capture_output=True, timeout=10)
        require(result.returncode == 0, "invalid Ed25519 signature")


def probe(worker, runtime, model=None, launcher=None):
    """Run only locally built or authenticated code with an empty loader environment."""
    requests = [dict(op="probe_capabilities"), dict(op="self_test")]
    if model:
        requests.append(dict(op="onnx_score", sha256=model["sha256"], pack_path=str(worker.parent/MODEL),
                             features=[0] * model["input_shape"][1]))
    if os.name == "nt":
        require(launcher, "Windows needs the trusted kr_ai_package_probe launcher")
        command = [str(Path(launcher).resolve()), str(worker)]
        env = {"SystemRoot": os.environ["SystemRoot"]}
    else:
        command = [str(worker), "--sandbox"]
        requests.append(dict(op="shutdown"))
        env = {}
    lines = b"".join(encode(dict(req, id=req["op"], protocol_version=1)) + b"\n" for req in requests)
    proc = subprocess.run(command, input=lines, cwd=worker.parent, env=env, capture_output=True,
                          check=True, timeout=60)
    replies = [json.loads(line) for line in proc.stdout.splitlines()]
    require(len(requests) == len(replies), "incomplete worker reply")
    for req, reply in zip(requests, replies):
        require(reply["id"] == req["op"] and reply["protocol_version"] == 1 and
                reply["event"] == {"probe_capabilities": "capabilities", "onnx_score": "score"}.get(
                    req["op"], req["op"]), "unexpected worker reply")
    caps, test = replies[:2]
    for reply in (caps, test):
        require(reply["sandbox_enforced"] is True and reply["fixture"] is False
                and reply["locality"] == "100% LOCAL · ZERO NETWORK", "network sandbox required")
    expected_runtime_ok = bool(runtime["llama_cpp"] or runtime["onnxruntime"])
    require(test["runtime_ok"] is expected_runtime_ok and test["grounded_json"] is True
            and test["missing_input_refused"] is True, "worker self-test failed")
    require(caps["llamacpp"] is runtime["llama_cpp"] and caps["mtmd"] is runtime["mtmd"]
            and caps["onnxruntime"] is runtime["onnxruntime"] and type(caps["devices"]) is list
            and all(d in ("cpu", "metal", "vulkan", "rocm", "cuda") for d in caps["devices"])
            and (not runtime["onnxruntime"] or caps["devices"]), "worker capabilities disagree")
    if model:
        score = replies[2]["score"]
        require(type(score) in (float, int) and math.isfinite(score), "invalid conflict score")
    return caps


def staged_probe(files, runtime, launcher):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp).resolve()
        worker = root/worker_name(runtime)
        for name in [worker.name, *runtime["libraries"]]:
            (root/name).write_bytes(files[name])
        worker.chmod(0o755)
        model = None
        if MODEL in files:
            (root/MODEL).write_bytes(files[MODEL])
            model = json.loads(files[DESCRIPTOR])
        if os.name == "nt":
            # Grant read access only on this disposable staging directory.
            subprocess.run(["icacls", str(root), "/grant", "*S-1-15-2-1:(OI)(CI)RX", "/T"],
                           check=True, capture_output=True, timeout=10)
        return probe(worker, runtime, model, launcher)


def package(worker, runtime, model, feature_count, notices, *, approve_release=False,
            trusted_key=None, signature=None, launcher=None):
    """Return a deterministic ZIP of local build inputs. Never load an unsigned download."""
    worker = Path(worker)
    require(set(notices) == set(components(runtime)), "missing or unexpected license")
    files = {worker_name(runtime): read(worker), MODEL: read(model, MAX_PACK)}
    files[DESCRIPTOR] = descriptor(files[MODEL], feature_count)
    for component, path in notices.items():
        files[component + ".LICENSE.txt"] = read(path, MAX_PACK)
    remaining = MAX_ARCHIVE - sum(map(len, files.values()))
    for name in runtime["libraries"]:
        require(remaining > 0, "archive too large")
        files[name] = read(worker.parent/name, remaining)
        remaining -= len(files[name])
    body = encode(metadata(runtime, files, approve_release))
    if approve_release:
        authenticate(body, signature, trusted_key)
        files[SIGNATURE] = signature
    else:
        require(signature is None and trusted_key is None, "signatures require --approve-release")
    staged_probe(files, runtime, launcher)
    return archive({**files, MANIFEST: body})


def unpack(raw, trusted_key=None):
    require(len(raw) <= MAX_ARCHIVE, "archive too large")
    with zipfile.ZipFile(io.BytesIO(raw)) as z:
        entries = z.infolist()
        require(len(entries) <= 256 and len(set(z.namelist())) == len(entries)
                and all(i.compress_type == zipfile.ZIP_STORED and i.compress_size == i.file_size for i in entries)
                and sum(i.file_size for i in entries) <= len(raw), "invalid ZIP members")
        files = {i.filename: z.read(i) for i in entries}
    require(archive(files) == raw, "noncanonical ZIP")
    body = files.pop(MANIFEST)
    meta = json.loads(body)
    if meta["release_approved"] is True:
        authenticate(body, files.pop(SIGNATURE, None), trusted_key)
    else:
        require(trusted_key is None, "unsigned archive")
    require(encode(metadata(meta["runtime"], files, meta["release_approved"])) == body,
            "manifest or SHA-256 mismatch")
    return meta, files


def inspect(raw, *, trusted_key=None):
    """Validate structure and hashes without executing any payload."""
    return unpack(raw, trusted_key)[0]


def verify(raw, *, trusted_key=None, expected_sha256=None, launcher=None):
    require(trusted_key or expected_sha256, "unsigned verification needs an independent archive SHA-256")
    if expected_sha256:
        require(digest(raw) == expected_sha256, "archive SHA-256 mismatch")
    meta, files = unpack(raw, trusted_key)
    return staged_probe(files, meta["runtime"], launcher)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    for command in ("package", "inspect", "verify"):
        sub = commands.add_parser(command)
        sub.add_argument("archive", type=Path)
        sub.add_argument("--trusted-key", type=Path)
        if command != "inspect":
            sub.add_argument("--launcher", type=Path)
        if command == "package":
            for name in ("worker", "manifest", "model"):
                sub.add_argument("--" + name, required=True, type=Path)
            sub.add_argument("--feature-count", required=True, type=int)
            sub.add_argument("--notice", action="append", required=True, metavar="COMPONENT=PATH")
            sub.add_argument("--approve-release", action="store_true")
            sub.add_argument("--signature", type=Path)
        elif command == "verify":
            sub.add_argument("--expected-sha256")
        else:
            sub.add_argument("--signing-payload", type=Path)
    args = parser.parse_args(argv)
    try:
        if args.command == "package":
            notices = dict(s.split("=", 1) for s in args.notice)
            raw = package(args.worker, json.loads(read(args.manifest)), args.model, args.feature_count, notices,
                          approve_release=args.approve_release, trusted_key=args.trusted_key,
                          signature=read(args.signature, 64) if args.signature else None, launcher=args.launcher)
            args.archive.write_bytes(raw)
            result = dict(sha256=digest(raw), release_approved=args.approve_release)
        elif args.command == "verify":
            result = verify(read(args.archive), trusted_key=args.trusted_key,
                            expected_sha256=args.expected_sha256, launcher=args.launcher)
        else:
            result = inspect(read(args.archive), trusted_key=args.trusted_key)
            if args.signing_payload:
                args.signing_payload.write_bytes(encode(dict(result, release_approved=True)))
        print(encode(result).decode())
    except (ValueError, KeyError, TypeError, IndexError, OSError, zipfile.BadZipFile, subprocess.SubprocessError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
