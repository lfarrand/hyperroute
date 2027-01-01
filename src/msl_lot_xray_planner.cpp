// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/msl_lot_xray_planner.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace kr {
namespace {

using Seconds = std::int64_t;
using Ids = std::set<std::string>;

bool named(const std::string& id) {
    return id.find_first_not_of(" \t\r\n") != std::string::npos;
}

// A product can round up to a whole second. Check its exact sign relative
// to that second before we discard the fraction.
Seconds floor_seconds(double hours) {
    const double whole = std::floor(hours * 3600);
    return static_cast<Seconds>(whole) - (std::fma(hours, 3600.0, -whole) < 0);
}

void validate(const MslReel& reel, Seconds start) {
    // Binary64 represents each whole second in this range.
    constexpr double max_hours = (Seconds{1} << 53) / 3600;
    // J-STD-020F floor limits in enum order. Levels 1 and 6 use the supplied limit.
    constexpr std::array<int, 9> limits{0, 0, 8760, 672, 168, 72, 48, 24, 0};
    const auto level = static_cast<std::size_t>(reel.msl_level);
    if (!named(reel.reel_id) || !named(reel.part_id) || reel.qty_available < 0 ||
        !level || level >= limits.size() || !std::isfinite(reel.floor_life_hours) ||
        reel.floor_life_hours <= 0 || reel.floor_life_hours > max_hours ||
        (limits[level] && reel.floor_life_hours > limits[level]) ||
        !std::isfinite(reel.accumulated_exposure_hours) || reel.accumulated_exposure_hours < 0 ||
        reel.accumulated_exposure_hours > max_hours ||
        (reel.opened_at && (*reel.opened_at < 0 || *reel.opened_at > start)))
        throw std::invalid_argument("Invalid reel or floor limit");
    if (!reel.validated_bake_state) return;
    const auto& bake = *reel.validated_bake_state;
    if (!bake.validated || reel.bake_banned || !reel.opened_at || bake.start_s < *reel.opened_at ||
        bake.end_s > start || bake.end_s <= bake.start_s || reel.min_bake_s <= 0 ||
        bake.end_s - bake.start_s < reel.min_bake_s || reel.min_bake_c <= 0 ||
        bake.temperature_c < reel.min_bake_c || bake.temperature_c > reel.max_bake_c)
        throw std::invalid_argument("Invalid or prohibited reel bake");
}

struct Stock {
    int remaining;
    std::optional<Seconds> opened;
    auto operator<=>(const Stock&) const = default;
};

struct State {
    Ids done, mounted;
    std::map<std::string, Stock> stock;
    auto operator<=>(const State&) const = default;
};

struct ShiftData {
    State initial;
    std::map<std::string, const MslReel*> reels;
    std::map<std::string, const MslLot*> lots;
    std::vector<const MslLot*> order;
    const MslShift& shift;

