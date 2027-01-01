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
import stat
import subprocess
import tempfile
import zipfile

import build_ai_runtime as sdk

RUNTIME = "ai_runtime_manifest.json"
PLATFORMS = {"macos-arm64": "Darwin", "linux-x86_64": "Linux", "windows-x86_64": "Windows"}
MAX_PACK = 5_000_000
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
    extra = {"asset_sha256", "llama_cpp_repo", "llama_cpp_commit", "library_sha256", "cli_tools", "required_notices"}
    require(set(runtime) - extra == {"platform", "rpath", "libraries", "llama_cpp", "mtmd", "onnxruntime"}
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
    if runtime["llama_cpp"]:
        require(runtime.get("llama_cpp_repo") == sdk.REPO and runtime.get("llama_cpp_commit") == sdk.COMMIT,
                "need the pinned lfarrand/llama.cpp source commit")
        require(runtime["mtmd"], "llama.cpp bundles require mtmd")
        required = ["llama", "ggml", "ggml-base", "ggml-cpu", "mtmd", "onnxruntime"]
        for family in required:
            pattern = r"(?:lib)?" + family + r"(?:[.][0-9]+)*" + SUFFIX[platform]
            require(any(re.fullmatch(pattern, name) for name in libs), f"missing runtime library: {family}")
    if "llama-cli.exe" in runtime.get("cli_tools", []) and "llama-cli-impl.dll" in libs:
        require("llama-server-impl.dll" in libs, "missing llama-cli dependency: llama-server-impl.dll")
    if runtime["llama_cpp"] or "library_sha256" in runtime:
        hashes = runtime.get("library_sha256")
        require(isinstance(hashes, dict) and set(hashes) == set(libs) and
                all(re.fullmatch("[0-9a-f]{64}", h) for h in hashes.values()), "invalid library hashes")
    tools = runtime.get("cli_tools", [])
    suffix = r"[.]exe" if platform == "Windows" else ""
    require(isinstance(tools, list) and tools == sorted(set(tools)) and
            (not tools or runtime["llama_cpp"]) and
            all(re.fullmatch(r"llama-[a-z0-9-]+" + suffix, name) for name in tools),
            "invalid CLI tool list")
    required = ["onnxruntime"] + (["llama_cpp"] if runtime["llama_cpp"] else [])
    if "required_notices" in runtime:
        require(runtime["required_notices"] == sorted(c + ".LICENSE.txt" for c in required),
                "invalid required notices")
    return ["model", *required]


def release_runtime(runtime):
    """Require the full source build for weightless release archives."""
    components(runtime)
    require(runtime["llama_cpp"], "release requires llama.cpp")
    system = runtime["platform"]
    gpu = "ggml-metal" if system == "Darwin" else "ggml-vulkan"
    required = (gpu, "llama-common", "llama-cli-impl", "llama-server-impl", "llama-quantize-impl",
                "llama", "ggml", "ggml-base", "ggml-cpu", "mtmd", "onnxruntime")
    optional = ("ggml-blas", "onnxruntime_providers_shared")
    remaining = set(runtime["libraries"])
    for family in (*required, *optional):
        pattern = r"(?:lib)?" + family + r"(?:[.][0-9]+)*" + SUFFIX[system]
        matches = {name for name in remaining if re.fullmatch(pattern, name)}
        require(matches or family in optional, f"missing release library: {family}")
        require(len(matches) <= 1, f"duplicate release library: {family}")
        remaining -= matches
    require(not remaining, f"unexpected release libraries: {sorted(remaining)}")
    suffix = ".exe" if system == "Windows" else ""
    require(runtime.get("cli_tools") == [name + suffix for name in sdk.TOOLS], "missing release CLI tools")
    require(runtime.get("required_notices") and
            set(runtime.get("asset_sha256", {})) == set(runtime["cli_tools"] + runtime["required_notices"]),
            "missing release CLI or notice hashes")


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
    components_in_use = components(runtime)
    if MODEL not in files:
        release_runtime(runtime)
        components_in_use.remove("model")
    for component in components_in_use:
        name = component + ".LICENSE.txt"
        require(name in files, f"missing license for {component}")
        notices[component] = license_id(files[name])
    for name, sha in runtime.get("library_sha256", {}).items():
        require(name in files and digest(files[name]) == sha, f"staged library SHA-256 mismatch: {name}")
    for name, sha in runtime.get("asset_sha256", {}).items():
        require(name in files and digest(files[name]) == sha, f"staged asset SHA-256 mismatch: {name}")
    expected = {worker_name(runtime), *runtime["libraries"], *runtime.get("cli_tools", [])}
    if MODEL in files:
        expected.update((MODEL, DESCRIPTOR))
    else:
        expected.add(RUNTIME)
        require(files.get(RUNTIME) == encode(runtime), "runtime manifest mismatch")
    require(set(files) == expected | {c + ".LICENSE.txt" for c in notices}
            and all(files.values()), "missing or unexpected payload")
    if MODEL in files:
        count = json.loads(files[DESCRIPTOR])["input_shape"][1]
        require(files[DESCRIPTOR] == descriptor(files[MODEL], count), "invalid model descriptor")
        require(sum(len(files[n]) for n in (MODEL, DESCRIPTOR, "model.LICENSE.txt")) < MAX_PACK,
                "Tier 2 micro-pack must be smaller than 5 MB")
    return dict(schema=1, runtime=runtime, release_approved=approved, licenses=notices,
                micro_pack=DESCRIPTOR if MODEL in files else None, files={n: digest(data) for n, data in files.items()})


def archive(files):
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w") as z:
        for name, data in sorted(files.items()):
            info = zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0))
            info.create_system = 3
            executable = name in (WORKER, WORKER + ".exe") or re.fullmatch(r"llama-[a-z0-9-]+(?:[.]exe)?", name)
            info.external_attr = (0o100755 if executable else 0o100644) << 16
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


