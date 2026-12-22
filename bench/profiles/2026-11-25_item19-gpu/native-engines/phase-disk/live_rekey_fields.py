# SPDX-License-Identifier: AGPL-3.0-or-later
"""Use native Metal priorities for four real second-chance queue rebuilds."""
import argparse
from pathlib import Path
import shutil

from window_modes import prepare as record_modes
from instrument import change


def prepare(tree):
    record_modes(tree)
    src = tree / "src"
    for filename in ("rekey_fields.hpp", "rekey_fields.mm", "rekey_fields.metal"):
        shutil.copyfile(Path(__file__).with_name(filename), src / filename)
    with (tree / "CMakeLists.txt").open("a") as f:
        f.write("""
target_sources(kr_core PRIVATE src/rekey_fields.mm)
set_property(TARGET kr_core PROPERTY OBJCXX_STANDARD 20)
set_source_files_properties(src/rekey_fields.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc;-ffp-contract=off")
""")
    field = src / "heuristic.hpp"
    change(field, '#include "astar_heap.hpp"', '#include "astar_heap.hpp"\n#include "rekey_fields.hpp"')
    anchor = "    inline float lookup(int l, int x, int y)"
    change(field, anchor + " {", """    void rekey_params(rekey_fields::Params& p) const {
        p.window = {rx0_, ry0_, rx1_, ry1_};
        p.squares = {cx0_, cy0_, cx1_, cy1_};
        p.coarse_sources = {sbox_x0_, sbox_y0_, sbox_x1_, sbox_y1_};
        p.shift = shift_; p.coarse_gen = gen_;
        p.coarse_exhausted = exhausted_; p.coarse_stop = stop_f_;
        p.round_slack = kHeurRoundSlack; p.abs_slack = kHeurAbsSlack;
    }
    void rekey_sample(rekey_fields::Query& q, int l) const {
        const int x = q.x >> shift_, y = q.y >> shift_;
        q.goal_gen = sq_goal_[(std::size_t(l)*sy_ + y)*sx_ + x];
        const auto base = (std::size_t(l)*vy_ + y)*vx_ + x;
        for (unsigned k=0; k<4; ++k) {
            const auto& v = corners_[base + (k >> 1)*vx_ + (k & 1)];
            q.corners[k] = {v.d, v.tag};
        }
    }
""" + anchor + " {")
    change(field, anchor + " const {", """    void rekey_params(rekey_fields::Params& p) const {
        p.fine_sources = {sx0_, sy0_, sx1_, sy1_};
        p.fine_gen = gen_; p.fine_exhausted = exhausted_; p.fine_stop = stop_f_;
    }
    rekey_fields::Sample rekey_sample(std::size_t n) const {
        return {cells_[n].d, cells_[n].tag};
    }
""" + anchor + " const {")
    search = src / "router_search.cpp"
    change(search, '#include "live_queue_trace.hpp"', '#include "live_queue_trace.hpp"\n#include <fstream>')
    change(src / "router_internal.hpp", "    PhaseProfile phase_open_;",
           "    unsigned rekey_field_groups_ = 0, mode_ordinal_ = 0;\n    PhaseProfile phase_open_;")
    change(search, "    indexed_search::WindowTrace trace(", "    const unsigned ordinal = mode_ordinal_++;\n    indexed_search::WindowTrace trace(")
    # Preserve the original reinsertion order and the CPU heap for both branches.
    start = "            for (int en : cx.rekey_buf) {"
    code = """            const unsigned group = 2 * unsigned(hard_) + unsigned(fine_stage);
            const auto layer_cells = int64_t(rx1-rx0+1) * (ry1-ry0+1) * nl_;
            if (phase_open_.name == "second chance" && heur_b4_active && layer_cells > 524288
                && !cx.rekey_buf.empty() && !(rekey_field_groups_ & (1u << group))) {
                rekey_fields::Params params{};
                params.count = static_cast<unsigned>(cx.rekey_buf.size());
                params.fine_active = heur_fine_active;
                cx.heur.rekey_params(params);
                if (heur_fine_active) cx.fheur.rekey_params(params);
                std::vector<rekey_fields::Query> queries;
                queries.reserve(params.count);
                for (int en : cx.rekey_buf) {
                    rekey_fields::Query q{};
                    int el;
                    decode(en, el, q.x, q.y);
                    q.node = en; q.g = cx.nodes[en].g; q.octile = octile_h(q.x,q.y);
                    cx.heur.rekey_sample(q, el);
                    if (heur_fine_active) q.fine = cx.fheur.rekey_sample(en);
                    queries.push_back(q);
                }
                const auto replies = rekey_fields::evaluate(params, queries);
                auto save = [&](const char* ext, const void* data, std::size_t bytes) {
                    std::ofstream out("rekey-" + std::to_string(group) + ext, std::ios::binary);
                    out.exceptions(std::ios::badbit | std::ios::failbit);
                    out.write(static_cast<const char*>(data), bytes);
                    out.close();
                };
                save(".params", &params, sizeof(params));
                save(".queries", queries.data(), queries.size()*sizeof(queries[0]));
                save(".replies", replies.data(), replies.size()*sizeof(replies[0]));
                unsigned inserted = 0;
                for (std::size_t i=0; i<queries.size(); ++i) {
                    const auto& q = queries[i];
                    const float hv = h(node_l(q.node), q.x, q.y);
                    if (std::bit_cast<uint32_t>(replies[i].h) != std::bit_cast<uint32_t>(hv)
                        || std::bit_cast<uint32_t>(replies[i].priority) != std::bit_cast<uint32_t>(q.g + hv))
                        throw std::logic_error("Metal adaptive frontier priority differs");
                    if (std::isfinite(replies[i].h)) {
                        push(replies[i].priority, q.node);
                        ++inserted;
                    }
                }
                rekey_field_groups_ |= 1u << group;
                std::fprintf(stderr, "hr_rekey_field %u %u %d %lld %u %u\\n",
                    group, ordinal, net, static_cast<long long>(layer_cells), params.count, inserted);
            } else """ + start.lstrip()
    change(search, start, code)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    prepare(parser.parse_args().source)
