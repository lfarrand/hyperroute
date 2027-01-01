#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the zips the release workflow builds, before anything is published.

This tool checks two ZIP files per platform. build_pcm_package.py checks the PCM package.

  hyperroute-<tag>-<os>.zip               the command-line router: the binary, README.md,
                                          LICENSE and NOTICE
  hyperroute-kicad-plugin-<tag>-<os>.zip  the KiCad plugins: LICENSE and NOTICE; a folder
                                          hyperroute with the SWIG plugin's Python files,
                                          kicad_roundtrip.py, drc_physical_compare.py and
                                          the binary under bin/; and a folder hyperroute_ipc
                                          with the IPC plugin's files (Python, plugin.json,
                                          requirements.txt, icons), the modules of tools/
                                          they import (IPC_SHARED) and the binary under bin/

Usage:
  python3 tools/check_release_zip.py ZIP...           check names and contents
  python3 tools/check_release_zip.py --run ZIP...     also unpack each binary and run --version,
                                                      and import the IPC plugin from its zip

The tag every zip must carry is "v" plus the version in CMakeLists.txt. A plugin zip's Python
files must find beside them every module of tools/ they import (import_problems). --run is for
the job that built the zips: it runs the binaries, so they must be this machine's, and it imports
every module of the IPC plugin with nothing but the unpacked zip to answer. Exit status 1 when a
zip is wrong, 64 on a bad command line.
"""
import argparse
import ast
import os
import re
import stat
import subprocess
import sys
import tempfile
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import package_ai_runtime as ai  # noqa: E402
import check_version  # noqa: E402
from release_prompt_bundle import cli_files  # noqa: E402
from kicad_roundtrip import run_hidden  # noqa: E402

ROOT = check_version.ROOT
PLUGIN_DIR = os.path.join("kicad_plugin", "hyperroute")
IPC_DIR = os.path.join("kicad_plugin", "hyperroute_ipc")
# From tools/, copied beside the IPC plugin: every module of tools/ its files import. hr_core imports
# route_preview and pad_explain, which import connectivity_diff and connectivity_score when they
# load, so without those two no action of an installed plugin starts (plan item 88).
IPC_SHARED = ("board_fact_verify.py", "connectivity_diff.py", "connectivity_score.py",
              "drc_physical_compare.py", "kicad_noswig.py", "kicad_roundtrip.py", "session_copper.py")
# Modules of tools/ that a shipped file imports inside a function no plugin reaches. They are not
# shipped; import_problems() passes these names and no other.
NOT_SHIPPED = {
    "gap_report": "kicad_roundtrip.run(), the benchmark's pipeline, imports it; no plugin calls run()",
    "kelvin_adapter": "kicad_roundtrip.run(), the benchmark's pipeline, imports it; no plugin calls run()",
}
NAME = re.compile(r"^hyperroute-(kicad-plugin-)?(v[0-9][0-9.]*)-([A-Za-z0-9_-]+)\.zip$")


def parse_name(filename):
    """(kind, tag, platform) of a release zip's file name, or None when it is not one.
    kind is "cli" or "plugin"."""
    m = NAME.match(os.path.basename(filename))
    if not m:
        return None
    return ("plugin" if m.group(1) else "cli"), m.group(2), m.group(3)


def exe_name(platform):
    """The router binary's name on a platform, as the release workflow names platforms."""
    return "hyperroute.exe" if platform.startswith("windows") else "hyperroute"


def plugin_sources(root=ROOT):
    """The plugin's Python files in the repository: each must be in the plugin zip."""
    folder = os.path.join(root, PLUGIN_DIR)
    return sorted(n for n in os.listdir(folder) if n.endswith(".py") and os.path.isfile(os.path.join(folder, n)))


def ipc_sources(root=ROOT):
    """The IPC plugin's files in the repository: its Python files, its manifest, its
    requirements and its toolbar icons. Each must be in the plugin zip. Empty when the folder
    is not there."""
    folder = os.path.join(root, IPC_DIR)
    if not os.path.isdir(folder):
        return []
    return sorted(n for n in os.listdir(folder)
                  if n.endswith((".py", ".json", ".txt", ".png")) and os.path.isfile(os.path.join(folder, n)))


def expected(kind, platform, sources, ipc=()):
    """The files a zip of this kind must hold, exactly, as paths inside the zip. `ipc` is the
    IPC plugin's own files; with none, the zip holds no hyperroute_ipc folder."""
    exe = exe_name(platform)
    if kind == "cli":
        return sorted([exe, "README.md", "LICENSE", "NOTICE", *cli_files(ROOT)])
    names = ["LICENSE", "NOTICE", "hyperroute/drc_physical_compare.py",
             "hyperroute/kicad_roundtrip.py", "hyperroute/bin/" + exe]
    names += ["hyperroute/" + n for n in sources]
    if ipc:
        names += ["hyperroute_ipc/" + n for n in list(ipc) + list(IPC_SHARED)] + ["hyperroute_ipc/bin/" + exe]
    return sorted(set(names))


