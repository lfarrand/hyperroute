# SPDX-License-Identifier: AGPL-3.0-or-later
"""Apply once to an isolated copy of cf53e5e. Capture changes no search decisions."""
from pathlib import Path
import sys

root = Path(sys.argv[1]) / "src"
p = root / "router_search.cpp"
s = p.read_text()
needle = "        cx.coarse_expansions += hexp;"
if s.count(needle) != 1 or '"calls.tsv"' in s:
    raise ValueError("Expected the unmodified CPU capture point")
p.write_text('#include <fstream>\n' + s.replace(needle, Path(__file__).with_name("capture.inc").read_text() + '\n' + needle))
p = root / "heuristic.hpp"
s, fine = p.read_text().split("class FineBackwardHeuristic {")
fine = fine.replace("public:", """public:
    uint32_t capture_hash = 0;
    float capture_stop() const { return stop_f_; }""", 1)
fine = fine.replace("        next_gen();", "        capture_hash = 2166136261u;\n        next_gen();", 1)
needle = "            ++my_exp;"
assert fine.count(needle) == 1
fine = fine.replace(needle, needle + """
            // Relative IDs preserve the full board's (layer, y, x) tie order.
            const int local_id = (v / layer_stride * (ry1-ry0+1) + v % layer_stride / nx_ - ry0) *
                                 (rx1-rx0+1) + v % nx_ - rx0;
            capture_hash = (capture_hash ^ static_cast<uint32_t>(local_id)) * 16777619u;
            capture_hash = (capture_hash ^ std::bit_cast<uint32_t>(fu)) * 16777619u;""")
p.write_text(s + "class FineBackwardHeuristic {" + fine)
