# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run paired, bounded backward queues from the same live settlement boundary."""
from pathlib import Path
from zipfile import ZipFile

from corner_page_batch import replace

ROOT = Path(__file__).resolve().parent

GATHER = r"""
    static thread_local unsigned backward_build=0;
    auto& hook=backward_patch::hook;
    hook={};
    switch (++backward_build) {
    case 161: case 530: case 540: case 560: case 614: case 679: case 745: case 1121: case 1164:
        if (single && !p.has_neck && !(soft_margin_on_ && !hard_)) hook.build=backward_build;
    }
    if (hook.build) {
        hook.gather=[&](backward_patch::Patch& b) {
            auto& c=b.cfg;
            auto& vc=via_classes_[p.via_class];
            c.hard=hard_; c.pressure=pres_; c.base=vc_f;
            for (auto span:vc.spans) b.spans.push_back({span.dy,span.dx0,span.dx1});
            c.nspans=int(b.spans.size());
            c.ox=std::max(0,4*c.x-vc.r); c.oy=std::max(0,4*c.y-vc.r);
            c.ow=std::min(nx_,4*(c.x+c.w)+vc.r)-c.ox;
            c.oh=std::min(ny_,4*(c.y+c.h)+vc.r)-c.oy;
            for (int y=c.oy;y<c.oy+c.oh;++y) for (int x=c.ox;x<c.ox+c.ow;++x) {
                auto i=std::size_t(y)*nx_+x;
                b.occupancy.push_back(hard_ ? site_m_nz_[i] : site_occ_[i]);
            }
            int width=4*c.w,plane=16*c.w*c.h;
            b.sites.resize(plane);
            b.cells.resize(std::size_t(plane)*nl_);
            for (int y=4*c.y;y<std::min(ny_,4*(c.y+c.h));++y)
                for (int x=4*c.x;x<std::min(nx_,4*(c.x+c.w));++x) {
                    auto i=std::size_t(y)*nx_+x;
                    int at=(y-4*c.y)*width+x-4*c.x;
                    auto& memo=cx.sites[i];
                    b.sites[at]={unsigned(memo.seen==cx.search_gen),memo.occ,
                                 unsigned(vc.owner_field[i]==kFree || vc.owner_field[i]==net)};
                    bool corridor=!cx.corr_on || cx.corr[std::size_t(div_cf_.div(uint32_t(y)))*cnx_+
                                                         div_cf_.div(uint32_t(x))]==cx.corr_gen;
                    for (int l=0;l<nl_;++l) {
                        auto n=std::size_t(l)*layer_cells_+i;
                        unsigned occ=(margin_map() ? count_m_ : count_)[n];
                        bool eligible=corridor && !no_via_[i] && !memo.own &&
                            (!cx.forbid_on || cx.forbid[n]!=cx.forbid_gen) &&
                            (cell_track_ok(static_cell_[n],u_net) || (cx.nodes[n].flags&kFlagTerm)) &&
                            (!hard_ || !occ);
                        b.cells[l*plane+at]={unsigned(eligible),occ,hist_[n]};
                    }
                }
            for (int l=0;l<nl_;++l) for (int Y=c.y;Y<c.y+c.h;++Y) for (int X=c.x;X<c.x+c.w;++X) {
                auto& s=b.squares[(l*c.h+Y-c.y)*c.w+X-c.x];
                if (s.cached) continue;
                int fx0=std::max(rx0,X*4),fy0=std::max(ry0,Y*4);
                const auto shortcut=[&]() -> float {
                    // ORIGINAL_SHORTCUT
                    return std::numeric_limits<float>::quiet_NaN();
                };
                s.via=shortcut();
            }
        };
        hook.verify_sites=[&](const backward_patch::Patch& b) {
            const auto& c=b.cfg;
            for (int y=4*c.y;y<std::min(ny_,4*(c.y+c.h));++y)
                for (int x=4*c.x;x<std::min(nx_,4*(c.x+c.w));++x) {
                    const auto& a=cx.sites[std::size_t(y)*nx_+x];
                    const auto& z=b.sites[(y-4*c.y)*4*c.w+x-4*c.x];
                    if (z.valid!=unsigned(a.seen==cx.search_gen) || z.value!=a.occ)
                        throw std::runtime_error("backward fine memo differs");
                }
        };
    }
"""

