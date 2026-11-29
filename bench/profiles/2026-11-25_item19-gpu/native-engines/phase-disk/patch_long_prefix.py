# SPDX-License-Identifier: AGPL-3.0-or-later
"""Extend only the occupied-tile dispatches that reached the previous 128-pop limit."""
import argparse
import json
from pathlib import Path
from zipfile import ZipFile

from instrument import change


LIMIT = 1024


def selected():
    with ZipFile(Path(__file__).with_name("m4-patch-occupancy-halo.zip")) as archive:
        samples = json.loads(archive.read("summary.json"))["samples"]
    return [s for s in samples if s["stop"] == 0 and s["committed"] == 128]


def prepare(tree, oracle=False):
    src = tree / "src"
    search = src / "router_search.cpp"
    cases = {0: [], 1: []}
    for s in selected():
        cases[s["part"]].append(f"ordinal == {s['ordinal']}")
    guard = " || ".join(f"(part == {part} && ({' || '.join(values)}))" for part, values in cases.items())
    change(search, "at < 8321 ? 0", f"at < 8193 + {LIMIT} ? 0")
    change(search, "at < late + 128 ? 1", f"at < late + {LIMIT} ? 1")
    change(search, "        if (part >= 0 && (at == 8193 || at == late)) {",
           "        const bool extended = part >= 0 && (" + guard + ");\n"
           "        if (extended && (at == 8193 || at == late)) {")
    if oracle:
        # Keep the independent original CPU expansion code. Only append oracle
        # rows beyond the archived prefix, without preparing or dumping inputs.
        content = search.read_text()
        start = content.index("            std::ofstream raw;")
        end = content.index("            raw.close();", start) + len("            raw.close();")
        search.write_text(content[:start] + content[end:])
        change(search, "        recording = part>=0;", "        recording = extended && at >= (part==0 ? 8193 : late) + 128;")
        return
    for path, replacements in [
        (src/"patch_live.mm", ("256+128*11", "2+128*(73+12)", "data[0]>128", "2+73*128+12*i")),
        (src/"patch_kernel.hpp", ("completed<128", "2+128*73+12*completed")),
    ]:
        for original in replacements:
            change(path, original, original.replace("128", str(LIMIT)))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="previous halo source, or original CPU capture source for --oracle")
    parser.add_argument("--oracle", action="store_true")
    args = parser.parse_args()
    prepare(args.source, args.oracle)
