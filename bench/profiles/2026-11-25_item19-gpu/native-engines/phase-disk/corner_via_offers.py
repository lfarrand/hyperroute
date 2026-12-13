# SPDX-License-Identifier: AGPL-3.0-or-later
"""Defer duplicate corner-lattice via queue insertions until all incident squares are priced."""
import argparse
from pathlib import Path
from instrument import change


def prepare(tree, audit=False):
    header = tree / "src/heuristic.hpp"
    start = "            if (do_vias) {\n"
    end = "        }\n        exhausted_ = true;"
    text = header.read_text()
    pos = text.index(start, text.index("class CoarseHeuristic"))
    original = text[pos:text.index(end, pos)]
    if original.count("relax(dvi, VX, VY, nd);") != 1 or original.count("get_sq(lp, X, Y, bw, bh)") != 1:
        raise ValueError("corner via loop differs")
    body = original.removeprefix(start).removesuffix("            }\n")
    group = """                auto offer_vias = [&]<int Layers>() {
                    std::array<float, Layers> lowest{};
                    unsigned pending = 0;
"""
    loop = body.replace("lp < nl_", "lp < (Layers ? Layers : nl_)")
    old = "                            relax(dvi, VX, VY, nd);"
    loop = loop.replace(old, """                            if constexpr (Layers == 0) {
                                relax(dvi, VX, VY, nd);
                            } else {
                                // Check every original square in order so its lazy cache effects survive.
                                // Only queue writes can wait until this corner finishes expanding.
                                const unsigned bit = 1u << lp;
                                if (pending & bit) {
                                    if (nd >= lowest[lp]) continue;
                                    HR_CORNER_SUPERSEDED
                                } else {
                                    const auto& dest = corners_[dvi];
                                    if ((dest.tag & (kGenMask | kBitSeen)) == (g | kBitSeen) && nd >= dest.d) continue;
                                }
                                lowest[lp] = nd;
                                pending |= bit;
                            }""")
    group += "\n".join("    "+line for line in loop.splitlines())+"\n"
    group += """                    if constexpr (Layers != 0) {
                        const float h = hs_corner(VX, VY);
                        for (int lp = 0; lp < Layers; ++lp) {
                            if (!(pending & (1u << lp))) continue;
                            const int dest_id = v_idx(lp, VX, VY);
                            auto& dest = corners_[dest_id];
                            const auto src = (dest.tag & kGenMask) == g ? dest.tag & kBitSrc : 0u;
                            dest.d = lowest[lp];
                            dest.tag = g | src | kBitSeen;
                            heap_.push(heap_key(lowest[lp] + h, dest_id));
                            HR_CORNER_EMITTED
                        }
                    }
                };
                if (nl_ == 4) offer_vias.template operator()<4>();
                else if (nl_ == 2) offer_vias.template operator()<2>();
                else offer_vias.template operator()<0>();
"""
    if audit:
        before_loop = "        const bool use_cap = cap_mult > 0.0f;\n\n        while (!heap_.empty()) {"
        change(header, before_loop, """        struct ViaOffers {
            unsigned long long emitted = 0, superseded = 0;
            ~ViaOffers() { std::fprintf(stderr, "hr_corner_via_offers %llu %llu\\n", emitted, superseded); }
        } offers;
""" + before_loop)
        change(header, "#pragma once", "#pragma once\n#include <cstdio>")
    group = group.replace("HR_CORNER_SUPERSEDED", "++offers.superseded;" if audit else "")
    group = group.replace("HR_CORNER_EMITTED", "++offers.emitted;" if audit else "")
    change(header, original, start+"\n".join(s.rstrip() for s in group.splitlines() if s.strip())+"\n            }\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--audit", action="store_true")
    args = parser.parse_args()
    prepare(args.source, args.audit)
