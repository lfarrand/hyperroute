# SPDX-License-Identifier: AGPL-3.0-or-later
"""Select actual ordered corner relaxations within the original demand-driven backward build."""
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parent


def prepare(tree):
    subprocess.run([sys.executable, str(ROOT.parent / "field-profile/distance_repair.py"), str(tree)], check=True)
    src = tree / "src"
    for name in ("corner_lanes.mm", "corner_lanes.hpp"):
        (src / name).write_bytes((ROOT / name).read_bytes())
    cmake = tree / "CMakeLists.txt"
    text = cmake.read_text()
    if text.count("src/owner_field.mm") != 2:
        raise ValueError("unexpected Metal target")
    cmake.write_text(text.replace("src/owner_field.mm", "src/owner_field.mm src/corner_lanes.mm"))
    header = src / "heuristic.hpp"
    text = header.read_text()
    def edit(old, new):
        nonlocal text
        if text.count(old) != 1:
            raise ValueError("unknown coarse build at "+old)
        text = text.replace(old, new)

    edit('#include "distance_trace.hpp"', '#include "distance_trace.hpp"\n#include "corner_lanes.hpp"')
    edit('        auto get_sq =', '        hr_corner_lanes::Capture trace;\n        auto get_sq =')
    for kind, var, name, layer in ((0,"se","sq","l"), (1,"ve","via","dest_l")):
        anchor = f"            {var}.w = eval_{name}({layer}, X, Y, fx0, fy0, fx1, fy1);"
        edit(anchor, anchor+f"\n            trace.price({kind},{layer},X,Y,{var}.w);")
    anchor = "            hr_distance_trace::settled(vi, du);"
    edit(anchor, anchor+"\n            trace.begin_pop();")
    anchor = "            if (tracks_ok) {\n                float ch"
    edit(anchor, """            auto offer = [&](int dest,int x,int y,float length,float price,bool via) {
                if (trace.active) {
                    const auto& c=corners_[dest];
                    const bool seen=(c.tag & (kGenMask | kBitSeen))==(g | kBitSeen);
                    trace.add({static_cast<unsigned>(dest),unsigned(via),du,length,price,hs_corner(x,y),
                               seen ? c.d : kHeurInf});
                } else {
                    relax(dest,x,y,du+(via ? price : length*price));
                }
            };
            if (tracks_ok) {
                float ch""")
    for coords, length in (("ox, VY","static_cast<float>(bw) * ch"), ("VX, oy","static_cast<float>(bh) * cv"),
                           ("ox, oy","coarse_diag_len_dir(bw, bh, ch, cv, cd, cmin)")):
        args = f"v_idx(l, {coords}), {coords}"
        edit(f"relax({args}, du + {length} * w);", f"offer({args}, {length}, w, false);")
    edit("                        const float nd = du + vw;\n","")
    edit("                            relax(dvi, VX, VY, nd);", "                            offer(dvi,VX,VY,1.0f,vw,true);")
    anchor = "                }\n            }\n        }\n        exhausted_ = true;\n        stop_f_ = kHeurInf;"
    pos = text.index(anchor)
    text = text[:pos]+text[pos:].replace(anchor, """                }
            }
            trace.finish(vi);
            if (trace.active) {
                for (unsigned i=0;i<trace.count;++i) {
                    const auto& p=trace.offers[i];
                    const auto& a=trace.answers[i];
                    const float scalar=du+(p.via ? p.weight : p.length*p.weight);
                    auto& d=corners_[p.dest];
                    const bool accept=(d.tag & (kGenMask | kBitSeen))!=(g | kBitSeen) || scalar<d.d;
                    const auto key=(uint64_t(a.key_hi)<<32)|a.key_lo;
                    if (a.distance!=scalar || a.accepted!=unsigned(accept) || key!=heap_key(scalar+p.heuristic,p.dest))
                        throw std::runtime_error("Metal corner result differs");
                    if (!a.accepted) continue;
                    const auto flags=(d.tag & kGenMask)==g ? d.tag & kBitSrc : 0u;
                    d.d=a.distance;
                    d.tag=g|flags|kBitSeen;
                    heap_.push(key);
                }
            }
        }
        exhausted_ = true;
        stop_f_ = kHeurInf;""",1)
    header.write_text(text)


if __name__ == "__main__":
    prepare(Path(sys.argv[1]))
