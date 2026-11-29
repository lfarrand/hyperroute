# SPDX-License-Identifier: AGPL-3.0-or-later
"""Observe the actual scalar cache and disk reads while the original heap drives the route."""
from pathlib import Path
from zipfile import ZipFile
from corner_page_batch import replace


def prepare(tree):
    root=Path(__file__).resolve().parent
    src=tree/"src"
    search=src/"router_search.cpp"
    t=search.read_text()
    with ZipFile(root/"m4-corner-via-square.zip") as archive:
        if t.encode()!=archive.read("audit/source/src/router_search.cpp"):
            raise ValueError("unexpected coarse diagnostic source")
    (src/"corner_refill_capture.hpp").write_bytes((root/"corner_refill_capture.hpp").read_bytes())
    t=replace(t,'#include "corner_via_square.hpp"','#include "corner_via_square.hpp"\n#include "corner_refill_capture.hpp"')
    a=t.index("    unsigned ordinal=0, late=0")
    b=t.index("    auto eval_via =",a)
    t=t[:a]+"    corner_refill::Capture capture(build);\n    hr_via_square::Census census;\n"+t[b:]
    t=replace(t,"    auto eval_via =", "    auto scalar_via =")
    t=replace(t,"        const unsigned index=ordinal++;\n","")
    a=t.index("        const unsigned part=unsigned(index>=late);")
    b=t.index("        unsigned call_mask=0;",a)
    t=t[:a]+t[b:]
    a=t.index("        if (!sample) return scalar();")
    b=t.index("    long long hexp = 0;",a)
    t=t[:a]+"""        return scalar();
    };
    auto eval_via = [&](int layer,int X,int Y,int fx0,int fy0,int fx1,int fy1) {
        if (!capture.file) return scalar_via(layer,X,Y,fx0,fy0,fx1,fy1);
        const auto& corners=hr_distance_trace::trace().corners;
        capture.begin(unsigned(corners.size()),corners.back().id,unsigned((layer*hsy_+Y)*hsx_+X),fx0,fy0);
        float price=scalar_via(layer,X,Y,fx0,fy0,fx1,fy1);
        capture.end(price);
        return price;
    };

"""+t[b:]
    a=t.index("int GridRouter::via_check(")
    b=t.index("float GridRouter::node_cost",a)
    check=t[a:b]
    check=replace(check,"    if (cx.sites[c].seen == cx.search_gen)","""    auto* trace=corner_refill::Capture::current;
    if (trace) trace->memo(x,y,cx.sites[c].seen!=cx.search_gen);
    if (cx.sites[c].seen == cx.search_gen)""")
    check=replace(check,"                occ = detail::disk_max_count","""                if (trace) throw std::logic_error("soft-margin capture needs per-layer reads");
                occ = detail::disk_max_count""")
    check=replace(check,"                if (site_m_nz_[c] != 0)", "                if (trace) trace->occupancy(x,y);\n                if (site_m_nz_[c] != 0)")
    check=replace(check,"for (int xx = x0; xx <= x1; ++xx)\n                            if (row[xx]", "for (int xx = x0; xx <= x1; ++xx) {\n                            if (trace) trace->occupancy(xx,yy);\n                            if (row[xx]")
    check=replace(check,"                        if (occ) break;","                        }\n                        if (occ) break;")
    check=replace(check,"for (int xx = x0; xx <= x1; ++xx) m = std::max(m, static_cast<int>(row[xx]));",
                  """for (int xx = x0; xx <= x1; ++xx) {
                        if (trace) trace->occupancy(xx,yy);
                        m = std::max(m, static_cast<int>(row[xx]));
                    }""")
    search.write_text(t[:a]+check+t[b:])
