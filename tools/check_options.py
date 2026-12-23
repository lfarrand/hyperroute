#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check that the command-line options are documented, and that only real ones are: every option
src/cli.cpp parses appears in its usage text (--help) and in README.md's option table, and every
option either of them names is one cli.cpp parses.

Usage: python3 tools/check_options.py [--root DIR]

Exit status 1 when the three disagree (each difference is listed), 64 on a bad command line.
"""
import argparse
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# An option token: one or two dashes and a lower-case name, not inside a word ("fine-pitch") or a
# path, and not a negative number.
OPTION = re.compile(r"(?<![\w/.-])(--?[a-z][a-z0-9]*(?:-[a-z0-9]+)*)")


def parsed_options(cli_source):
    """Options run_cli compares an argument with (`a == "--name"`). An option parsed any other way
    would be missed here, so keep that form."""
    found = set(re.findall(r'\ba\s*==\s*"(--?[a-z][a-z0-9-]*)"', cli_source))
    return found


def usage_text(cli_source):
    """The text of kUsage: its string literals joined, the KR_VERSION macro left out."""
    m = re.search(r"kUsage\s*=\s*(.*?)\)\";", cli_source, re.DOTALL)
    if not m:
        return None
    body = m.group(1) + ')";'
    parts = re.findall(r'R"\((.*?)\)"|"((?:[^"\\]|\\.)*)"', body, re.DOTALL)
    return "".join(raw or plain for raw, plain in parts)


def usage_options(cli_source):
    """Options named in the usage text."""
    text = usage_text(cli_source)
    return set(OPTION.findall(text)) if text is not None else None


def readme_options(readme):
    """Options named in the first cell of README.md's option table (rows below its
    "| Option |" header, up to the first line that isn't a table row)."""
    lines = readme.splitlines()
    try:
        start = next(i for i, line in enumerate(lines) if re.match(r"\|\s*Option\s*\|", line))
    except StopIteration:
        return None
    found = set()
    for line in lines[start + 2:]:
        if not line.startswith("|"):
            break
        first = line.split("|")[1]
        for code in re.findall(r"`([^`]*)`", first):
            found.update(OPTION.findall(code))
    return found


def differences(parsed, usage, readme):
    """Failure messages: what each source lacks or invents, compared with the parser."""
    out = []
    if usage is None:
        out.append("no kUsage text found in src/cli.cpp")
    if readme is None:
        out.append("no '| Option |' table found in README.md")
    if out:
        return out
    for name, have in (("the usage text", usage), ("README.md's option table", readme)):
        for opt in sorted(parsed - have):
            out.append("%s is parsed by src/cli.cpp but missing from %s" % (opt, name))
        for opt in sorted(have - parsed):
            out.append("%s is in %s but src/cli.cpp doesn't parse it" % (opt, name))
    return out


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--root", default=ROOT, help="repository root (default: this checkout)")
    try:
        args = ap.parse_args(argv)
    except SystemExit as e:
        return 64 if e.code else 0
    with open(os.path.join(args.root, "src", "cli.cpp"), encoding="utf-8") as f:
        cli = f.read()
    with open(os.path.join(args.root, "README.md"), encoding="utf-8") as f:
        readme = f.read()
    parsed = parsed_options(cli)
    failures = differences(parsed, usage_options(cli), readme_options(readme))
    # Check each raw literal before C++ joins the help text. MSVC limits one
    # literal to 16,380 bytes. The viewer scripts have the same limit.
    for source in ("cli.cpp", "live_scene.cpp", "live_view.cpp", "live_view_3d.cpp"):
        path = os.path.join(args.root, "src", source)
        if os.path.isfile(path):
            with open(path, encoding="utf-8") as stream:
                for literal in re.finditer(r'R"(SCENE|HR_HTML|HR_3D|)\((.*?)\)\1"', stream.read(), re.DOTALL):
                    if len(literal.group(2).encode()) > 16380:
                        failures.append(f"Split the long string literal in src/{source} for MSVC.")
    for f in failures:
        print("FAIL:", f)
    if not failures:
        print("%d options, all in the usage text and README.md" % len(parsed))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
