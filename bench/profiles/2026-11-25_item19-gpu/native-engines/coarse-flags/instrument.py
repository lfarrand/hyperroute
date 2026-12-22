# SPDX-License-Identifier: AGPL-3.0-or-later
"""Pack terminal and neck flags by 4x4 square in a private owner-field router."""
import argparse
from pathlib import Path
import shutil


def replace(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f"expected one occurrence of {old!r}")
    return text.replace(old, new)


def instrument(tree, audit):
    src = tree / "src"
    header = src / "router_internal.hpp"
    search = src / "router_search.cpp"
    h = replace(header.read_text(), "#pragma once", '#pragma once\n#include "square_flags.hpp"')
    h = replace(h, "        std::vector<int> marked_terms;", "        detail::SquareFlags square_flags;\n        std::vector<int> marked_terms;")
    for old in ("        const uint8_t keep = static_cast<uint8_t>(~bit);", "        cx.nodes[n].flags |= bit;"):
        h = replace(h, old, "        if (bit == kFlagTerm || bit == kFlagNeck) cx.square_flags.dirty = true;\n" + old)
    text = search.read_text()
    start = text.index("    auto eval_sq =")
    stop = text.index("    long long hexp = 0;", start)
    loops = text[start:stop]
    before = """    static_assert(kHeurShift == 2);
    auto& packed = cx.square_flags;
    if (packed.dirty) {
        packed.reset(static_cast<std::size_t>(nl_) * hs_plane);
        auto mark = [&](const std::vector<int>& nodes, bool neck) {
            for (int n : nodes) {
                int layer, x, y;
                decode(n, layer, x, y);
                const auto si = static_cast<std::size_t>(layer) * hs_plane
                              + static_cast<std::size_t>(y >> kHeurShift) * hsx_ + (x >> kHeurShift);
                packed.mark(si, x, y, neck);
            }
        };
        mark(cx.marked_terms, false);
        mark(cx.marked_necks, true);
        packed.dirty = false;
    }
"""
    pieces = loops.split("    auto eval_via =")
    if len(pieces) != 2:
        raise ValueError("expected both square callbacks")
    for i, block in enumerate(pieces):
        old = "        float best = detail::kHeurInf;"
        block = replace(block, old, "        const uint32_t word = packed.words[si];\n" + old)
        old = "                const bool term = (cx.nodes[ni].flags & kFlagTerm) != 0;"
        new = """                const uint32_t flags = word >> detail::SquareFlags::offset(x, y);
                const bool term = (flags & 1u) != 0;"""
        if audit:
            new += """
                if (term != ((cx.nodes[ni].flags & kFlagTerm) != 0) ||
                    ((flags & 0x10000u) != 0) != ((cx.nodes[ni].flags & kFlagNeck) != 0))
                    throw std::logic_error("coarse square flags differ from search node");"""
        block = replace(block, old, new)
        block = replace(block, "const bool narrow = p.has_neck && ((cx.nodes[ni].flags & kFlagNeck) != 0);",
                        "const bool narrow = p.has_neck && ((flags & 0x10000u) != 0);")
        pieces[i] = block
    body = before + "    auto eval_via =".join(pieces)
    text = text[:start] + body + text[stop:]
    if audit:
        text = '#include <stdexcept>\n' + text
    shutil.copyfile(Path(__file__).with_name("square_flags.hpp"), src / "square_flags.hpp")
    header.write_text(h)
    search.write_text(text)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("tree", type=Path)
    p.add_argument("--audit", action="store_true")
    args = p.parse_args()
    instrument(args.tree, args.audit)
