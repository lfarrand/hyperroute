# SPDX-License-Identifier: AGPL-3.0-or-later
"""Capture the immutable via-owner fields from saved board inputs and pin their identities."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
from zipfile import ZipFile


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def collect(router, inputs, output):
    root = Path(__file__).resolve().parent.parent
    boards = json.loads((inputs / "input-manifest.json").read_bytes())["boards"]
    output.mkdir(exist_ok=True)
    if any(output.iterdir()):
        raise ValueError("use a fresh field capture directory")
    results = []
    with ZipFile(root / "via-owners/metal-all-boards.zip") as z:
        for name, meta in boards.items():
            previous = json.loads(z.read(name + ".checked"))
            dsn = inputs / "ab/dsns" / (name + ".dsn")
            if digest(dsn) != previous["dsn_sha256"] or meta["project_rules"] != previous["rules"]:
                raise ValueError(f"input or rules differ for {name}")
            env = dict(os.environ, HR_GPU_ENGINE="metal", HR_OWNER_CAPTURE=str(output.resolve() / name))
            run = subprocess.run([router, "--input", dsn, "--output", output / "unused.ses", "--threads", "1",
                                  *meta["project_rules"]], capture_output=True, env=env, check=True, text=True)
            (output / (name + ".log")).write_text(run.stderr)
            fields = []
            for index, nx, ny, nets in re.findall(r"^field (\d+) (\d+) (\d+) (\d+)$", run.stderr, re.M):
                file = output / f"{name}.{index}.i32"
                count = int(nx) * int(ny)
                if int(index) != len(fields) or file.stat().st_size != count * 4:
                    raise ValueError(f"incomplete field {file}")
                fields.append(dict(file=file.name, sha256=digest(file), cells=count, nets=int(nets)))
            marker = re.findall(r"^completed static via capture (\d+)$", run.stderr, re.M)
            if marker != [str(len(fields))] or [f["cells"] for f in fields] != previous["field_sizes"]:
                raise ValueError(f"saved field dimensions differ for {name}")
            results.append(dict(board=name, dsn_sha256=previous["dsn_sha256"], rules=previous["rules"], fields=fields))
            print(name, len(fields), flush=True)
    result = dict(router_sha256=digest(router), module_sha256=digest(router.with_name("hr_gpu_metal.so")), boards=results)
    (output / "fields.json").write_text(json.dumps(result, indent=2) + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("router", "inputs", "output"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    collect(**vars(args))
