# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run with KiCad Python from the repository root. See README.md for inputs."""
import ctypes
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, "tools")
import ab_bench as ab

root = Path(sys.argv[1]).resolve()
dest = root / "blocks"
dest.mkdir(exist_ok=True)
variants = ("base", "arm")


def write(path, data):
    path.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def exclusive():
    ab._check_slot(["kernel-base", "kernel-arm", "kr_tests", "hd_tests", "ctest", "hyperdrc", "mutate"])
    ps = subprocess.check_output(["ps", "-A", "-o", "pcpu=,comm="], text=True)
    for line in ps.splitlines():
        cpu, command = line.split(None, 1)
        if float(cpu) >= 75:
            raise RuntimeError("Other CPU load from " + Path(command).name)


def environment(path):
    subprocess.run([sys.executable, "tools/bench.py", "--check-env", "--json", path], check=True)
    info = json.loads(path.read_text())
    if not info["slot"]["exclusive"] or info["kicad"]["pcbnew_version"] != "10.0.9":
        raise RuntimeError("Check the slot and KiCad installation.")
    ab._macos_timing_state()
    return info["power"]["power_mode"]


def kernels(folder):
    protocol = {"warmup": 1}
    rows = []
    norms = {}
    with ab._timing_guard(protocol):
        for r in range(4):
            for v in variants if r in (0, 1, 3) else reversed(variants):
                exclusive()
                data = subprocess.check_output([root / ("kernel-" + v)], text=True)
                exclusive()
                for line in data.splitlines():
                    name, seconds, count, norm = line.split()
                    if not math.isclose(norms.setdefault(name, float(norm)), float(norm), rel_tol=1e-12):
                        raise ValueError(f"{name} failed the output check")
                    if r:
                        rows.append(dict(kernel=name, round=r, variant=v, seconds=float(seconds),
                                         calls=int(count), squared_norm=float(norm)))
    write(folder / "kernels.json", dict(timing=protocol, runs=rows))


def board(folder, ref):
    name = ref["board"]
    dsn = root / "inputs" / (name + ".dsn")
    if b'(host_version "10.0.9")' not in dsn.read_bytes():
        raise ValueError("Wrong DSN host")
    args = [sys.executable, "tools/ab_bench.py", "--idle", "--warmup", "1", "--rounds", "3",
            "--require-identical", "--rules-json", root / "rules.json", "--out", folder]
    for v in variants:
        args.extend(["--variant", f"{v}={root / v / 'hyperroute'}::--threads 6"])
    proc = subprocess.run([*args, dsn])
    data = json.loads((folder / "summary.json").read_text())
    if data["differences"]:
        raise ValueError(f"Different output for {name}")
    for row in data["runs"]:
        path = folder / f"r{row['round']}_{row['variant']}" / (name + ".ses")
        row["full_sha256"] = digest(path)
        if row["full_sha256"] != ref["sha256"] or row["expansions"] != ref["expansions"]:
            raise ValueError(f"Incorrect route for {name}")
    if len(data["runs"]) != 6:
        raise RuntimeError(data["failures"])
    data["dsn_sha256"] = digest(dsn)
    write(folder / "checked.json", data)
    if proc.returncode and data["timing"]["valid"]:
        raise RuntimeError("Inconsistent timing result")


def block(name, run):
    folder = dest / name
    if (folder / "complete").exists():
        return
    folder.mkdir(exist_ok=True)
    exclusive()
    mode = environment(folder / "before.json")
    try:
        run(folder)
    finally:
        after = environment(folder / "after.json")
    exclusive()
    if mode != after:
        raise RuntimeError("Power mode changed")
    (folder / "complete").touch()


def inputs():
    return {str(path.relative_to(root)): digest(path) for path in (
        root / "base" / "hyperroute", root / "arm" / "hyperroute",
        root / "kernel-base", root / "kernel-arm",
        root / "base6.jsonl", root / "rules.json", *sorted((root / "inputs").glob("*.dsn")))}


if __name__ == "__main__":
    lib = ctypes.CDLL(None)
    if lib.pthread_set_qos_class_self_np(33, 0) or lib.qos_class_self() != 33:
        raise RuntimeError("Cannot set interactive QoS")
    manifest = dest / "inputs.json"
    current = inputs()
    if manifest.exists() and current != json.loads(manifest.read_text()):
        raise RuntimeError("Use a fresh directory for changed inputs")
    write(manifest, current)
    block("kernels", kernels)
    refs = [json.loads(row) for row in (root / "base6.jsonl").read_text().splitlines()]
    if len(refs) != 29:
        raise ValueError("Expected 29 baseline routes")
    # On restart, give each unfinished board a turn before retrying a busy block.
    def order(item):
        start = dest / item["board"] / "before.json"
        return (start.stat().st_mtime_ns if start.exists() else 0, item["expansions"])

    for ref in sorted(refs, key=order):
        block(ref["board"], lambda folder: board(folder, ref))
