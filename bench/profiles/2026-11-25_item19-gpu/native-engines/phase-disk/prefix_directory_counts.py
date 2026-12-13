# SPDX-License-Identifier: AGPL-3.0-or-later
"""Count actual tile searches on the saved frontier inputs and check both full kernel states."""
import json
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from prefix_tile_directory import with_directory
from radeon_prefix import kernel_source

ROOT = Path(__file__).resolve().parent


def count(root=ROOT):
    def instrument(kernel):
        for anchor, counter in (("int lo=0,hi=p->ox;", "halo"), ("int lo=0,hi=p->height/8;", "writable")):
            # Count calls before any direct return.
            start = kernel.rindex("uint tile=", 0, kernel.index(anchor))
            kernel = kernel[:start] + f"++calls.{counter}; " + kernel[start:]
        return (kernel.replace("while (lo<hi) {", "while (lo<hi) { ++calls.binary_steps;")
                .replace("while (completed<1024)", "while (completed<::limit)"))

    rows = []
    with (ZipFile(root / "m4-queue-prefix.zip") as queue,
          ZipFile(root / "m4-patch-occupancy-halo.zip") as halo,
          TemporaryDirectory() as tmp):
        path = Path(tmp)
        def source(name):
            return queue.read("live/source/src/" + name).decode()
        kernel = kernel_source(source("patch_kernel.hpp"), source("patch_plane_decode.hpp"))
        (path / "baseline.hpp").write_text(instrument(kernel))
        alternative = with_directory(kernel)
        alternative = alternative.replace("if (directory->width) {", "if (directory->width) { ++calls.direct;")
        alternative = alternative.replace("s.directory = &directory;", "s.directory = &directory;\n"
                                          "    directory_area=directory.width ? directory.width*directory.height : 0;")
        (path / "candidate.hpp").write_text(instrument(alternative))
        exe = path / "check"
        subprocess.run(["c++", "-O2", "-std=c++20", "-ffp-contract=off", "-I", str(path),
                        str(root / "prefix_directory_check.cpp"), "-o", str(exe)], check=True)
        for name, archive, limit in (("halo", halo, 128), ("queue", queue, 1024)):
            for sample in json.loads(archive.read("summary.json"))["samples"]:
                stem = "tiles-{ordinal}-{part}".format(**sample)
                for suffix in (".bin", ".device"):
                    (path / (stem + suffix)).write_bytes(archive.read(stem + suffix))
                output = subprocess.check_output([exe, path / (stem + ".bin"), path / (stem + ".device"),
                                                  str(limit)], text=True)
                keys = ("rectangle_cells_used", "committed", "writable_calls", "halo_calls",
                        "original_binary_steps", "remaining_binary_steps", "direct_calls")
                row = dict(zip(keys, map(int, output.split()), strict=True))
                assert row["committed"] == sample["committed"]
                rows.append(dict(suite=name, **{k:sample[k] for k in ("ordinal", "part", "phase", "holdout")}, **row))
    return rows


if __name__ == "__main__":
    print(json.dumps(count(), indent=2))