def binary_path(kind, platform):
    """Where the router binary sits inside a zip of this kind."""
    return exe_name(platform) if kind == "cli" else "hyperroute/bin/" + exe_name(platform)


def content_problems(names, kind, platform, sources, ipc=()):
    """What is wrong with a zip's list of files: anything missing, anything extra."""
    have = sorted(n for n in names if not n.endswith("/"))  # a zip may list its folders
    want = expected(kind, platform, sources, ipc)
    problems = []
    lost = [n for n in want if n not in have]
    extra = [n for n in have if n not in want]
    if lost:
        problems.append("lacks %s" % ", ".join(lost))
    if extra:
        problems.append("holds %s, which a %s zip should not" % (", ".join(extra), kind))
    return problems


def imported_modules(source, member=None):
    """The modules a Python source imports, by their first name: at the top of the file or inside
    a function, where an import waits for the call that reaches it."""
    names = set()
    tree = ast.parse(source)
    # Only the command-line self-test selects demo and corpus boards. The IPC plugin
    # never calls this function. Keep checking every other import, even in this file.
    selector = set()
    if member == "hyperroute_ipc/connectivity_score.py":
        for fn in tree.body:
            if isinstance(fn, ast.FunctionDef) and fn.name == "_control_paths":
                selector.update(fn.body)
    for node in ast.walk(tree):
        if isinstance(node, ast.Import):
            names.update(a.name.split(".")[0] for a in node.names
                         if node not in selector or a.name != "bench")
        elif isinstance(node, ast.ImportFrom) and node.level == 0 and node.module:
            names.add(node.module.split(".")[0])
    return names


def tool_modules(root=ROOT):
    """The modules of the repository's tools folder, by name: what a plugin file may import and
    a zip not hold. Empty when the folder is not there."""
    folder = os.path.join(root, "tools")
    if not os.path.isdir(folder):
        return set()
    return {n[:-3] for n in os.listdir(folder) if n.endswith(".py")}


def import_problems(zf, tools):
    """The Python files of an open plugin zip that import a module of tools/ (`tools`, by name)
    which is not beside them in the zip. In a checkout the plugins find tools/ two folders up; an
    installed plugin has only its own folder, so such an import fails there. NOT_SHIPPED names
    the modules left out on purpose."""
    folders = {}
    for name in zf.namelist():
        if name.endswith(".py") and "/" in name:
            folders.setdefault(name.rsplit("/", 1)[0], []).append(name)
    problems = []
    for folder, members in sorted(folders.items()):
        beside = {m.rsplit("/", 1)[1][:-3] for m in members}
        # Only the older plugin always uses pcbnew. The IPC score needs the board reader.
        required = set(tools) - set(NOT_SHIPPED)
        if folder == "hyperroute":
            required.discard("kicad_noswig")
        for member in sorted(members):
            try:
                wanted = imported_modules(zf.read(member).decode("utf-8"), member)
            except (SyntaxError, UnicodeDecodeError) as e:
                problems.append("%s cannot be read as Python: %s" % (member, e))
                continue
            for module in sorted((wanted & required) - beside):
                problems.append("%s imports %s, and the zip holds no %s/%s.py" % (member, module, folder, module))
    return problems


IMPORT_ALL = "import sys; sys.path.insert(0, sys.argv[1]); [__import__(m) for m in sys.argv[2:]]"


def import_ipc_plugin(zf, runner=run_hidden, python=sys.executable):
    """Unpack the IPC plugin's folder from the open zip and import every module in it, in an
    interpreter that can find nothing else of ours: -I leaves out PYTHONPATH, the user's packages
    and the current folder, and the unpacked folder has no tools/ two levels up. Returns why an
    import failed, or None. Nothing of KiCad is needed: the plugin imports it only when it runs."""
    members = sorted(n for n in zf.namelist() if n.startswith("hyperroute_ipc/") and n.endswith(".py")
                     and n.count("/") == 1)
    if not members:
        return None
    with tempfile.TemporaryDirectory() as d:
        zf.extractall(d, members)
        modules = [m.rsplit("/", 1)[1][:-3] for m in members]
        try:
            done = runner([python, "-I", "-c", IMPORT_ALL, os.path.join(d, "hyperroute_ipc")] + modules,
                          capture_output=True, text=True, timeout=120)
        except (OSError, subprocess.SubprocessError) as e:
            return "the IPC plugin could not be imported from the zip: %s" % e
        if done.returncode != 0:
            lines = (getattr(done, "stderr", "") or "").strip().splitlines()
            return "the IPC plugin does not import from the zip: %s" % (lines[-1] if lines else
                                                                      "exit status %d" % done.returncode)
    return None