    explicit ShiftData(const MslShift& input) : shift(input) {
        if (shift.start_s < 0 || shift.reload_s < 0 || !shift.feeder_slots)
            throw std::invalid_argument("Invalid shift time or feeder capacity");
        for (const auto& reel : shift.reels) {
            validate(reel, shift.start_s);
            if (!reels.emplace(reel.reel_id, &reel).second)
                throw std::invalid_argument("Duplicate physical reel");
            initial.stock.emplace(reel.reel_id, Stock{reel.qty_available, reel.opened_at});
        }
        for (const auto& lot : shift.lots) {
            if (!named(lot.lot_id) || !lots.emplace(lot.lot_id, &lot).second || lot.demand.empty() ||
                lot.queue_s < 0 || lot.process_s <= 0 || lot.due_s < 0)
                throw std::invalid_argument("Invalid or duplicate lot");
            for (const auto& draw : lot.demand)
                if (!named(draw.part_id) || draw.quantity <= 0)
                    throw std::invalid_argument("Invalid reel demand");
            order.push_back(&lot);
        }
        std::sort(order.begin(), order.end(), [](const auto* a, const auto* b) {
            return std::tie(a->due_s, a->lot_id) < std::tie(b->due_s, b->lot_id);
        });
    }
};

bool allowed(const MslLot& lot, const std::string& step) {
    return named(step) && (!lot.allowed_steps || lot.allowed_steps->contains(step));
}

// Replay one proposed setup on a private copy of the ledger.
bool advance(const ShiftData& data, const MslLot& lot, State& state, LotRun& run) {
    if (!state.done.insert(lot.lot_id).second || run.draws.size() != lot.demand.size() ||
        run.mounted.size() > data.shift.feeder_slots || !allowed(lot, "reflow") ||
        (lot.queue_s && !allowed(lot, "queue"))) return false;
    for (const auto& step : lot.process_steps)
        if (step == "bake" || !allowed(lot, step)) return false;

    run.queue_start_s = run.start_s;
    if (run.start_s > lot.due_s) return false;
    for (const auto& id : run.mounted) {
        if (state.mounted.contains(id)) continue;
        if (!allowed(lot, "reload") || data.shift.reload_s > lot.due_s - run.queue_start_s)
            return false;
        run.loads.insert(id);
        run.queue_start_s += data.shift.reload_s;
    }
    if (lot.queue_s > lot.due_s - run.queue_start_s) return false;
    const Seconds process_start = run.queue_start_s + lot.queue_s;
    if (lot.process_s > lot.due_s - process_start) return false;
    run.reflow_s = process_start + lot.process_s;

    auto unused = run.loads;
    for (std::size_t i = 0; i < run.draws.size(); ++i) {
        auto& draw = run.draws[i];
        const auto& need = lot.demand[i];
        if (!run.mounted.contains(draw.reel_id) || !data.reels.contains(draw.reel_id)) return false;
        unused.erase(draw.reel_id);
        const auto& reel = *data.reels.at(draw.reel_id);
        auto& stock = state.stock.at(draw.reel_id);
        if (reel.part_id != need.part_id || stock.remaining < need.quantity) return false;
        if (!stock.opened) {
            if (!allowed(lot, "open")) return false;
            stock.opened = run.start_s;
        }
        draw.opened_at = *stock.opened;
        const auto& bake = reel.validated_bake_state;
        if (!bake && reel.msl_level == Msl::M6) return false;
        const auto elapsed = run.reflow_s - (bake ? bake->end_s : draw.opened_at);
        const double prior = bake ? 0 : reel.accumulated_exposure_hours;
        // Round the limit down and the prior exposure up.
        const auto budget = floor_seconds(reel.floor_life_hours) + floor_seconds(-prior);
        draw.exposure_hours = prior + static_cast<double>(elapsed) / 3600;
        if (elapsed > budget || draw.exposure_hours > reel.floor_life_hours)
            return false;
        draw.quantity = need.quantity;
        stock.remaining -= need.quantity;
        draw.remaining = stock.remaining;
    }
    state.mounted = run.mounted;
    return unused.empty();
}

class ScheduleSearch {
    const ShiftData& data;
    bool fixed_order;
    std::optional<MslSchedule> best;
    MslSchedule path;
    std::map<State, std::size_t> visited;

    bool can_finish(const State& state, Seconds start) const {
        // Even with no new loads, earliest due dates must fit. Pooling all
        // reels for each part gives a lower bound on its new loads.
        std::map<std::string, std::int64_t> needed;
        for (const auto* lot : data.order) {
            if (state.done.contains(lot->lot_id)) continue;
            if (lot->queue_s > lot->due_s - start) return false;
            start += lot->queue_s;
            if (lot->process_s > lot->due_s - start) return false;
            start += lot->process_s;
            for (const auto& draw : lot->demand) needed[draw.part_id] += draw.quantity;
        }
        for (const auto& id : state.mounted)
            needed[data.reels.at(id)->part_id] -= state.stock.at(id).remaining;
        const auto loads = std::count_if(needed.begin(), needed.end(),
                                         [](const auto& row) { return row.second > 0; });
        if (best && static_cast<std::size_t>(loads) >= best->feeder_changes - path.feeder_changes)
            return false;
        for (const auto& [id, stock] : state.stock)
            if (!state.mounted.contains(id)) needed[data.reels.at(id)->part_id] -= stock.remaining;
        return std::none_of(needed.begin(), needed.end(), [](const auto& row) { return row.second > 0; });
    }