def appcontainer_sid():
    """Derive the package SID without creating a profile or requesting capabilities."""
    import ctypes as ct
    userenv = ct.WinDLL("userenv", use_last_error=True)
    advapi = ct.WinDLL("advapi32", use_last_error=True)
    kernel = ct.WinDLL("kernel32", use_last_error=True)
    sid = ct.c_void_p()
    status = userenv.DeriveAppContainerSidFromAppContainerName("HyperRoute.NativeAI", ct.byref(sid))
    if status:
        raise OSError(f"Cannot derive HyperRoute.NativeAI SID: HRESULT {status:#x}")
    try:
        value = ct.c_wchar_p()
        if not advapi.ConvertSidToStringSidW(sid, ct.byref(value)):
            raise ct.WinError(ct.get_last_error())
        try:
            return value.value
        finally:
            kernel.LocalFree(value)
    finally:
        advapi.FreeSid(sid)


def provision_windows_acls(directory, packs=(), *, all_application_packages=False):
    """Apply the installation ACL to a dedicated Windows runtime directory."""
    require(os.name == "nt", "AppContainer ACLs require Windows")
    import ctypes as ct

    root = Path(directory).absolute()
    require(root.is_dir() and not root.lstat().st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT,
            "invalid runtime directory")
    sid = appcontainer_sid()
    advapi = ct.WinDLL("advapi32", use_last_error=True)
    kernel = ct.WinDLL("kernel32", use_last_error=True)
    file_object, dacl_info = 1, 4
    read, execute, inherit = 0x120089, 0x20, 3  # FILE_GENERIC_READ, FILE_EXECUTE, OI | CI
    grant, deny = 1, 3

    class Trustee(ct.Structure):
        _fields_ = [("multiple", ct.c_void_p), ("operation", ct.c_int), ("form", ct.c_int),
                    ("type", ct.c_int), ("name", ct.c_void_p)]

    class Entry(ct.Structure):
        _fields_ = [("mask", ct.c_ulong), ("mode", ct.c_int), ("flags", ct.c_ulong),
                    ("trustee", Trustee)]

    def apply(path, principal, model=False):
        def check(code):
            if code:
                raise OSError(f"Cannot set the ACL for {principal} on {path}. "
                              f"Ask an administrator to check WRITE_DAC. {ct.FormatError(code)}")

        trustee, descriptor, acl, updated = (ct.c_void_p() for _ in range(4))
        if not advapi.ConvertStringSidToSidW(principal, ct.byref(trustee)):
            raise ct.WinError(ct.get_last_error())
        try:
            check(advapi.GetNamedSecurityInfoW(str(path), file_object, dacl_info, None, None,
                                               ct.byref(acl), None, ct.byref(descriptor)))
            require(acl.value, f"Missing DACL on {path}")
            target = Trustee(name=trustee)
            entries = (Entry * 2)(Entry(read if model else read | execute, grant,
                                         inherit if path == root else 0, target),
                                  Entry(execute, deny, 0, target))
            check(advapi.SetEntriesInAclW(2 if model else 1, entries, acl, ct.byref(updated)))
            check(advapi.SetNamedSecurityInfoW(str(path), file_object, dacl_info, None, None, updated, None))
        finally:
            for allocation in (updated, descriptor, trustee):
                kernel.LocalFree(allocation)

    def regular(path):
        info = path.lstat()
        require(path.is_file() and not info.st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT
                and info.st_nlink == 1,
                f"expected a regular runtime file: {path}")
        return path

    binaries = [regular(root/(WORKER + ".exe")), *(regular(p) for p in root.glob("*.dll"))]
    models = set(root.glob("*.hrpack")) | {Path(p).absolute() for p in packs}
    for model in models:
        require(regular(model).suffix.lower() == ".hrpack", "expected a .hrpack file")
    for principal in ([sid, "S-1-15-2-1"] if all_application_packages else [sid]):
        # A model must deny execute access before the directory grant propagates.
        for model in sorted(models):
            apply(model, principal, model=True)
        apply(root, principal)
        for binary in binaries:  # Protected files do not inherit the directory grant.
            apply(binary, principal)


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
                          timeout=60)
    if proc.returncode:
        raise ValueError("worker launch failed: " + proc.stderr.decode("utf-8", "replace"))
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
    # Archive inspection has no loaded text model. Claim only runtime health.
    require(test["runtime_ok"] is True and all(test.get(k) is False for k in
            ("model_loaded", "grounded_json", "missing_input_refused")), "worker self-test failed")
    require(caps["llamacpp"] is runtime["llama_cpp"] and caps["mtmd"] is runtime["mtmd"]
            and caps["onnxruntime"] is runtime["onnxruntime"] and type(caps["devices"]) is list
            and all(d in ("cpu", "metal", "vulkan", "rocm", "cuda") for d in caps["devices"])
            and (not runtime["onnxruntime"] or caps["devices"]), "worker capabilities disagree")
    if runtime.get("asset_sha256"):
        require("cpu" in caps["devices"], "release worker has no CPU device")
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
        if os.name == "nt" and runtime["platform"] == "Windows":
            provision_windows_acls(root)
        return probe(worker, runtime, model, launcher)


