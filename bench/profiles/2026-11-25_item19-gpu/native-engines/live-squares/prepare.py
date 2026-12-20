# SPDX-License-Identifier: AGPL-3.0-or-later
"""Attach live square prefetch to six selected coarse builds of a private router."""
import argparse
from pathlib import Path
import shutil


def prepare(tree):
    here = Path(__file__).resolve().parent
    replay = here.parent / 'coarse-square-replay'
    dest = tree / 'src'
    for name in ('device.hpp','predict.hpp','device.mm','device.hip'):
        shutil.copyfile(here/name, dest/name)
    shader = (replay/'square.metal').read_text()
    (dest/'metal_source.hpp').write_text('static constexpr char square_source[] = R"MSL('+shader+')MSL";\n')
    hip = (replay/'check_hip.hip').read_text()
    kernel = hip[hip.index('__global__ void price_squares'):hip.index('void require(')]
    (dest/'hip_kernel.hpp').write_text(kernel.replace('squares::Input','Input'))
    path = dest/'router_search.cpp'
    text = path.read_text()
    start = text.index('    auto eval_sq =')
    stop = text.index('    auto eval_via =', start)
    source = text[start:stop].replace('auto eval_sq =','auto scalar_square =',1)
    before = """
    static thread_local unsigned square_build = 0;
    const unsigned build = ++square_build;
    const bool selected = build == 161 || build == 530 || build == 540 || build == 560 || build == 1121 || build == 1164;
    std::optional<live_squares::Predictor> predictor;
    const bool timed_build = selected && std::getenv("HR_SQUARE_CLOCK");
    auto stamp = [&]() -> long long {
        if (!timed_build) return 0;
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    };
    const long long setup_start = stamp();
    if (selected && !std::getenv("HR_SQUARE_CONTROL")) {
        if (!single || p.has_neck) throw std::runtime_error("unexpected coarse square class");
        predictor.emplace(build, live_squares::Bounds{rx0,ry0,rx1,ry1}, hsx_, hsy_, u_net, hard_, pres_);
    }
"""
    after = """
    auto pack_square = [&](live_squares::Input& out, live_squares::Square s, live_squares::Bounds b) {
        out = {};
        for (int y=b.y0; y<=b.y1; ++y) for (int x=b.x0; x<=b.x1; ++x) {
            const unsigned lane = 4u * (unsigned(y) & 3u) + (unsigned(x) & 3u);
            const auto n = idx(s.layer,x,y);
            const bool allowed = !cx.corr_on || cx.corr[static_cast<std::size_t>(div_cf_.div(uint32_t(y))) * cnx_ +
                                                        div_cf_.div(uint32_t(x))] == cx.corr_gen;
            if (allowed && (!cx.forbid_on || cx.forbid[n] != cx.forbid_gen)) out.active |= 1u << lane;
            if (cx.nodes[n].flags & kFlagTerm) out.terminals |= 1u << lane;
            out.cell[lane] = static_cell_[n];
            out.occupancy[lane] = (margin_map() ? count_m_ : count_)[n];
            out.history[lane] = std::bit_cast<uint32_t>(hist_[n]);
        }
    };
    auto eval_sq = [&](int l,int X,int Y,int x0,int y0,int x1,int y1) {
        auto original = [&] { return scalar_square(l,X,Y,x0,y0,x1,y1); };
        if (!predictor) return original();
        return predictor->request(live_squares::Square{l,X,Y},pack_square,original);
    };
"""
    marker='kHeurCapMult, kHeurCapAdd, decode_fn, eval_sq, eval_via, hexp, &dir_step_);'
    if text.count(marker)!=1 or 'live_squares::Predictor' in text:
        raise ValueError('unexpected coarse search source')
    text=(text[:start]+before+source+after+text[stop:]).replace(marker,marker+"""
    const long long coarse_end = stamp();
    if (predictor) predictor->finish([&](live_squares::Square s, live_squares::Bounds b) {
        return scalar_square(s.layer,s.x,s.y,b.x0,b.y0,b.x1,b.y1);
    });
    if (timed_build) std::fprintf(stderr,"square_span %u %lld %lld %lld\\n",build,
                                 coarse_start - setup_start,coarse_end - coarse_start,stamp() - coarse_end);""")
    call = "    const bool ok = cx.heur.build("
    if text.count(call) != 1:
        raise ValueError("unexpected build entry point")
    text = text.replace(call, "    const long long coarse_start = stamp();\n" + call)
    path.write_text('#include <optional>\n#include "predict.hpp"\n'+text)


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source',type=Path)
    prepare(parser.parse_args().source)