def reported_version(output):
    """The version in the output of `hyperroute --version`, or None.

    Accepts the first line ("hyperroute 0.1.0") with an optional second line ("commit: <id>").
    """
    lines = output.strip().splitlines()
    if not lines or len(lines) > 2:
        return None
    m = re.match(r"^hyperroute\s+([0-9]+(?:\.[0-9]+){0,3})\s*$", lines[0])
    if not m:
        return None
    if len(lines) == 2 and not re.match(r"^commit:\s+\S+\s*$", lines[1]):
        return None
    return m.group(1)


def reported_commit(output):
    """The commit id on the second line of `hyperroute --version`, or None."""
    lines = output.strip().splitlines()
    if len(lines) != 2:
        return None
    m = re.match(r"^commit:\s+(\S+)\s*$", lines[1])
    return m.group(1) if m else None


def run_binary(zf, member, runner=run_hidden):
    """Unpack `member` from the open zip and run it with --version. Returns (output, problem):
    the text it printed, or None and why it could not be run."""
    with tempfile.TemporaryDirectory() as d:
        try:
            path = zf.extract(member, d)
        except KeyError:
            return None, "has no %s to run" % member
        os.chmod(path, os.stat(path).st_mode | stat.S_IXUSR)  # a zip need not keep the mode
        try:
            done = runner([path, "--version"], capture_output=True, text=True, timeout=60)
        except (OSError, subprocess.SubprocessError) as e:
            return None, "%s could not be run: %s" % (member, e)
        if done.returncode != 0:
            return None, "%s --version exited with %d" % (member, done.returncode)
        return done.stdout, None


def zip_problems(path, version, sources, run=False, runner=run_hidden, ipc=(), tools=()):
    """Everything wrong with one release zip (empty when it is right). `tools` is the names of
    the repository's tools modules, for import_problems()."""
    parsed = parse_name(path)
    if parsed is None:
        return ["is not named hyperroute-<tag>-<os>.zip or hyperroute-kicad-plugin-<tag>-<os>.zip"]
    kind, tag, platform = parsed
    problems = []
    tag_problem = check_version.tag_problem(tag, version)
    if tag_problem:
        problems.append(tag_problem)
    try:
        with zipfile.ZipFile(path) as zf:
            prefix = "hyperroute_ipc/bin/" if kind == "plugin" else ""
            runtime = ai.release_members(zf, platform, prefix)
            names = zf.namelist()
            for name in runtime:
                names.remove(prefix + name)
            problems += content_problems(names, kind, platform, sources, ipc)
            if kind == "plugin":
                problems += import_problems(zf, tools)
            if run:
                member = binary_path(kind, platform)
                output, problem = run_binary(zf, member, runner)
                if problem:
                    problems.append(problem)
                elif reported_version(output) != version:
                    problems.append("%s --version printed %r, not hyperroute %s" % (member, output.strip(), version))
                elif reported_commit(output) == "unknown":
                    problems.append("%s --version reported commit: unknown; set -DKR_BUILD_COMMIT for a release build" % member)
                if kind == "plugin":
                    problem = import_ipc_plugin(zf, runner)
                    if problem:
                        problems.append(problem)
    except (OSError, ValueError, KeyError, TypeError, zipfile.BadZipFile) as e:
        problems.append("cannot be read: %s" % e)
    return problems


def set_problems(paths):
    """What is wrong with the zips as a set: each platform must come with both kinds."""
    kinds = {}
    for path in paths:
        parsed = parse_name(path)
        if parsed:
            kinds.setdefault(parsed[2], set()).add(parsed[0])
    return ["%s has a %s zip and no %s zip" % (platform, have, ({"cli", "plugin"} - {have}).pop())
            for platform, found in sorted(kinds.items()) if len(found) == 1 for have in found]


def main(argv, root=ROOT, runner=run_hidden):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("zips", nargs="+", metavar="ZIP")
    ap.add_argument("--run", action="store_true",
                    help="unpack each binary and check what --version prints, and import the IPC plugin from its zip")
    try:
        args = ap.parse_args(argv)
    except SystemExit as e:
        return 64 if e.code else 0
    with open(os.path.join(root, "CMakeLists.txt"), encoding="utf-8") as f:
        version = check_version.cmake_version(f.read())
    if version is None:
        print("FAIL: no project(... VERSION x.y.z) in CMakeLists.txt")
        return 1
    sources, ipc, tools = plugin_sources(root), ipc_sources(root), tool_modules(root)
    failed = False
    for path in args.zips:
        problems = zip_problems(path, version, sources, run=args.run, runner=runner, ipc=ipc, tools=tools)
        for p in problems:
            print("FAIL: %s %s" % (os.path.basename(path), p))
        if not problems:
            print("ok: %s" % os.path.basename(path))
        failed = failed or bool(problems)
    for p in set_problems(args.zips):
        print("FAIL: %s" % p)
        failed = True
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
