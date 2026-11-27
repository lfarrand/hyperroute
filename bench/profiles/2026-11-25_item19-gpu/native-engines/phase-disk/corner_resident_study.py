# SPDX-License-Identifier: AGPL-3.0-or-later
"""Apply resident fine-input pages to selected first-use track prices in the original coarse route."""
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parent
# Zero-based start of late requests, selected at 3/4 of the observed corner count.
LATE = {161:95,530:461,540:7184,560:1575,614:524009,679:342460,745:1665,1121:6157,1164:1677}


def prepare(tree):
    subprocess.run([sys.executable, str(ROOT.parent / "field-profile/distance_repair.py"), str(tree)], check=True)
    src = tree / "src"
    for name in ("corner_resident_page.hpp","corner_resident_page.mm"):
        (src/name).write_bytes((ROOT/name).read_bytes())
    cmake = tree/"CMakeLists.txt"
    text = cmake.read_text()
    if text.count("src/owner_field.mm") != 2:
        raise ValueError("unexpected Metal target")
    cmake.write_text(text.replace("src/owner_field.mm","src/owner_field.mm src/corner_resident_page.mm"))
    search = src/"router_search.cpp"
    text = search.read_text()
    a,b = text.index("    auto eval_sq ="), text.index("    auto eval_via =")
    cases = "\n".join(f"        case {build}: late={start}; break;" for build,start in LATE.items())
    pre = """    static thread_local unsigned build_seq=0;
    static thread_local hr_corner_page::Cache pages;
    const unsigned build=++build_seq;
    unsigned request=0,late=0;
    switch (build) {
""" + cases + """
    }
"""
    wrapped = """    auto eval_sq = [&](int l,int X,int Y,int fx0,int fy0,int fx1,int fy1) {
        const unsigned ordinal=request++;
        const float scalar=scalar_square(l,X,Y,fx0,fy0,fx1,fy1);
        if (!late || !(ordinal<64 || (ordinal>=late && ordinal-late<64))) return scalar;
        if (!single || p.has_neck) {
            if (!ordinal) std::fprintf(stderr,"hr_resident_fallback %u\\n",build);
            return scalar;
        }
        auto gather=[&](hr_corner_page::Page& page) {
            page.fill(0);
            for (int dy=0;dy<16;++dy) for (int dx=0;dx<16;++dx) {
                int x=(X/4)*16+dx, y=(Y/4)*16+dy;
                if (x<rx0 || x>rx1 || y<ry0 || y>ry1) continue;
                const auto ni=idx(l,x,y);
                const auto off=3*(dy*16+dx);
                const bool corr=!cx.corr_on || cx.corr[static_cast<std::size_t>(div_cf_.div(uint32_t(y)))*cnx_+
                                                       div_cf_.div(uint32_t(x))]==cx.corr_gen;
                const bool active=corr && (!cx.forbid_on || cx.forbid[ni]!=cx.forbid_gen);
                const unsigned occ=(margin_map()?count_m_:count_)[ni];
                page[off]=static_cell_[ni];
                page[off+1]=occ|(active?0x10000u:0u)|((cx.nodes[ni].flags & kFlagTerm)?0x20000u:0u);
                page[off+2]=std::bit_cast<unsigned>(hist_[ni]);
            }
        };
        float gpu=pages.price(build,ordinal,l,X,Y,u_net,unsigned(hard_),std::bit_cast<unsigned>(pres_),gather);
        if (std::bit_cast<unsigned>(gpu)!=std::bit_cast<unsigned>(scalar))
            throw std::runtime_error("resident track price differs");
        return gpu;
    };

"""
    search.write_text('#include "corner_resident_page.hpp"\n'+text[:a]+pre+
                      text[a:b].replace("auto eval_sq =", "auto scalar_square =")+wrapped+text[b:])


if __name__ == "__main__":
    prepare(Path(sys.argv[1]))
