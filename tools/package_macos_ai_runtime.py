#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Build a flat arm64 worker ZIP or probe one pinned by a trusted SHA-256.

Use only trusted local build inputs. Ad-hoc signing permits execution on Apple
Silicon but does not establish the publisher's identity.
"""
import argparse
import io
import json
from pathlib import Path
import platform
import re
import subprocess
import tempfile
import threading
import zipfile

from package_ai_runtime import WORKER, archive, digest, encode, read, require

MANIFEST = "ai_runtime_manifest.json"
LOADER = "@loader_path"
DYLIB = re.compile(r"[A-Za-z0-9_+.-]+\.dylib")
LOCAL = (b"/Users" + b"/", b"/opt/homebrew/", b"/usr/local/", b"/Volumes/", b"/private/tmp/")
FAMILIES = ("llama", "mtmd", "ggml", "ggml-base", "ggml-cpu", "ggml-blas", "ggml-metal", "onnxruntime")

# Weightless FP32 opset 11 graphs. ReduceSum [1,3] and Sub [1,2] - [1,2].
# Reverse the named inputs on the wire so a positional binding fails the probe.
SUM = bytes.fromhex(
    "08083a770a3a0a086665617475726573120573636f726522095265647563"
    "6553756d2a0b0a04617865734001a001072a0f0a086b65657064696d7318"
    "01a00102120464656d6f5a1a0a086665617475726573120e0a0c08011208"
    "0a0208010a02080362170a0573636f7265120e0a0c080112080a0208010a"
    "02080142040a00100b")
SUB = bytes.fromhex(
    "08083a550a0e0a01780a017912017a22035375621204746573745a130a017812"
    "0e0a0c080112080a0208010a0208025a130a0179120e0a0c080112080a020801"
    "0a02080262130a017a120e0a0c080112080a0208010a02080242040a00100b")


def run(*args):
    result = subprocess.run(args, capture_output=True, text=True, timeout=60)
    require(result.returncode == 0, f"{args[0]} failed: {result.stderr}")
    return result.stdout


def provenance(sdk, source):
    commit = run("git", "-C", source, "rev-parse", "HEAD").strip()
    cli = subprocess.run([sdk/"bin/llama-cli", "--version"], env={}, text=True,
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=True, timeout=30)
    version = re.search(r"version: ([\w.+-]+) \(build \d+, commit ([a-f0-9]{7,40})\)", cli.stdout)
    require(version and commit.startswith(version[2]), "SDK version disagrees with source checkout")
    return dict(commit=commit, version=version[1])


def system(name):
    return name.startswith(("/usr/lib/", "/System/Library/")) and ".." not in name.split("/")


def inspect(path):
    """Read the install ID separately. otool -L also prints it before the loads."""
    require(run("lipo", "-archs", path).strip() == "arm64", f"expected thin arm64: {path.name}")
    commands = run("otool", "-l", path)
    paths = re.findall(r"cmd LC_RPATH\s+cmdsize \d+\s+path (.+) \(offset \d+\)", commands)
    require(len(paths) == commands.count("cmd LC_RPATH"), "unparsed rpath")
    ids = re.findall(r"cmd LC_ID_DYLIB\s+cmdsize \d+\s+name (.+) \(offset \d+\)", commands)
    lines = run("otool", "-L", path).splitlines()[1:]
    names = [line.strip().split(" (compatibility version ")[0] for line in lines]
    require(len(ids) == int(path.name != WORKER) and names[:len(ids)] == ids, "bad install ID")
    return dict(id=ids[0] if ids else None, loads=names[len(ids):], rpaths=paths)


def expand(name, parent, executable):
    root, _, rest = name.partition("/")
    if root in (LOADER, "@executable_path"):
        return (parent if root == LOADER else executable)/rest
    require(Path(name).is_absolute(), f"unsupported dependency path: {name}")
    return Path(name)


def resolve(name, parent, executable, roots, sdk):
    leaf = Path(name).name
    require(DYLIB.fullmatch(leaf), f"expected dylib: {name}")
    if name.startswith("@rpath/"):
        candidates = [root/name[7:] for root in roots]
        candidates.extend((sdk/"lib"/leaf, executable/leaf))
    else:
        candidates = [expand(name, parent, executable)]
    found = next((p for p in candidates if p.is_file()), None)
    require(found, f"unresolved dependency: {name}")
    if leaf.startswith(("libggml", "libllama", "libmtmd")):
        installed = sdk/"lib"/leaf
        require(installed.is_file() and read(installed) == read(found), f"SDK mismatch: {leaf}")
        return installed.resolve()
    return found.resolve()


def graph(worker, sdk):
    """Carry the dyld run-path stack down each edge and reject flat-name clashes."""
    pending = [(WORKER, worker.resolve(), [])]
    files = {}
    while pending:
        name, path, inherited = pending.pop()
        if name in files:
            require(files[name][0] == path, f"conflicting dependency: {name}")
            continue
        info = inspect(path)
        files[name] = path, info
        roots = [expand(p, path.parent, worker.parent) for p in info["rpaths"]] + inherited
        for load in info["loads"]:
            if not system(load):
                target = resolve(load, path.parent, worker.parent, roots, sdk)
                pending.append((Path(load).name, target, roots))
    return files


def redact_sources(path):
    """Only touch __FILE__ strings in __TEXT,__cstring, preserving suffix offsets."""
    commands = run("otool", "-l", path)
    section = re.search(r"sectname __cstring\s+segname __TEXT\s+addr \S+\s+"
                        r"size (\S+)\s+offset (\d+)", commands)
    if section:
        start = int(section[2])
        end = start + int(section[1], 0)
        data = bytearray(path.read_bytes())
        source = rb"(?:^|(?<=\x00))(/[^\x00\n]+/)[^/\x00\n]+\.(?:c|cc|cpp|m|mm|h|hpp)\x00"
        for match in re.finditer(source, data[start:end]):
            data[start+match.start(1):start+match.end(1)] = b"_" * len(match[1])
        path.write_bytes(data)


def stage(path, original, info):
    path.write_bytes(read(original))
    path.chmod(0o755)
    args = ["-id", f"{LOADER}/{path.name}"] if info["id"] else []
    for name in info["loads"]:
        if not system(name):
            args.extend(["-change", name, f"{LOADER}/{Path(name).name}"])
    for root in info["rpaths"]:
        if root != LOADER:
            args.extend(["-delete_rpath", root])
    if LOADER not in info["rpaths"]:
        args.extend(["-add_rpath", LOADER])
    if args:
        run("install_name_tool", *args, path)
    redact_sources(path)
    run("codesign", "--force", "--sign", "-", "--timestamp=none", "--identifier", path.name, path)


def audit(directory, names, llama, build_dirs=()):
    require(re.fullmatch("[a-f0-9]{40}", llama["commit"]) and
            re.fullmatch(r"[\w.+-]+", llama["version"]) and set(llama) == {"commit", "version"},
            "invalid SDK provenance")
    require(WORKER in names and all(any(n.startswith(f"lib{family}.") for n in names)
                                    for family in FAMILIES), "missing runtime component")
    forbidden = LOCAL + tuple((str(p.resolve()) + "/").encode() for p in build_dirs)
    entries = {}
    for name in sorted(names):
        path = directory/name
        data = read(path)
        require(not any(prefix in data for prefix in forbidden), f"embedded local path in {name}")
        run("codesign", "--verify", "--strict", path)
        info = inspect(path)
        expected_id = None if name == WORKER else f"{LOADER}/{name}"
        require(info["id"] == expected_id and info["rpaths"] == [LOADER], f"bad ID or rpath: {name}")
        for load in info["loads"]:
            if not system(load):
                leaf = Path(load).name
                require(load == f"{LOADER}/{leaf}" and leaf in names and DYLIB.fullmatch(leaf),
                        f"non-local or missing dependency: {load}")
        entries[name] = dict(sha256=digest(data), **info)
    pending = [WORKER]
    reachable = set()
    while pending:
        name = pending.pop()
        if name not in reachable:
            reachable.add(name)
            pending.extend(Path(load).name for load in entries[name]["loads"] if not system(load))
    require(reachable == set(names), "unreferenced library in bundle")
    return dict(schema=1, platform="macos-arm64", llama_cpp=llama, files=entries)


def package(worker, sdk, source):
    llama = provenance(sdk, source)
    files = graph(worker, sdk)
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        for name, (original, info) in files.items():
            stage(root/name, original, info)
        manifest = audit(root, files, llama, (worker.parent, sdk, source, root))
        return archive({MANIFEST: encode(manifest), **{name: read(root/name) for name in files}})


def probe(root, gguf):
    def model(path):
        return dict(pack_path=str(path), sha256=digest(read(path)))

    (root/"sum.onnx").write_bytes(SUM)
    (root/"sub.onnx").write_bytes(SUB)
    requests = [dict(op="probe_capabilities"), dict(op="self_test"),
                dict(op="onnx_score", id="single", **model(root/"sum.onnx"), features=[1, 2, 0.125]),
                dict(op="onnx_score", id="multi", **model(root/"sub.onnx"), tensors=[
                    dict(name="y", shape=[1, 2], data=[2, 5]),
                    dict(name="x", shape=[1, 2], data=[5, 1])])]
    if gguf:
        requests.extend([dict(op="load_model", backend="metal", context_size=512, **model(gguf.resolve())),
                         dict(op="infer_stream", board_sha256="a"*64, prompt="Once upon a time",
                              grammar=r'root ::= "{\"ok\":true}"', max_tokens=24)])
    requests.append(dict(op="shutdown"))
    # shutdown and EOF both cancel an outstanding inference. Wait for each
    # terminal event before sending the next request, including shutdown.
    events = []
    tokens = []
    expected = {"probe_capabilities": "capabilities", "onnx_score": "score",
                "load_model": "loaded", "infer_stream": "done"}
    with subprocess.Popen([root/WORKER, "--sandbox"], env={}, cwd=root, stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, stderr=subprocess.DEVNULL) as proc:
        watchdog = threading.Timer(120, proc.kill)
        watchdog.start()
        try:
            for req in requests:
                op = req["op"]
                request = dict(protocol_version=1, id=op) | req
                proc.stdin.write(encode(request) + b"\n")
                proc.stdin.flush()
                while True:
                    reply = json.loads(proc.stdout.readline(1 << 20))
                    require(reply["protocol_version"] == 1 and reply["id"] == request["id"],
                            "mismatched worker reply")
                    if op == "infer_stream" and reply["event"] == "token":
                        tokens.append(reply["token"])
                        continue
                    require(reply["event"] == expected.get(op, op), f"unexpected reply to {op}")
                    events.append(reply)
                    break
            require(not proc.stdout.read(1) and proc.wait() == 0, "unclean worker shutdown")
        finally:
            watchdog.cancel()
            if proc.poll() is None:
                proc.kill()
    caps, test, single, multi = events[:4]
    require(all(r["fixture"] is False and r["sandbox_enforced"] is True for r in (caps, test))
            and test["runtime_ok"] is True
            and all(test.get(k) is False for k in ("model_loaded", "grounded_json", "missing_input_refused"))
            and all(caps[k] is True for k in ("llamacpp", "mtmd", "onnxruntime"))
            and isinstance(caps["devices"], list) and {"metal", "cpu"} <= set(caps["devices"]), "worker self-test failed")
    require(single["score"] == 3.125 and multi["score"] == 3 and multi["scores"] == [3, -4],
            "incorrect ONNX results")
    result = dict(capabilities=caps, self_test=test, onnx_score=dict(single=single, multi=multi))
    if gguf:
        output = "".join(tokens)
        require(events[4]["backend"] == "metal" and events[5]["cancelled"] is False
                and output == '{"ok":true}', "Metal inference failed")
        result["metal"] = dict(loaded=events[4], gguf_sha256=requests[4]["sha256"],
                               output=output, generated_tokens=events[5]["generated_tokens"])
    return result


def verify(raw, expected_sha256, gguf=None):
    require(digest(raw) == expected_sha256, "untrusted archive digest")
    with tempfile.TemporaryDirectory() as tmp, zipfile.ZipFile(io.BytesIO(raw)) as z:
        root = Path(tmp)
        names = z.namelist()
        require(len(names) <= 256 and len(set(n.casefold() for n in names)) == len(names)
                and MANIFEST in names and WORKER in names
                and all(n in (WORKER, MANIFEST) or DYLIB.fullmatch(n) for n in names)
                and sum(i.file_size for i in z.infolist()) <= len(raw), "invalid ZIP members")
        files = {n: z.read(n) for n in names}
        require(archive(files) == raw, "non-canonical ZIP")
        body = files.pop(MANIFEST)
        manifest = json.loads(body)
        require(set(files) == set(manifest["files"]), "manifest file list mismatch")
        for name, data in files.items():
            require(digest(data) == manifest["files"][name]["sha256"], f"digest mismatch: {name}")
            (root/name).write_bytes(data)
        (root/WORKER).chmod(0o755)
        require(encode(audit(root, files, manifest["llama_cpp"])) == body, "manifest audit mismatch")
        return dict(archive_sha256=expected_sha256, manifest=manifest, codesign_strict=True,
                    dyld_environment={}, probes=probe(root, gguf))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--output", type=Path)
    mode.add_argument("--verify-archive", type=Path)
    parser.add_argument("--worker", type=Path)
    parser.add_argument("--sdk", type=Path)
    parser.add_argument("--source", type=Path, help="llama.cpp checkout (default SDK path plus -src)")
    parser.add_argument("--expected-sha256", help="trusted digest required before archive execution")
    parser.add_argument("--compare-archive", type=Path, help="require a second identical build")
    parser.add_argument("--gguf", type=Path, help="also run Metal inference with this small trusted model")
    args = parser.parse_args(argv)
    if args.output:
        if not args.worker or not args.sdk or args.gguf or args.compare_archive or args.expected_sha256:
            parser.error("build requires --worker and --sdk and accepts no verification options")
        sdk = args.sdk.resolve()
        raw = package(args.worker.resolve(), sdk, args.source or Path(str(sdk) + "-src"))
        args.output.write_bytes(raw)
        print(digest(raw))
    else:
        if not args.expected_sha256 or args.worker or args.sdk or args.source:
            parser.error("verification requires --expected-sha256 and accepts no build options")
        raw = read(args.verify_archive)
        if args.compare_archive:
            other = read(args.compare_archive)
            require(other == raw, "builds differ")
        report = verify(raw, args.expected_sha256, args.gguf)
        if args.compare_archive:
            report.update(second_archive_sha256=digest(other), byte_identical=True)
        report.update(cpu=run("sysctl", "-n", "machdep.cpu.brand_string").strip(), macos=platform.mac_ver()[0])
        print(json.dumps(report, indent=2, sort_keys=True))


if __name__ == "__main__":
    main()
