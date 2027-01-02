#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Fetch, build, and run competing autorouters for the cross-router benchmark.

Usage:
  python3 tools/other_routers.py update DIR [--only freerouting,fastroute,gpuroute,...]
      [--releases] [--gpuroute-backend cpu|hip]
  python3 tools/bench.py --demos --route-timeout 1200 --router build/hyperroute --others DIR/routers.json

`update` never pins a version. Source routers use the tip of their default branch unless
`--releases` selects the newest vX.Y.Z release tag. Freerouting uses its newest release jar
(pre-releases are skipped). Each router is built in DIR, and DIR/routers.json records its
command template, version, backend, and binary SHA-256 for bench.py provenance.

Sub-commands:
  update DIR          Fetch and build external routers and write DIR/routers.json.
  run-gpuroute        Run the out-of-process gpuroute export -> route -> import pipeline.
  gpuroute-stage      Execute one KiCad 10 shimmed gpuroute export or import stage.
  run-topola          Run Topola headlessly with timeout and crash/build outcome provenance.
  run-gridless        Run GridLess headlessly with timeout and crash/build outcome provenance.
  run-kelvin          Run Kelvin headlessly on private copies with blocked network and rule checks.
"""
import argparse
import datetime
import glob
import hashlib
import importlib
import json
import os
import re
import runpy
import shutil
import sys
import tempfile
import time
import urllib.request
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))

sys.path.insert(0, HERE)
from kicad_roundtrip import (  # noqa: E402
    _gpuroute_library_matches_backend,
    _pcbnew,
    diagnose_java_error,
    file_sha256,
    normalize_gpuroute_provenance,
    quote_arg,
    run_hidden,
    run_tree,
    sanitize_provenance_command,
    sanitize_provenance_path,
)

GPUROUTE_BACKENDS = ("cpu", "hip")
GPUROUTE_OPTIN_LABELS = {"gpuroute-hip": ("gpuroute", "hip")}

OUTCOME_OK = "ok"
OUTCOME_PARTIAL = "partial"
OUTCOME_BUILD_FAILURE = "build_failure"
OUTCOME_UNAVAILABLE = "unavailable"
OUTCOME_NETWORK_BLOCK_UNAVAILABLE = "network_block_unavailable"
OUTCOME_CRASH = "crash"
OUTCOME_TIME_LIMIT = "time_limit"
OUTCOME_NO_OUTPUT = "no_output"
OUTCOME_RULE_CHANGED = "rule_changed"
OUTCOME_SOURCE_MUTATED = "source_mutated"
OUTCOME_DRC_FAILED = "drc_failed"
KNOWN_OUTCOMES = (
    OUTCOME_OK,
    OUTCOME_PARTIAL,
    OUTCOME_BUILD_FAILURE,
    OUTCOME_UNAVAILABLE,
    OUTCOME_NETWORK_BLOCK_UNAVAILABLE,
    OUTCOME_CRASH,
    OUTCOME_TIME_LIMIT,
    OUTCOME_NO_OUTPUT,
    OUTCOME_RULE_CHANGED,
    OUTCOME_SOURCE_MUTATED,
    OUTCOME_DRC_FAILED,
)


def _gpuroute_lib_name(backend="cpu"):
    if backend == "hip":
        return "libgpuroute_hip.so"
    ext = ".dll" if sys.platform == "win32" else (".dylib" if sys.platform == "darwin" else ".so")
    return "libgpuroute_cpu" + ext


def _gpuroute_build_cmd(backend="cpu"):
    if backend not in GPUROUTE_BACKENDS:
        raise ValueError(f"unsupported gpuroute backend: {backend!r}")
    if backend == "hip":
        script = (
            "import os, sys; "
            "sys.path.insert(0, os.getcwd()); "
            "os.environ['GPUROUTE_BUILD'] = os.path.join(os.getcwd(), 'build'); "
            "import gpuroute.core as c, gpuroute.gpu as g; "
            "print(c.build_cpu()); print(g.build_gpu('hip'))"
        )
    else:
        script = (
            "import os, sys; "
            "sys.path.insert(0, os.getcwd()); "
            "os.environ['GPUROUTE_BUILD'] = os.path.join(os.getcwd(), 'build'); "
            "import gpuroute.core as c; "
            "print(c.build_cpu())"
        )
    return [sys.executable, "-c", script]


# label: repository, build steps, backend, and run template. Templates use bench.py placeholders
# ({dsn} {ses} {pcb} {pcb_out} {report} {time_limit}) plus {dir}, {tools}, {python}, {java},
# {jar}, and {backend}.
ROUTERS = {
    "freerouting": {
        "repo": "https://github.com/freerouting/freerouting.git",
        "jar": "https://github.com/freerouting/freerouting/releases/download/{tag}/freerouting-{version}.jar",
        "backend": "jvm",
        "template": "{java} -jar {jar} -de {dsn} -do {ses} --gui.enabled=false -da --router.max_threads=0",
        "licence": "GPL-3.0",
    },
    "fastroute": {
        "repo": "https://github.com/parisxmas/fastroute.git",
        "build": ["cargo", "build", "--release", "-p", "fastroute"],
        "backend": "cpu",
        "template": "{dir}/target/release/fastroute -de {dsn} -do {ses} --max-time={time_limit}",
        "licence": "GPL-3.0",
    },
    "autoroute": {
        "repo": "https://github.com/pingpongshow/AutoRoute.git",
        "build": ["cargo", "build", "--release", "-p", "autoroute-cli"],
        "backend": "cpu",
        "template": "{dir}/target/release/autoroute {dsn} -o {ses}",
        "licence": "MIT",
    },
    "krt": {
        "repo": "https://github.com/drandyhaas/KiCadRoutingTools.git",
        "build": [sys.executable, "build_router.py", "--from-source"],
        "python_deps": ["numpy", "scipy", "shapely"],
        "backend": "cpu",
        "template": "{python} {dir}/py_router/autoroute.py {pcb} {pcb_out}",
        "licence": "MIT",
    },
    # A Rust engine driven by a Python bridge that reads and writes the board through pcbnew.
    # The bridge has no time limit of its own and writes the board only when it has finished.
    "pcb-routing": {
        "repo": "https://github.com/9thAxis/pcb-routing.git",
        "build": ["cargo", "build", "--release"],
        "python_deps": ["pcbnew"],
        "backend": "cpu",
        "template": "{python} {dir}/tools/kicad_route.py {pcb} -o {pcb_out} --engine {dir}/target/release/pcb-routing",
        "licence": "MIT OR Apache-2.0",
    },
    # tscircuit's autorouter is a JavaScript library that reads SimpleRouteJson, not Specctra:
    # tools/tscircuit_bridge.py converts both ways and runs it under Node.
    "tscircuit": {
        "repo": "https://github.com/tscircuit/tscircuit-autorouter.git",
        "npm": "@tscircuit/capacity-autorouter",
        "backend": "node",
        "template": "{python} {tools}/tscircuit_bridge.py route {dsn} {ses} --autorouter {dir} --time-limit {time_limit}",
        "licence": "MIT",
    },
}

# A C++20 router that reads and writes .kicad_pcb directly. Built for CPU only with CMake
# presets; tests, Python module, and -Werror stay off.
TRACEMAKER_PRESET = "macos-cpu" if sys.platform == "darwin" else "cpu-only"
ROUTERS["tracemaker"] = {
    "repo": "https://github.com/DingoOz/TraceMaker.git",
    "build": [
        ["cmake", "--preset", TRACEMAKER_PRESET, "-B", "build/kr", "-DCMAKE_BUILD_TYPE=Release",
         "-DTM_BUILD_TESTS=OFF", "-DTM_BUILD_PYTHON=OFF", "-DTM_WERROR=OFF"],
        ["cmake", "--build", "build/kr", "--target", "tracemaker"],
    ],
    "backend": "cpu",
    "template": "{dir}/build/kr/src/app/tracemaker route {pcb} -o {pcb_out} --time-total {time_limit}",
    "licence": "GPL-3.0",
}

# A PathFinder router with C++/CUDA/ROCm cores and a Python KiCad JSON export/import bridge.
# Defaults to its deterministic CPU core; opt-in ROCm HIP builds libgpuroute_hip.so on request.
ROUTERS["gpuroute"] = {
    "repo": "https://github.com/mikehoyer/gpuroute.git",
    "build": _gpuroute_build_cmd("cpu"),
    "python_deps": ["numpy", "pcbnew"],
    "backend": "cpu",
    "template": (
        "{python} {tools}/other_routers.py run-gpuroute "
        "--gpuroute-dir {dir} --backend {backend} "
        "--time-limit {time_limit} --provenance {report} {pcb} {pcb_out}"
    ),
    "licence": "MIT",
}

# A Rust topological (rubberband) router reading Specctra DSN and writing SES headlessly.
ROUTERS["topola"] = {
    "repo": "https://codeberg.org/topola/topola.git",
    "mirrors": ["https://github.com/mikwielgus/topola.git"],
    "build": ["cargo", "build", "--release", "-p", "topola-cli"],
    "backend": "cpu",
    "template": (
        "{python} {tools}/other_routers.py run-topola "
        "--topola-dir {dir} --time-limit {time_limit} "
        "--provenance {report} {dsn} {ses}"
    ),
    "licence": "MIT",
}

# A Rust gridless topological autorouter reading and writing KiCad 10 .kicad_pcb files.
ROUTERS["gridless"] = {
    "repo": "https://github.com/bat654321/GridLess.git",
    "build": ["cargo", "build", "--release", "-p", "gridless-cli"],
    "backend": "cpu",
    "template": (
        "{python} {tools}/other_routers.py run-gridless "
        "--gridless-dir {dir} --time-limit {time_limit} "
        "--provenance {report} {pcb} {pcb_out}"
    ),
    "licence": "MIT",
}

# Kelvin (Rust KiCad 10 design tool and autorouter), kept strictly outside the engine and plugins.
ROUTERS["kelvin"] = {
    "repo": "https://github.com/hridaya423/kelvin.git",
    "build": ["cargo", "build", "--release", "-p", "kelvin-cli", "--bin", "kelvin"],
    "backend": "cpu",
    "template": (
        "{python} {tools}/other_routers.py run-kelvin "
        "--kelvin-dir {dir} --time-limit {time_limit} "
        "--provenance {report} {pcb} {pcb_out}"
    ),
    "licence": "GPL-3.0-or-later",
}

# Modules that come with an application, not from pip: what to tell the user instead.
NOT_FROM_PIP = {"pcbnew": "run this script with the Python that has KiCad's pcbnew module"}

RELEASE = re.compile(r"^v?(\d+)\.(\d+)\.(\d+)$")


def latest_release(tags):
    """The newest vX.Y.Z tag (pre-releases such as v2.0.0-rc1 are skipped), or None."""
    best = None
    for t in tags:
        m = RELEASE.match(t)
        if m:
            key = tuple(int(x) for x in m.groups())
            if best is None or key > best[0]:
                best = (key, t)
    return best[1] if best else None


def run(cmd, cwd=None):
    proc = run_hidden(cmd, cwd=cwd, capture_output=True, text=True)
    if proc.returncode != 0:
        raise RuntimeError(f"{' '.join(cmd)} failed ({proc.returncode}): {(proc.stderr or proc.stdout)[-1500:]}")
    return proc.stdout


def remote_tags(repo, runner=run):
    out = runner(["git", "ls-remote", "--tags", "--refs", repo])
    return [line.split("refs/tags/", 1)[1] for line in out.splitlines() if "refs/tags/" in line]


def checkout(repo, path, tag, runner=run):
    """Clone or update `path` and check out `tag` (or the remote default branch's tip if None).
    Returns the short commit."""
    if not os.path.isdir(os.path.join(path, ".git")):
        runner(["git", "clone", "--quiet", repo, path])
    else:
        runner(["git", "-C", path, "remote", "set-url", "origin", repo])
    runner(["git", "-C", path, "fetch", "--quiet", "--force", "--tags", "origin"])
    if tag is None:
        runner(["git", "-C", path, "remote", "set-head", "origin", "--auto"])
    runner(["git", "-C", path, "checkout", "--quiet", "--force", "--detach", tag or "origin/HEAD"])
    return runner(["git", "-C", path, "rev-parse", "--short", "HEAD"]).strip()


def java_version(java, runner=run):
    try:
        proc = run_hidden([java, "-version"], capture_output=True, text=True)
    except OSError:
        return None
    m = re.search(r'version "(\d+)', proc.stderr + proc.stdout)
    return int(m.group(1)) if m else None


def find_java():
    """$KR_JAVA if set, else the newest JDK under /usr/lib/jvm or on PATH, else `java`."""
    if os.environ.get("KR_JAVA"):
        return os.environ["KR_JAVA"]
    best = (0, "java")
    candidates = list(glob.glob("/usr/lib/jvm/*/bin/java"))
    on_path = shutil.which("java")
    if on_path and on_path not in candidates:
        candidates.append(on_path)
    for path in candidates:
        v = java_version(path)
        if v and v > best[0]:
            best = (v, path)
    return best[1]


def jar_required_java(jar_path):
    """Read the class version of the entry point. The jar can contain optional classes for newer Java versions."""
    try:
        with zipfile.ZipFile(jar_path) as jar:
            manifest = jar.read("META-INF/MANIFEST.MF").replace(b"\r\n", b"\n").replace(b"\n ", b"")
            main = re.search(rb"(?im)^Main-Class: *([^\n]+)", manifest)
            if not main:
                return None
            name = main[1].decode("utf-8").strip().replace(".", "/") + ".class"
            with jar.open(name) as entry:
                header = entry.read(8)
    except (OSError, KeyError, UnicodeError, zipfile.BadZipFile):
        return None
    if len(header) == 8 and header[:4] == b"\xca\xfe\xba\xbe":
        major = int.from_bytes(header[6:], "big")
        if major >= 45:
            return major - 44
    return None


def java_version_error(java, jar_path):
    """Check the Java version before the first board."""
    required = jar_required_java(jar_path)
    if required is None:
        return None
    installed = java_version(java)
    name = os.path.basename(jar_path)
    if installed is None:
        return f"{name} requires Java {required}. Cannot get the version of {java!r}."
    if installed < required:
        return f"{name} requires Java {required}. The selected runtime is Java {installed} ({java})."
    return None


def download(url, dest):
    tmp = dest + ".part"
    with urllib.request.urlopen(url) as r, open(tmp, "wb") as f:
        shutil.copyfileobj(r, f)
    os.replace(tmp, dest)


def missing_python_deps(names):
    missing = []
    for n in names:
        try:
            __import__(n)
        except ImportError:
            missing.append(n)
    return missing


def router_binary_path(label, path, backend="cpu", jar=None):
    """Expected binary, jar, or native library path for a built external router."""
    exe = ".exe" if os.name == "nt" else ""
    if label == "freerouting":
        return jar
    if label == "fastroute":
        return os.path.join(path, "target", "release", "fastroute" + exe)
    if label == "autoroute":
        return os.path.join(path, "target", "release", "autoroute" + exe)
    if label == "pcb-routing":
        return os.path.join(path, "target", "release", "pcb-routing" + exe)
    if label == "krt":
        return os.path.join(path, "py_router", "autoroute.py")
    if label == "tscircuit":
        return os.path.join(path, "node_modules", "@tscircuit", "capacity-autorouter", "package.json")
    if label == "tracemaker":
        return os.path.join(path, "build", "kr", "src", "app", "tracemaker")
    if label == "gpuroute":
        return os.path.join(path, "build", _gpuroute_lib_name(backend))
    if label == "topola":
        return os.path.join(path, "target", "release", "topola" + exe)
    if label == "gridless":
        return os.path.join(path, "target", "release", "gridless" + exe)
    if label == "kelvin":
        return os.path.join(path, "target", "release", "kelvin" + exe)
    return None


def _expand_template(template, path, backend="cpu"):
    out = re.sub(r"\{dir\}(\S*)", lambda m: quote_arg(path + m.group(1)), template)
    out = re.sub(r"\{tools\}(\S*)", lambda m: quote_arg(HERE + m.group(1)), out)
    out = out.replace("{python}", quote_arg(sys.executable))
    out = out.replace("{backend}", quote_arg(backend))
    return out


def _resolve_repo_and_tags(spec, runner):
    """Return (repo_url, tags, mirror_used) trying primary repo then configured mirrors."""
    candidates = [spec["repo"], *spec.get("mirrors", [])]
    last_err = None
    for idx, url in enumerate(candidates):
        try:
            tags = remote_tags(url, runner)
            return url, tags, (url.removesuffix(".git") if idx > 0 else None)
        except RuntimeError as e:
            last_err = e
    raise last_err


def update_one(label, spec, root, runner=run, fetch=download, releases=False,
               backend=None, entry_label=None):
    """Bring one router to its latest version. Returns its manifest entry."""
    chosen_backend = backend or spec.get("backend", "cpu")
    if label == "gpuroute" and chosen_backend not in GPUROUTE_BACKENDS:
        raise ValueError(f"gpuroute: unsupported backend {chosen_backend!r} (expected cpu or hip)")
    repo_url, tags, mirror_used = _resolve_repo_and_tags(spec, runner)
    tag = latest_release(tags)
    out_label = entry_label or label
    entry = {
        "label": out_label,
        "source": spec["repo"].removesuffix(".git"),
        "licence": spec["licence"],
        "backend": chosen_backend,
        "requested_backend": chosen_backend,
    }
    if mirror_used:
        entry["mirror_used"] = mirror_used
    if "jar" in spec:  # released as a jar only
        if tag is None:
            raise RuntimeError(f"{label}: no release tag found")
        version = tag.lstrip("v")
        jar = os.path.join(root, f"{label}-{version}.jar")
        if not os.path.exists(jar):
            fetch(spec["jar"].format(tag=tag, version=version), jar)
        java = find_java()
        java_err = java_version_error(java, jar)
        if java_err:
            raise RuntimeError(java_err)
        entry.update(
            version=version,
            commit=None,
            jar=jar,
            java=java,
            binary_path=jar,
            binary_sha256=file_sha256(jar),
        )
        entry["template"] = spec["template"].replace("{java}", quote_arg(entry["java"])).replace("{jar}", quote_arg(jar))
        return entry
    if "npm" in spec:  # the newest release on npm, installed in a folder of its own
        path = os.path.join(root, label)
        os.makedirs(path, exist_ok=True)
        if not os.path.exists(os.path.join(path, "package.json")):
            with open(os.path.join(path, "package.json"), "w", encoding="utf-8") as f:
                json.dump({"name": "kr-other-router-" + label, "private": True}, f)
        npm = shutil.which("npm") or "npm"  # npm.cmd on Windows
        runner([npm, "install", "--no-audit", "--no-fund", spec["npm"] + "@latest"], cwd=path)
        pkg_json = os.path.join(path, "node_modules", *spec["npm"].split("/"), "package.json")
        with open(pkg_json, encoding="utf-8") as f:
            version = json.load(f)["version"]
        entry.update(
            version=version,
            commit=None,
            binary_path=pkg_json,
            binary_sha256=file_sha256(pkg_json),
            template=_expand_template(spec["template"], path, chosen_backend),
        )
        return entry
    path = os.path.join(root, label)
    if not releases:
        tag = None
    commit = checkout(repo_url, path, tag, runner)
    missing = missing_python_deps(spec.get("python_deps", []))
    if missing:
        hints = [NOT_FROM_PIP[m] for m in missing if m in NOT_FROM_PIP]
        pip = [m for m in missing if m not in NOT_FROM_PIP]
        if pip:
            hints.append(f"install the Python packages {', '.join(pip)} first")
        raise RuntimeError(f"{out_label}: {'; '.join(hints)}")
    build = _gpuroute_build_cmd(chosen_backend) if label == "gpuroute" else spec["build"]
    # One command, or several run in turn (configure, then build).
    for step in build if isinstance(build[0], list) else [build]:
        runner(step, cwd=path)
    if tag:
        version = tag.lstrip("v")
    else:  # e.g. v0.1.14-12-g368a815: twelve commits after the v0.1.14 release
        described = runner(["git", "-C", path, "describe", "--tags", "--always"]).strip()
        version = f"tip {described}" if described and described != commit else f"tip ({commit})"
    binary = router_binary_path(label, path, backend=chosen_backend)
    entry.update(
        version=version,
        commit=commit,
        binary_path=binary,
        binary_sha256=file_sha256(binary),
        template=_expand_template(spec["template"], path, chosen_backend),
    )
    return entry


def update(root, only=None, runner=run, fetch=download, releases=False, gpuroute_backend="cpu"):
    if gpuroute_backend not in GPUROUTE_BACKENDS:
        raise ValueError(f"unsupported gpuroute backend: {gpuroute_backend!r}")
    os.makedirs(root, exist_ok=True)
    root = os.path.abspath(root)
    manifest = {
        "updated": datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds"),
        "routers": [],
        "failed": {},
        "outcomes": {},
    }
    targets = []
    seen_labels = set()
    for label, spec in ROUTERS.items():
        if only and label not in only:
            continue
        if label == "gpuroute" and gpuroute_backend == "hip":
            targets.append(("gpuroute", "gpuroute-hip", "hip"))
            seen_labels.add("gpuroute-hip")
        else:
            targets.append((label, label, spec.get("backend", "cpu")))
            seen_labels.add(label)
    if only:
        for opt_label, (base_label, opt_backend) in GPUROUTE_OPTIN_LABELS.items():
            if opt_label in only and opt_label not in seen_labels:
                targets.append((base_label, opt_label, opt_backend))
                seen_labels.add(opt_label)
    for base_label, entry_label, backend in targets:
        try:
            entry = update_one(
                base_label, ROUTERS[base_label], root, runner, fetch, releases,
                backend=backend, entry_label=entry_label,
            )
            manifest["routers"].append(entry)
            manifest["outcomes"][entry_label] = {
                "outcome": OUTCOME_OK,
                "stage": "build",
            }
            print(f"{entry_label}: {entry['version']} [{entry['backend']}]", file=sys.stderr)
        except (RuntimeError, OSError, ValueError) as e:
            msg = str(e)[-500:]
            manifest["failed"][entry_label] = msg
            manifest["outcomes"][entry_label] = {
                "outcome": OUTCOME_BUILD_FAILURE,
                "stage": "build",
                "error": msg,
            }
            print(f"{entry_label}: FAILED {e}", file=sys.stderr)
    path = os.path.join(root, "routers.json")
    with open(path, "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=1)
    return path, manifest


def load_manifest_entries(path, time_limit):
    """Read manifest entries with metadata for bench.py."""
    with open(path, encoding="utf-8") as f:
        manifest = json.load(f)
    out = []
    for r in manifest["routers"]:
        version = r["version"] + (f" ({r['commit']})" if r.get("commit") and r["commit"] not in r["version"] else "")
        out.append({
            "label": r["label"],
            "spec": r["template"].replace("{time_limit}", str(int(time_limit))),
            "version": version,
            "backend": r.get("backend"),
            "requested_backend": r.get("requested_backend") or r.get("backend"),
            "binary_path": r.get("binary_path"),
            "binary_sha256": r.get("binary_sha256"),
            "source": r.get("source"),
            "licence": r.get("licence"),
            "commit": r.get("commit"),
        })
    return out


def load_manifest(path, time_limit):
    """[(label, router spec for bench.py, version)] from a manifest written by `update`."""
    return [(e["label"], e["spec"], e["version"]) for e in load_manifest_entries(path, time_limit)]


# ---- KiCad 10 compatibility shims and out-of-process gpuroute runner ----

def _wrap_none_to_zero(cls, name):
    orig = getattr(cls, name, None)
    if orig is None or getattr(orig, "_kr_none_to_zero", False):
        return False

    def wrapped(self, *args, **kwargs):
        val = orig(self, *args, **kwargs)
        return 0 if val is None else val

    wrapped._kr_none_to_zero = True
    setattr(cls, name, wrapped)
    return True


def apply_kicad10_shims(pcbnew_mod):
    """Apply KiCad 10 compatibility shims to a loaded pcbnew module for gpuroute scripts.

    Returns the sorted list of shim identifiers that were installed.
    """
    applied = []
    zone_cls = getattr(pcbnew_mod, "ZONE", None)
    if zone_cls is not None:
        if not hasattr(zone_cls, "GetDoNotAllowCopperPour") and hasattr(zone_cls, "GetDoNotAllowZoneFills"):
            zone_cls.GetDoNotAllowCopperPour = zone_cls.GetDoNotAllowZoneFills
            applied.append("kicad10_zone_get_do_not_allow_zone_fills")
        if not hasattr(zone_cls, "SetDoNotAllowCopperPour") and hasattr(zone_cls, "SetDoNotAllowZoneFills"):
            zone_cls.SetDoNotAllowCopperPour = zone_cls.SetDoNotAllowZoneFills
            applied.append("kicad10_zone_set_do_not_allow_zone_fills")
    pad_cls = getattr(pcbnew_mod, "PAD", None)
    if pad_cls is not None and not hasattr(pad_cls, "GetZoneConnection") and hasattr(pad_cls, "GetLocalZoneConnection"):
        pad_cls.GetZoneConnection = pad_cls.GetLocalZoneConnection
        applied.append("kicad10_pad_get_local_zone_connection")
    fp_cls = getattr(pcbnew_mod, "FOOTPRINT", None)
    if fp_cls is not None and not hasattr(fp_cls, "GetZoneConnection") and hasattr(fp_cls, "GetLocalZoneConnection"):
        fp_cls.GetZoneConnection = fp_cls.GetLocalZoneConnection
        applied.append("kicad10_footprint_get_local_zone_connection")
    none_wrapped = False
    if pad_cls is not None:
        for attr in ("GetLocalClearance", "GetLocalClearanceOverrides", "GetSolderMaskExpansion"):
            none_wrapped = _wrap_none_to_zero(pad_cls, attr) or none_wrapped
    if zone_cls is not None:
        none_wrapped = _wrap_none_to_zero(zone_cls, "GetLocalClearance") or none_wrapped
    if none_wrapped:
        applied.append("kicad10_null_clearance_to_zero")
    board_cls = getattr(pcbnew_mod, "BOARD", None)
    if board_cls is not None and hasattr(board_cls, "GetBoardPolygonOutlines"):
        orig_outline = board_cls.GetBoardPolygonOutlines
        if not getattr(orig_outline, "_kr_outline_compat", False):
            def _compat_outline(self, *args, **kwargs):
                if len(args) == 1 and not kwargs:
                    try:
                        return orig_outline(self, args[0])
                    except TypeError:
                        return orig_outline(self, args[0], False)
                return orig_outline(self, *args, **kwargs)

            _compat_outline._kr_outline_compat = True
            board_cls.GetBoardPolygonOutlines = _compat_outline
            applied.append("kicad10_board_outline_infer_arg")
    return sorted(applied)


def _run_gpuroute_script(gpuroute_dir, module_name, fallback_rel, prog_name, stage_args):
    gpuroute_dir = os.path.abspath(gpuroute_dir)
    if gpuroute_dir not in sys.path:
        sys.path.insert(0, gpuroute_dir)
    saved_argv = list(sys.argv)
    sys.argv = [prog_name] + list(stage_args)
    try:
        try:
            mod = importlib.import_module(module_name)
        except ModuleNotFoundError:
            script = os.path.join(gpuroute_dir, *fallback_rel)
            if not os.path.isfile(script):
                raise
            runpy.run_path(script, run_name="__main__")
            return 0
        rc = mod.main()
        return 0 if rc is None else int(rc)
    finally:
        sys.argv = saved_argv


def gpuroute_stage(stage, gpuroute_dir, stage_args, shim_meta=None, pcbnew_loader=None):
    """Run one shimmed gpuroute KiCad stage (`export` or `import`) in-process."""
    pcbnew_mod = (pcbnew_loader or _pcbnew)()
    shims = apply_kicad10_shims(pcbnew_mod)
    if shim_meta:
        os.makedirs(os.path.dirname(os.path.abspath(shim_meta)), exist_ok=True)
        with open(shim_meta, "w", encoding="utf-8") as f:
            json.dump({"shims": shims}, f, indent=2)
    if stage == "export":
        return _run_gpuroute_script(
            gpuroute_dir, "gpuroute.kicad.export", ("kicad", "export.py"),
            "gpuroute-kicad-export", stage_args,
        )
    if stage == "import":
        return _run_gpuroute_script(
            gpuroute_dir, "gpuroute.kicad.import_solution", ("kicad", "import_solution.py"),
            "gpuroute-kicad-import", stage_args,
        )
    raise ValueError(f"unknown gpuroute stage: {stage!r}")


def _read_shim_meta(path):
    if not path or not os.path.isfile(path):
        return []
    try:
        with open(path, encoding="utf-8") as f:
            data = json.load(f)
        shims = data.get("shims")
        return list(shims) if isinstance(shims, list) else []
    except (OSError, ValueError):
        return []


def _write_json_atomic(path, payload):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(payload, f, indent=2)
    os.replace(tmp, path)


def _remaining_timeout(deadline):
    if deadline is None:
        return None
    return max(0.1, deadline - time.monotonic())


def _resolve_gpuroute_library(stats, gpuroute_dir, actual_backend):
    """Return (sanitized_path, sha256) for the verified backend library, or (None, None)."""
    if actual_backend not in GPUROUTE_BACKENDS:
        return None, None
    for key in ("library_path", "backend_library", "binary_path"):
        if key in stats:
            raw_path = stats[key]
            if not isinstance(raw_path, str) or not raw_path.strip():
                return None, None
            cand = raw_path.strip()
            if not os.path.isabs(cand):
                cand = os.path.join(gpuroute_dir, cand)
            if not _gpuroute_library_matches_backend(cand, actual_backend):
                return None, None
            if not os.path.isfile(cand):
                return None, None
            return sanitize_provenance_path(cand), file_sha256(cand)
    cand = router_binary_path("gpuroute", gpuroute_dir, backend=actual_backend)
    if cand and os.path.isfile(cand) and _gpuroute_library_matches_backend(cand, actual_backend):
        return sanitize_provenance_path(cand), file_sha256(cand)
    return None, None


def run_gpuroute(gpuroute_dir, pcb, pcb_out, backend="cpu", time_limit=None,
                 provenance_path=None, threads=None, stage_runner=None):
    """Run gpuroute out-of-process as export -> route -> import (--no-drc --no-fill).

    Always writes backend and stage provenance to `provenance_path` when supplied.
    Actual execution backend and library identity are recorded only from verified
    runtime evidence in `gpuroute-solution`; absent/unknown backends fail closed
    to `unknown` with library path/hash unset, and CPU fallback never retains HIP
    library fields.
    Zone refill and KiCad DRC run afterwards in bench.py / kicad_roundtrip.py.
    """
    if backend not in GPUROUTE_BACKENDS:
        raise ValueError(f"gpuroute: unsupported backend {backend!r}")
    gpuroute_dir = os.path.abspath(gpuroute_dir)
    runner = stage_runner or run_tree
    deadline = (time.monotonic() + float(time_limit)) if time_limit is not None else None
    work = tempfile.mkdtemp(prefix="kr-gpuroute-")
    replacements = ((work, "<work>"),)
    stages = []
    all_shims = []
    failed_stage = None
    resolved_backend = None
    backend_verified = False
    backend_verification_reason = None
    fallback_reason = None
    actual_binary_path = None
    actual_binary_sha256 = None
    solution_digest = None

    def record_shims(items):
        for name in items:
            if name not in all_shims:
                all_shims.append(name)

    def write_provenance():
        if not provenance_path:
            return
        payload = normalize_gpuroute_provenance(
            {
                "router": "gpuroute",
                "backend": resolved_backend if backend_verified else "unknown",
                "requested_backend": backend,
                "resolved_backend": resolved_backend,
                "backend_verified": backend_verified,
                "fallback_reason": fallback_reason,
                "backend_verification_reason": backend_verification_reason,
                "binary_path": actual_binary_path,
                "binary_sha256": actual_binary_sha256,
                "stages": stages,
                "failed_stage": failed_stage,
                "shims": list(all_shims),
                "format_downgrade": None,
                "zone_refill": "bench_kicad_pipeline",
            },
            requested_backend=backend,
            stage_report_status="ok",
        )
        if solution_digest:
            payload["solution_digest"] = solution_digest
        _write_json_atomic(provenance_path, payload)

    try:
        problem_json = os.path.join(work, "problem.json")
        solution_json = os.path.join(work, "solution.json")
        import_dir = os.path.join(work, "import_out")
        export_meta = os.path.join(work, "export_shims.json")
        import_meta = os.path.join(work, "import_shims.json")
        this_script = os.path.abspath(__file__)

        # Stage 1: KiCad 10 shimmed export to gpuroute problem.json.
        export_cmd = [
            sys.executable, this_script, "gpuroute-stage", "export",
            "--gpuroute-dir", gpuroute_dir, "--shim-meta", export_meta,
            "--", pcb, problem_json,
        ]
        t0 = time.perf_counter()
        code, out, err = runner(export_cmd, _remaining_timeout(deadline))
        dt = round(time.perf_counter() - t0, 3)
        shims = _read_shim_meta(export_meta)
        record_shims(shims)
        st = {
            "stage": "export",
            "command": sanitize_provenance_command(export_cmd, replacements),
            "exit_code": code,
            "timed_out": code is None,
            "seconds": dt,
            "shims": shims,
        }
        if code != 0 or not os.path.isfile(problem_json):
            st["error"] = ((err or out) or f"exit {code}")[-500:]
            stages.append(st)
            failed_stage = "export"
            backend_verification_reason = "export stage failed before routing"
            write_provenance()
            return 124 if code is None else (code or 1)
        stages.append(st)

        # Stage 2: out-of-process gpuroute PathFinder route.
        route_cmd = [sys.executable, "-m", "gpuroute.route", problem_json, solution_json, "--backend", backend]
        if threads is not None:
            route_cmd += ["--threads", str(int(threads))]
        route_env = dict(os.environ)
        prev_pp = route_env.get("PYTHONPATH", "")
        route_env["PYTHONPATH"] = gpuroute_dir if not prev_pp else (gpuroute_dir + os.pathsep + prev_pp)
        route_env["GPUROUTE_BUILD"] = os.path.join(gpuroute_dir, "build")
        t0 = time.perf_counter()
        code, out, err = runner(route_cmd, _remaining_timeout(deadline), env=route_env, cwd=gpuroute_dir)
        dt = round(time.perf_counter() - t0, 3)
        sol_ok = False
        if os.path.isfile(solution_json):
            try:
                with open(solution_json, encoding="utf-8") as f:
                    sol = json.load(f)
                if isinstance(sol, dict) and sol.get("format") == "gpuroute-solution":
                    sol_ok = True
                    stats = sol.get("stats")
                    if isinstance(stats, dict):
                        raw_backend = stats.get("backend")
                        norm_backend = raw_backend.strip().lower() if isinstance(raw_backend, str) else ""
                        if norm_backend in GPUROUTE_BACKENDS:
                            resolved_backend = norm_backend
                            backend_verified = True
                            actual_binary_path, actual_binary_sha256 = _resolve_gpuroute_library(
                                stats, gpuroute_dir, resolved_backend,
                            )
                            raw_reason = stats.get("fallback_reason")
                            if isinstance(raw_reason, str) and raw_reason.strip():
                                fallback_reason = raw_reason.strip()
                        elif raw_backend is None or (isinstance(raw_backend, str) and not raw_backend.strip()):
                            backend_verification_reason = "solution report omitted runtime backend"
                        else:
                            backend_verification_reason = f"unrecognized runtime backend {raw_backend!r}"
                    else:
                        backend_verification_reason = (
                            "solution report missing stats object"
                            if stats is None else "solution report stats is malformed"
                        )
                    if sol.get("digest"):
                        solution_digest = str(sol["digest"])
                else:
                    backend_verification_reason = "route stage did not produce a valid gpuroute-solution report"
            except (OSError, ValueError):
                sol_ok = False
                backend_verification_reason = "solution report malformed"
        else:
            backend_verification_reason = "solution report missing"
        st = {
            "stage": "route",
            "command": sanitize_provenance_command(route_cmd, replacements),
            "exit_code": code,
            "timed_out": code is None,
            "seconds": dt,
            "shims": [],
        }
        if not sol_ok:
            st["error"] = ((err or out) or f"exit {code}")[-500:]
            stages.append(st)
            failed_stage = "route"
            write_provenance()
            return 124 if code is None else (code or 1)
        route_exit = code
        stages.append(st)

        # Stage 3: KiCad 10 shimmed import with --no-drc --no-fill.
        import_cmd = [
            sys.executable, this_script, "gpuroute-stage", "import",
            "--gpuroute-dir", gpuroute_dir, "--shim-meta", import_meta,
            "--", pcb, solution_json, import_dir, "--no-drc", "--no-fill",
        ]
        t0 = time.perf_counter()
        code, out, err = runner(import_cmd, _remaining_timeout(deadline))
        dt = round(time.perf_counter() - t0, 3)
        shims = _read_shim_meta(import_meta)
        record_shims(shims)
        stem = os.path.splitext(os.path.basename(pcb))[0]
        imported_pcb = os.path.join(import_dir, stem + ".kicad_pcb")
        st = {
            "stage": "import",
            "command": sanitize_provenance_command(import_cmd, replacements),
            "exit_code": code,
            "timed_out": code is None,
            "seconds": dt,
            "shims": shims,
        }
        if code != 0 or not os.path.isfile(imported_pcb):
            st["error"] = ((err or out) or f"exit {code}")[-500:]
            stages.append(st)
            failed_stage = "import"
            write_provenance()
            return 124 if code is None else (code or 1)
        stages.append(st)

        os.makedirs(os.path.dirname(os.path.abspath(pcb_out)), exist_ok=True)
        shutil.copyfile(imported_pcb, pcb_out)
        write_provenance()
        return 0 if route_exit == 0 else (124 if route_exit is None else route_exit)
    finally:
        shutil.rmtree(work, ignore_errors=True)


# ---- Out-of-process Topola and GridLess adapters (Plan item 238) ----

_PCB_UUID_RE = re.compile(r'\((?:uuid|tstamp)\s+"?[^()"\s]+"?\)')


def canonical_copper_sha256(path, is_pcb=False):
    """SHA-256 of a router output file; for .kicad_pcb, strip volatile UUID/tstamp tokens."""
    if not path or not os.path.isfile(path):
        return None
    if not is_pcb:
        return file_sha256(path)
    with open(path, encoding="utf-8", errors="surrogateescape") as f:
        text = f.read()
    norm = _PCB_UUID_RE.sub("", text).replace("\r\n", "\n")
    return hashlib.sha256(norm.encode("utf-8", errors="surrogateescape")).hexdigest()


def _run_binary_router(label, router_dir, build_cmd, output_path, time_limit=None,
                       provenance_path=None, stage_runner=None, zone_refill="none",
                       staged_name="out.dat", is_pcb=False):
    """Run a compiled external router binary and classify build failure, crash, and time limit."""
    router_dir = os.path.abspath(router_dir)
    binary_path = router_binary_path(label, router_dir, backend="cpu")
    runner = stage_runner or run_tree
    work = tempfile.mkdtemp(prefix=f"kr-{label}-")
    replacements = ((work, "<work>"),)

    def write_prov(outcome, stages, failed_stage, exit_code=None, signal_num=None,
                   timed_out=False, output_sha256=None, copper_sha256=None, error=None):
        if not provenance_path:
            return
        payload = {
            "router": label,
            "backend": "cpu",
            "outcome": outcome,
            "binary_path": sanitize_provenance_path(binary_path),
            "binary_sha256": file_sha256(binary_path),
            "exit_code": exit_code,
            "signal": signal_num,
            "timed_out": bool(timed_out),
            "output_sha256": output_sha256,
            "copper_sha256": copper_sha256,
            "stages": stages,
            "failed_stage": failed_stage,
            "shims": [],
            "format_downgrade": None,
            "zone_refill": zone_refill,
        }
        if error:
            payload["error"] = error
        _write_json_atomic(provenance_path, payload)

    try:
        if not binary_path or not os.path.isfile(binary_path):
            msg = f"missing router binary: {sanitize_provenance_path(binary_path)}"
            stage = {
                "stage": "build",
                "outcome": OUTCOME_BUILD_FAILURE,
                "command": [],
                "exit_code": 127,
                "timed_out": False,
                "seconds": 0.0,
                "shims": [],
                "error": msg,
            }
            write_prov(
                OUTCOME_BUILD_FAILURE, [stage], "build",
                exit_code=127, timed_out=False, error=msg,
            )
            return 127

        staged_out = os.path.join(work, staged_name)
        cmd = build_cmd(binary_path, staged_out)
        t0 = time.perf_counter()
        try:
            code, out, err = runner(cmd, time_limit)
        except OSError as exc:
            dt = round(time.perf_counter() - t0, 3)
            msg = f"cannot execute router binary: {exc}"
            stage = {
                "stage": "build",
                "outcome": OUTCOME_BUILD_FAILURE,
                "command": sanitize_provenance_command(cmd, replacements),
                "exit_code": 127,
                "timed_out": False,
                "seconds": dt,
                "shims": [],
                "error": msg,
            }
            write_prov(
                OUTCOME_BUILD_FAILURE, [stage], "build",
                exit_code=127, timed_out=False, error=msg,
            )
            return 127

        dt = round(time.perf_counter() - t0, 3)
        staged_ok = os.path.isfile(staged_out) and os.path.getsize(staged_out) > 0
        if code is None:
            msg = "time limit reached"
            stage = {
                "stage": "route",
                "outcome": OUTCOME_TIME_LIMIT,
                "command": sanitize_provenance_command(cmd, replacements),
                "exit_code": None,
                "timed_out": True,
                "seconds": dt,
                "shims": [],
                "error": msg,
            }
            write_prov(
                OUTCOME_TIME_LIMIT, [stage], "route",
                exit_code=None, timed_out=True, error=msg,
            )
            return 124

        if code != 0:
            sig = -code if code < 0 else None
            msg = ((err or out) or (f"terminated by signal {sig}" if sig else f"exit {code}"))[-500:]
            stage = {
                "stage": "route",
                "outcome": OUTCOME_CRASH,
                "command": sanitize_provenance_command(cmd, replacements),
                "exit_code": code,
                "signal": sig,
                "timed_out": False,
                "seconds": dt,
                "shims": [],
                "error": msg,
            }
            write_prov(
                OUTCOME_CRASH, [stage], "route",
                exit_code=code, signal_num=sig, timed_out=False, error=msg,
            )
            return (128 + sig) if sig is not None else code

        if not staged_ok:
            msg = ((err or out) or "router exited 0 without writing output")[-500:]
            stage = {
                "stage": "route",
                "outcome": OUTCOME_NO_OUTPUT,
                "command": sanitize_provenance_command(cmd, replacements),
                "exit_code": 0,
                "timed_out": False,
                "seconds": dt,
                "shims": [],
                "error": msg,
            }
            write_prov(
                OUTCOME_NO_OUTPUT, [stage], "route",
                exit_code=0, timed_out=False, error=msg,
            )
            return 1

        os.makedirs(os.path.dirname(os.path.abspath(output_path)), exist_ok=True)
        shutil.copyfile(staged_out, output_path)
        raw_sha = file_sha256(output_path)
        cu_sha = canonical_copper_sha256(output_path, is_pcb=is_pcb)
        stage = {
            "stage": "route",
            "outcome": OUTCOME_OK,
            "command": sanitize_provenance_command(cmd, replacements),
            "exit_code": 0,
            "timed_out": False,
            "seconds": dt,
            "shims": [],
        }
        write_prov(
            OUTCOME_OK, [stage], None,
            exit_code=0, timed_out=False,
            output_sha256=raw_sha, copper_sha256=cu_sha,
        )
        return 0
    finally:
        shutil.rmtree(work, ignore_errors=True)


def run_topola(topola_dir, dsn, ses, time_limit=None, provenance_path=None, stage_runner=None):
    """Run Topola CLI headlessly on a Specctra DSN file and write a Specctra SES file."""
    return _run_binary_router(
        "topola",
        topola_dir,
        lambda binary, staged: [binary, dsn, "-o", staged],
        ses,
        time_limit=time_limit,
        provenance_path=provenance_path,
        stage_runner=stage_runner,
        zone_refill="none",
        staged_name="topola.ses",
        is_pcb=False,
    )


def run_gridless(gridless_dir, pcb, pcb_out, time_limit=None, provenance_path=None, stage_runner=None):
    """Run GridLess CLI headlessly on a KiCad 10 .kicad_pcb file."""
    return _run_binary_router(
        "gridless",
        gridless_dir,
        lambda binary, staged: [binary, "route", pcb, "-o", staged],
        pcb_out,
        time_limit=time_limit,
        provenance_path=provenance_path,
        stage_runner=stage_runner,
        zone_refill="bench_kicad_pipeline",
        staged_name="gridless.kicad_pcb",
        is_pcb=True,
    )


def run_kelvin(kelvin_dir, pcb, pcb_out, time_limit=None, provenance_path=None,
               source_board=None, kelvin_bin=None, extra_args=(),
               stage_runner=None):
    """Run Kelvin headlessly through tools/kelvin_adapter.py with private copies and rule checks."""
    import kelvin_adapter
    return kelvin_adapter.run_kelvin(
        kelvin_dir, pcb, pcb_out,
        time_limit=time_limit, provenance_path=provenance_path,
        source_board=source_board, kelvin_bin=kelvin_bin,
        extra_args=extra_args,
        stage_runner=stage_runner,
    )


def classify_result(row=None, manifest=None, label=None):
    """Classify a router build or run result into build_failure, crash, time_limit, no_output, or ok."""
    if manifest is not None and label is not None:
        outcomes = manifest.get("outcomes") or {}
        if label in outcomes and outcomes[label].get("outcome") in KNOWN_OUTCOMES:
            return outcomes[label]["outcome"]
        if label in (manifest.get("failed") or {}):
            return OUTCOME_BUILD_FAILURE
    if row is None:
        return OUTCOME_OK if (manifest is not None and label is not None) else OUTCOME_NO_OUTPUT
    prov = row.get("provenance") or {}
    prov_outcome = prov.get("outcome")
    if prov_outcome in KNOWN_OUTCOMES:
        return prov_outcome
    if prov.get("failed_stage") == "build" or row.get("error") == OUTCOME_BUILD_FAILURE:
        return OUTCOME_BUILD_FAILURE
    if row.get("timed_out") or row.get("error") == "timeout":
        return OUTCOME_TIME_LIMIT
    if row.get("error") or row.get("router_exit") not in (None, 0):
        return OUTCOME_CRASH
    if "score" in row:
        return OUTCOME_OK
    return OUTCOME_NO_OUTPUT


def _score_signature(row):
    if not isinstance(row, dict) or "score" not in row:
        return None
    sc = row.get("score") or {}
    cu = row.get("copper") or {}
    return {
        "connections": sc.get("connections"),
        "routed": sc.get("routed"),
        "unconnected": sc.get("unconnected"),
        "off_board": sc.get("off_board", 0),
        "new_violations": sorted(row.get("new_violations") or []),
        "vias": cu.get("vias"),
        "tracks": cu.get("tracks"),
        "track_mm": cu.get("track_mm"),
    }


def check_repeatability(row_a, row_b, output_a=None, output_b=None, is_pcb=False):
    """Compare two runs of the same board to measure determinism and repeatability."""
    outcome_a = classify_result(row=row_a)
    outcome_b = classify_result(row=row_b)
    prov_a = (row_a or {}).get("provenance") or {}
    prov_b = (row_b or {}).get("provenance") or {}
    raw_a = file_sha256(output_a) if output_a else prov_a.get("output_sha256")
    raw_b = file_sha256(output_b) if output_b else prov_b.get("output_sha256")
    copper_a = (
        canonical_copper_sha256(output_a, is_pcb=is_pcb)
        if output_a else prov_a.get("copper_sha256", raw_a)
    )
    copper_b = (
        canonical_copper_sha256(output_b, is_pcb=is_pcb)
        if output_b else prov_b.get("copper_sha256", raw_b)
    )
    both_ok = (outcome_a == OUTCOME_OK and outcome_b == OUTCOME_OK)
    if both_ok:
        raw_same = bool(raw_a and raw_a == raw_b)
        copper_same = bool(copper_a and copper_a == copper_b)
        sig_a, sig_b = _score_signature(row_a), _score_signature(row_b)
        score_same = (sig_a == sig_b) if (sig_a is not None and sig_b is not None) else None
        deterministic = raw_same if score_same is None else (raw_same and score_same)
    else:
        raw_same = None
        copper_same = None
        score_same = None
        deterministic = None
    return {
        "outcome_1": outcome_a,
        "outcome_2": outcome_b,
        "same_outcome": outcome_a == outcome_b,
        "output_sha256_1": raw_a,
        "output_sha256_2": raw_b,
        "copper_sha256_1": copper_a,
        "copper_sha256_2": copper_b,
        "raw_identical": raw_same,
        "copper_identical": copper_same,
        "score_identical": score_same,
        "deterministic": deterministic,
    }


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    valid_only = set(ROUTERS) | set(GPUROUTE_OPTIN_LABELS)
    up = sub.add_parser("update")
    up.add_argument("dir")
    up.add_argument("--only", help="comma-separated labels: " + ",".join(list(ROUTERS) + list(GPUROUTE_OPTIN_LABELS)))
    up.add_argument("--releases", action="store_true",
                    help="build source routers at their newest release tag instead of their branch tip")
    up.add_argument("--gpuroute-backend", choices=GPUROUTE_BACKENDS, default="cpu",
                    help="select the gpuroute backend (default: cpu; hip selects the opt-in ROCm HIP build)")

    rg = sub.add_parser("run-gpuroute")
    rg.add_argument("--gpuroute-dir", required=True)
    rg.add_argument("--backend", choices=GPUROUTE_BACKENDS, default="cpu")
    rg.add_argument("--time-limit", type=float, default=None)
    rg.add_argument("--provenance", default=None)
    rg.add_argument("--threads", type=int, default=None)
    rg.add_argument("pcb")
    rg.add_argument("pcb_out")

    gs = sub.add_parser("gpuroute-stage")
    gs.add_argument("stage", choices=("export", "import"))
    gs.add_argument("--gpuroute-dir", required=True)
    gs.add_argument("--shim-meta", default=None)

    rt = sub.add_parser("run-topola")
    rt.add_argument("--topola-dir", required=True)
    rt.add_argument("--time-limit", type=float, default=None)
    rt.add_argument("--provenance", default=None)
    rt.add_argument("dsn")
    rt.add_argument("ses")

    rgl = sub.add_parser("run-gridless")
    rgl.add_argument("--gridless-dir", required=True)
    rgl.add_argument("--time-limit", type=float, default=None)
    rgl.add_argument("--provenance", default=None)
    rgl.add_argument("pcb")
    rgl.add_argument("pcb_out")

    rk = sub.add_parser("run-kelvin")
    rk.add_argument("--kelvin-dir", default=None)
    rk.add_argument("--kelvin-bin", default=None)
    rk.add_argument("--time-limit", type=float, default=None)
    rk.add_argument("--provenance", default=None)
    rk.add_argument("--source-board", default=None)
    rk.add_argument("--extra-arg", action="append", default=[])
    rk.add_argument("pcb")
    rk.add_argument("pcb_out")

    raw_argv = list(sys.argv[1:] if argv is None else argv)
    stage_args = []
    if raw_argv and raw_argv[0] == "gpuroute-stage" and "--" in raw_argv:
        cut = raw_argv.index("--")
        raw_argv, stage_args = raw_argv[:cut], raw_argv[cut + 1:]

    args = ap.parse_args(raw_argv)
    if args.cmd == "update":
        only = set(args.only.split(",")) if args.only else None
        if only and not only <= valid_only:
            ap.error(f"unknown router(s): {', '.join(sorted(only - valid_only))}")
        path, manifest = update(args.dir, only, releases=args.releases, gpuroute_backend=args.gpuroute_backend)
        print(path)
        return 1 if manifest["failed"] else 0
    if args.cmd == "run-gpuroute":
        return run_gpuroute(
            args.gpuroute_dir, args.pcb, args.pcb_out,
            backend=args.backend, time_limit=args.time_limit,
            provenance_path=args.provenance, threads=args.threads,
        )
    if args.cmd == "run-topola":
        return run_topola(
            args.topola_dir, args.dsn, args.ses,
            time_limit=args.time_limit, provenance_path=args.provenance,
        )
    if args.cmd == "run-gridless":
        return run_gridless(
            args.gridless_dir, args.pcb, args.pcb_out,
            time_limit=args.time_limit, provenance_path=args.provenance,
        )
    if args.cmd == "run-kelvin":
        return run_kelvin(
            args.kelvin_dir, args.pcb, args.pcb_out,
            time_limit=args.time_limit, provenance_path=args.provenance,
            source_board=args.source_board, kelvin_bin=args.kelvin_bin,
            extra_args=args.extra_arg,
        )
    return gpuroute_stage(args.stage, args.gpuroute_dir, stage_args, shim_meta=args.shim_meta)


if __name__ == "__main__":
    sys.exit(main())
