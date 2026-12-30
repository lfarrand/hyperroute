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

--sources reads a version of three or more parts ("0.1.0") wherever it is written: it cannot be a
number. One of fewer parts ("1.0", "2") is also how a number is written, and `scale = 1.0` is no
copy of the version, so it counts only inside a string on a line that names a version (spells_out).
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


# What a line holds when it states a version of ours: the word, or the product's name.
VERSION_WORD = re.compile(r"version|hyperroute", re.IGNORECASE)
# External wire/document standard declarations whose fixed format version is not HyperRoute's version.
EXTERNAL_FORMAT_VERSION = re.compile(
    r"<\?xml\s+version=|REQ-IF-VERSION|fmi2GetVersion|fmiVersion=|VersionedProcessProfile",
    re.IGNORECASE,
)


def in_string(line, start, end):
    """Whether line[start:end] is text of a string literal: inside double quotes (an odd number of
    them, not escaped, before it on the line), or wrapped in single quotes, with or without a "v"
    in front. Double quotes are counted and single ones are not, because an apostrophe is also a
    digit separator in C++ and a letter in a comment."""
    before = line[:start]
    if len(re.findall(r'(?<!\\)"', before)) % 2 == 1:
        return True
    return re.search(r"'v?$", before) is not None and line[end:end + 1] == "'"


def spells_out(text, version):
    """Whether a source text holds the version as a literal. It never counts inside a longer
    number ("11.0", "1.05" and "1.0.3" are not "1.0"). A version of three or more parts counts
    anywhere. One of fewer parts is also an ordinary number, so it counts only where it is text
    and not a number: inside a string (in_string), on a line that names a version (VERSION_WORD).
    `"hyperroute 1.0"`, `__version__ = '1.0'` and `"version": "1.0"` count; `scale = 1.0`,
    `"must be within [0.0, 1.0]"` and `double format_version = 1.0;` do not."""
    pat = re.compile(r"(?<![0-9.])" + re.escape(version) + r"(?![0-9.])")
    if version.count(".") >= 2:
        return pat.search(text) is not None
    return any(in_string(line, m.start(), m.end())
               for line in text.splitlines()
               if VERSION_WORD.search(line) and not EXTERNAL_FORMAT_VERSION.search(line)
               for m in pat.finditer(line))


def spelled_out(version, root=ROOT, dirs=SOURCE_DIRS, exts=SOURCE_EXTS):
    """Source files (relative paths) that contain the version as a literal (spells_out)."""
    found = []
    for d in dirs:
        for dirpath, _, files in os.walk(os.path.join(root, d)):
            for name in sorted(files):
                if not name.endswith(exts) or name.endswith(".in"):
                    continue
                path = os.path.join(dirpath, name)
                with open(path, encoding="utf-8", errors="replace") as f:
                    if spells_out(f.read(), version):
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
