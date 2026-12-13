# SPDX-License-Identifier: AGPL-3.0-or-later
"""Time complete fine windows, their long-search suffixes and nested coarse setup."""
import argparse
from pathlib import Path
from instrument import change


def prepare(tree):
    search = tree / "src/router_search.cpp"
    anchor = '#include "router_internal.hpp"'
    change(search, anchor, anchor + """
#include <chrono>
#include <cstdio>

namespace {
struct WindowClock {
    using Clock = std::chrono::steady_clock;
    using Duration = Clock::duration;
    const std::string& phase;
    int net, x0, y0, x1, y1;
    const long long& expansions;
    long long start_count;
    Clock::time_point start = Clock::now(), split{};
    Duration coarse{}, coarse_before_split{};
    ~WindowClock() {
        const auto end = Clock::now();
        const bool crossed = split != Clock::time_point{};
        auto ns = [](Duration d) { return static_cast<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(d).count()); };
        std::fprintf(stderr, "hr_window_clock\\t%s\\t%d %d %d %d %d %lld %lld %lld %lld %lld\\n",
                     phase.c_str(), net, x0, y0, x1, y1, expansions - start_count, ns(end - start),
                     ns(coarse), crossed ? ns(end - split) : 0, crossed ? ns(coarse - coarse_before_split) : 0);
    }
};
}
""")
    anchor = "    ++cx.search_gen;"
    change(search, anchor, """    WindowClock timer{phase_open_.name, net, rx0, ry0, rx1, ry1, cx.expansions, cx.expansions};
""" + anchor)
    old = "activate_coarse_heuristic(cx, net, valid_sources, rx0, ry0, rx1, ry1, "
    search_text = search.read_text()
    if search_text.count(old) != 2:
        raise ValueError("expected both coarse activation calls in search_window")
    for arg in ("false", "fine_stage"):
        change(search, old + arg + ")", "timed_coarse(" + arg + ")")
    first = search.read_text().index("if (!timed_coarse(false))")
    # The lambda must precede the initial activation guard and stay in scope for later rekeys.
    data = search.read_text()
    pos = data.rindex("\n    if (", 0, first)
    block = """
    auto timed_coarse = [&](bool fine_stage) {
        const auto begin = WindowClock::Clock::now();
        const bool ok = activate_coarse_heuristic(cx, net, valid_sources, rx0, ry0, rx1, ry1, fine_stage);
        timer.coarse += WindowClock::Clock::now() - begin;
        return ok;
    };
"""
    search.write_text(data[:pos] + "\n" + block + data[pos:])
    old = "        ++cx.expansions;"
    change(search, old, old + """
        if (cx.expansions - timer.start_count == 8193) {
            timer.split = WindowClock::Clock::now();
            timer.coarse_before_split = timer.coarse;
        }""")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tree", type=Path)
    prepare(parser.parse_args().tree)