    void visit(const State& state) {
        if (best && path.feeder_changes >= best->feeder_changes) return;
        if (state.done.size() == data.order.size()) {
            best = path;
            return;
        }
        const auto start = path.runs.empty() ? data.shift.start_s : path.runs.back().reflow_s;
        if (!can_finish(state, start)) return;
        // Equal completed lots imply equal process and queue time. Fewer loads
        // reach the same ledger earlier. The opening times are part of the key.
        auto [it, fresh] = visited.emplace(state, path.feeder_changes);
        if (!fresh && it->second <= path.feeder_changes) return;
        it->second = path.feeder_changes;
        for (const auto* lot : data.order) {
            if (state.done.contains(lot->lot_id)) continue;
            LotRun run;
            run.lot_id = lot->lot_id;
            run.start_s = start;
            assign(state, *lot, run);
            if (fixed_order) break;
        }
    }

    void assign(const State& state, const MslLot& lot, LotRun& run) {
        if (run.mounted.size() > data.shift.feeder_slots) return;
        if (run.draws.size() == lot.demand.size()) {
            std::vector<std::string> idle;
            for (const auto& id : state.mounted)
                if (!run.mounted.contains(id)) idle.push_back(id);
            retain(state, lot, run, idle, 0);
            return;
        }
        const auto& need = lot.demand[run.draws.size()];
        for (const auto& [id, reel] : data.reels) {
            if (reel->part_id != need.part_id || state.stock.at(id).remaining < need.quantity) continue;
            const bool added = run.mounted.insert(id).second;
            run.draws.push_back({id});
            assign(state, lot, run);
            run.draws.pop_back();
            if (added) run.mounted.erase(id);
        }
    }

    // An idle reel can stay until another reel needs its slot. Enumerate
    // every choice of retained reels when the bank cannot hold all of them.
    void retain(const State& state, const MslLot& lot, LotRun& run,
                const std::vector<std::string>& idle, std::size_t index) {
        if (index < idle.size() && run.mounted.size() < data.shift.feeder_slots) {
            run.mounted.insert(idle[index]);
            retain(state, lot, run, idle, index + 1);
            run.mounted.erase(idle[index]);
            if (idle.size() - index > data.shift.feeder_slots - run.mounted.size())
                retain(state, lot, run, idle, index + 1);
            return;
        }
        State next = state;
        LotRun actual = run;
        if (!advance(data, lot, next, actual)) return;
        path.feeder_changes += actual.loads.size();
        path.runs.push_back(std::move(actual));
        visit(next);
        path.feeder_changes -= path.runs.back().loads.size();
        path.runs.pop_back();
    }

public:
    ScheduleSearch(const ShiftData& input, bool fixed) : data(input), fixed_order(fixed) {}

    std::optional<MslSchedule> solve(const std::optional<MslSchedule>& incumbent = {}) {
        best = incumbent;
        visit(data.initial);
        return best;
    }
};

} // namespace

MslLotPlan MslLotPlanner::plan(const MslShift& shift) {
    const ShiftData data(shift);
    auto due = ScheduleSearch(data, true).solve();
    return {due, ScheduleSearch(data, false).solve(due)};
}

bool MslLotPlanner::verify(const MslShift& shift, const MslSchedule& schedule) {
    const ShiftData data(shift);
    State state = data.initial;
    Seconds start = shift.start_s;
    std::size_t changes = 0;
    for (const auto& run : schedule.runs) {
        if (!data.lots.contains(run.lot_id)) return false;
        LotRun replay;
        replay.lot_id = run.lot_id;
        replay.start_s = start;
        replay.mounted = run.mounted;
        for (const auto& draw : run.draws) replay.draws.push_back({draw.reel_id});
        if (!advance(data, *data.lots.at(run.lot_id), state, replay) || replay != run) return false;
        changes += replay.loads.size();
        start = replay.reflow_s;
    }
    return changes == schedule.feeder_changes && state.done.size() == data.lots.size();
}

