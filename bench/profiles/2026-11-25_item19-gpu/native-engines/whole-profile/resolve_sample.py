# SPDX-License-Identifier: AGPL-3.0-or-later
"""Resolve a sampled executable's relative addresses with its matching Windows PDB."""
import argparse
from collections import Counter
import json
from pathlib import Path
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("raw", type=Path)
    parser.add_argument("binary", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--symbolizer", default="llvm-symbolizer")
    args = parser.parse_args()
    header, *rows = args.raw.read_text().splitlines()
    hits = Counter()
    external = 0
    for row in rows:
        kind, count, *address = row.split("\t")
        if kind == "pc":
            hits[int(address[0], 16)] += int(count)
        elif kind == "external":
            external += int(count)
        else:
            raise ValueError(f"Unknown sample record {kind}")
    if not hits:
        raise ValueError("No samples inside the routing executable")
    result = subprocess.run(
        [args.symbolizer, "--relative-address", "--inlining=false", "--output-style=JSON",
         f"--obj={args.binary.resolve()}"],
        input="".join(f"{pc:#x}\n" for pc in hits), capture_output=True, text=True, check=True)
    functions = Counter()
    lines = Counter()
    functions["(external or unresolved)"] = external
    for pc, row in zip(hits, result.stdout.splitlines(), strict=True):
        entry = json.loads(row)
        if int(entry["Address"], 16) != pc:
            raise ValueError("Symbolizer address mismatch")
        site = next(iter(entry["Symbol"]), {})
        name = site.get("FunctionName", "")
        if not name or name == "??":
            functions["(external or unresolved)"] += hits[pc]
            continue
        functions[name] += hits[pc]
        if site.get("Line") and site.get("FileName"):
            file = site["FileName"].replace("\\", "/").split("/")[-1]
            lines[file, site["Line"], name] += hits[pc]
    if not any("search_window" in name for name in functions):
        raise ValueError("Routing samples could not be resolved")
    with args.output.open("x", encoding="utf-8") as out:
        print(header, file=out)
        for name, n in functions.most_common():
            print("leaf", n, name, sep="\t", file=out)
        for (file, line, name), n in lines.most_common():
            print("line", n, file, line, name, sep="\t", file=out)


if __name__ == "__main__":
    main()
