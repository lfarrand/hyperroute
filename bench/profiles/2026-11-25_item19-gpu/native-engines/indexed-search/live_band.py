# SPDX-License-Identifier: AGPL-3.0-or-later
"""Measure exact priority-band coverage on the accepted pop stream of the unchanged CPU search."""
import argparse
from pathlib import Path
import shutil


def prepare(src):
    here = Path(__file__).resolve().parent
    search = src / "src/router_search.cpp"
    code = search.read_text()
    replacements = [
        ('#include "router_internal.hpp"', '#include "router_internal.hpp"\n#include "live_band.hpp"'),
        ('    const long long e_start = cx.expansions;\n    while (!open.empty()) {',
         '    indexed_search::LiveBand priority_band(rx1-rx0+1, ry1-ry0+1, nl_);\n'
         '    const long long e_start = cx.expansions;\n    while (!open.empty()) {'),
        ('            cx.rekey_buf.clear();\n            while (!open.empty()) {',
         '            cx.rekey_buf.clear();\n            priority_band.rekey();\n'
         '            while (!open.empty()) {\n                ++priority_band.drained;'),
        ('        if (!std::isfinite(hn) || (nrec.flags & kFlagExpanded)) continue;\n        ++cx.expansions;',
         '        if (!std::isfinite(hn) || (nrec.flags & kFlagExpanded)) {\n'
         '            ++priority_band.filtered;\n            continue;\n        }\n'
         '        priority_band.accepted(top, l, x-rx0, y-ry0);\n        ++cx.expansions;')
    ]
    for old, new in replacements:
        if code.count(old) != 1:
            raise ValueError("unexpected fine-search source around " + old[:64])
        code = code.replace(old, new)
    for name in ("live_band.hpp", "priority_band.hpp"):
        shutil.copyfile(here / name, src / "src" / name)
    search.write_text(code)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("src", type=Path)
    prepare(p.parse_args().src)
