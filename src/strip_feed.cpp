// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/shop_preview.hpp"

#include "ai_cost_cliff_native.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <tuple>

namespace kr::cost_cliff {
namespace {
bool consolidate(SmtJob& job, const FeedRequest& request, const Config& cfg) {
    if (request.approved.empty()) return true;
    if (!request.check || !cfg.supply) return false;
    const auto issued = detail::timestamp(cfg.supply->snapshot_timestamp_utc);
    const auto reference = detail::timestamp(cfg.reference_timestamp_utc);
    if (!issued || !reference || *issued > *reference) return false;
    const auto& catalog = cfg.supply->part_catalog;
    std::set<std::string> seen;
    for (const auto& swap : request.approved) {
        const auto it = std::ranges::find(job.parts, swap.reference, &SmtPart::reference);
        if (it == job.parts.end() || it->dnp || it->line.mpn != swap.from || swap.from == swap.to ||
            swap.from.empty() || swap.to.empty() || !seen.insert(swap.reference).second ||
            !catalog.contains(swap.from) || !catalog.contains(swap.to)) return false;
        const auto& original = catalog.at(swap.from);
        if (original.package != it->line.package || !original.pin_compatible_alternates.contains(swap.to) ||
            !detail::qualified(original, catalog.at(swap.to))) return false;
        it->line.mpn = swap.to;
    }
    const auto checks = request.check(request.panel, job);
    return checks.electrical && checks.mechanical;
}

bool valid(const TapeStrip& s) {
    auto within = [&](const auto& indices) { return indices.empty() || *indices.rbegin() < s.pockets; };
    return !s.id.empty() && !s.line.mpn.empty() && !s.line.package.empty() && s.line.tape_width_mm > 0 &&
           s.pockets && s.leader <= s.pockets && within(s.damaged) && within(s.splices) &&
           s.pick_quarters >= 0 && s.pick_quarters < 4 && !s.allowed_turns.empty() &&
           *s.allowed_turns.begin() >= 0 && *s.allowed_turns.rbegin() < 4 &&
           std::isfinite(s.pitch_mm) && s.pitch_mm > 0;
}

struct Fragment {
    const TapeStrip* strip;
    std::size_t start, length;
};
using Positions = std::vector<std::size_t>;

int turn(const SmtStep& step, const TapeStrip& strip) {
    return (static_cast<int>(step.rotation_deg / 90) + 4 - strip.pick_quarters) % 4;
}

void split(const TapeStrip& strip, const SmtProgram& program, const Positions& positions,
           std::vector<Fragment>& pieces) {
    // The same sequence repeats on each panel. An incompatible rotation
    // limits this strip to the first incomplete panel.
    std::size_t capacity = strip.pockets;
    for (std::size_t i = 0; i < positions.size(); ++i) {
        if (!strip.allowed_turns.contains(turn(program.steps[positions[i]], strip))) {
            capacity = i;
            break;
        }
    }
    std::set<std::size_t> stops = strip.damaged;
    stops.insert(strip.splices.begin(), strip.splices.end());
    stops.insert(strip.pockets);
    std::size_t start = strip.leader;
    for (auto end : stops) {
        if (end < start) continue;
        start += std::min(strip.reload_loss, end - start);
        pieces.push_back({&strip, start, std::min(capacity, end - start)});
        if (end == strip.pockets) break;
        start = end + 1;
    }
}

bool earlier(const Pick& a, const Pick& b) {
    return std::tie(a.panel, a.placement) < std::tie(b.panel, b.placement);
}

// Each line has its own stock. Every block requires the same number of
// consecutive picks. Sum the whole blocks and keep the longest tail last.
void allocate(FeedReview& result, const SmtStation& station, const Positions& positions,
              std::vector<Fragment>& pieces, std::size_t panels, std::size_t interval) {
    const auto& steps = result.program->steps;
    const auto demand = positions.size() * panels;
    const auto block = positions.size() * interval;
    std::size_t used = 0;
    auto pick = [&](const Fragment& piece, std::size_t offset) {
        const auto index = positions[used % positions.size()];
        const auto& step = steps[index];
        const auto* tape = piece.strip;
        return Pick{tape ? tape->id : "", station.bank, station.line.mpn, step.reference, station.slot,
                    piece.start + offset, used / positions.size(), index, tape ? turn(step, *tape) : 0};
    };
    if (pieces.empty()) pieces.push_back({nullptr, 0, 0});
    auto best = std::ranges::max_element(pieces, {}, [&](const Fragment& p) { return p.length % block; });
    std::rotate(best, best + 1, pieces.end());
    for (const auto& piece : pieces) {
        auto count = piece.length;
        if (&piece != &pieces.back()) count -= count % block;
        for (std::size_t i = 0; i < count && used < demand; ++i, ++used)
            result.schedule.push_back(pick(piece, i));
        if (used == demand) return;
    }
    auto failure = pick(pieces.back(), pieces.back().length);
    if (!result.exhausted || earlier(failure, *result.exhausted)) result.exhausted = std::move(failure);
}
} // namespace

FeedReview prove_feed(const Config& cfg, const FeedRequest& request) {
    const auto panels = cfg.order_quantity;
    const auto interval = request.reload_every ? request.reload_every : panels;
    if (!panels || panels % interval) return {};
    auto job = request.panel;
    if (!consolidate(job, request, cfg)) return {};
    auto plan = SmtFeederSequencePlanner::plan(job);
    if (!plan.audit.verified() || plan.program.steps.empty() ||
        plan.program.steps.size() > std::numeric_limits<std::size_t>::max() / panels) return {};

    std::map<SmtLine, Positions> demand;
    for (std::size_t i = 0; i < plan.program.steps.size(); ++i) {
        const auto& step = plan.program.steps[i];
        if (!step.line.tape_width_mm || std::fmod(step.rotation_deg, 90) != 0) return {};
        demand[step.line].push_back(i);
    }
    std::map<SmtLine, double> pitch;
    for (const auto& part : job.parts)
        if (!part.dnp) pitch[part.line] = part.tape_pitch_mm;
    std::map<SmtLine, std::vector<Fragment>> stock;
    std::set<std::string> ids;
    for (const auto& strip : request.strips) {
        if (!valid(strip) || !ids.insert(strip.id).second) return {};
        if (demand.contains(strip.line) && strip.pitch_mm == pitch.at(strip.line))
            split(strip, plan.program, demand.at(strip.line), stock[strip.line]);
    }

    FeedReview result;
    result.status = Status::Assessed;
    result.program = std::move(plan.program);
    for (const auto& station : result.program->feeders) {
        if (demand.contains(station.line))
            allocate(result, station, demand.at(station.line), stock[station.line], panels, interval);
    }
    std::ranges::sort(result.schedule, earlier);
    if (result.exhausted) {
        auto end = std::ranges::lower_bound(result.schedule, *result.exhausted, earlier);
        result.schedule.erase(end, result.schedule.end());
    }
    return result;
}
} // namespace kr::cost_cliff
