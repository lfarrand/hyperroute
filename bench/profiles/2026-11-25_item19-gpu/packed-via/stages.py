# SPDX-License-Identifier: AGPL-3.0-or-later
"""Rotate scalar, packed CPU and early-start Vulkan on the 29 prepared DSNs."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
from time import perf_counter

p = argparse.ArgumentParser()
p.add_argument("capture", type=Path)
p.add_argument("out", type=Path)
args = p.parse_args()
args.out.mkdir(exist_ok=False)
boards = json.loads((args.capture/"input-manifest.json").read_text(encoding="utf-8-sig"))["boards"]
if len(boards) != 29:
    raise ValueError("Expected both benchmark suites")
for rnd in range(4):
    for name in (list(boards) if rnd % 2 == 0 else reversed(list(boards))):
        path = args.capture/"ab/dsns"/(name+".dsn")
        meta = boards[name]
        if hashlib.sha256(path.read_bytes()).hexdigest() != meta["dsn_sha256"]:
            raise ValueError("DSN checksum mismatch")
        modes = ["scalar", "cpu", "gpu"]
        shift = (rnd-1) % 3
        for mode in (["verify"] if rnd == 0 else modes[shift:]+modes[:shift]):
            env = {k:v for k,v in os.environ.items() if not k.startswith(("HR_VIA_", "HR_PACKED_"))}
            env.update(HR_VIA_STAGE_ONLY="1", HR_PACKED_VIA=mode)
            if mode in ("verify", "gpu"):
                env["HR_VIA_SHADER"] = str(Path("packed.spv").resolve())
            if mode == "gpu":
                env["HR_VIA_EARLY"] = "1"
            start = perf_counter()
            proc = subprocess.run([Path("build/hyperroute.exe").resolve(), "--input", path, "--output",
                                   args.out/"unused.ses", "--threads", "1", "--large-pages", *meta["project_rules"]],
                                  env=env, capture_output=True, text=True, timeout=600)
            wall = 1000*(perf_counter()-start)
            if proc.returncode:
                raise RuntimeError(proc.stderr)
            pairs = []
            stage = None
            for line in proc.stderr.splitlines():
                cols = line.split()
                if line.startswith("prepare to via end "):
                    stage = float(cols[-2])
                if line.startswith("packed-pair "):
                    pairs.append(dict(index=int(cols[1]), cells=int(cols[2]), disk=int(cols[3]),
                                      pair=int(cols[4]), arm=modes[int(cols[5])], ms=float(cols[6])))
            if stage is None:
                raise RuntimeError(f"Missing stage for {name}")
            row = dict(board=name, round=rnd, mode=mode, prepare_ms=stage, wall_ms=wall,
                       dsn_sha256=meta["dsn_sha256"], scans=pairs)
            with (args.out/"runs.jsonl").open("a") as f:
                f.write(json.dumps(row)+"\n")
            print(name, rnd, mode, stage, flush=True)
