# SPDX-License-Identifier: AGPL-3.0-or-later
"""Capture the inputs and actual stable outputs of selected large radix refills."""
from pathlib import Path
import argparse
import shutil
from retained_pivot import prepare


def instrument(source):
    path = source / "src/astar_heap.hpp"
    header = prepare(path.read_bytes(), candidate=False, observe=False)
    anchor = "        from.clear();\n        return m;"
    if header.count(anchor) != 1 or header.count("        last_ = m;") != 1:
        raise ValueError("unexpected radix redistribution")
    header = header.replace("#include <bit>", '#include "refill_capture.hpp"\n#include <bit>', 1)
    header = header.replace("        last_ = m;", "        const auto old_pivot = last_;\n        last_ = m;")
    header = header.replace(anchor, "        capture_refill(bit + 1, old_pivot, m, buckets_);\n" + anchor)
    shutil.copyfile(Path(__file__).with_name("refill_capture.hpp"), path.with_name("refill_capture.hpp"))
    path.write_bytes(header.encode())


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("source", type=Path)
    instrument(cli.parse_args().source)
