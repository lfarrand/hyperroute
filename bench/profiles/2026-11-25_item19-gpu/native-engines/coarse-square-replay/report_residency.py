# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reopen the frozen six-build residency study and summarize observed host timings."""
import argparse
import hashlib
import json
from pathlib import Path, PureWindowsPath
from statistics import median
from zipfile import ZIP_DEFLATED, ZipFile

from residency import MODES, SIZES, order, sha, validate


def interval(values):
    return f"{median(values):.3f} [{min(values):.3f}–{max(values):.3f}]"


def report(study, install_pins, output):
    runs = study / "runs"
    settings = json.loads((runs / "settings.json").read_bytes())
    with ZipFile(Path(__file__).with_name("video-squares.zip")) as captures:
        inputs = {f"build-{b}.bin": hashlib.sha256(captures.read(f"captures/build-{b}.bin")).hexdigest()
                  for b in SIZES}
    schedule = order()
    if settings["order"] != list(map(list, schedule)) or settings["batch_capacity"] != 256 or settings["inputs"] != inputs:
        raise ValueError("capture, submission size or trial schedule changed")

    def pins(path):
        return {PureWindowsPath(p["Path"]).name: p["Hash"].lower() for p in json.loads(path.read_bytes())}

    artifacts = pins(study / "pins.json")
    nightly = pins(install_pins)
    for name, checksum in artifacts.items():
        if name in ("amdhip64_7.dll", "amd_comgr.dll"):
            actual = nightly[name]
        else:
            actual = sha(study / name)
        if actual != checksum:
            raise ValueError(f"artifact pin differs: {name}")
    if settings["binaries"] != {k: artifacts[k] for k in ("residency.exe", "amdhip64_7.dll", "amd_comgr.dll")}:
        raise ValueError("measured binaries differ from pinned build")
    names = {f"{i}-{b}-{m}.json" for i, b, m in schedule}
    if {p.name for p in runs.iterdir()} != names | {"settings.json"}:
        raise ValueError("unexpected or incomplete residency results")
    totals = {}
    negative = 0
    for trial, build, mode in schedule:
        r = json.loads((runs / f"{trial}-{build}-{mode}.json").read_bytes())
        if (r["round"], r["build"]) != (trial, build):
            raise ValueError("trial identification changed")
        validate(r, mode, build)
        batches = r["batches"]
        stages = ("upload_ms", "kernel_ms", "download_ms")
        negative += sum(s[k] < 0 for s in batches for k in stages)
        fields = {k: r[k] / 1e6 for k in ("wall_ns", "setup_ns", "initial_upload_ns")}
        fields.update({k: sum(s[k] for s in batches) / 1e6 for k in ("pack_ns", "enqueue_ns", "wait_ns")})
        fields.update({k: sum(s[k] for s in batches) for k in stages})
        totals[trial, build, mode] = fields

    def times(mode, field, builds):
        return interval([sum(totals[i, b, mode][field] for b in builds) for i in range(1, 8)])

    lines = ["# StudyPC timings for six captured video searches", "",
             "Times are median milliseconds [minimum–maximum] over seven shuffled rounds. "
             "Each arm priced the same 21,108 requested squares. The native checker poisoned its output and "
             "compared every price with the saved scalar bits after both the warm-up and measured pass.", "",
             "| Build | Squares | CPU | Staged HIP | Resident HIP |",
             "|---|---:|---:|---:|---:|"]
    for b, n in SIZES.items():
        lines.append(f"| {b} | {n:,} | " + " | ".join(times(m, "wall_ns", [b]) for m in MODES) + " |")
    lines.extend(["| Six-build sum per round | 21,108 | " +
                  " | ".join(times(m, "wall_ns", SIZES) for m in MODES) + " |", "",
                  "Each timing process prepared one build. Setup includes initial device selection and allocation. "
                  "The initial resident upload is a component of setup. Host packing, enqueue and wait are "
                  "components of the measured pass. It also includes retrieving event readings and copying back "
                  "the CPU-visible results.", "",
                  "| Six-build sum per round (ms) | CPU | Staged HIP | Resident HIP |",
                  "|---|---:|---:|---:|"])
    stages = [("Setup", "setup_ns"), ("Initial upload", "initial_upload_ns"), ("Host packing", "pack_ns"),
              ("Host enqueue", "enqueue_ns"), ("Host wait", "wait_ns")]
    if negative == 0:
        stages.extend([("Device upload", "upload_ms"), ("Device kernel", "kernel_ms"), ("Device download", "download_ms")])
    for label, field in stages:
        lines.append("| " + label + " | " + " | ".join(times(m, field, SIZES) for m in MODES) + " |")
    if negative:
        lines.extend(["", f"The nightly HIP runtime returned {negative} negative event intervals. "
                      "Device-stage durations are unavailable. The raw archive preserves the signed readings."])
    lines.extend(["", "These are consecutive demand batches on prepared inputs with a host wait after every submission. "
                  "The six-build sum adds each round’s observations. Whole-route time and asynchronous demand "
                  "readiness are measured in the separate live study. "
                  "[Every trial, submission, settings and build pins](studypc-residency.zip)", ""])
    (output / "studypc-residency.md").write_text("\n".join(lines))
    with ZipFile(output / "studypc-residency.zip", "w", ZIP_DEFLATED) as z:
        for path in sorted(runs.iterdir()):
            z.write(path, "runs/" + path.name)
        for name in ("pins.json", "work.log", "error.log", "benchmark.hip"):
            z.write(study / name, name)
        z.write(install_pins, "install-pins.json")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("study", "install_pins", "output"):
        p.add_argument(name, type=Path)
    args = p.parse_args()
    report(args.study, args.install_pins, args.output)
