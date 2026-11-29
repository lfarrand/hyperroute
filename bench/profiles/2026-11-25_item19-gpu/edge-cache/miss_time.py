# SPDX-License-Identifier: AGPL-3.0-or-later
"""Time a stratified sample of post-cache geometry queries in a private one-worker router."""
from pathlib import Path
import shutil
import sys


def prepare(src):
    file = src / "src/router_search.cpp"
    text = file.read_text()
    include = '#include "router_internal.hpp"'
    miss = "    ++cx.edge_misses;"
    store = "    if (v) v->store(res, std::memory_order_relaxed);"
    if any(text.count(marker) != 1 for marker in (include, miss, store)):
        raise ValueError("pinned edge lookup changed")
    shutil.copyfile(Path(__file__).with_name("miss_time.hpp"), file.with_name("miss_time.hpp"))
    text = text.replace(include, include + '\n#include "miss_time.hpp"')
    text = text.replace(miss, miss + """
    static EdgeMissTime probe;
    const bool sampled = probe.sample();
    using Clock = std::chrono::steady_clock;
    const auto start = sampled ? Clock::now() : Clock::time_point{};
""")
    file.write_text(text.replace(store, store + """
    const auto elapsed = sampled ? Clock::now() - start : Clock::duration{};
    const bool reverse = edge_slot_[n] < 0 && v;
    probe.finish(reverse ? nb : n, reverse ? ((d + 4) & 7) : d, v != nullptr, res, sampled, elapsed);"""))


if __name__ == "__main__":
    prepare(Path(sys.argv[1]))