RUN = r"""
        auto& hook=backward_patch::hook;
        const unsigned start=(hook.build==614 || hook.build==679) ? 8192 : 32;
        backward_patch::Patch patches[2];
        bool attempted=false;
        auto run_patch=[&](backward_patch::Patch& b,int radius) {
            auto begin=backward_patch::Clock::now();
            auto copy=heap_;
            const int first=heap_node(copy.pop());
            int center_x=(first%int(v_plane))%vx_,center_y=(first%int(v_plane))/vx_;
            auto& c=b.cfg;
            c.x=std::max(cx0_,2*(center_x/2-radius)); c.y=std::max(cy0_,2*(center_y/2-radius));
            c.w=std::min(cx1_+1,2*(center_x/2+radius+1))-c.x;
            c.h=std::min(cy1_+1,2*(center_y/2+radius+1))-c.y;
            if (shift_!=2 || c.w<=0 || c.h<=0) throw std::runtime_error("unsupported backward tile");
            c.cx0=cx0_; c.cy0=cy0_; c.cx1=cx1_; c.cy1=cy1_;
            c.rx0=rx0_; c.ry0=ry0_; c.rx1=rx1_; c.ry1=ry1_;
            c.grid_w=vx_; c.layers=nl_; c.vias=do_vias; c.no_tracks=no_track_layers;
            c.has_cap=has_cap; c.cap=cap_f; c.external_key=c.external_id=UINT32_MAX;
            for (int l=0;l<nl_;++l) for (int y=c.y;y<=c.y+c.h;++y) for (int x=c.x;x<=c.x+c.w;++x) {
                int id=v_idx(l,x,y); const auto& cr=corners_[id];
                unsigned flags=(cr.tag&kGenMask)==g ? cr.tag&7u : 0;
                b.vertices.push_back({unsigned(id),flags,UINT32_MAX,cr.d,hs_corner(x,y)});
            }
            copy=heap_;
            while (!copy.empty()) {
                auto key=copy.pop(); int id=heap_node(key);
                const auto& cr=corners_[id];
                if ((cr.tag&(kGenMask|kBitSettled))==(g|kBitSettled)) continue;
                int l=id/int(v_plane), x=id%vx_, y=(id%int(v_plane))/vx_;
                auto f=std::bit_cast<unsigned>(heap_f(key));
                if (x<c.x || x>c.x+c.w || y<c.y || y>c.y+c.h) {
                    c.external_key=f; c.external_id=unsigned(id); break;
                }
                auto& v=b.vertices[(l*(c.h+1)+y-c.y)*(c.w+1)+x-c.x];
                v.key=std::min(v.key,f);
            }
            for (int l=0;l<nl_;++l) {
                float ch=1,cv=1,cd=kHeurSqrt2F,cmin=1;
                if (dir_step && std::size_t(l)<dir_step->size()) {
                    const auto& dr=(*dir_step)[l];
                    ch=std::min(dr[0],dr[1]); cv=std::min(dr[2],dr[1]);
                    cd=std::min(dr[1],ch+cv); cmin=std::min(ch,cv);
                }
                for (int y=c.y;y<c.y+c.h;++y) for (int x=c.x;x<c.x+c.w;++x) {
                    int x0=std::max(rx0_,4*x),y0=std::max(ry0_,4*y);
                    int x1=std::min(rx1_,4*x+3),y1=std::min(ry1_,4*y+3);
                    int bw=x1-x0+1,bh=y1-y0+1;
                    auto i=s_idx(l,x,y);
                    float track=sq_eval_[i].gen==g ? sq_eval_[i].w : eval_sq(l,x,y,x0,y0,x1,y1);
                    const auto& via=via_eval_[i];
                    b.squares.push_back({float(bw)*ch,float(bh)*cv,coarse_diag_len_dir(bw,bh,ch,cv,cd,cmin),
                                         track,via.w,unsigned(via.gen==g),0,0});
                }
            }
            hook.gather(b);
            auto ready=backward_patch::Clock::now();
            b.execute(hook.build,radius);
            std::fprintf(stderr,"hr_backward_patch %u %d %u %zu %u %zu %zu %lld %lld %lld %lld %lld\n",
                hook.build,radius,start,b.pops.size(),b.reason,b.input,b.output,
                (long long)backward_patch::nanos(begin,ready),b.setup_ns,b.upload_ns,b.command_ns,b.read_ns);
        };
        auto verify_patch=[&](const backward_patch::Patch& b) {
            hook.verify_sites(b);
            for (const auto& v:b.vertices) {
                const auto& cr=corners_[v.id];
                unsigned flags=(cr.tag&kGenMask)==g ? cr.tag&7u : 0;
                if (flags!=v.flags || std::bit_cast<unsigned>(cr.d)!=std::bit_cast<unsigned>(v.distance))
                    throw std::runtime_error("backward handback label differs");
            }
            const auto& c=b.cfg;
            for (int l=0;l<nl_;++l) for (int y=c.y;y<c.y+c.h;++y) for (int x=c.x;x<c.x+c.w;++x) {
                const auto& sq=b.squares[(l*c.h+y-c.y)*c.w+x-c.x];
                const auto& v=via_eval_[s_idx(l,x,y)];
                if (sq.cached!=unsigned(v.gen==g) || (sq.cached && sq.via!=v.w))
                    throw std::runtime_error("backward square cache differs");
            }
        };
        backward_patch::Clock::time_point mirror_start;
"""

