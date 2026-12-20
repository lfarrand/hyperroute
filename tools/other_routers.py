#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Fetch and build the latest version of every other autorouter the benchmark compares with.

Usage:
  python3 tools/other_routers.py update DIR [--only freerouting,fastroute,pcb-routing,...]
  python3 tools/bench.py --demos --route-timeout 1200 --router build/hyperroute --others DIR/routers.json

`update` never pins a version. Routers built from source are taken at the tip of their default
branch, the newest code there is (`--releases` takes their newest vX.Y.Z release tag instead);
Freerouting, which is run from its release jar, at its newest release (pre-releases skipped).
Each is built in DIR, and DIR/routers.json is written. That manifest gives bench.py a
command template and the exact version (tag and commit) of each router, and the version goes
into the results and the benchmark history, so every run says what it was compared with.

Needs git; cargo for fastroute, AutoRoute and pcb-routing; CMake 3.28+, Ninja, a C++20 compiler
and TraceMaker's libraries (Boost, Eigen, CLI11, nlohmann-json, SQLite, zstd) for TraceMaker; numpy, scipy and shapely for KiCad
Routing Tools; KiCad's Python module (pcbnew) for pcb-routing, whose KiCad bridge runs under the
Python this script is run with; and for Freerouting a Java new enough for its jar ($KR_JAVA,
else the newest JDK found).
"""
import argparse
import datetime
import glob
import json
import os
import re
import shutil
import subprocess
import sys
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from kicad_roundtrip import quote_arg, run_hidden  # noqa: E402

# label: where it lives and how to build and run it. Templates use bench.py's placeholders
# ({dsn} {ses} {pcb} {pcb_out} {time_limit}) and these: {dir} the checkout (with the rest of
# that argument), {python}, {java}, {jar}.
ROUTERS = {
    "freerouting": {
        "repo": "https://github.com/freerouting/freerouting.git",
        "jar": "https://github.com/freerouting/freerouting/releases/download/{tag}/freerouting-{version}.jar",
        "template": "{java} -jar {jar} -de {dsn} -do {ses} --gui.enabled=false -da --router.max_threads=0",
        "licence": "GPL-3.0",
    },
    "fastroute": {
        "repo": "https://github.com/parisxmas/fastroute.git",
        "build": ["cargo", "build", "--release", "-p", "fastroute"],
        "template": "{dir}/target/release/fastroute -de {dsn} -do {ses} --max-time={time_limit}",
        "licence": "GPL-3.0",
    },
    "autoroute": {
        "repo": "https://github.com/pingpongshow/AutoRoute.git",
        "build": ["cargo", "build", "--release", "-p", "autoroute-cli"],
        "template": "{dir}/target/release/autoroute {dsn} -o {ses}",
        "licence": "MIT",
    },
    "krt": {
        "repo": "https://github.com/drandyhaas/KiCadRoutingTools.git",
        "build": [sys.executable, "build_router.py", "--from-source"],
        "python_deps": ["numpy", "scipy", "shapely"],
        "template": "{python} {dir}/py_router/autoroute.py {pcb} {pcb_out}",
        "licence": "MIT",
    },
    # A Rust engine driven by a Python bridge that reads and writes the board through pcbnew.
    # The bridge has no time limit of its own and writes the board only when it has finished.
    "pcb-routing": {
        "repo": "https://github.com/9thAxis/pcb-routing.git",
        "build": ["cargo", "build", "--release"],
        "python_deps": ["pcbnew"],
        "template": "{python} {dir}/tools/kicad_route.py {pcb} -o {pcb_out} --engine {dir}/target/release/pcb-routing",
        "licence": "MIT OR Apache-2.0",
    },
    # tscircuit's autorouter is a JavaScript library that reads its own SimpleRouteJson, not
    # Specctra: tools/tscircuit_bridge.py converts both ways and runs it under Node. It is taken
    # from npm at its newest release (the project publishes one for every change merged), not
    # built from source: a source build fetches a dozen further git repositories.
    "tscircuit": {
        "repo": "https://github.com/tscircuit/tscircuit-autorouter.git",
        "npm": "@tscircuit/capacity-autorouter",
        "template": "{python} {tools}/tscircuit_bridge.py route {dsn} {ses} --autorouter {dir} --time-limit {time_limit}",
        "licence": "MIT",
    },
}

# A C++20 router that reads and writes .kicad_pcb itself. Built for the processor only, with
# CMake and its own presets (Linux: cpu-only; macOS: macos-cpu, with CMAKE_PREFIX_PATH set in the
# environment to `brew --prefix`); it has no native Windows build. Its tests, Python module and -Werror are
# off: the benchmark runs only the program, and a new compiler warning upstream must not stop
# the build. --time-total is one time limit for the whole run, its rescue passes included.
TRACEMAKER_PRESET = "macos-cpu" if sys.platform == "darwin" else "cpu-only"
ROUTERS["tracemaker"] = {
    "repo": "https://github.com/DingoOz/TraceMaker.git",
    "build": [
        ["cmake", "--preset", TRACEMAKER_PRESET, "-B", "build/kr", "-DCMAKE_BUILD_TYPE=Release",
         "-DTM_BUILD_TESTS=OFF", "-DTM_BUILD_PYTHON=OFF", "-DTM_WERROR=OFF"],
        ["cmake", "--build", "build/kr", "--target", "tracemaker"],
    ],
    "template": "{dir}/build/kr/src/app/tracemaker route {pcb} -o {pcb_out} --time-total {time_limit}",
    "licence": "GPL-3.0",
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
    """$KR_JAVA if set, else the newest JDK under /usr/lib/jvm, else `java`."""
    if os.environ.get("KR_JAVA"):
        return os.environ["KR_JAVA"]
    best = (0, "java")
    for path in glob.glob("/usr/lib/jvm/*/bin/java"):
        v = java_version(path)
        if v and v > best[0]:
            best = (v, path)
    return best[1]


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


def update_one(label, spec, root, runner=run, fetch=download, releases=False):
    """Bring one router to its latest version. Returns its manifest entry."""
    tags = remote_tags(spec["repo"], runner)
    tag = latest_release(tags)
    entry = {"label": label, "source": spec["repo"].removesuffix(".git"), "licence": spec["licence"]}
    if "jar" in spec:  # released as a jar only
        if tag is None:
            raise RuntimeError(f"{label}: no release tag found")
        version = tag.lstrip("v")
        jar = os.path.join(root, f"{label}-{version}.jar")
        if not os.path.exists(jar):
            fetch(spec["jar"].format(tag=tag, version=version), jar)
        entry.update(version=version, commit=None, jar=jar, java=find_java())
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
        with open(os.path.join(path, "node_modules", *spec["npm"].split("/"), "package.json"), encoding="utf-8") as f:
            version = json.load(f)["version"]
        template = re.sub(r"\{dir\}(\S*)", lambda m: quote_arg(path + m.group(1)), spec["template"])
        template = re.sub(r"\{tools\}(\S*)", lambda m: quote_arg(HERE + m.group(1)), template)
        entry.update(version=version, commit=None, template=template.replace("{python}", quote_arg(sys.executable)))
        return entry
    path = os.path.join(root, label)
    if not releases:
        tag = None
    commit = checkout(spec["repo"], path, tag, runner)
    missing = missing_python_deps(spec.get("python_deps", []))
    if missing:
        hints = [NOT_FROM_PIP[m] for m in missing if m in NOT_FROM_PIP]
        pip = [m for m in missing if m not in NOT_FROM_PIP]
        if pip:
            hints.append(f"install the Python packages {', '.join(pip)} first")
        raise RuntimeError(f"{label}: {'; '.join(hints)}")
    # One command, or several run in turn (configure, then build).
    for step in spec["build"] if isinstance(spec["build"][0], list) else [spec["build"]]:
        runner(step, cwd=path)
    if tag:
        version = tag.lstrip("v")
    else:  # e.g. v0.1.14-12-g368a815: twelve commits after the v0.1.14 release
        described = runner(["git", "-C", path, "describe", "--tags", "--always"]).strip()
        version = f"tip {described}" if described and described != commit else f"tip ({commit})"
    # Paths are quoted so a checkout under a folder with spaces still splits into the right
    # arguments; "{dir}/..." is rewritten so the whole path is one quoted argument.
    template = re.sub(r"\{dir\}(\S*)", lambda m: quote_arg(path + m.group(1)), spec["template"])
    template = template.replace("{python}", quote_arg(sys.executable))
    entry.update(version=version, commit=commit, template=template)
    return entry


def update(root, only=None, runner=run, fetch=download, releases=False):
    os.makedirs(root, exist_ok=True)
    root = os.path.abspath(root)
    manifest = {"updated": datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds"),
                "routers": [], "failed": {}}
    for label, spec in ROUTERS.items():
        if only and label not in only:
            continue
        try:
            manifest["routers"].append(update_one(label, spec, root, runner, fetch, releases))
            print(f"{label}: {manifest['routers'][-1]['version']}", file=sys.stderr)
        except (RuntimeError, OSError) as e:
            manifest["failed"][label] = str(e)[-500:]
            print(f"{label}: FAILED {e}", file=sys.stderr)
    path = os.path.join(root, "routers.json")
    with open(path, "w") as f:
        json.dump(manifest, f, indent=1)
    return path, manifest


def load_manifest(path, time_limit):
    """[(label, router spec for bench.py, version)] from a manifest written by `update`."""
    with open(path) as f:
        manifest = json.load(f)
    out = []
    for r in manifest["routers"]:
        version = r["version"] + (f" ({r['commit']})" if r.get("commit") and r["commit"] not in r["version"] else "")
        out.append((r["label"], r["template"].replace("{time_limit}", str(int(time_limit))), version))
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    up = sub.add_parser("update")
    up.add_argument("dir")
    up.add_argument("--only", help="comma-separated labels: " + ",".join(ROUTERS))
    up.add_argument("--releases", action="store_true",
                    help="build source routers at their newest release tag instead of their branch tip")
    args = ap.parse_args(argv)
    only = set(args.only.split(",")) if args.only else None
    if only and not only <= set(ROUTERS):
        ap.error(f"unknown router(s): {', '.join(sorted(only - set(ROUTERS)))}")
    path, manifest = update(args.dir, only, releases=args.releases)
    print(path)
    return 1 if manifest["failed"] else 0


if __name__ == "__main__":
    sys.exit(main())
