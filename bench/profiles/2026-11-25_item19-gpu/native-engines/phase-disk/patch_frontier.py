# SPDX-License-Identifier: AGPL-3.0-or-later
"""Capture a causal bounded frontier and raw board state before a real fine expansion."""
import argparse
from pathlib import Path
from instrument import change
from node_access import selected_windows
from window_modes import prepare as record_modes


def prepare(tree):
    record_modes(tree)
    search = tree/"src/router_search.cpp"
    internal = tree/"src/router_internal.hpp"
    heur = tree/"src/heuristic.hpp"
    change(heur, "    inline float lookup(int l, int x, int y) {", """    float inspect_lookup(int l, int x, int y) {
        const auto i = (static_cast<std::size_t>(l)*sy_ + (y >> shift_))*sx_ + (x >> shift_);
        const auto saved = sq_h_[i];
        const float v = lookup(l,x,y);
        sq_h_[i] = saved;
        return v;
    }
    inline float lookup(int l, int x, int y) {""")
    change(internal, "    PhaseProfile phase_open_;", "    unsigned patch_ordinal_ = 0;\n    PhaseProfile phase_open_;")
    change(search, '#include "router_internal.hpp"', '#include "router_internal.hpp"\n#include <fstream>')
    cases = "\n".join(f"        case {r['ordinal']}: return {3*r['pops']//4};"
                      for r in selected_windows()+selected_windows(True))
    change(search, "    ++cx.search_gen;", """    const unsigned ordinal = patch_ordinal_++;
    const int late = [ordinal] {
        switch (ordinal) {
"""+cases+"""
        default: return 0;
        }
    }();
    ++cx.search_gen;""")
    old = "    auto push = [&open](float f, int node) { open.push(detail::heap_key(f, node)); };"
    change(search,old,"""    std::vector<uint64_t> patch_pushes;
    bool recording = false;
    std::ofstream answers;
    auto push = [&](float f, int node) {
        const auto key = detail::heap_key(f,node);
        if (recording) patch_pushes.push_back(key);
        open.push(key);
    };""")
    change(search,"        trace.accepted(top);", """        const int at = int(cx.expansions - e_start) + 1;
        const int part = late && at >= 8193 && at < 8321 ? 0 :
                         late && at >= late && at < late + 128 ? 1 : -1;
        if (part >= 0 && (at == 8193 || at == late)) {
            if (!single || p.has_neck || count_dom || nl_ != 4 || p.via < 0 || !hist_nonneg)
                throw std::logic_error("unsupported sampled patch mode");
            const auto prefix = "patch-" + std::to_string(ordinal) + "-" + std::to_string(part);
            if (answers.is_open()) answers.close();
            answers.exceptions(std::ios::failbit | std::ios::badbit);
            answers.open(prefix+".oracle",std::ios::binary);
            std::ofstream raw;
            raw.exceptions(std::ios::failbit | std::ios::badbit);
            raw.open(prefix+".bin",std::ios::binary);
            auto u = [&](uint32_t v) { raw.write(reinterpret_cast<const char*>(&v),4); };
            auto f = [&](float v) { u(std::bit_cast<uint32_t>(v)); };
            const int ox=std::max(0,(x/8-4)*8), oy=std::max(0,(y/8-4)*8);
            const int width=std::min(72,nx_-ox), height=std::min(72,ny_-oy);
            const auto& vc=via_classes_[p.via_class];
            auto copy=open;
            std::vector<uint64_t> keys{top};
            while (keys.size()<256 && !copy.empty()) keys.push_back(copy.pop());
            const bool truncated=!copy.empty();
            const auto floor=truncated ? copy.pop() : uint64_t{0};
            for (int v : {1,int(ordinal),part,nx_,ny_,nl_,net,int(cx.search_gen),
                          rx0,ry0,rx1,ry1,ox,oy,width,height,int(hard_),int(soft_margin_on_)}) u(v);
            f(pres_); f(vc_f); u(via_steps); u(via_cache_valid); u(heur_b4_active || heur_fine_active);
            u(cx.no_track_layers); u(vc.r); u(vc.spans.size()); u(keys.size()); u(truncated); u(floor); u(floor>>32);
            for (auto key : keys) { u(key); u(key>>32); }
            for (const auto& row : bend_tab) for (auto v : row) f(v);
            for (int ll=0;ll<nl_;++ll) for (auto v : dir_step_[ll]) f(v);
            for (auto sp : vc.spans) { u(sp.dy); u(sp.dx0); u(sp.dx1); }
            for (int dy=-via_steps;dy<=via_steps;++dy)
                for (int dx=-via_steps;dx<=via_steps;++dx) u(len2(dx,dy)*g_<p.via_spacing);
            const auto& blocks=margin_map() ? blk_nz_m_ : blk_nz_;
            for (int yy=oy;yy<oy+height;++yy) for (int xx=ox;xx<ox+width;++xx) {
                const int cc=yy*nx_+xx;
                u(vc.owner_field[cc]); u(cx.sites[cc].seen);
                uint32_t packed; std::memcpy(&packed,&cx.sites[cc].occ,4); u(packed);
                u(margin_map()?site_m_nz_[cc]:site_occ_[cc]); u(blocks[(yy/8)*blk_nx_+xx/8]);
                u(!cx.corr_on || cx.corr[(yy/cf_)*cnx_+xx/cf_]==cx.corr_gen);
            }
            for (int ll=0;ll<nl_;++ll) for (int yy=oy;yy<oy+height;++yy) for (int xx=ox;xx<ox+width;++xx) {
                const int nn=ll*layer_stride+yy*nx_+xx;
                const auto& label=cx.nodes[nn];
                f(label.g); u(label.parent); u(label.seen);
                uint32_t fields; std::memcpy(&fields,&label.dir,4); u(fields);
                u(static_cell_[nn]); u(cnt[nn]); f(hist_[nn]);
                u(cx.forbid_on && cx.forbid[nn]==cx.forbid_gen);
                float hv=octile_h(xx,yy);
                if (xx>=rx0 && xx<=rx1 && yy>=ry0 && yy<=ry1) {
                    if (heur_b4_active) hv=std::max(hv,cx.heur.inspect_lookup(ll,xx,yy));
                    if (heur_fine_active) hv=std::max(hv,cx.fheur.lookup(ll,xx,yy));
                }
                f(hv);
            }
            raw.close();
        }
        recording = part>=0;
        patch_pushes.clear();
        const auto initial_checks=cx.via_checks;
        auto finish_patch_pop = [&]() {
            if (!recording) return;
            auto u = [&](uint32_t v) { answers.write(reinterpret_cast<const char*>(&v),4); };
            u(top); u(top>>32); u(patch_pushes.size()); u(via_cache_valid);
            u(cx.via_checks-initial_checks);
            const auto& site=cx.sites[y*nx_+x];
            u(site.seen); uint32_t packed; std::memcpy(&packed,&site.occ,4); u(packed);
            for (auto key : patch_pushes) {
                u(key); u(key>>32); const auto& rec=cx.nodes[detail::heap_node(key)];
                answers.write(reinterpret_cast<const char*>(&rec),sizeof(rec));
            }
            recording=false;
        };
        struct EndPatchPop { decltype(finish_patch_pop)& done; ~EndPatchPop() { done(); } } record{finish_patch_pop};
        trace.accepted(top);""")


if __name__ == "__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("source", type=Path)
    prepare(p.parse_args().source)
