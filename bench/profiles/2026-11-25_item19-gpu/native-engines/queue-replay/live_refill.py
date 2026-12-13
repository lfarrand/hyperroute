# SPDX-License-Identifier: AGPL-3.0-or-later
"""Install private live Metal refills for source buckets containing at least 262144 keys."""
import argparse
from pathlib import Path
import shutil
from retained_pivot import prepare


def instrument(root):
    src = root / "src"
    heap = src / "astar_heap.hpp"
    header = prepare(heap.read_bytes(), candidate=False, observe=False)
    anchor = "        if (from.size() == 1) {"
    if header.count(anchor) != 1:
        raise ValueError("unexpected refill site")
    header = header.replace("#include <bit>", '#include "live_refill.hpp"\n#include <bit>', 1)
    header = header.replace(anchor, """        if (from.size() >= 262144 && metal_refill(buckets_, bit + 1, last_, non_empty_))
            return last_;
""" + anchor)
    here = Path(__file__).parent
    for name in ("live_refill.hpp", "live_refill.mm", "refill_input.hpp"):
        shutil.copyfile(here / name, src / name)
    shader = (here / "refill.metal").read_text()
    (src / "refill_source.hpp").write_text('inline constexpr char refill_source[] = R"HRMSL(' + shader + ')HRMSL";\n')
    with (root / "CMakeLists.txt").open("a") as cm:
        cm.write("""
target_sources(kr_core PRIVATE src/live_refill.mm)
set_source_files_properties(src/live_refill.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc;-std=c++20")
""")
    heap.write_bytes(header.encode())


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("source", type=Path)
    instrument(cli.parse_args().source)