def package(worker, runtime, model, feature_count, notices, *, approve_release=False,
            trusted_key=None, signature=None, launcher=None):
    """Return a deterministic ZIP of local build inputs. Never load an unsigned download."""
    worker = Path(worker)
    expected = set(components(runtime))
    if model is None:
        require(feature_count is None, "runtime-only packaging has no feature count")
        expected.remove("model")
    require(set(notices) == expected, "missing or unexpected license")
    files = {worker_name(runtime): read(worker)}
    if model is not None:
        files[MODEL] = read(model, MAX_PACK)
        files[DESCRIPTOR] = descriptor(files[MODEL], feature_count)
    else:
        files[RUNTIME] = encode(runtime)
    for component, path in notices.items():
        files[component + ".LICENSE.txt"] = read(path, MAX_PACK)
    remaining = MAX_ARCHIVE - sum(map(len, files.values()))
    for name in [*runtime["libraries"], *runtime.get("cli_tools", [])]:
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


def release_files(path, platform):
    """Select a verified runtime-only build artifact for the product ZIPs."""
    if path is None:
        return {}
    meta, files = unpack(read(path))
    require(meta["micro_pack"] is None and meta["runtime"]["platform"] == PLATFORMS[platform],
            "wrong runtime payload or platform")
    return files


