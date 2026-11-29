# SPDX-License-Identifier: AGPL-3.0-or-later
"""Publish StudyPC refill trial intervals after reopening the eight original captures."""
import argparse
import json
from pathlib import Path, PureWindowsPath
from statistics import median
from zipfile import ZIP_DEFLATED, ZipFile

from refill_screen import digest, trial_order, verify


def read(path):
    return json.loads(path.read_bytes())


def durations(root, records, order):
    raw = (root / "runs/runs.jsonl").read_bytes()
    if not raw.endswith(b"\n"):
        raise ValueError("incomplete timing journal")
    rows = list(map(json.loads, raw.splitlines()))
    by_name = {r["file"]: r for r in records}
    groups = {}
    for trial, row in zip(order, rows, strict=True):
        rnd, name, mode = trial
        verify(row, trial, by_name[name])
        groups.setdefault((name, mode, rnd == 0), []).append(row["host_ms"])
    return groups


def publish(root, directory):
    fixture = directory / "m4-refill-partitions.zip"
    captures = read(root / "checked.json")
    images = {PureWindowsPath(p["Path"]).name: p["Hash"].lower() for p in read(root / "pins.json")}
    for pin in read(root / "source-pins.json") + read(root / "pins.json"):
        if digest(root / PureWindowsPath(pin["Path"]).name) != pin["Hash"].lower():
            raise ValueError(f"changed pinned file {pin['Path']}")
    files = {r["file"] for r in captures}
    if files != {f"refill-{w}.bin" for w in range(13, 21)} or len(captures) != 8:
        raise ValueError("expected eight original captures")
    with ZipFile(fixture) as z:
        if json.loads(z.read("checked.json")) != captures:
            raise ValueError("StudyPC and M4 capture manifests differ")
        for rec in captures:
            name = rec["file"]
            if z.read(name) != (root / name).read_bytes() or digest(root / name) != rec["sha256"]:
                raise ValueError(f"capture bytes or expected partition differ for {name}")
    order = trial_order(captures)
    device = "AMD Radeon RX 9070 XT"
    if set(images) != {"refill-hip.exe", "amdhip64_7.dll", "amd_comgr.dll"} or read(root / "runs/settings.json") != dict(
            images=images, input_manifest=digest(root / "checked.json"), order=list(map(list, order)),
            device=device, groupsize=64):
        raise ValueError("timing settings differ")
    logs = [f"device {device}"] + [f"ready {r['keys']} {r['minimum']}" for r in captures]
    if (root / "runs/startup.log").read_text().splitlines() != logs or (root / "runs/device-error.log").stat().st_size:
        raise ValueError("inspect device startup, diagnostics or recovered process before publication")
    if "Radix partition trials finished" not in (root / "work.log").read_text():
        raise ValueError("missing completion marker")
    groups = durations(root, captures, order)
    stem = "studypc-refill-partitions"
    archive = directory / (stem + ".zip")
    lines = ["# RX 9070 XT redistribution of eight captured video buckets", "",
             "Each cell gives median milliseconds [minimum–maximum] from seven interleaved measurements. "
             "One process kept the device allocations and host bucket capacities across all rounds. "
             "Round zero warmed each input and mode once before measurement.", "",
             "| Input keys | CPU | Resident HIP | Staged HIP |", "|---:|---:|---:|---:|"]
    for rec in captures:
        cells = []
        for mode in ("cpu", "resident", "staged"):
            values = groups[rec["file"], mode, False]
            cells.append(f"{median(values):.4f} [{min(values):.4f}–{max(values):.4f}]")
        lines.append(f"| {rec['keys']:,} | " + " | ".join(cells) + " |")
    lines += ["", "## Warm-up intervals in milliseconds", "",
              "| Input keys | CPU | Resident HIP | Staged HIP |", "|---:|---:|---:|---:|"]
    for rec in captures:
        cells = []
        for mode in ("cpu", "resident", "staged"):
            warm, = groups[rec["file"], mode, True]
            cells.append(f"{warm:.4f}")
        lines.append(f"| {rec['keys']:,} | " + " | ".join(cells) + " |")
    lines += ["", "The resident interval includes five kernel launches and host synchronization. "
              "The staged interval also uploads the keys, downloads the results and fills the CPU buckets. "
              "The CPU interval constructs the buckets directly. Each trial checks the popped minimum, "
              "65 counts and the complete ordered survivors against the captured CPU refill. "
              "GPU trials also check the two output guards. Verification is outside the interval.", "",
              f"[All 192 raw intervals, device logs and pins]({archive.name}) · "
              "[Original inputs and expected arrays](m4-refill-partitions.zip)"]
    with ZipFile(archive.with_suffix(".partial"), "w", ZIP_DEFLATED) as z:
        for name in ("checked.json", "source-pins.json", "pins.json", "work.log", "error.log"):
            z.write(root / name, name)
        for path in sorted((root / "runs").iterdir()):
            z.write(path, "runs/" + path.name)
    archive.with_suffix(".partial").replace(archive)
    (directory / (stem + ".md")).write_text("\n".join(lines) + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("study", type=Path)
    publish(parser.parse_args().study, Path(__file__).resolve().parent)
