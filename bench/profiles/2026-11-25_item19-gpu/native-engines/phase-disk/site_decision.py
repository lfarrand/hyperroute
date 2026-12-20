# SPDX-License-Identifier: AGPL-3.0-or-later
"""Use a resident Metal site memo to answer actual via requests in long video windows."""
import argparse
from pathlib import Path
import shutil
from instrument import change
from node_access import selected_windows
from window_modes import prepare as record_modes


def prepare(tree):
    record_modes(tree)
    src=tree/"src"
    for name in ("site_decision.hpp","site_decision.mm"):
        shutil.copyfile(Path(__file__).with_name(name),src/name)
    header=src/"router_internal.hpp"
    search=src/"router_search.cpp"
    change(search,'#include "router_internal.hpp"','#include "router_internal.hpp"\n#include "site_decision.hpp"')
    change(header,'    PhaseProfile phase_open_;','    unsigned site_ordinal_ = 0;\n    PhaseProfile phase_open_;')
    decl='    int via_check(Ctx& cx, int net, int x, int y);'
    change(header,decl,decl+'\n'+decl.replace('via_check','scalar_via_check'))
    cases='\n'.join(f"        case {r['ordinal']}: return {3*r['pops']//4};" for r in selected_windows()+selected_windows(holdout=True))
    change(search,'    ++cx.search_gen;', """    const auto site_ordinal = site_ordinal_++;
    const auto site_late = [site_ordinal] {
        switch (site_ordinal) {
"""+cases+"""
        default: return 0;
        }
    }();
    site_decision::Window site_window(site_ordinal,cx.expansions,site_late);
    ++cx.search_gen;""")
    original="int GridRouter::via_check(Ctx& cx, int net, int x, int y) {"
    wrapper="""int GridRouter::via_check(Ctx& cx, int net, int x, int y) {
    using site_decision::U;
    auto* w=site_decision::Window::current;
    if (!w) return scalar_via_check(cx,net,x,y);
    const auto pop=cx.expansions-w->start;
    const int part=w->segment(pop);
    if (part<0) return scalar_via_check(cx,net,x,y);
    const auto& vc=via_classes_[plans_[net].via_class];
    const U mode=hard_ ? 2u : (pres_>0 ? (soft_margin_on_ ? 3u : 1u) : 0u);
    if (part!=w->part) {
        if (w->slice) w->slice->finish();
        std::vector<site_decision::Span> spans;
        for (auto sp:vc.spans) spans.push_back({sp.dy,sp.dx0,sp.dx1});
        site_decision::Params args{U(nx_),U(ny_),U(nl_),U(blk_nx_),U(vc.r),U(net),cx.search_gen,mode,U(spans.size())};
        w->slice=std::make_unique<site_decision::Slice>(w->ordinal,part,args,spans);
        w->part=part;
    }
    static_assert(kFree==-1 && sizeof(SiteRec)==8 && offsetof(SiteRec,occ)==4 && offsetof(SiteRec,own)==6);
    const auto& blocks=margin_map() ? blk_nz_m_ : blk_nz_;
    for (int by=std::max(0,y-vc.r)/8;by<=std::min(ny_-1,y+vc.r)/8;++by)
        for (int bx=std::max(0,x-vc.r)/8;bx<=std::min(nx_-1,x+vc.r)/8;++bx) {
            const U tile=by*blk_nx_+bx;
            if (!w->slice->needs(tile)) continue;
            const int stride=4+(mode==3 ? nl_ : 0);
            std::vector<U> raw(1+64*stride);
            raw[0]=blocks[tile];
            for (int yy=8*by;yy<std::min(ny_,8*by+8);++yy)
                for (int xx=8*bx;xx<std::min(nx_,8*bx+8);++xx) {
                    const std::size_t c=std::size_t(yy)*nx_+xx;
                    U* dst=raw.data()+1+((yy%8)*8+xx%8)*stride;
                    dst[0]=static_cast<U>(vc.owner_field[c]);
                    std::memcpy(dst+1,&cx.sites[c],sizeof(SiteRec));
                    dst[3]=margin_map() ? site_m_nz_[c] : site_occ_[c];
                    if (mode==3) for (int l=0;l<nl_;++l) dst[4+l]=count_m_[l*layer_cells_+c];
                }
            w->slice->add(tile,raw);
        }
    const U cell=U(y)*U(nx_)+U(x);
    auto reply=w->slice->query(cell,static_cast<U>(pop));
    const auto count=cx.via_checks;
    const int expected=scalar_via_check(cx,net,x,y);
    auto& entry=cx.sites[cell];
    U packed;
    std::memcpy(&packed,&entry.occ,sizeof(packed));
    if (reply.value!=expected || reply.seen!=entry.seen || reply.packed!=packed
            || cx.via_checks-count!=int(reply.branch!=0)) throw std::logic_error("live Metal via decision differs");
    entry.seen=reply.seen;
    std::memcpy(&entry.occ,&reply.packed,sizeof(packed));
    cx.via_checks=count+int(reply.branch!=0);
    return reply.value;
}

"""
    change(search,original,wrapper+original.replace('::via_check','::scalar_via_check'))
    cmake=tree/"CMakeLists.txt"
    change(cmake,'target_sources(kr_core PRIVATE src/owner_field.mm)','target_sources(kr_core PRIVATE src/owner_field.mm src/site_decision.mm)')
    change(cmake,'set_source_files_properties(src/owner_field.mm PROPERTIES','set_source_files_properties(src/owner_field.mm src/site_decision.mm PROPERTIES')


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('source',type=Path)
    prepare(p.parse_args().source)
