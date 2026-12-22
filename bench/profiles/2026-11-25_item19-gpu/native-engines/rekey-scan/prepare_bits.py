# SPDX-License-Identifier: AGPL-3.0-or-later
"""Apply the bitmap experiment to a release tree already prepared by prepare.py."""
import argparse
from pathlib import Path
from shutil import copyfile
from prepare import replace_once


def prepare_bits(root, audit):
    src = root / "src"
    header = src / "router_internal.hpp"
    text = replace_once(header.read_text(), "        std::vector<int> rekey_buf;",
                        "        detail::RekeyBits rekey_bits;")
    header.write_text('#include "rekey_bits.hpp"\n' + text)
    copyfile(Path(__file__).with_name("rekey_bits.hpp"), src / "rekey_bits.hpp")
    search = src / "router_search.cpp"
    code = search.read_text()
    original = """            cx.rekey_buf.clear();
            open.for_each_key([&](uint64_t entry) {
                const int en = detail::heap_node(entry);
                if (!(cx.nodes[en].flags & kFlagExpanded)) cx.rekey_buf.push_back(en);
            });
            if (fine_stage) heur_fine_active = true;
            else heur_b4_active = true;
            std::sort(cx.rekey_buf.begin(), cx.rekey_buf.end());
            cx.rekey_buf.erase(std::unique(cx.rekey_buf.begin(), cx.rekey_buf.end()), cx.rekey_buf.end());
            open.clear();
            for (int en : cx.rekey_buf) {
                int el, ex, ey;
                decode(en, el, ex, ey);
                const float hv = h(el, ex, ey);
                if (!std::isfinite(hv)) continue;
                push(cx.nodes[en].g + hv, en);
            }
"""
    setup = """            auto& bits = cx.rekey_bits;
            bits.prepare(cx.nodes.size());
"""
    insert = "                bits.add(en);"
    check = finish = ""
    if audit:
        setup += """            const auto entries = open.size();
            std::vector<int> sorted;
"""
        insert += "\n                sorted.push_back(en);"
        check = """            const auto survivors = sorted.size();
            const auto groups = bits.occupied.size();
            std::sort(sorted.begin(), sorted.end());
            sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
            std::size_t position = 0;
"""
        finish = """            if (position != sorted.size()) throw std::logic_error("missing rekey node");
            std::fprintf(stderr, "hr_rekey_bits %zu %zu %zu %zu %zu\\n",
                         entries, survivors, position, groups, bits.words.size());
"""
    emit = """                if (position == sorted.size() || sorted[position++] != en)
                    throw std::logic_error("changed rekey node or order");
""" if audit else ""
    replacement = setup + """            open.for_each_key([&](uint64_t entry) {
                const int en = detail::heap_node(entry);
                if (cx.nodes[en].flags & kFlagExpanded) return;
""" + insert + """
            });
            if (fine_stage) heur_fine_active = true;
            else heur_b4_active = true;
""" + check + """            open.clear();
            bits.drain([&](int en) {
""" + emit + """                int el, ex, ey;
                decode(en, el, ex, ey);
                const float hv = h(el, ex, ey);
                if (std::isfinite(hv)) push(cx.nodes[en].g + hv, en);
            });
""" + finish
    code = replace_once(code, original, replacement)
    if audit:
        code = '#include <cstdio>\n#include <stdexcept>\n' + code
    search.write_text(code)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("root", type=Path)
    p.add_argument("--audit", action="store_true")
    args = p.parse_args()
    prepare_bits(args.root, args.audit)
