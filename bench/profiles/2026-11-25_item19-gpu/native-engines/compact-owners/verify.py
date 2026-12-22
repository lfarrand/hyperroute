# SPDX-License-Identifier: AGPL-3.0-or-later
"""Verify every captured field and keep the identities and retained byte counts."""
import argparse
import json
from pathlib import Path
import subprocess

from fields import digest


def verify(checker, folder):
    manifest = json.loads((folder / "fields.json").read_bytes())
    subprocess.run([checker], check=True)
    for row in manifest["boards"]:
        for field in row["fields"]:
            path = folder / field["file"]
            if digest(path) != field["sha256"]:
                raise ValueError(f"changed capture: {path}")
            result = subprocess.run([checker, path], check=True, text=True, capture_output=True)
            cells, unique, retained = map(int, result.stdout.split())
            if (cells != field["cells"] or retained > cells * 4
                    or retained != (32 * unique + 2 * ((cells + 7) // 8) if unique else cells * 4)):
                raise ValueError(f"unexpected encoded size for {path}")
            field.update(unique_tiles=unique, retained_bytes=retained)
    manifest["checker_sha256"] = digest(checker)
    return manifest


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("checker", "folder", "output"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    args.output.write_text(json.dumps(verify(args.checker, args.folder), indent=2) + "\n")
