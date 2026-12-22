# SPDX-License-Identifier: AGPL-3.0-or-later
"""Instrument a private fused router to export both on-device results after static preparation."""
from pathlib import Path
import argparse

from integrate_via_signature import edit


def instrument(tree):
    grid = tree/'src/router_grid.cpp'
    edit(grid, '#include "owner_field.hpp"', '#include "owner_field.hpp"\n#include <fstream>')
    mark = '        p.via_class = static_cast<int>(via_classes_.size());'
    edit(grid, mark, '''        if (const auto* prefix = std::getenv("HR_FUSED_CAPTURE")) {
            const std::string name = std::string(prefix)+"."+std::to_string(via_classes_.size());
            auto write = [&](const auto& values, const char* ext) {
                std::ofstream f(name+ext, std::ios::binary);
                f.exceptions(std::ios::failbit | std::ios::badbit);
                f.write(reinterpret_cast<const char*>(values.data()), values.size()*sizeof(values[0]));
                f.close();
            };
            write(vc.owner_field, ".i32");
            write(vc.coarse_owner_bits, ".u32");
        }
''' + mark)
    router = tree/'src/router.cpp'
    edit(router, '#include "router_internal.hpp"', '#include "router_internal.hpp"\n#include <cstdlib>\n#include <cstdio>')
    mark = '    build_via_classes();'
    edit(router, mark, mark+r'''
    if (std::getenv("HR_FUSED_CAPTURE")) {
        std::fprintf(stderr, "fused_fields %zu\n", via_classes_.size());
        std::exit(0);
    }''')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    instrument(p.parse_args().source)
