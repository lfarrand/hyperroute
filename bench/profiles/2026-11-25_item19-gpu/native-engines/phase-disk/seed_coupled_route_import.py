# SPDX-License-Identifier: AGPL-3.0-or-later
"""Import this complete candidate into the pinned original stripped board."""
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/'neighbour-packets'))
from qualify import kicad, qualify


def check(q, cache):
    if json.loads((q/'process.json').read_bytes())['returncode'] != 2:
        raise ValueError('incomplete route')
    version = subprocess.check_output(['kicad-cli', 'version'], text=True).strip()
    if version != '10.0.8' or kicad._pcbnew().Version() != version:
        raise ValueError('different KiCad version')
    original = cache/'via-owners-v1/imports/video'
    meta = json.loads((cache/'inputs/input-manifest.json').read_bytes())['boards']['video']
    with TemporaryDirectory() as tmp:
        result = qualify(original, q/'checks', 'video', 'video', meta, Path(tmp))
    if result != json.loads((original/'scalar.json').read_bytes()):
        raise ValueError('same-export import differs from original scalar')
    with (q/'import.json').open('x') as f:
        json.dump(dict(kicad=version, **result), f, indent=2)


if __name__ == '__main__':
    check(Path(sys.argv[1]), Path(sys.argv[2]))
