# SPDX-License-Identifier: AGPL-3.0-or-later
"""Repeat the dirty-state checks independently of the timing block."""
from pathlib import Path
import hashlib
import json
import subprocess
import sys

b = Path(sys.argv[1]).resolve()
cases = json.loads((b / "item546_fdtd.json").read_text())["cases"]
rows = {}
for key in ("9", "64", "128"):
    for arm in "ABC":
        samples = []
        for _ in range(5):
            subprocess.run(["sandbox-exec", "-p", "(version 1)(allow default)(deny network*)",
                            b / "probe", "field", key, arm, "check"], cwd=b, check=True,
                           stdout=subprocess.DEVNULL)
            hashes = {file: hashlib.sha256((b / file).read_bytes()).hexdigest()
                      for file in ("zero", "dirty", "again", "field")}
            if hashes != cases[key]["reset"][arm] or hashes["zero"] != hashes["again"]:
                raise ValueError((key, arm, hashes))
            samples.append(hashes)
        rows[key + arm] = samples
(b / "reset.json").write_text(json.dumps(rows, indent=2) + "\n")
