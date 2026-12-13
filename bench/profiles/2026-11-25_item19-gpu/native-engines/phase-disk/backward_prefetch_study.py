# SPDX-License-Identifier: AGPL-3.0-or-later
"""Prepare a private Metal route with several packed spatial refills per command."""
from zipfile import ZipFile

from backward_prefetch import ROOT
from corner_page_batch import replace

RANK = """
std::vector<Key> pending_prefix(unsigned count, unsigned& fetched) {
    auto& q=global_queue();
    const auto n=*static_cast<const unsigned*>(q.size.contents);
    if (n>q.capacity) throw std::runtime_error("invalid pending count");
    const auto* data=static_cast<const Key*>(q.keys.contents);
    struct Entry { Key key; unsigned index; };
    auto later=[](const Entry& a,const Entry& b) {
        return std::tie(a.key.key,a.key.id,a.index)>std::tie(b.key.key,b.key.id,b.index);
    };
    std::priority_queue<Entry,std::vector<Entry>,decltype(later)> frontier(later);
    std::vector<Key> ordered;
    auto add=[&](unsigned index){ frontier.push({data[index],index}); ++fetched; };
    if (n) add(0);
    while (ordered.size()<count && !frontier.empty()) {
        auto item=frontier.top(); frontier.pop(); ordered.push_back(item.key);
        if (ordered.size()==count) break;
        for (auto child:{2ull*item.index+1,2ull*item.index+2})
            if (child<n) add(unsigned(child));
    }
    return ordered;
}
"""

PLAN = """
            auto rank_start=backward_patch::Clock::now();
            unsigned fetched=0;
            auto pending=backward_patch::pending_prefix(257,fetched);
            if (pending.empty() || pending.front().id!=requested) throw std::logic_error("wrong prefetch minimum");
            auto ranked=backward_patch::Clock::now();
            if (loaded.empty()) loaded.assign(v_plane,0);
            auto mark=[&](const backward_patch::Config& c) {
                for (int y=c.y;y<c.y+c.h;++y) std::fill_n(loaded.data()+y*vx_+c.x,c.w,1);
            };
            gather(b,requested,radius);
            mark(b.cfg);
            for (std::size_t i=1;i<pending.size();++i) {
                int id=int(pending[i].id%v_plane),x=id%vx_,y=id/vx_;
                bool missing=false;
                for (int yy=std::max(cy0_,y-1);yy<=std::min(cy1_,y);++yy)
                    for (int xx=std::max(cx0_,x-1);xx<=std::min(cx1_,x);++xx)
                        missing|=!loaded[yy*vx_+xx];
                if (missing) {
                    auto& patch=b.extra.emplace_back();
                    gather(patch,pending[i].id,1);
                    mark(patch.cfg);
                }
            }
            char name[64];
            std::snprintf(name,sizeof(name),"rank-%u-part-%u.bin",hook.build,dispatches);
            auto out=std::fopen(name,"wbx");
            if (!out || std::fwrite(pending.data(),sizeof(pending[0]),pending.size(),out)!=pending.size() || std::fclose(out))
                throw std::runtime_error("rank journal failed");
            std::fprintf(stderr,"hr_prefetch %u %u %zu %u %zu %lld\\n",hook.build,dispatches,
                         pending.size(),fetched,1+b.extra.size(),(long long)backward_patch::nanos(rank_start,ranked));
"""


def prepare(tree):
    src = tree / "src"
    h, mm, hpp = [src/name for name in ("heuristic.hpp", "backward_patch.mm", "backward_patch.hpp")]
    with ZipFile(ROOT/"m4-backward-packed-rows.zip") as prior:
        for f in (h, mm, hpp):
            if f.read_bytes() != prior.read("audit/source/src/"+f.name):
                raise ValueError("packed refill source differs")
    hpp.write_text(replace(replace(hpp.read_text(), "struct Patch {",
        "std::vector<Key> pending_prefix(unsigned count,unsigned& fetched);\nstruct Patch {"),
        "    Config cfg{};", "    std::vector<Patch> extra;\n    Config cfg{};"))
    t = h.read_text()
    begin = t.index("            const int first=int(requested);")
    end = t.index("            auto ready=backward_patch::Clock::now();",begin)
    gather = t[begin:end].replace("            const int first=int(requested);\n","")
    start = t.index("        auto run_patch=")
    t = (t[:start] + "        std::vector<unsigned char> loaded;\n"
         + "        auto gather=[&](backward_patch::Patch& b,int first,int radius) {\n" + gather
         + "        };\n" + t[start:begin] + PLAN + t[end:])
    h.write_text(t)
    t = "#include <queue>\n#include <tuple>\n"+mm.read_text()
    t = replace(t, "void save_keys(", RANK+"\nvoid save_keys(")
    a = t.index("        auto hash_done=Clock::now();")
    t = t[:a]+'''        for (unsigned i=0;i<extra.size();++i) {
            const auto& p=extra[i];
            std::snprintf(raw_name,sizeof(raw_name),"extra-%u-part-%u-%u.bin",build,sequence,i);
            raw=std::fopen(raw_name,"wbx");
            if (!raw) throw std::runtime_error("fresh prefetch region journal required");
            save(&p.cfg,sizeof(p.cfg)); vector(p.vertices); vector(p.squares); vector(p.cells);
            vector(p.sites); vector(p.occupancy); vector(p.spans);
            if (std::fclose(raw)) throw std::runtime_error("prefetch region journal close failed");
        }
'''+t[a:]
    start = t.index("        planes[0].pack")
    end = t.index("        auto wire=",start)
    pack = t[start:end]
    for name in ("vertices","squares","cells","sites","occupancy","cfg."):
        pack = pack.replace(name,"p."+name)
    t = (t[:start]+"        auto pack=[&](const Patch& p) {\n"
         +"            const int x=p.cfg.x,y=p.cfg.y,w=p.cfg.w,h=p.cfg.h;\n"
         +pack+"        };\n        pack(*this);\n        for (const auto& p:extra) pack(p);\n"+t[end:])
    mm.write_text(t)
