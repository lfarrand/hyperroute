#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Shrink a `tools/bench.py --json` file for filing beside a cause ledger.

Usage:
  condense_bench.py BENCH.json BENCH_OUT_DIR CONDENSED.json

Every row is kept as bench.py wrote it, except:
  - `router_stderr` and `router_stdout` are dropped (the `--explain-unrouted` text there repeats
    `router.unrouted_details`);
  - `router.phases[].via_attempts` and `router.phases[].repeats` are dropped (per-stretch and
    per-repeat detail of the via-reduction phases, most of the file's bytes).
Two fields are added per row: `ses_sha256`, the SHA-256 of BOARD.ses in BENCH_OUT_DIR, and
`dsn_body_sha256`, that of BOARD.dsn without its first line (KiCad writes the file's own path
there, so the whole file differs between two output folders). A row whose session or DSN is
missing stops the script.
"""
import hashlib
import json
from pathlib import Path
import sys

DROPPED_ROW_FIELDS = ("router_stderr", "router_stdout")
DROPPED_PHASE_FIELDS = ("via_attempts", "repeats")


def sha256(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def dsn_body_sha256(path):
    """SHA-256 of a DSN after its first line, which holds the path KiCad exported it to."""
    return hashlib.sha256(Path(path).read_bytes().split(b"\n", 1)[1]).hexdigest()


def condense(rows, out_dir):
    out = []
    for row in rows:
        row = {k: v for k, v in row.items() if k not in DROPPED_ROW_FIELDS}
        if "router" in row:
            router = dict(row["router"])
            router["phases"] = [{k: v for k, v in phase.items() if k not in DROPPED_PHASE_FIELDS}
                                for phase in router.get("phases", [])]
            row["router"] = router
        row["ses_sha256"] = sha256(Path(out_dir) / (row["board"] + ".ses"))
        row["dsn_body_sha256"] = dsn_body_sha256(Path(out_dir) / (row["board"] + ".dsn"))
        out.append(row)
    return out


def main(argv):
    if len(argv) != 4:
        print(__doc__, file=sys.stderr)
        return 64
    rows = json.loads(Path(argv[1]).read_text(encoding="utf-8"))
    Path(argv[3]).write_text(json.dumps(condense(rows, argv[2]), indent=1) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
