// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/negotiable_escape_corridors.hpp"

#include <algorithm>
#include <cstdint>
#include <future>
#include <map>
#include <optional>
#include <set>
#include <tuple>
#include "kr/via_spans.hpp"

namespace kr::escape {
namespace {
using Cost = std::int64_t;

void add(NetRoute& r, const Guide& g) {
    r.wires.insert(r.wires.end(), g.wires.begin(), g.wires.end());
    r.vias.insert(r.vias.end(), g.vias.begin(), g.vias.end());
}

bool legal(const Board& b, const RouteResult& r, const RouterOptions& opt) {
    return validate_via_span_rules(b, r).empty() && verify_routes(b, r, opt).empty();
}

std::optional<Guide> build(const Board& b, const RouteResult& base, const RouterOptions& opt, const RowExit& row,
                           int index, int ring) {
    const auto& pad = b.pads[row.pad];
    const auto& net = b.nets[pad.net];
    const auto& path = row.alternatives[index];
    int layer = path.start_layer;
    const int layers = int(b.layers.size());
    if (layer < 0 || layer >= layers || !pad.on_layer(layer) || path.cells.empty() || path.cost < 0) return {};
    const double width = std::max(net.min_width, net.width > 0 ? net.width : b.default_width);
    Guide g{row.pad, index, {}, {}};
    Vec2 here = pad.pos;
    for (const auto& leg : path.legs) {
        const Vec2 end{leg.end_nm.x * .001, leg.end_nm.y * .001};
        if (norm(end - here) > kZeroGap) g.wires.push_back({layer, width, {here, end}});
        here = end;
        if (leg.via == -1) continue;
        if (leg.via < 0 || leg.via >= int(b.vias.size())) return {};
        const auto& ps = b.vias[leg.via];
        const auto span = effective_via_span(b, ps);
        if (!span.valid(layers) || span.layer_step() < 1 || span.is_full_through(layers) ||
            (layer != span.from && layer != span.to) || ps.drill <= 0 || ps.diameter <= ps.drill ||
            ps.diameter * 1000 < ps.drill * 1000 + 2.0 * ring || (ps.kind == ViaKind::Micro && span.layer_step() != 1))
            return {};
        g.vias.push_back({leg.via, end});
        layer = layer == span.from ? span.to : span.from;
    }
    if (g.wires.empty() && g.vias.empty()) return {};
    RouteResult trial = base;
    add(trial.nets[pad.net], g);
    if (!legal(b, trial, opt)) return {};
    return g;
}

struct Bid {
    Guide guide;
    std::set<int> cells;
    Cost cost;
    Cost history = 0;
    bool failed = false;
};

struct Applicant {
    const RowExit* row;
    std::vector<Bid> bids;
};

bool mixed(const Board& b, const std::vector<Applicant>& applicants, const StagePlan& plan) {
    std::set<int> connector, balls, accepted;
    for (const auto& g : plan.guides) accepted.insert(g.pad);
    std::map<std::string, std::pair<int, int>> coverage;
    for (const auto& a : applicants) {
        const auto& pad = b.pads[a.row->pad];
        if (a.row->connector)
            connector.insert(pad.net);
        else {
            balls.insert(pad.net);
            auto& [kept, total] = coverage[pad.ref];
            ++total;
            kept += accepted.contains(a.row->pad);
        }
    }
    for (const auto& c : coverage)
        if (2 * c.second.first >= c.second.second) return false;
    return std::ranges::any_of(balls, [&](int n) { return connector.contains(n); });
}
} // namespace

StagePlan negotiate(const Board& b, const RouteResult& base, const RouterOptions& opt, std::span<const RowExit> rows,
                    Negotiation cfg) {
    StagePlan plan;
    if (!opt.escape_lanes || cfg.pitch_nm <= 0 || cfg.pitch_nm > 500000 || cfg.min_ring_nm < 0 || cfg.rounds < 1 ||
        cfg.rounds > 1024 || cfg.history < 0 || cfg.congestion < 0 || b.nets.size() != base.nets.size())
        return plan;
    std::vector<Applicant> applicants;
    std::set<int> pads;
    for (const auto& row : rows) {
        if (row.pad < 0 || row.pad >= int(b.pads.size()) || !pads.insert(row.pad).second) return {};
        const int n = b.pads[row.pad].net;
        if (n < 0 || n >= int(b.nets.size()) || b.nets[n].pads.size() < 2 || base.nets[n].fanout ||
            base.nets[n].complete() || std::ranges::find(opt.skip_nets, b.nets[n].name) != opt.skip_nets.end() ||
            std::ranges::find(opt.protected_nets, b.nets[n].name) != opt.protected_nets.end())
            continue;
        applicants.push_back({&row, {}});
    }
    std::ranges::sort(applicants, [](const Applicant& a, const Applicant& z) {
        if (a.row->priority != z.row->priority) return a.row->priority > z.row->priority;
        return a.row->pad < z.row->pad;
    });
    // Workers write disjoint slots. Only the serial commit sees other
    // guides. A different worker count cannot change the proposal order.
    const int workers = std::clamp(opt.threads, 1, 4);
    auto prepare = [&](int i) {
        for (; i < int(applicants.size()); i += workers) {
            auto& a = applicants[i];
            for (int j = 0; j < int(a.row->alternatives.size()); ++j) {
                const auto& c = a.row->alternatives[j];
                if (auto g = build(b, base, opt, *a.row, j, cfg.min_ring_nm))
                    a.bids.push_back({std::move(*g), {c.cells.begin(), c.cells.end()}, c.cost});
            }
        }
    };
    std::vector<std::future<void>> jobs;
    for (int i = 1; i < workers; ++i) jobs.push_back(std::async(std::launch::async, prepare, i));
    prepare(0);
    for (auto& job : jobs) job.get();

    std::set<int> busy;
    RouteResult trial = base;
    for (int round = 0; round < cfg.rounds; ++round) {
        bool retry = false;
        for (auto& a : applicants) {
            Bid* best = nullptr;
            Cost low = 0;
            for (auto& bid : a.bids) {
                if (bid.failed) continue;
                Cost cost = bid.cost + bid.history;
                for (int cell : bid.cells)
                    if (busy.contains(cell)) cost += cfg.congestion;
                if (!best || std::tie(cost, *bid.cells.begin(), bid.guide.alternative) <
                                 std::tie(low, *best->cells.begin(), best->guide.alternative)) {
                    low = cost;
                    best = &bid;
                }
            }
            if (!best) continue;
            if (std::ranges::any_of(best->cells, [&](int cell) { return busy.contains(cell); })) {
                best->history += cfg.history;
            } else {
                RouteResult next = trial;
                add(next.nets[b.pads[a.row->pad].net], best->guide);
                if (legal(b, next, opt)) {
                    trial = std::move(next);
                    busy.insert(best->cells.begin(), best->cells.end());
                    plan.guides.push_back(std::move(best->guide));
                    a.bids.clear();
                    continue;
                }
                best->failed = true; // exact clearance conflict across distinct grid cells
            }
            ++plan.yields;
            retry = true;
        }
        if (!retry) break;
    }
    if (mixed(b, applicants, plan)) {
        plan.discarded = true;
        plan.guides.clear();
    }
    return plan;
}
} // namespace kr::escape