namespace {

bool fraction(int value) {
    return value >= 0 && value <= 1000;
}

bool distinguish(const XrayCalibration& view, const XrayMeasurement& m) {
    if (m.gap_um < 0 || m.contrast_counts < 0 || !fraction(m.neighbor_permille) ||
        !fraction(m.opposite_permille))
        throw std::invalid_argument("Invalid X-ray measurement");

    // Subtract all possible losses. Do not assume independent occlusion.
    const int signal = 1000 - view.attenuation_permille - m.neighbor_permille - m.opposite_permille;
    if (signal * std::int64_t{m.contrast_counts} <= 2000LL * view.noise_counts) return false;

    // Refer detector blur to the object plane. Round each uncertainty up.
    const auto distance = std::int64_t{view.source_object_mm} + view.object_detector_mm;
    const auto blur = (std::int64_t{view.focal_spot_um} * view.object_detector_mm +
                       distance - 1) / distance;
    const auto tilt = (std::int64_t{view.lever_um} * view.tilt_slope_ppm + 999999) / 1000000;
    return m.gap_um > view.resolution_um + blur + 2 * (tilt + view.pose_error_um);
}

XrayPlan observe(const XrayRecipe& recipe) {
    if (!named(recipe.package) || recipe.views.empty() || recipe.pairs.empty())
        throw std::invalid_argument("Incomplete X-ray recipe");
    for (const auto& pair : recipe.pairs)
        if (pair.first < XrayDefect::Void || pair.first >= pair.second ||
            pair.second > XrayDefect::InsufficientSolder)
            throw std::invalid_argument("Invalid X-ray defect pair");

    XrayPlan plan;
    plan.unresolved = recipe.pairs;
    for (const auto& [angle, view] : recipe.views) {
        if (angle.tilt_mdeg < 0 || angle.tilt_mdeg >= 90000 || angle.azimuth_mdeg < 0 ||
            angle.azimuth_mdeg >= 360000 || !view.calibrated || !fraction(view.attenuation_permille) ||
            view.focal_spot_um <= 0 || view.source_object_mm <= 0 || view.object_detector_mm <= 0 ||
            view.pose_error_um < 0 || view.tilt_slope_ppm < 0 || view.lever_um < 0 ||
            view.resolution_um <= 0 || view.noise_counts < 0)
            throw std::invalid_argument("Invalid X-ray angle or calibration");
        auto& visible = plan.observable[angle];
        for (const auto& [pair, measurement] : view.measurements) {
            if (!recipe.pairs.contains(pair))
                throw std::invalid_argument("Unexpected X-ray defect pair");
            if (!distinguish(view, measurement)) continue;
            visible.insert(pair);
            plan.resolved.insert(pair);
            plan.unresolved.erase(pair);
        }
    }
    return plan;
}

using Pairs = std::set<XrayPair>;
using Angles = std::set<XrayAngle>;

// Branch on a missing pair. Every cover must contain a witness for it.
// Five defect classes give at most 1024 distinct residual sets.
class ViewCover {
    const std::map<XrayAngle, Pairs>& observable;
    std::map<Pairs, Angles> memo;

public:
    explicit ViewCover(const XrayPlan& plan) : observable(plan.observable) {}

    Angles solve(const Pairs& missing) {
        if (missing.empty()) return {};
        auto [entry, fresh] = memo.try_emplace(missing);
        auto& best = entry->second;
        if (!fresh) return best;
        for (const auto& [angle, seen] : observable) {
            if (!seen.contains(*missing.begin())) continue;
            auto rest = missing;
            for (const auto& pair : seen) rest.erase(pair);
            auto candidate = solve(rest);
            candidate.insert(angle);
            if (best.empty() || candidate.size() < best.size() ||
                (candidate.size() == best.size() && candidate < best))
                best = std::move(candidate);
            if (best.size() == 1) break;
        }
        return best;
    }
};

} // namespace

XrayPlan XrayViewPlanner::plan(const XrayRecipe& recipe) {
    auto result = observe(recipe);
    result.selected = ViewCover(result).solve(result.resolved);
    return result;
}

bool XrayViewPlanner::verify(const XrayRecipe& recipe, const XrayPlan& plan) {
    const auto full = observe(recipe);
    if (full.observable != plan.observable || full.resolved != plan.resolved ||
        full.unresolved != plan.unresolved) return false;
    Pairs covered;
    for (const auto& angle : plan.selected) {
        if (!full.observable.contains(angle)) return false;
        const auto& seen = full.observable.at(angle);
        covered.insert(seen.begin(), seen.end());
    }
    return covered == full.resolved;
}

} // namespace kr
