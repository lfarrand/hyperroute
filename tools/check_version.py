#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""The version is written once, in CMakeLists.txt's project(VERSION); the code gets it from the
header CMake generates (include/kr/version.hpp.in). This checks that nothing else claims one.

Usage:
  python3 tools/check_version.py                 print the version
  python3 tools/check_version.py --tag v0.2.0    fail unless the tag is "v" + the version
  python3 tools/check_version.py --sources       fail if a source file spells the version out

The release workflow runs --tag with the pushed tag, so a release can't be published under a
version the binary doesn't report. Exit status 1 on a mismatch, 64 on a bad command line.
"""
import argparse
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# Where a hand-written copy of the version would drift: the C++ sources and the plugin.
SOURCE_DIRS = ("src", "include", "kicad_plugin")
SOURCE_EXTS = (".cpp", ".hpp", ".h", ".py", ".json")


def cmake_version(text):
    """The VERSION in the project() call of a CMakeLists.txt, or None."""
    m = re.search(r"\bproject\s*\(([^)]*)\)", text, re.IGNORECASE | re.DOTALL)
    if not m:
        return None
    v = re.search(r"\bVERSION\s+([0-9]+(?:\.[0-9]+){0,3})\b", m.group(1))
    return v.group(1) if v else None


def tag_problem(tag, version):
    """Why `tag` doesn't name `version`, or None when it is exactly "v" + version."""
    if tag is None or tag == "":
        return "no tag given"
    if tag == "v" + version:
        return None
    return "tag %s does not match the version %s in CMakeLists.txt (expected v%s)" % (tag, version, version)


def spelled_out(version, root=ROOT, dirs=SOURCE_DIRS, exts=SOURCE_EXTS):
    """Source files (relative paths) that contain the version as a literal."""
    pat = re.compile(r"(?<![0-9.])" + re.escape(version) + r"(?![0-9.])")
    found = []
    for d in dirs:
        for dirpath, _, files in os.walk(os.path.join(root, d)):
            for name in sorted(files):
                if not name.endswith(exts) or name.endswith(".in"):
                    continue
                path = os.path.join(dirpath, name)
                with open(path, encoding="utf-8", errors="replace") as f:
                    if pat.search(f.read()):
                        found.append(os.path.relpath(path, root).replace(os.sep, "/"))
    return sorted(found)


def main(argv, root=ROOT):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--tag", help="a release tag to compare with the version")
    ap.add_argument("--sources", action="store_true", help="fail if a source file spells the version out")
    try:
        args = ap.parse_args(argv)
    except SystemExit as e:
        return 64 if e.code else 0
    with open(os.path.join(root, "CMakeLists.txt"), encoding="utf-8") as f:
        version = cmake_version(f.read())
    if version is None:
        print("FAIL: no project(... VERSION x.y.z) in CMakeLists.txt")
        return 1
    print(version)
    failures = []
    if args.tag is not None:
        problem = tag_problem(args.tag, version)
        if problem:
            failures.append(problem)
    if args.sources:
        for path in spelled_out(version, root):
            failures.append("%s spells out the version %s: use KR_VERSION from kr/version.hpp" % (path, version))
    for f in failures:
        print("FAIL:", f)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
