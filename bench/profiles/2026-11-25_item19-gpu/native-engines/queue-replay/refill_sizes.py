# SPDX-License-Identifier: AGPL-3.0-or-later
"""Record the sizes of all radix buckets at refill in a private owner-field build."""
import argparse
from pathlib import Path
import shutil
from retained_pivot import prepare


def instrument(source):
    heap = source / "src/astar_heap.hpp"
    header = prepare(heap.read_bytes(), candidate=False, observe=False)
    here = Path(__file__).resolve().parent
    include = '#include "refill_sizes.hpp"\n'
    anchor = "        if (from.size() == 1)"
    if header.count(anchor) != 1:
        raise ValueError("unexpected refill site")
    header = header.replace("#include <bit>", include + "#include <bit>", 1)
    header = header.replace(anchor, "        radix_refill_sizes.record(from.size());\n" + anchor)
    shutil.copyfile(here / "refill_sizes.hpp", source / "src/refill_sizes.hpp")
    heap.write_bytes(header.encode())


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("source", type=Path)
    instrument(cli.parse_args().source)
