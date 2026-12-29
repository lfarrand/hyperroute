// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/conflict_replay.hpp"

#include <algorithm>
#include <ostream>
#include <stdexcept>
#include <tuple>

#include "kr/ai_route_trace.hpp"
#include "kr/board_input.hpp"
#include "router_internal.hpp"

namespace kr::grid_router {
namespace {

std::string digest(std::string_view s) {
    if (s.size() != 64 || s.find_first_not_of("0123456789abcdef") != std::string_view::npos)
        throw std::invalid_argument("Use 64 lower-case hexadecimal digits for each SHA-256 value.");
    return std::string(s);
}

}  // namespace

ConflictReplay::ConflictReplay(std::string_view board_sha256, std::string_view rules_sha256, std::size_t limit)
    : board_(digest(board_sha256)), rules_(digest(rules_sha256)), limit_(limit) {
    if (limit > max_cells) throw std::invalid_argument("The conflict record limit exceeds 65536 cells.");
    passes_.reserve(max_passes);
    cells_.reserve(limit);
}

std::size_t ConflictReplay::storage_bytes() const {
    return sizeof(*this) + board_.capacity() + rules_.capacity() + 2 +
           passes_.capacity() * sizeof(Pass) + cells_.capacity() * sizeof(ConflictCell);
}

RouteResult ConflictReplay::route(const Board& board, const RouterOptions& options, AiRouteTrace* trace) {
    require_routing_input(board);
    if (options.wave_capture) check_wave_options(options);
    GridRouter router(board, detail::with_margin(options), options);
    if (trace) {
        if (!options.profile_nets || !trace->board_.empty())
            throw std::invalid_argument("Use a new trace with net profiles.");
        trace->board_ = board_;
        trace->options_ = rules_;
        router.ai_trace_ = trace;
    }
    router.opt_.progress = [&](const Progress& progress) {
        if (progress.phase == "negotiate" && last_pass_ == 0) {
            const auto fingerprint = std::to_string(router.wave_fingerprint());
            if (trace) trace->fingerprint_ = fingerprint;
            rules_ = input_sha256(rules_ + ":" + fingerprint);
        }
        observe(router, progress);
        if (options.progress) options.progress(progress);
    };
    auto result = router.run();
    // The outer driver can start a second grid to settle disputed mask apertures.
    // Never return the first attempt as the selected route in that case.
    if (!result.contested_mask_apertures.empty())
        throw std::invalid_argument("Conflict replay cannot capture a mask aperture retry.");
    if (options.on_checkpoint && !result.stopped_early)
        options.on_checkpoint(result, "final", result.iterations);
    return result;
}

bool ConflictReplay::complete(int pass) const {
    return pass > 0 && static_cast<std::size_t>(pass) <= passes_.size() && passes_[pass - 1].complete;
}

std::span<const ConflictCell> ConflictReplay::cells(int pass) const {
    if (pass <= 0 || static_cast<std::size_t>(pass) > passes_.size()) return {};
    const Pass& p = passes_[pass - 1];
    return std::span<const ConflictCell>(cells_).subspan(p.begin, p.count);
}

void ConflictReplay::observe(const GridRouter& r, const Progress& progress) {
    if (progress.phase != "negotiate") return;
    if (progress.pass <= last_pass_) throw std::invalid_argument("Pass numbers must increase.");
    last_pass_ = progress.pass;
    if (last_pass_ > max_passes) return;
    passes_.resize(last_pass_, Pass{cells_.size(), 0, false, false});
    auto& pass = passes_.back();
    if (r.stopped_early_.load()) return;

    int nets = 0;
    bool full = false;
    for (int net = 0; net < static_cast<int>(r.states_.size()) && !full; ++net) {
        if (!r.plans_[net].routable) continue;
        const auto before = cells_.size();
        for (const Conn& c : r.states_[net].conns) {
            for (std::size_t k = 0; k < c.nodes.size(); ++k) {
                if (!r.vertex_conflict(net, c, k)) continue;
                if (cells_.size() == limit_) {
                    full = true;
                    break;
                }
                const int n = c.nodes[k], l = r.node_l(n), x = r.node_x(n), y = r.node_y(n);
                const bool via = k + 1 < c.nodes.size() && r.node_l(c.nodes[k + 1]) != l;
                // The test for one other net uses the full via span.
                if (via && r.partial_vias_active_) {
                    cells_.resize(pass.begin);
                    return;
                }
                const double width = r.net_layer_width(net, l, c.narrow[k] != 0);
                int others = 0;
                for (int i = 0; i < static_cast<int>(r.states_.size()); ++i)
                    if (r.net_exact_conflict(net, l, x, y, width, via, true, 0.0, i)) ++others;
                if (!others) {
                    cells_.resize(pass.begin);
                    return;  // The router found a conflict. Its owners are unknown.
                }
                cells_.push_back({l, x, y, net, via, others});
            }
            if (full) break;
        }
        if (cells_.size() > before) ++nets;
    }

    // A branch can visit the same vertex twice. Keep the wider of two track tests.
    const auto start = cells_.begin() + static_cast<std::ptrdiff_t>(pass.begin);
    std::sort(start, cells_.end());
    const auto same = [](const ConflictCell& a, const ConflictCell& b) {
        return std::tie(a.layer, a.x, a.y, a.net, a.via) == std::tie(b.layer, b.x, b.y, b.net, b.via);
    };
    auto end = start;
    for (auto it = start; it != cells_.end(); ++it) {
        if (end != start && same(end[-1], *it)) --end;
        *end++ = *it;
    }
    cells_.erase(end, cells_.end());
    pass.count = cells_.size() - pass.begin;
    pass.truncated = full;
    if (full) truncated_ = true;
    pass.complete = !full && nets == progress.nets_in_conflict;
}

void ConflictReplay::write_json(std::ostream& out) const {
    // Use decimal strings so the stream locale and format flags cannot change the record.
    out << "{\"schema\":\"kr.conflicts.v1\",\"board_sha256\":\"" << board_
        << "\",\"rules_sha256\":\"" << rules_ << "\",\"last_pass\":" << std::to_string(last_pass_)
        << ",\"passes\":[";
    for (int i = 1; i <= static_cast<int>(passes_.size()); ++i) {
        if (i != 1) out << ',';
        out << "{\"pass\":" << std::to_string(i) << ",\"status\":\""
            << (passes_[i - 1].truncated ? "truncated" : complete(i) ? "complete" : "missing_data") << "\",\"cells\":[";
        bool first = true;
        for (const auto& c : cells(i)) {
            if (!first) out << ',';
            first = false;
            out << '[' << std::to_string(c.layer) << ',' << std::to_string(c.x) << ',' << std::to_string(c.y)
                << ',' << std::to_string(c.net) << (c.via ? ",\"via\"," : ",\"track\",")
                << std::to_string(c.competitors) << ']';
        }
        out << "]}";
    }
    out << "],\"truncated\":" << (last_pass_ > max_passes || truncated_ ? "true" : "false") << "}\n";
    if (!out) throw std::runtime_error("Cannot write the conflict record.");
}

}  // namespace kr::grid_router
