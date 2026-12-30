#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline Palace dispatch. Input JSON maps variations to a mesh and one Driven deck per port."""
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import copy
import ctypes
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess

import em3d_palace as em
from em3d_palace import number, require
from em3d_palace_amr import column, delta


def probe(backend):
    """Query the visible accelerator runtime. Palace support is verified separately at launch."""
    result = dict(backend=backend, devices=[], mpi=shutil.which("palace-mpiexec") or shutil.which("mpirun"),
                  palace=shutil.which("palace"))
    if backend == "CPU":
        return result
    require(backend in ("HIP", "CUDA"), "Expected HIP or CUDA")
    try:
        if backend == "HIP":
            hip = ctypes.CDLL("libamdhip64.so")
            count = ctypes.c_int()
            require(hip.hipGetDeviceCount(ctypes.byref(count)) == 0, "HIP unavailable")
            for i in range(count.value):
                name = ctypes.create_string_buffer(256)
                size = ctypes.c_size_t()
                if hip.hipDeviceGetName(name, len(name), i) == 0 and hip.hipDeviceTotalMem(ctypes.byref(size), i) == 0:
                    result["devices"].append(dict(name=name.value.decode(), total_mib=size.value//2**20))
        else:
            output = subprocess.check_output(["nvidia-smi", "--query-gpu=name,memory.total",
                                              "--format=csv,noheader,nounits"], text=True, timeout=10)
            for row in output.splitlines():
                name, mib = row.rsplit(",", 1)
                result["devices"].append(dict(name=name, total_mib=int(mib)))
    except (AttributeError, ValueError, OSError, subprocess.SubprocessError):
        result["devices"] = []
    return result


def admit(caps, ranks, threads, workers, ram_mib, rank_mib, vram_mib, gpu_rank_mib):
    require(all(type(n) is int and n > 0 for n in (ranks, threads, workers, ram_mib, rank_mib, gpu_rank_mib))
            and type(vram_mib) is int and vram_mib >= 0, "Invalid resource limits")
    require(ranks*workers*rank_mib <= ram_mib, "RAM admission denied")
    device, events = "CPU", []
    if caps["backend"] != "CPU":
        limit = min([vram_mib] + [d["total_mib"] for d in caps["devices"]])
        if caps["devices"] and ranks*workers*gpu_rank_mib <= limit:
            device = "GPU"
        else:
            events.append(dict(event="DeviceBackoff", engine="cpu", reason="VRAM" if caps["devices"] else "unavailable"))
    return dict(device=device, events=events, ranks=ranks, threads=threads, rank_mib=rank_mib,
                backend=caps["backend"])


def schedule(variations, hz, workers, chunk, solve):
    """solve(name, one_based_drive, frequencies) returns one complex column per frequency."""
    require(variations and hz and workers > 0 and chunk > 0 and
            all(number(f) > 0 for f in hz) and sorted(set(hz)) == list(hz), "Invalid sweep")
    jobs, tables = [], {}
    for name, ports in sorted(variations.items()):
        require(type(ports) is int and ports > 0 and re.fullmatch(r"[A-Za-z0-9_-]+", name), "Invalid variation")
        tables[name] = [(f, [[None]*ports for _ in range(ports)]) for f in hz]
        for j in range(ports):
            jobs.extend((name, j, k) for k in range(0, len(hz), chunk))
    with ThreadPoolExecutor(max_workers=workers) as pool:
        future = {pool.submit(solve, name, j+1, hz[k:k+chunk]): (name, j, k) for name, j, k in jobs}
        for task in as_completed(future):
            name, j, k = future[task]
            rows = task.result()
            require(len(rows) == len(hz[k:k+chunk]), "Missing frequency")
            for offset, col in enumerate(rows):
                require(len(col) == variations[name], "Missing port")
                for i, value in enumerate(col):
                    tables[name][k+offset][1][i][j] = value
    for samples in tables.values():
        em.audit(samples, .001)
    return tables


def parity(tables, golden):
    require(tables and tables.keys() == golden.keys(), "Reference variations differ")
    error = 0
    for name, samples in tables.items():
        for (f, a), (g, b) in zip(samples, golden[name], strict=True):
            require(f == g, "Reference frequency mismatch")
            error = max(error, delta(a, b))
    require(error <= 1e-4, "Rank parity failure")
    return error


def export(root, tables, ohm=50):
    """Keep runtime and device provenance outside the canonical network manifest."""
    require(number(ohm) > 0, "Invalid reference impedance")
    manifest = dict(schema="kr.em3d.palace.parallel", schema_version=1, variations=[])
    for name, samples in sorted(tables.items()):
        ports = len(samples[0][1])
        path = root/f"{name}.s{ports}p"
        # Remove last-bit MPI reduction noise only after auditing unrounded values.
        def canonical(z):
            return complex(round(z.real, 10) or 0, round(z.imag, 10) or 0)
        rounded = [(f, [[canonical(z) for z in row] for row in s]) for f, s in samples]
        em.write_touchstone(path, rounded, ohm)
        manifest["variations"].append(dict(name=name, touchstone=path.name, ohm=ohm,
                                           frequencies_hz=[f for f, _ in samples], ports=ports))
    em.write_json(root/"manifest.json", manifest)
    return manifest


def launch(folder, deck, plan, timeout):
    folder.mkdir(parents=True)
    deck["Solver"]["Device"] = plan["device"]
    em.write_json(folder/"deck.json", deck)
    argv = ["prlimit", f"--as={plan['rank_mib']*2**20}", "--", "palace", "-np", str(plan["ranks"]),
            "-nt", str(plan["threads"]), "deck.json"]
    env = dict(os.environ, LC_ALL="C", OMP_NUM_THREADS=str(plan["threads"]), OPENBLAS_NUM_THREADS="1")
    result = subprocess.run(argv, cwd=folder, env=env, text=True, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, timeout=timeout, check=False)
    log = result.stdout
    require(result.returncode == 0 and "did not converge" not in log.lower(), log[-500:])
    if plan["device"] == "GPU":
        require(re.search(r"Device configuration:.*"+plan["backend"].lower(), log, re.I), "GPU backend inactive")
    stats = json.loads((folder/"out/palace.json").read_text())["Problem"]
    require(stats["MPISize"] == plan["ranks"] and stats["OpenMPThreads"] == plan["threads"],
            "Palace did not honor parallelism")


def run(root, variations, hz, *, ranks=1, threads=1, workers=1, chunk=16, backend="CPU",
        ram_mib=16384, rank_mib=2048, vram_mib=0, gpu_rank_mib=2048, timeout=300, golden=None, ohm=50):
    caps = probe(backend)
    if not caps["palace"] or not shutil.which("prlimit"):
        return dict(status="unavailable")
    events = []
    try:
        plan = admit(caps, ranks, threads, workers, ram_mib, rank_mib, vram_mib, gpu_rank_mib)
        events = plan["events"]
        require(number(ohm) > 0, "Invalid reference impedance")
        root.mkdir(parents=True)
        counts = {name: len(v["decks"]) for name, v in variations.items()}

        def solve(name, drive, freqs):
            variation = variations[name]
            deck = copy.deepcopy(variation["decks"][drive-1])
            deck["Model"]["Mesh"] = str(Path(variation["mesh"]).resolve(strict=True))
            deck["Problem"]["Output"] = "out"
            for port in deck.get("Boundaries", {}).get("LumpedPort", []):
                require(port.get("R") == ohm, "Inconsistent port reference")
            # Every chunk must start from the same state as an unpartitioned sweep.
            # Palace otherwise uses the preceding frequency as a warm start.
            linear = deck["Solver"].setdefault("Linear", {})
            linear["InitialGuess"] = False
            linear["Tol"] = min(number(linear.get("Tol", 1e-10)), 1e-10)
            driven = deck["Solver"]["Driven"]
            require(not driven.get("AdaptiveTol"), "Validate PROM sweeps with the AMR adapter")
            step = freqs[1]-freqs[0] if len(freqs) > 1 else freqs[0]
            require(all(math.isclose(f, freqs[0]+step*i, rel_tol=1e-12) for i, f in enumerate(freqs)),
                    "Nonuniform chunk")
            driven.update(MinFreq=freqs[0]/1e9, MaxFreq=freqs[-1]/1e9, FreqStep=step/1e9, SaveStep=0)
            folder = root/"jobs"/name/str(drive)/str(freqs[0])/plan["device"]
            launch(folder, deck, plan, timeout)
            return column(folder/"out", freqs, drive, counts[name])

        try:
            tables = schedule(counts, hz, workers, chunk, solve)
        except (OSError, ValueError, subprocess.TimeoutExpired):
            if plan["device"] != "GPU":
                raise
            events.append(dict(event="DeviceBackoff", engine="cpu", reason="GPU solve failed"))
            plan["device"] = "CPU"
            tables = schedule(counts, hz, workers, chunk, solve)
        if isinstance(golden, Path):
            golden = {name: em.touchstone(golden/f"{name}.s{ports}p", ports, ohm)
                      for name, ports in counts.items()}
        error = parity(tables, golden) if golden is not None else None
        manifest = export(root, tables, ohm)
        return dict(status="pass", manifest=manifest, dispatch=plan, max_delta_s=error)
    except (OSError, KeyError, IndexError, ValueError, OverflowError, subprocess.TimeoutExpired) as exc:
        return dict(status="unresolved", events=events, diagnostic=str(exc))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("--output", required=True, type=Path)
    for name, default in (("ranks", 1), ("threads", 1), ("workers", 1), ("chunk", 16),
                          ("ram-mib", 16384), ("rank-mib", 2048), ("vram-mib", 0), ("gpu-rank-mib", 2048)):
        parser.add_argument("--"+name, type=int, default=default)
    parser.add_argument("--golden", type=Path, help="Directory of one-rank reference networks")
    parser.add_argument("--ohm", type=float, default=50)
    parser.add_argument("--backend", choices=("CPU", "CUDA", "HIP"), default="CPU")
    opts = vars(parser.parse_args(argv))
    path, root = opts.pop("input"), opts.pop("output")
    data = json.loads(path.read_text())
    for variant in data["variations"].values():
        variant["mesh"] = path.parent/variant["mesh"]
    report = run(root, data["variations"], data["frequencies_hz"], **opts)
    print(json.dumps(report, sort_keys=True))
    return 0 if report["status"] == "pass" else 1


if __name__ == "__main__":
    raise SystemExit(main())