def release_members(zf, platform, prefix="", *, required=False, resources=None):
    """Check the installed payload without executing code on a foreign host."""
    if resources is None:
        resources = prefix
    if resources + RUNTIME not in zf.namelist():
        require(not required, "missing release runtime manifest")
        return {}
    raw = zf.read(resources + RUNTIME)
    runtime = json.loads(raw)
    release_runtime(runtime)
    require(runtime["platform"] == PLATFORMS[platform], "wrong runtime platform")
    executables = [worker_name(runtime), *runtime["cli_tools"]]
    files = {RUNTIME: raw}
    for name in [*executables, *runtime["libraries"], *runtime["required_notices"]]:
        info = zf.getinfo((resources if name in runtime["required_notices"] else prefix) + name)
        require(name not in executables or info.external_attr >> 16 & 0o111, "non-executable runtime file")
        files[name] = zf.read(info)
    for member in zf.namelist():
        if member.startswith(prefix):
            name = member[len(prefix):]
            if re.fullmatch(r"(?:lib)?(?:ggml|llama|mtmd|onnxruntime)[^/]*", name, re.I):
                require(name in files, f"unlisted runtime file: {name}")
    metadata(runtime, files, False)
    return files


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
    parser.add_argument("--provision-windows-acls", metavar="RUNTIME_DIR", type=Path,
                        help="grant HyperRoute.NativeAI RX after extraction into a dedicated directory")
    parser.add_argument("--all-application-packages", action="store_true",
                        help="also grant RX to ALL APPLICATION PACKAGES during Windows installation")
    parser.add_argument("--hrpack", type=Path, action="append", default=[],
                        help="additional staged model to grant read-only access")
    commands = parser.add_subparsers(dest="command")
    for command in ("package", "inspect", "verify"):
        sub = commands.add_parser(command)
        sub.add_argument("archive", type=Path)
        sub.add_argument("--trusted-key", type=Path)
        if command != "inspect":
            sub.add_argument("--launcher", type=Path)
        if command == "package":
            for name in ("worker", "manifest"):
                sub.add_argument("--" + name, required=True, type=Path)
            payload = sub.add_mutually_exclusive_group(required=True)
            payload.add_argument("--model", type=Path)
            payload.add_argument("--runtime-only", action="store_true", help="stage without model weights")
            sub.add_argument("--feature-count", type=int)
            sub.add_argument("--notice", action="append", required=True, metavar="COMPONENT=PATH")
            sub.add_argument("--approve-release", action="store_true")
            sub.add_argument("--signature", type=Path)
        elif command == "verify":
            sub.add_argument("--expected-sha256")
        else:
            sub.add_argument("--signing-payload", type=Path)
    args = parser.parse_args(argv)
    try:
        if args.provision_windows_acls:
            require(not args.command, "ACL provisioning is a standalone operation")
            provision_windows_acls(args.provision_windows_acls, args.hrpack,
                                   all_application_packages=args.all_application_packages)
            return
        require(not args.all_application_packages, "use --all-application-packages with --provision-windows-acls")
        require(args.command and not args.hrpack, "choose package, inspect, verify or --provision-windows-acls")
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
