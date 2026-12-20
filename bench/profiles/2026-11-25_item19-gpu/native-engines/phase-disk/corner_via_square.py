# SPDX-License-Identifier: AGPL-3.0-or-later
"""Instrument the pinned backward via-square evaluator, preserving its ordered cache effects."""
from pathlib import Path
from zipfile import ZipFile

from corner_page_batch import replace

# Start later samples at 3/4 of each original build's first-use via requests.
VIA_COUNTS = {161:122, 530:173, 540:8229, 560:567, 614:661529, 679:452802,
              745:2226, 1121:7655, 1164:2060}

RUN = r"""
        std::array<hr_via_square::Cell,16> cells{};
        std::array<SiteRec,16> before{};
        std::array<std::size_t,16> indices{};
        std::vector<uint32_t> disk;
        const auto& vc=via_classes_[p.via_class];
        using hr_via_square::Clock;
        auto start=Clock::now();
        for (int y=fy0;y<=fy1;++y) for (int x=fx0;x<=fx1;++x) {
            unsigned i=4*(y-fy0)+(x-fx0);
            std::size_t c=std::size_t(y)*nx_+x, n=lbase+c;
            before[i]=cx.sites[c]; indices[i]=c;
            bool corr=!cx.corr_on || cx.corr[std::size_t(div_cf_.div(uint32_t(y)))*cnx_+div_cf_.div(uint32_t(x))]==cx.corr_gen;
            bool blocked=!corr || no_via_[c] || before[i].own || (cx.forbid_on && cx.forbid[n]==cx.forbid_gen);
            auto& a=cells[i];
            a={1,unsigned(blocked),static_cell_[n],unsigned(bool(cx.nodes[n].flags&kFlagTerm)),
               unsigned((margin_map()?count_m_:count_)[n]),std::bit_cast<unsigned>(hist_[n]),before[i].seen,
               before[i].occ,unsigned(vc.owner_field[c]),unsigned(disk.size()),0};
            if (!hard_ && pres_==0.0f) continue;
            for (const auto& span:vc.spans) {
                int yy=y+span.dy;
                if (yy<0 || yy>=ny_) continue;
                for (int xx=std::max(0,x+span.dx0);xx<=std::min(nx_-1,x+span.dx1);++xx) {
                    std::size_t at=std::size_t(yy)*nx_+xx;
                    disk.push_back(hard_ ? site_m_nz_[at] : site_occ_[at]);
                }
            }
            a.count=unsigned(disk.size())-a.offset;
        }
        hr_via_square::Params params{u_net,cx.search_gen,unsigned(hard_),std::bit_cast<unsigned>(pres_),std::bit_cast<unsigned>(vc_f)};
        auto ready=Clock::now();
        std::uint64_t setup=0;
        auto result=hr_via_square::solve(params,cells,disk,setup);
        auto done=Clock::now();
        const auto prior_count=cx.via_checks;
        const float expected=scalar();
        if (std::bit_cast<unsigned>(expected)!=result.price || call_mask!=result.calls ||
            cx.via_checks-prior_count!=std::popcount(result.writes))
            throw std::runtime_error("via-square price, call mask or work differs");
        for (unsigned i=0;i<16;++i) if (cells[i].valid) {
            auto& actual=cx.sites[indices[i]];
            const bool written=(result.writes>>i)&1u;
            if (actual.own!=before[i].own || actual.seen!=(written?cx.search_gen:before[i].seen) ||
                actual.occ!=(written?result.memo[i]:before[i].occ) || written!=bool(((call_mask>>i)&1u) && before[i].seen!=cx.search_gen))
                throw std::runtime_error("via-square ordered cache write differs");
            actual=before[i];
            if (written) { actual.seen=cx.search_gen; actual.occ=static_cast<uint16_t>(result.memo[i]); }
        }
        cx.via_checks=prior_count+std::popcount(result.writes);
        auto ns=[](auto a,auto b){return std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(b-a).count());};
        hr_via_square::record({build,index,pop,unsigned(dest_l),unsigned(X),unsigned(Y),unsigned(disk.size()),unsigned(part)},
                              params,cells,disk,result,{ns(start,ready),setup,ns(ready,done)});
        return std::bit_cast<float>(result.price);
"""


def prepare(tree):
    root = Path(__file__).resolve().parent
    with ZipFile(root/"m4-corner-resident-pages.zip") as old:
        search = tree/"src/router_search.cpp"
        text = search.read_text()
        if text.encode() != old.read("audit/source/src/router_search.cpp"):
            raise ValueError("unexpected integrated route source")
    for ext in ("hpp","mm"):
        name = "corner_via_square."+ext
        (tree/"src"/name).write_bytes((root/name).read_bytes())
        (tree/"src"/("corner_resident_page."+ext)).unlink()
    cmake = tree/"CMakeLists.txt"
    if cmake.read_text().count("src/corner_resident_page.mm")!=2:
        raise ValueError("unexpected Metal targets")
    cmake.write_text(cmake.read_text().replace("src/corner_resident_page.mm","src/corner_via_square.mm"))
    text = replace(text, '#include "corner_resident_page.hpp"', '#include "corner_via_square.hpp"')
    start = text.index("    static thread_local unsigned build_seq=0;")
    original_square = text[text.index("    auto scalar_square =",start):text.index("    auto eval_sq =",start)]
    cases = "\n".join(f"    case {b}: late={3*n//4}; break;" for b,n in VIA_COUNTS.items())
    text = text[:start]+original_square.replace("scalar_square","eval_sq")+"""
    static thread_local unsigned build_seq=0;
    const unsigned build=++build_seq;
    unsigned ordinal=0, late=0, samples[2]{};
    hr_via_square::Census census;
    switch (build) {
"""+cases+"\n    }\n"+text[text.index("    auto eval_via =",start):]
    start = text.index("    auto eval_via =")
    end = text.index("    long long hexp = 0;",start)
    via = text[start:end]
    head, slow = via.split("        float best = detail::kHeurInf;")
    head = replace(head, "        if (h_stat_via_", """        const unsigned index=ordinal++;
        const unsigned pop=unsigned(hr_distance_trace::trace().corners.size());
        if (h_stat_via_""")
    head = replace(head, "== 0) return detail::kHeurInf;", "== 0) { census.count(0,pop); return detail::kHeurInf; }")
    head = replace(head, "&& single) return detail::kHeurInf;", "&& single) { census.count(1,pop); return detail::kHeurInf; }")
    head = replace(head, "                    return vc_f;", "                    { census.count(2,pop); return vc_f; }")
    intro = """        census.count(3,pop);
        const unsigned part=unsigned(index>=late);
        const bool sample=late && samples[part]<32 && single && !p.has_neck && !(soft_margin_on_ && !hard_);
        unsigned call_mask=0;
        auto slow_price=[&]() -> float {
        float best = detail::kHeurInf;"""
    slow = replace(slow, "                const int vocc = via_check", """                call_mask|=1u<<(4*(y-fy0)+(x-fx0));
                const int vocc = via_check""")
    tail = """        auto scalar=[&]() {
            auto n=cx.via_checks;
            float value=slow_price();
            if (call_mask) census.count(4,pop);
            if (cx.via_checks!=n) census.count(5,pop);
            return value;
        };
        if (!sample) return scalar();
        ++samples[part];
"""
    text = text[:start]+head+intro+slow+tail+RUN+"    };\n\n"+text[end:]
    mark="    hr_distance_trace::finish(hexp, ok, cx.heur.exhausted());"
    search.write_text(replace(text,mark,mark+"\n    census.print(build);"))
