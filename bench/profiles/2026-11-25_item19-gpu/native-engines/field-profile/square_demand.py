# SPDX-License-Identifier: AGPL-3.0-or-later
"""Count demanded coarse track squares and cells in a private owner-field build."""
from argparse import ArgumentParser
from pathlib import Path

from prepare import replace


def instrument(source):
    path = source / "src/router_search.cpp"
    text = path.read_text()
    start = text.index("    auto eval_sq =")
    stop = text.index("    auto eval_via =", start)
    square = text[start:stop]
    square = replace(square, "        const std::size_t si =", """
        ++requested;
        const long long area = static_cast<long long>(fx1 - fx0 + 1) * (fy1 - fy0 + 1);
        requested_cells += area;
        const std::size_t si =""")
    square = replace(square, "        float best =", """
        ++scanned;
        scan_area += area;
        float best =""")
    square = replace(square, "                if (cx.corr_on", "                ++visited;\n                if (cx.corr_on")
    square = replace(square, "if (best <= 1.0f) return 1.0f;", """if (best <= 1.0f) {
                        ++unit_returns;
                        return 1.0f;
                    }""")
    text = (text[:start] + "    long long requested = 0, requested_cells = 0, scanned = 0, scan_area = 0, visited = 0, unit_returns = 0;\n"
            + square + text[stop:])
    marker = "kHeurCapMult, kHeurCapAdd, decode_fn, eval_sq, eval_via, hexp, &dir_step_);"
    text = replace(text, marker, marker + r"""
    const long long columns = (rx1 >> kHeurShift) - (rx0 >> kHeurShift) + 1;
    const long long rows = (ry1 >> kHeurShift) - (ry0 >> kHeurShift) + 1;
    const long long window_cells = static_cast<long long>(rx1 - rx0 + 1) * (ry1 - ry0 + 1) * nl_;
    std::fprintf(stderr, "hr_square_demand %d %d %lld %lld %lld %lld %lld %lld %lld %lld\n",
                 int(hard_), int(single && !p.has_neck), columns * rows * nl_, window_cells,
                 requested, requested_cells, scanned, scan_area, visited, unit_returns);""")
    path.write_text("#include <cstdio>\n" + text)


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    instrument(parser.parse_args().source)
