# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build the existing conservative obstacle rectangles and replay demanded edges on Metal."""
from pathlib import Path
import sys


def prepare(root):
    here = Path(__file__).resolve().parent
    bounds = (here / "bounds.inc").read_text()
    # Reuse the original board-coordinate rounding, obstacle bounds and tile bins verbatim.
    body = bounds[bounds.index("const int tiles_x"):bounds.index("auto append =")]
    call = """
    metal_edge_replay(nx_, ny_, nl_, edge_slot_.data(), offsets, ids, records);
"""
    source = root / "src/router_grid.cpp"
    text = source.read_text()
    start = text.index("void GridRouter::allocate_edge_cache()")
    end = text.index("\n}", start)
    declaration = """
#include <climits>
void metal_edge_replay(int, int, int, const int32_t*, const std::vector<int32_t>&,
                       const std::vector<int32_t>&, const std::vector<int32_t>&);
"""
    text = text[:end] + "\n" + body + call + text[end:]
    source.write_text(text.replace("namespace kr::grid_router {", declaration + "\nnamespace kr::grid_router {", 1))


if __name__ == "__main__":
    prepare(Path(sys.argv[1]))