AT_TOP = r"""
            if (hook.build && !attempted && expansions_out==start) {
                attempted=true;
                run_patch(patches[0],4); run_patch(patches[1],12);
                for (const auto& b:patches) if (b.pops.empty()) verify_patch(b);
                mirror_start=backward_patch::Clock::now();
            }
"""
AT_POP = r"""
            if (attempted && expansions_out>=start) {
                const auto at=std::size_t(expansions_out-start);
                for (const auto& b:patches) if (at<b.pops.size()) {
                    auto p=b.pops[at];
                    if (p.id!=unsigned(vi) || p.key!=std::bit_cast<unsigned>(fu) ||
                        std::bit_cast<unsigned>(p.distance)!=std::bit_cast<unsigned>(cr.d))
                        throw std::runtime_error("backward device minimum differs");
                    vi=int(p.id); du=p.distance;
                }
            }
"""
AT_END = r"""
            if (attempted) {
                for (int index=0;index<2;++index) {
                    const auto& b=patches[index];
                    if (!b.pops.empty() && expansions_out==start+static_cast<long long>(b.pops.size())) {
                        auto before=backward_patch::Clock::now();
                        verify_patch(b);
                        auto after=backward_patch::Clock::now();
                        std::fprintf(stderr,"hr_backward_handback %u %d %lld %lld\n",hook.build,index?12:4,
                            (long long)backward_patch::nanos(mirror_start,before),(long long)backward_patch::nanos(before,after));
                        mirror_start+=after-before;
                    }
                }
            }
"""

def prepare(tree):
    src=tree/"src"
    router=src/"router_search.cpp"
    with ZipFile(ROOT/"m4-corner-refill-capture.zip") as archive:
        if router.read_bytes()!=archive.read("audit/source/src/router_search.cpp"):
            raise ValueError("backward source differs")
    with ZipFile(ROOT/"m4-corner-lanes.zip") as archive:
        original=archive.read("audit/source/src/router_search.cpp").decode()
    # Original router source without the prior experiment's counters or file writers.
    intro=original.index("    auto eval_via =")
    begin=original.index("        if (h_stat_via_",intro)
    end=original.index("        float best =",begin)
    shortcut=original[begin:end].replace("dest_l","l")
    end=original.index("    long long hexp = 0;",intro)
    original=original[:end]+GATHER.replace("                    // ORIGINAL_SHORTCUT",shortcut)+original[end:]
    original=replace(original,"    hr_distance_trace::finish(hexp, ok, cx.heur.exhausted());",
                     "    hook={};\n    hr_distance_trace::finish(hexp, ok, cx.heur.exhausted());")
    router.write_text('#include "backward_patch.hpp"\n'+original)
    (src/"backward_patch.hpp").write_bytes((ROOT/"backward_patch.hpp").read_bytes())
    metal=(ROOT/"backward_patch.metal").read_text()
    mm=(ROOT/"backward_patch.mm").read_text().replace('@HR_PATCH_SHADER','[NSString stringWithUTF8String:R"METAL('+metal+')METAL"]')
    (src/"backward_patch.mm").write_text(mm)
    cmake=tree/"CMakeLists.txt"
    t=cmake.read_text()
    if t.count("src/corner_via_square.mm")!=2:
        raise ValueError("unexpected Metal targets")
    cmake.write_text(t.replace("src/corner_via_square.mm","src/backward_patch.mm"))
    header=src/"heuristic.hpp"
    t='#include "backward_patch.hpp"\n'+header.read_text()
    split=t.index("// 2. Direction-free fine-grid")
    coarse=t[:split]
    anchor="        while (!heap_.empty()) {"
    coarse=replace(coarse,anchor,RUN+anchor+AT_TOP)
    coarse=replace(coarse,"const int vi = heap_node(top);","int vi = heap_node(top);")
    coarse=replace(coarse,"const float du = cr.d;","float du = cr.d;"+AT_POP)
    anchor="        }\n        exhausted_ = true;"
    header.write_text(replace(coarse,anchor,AT_END+anchor)+t[split:])
