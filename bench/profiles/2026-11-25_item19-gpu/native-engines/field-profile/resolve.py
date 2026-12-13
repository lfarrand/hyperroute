# SPDX-License-Identifier: AGPL-3.0-or-later
"""Resolve each sampled instruction and attribute it to the routing phase active at that tick."""
import argparse
from bisect import bisect_right
from collections import Counter, defaultdict
import json
from pathlib import Path
import subprocess


def attribute(raw, log, report, resolve):
    records = raw.splitlines()
    if not records or not records[0].startswith("run\t"):
        raise ValueError("missing sampling header")
    markers = [line.split("\t") for line in log.splitlines() if line.startswith("hr_phase\t")]
    times = [int(tick) for _, tick, _ in markers]
    phases = [name for _, _, name in markers]
    if phases != [p["phase"] for p in report["phases"]] + ["router finalization"] or times != sorted(times):
        raise ValueError("phase transitions disagree with the completed route report")
    samples = []
    for line in records[1:]:
        kind, tick, *values = line.split("\t")
        if kind == "external" and not values:
            pc = None
        elif kind == "pc" and len(values) == 1:
            pc = int(values[0], 16)
        else:
            raise ValueError("invalid instruction sample")
        samples.append((int(tick), pc))
    if not samples or any(a[0] > b[0] for a, b in zip(samples, samples[1:])):
        raise ValueError("missing or unordered samples")
    symbols = resolve(sorted({pc for _, pc in samples if pc is not None}))
    counts = defaultdict(Counter)
    labels = ["process startup", *phases]
    for tick, pc in samples:
        phase = labels[bisect_right(times, tick)]
        counts[phase][symbols[pc] if pc is not None else ("(external)", "", 0)] += 1
    return dict(header=records[0], active_samples=len(samples), phases=[
        dict(phase=phase, samples=sum(counts[phase].values()), sites=[
            dict(function=f, file=file, line=line, samples=n)
            for (f, file, line), n in counts[phase].most_common()])
        for phase in dict.fromkeys(labels)])


def symbolize(addresses, binary, tool):
    command = [tool, "--relative-address", "--inlining=false", "--output-style=JSON", f"--obj={binary.resolve()}"]
    proc = subprocess.run(command, input="".join(f"{pc:#x}\n" for pc in addresses), text=True,
                          capture_output=True, check=True)
    symbols = {}
    for pc, line in zip(addresses, proc.stdout.splitlines(), strict=True):
        row = json.loads(line)
        if int(row["Address"], 16) != pc:
            raise ValueError("symbolizer returned a different address")
        site = next(iter(row["Symbol"]), {})
        name = site.get("FunctionName") or "??"
        symbols[pc] = name, (site.get("FileName") or "").replace("\\", "/").split("/")[-1], site.get("Line") or 0
    if not any("search_window" in f for f, _, _ in symbols.values()):
        raise ValueError("optimized search symbols could not be resolved")
    return symbols


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("raw", "log", "report", "binary", "output"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--symbolizer", default="llvm-symbolizer")
    args = parser.parse_args()
    result = attribute(args.raw.read_text(), args.log.read_text(), json.loads(args.report.read_text()),
                       lambda addresses: symbolize(addresses, args.binary, args.symbolizer))
    args.output.write_text(json.dumps(result, indent=2) + "\n")
