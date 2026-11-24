#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Run a command without opening a console window on Windows, passing its output and exit code through.

Usage:
  python3 tools/hidden.py [--] COMMAND [ARGS...]
  python3 tools/hidden.py ctest --test-dir build -C Release -j 8

On Windows, starts COMMAND with CREATE_NO_WINDOW inside a job object and streams its stdout and
stderr to this process's stdout and stderr. Children COMMAND starts inherit its hidden console,
so a test runner such as ctest opens no desktop window even when the caller itself has no console.
On POSIX, runs COMMAND unchanged.
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from kicad_roundtrip import run_hidden  # noqa: E402


def main(argv=None):
    args = list(sys.argv[1:] if argv is None else argv)
    if not args:
        print(__doc__, file=sys.stderr)
        return 64
    if args[0] in ("-h", "--help"):
        print(__doc__)
        return 0
    if args[0] == "--":
        args = args[1:]
        if not args:
            print(__doc__, file=sys.stderr)
            return 64
    try:
        return run_hidden(args).returncode
    except KeyboardInterrupt:
        return 130
    except OSError as e:
        print("hidden.py: %s: %s" % (args[0], e), file=sys.stderr)
        return 127


if __name__ == "__main__":
    sys.exit(main())
