#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check tracked text files for absolute paths to user home folders.

Run python tools/check_local_paths.py in a Git checkout. Each exception in
local_paths.allow names a file, the SHA-256 of its matching lines (LF endings)
and a reason. A new match in the same file invalidates the exception.
"""
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
ALLOW = "tools/local_paths.allow"
# Accept both separators and doubled backslashes in Windows strings. A POSIX
# root must not be a component of a relative path or a URL. Ignore ellipses.
HOME = re.compile(
    r"(?:[a-z]:[\\/]+users[\\/]+"
    r"|[\\/]{2,}wsl(?:\.localhost|\$)[\\/]+[^\\/\"'<>|]+[\\/]+home[\\/]+"
    r"|(?:file://|-[IL]|(?<![\w./\\]))/(?:home|users|mnt/[a-z]/users)/)"
    r"(?!\.\.\.)[^\s/\\\"'<>|]+", re.IGNORECASE)


def exceptions(text):
    allowed = {}
    for number, line in enumerate(text.splitlines(), 1):
        if not line.strip() or line.startswith("#"):
            continue
        fields = line.split("\t", 2)
        if (len(fields) != 3 or not fields[0] or fields[0] in allowed
                or not re.fullmatch("[0-9a-f]{64}", fields[1]) or not fields[2].strip()):
            raise ValueError(f"line {number}: expected a unique file, SHA-256 and reason")
        allowed[fields[0]] = fields[1]
    return allowed


def matches(data):
    if data.startswith((b"\xff\xfe", b"\xfe\xff")):
        text = data.decode("utf-16", errors="replace")
    elif b"\0" in data[:8192]:
        return []
    else:
        text = data.decode("utf-8", errors="surrogateescape")
    folded = text.lower()
    if "users" not in folded and "home" not in folded:
        return []
    return [(n, line) for n, line in enumerate(text.splitlines(), 1) if HOME.search(line)]


def digest(hits):
    content = "".join(line + "\n" for _, line in hits)
    return hashlib.sha256(content.encode("utf-8", errors="surrogateescape")).hexdigest()


def problems(root):
    allowed = exceptions((root / ALLOW).read_text(encoding="utf-8"))
    tracked = subprocess.check_output(["git", "ls-files", "-z"], cwd=root)
    for raw in tracked.split(b"\0"):
        name = os.fsdecode(raw)
        if not name or name.startswith("bench/corpus/"):  # Third-party boards.
            continue
        path = root / name
        data = os.fsencode(os.readlink(path)) if path.is_symlink() else path.read_bytes()
        hits = matches(data)
        if hits and digest(hits) != allowed.pop(name, None):
            for number, _ in hits:
                yield f"{name}:{number}: user home path"
    for name in allowed:
        yield f"{ALLOW}: unused exception for {name}"


def main(root=ROOT):
    try:
        errors = list(problems(root))
    except UnicodeDecodeError:
        print(f"Invalid UTF-8 in {ALLOW}.", file=sys.stderr)
        return 1
    except ValueError as exc:
        print(f"Invalid {ALLOW}: {exc}", file=sys.stderr)
        return 1
    except (OSError, subprocess.CalledProcessError) as exc:
        print(f"Cannot check tracked paths ({type(exc).__name__}).", file=sys.stderr)
        return 1
    for error in errors:
        print(error, file=sys.stderr)
    return int(bool(errors))


if __name__ == "__main__":
    sys.exit(main())
