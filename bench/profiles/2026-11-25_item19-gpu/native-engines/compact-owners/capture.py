# SPDX-License-Identifier: AGPL-3.0-or-later
"""Instrument a private copy of the owner-field experiment to export static inputs only."""
import argparse
from pathlib import Path


def replace(path, old, new):
    text = path.read_text()
    if text.count(old) != 1:
        raise ValueError(f"expected one instrumentation site in {path}: {old!r}")
    path.write_text(text.replace(old, new))


def instrument(tree):
    grid = tree / "src/router_grid.cpp"
    replace(grid, '#include "owner_field.hpp"', '#include "owner_field.hpp"\n#include <fstream>\n#include <cstdlib>')
    build = "        vc.owner_field = via_owners::build(layer_owner, centres, offsets, nx_, ny_);"
    replace(grid, build, build + """
        const char* prefix = std::getenv("HR_OWNER_CAPTURE");
        if (!prefix) throw std::runtime_error("missing HR_OWNER_CAPTURE prefix");
        const auto name = std::string(prefix) + "." + std::to_string(via_classes_.size()) + ".i32";
        std::ofstream dump(name, std::ios::binary);
        dump.exceptions(std::ios::failbit | std::ios::badbit);
        dump.write(reinterpret_cast<const char*>(vc.owner_field.data()), vc.owner_field.size() * sizeof(int32_t));
        dump.close();
        std::fprintf(stderr, "field %zu %d %d %zu\\n", via_classes_.size(), nx_, ny_, plans_.size());
""")
    router = tree / "src/router.cpp"
    replace(router, '#include "router_internal.hpp"', '#include "router_internal.hpp"\n#include <cstdlib>\n#include <cstdio>')
    replace(router, "    build_via_classes();", """    build_via_classes();
    std::fprintf(stderr, "completed static via capture %zu\\n", via_classes_.size());
    std::exit(0);  // This diagnostic ends before the first routing search.
""")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tree", type=Path)
    instrument(parser.parse_args().tree)
