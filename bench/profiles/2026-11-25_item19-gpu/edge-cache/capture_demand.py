# SPDX-License-Identifier: AGPL-3.0-or-later
"""Observe the actual storage endpoint, direction and result of each default-class cache miss."""
from pathlib import Path
import shutil
import sys


def prepare(root):
    src = root / "src/router_search.cpp"
    text = src.read_text()
    include = '#include "router_internal.hpp"'
    store = "    if (v) v->store(res, std::memory_order_relaxed);"
    if text.count(include) != 1 or text.count(store) != 1:
        raise ValueError("unexpected pinned lookup")
    shutil.copyfile(Path(__file__).with_name("demand.hpp"), src.with_name("demand.hpp"))
    text = text.replace(include, include + '\n#include "demand.hpp"')
    text = text.replace(store, """    static EdgeDemand observer(nx_, ny_, nl_, edge_slot_);
    const bool reverse_slot = edge_slot_[n] < 0 && v;
    observer.miss(reverse_slot ? nb : n, reverse_slot ? ((d + 4) & 7) : d, v != nullptr, res);
""" + store)
    src.write_text(text)


if __name__ == "__main__":
    prepare(Path(sys.argv[1]))
