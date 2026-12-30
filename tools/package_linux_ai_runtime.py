#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Build a Linux x86-64 runtime from trusted local inputs and exercise a pinned ZIP.

The verifier executes native code. Supply an independently trusted archive digest.
Models are separate local inputs and never enter the runtime archive.
"""
import argparse
import hashlib
import io
import json
import math
from pathlib import Path
import platform
import re
import shutil
import subprocess
import tempfile
import zipfile

WORKER = "hyperroute-ai-worker"
MANIFEST = "ai_runtime_manifest.json"
ENV = {"PATH": "/usr/bin:/bin", "LC_ALL": "C", "LD_LIBRARY_PATH": ""}
# The host provides glibc, the compiler runtimes and the Vulkan loader/driver.
SYSTEM = frozenset("""
    ld-linux-x86-64.so.2 libc.so.6 libm.so.6 libdl.so.2 librt.so.1 libpthread.so.0
    libstdc++.so.6 libgcc_s.so.1 libgomp.so.1 libvulkan.so.1
""".split())
REQUIRED = {"libllama", "libmtmd", "libggml", "libggml-base", "libggml-cpu",
            "libggml-vulkan", "libonnxruntime"}
LIBRARY = re.compile(r"lib[A-Za-z0-9_+.-]+\.so(?:\.\d+)*")


def require(condition, message):
    if not condition:
        raise ValueError(message)


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def provenance(sdk, commit):
    config = (sdk / "lib/cmake/llama/llama-config.cmake").read_text()
    fields = dict(re.findall(r"set\(LLAMA_(VERSION|BUILD_COMMIT)\s+([\w.+-]+)\)", config))
    require(re.fullmatch("[0-9a-f]{7,40}", commit) and commit.startswith(fields.get("BUILD_COMMIT", "!"))
            and "VERSION" in fields, "llama.cpp SDK version or commit mismatch")
    return {"version": fields["VERSION"], "commit": commit}


def elf(path):
    """Audit the final dynamic section, including every occurrence of each path tag."""
    with path.open("rb") as stream:
        header = stream.read(20)
    require(header[:6] == b"\x7fELF\x02\x01" and header[18:] == b"\x3e\x00",
            f"{path.name} is not little-endian ELF64 x86-64")
    dynamic = subprocess.check_output(["readelf", "-Wd", path], env=ENV, text=True)
    tags = re.findall(r"\((NEEDED|SONAME|RPATH|RUNPATH)\)[^\n]*?\[([^\]]*)\]", dynamic)
    paths = [(k, v) for k, v in tags if k in ("RPATH", "RUNPATH")]
    require(paths == [("RPATH", "$ORIGIN")] and not re.search(r"^\s*0x.*/", dynamic, re.M),
            f"{path.name} requires exactly DT_RPATH=$ORIGIN and no absolute paths")
    sonames = [v for k, v in tags if k == "SONAME"]
    require(sonames == ([] if path.name == WORKER else [path.name]), f"bad SONAME for {path.name}")
    needed = [v for k, v in tags if k == "NEEDED"]
    require(all(v in SYSTEM or LIBRARY.fullmatch(v) for v in needed), "invalid DT_NEEDED")
    return dict(sha256=sha256(path), needed=needed, soname=next(iter(sonames), None),
                rpath="$ORIGIN", runpath=None)


def audit(root, llama, sources=None):
    """Walk the DT_NEEDED closure. At build time materialize each SONAME once."""
    pending = [WORKER]
    files = {}
    while pending:
        name = pending.pop()
        if name in files or name in SYSTEM:
            continue
        target = root / name
        if sources:
            worker, lib = sources
            if name == WORKER:
                source = worker
            elif name.startswith("libonnxruntime"):
                source = worker.parent / name
            else:
                source = lib / name
            require(source.is_file(), f"missing input {name}")
            # Follow SDK symlinks into a regular file keyed by the loader's exact name.
            shutil.copyfile(source, target)
            subprocess.run(["patchelf", "--force-rpath", "--set-rpath", "$ORIGIN", target],
                           env=ENV, check=True)
        require(target.is_file(), f"missing archive member {name}")
        files[name] = elf(target)
        pending.extend(files[name]["needed"])
    libraries = sorted(files.keys() - {WORKER})
    require(REQUIRED <= {n.partition(".so")[0] for n in libraries}, "incomplete AI runtime")
    runtime = dict(platform="Linux", rpath="$ORIGIN", libraries=libraries,
                   llama_cpp=True, mtmd=True, onnxruntime=True)
    return dict(schema=1, architecture="x86_64", llama_cpp=llama, runtime=runtime, files=files)


def package(worker, sdk, commit, output):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        manifest = audit(root, provenance(sdk, commit), (worker, sdk / "lib"))
        (root / MANIFEST).write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
        with zipfile.ZipFile(output, "w") as archive:
            for path in sorted(root.iterdir()):
                item = zipfile.ZipInfo(path.name, (1980, 1, 1, 0, 0, 0))
                item.create_system = 3
                item.external_attr = (0o100755 if path.name == WORKER else 0o100644) << 16
                archive.writestr(item, path.read_bytes(), zipfile.ZIP_DEFLATED, compresslevel=6)
    return {"archive_sha256": sha256(output)}


def extract(raw, root):
    with zipfile.ZipFile(io.BytesIO(raw)) as archive:
        names = archive.namelist()
        require(names == sorted(set(names)) and {WORKER, MANIFEST} <= set(names),
                "duplicate, missing or unordered members")
        for entry in archive.infolist():
            name = entry.filename
            require(name in (WORKER, MANIFEST) or (LIBRARY.fullmatch(name) and name not in SYSTEM),
                    "unexpected archive member")
            mode = 0o755 if name == WORKER else 0o644
            require(entry.external_attr >> 16 == (0o100000 | mode), "invalid archive mode")
            path = root / name
            path.write_bytes(archive.read(entry))
            path.chmod(mode)
    manifest = json.loads((root / MANIFEST).read_bytes())
    llama = manifest["llama_cpp"]
    require(re.fullmatch(r"[\w.+-]+", llama["version"]) and re.fullmatch("[0-9a-f]{7,40}", llama["commit"])
            and set(llama) == {"commit", "version"}, "bad SDK metadata")
    actual = audit(root, llama)
    require(actual == manifest and set(names) == {*actual["files"], MANIFEST}, "manifest mismatch")
    return actual


def resolutions(path, needed):
    """Require all direct and transitive loader mappings to have known origins."""
    output = subprocess.check_output(["ldd", path], cwd=path.parent, env=ENV, text=True)
    found = {}
    for line in output.splitlines():
        if re.fullmatch(r"linux-vdso[.]so[.]1 \(0x[0-9a-f]+\)", line.strip()):
            continue
        match = re.fullmatch(r"\s*(?:(\S+) => )?(/.+) \(0x[0-9a-f]+\)", line)
        require(match, f"unresolved or unexpected ldd entry for {path.name}: {line}")
        alias, location = match.groups()
        resolved = Path(location).resolve(strict=True)
        name = alias or Path(location).name
        if name in SYSTEM:
            require(resolved.parent in (Path("/usr/lib/x86_64-linux-gnu"), Path("/usr/lib64"),
                                        Path("/lib/x86_64-linux-gnu"), Path("/lib64")),
                    f"unexpected system mapping for {name}")
            found[name] = "system"
        else:
            require(LIBRARY.fullmatch(name) and resolved == path.parent / name,
                    f"non-local mapping for {name}")
            found[name] = "$ORIGIN"
    require(set(needed) <= found.keys(), f"incomplete ldd report for {path.name}")
    return found


def tensors(vectors):
    for name in ("nodes", "adjacency"):
        (rows,) = vectors[name]
        yield dict(name=name, shape=[1, len(rows), len(rows[0])],
                   data=[value for row in rows for value in row])


def exchange(process, op, *events, **fields):
    request = dict(protocol_version=1, id=op, op=op, **fields)
    print(json.dumps(request, allow_nan=False), file=process.stdin, flush=True)
    replies = []
    for event in events:
        line = process.stdout.readline()
        require(line, f"worker stopped during {op}")
        reply = json.loads(line)
        require(reply["protocol_version"] == 1 and reply["id"] == op and reply["event"] == event,
                f"unexpected {op} reply: {reply}")
        replies.append(reply)
    return replies


def exercise(process, gguf, onnx, vectors, hashes):
    caps, = exchange(process, "probe_capabilities", "capabilities")
    test, = exchange(process, "self_test", "self_test")
    require(all(r["sandbox_enforced"] is True and r["fixture"] is False for r in (caps, test))
            and test["runtime_ok"] is True, "sandbox or self-test failed")
    require(all(caps[k] is True for k in ("llamacpp", "mtmd", "onnxruntime"))
            and {"cpu", "vulkan"} <= set(caps["devices"]), "missing runtime capabilities")
    score, = exchange(process, "onnx_score", "score", pack_path=str(onnx.resolve()),
                      sha256=hashes["onnx"], tensors=list(tensors(vectors)))
    expected, = vectors["logits"]
    require(expected and len(expected) == len(score["scores"]) and
            all(math.isfinite(x) and math.isclose(x, y, abs_tol=1e-5, rel_tol=1e-5)
                for x, y in zip(score["scores"], expected)), "ONNX reference mismatch")
    loaded, = exchange(process, "load_model", "loaded", pack_path=str(gguf.resolve()),
                       sha256=hashes["gguf"], backend="vulkan", context_size=1024, kv_slots=1)
    require(loaded["backend"] == "vulkan", "Vulkan backend required")
    token, done = exchange(process, "infer_stream", "token", "done", board_sha256="0" * 64,
                           prompt="2 + 2 = ", grammar="root ::= [0-9]", max_tokens=1,
                           temperature=0, seed=0)
    require(re.fullmatch("[0-9]", token["token"]) and done["generated_tokens"] == 1
            and done["cancelled"] is False,
            "incomplete Vulkan inference")
    shutdown, = exchange(process, "shutdown", "shutdown")
    return [caps, test, score, loaded, token, done, shutdown]


def live(root, gguf, onnx, vectors, vulkan_index, expect_device):
    hashes = dict(gguf=sha256(gguf), onnx=sha256(onnx), vectors=sha256(vectors))
    home = root / "state"
    home.mkdir()
    trace = home / "network.trace"
    log = home / "worker.stderr"
    command = ["timeout", "-k", "5", "300", "strace", "-f", "-qq", "-e", "trace=network",
               "-e", "signal=none", "-o", trace, root / WORKER, "--sandbox"]
    env = dict(ENV, HOME=str(home), ORT_DISABLE_TELEMETRY="1")
    if vulkan_index is not None:
        require(vulkan_index >= 0, "invalid Vulkan device index")
        env["GGML_VK_VISIBLE_DEVICES"] = str(vulkan_index)
    with log.open("wb") as stderr, subprocess.Popen(
            command, cwd=root, env=env, text=True, encoding="utf-8",
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=stderr) as process:
        replies = exercise(process, gguf, onnx, json.loads(vectors.read_bytes()), hashes)
        require(process.wait() == 0, "traced worker failed")
    network = trace.read_bytes()
    require(not network, "network syscalls observed")
    diagnostics = log.read_text(errors="replace")
    device = re.search(r"using device (Vulkan\d+ .+?) \([0-9a-f:.]+\)", diagnostics)
    offload = re.search(r"offloaded ([1-9]\d*)/(\d+) layers to GPU", diagnostics)
    require(device and offload, "no Vulkan hardware offload evidence")
    require(expect_device in device[1], "unexpected Vulkan device")
    return dict(model_sha256=hashes, device=device[1], vulkan_index=vulkan_index, gpu_layers=int(offload[1]),
                total_layers=int(offload[2]), network_syscalls=len(network.splitlines()),
                ld_library_path=env["LD_LIBRARY_PATH"],
                replies=replies)


def verify(archive, expected, gguf, onnx, vectors, compare=None, vulkan_index=None, expect_device=""):
    raw = archive.read_bytes()
    digest = hashlib.sha256(raw).hexdigest()
    require(digest == expected, "archive SHA-256 mismatch")
    report = dict(archive_sha256=digest, archive_bytes=len(raw),
                  host=platform.node(), kernel=platform.release(), machine=platform.machine())
    if compare:
        second = compare.read_bytes()
        require(not compare.samefile(archive) and raw == second, "archives differ or are the same file")
        report.update(second_archive_sha256=hashlib.sha256(second).hexdigest(), byte_identical=True)
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp).resolve()
        manifest = extract(raw, root)
        mappings = {name: resolutions(root / name, meta["needed"])
                    for name, meta in manifest["files"].items()}
        report.update(manifest=manifest, ldd=mappings, forbidden_paths=0,
                      fresh_extract=live(root, gguf, onnx, vectors, vulkan_index, expect_device))
    return report


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--output", type=Path, help="build a standalone ZIP")
    mode.add_argument("--verify-archive", type=Path, help="audit and execute a trusted ZIP")
    build = parser.add_argument_group("build inputs")
    build.add_argument("--worker", type=Path)
    build.add_argument("--sdk", type=Path, help="installed llama.cpp SDK prefix")
    build.add_argument("--llama-commit", help="source revision matching the installed SDK")
    check = parser.add_argument_group("verification inputs")
    check.add_argument("--sha256", help="independently trusted archive SHA-256")
    check.add_argument("--compare", type=Path, help="second build for byte comparison")
    check.add_argument("--vulkan-index", type=int, help="select one GGML Vulkan device by index")
    check.add_argument("--expect-device", default="", help="require this substring in the selected GPU name")
    check.add_argument("--gguf", type=Path)
    check.add_argument("--onnx", type=Path)
    check.add_argument("--vectors", type=Path, help="guidance nodes, adjacency and reference logits")
    args = parser.parse_args(argv)
    if args.output:
        if not (args.worker and args.sdk and args.llama_commit):
            parser.error("build needs --worker, --sdk and --llama-commit")
        result = package(args.worker, args.sdk, args.llama_commit, args.output)
    else:
        if not (args.sha256 and args.gguf and args.onnx and args.vectors):
            parser.error("verification needs --sha256, --gguf, --onnx and --vectors")
        result = verify(args.verify_archive, args.sha256, args.gguf, args.onnx, args.vectors,
                        args.compare, args.vulkan_index, args.expect_device)
    print(json.dumps(result, sort_keys=True, indent=2, allow_nan=False))


if __name__ == "__main__":
    main()
