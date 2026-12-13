# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check and time CPU, resident HIP and host-to-host HIP radix partitions on saved refills."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import random
import subprocess


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def trial_order(records):
    rng = random.Random(19064)
    modes = ("cpu", "resident", "staged")
    order = []
    for rnd in range(8):
        for row in records:
            arms = list(modes)
            rng.shuffle(arms)
            order.extend((rnd, row["file"], mode) for mode in arms)
    return order


def verify(row, trial, record):
    rnd, name, mode = trial
    tokens = row["stdout"].split()
    if (row["round"], row["file"], row["mode"]) != (rnd, name, mode) or len(tokens) != 4:
        raise ValueError("trial identity differs")
    if tokens[:3] != ["ok", mode, str(record["keys"])]:
        raise ValueError("device or CPU failed to confirm partition")
    ms = float(tokens[3])
    if not math.isfinite(ms) or ms <= 0 or ms != row["host_ms"]:
        raise ValueError("invalid host duration")


def run(root):
    records = json.loads((root / "checked.json").read_bytes())
    if [r["file"] for r in records] != [f"refill-{w}.bin" for w in range(13, 21)]:
        raise ValueError("expected eight size strata")
    files = {r["file"]: r for r in records}
    for name, r in files.items():
        if digest(root / name) != r["sha256"]:
            raise ValueError(f"changed input {name}")
    exe = root / "refill-hip.exe"
    order = trial_order(records)
    out = root / "runs"
    out.mkdir(exist_ok=True)
    settings = dict(images={p: digest(root / p) for p in (exe.name, "amdhip64_7.dll", "amd_comgr.dll")},
                    input_manifest=digest(root / "checked.json"), order=[list(t) for t in order],
                    device="AMD Radeon RX 9070 XT", groupsize=64)
    cfg = out / "settings.json"
    if cfg.exists():
        if json.loads(cfg.read_bytes()) != settings:
            raise ValueError("saved setup differs")
    else:
        if any(out.iterdir()):
            raise ValueError("existing rows without settings")
        cfg.write_text(json.dumps(settings, indent=2) + "\n")
    journal = out / "runs.jsonl"
    raw = journal.read_bytes() if journal.exists() else b""
    if raw and not raw.endswith(b"\n"):
        raise ValueError("partial journal line")
    done = list(map(json.loads, raw.splitlines()))
    if len(done) > len(order):
        raise ValueError("extra trials")
    for trial, row in zip(order, done):
        verify(row, trial, files[trial[1]])
    if len(done) == len(order):
        return
    # One process owns all eight inputs. Its buffer allocations survive from warm-up
    # through the last round. Recovery requires explicitly identified warm-up rows.
    with (out / "device-error.log").open("a") as err, journal.open("a") as log:
        proc = subprocess.Popen([str(exe), *files], cwd=root, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                stderr=err, text=True, bufsize=1)
        try:
            def startup():
                line = proc.stdout.readline().strip()
                with (out / "startup.log").open("a") as startup_log:
                    print(line, file=startup_log)
                return line
            if startup() != "device " + settings["device"]:
                raise ValueError("unexpected HIP device")
            for r in records:
                if startup().split() != ["ready", str(r["keys"]), str(r["minimum"])]:
                    raise ValueError("input or CPU oracle differs")
            def measure(trial):
                rnd, name, mode = trial
                proc.stdin.write(f"{list(files).index(name)} {mode}\n")
                proc.stdin.flush()
                line = proc.stdout.readline().strip()
                tokens = line.split()
                if len(tokens) != 4:
                    raise ValueError(f"missing confirmed trial: {line!r}")
                row = dict(round=rnd, file=name, mode=mode, stdout=line, host_ms=float(tokens[3]))
                verify(row, trial, files[name])
                return row
            if done:
                with (out / "recovery-warmups.jsonl").open("a") as recovery:
                    for trial in order[:3 * len(files)]:
                        print(json.dumps(measure(trial)), file=recovery, flush=True)
            for trial in order[len(done):]:
                print(json.dumps(measure(trial)), file=log, flush=True)
            proc.stdin.close()
            if proc.wait() != 0:
                raise RuntimeError("HIP process exited unsuccessfully")
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("study", type=Path)
    run(cli.parse_args().study.resolve())
