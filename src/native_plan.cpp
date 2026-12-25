// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "native_plan.hpp"
#include "board_shapes.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>

#include "kr/bypass_reserve.hpp"
#include "kr/diff_pair_inspector.hpp"
#include "kr/diff_pair_router.hpp"
#include "kr/diff_pair_tuner.hpp"
#include "kr/length_match.hpp"
#include "obstacles.hpp"

namespace kr {
namespace {

using Names = std::set<std::string>;

Vec2 flip(Vec2 p) { return {p.x, -p.y}; }

double um(double mm) {
    const double value = mm * 1000.0;
    if (!std::isfinite(value) || !valid_length_um(value))
        throw std::invalid_argument("The length in millimetres exceeds the board limit.");
    return value;
}

// The tracks and vias of the input board. No stage changes them, and the DSN already has them.
class InputCopper {
public:
    explicit InputCopper(const KiCadPcb& pcb) {
        for (const auto& s : pcb.segments) tracks_.insert(key(s));
        for (const auto& v : pcb.vias) vias_.insert(key(v));
        for (const auto& a : pcb.arcs) ++arcs_[a.net_name];
    }
    bool has(const KiCadSegment& s) const { return tracks_.count(key(s)) > 0; }
    bool has(const KiCadVia& v) const { return vias_.count(key(v)) > 0; }
    std::size_t arcs(const std::string& net) const {
        const auto it = arcs_.find(net);
        return it == arcs_.end() ? 0 : it->second;
    }
    // Give the net of an input track or via that the edits remove. Empty if there is none.
    std::string removed_by(const KiCadEditSet& edits, const KiCadPcb& pcb) const {
        const std::set<std::size_t> out(edits.remove_top_level_indices.begin(), edits.remove_top_level_indices.end());
        for (const auto& s : pcb.segments)
            if (out.count(s.top_level_index) && has(s)) return s.net_name;
        for (const auto& v : pcb.vias)
            if (out.count(v.top_level_index) && has(v)) return v.net_name;
        return {};
    }

private:
    using Track = std::tuple<std::string, std::string, double, double, double, double, double>;
    using Via = std::tuple<std::string, std::string, std::string, double, double, double, double>;
    static Track key(const KiCadSegment& s) {
        return {s.net_name, s.layer, s.start_um.x, s.start_um.y, s.end_um.x, s.end_um.y, s.width_um};
    }
    static Via key(const KiCadVia& v) {
        return {v.net_name, v.start_layer, v.end_layer, v.position_um.x, v.position_um.y, v.size_um, v.drill_um};
    }
    std::set<Track> tracks_;
    std::set<Via> vias_;
    std::map<std::string, std::size_t> arcs_;
};

// The part of the line a-b that is at most r from the line c-d, as distances from a. Empty if first > second.
std::pair<double, double> part_near(Vec2 a, Vec2 b, Vec2 c, Vec2 d, double r) {
    const double len = norm(b - a), other = norm(d - c);
    const Vec2 u = len > 0 ? (b - a) * (1 / len) : Vec2{1, 0};
    double from = 1e300, to = -1e300;
    // The area near c-d is two circles and a rectangle. It is convex, so the line crosses it one time.
    for (const Vec2 end : {c, d}) {
        const double along = dot(end - a, u), side = cross(u, end - a);
        if (std::abs(side) > r) continue;
        const double half = std::sqrt(r * r - side * side);
        from = std::min(from, along - half);
        to = std::max(to, along + half);
    }
    if (other > 0) {
        const Vec2 v = (d - c) * (1 / other);
        double lo = -1e300, hi = 1e300;
        auto limit = [&](double at, double step, double low, double high) {
            if (std::abs(step) < 1e-12) {
                if (at < low || at > high) hi = -1e300;
                return;
            }
            const double x = (low - at) / step, y = (high - at) / step;
            lo = std::max(lo, std::min(x, y));
            hi = std::min(hi, std::max(x, y));
        };
        limit(dot(a - c, v), dot(u, v), 0, other);
        limit(cross(v, a - c), cross(v, u), -r, r);
        if (lo <= hi) {
            from = std::min(from, lo);
            to = std::max(to, hi);
        }
    }
    return {std::max(from, 0.0), std::min(to, len)};
}

// True if the parts include each point from 0 to len.
bool cover(std::vector<std::pair<double, double>> parts, double len) {
    constexpr double kRounding = 1e-3;
    std::sort(parts.begin(), parts.end());
    double end = 0;
    for (const auto& [from, to] : parts) {
        if (from > end + kRounding) return false;
        end = std::max(end, to);
    }
    return !parts.empty() && end >= len - kRounding;
}

// Find copper that only one of the PCB and the DSN has, or that has a different size. Empty if they agree.
// The router sees only the copper of the DSN.
std::string copper_difference(const Board& board, const KiCadPcb& pcb, double clearance_margin_um) {
    // A different tool can use other chords for an arc. The clearance margin contains this error.
    // The DSN rounds positions, so 1 um is always permitted.
    const double tol = std::clamp(clearance_margin_um, 1.0, 10.0);
    constexpr double kSizeTol = 2.0;  // The DSN can round a size, and chords can include the error of the arc.
    struct Piece {
        Vec2 a, b;
        double width;
    };
    using Key = std::pair<std::string, int>;  // net and layer
    std::map<Key, std::vector<Piece>> dsn, native;
    const auto layers = pcb.copper_layer_names();
    auto dsn_net = [&](int net) { return net < 0 ? std::string{} : board.nets.at(net).name; };
    auto text = [](const std::string& net) { return net.empty() ? std::string(" without a net") : " of net " + net; };
    auto add_native = [&](const KiCadSegment& s) {
        const auto it = std::find(layers.begin(), layers.end(), s.layer);
        if (it != layers.end())
            native[{s.net_name, static_cast<int>(it - layers.begin())}].push_back({flip(s.start_um), flip(s.end_um), s.width_um});
    };
    for (const auto& s : pcb.segments) add_native(s);
    for (const auto& arc : pcb.arcs)
        for (const auto& s : arc.chords()) add_native(s);
    for (const auto& w : board.fixed_wires)
        for (std::size_t i = 1; i < w.pts.size(); ++i) dsn[{dsn_net(w.net), w.layer}].push_back({w.pts[i - 1], w.pts[i], w.width});
    auto compare = [&](const auto& from, const auto& in, const char* side) -> std::string {
        for (const auto& [key, pieces] : from) {
            const auto it = in.find(key);
            const std::string track = " track" + text(key.first) + " on " + layers.at(key.second);
            for (const auto& p : pieces) {
                // A track can have other division points, so find the parts that all pieces of the other file cover.
                // A wider piece also covers a narrow one. The second call finds a piece that is too wide.
                std::vector<std::pair<double, double>> place, size;
                for (std::size_t i = 0; it != in.end() && i < it->second.size(); ++i) {
                    const Piece& q = it->second[i];
                    const auto part = part_near(p.a, p.b, q.a, q.b, tol);
                    if (part.first > part.second) continue;
                    place.push_back(part);
                    if (q.width >= p.width - kSizeTol) size.push_back(part);
                }
                const double len = norm(p.b - p.a);
                if (!cover(place, len)) return std::string("Only the ") + side + " has a" + track;
                if (!cover(size, len)) return "The PCB and the DSN have different widths for a" + track;
            }
        }
        return {};
    };
    if (auto what = compare(native, dsn, "PCB"); !what.empty()) return what;
    if (auto what = compare(dsn, native, "DSN"); !what.empty()) return what;

    std::multimap<std::pair<std::string, long long>, const FixedVia*> vias;
    for (const auto& v : board.fixed_vias) vias.emplace(std::make_pair(dsn_net(v.net), std::llround(v.pos.x)), &v);
    auto same_size = [&](const FixedVia& f, const KiCadVia& v) {
        const auto& stack = board.vias.at(f.padstack);
        const auto d = make_kicad_via(board, f.net, f.padstack, f.pos, true, &pcb);
        // A DSN of a different tool can have no drill.
        return std::minmax(d.start_layer, d.end_layer) == std::minmax(v.start_layer, v.end_layer) &&
               std::abs(d.size_um - v.size_um) <= kSizeTol && (stack.drill <= 0 || std::abs(d.drill_um - v.drill_um) <= kSizeTol);
    };
    for (const auto& v : pcb.vias) {
        const Vec2 pos = flip(v.position_um);
        bool place = false, size = false;
        for (long long x = std::llround(pos.x) - 1; !size && x <= std::llround(pos.x) + 1; ++x) {
            const auto [first, last] = vias.equal_range({v.net_name, x});
            for (auto it = first; it != last; ++it) {
                if (norm(it->second->pos - pos) > 1.0) continue;
                place = true;
                if (!same_size(*it->second, v)) continue;
                size = true;
                vias.erase(it);
                break;
            }
        }
        if (!place) return "Only the PCB has a via" + text(v.net_name);
        if (!size) return "The PCB and the DSN have a different size, drill or layer span for a via" + text(v.net_name);
    }
    if (!vias.empty()) return "Only the DSN has a via" + text(vias.begin()->first.first);
    return {};
}

// Import only the nets that the native operation owns. Keep the route records
// and via padstacks of all other nets, including their original wire order.
void import_tracks(PlanStageContext& ctx, const KiCadPcb& pcb, const InputCopper& input, const Names& nets, bool import_vias) {
    const auto layers = pcb.copper_layer_names();
    ctx.result.nets.resize(ctx.board.nets.size());
    for (const auto& name : nets) {
        const int net = ctx.board.net_index(name);
        if (net < 0) throw std::invalid_argument("No DSN net for " + name);
        auto& dst = ctx.result.nets.at(net);
        dst.wires.clear();
        for (const auto* seg : pcb.segments_on_net(name)) {
            if (input.has(*seg)) continue;
            const auto it = std::find(layers.begin(), layers.end(), seg->layer);
            if (it == layers.end()) throw std::invalid_argument("Unknown layer " + seg->layer);
            dst.wires.push_back({static_cast<int>(it - layers.begin()), seg->width_um,
                                 {flip(seg->start_um), flip(seg->end_um)}});
        }
        if (pcb.arcs_on_net(name).size() != input.arcs(name))
            throw std::invalid_argument("The session cannot represent arcs on " + name);
        if (!import_vias) continue;
        dst.vias.clear();
        for (const auto* via : pcb.vias_on_net(name)) {
            if (input.has(*via)) continue;
            int index = -1;
            for (std::size_t i = 0; i < ctx.board.vias.size(); ++i) {
                const auto v = make_kicad_via(ctx.board, net, static_cast<int>(i), {}, true, &pcb);
                if (v.start_layer == via->start_layer && v.end_layer == via->end_layer &&
                    v.via_type == via->via_type && v.backdrill_start_layer == via->backdrill_start_layer &&
                    v.backdrill_end_layer == via->backdrill_end_layer && std::abs(v.size_um - via->size_um) < 0.001 &&
                    std::abs(v.drill_um - via->drill_um) < 0.001) {
                    index = static_cast<int>(i);
                    break;
                }
            }
            if (index < 0) throw std::invalid_argument("No matching DSN via padstack for " + name);
            dst.vias.push_back({index, flip(via->position_um)});
        }
    }
}

// Add routed copper of one net to the native board.
void add_tracks(KiCadEditSet& edits, const Board& board, const KiCadPcb& pcb, int net, const NetRoute& copper) {
    const auto layers = pcb.copper_layer_names();
    for (const auto& wire : copper.wires) {
        for (std::size_t j = 1; j < wire.pts.size(); ++j) {
            KiCadSegment s;
            s.start_um = flip(wire.pts[j - 1]);
            s.end_um = flip(wire.pts[j]);
            s.width_um = wire.width;
            s.layer = layers.at(wire.layer);
            s.net_name = board.nets.at(net).name;
            edits.add_segments.push_back(std::move(s));
        }
    }
    for (const auto& via : copper.vias) edits.add_vias.push_back(make_kicad_via(board, net, via.padstack, via.pos, true, &pcb));
}

// Replace only the nets that routing or pull-tight could change. Retain the
// native locks, properties and exact geometry of accepted pairs and meanders.
std::string export_tracks(const PlanStageContext& ctx, const KiCadPcb& pcb, const InputCopper& input, const Names& keep) {
    KiCadEditSet edits;
    for (const auto& s : pcb.segments)
        if (!keep.count(s.net_name) && !input.has(s)) edits.remove_top_level_indices.push_back(s.top_level_index);
    for (const auto& v : pcb.vias)
        if (!keep.count(v.net_name) && !input.has(v)) edits.remove_top_level_indices.push_back(v.top_level_index);
    for (std::size_t i = 0; i < ctx.result.nets.size(); ++i) {
        if (!keep.count(ctx.board.nets.at(i).name))
            add_tracks(edits, ctx.board, pcb, static_cast<int>(i), ctx.result.nets[i]);
    }
    return edits.empty() ? pcb.raw_text : pcb.write_with_edits(edits);
}

// Connect the pads that the coupled path does not reach. The routed copper does not move.
// Return the cause of each open pad. A time limit of 0 is no limit.
std::map<int, std::string> connect_other_pads(PlanStageContext& ctx, const Names& nets, KiCadPcb& pcb, PlanStageOutcome& out,
                                              double time_limit_s) {
    BypassCopper held;
    for (std::size_t i = 0; i < ctx.result.nets.size(); ++i) {
        const int net = static_cast<int>(i);
        for (const auto& w : ctx.result.nets[i].wires) held.wires.push_back({net, w.layer, w.width, w.pts, true});
        for (const auto& v : ctx.result.nets[i].vias) {
            FixedVia via;
            via.net = net;
            via.padstack = v.padstack;
            via.pos = v.pos;
            via.locked = true;
            held.vias.push_back(via);
        }
    }
    auto opt = detail::reserve_options(ctx.options, {nets.begin(), nets.end()});
    opt.incremental = 1;
    opt.explain_unrouted = true;
    opt.time_limit_s = time_limit_s;
    opt.time_limit_start.reset();
    opt.profile_clock = ctx.options.profile_clock;
    const auto extra = route_board(detail::board_with_held(ctx.board, held), opt);
    out.expansions += extra.expansions;
    out.stopped_early |= extra.stopped_early;
    if (out.time_limit_phase.empty() && !extra.time_limit_phase.empty())
        out.time_limit_phase = extra.time_limit_phase;
    std::map<int, std::string> causes;
    KiCadEditSet edits;
    for (const auto& name : nets) {
        const int net = ctx.board.net_index(name);
        const auto& add = extra.nets.at(net);
        for (const auto& open : add.explain) {
            auto& text = causes[net];
            text += (text.empty() ? "pad " : "; pad ") + open.pad + ": " + open.kind;
            for (const auto& blocker : open.blockers) text += " " + blocker.net;
        }
        auto& dst = ctx.result.nets.at(net);
        dst.wires.insert(dst.wires.end(), add.wires.begin(), add.wires.end());
        dst.vias.insert(dst.vias.end(), add.vias.begin(), add.vias.end());
        add_tracks(edits, ctx.board, pcb, net, add);
    }
    if (!edits.empty()) pcb = read_kicad_pcb(pcb.write_with_edits(edits));
    return causes;
}

std::map<std::string, DiffPairIntent> available_pairs(const KiCadPcb& pcb, std::vector<std::string>& warnings) {
    std::map<std::string, DiffPairIntent> pairs;
    for (const auto& pair : discover_diff_pairs_by_name(pcb)) pairs.emplace(pair.name, pair);
    for (const auto& pair : read_pair_intents_from_pcb(pcb, &warnings)) pairs[pair.name] = pair;
    return pairs;
}

DiffPairEndpoint path_pad(const KiCadPcb& pcb, const std::string& net, const std::string& name) {
    for (const auto* pad : pcb.pads_on_net(net)) {
        if (pad->footprint_ref + "-" + pad->pad_number != name) continue;
        DiffPairEndpoint out;
        out.footprint_ref = pad->footprint_ref;
        out.pad_number = pad->pad_number;
        return out;
    }
    throw std::invalid_argument("Net " + net + " has no pad " + name);
}

}  // namespace

std::vector<DiffPairIntent> native_pair_requests(const DiffPairsStageParams& p, const Board& board,
                                                const KiCadPcb& pcb, const Names& keep,
                                                const std::vector<std::string>& skipped) {
    std::vector<std::string> warnings;
    const auto available = available_pairs(pcb, warnings);
    if (!warnings.empty()) throw std::invalid_argument(warnings.front());

    Names legs;
    std::vector<DiffPairIntent> pairs;
    auto select = [&](DiffPairIntent pair, const DiffPairRuleSpec& spec) {
        for (const auto& name : {pair.net_p, pair.net_n}) {
            if (board.net_index(name) < 0 || keep.count(name) || !legs.insert(name).second)
                throw std::invalid_argument("Missing, protected or repeated pair net " + name);
        }
        if (spec.trunk_width_um) pair.trunk_limits.trunk_width_um = *spec.trunk_width_um;
        else if (spec.width_um > 0) pair.preferred_width_um = spec.width_um;
        if (spec.trunk_gap_um) pair.trunk_limits.trunk_gap_um = *spec.trunk_gap_um;
        else if (spec.gap_um > 0) pair.preferred_gap_um = spec.gap_um;
        if (spec.breakout_width_um) pair.trunk_limits.breakout_width_um = *spec.breakout_width_um;
        if (const auto mb = spec.max_breakout_mm ? spec.max_breakout_mm : p.max_breakout_mm)
            pair.trunk_limits.max_breakout_um = um(*mb);
        if (const auto ml = spec.max_leg_length_mm ? spec.max_leg_length_mm : p.max_leg_length_mm)
            pair.trunk_limits.max_leg_length_um = um(*ml);
        if (const auto& nl = spec.narrow_leg_layers ? spec.narrow_leg_layers : p.narrow_leg_layers) {
            pair.trunk_limits.narrow_leg_layers_specified = true;
            pair.trunk_limits.narrow_leg_layers = *nl;
        }
        if (const auto ms = spec.max_narrow_share ? spec.max_narrow_share : p.max_narrow_share)
            pair.trunk_limits.max_narrow_share = *ms;
        for (std::size_t j = 0; j < spec.path.size(); ++j) {
            const auto pos = path_pad(pcb, pair.net_p, spec.path[j][0]);
            const auto neg = path_pad(pcb, pair.net_n, spec.path[j][1]);
            if (j == 0) {
                pair.source_p = pos;
                pair.source_n = neg;
            } else if (j + 1 == spec.path.size()) {
                pair.load_p = pos;
                pair.load_n = neg;
            } else {
                pair.between.emplace_back(pos, neg);
            }
        }
        const auto mm = spec.skew_budget_mm ? spec.skew_budget_mm : p.skew_budget_mm;
        const auto ps = spec.skew_budget_ps ? spec.skew_budget_ps : p.skew_budget_ps;
        const auto uc = spec.uncoupled_length_limit_mm ? spec.uncoupled_length_limit_mm : p.uncoupled_length_limit_mm;
        auto tighten = [](std::optional<double>& limit, double v) {
            limit = limit ? std::min(*limit, v) : v;
        };
        if (mm) tighten(pair.budgets.skew_limit_um, um(*mm));
        if (ps) tighten(pair.budgets.skew_limit_ps, *ps);
        if (uc) tighten(pair.budgets.uncoupled_length_limit_um, um(*uc));
        pairs.push_back(std::move(pair));
    };
    auto is_skipped = [&](const DiffPairIntent& pair) {
        return std::any_of(skipped.begin(), skipped.end(),
                           [&](const std::string& net) { return net == pair.net_p || net == pair.net_n; });
    };
    if (p.pair_rules.empty()) {
        for (const auto& [name, pair] : available)
            if (!is_skipped(pair)) select(pair, {});
    } else {
        for (const auto& spec : p.pair_rules) {
            const auto it = available.find(spec.name);
            if (it == available.end()) throw std::invalid_argument("Unknown differential pair " + spec.name);
            if (is_skipped(it->second)) throw std::invalid_argument("The job skips a net of pair " + spec.name);
            select(it->second, spec);
        }
    }
    if (pairs.empty()) throw std::invalid_argument("The board has no differential pairs.");
    return pairs;
}

namespace {

// Give each pair only the copper layers that the job permits for its nets.
void limit_pair_layers(std::vector<DiffPairIntent>& pairs, const PlanStageContext& ctx, const KiCadPcb& pcb) {
    const auto policy = detail::PolicyContext::build(ctx.board, ctx.options);
    if (!policy.net_layers_active) return;
    const auto layers = pcb.copper_layer_names();
    for (auto& pair : pairs) {
        const auto mask = policy.net_allowed_layers.at(ctx.board.net_index(pair.net_p)) &
                          policy.net_allowed_layers.at(ctx.board.net_index(pair.net_n));
        const auto own = std::exchange(pair.allowed_layers, {});
        for (std::size_t i = 0; i < layers.size(); ++i)
            if ((mask >> i & 1) && (own.empty() || std::find(own.begin(), own.end(), layers[i]) != own.end()))
                pair.allowed_layers.push_back(layers[i]);
        if (pair.allowed_layers.empty()) throw std::invalid_argument("The job permits no copper layer for pair " + pair.name);
    }
}

// Keep each pair that passes its own check. A pair that fails does not remove a good pair.
void route_pairs(const DiffPairsStageParams& p, PlanStageContext& ctx, const NativePlanInputs& inputs,
                 KiCadPcb& pcb, Names& keep, PlanStageOutcome& out) {
    const auto start = ctx.options.time_limit_start ? *ctx.options.time_limit_start
                                                    : detail::router_clock_now(ctx.options);
    const InputCopper input(inputs.pcb);
    auto pairs = native_pair_requests(p, ctx.board, pcb, keep, ctx.options.skip_nets);
    limit_pair_layers(pairs, ctx, pcb);
    // The order of the names decides which pair stays, so that the order of the request has no effect.
    std::sort(pairs.begin(), pairs.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
    // Input copper can already connect a pair. Put such pairs last, and do not route them.
    std::set<int> open_nets;
    {
        const auto groups = detail::joined_pad_groups(ctx.board, ctx.result);
        std::map<int, int> joined;
        for (std::size_t k = 0; k < groups.size(); ++k)
            if (groups[k] >= 0 && joined.emplace(ctx.board.pads[k].net, groups[k]).first->second != groups[k])
                open_nets.insert(ctx.board.pads[k].net);
    }
    const auto connected = std::stable_partition(pairs.begin(), pairs.end(), [&](const DiffPairIntent& pair) {
        return open_nets.count(ctx.board.net_index(pair.net_p)) || open_nets.count(ctx.board.net_index(pair.net_n));
    });
    DiffPairRouteOptions opt;
    opt.routing_board = &ctx.board;
    opt.routing_options = &ctx.options;
    opt.strategy = p.mode == DiffPairStageMode::Joint ? DiffPairStrategy::Joint : DiffPairStrategy::LeadAndFollow;
    opt.static_margin_um = std::max(opt.static_margin_um, ctx.options.clearance_margin_um);
    auto routed = route_diff_pairs(pcb, {pairs.begin(), connected}, inputs.rules, opt);
    out.expansions = routed.total_expansions;

    std::map<int, std::size_t> owner;  // net to pair
    for (std::size_t i = 0; i < pairs.size(); ++i) {
        const bool ok = i >= routed.pairs.size() || routed.pairs[i].routed;
        out.pairs.push_back({pairs[i].name, pairs[i].net_p, pairs[i].net_n, ok, {}});
        if (!ok)
            out.pairs[i].reason = routed.pairs[i].refusal_reasons.empty() ? "The pair router found no route."
                                                                         : routed.pairs[i].refusal_reasons.front();
        for (const auto& name : {pairs[i].net_p, pairs[i].net_n}) owner[ctx.board.net_index(name)] = i;
    }
    bool rejected = true;
    auto reject = [&](std::size_t i, std::string why) {
        if (!out.pairs[i].ok) return;
        out.pairs[i].ok = false;
        out.pairs[i].reason = std::move(why);
        rejected = true;
    };
    auto sort_pairs = [&] {
        std::sort(out.pairs.begin(), out.pairs.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
    };
    auto failures = [&] {
        std::string text;
        for (const auto& pair : out.pairs)
            if (!pair.ok) text += (text.empty() ? "" : "; ") + pair.name + ": " + pair.reason;
        return text;
    };

    const RouteResult before = ctx.result;
    std::vector<Violation> old;
    compute_stage_metrics(ctx.board, before, ctx.options, &old);
    KiCadPcb candidate;
    std::vector<bool> tuned(pairs.size());
    // Remove the pairs that fail and do the check again, because a removed pair can change the tuning of a different pair.
    while (rejected) {
        if (std::none_of(out.pairs.begin(), out.pairs.end(), [](const StagePair& pair) { return pair.ok; })) {
            sort_pairs();
            throw std::invalid_argument(failures());
        }
        rejected = false;
        ctx.result = before;
        candidate = read_kicad_pcb(routed.routed_pcb_text);
        for (std::size_t i = 0; i < pairs.size(); ++i) {
            const auto& pair = pairs[i];
            if (!out.pairs[i].ok || (!pair.budgets.skew_limit_um && !pair.budgets.skew_limit_ps)) continue;
            DiffPairTuneOptions tune;
            tune.skew_limit_um = pair.budgets.skew_limit_um;
            tune.skew_limit_ps = pair.budgets.skew_limit_ps;
            tune.static_margin_um = opt.static_margin_um;
            const auto result = tune_diff_pair_skew(candidate, pair, &inputs.rules, tune);
            const auto changed = input.removed_by(result.edits, candidate);
            if (!result.ok)
                reject(i, result.refusal_reasons.empty() ? "Cannot meet the skew budget." : result.refusal_reasons.front());
            else if (tune.skew_limit_ps && !result.final_inspect.end_to_end_abs_delay_skew_ps)
                reject(i, "Cannot verify the delay budget.");
            else if (!changed.empty())
                reject(i, "The skew tuner cannot change the input tracks of " + changed);
            else if (result.modified)
                candidate = read_kicad_pcb(result.tuned_pcb_text);
            tuned[i] = result.modified;
        }
        // Check trunk/breakout/leg limits on pre-connected or post-tuned pairs and collect width-layer summaries.
        for (std::size_t i = 0; i < pairs.size(); ++i) {
            out.pairs[i].length_by_width_layer.clear();
            if (!out.pairs[i].ok) continue;
            const auto& pair = pairs[i];
            const bool need_limit_check =
                (i >= routed.pairs.size() || tuned[i]) &&
                (pair.trunk_limits.active() || pair.budgets.uncoupled_length_limit_um);
            const auto irep = inspect_diff_pair(candidate, pair, &inputs.rules);
            if (need_limit_check) {
                if (pair.trunk_limits.active() && irep.check_trunk_and_breakout.status == CheckStatus::Fail) {
                    reject(i, irep.check_trunk_and_breakout.summary);
                    continue;
                }
                if (pair.budgets.uncoupled_length_limit_um && irep.check_uncoupled_length.status == CheckStatus::Fail) {
                    reject(i, irep.check_uncoupled_length.summary);
                    continue;
                }
            }
            const auto& breakdown = !irep.length_by_width_layer.empty()
                                        ? irep.length_by_width_layer
                                        : (i < routed.pairs.size() ? routed.pairs[i].metrics.length_by_width_layer
                                                                   : std::vector<PairWidthLayerLength>{});
            for (const auto& wl : breakdown) {
                out.pairs[i].length_by_width_layer.push_back(
                    {wl.layer, wl.width_um, wl.leg_p_length_um / 1000.0, wl.leg_n_length_um / 1000.0,
                     wl.total_length_um / 1000.0, wl.narrow});
            }
        }
        for (std::size_t i = 0; i < pairs.size(); ++i) {
            if (!out.pairs[i].ok) continue;
            try {
                import_tracks(ctx, candidate, input, {pairs[i].net_p, pairs[i].net_n}, true);
            } catch (const std::invalid_argument& e) {
                reject(i, e.what());
            }
        }
        // Give the first open pad of each routed pair net.
        auto open_pads = [&] {
            const auto groups = detail::joined_pad_groups(ctx.board, ctx.result);
            std::map<int, int> joined;  // net to its first group
            std::map<int, std::size_t> open;
            for (std::size_t k = 0; k < groups.size(); ++k) {
                const int net = ctx.board.pads[k].net;
                const auto it = owner.find(net);
                if (groups[k] >= 0 && it != owner.end() && out.pairs[it->second].ok &&
                    joined.emplace(net, groups[k]).first->second != groups[k])
                    open.emplace(net, k);
            }
            return open;
        };
        auto open = open_pads();
        std::map<int, std::string> causes;
        if (!open.empty()) {
            Names nets;
            for (const auto& [net, pad] : open) nets.insert(ctx.board.nets[net].name);
            // The pair search has a fixed budget. The limit of the job includes its time.
            const double limit = ctx.options.time_limit_s;
            const double left =
                limit - std::chrono::duration<double>(detail::router_clock_now(ctx.options) - start).count();
            if (limit > 0 && left <= 0) {
                out.stopped_early = true;
                if (out.time_limit_phase.empty()) out.time_limit_phase = "diff_pairs";
                for (const auto& [net, pad] : open) causes[net] = "the time limit of the job stopped the search";
            } else {
                causes = connect_other_pads(ctx, nets, candidate, out, limit > 0 ? left : 0);
                open = open_pads();
            }
        }
        for (const auto& [net, pad] : open)
            reject(owner.at(net), "Incomplete native connection on " + ctx.board.nets[net].name + ": " +
                                      (causes[net].empty() ? "pad " + ctx.board.pads[pad].ref + "-" + ctx.board.pads[pad].pin + " is open"
                                                           : causes[net]));
        std::vector<Violation> now;
        compute_stage_metrics(ctx.board, ctx.result, ctx.options, &now);
        if (detail::count_new_violations(old, now) > 0) {
            // Add one pair at a time, so that each violation belongs to the pair that adds it.
            const RouteResult all = ctx.result;
            ctx.result = before;
            ctx.result.nets.resize(all.nets.size());
            for (std::size_t i = 0; i < pairs.size(); ++i) {
                if (!out.pairs[i].ok) continue;
                const RouteResult kept = ctx.result;
                for (const auto& name : {pairs[i].net_p, pairs[i].net_n}) {
                    const int net = ctx.board.net_index(name);
                    ctx.result.nets[net] = all.nets[net];
                }
                compute_stage_metrics(ctx.board, ctx.result, ctx.options, &now);
                const auto added = detail::new_violations(old, now);
                if (added.empty()) continue;
                for (auto& v : detail::describe_violations(ctx.board, ctx.result, added))
                    out.violations.push_back(std::move(v));
                reject(i, added.front().what);
                ctx.result = kept;
            }
        }
        if (!rejected) break;
        for (std::size_t i = 0; i < pairs.size(); ++i)
            if (!out.pairs[i].ok) atomic_rip_up_pair_by_net(routed, pcb, pairs[i].net_p);
    }

    pcb = std::move(candidate);
    out.note = std::string(diff_pair_strategy_name(opt.strategy)) + ", pairs=" +
               std::to_string(routed.pairs_routed) + "/" + std::to_string(routed.pairs_requested);
    for (std::size_t i = 0; i < pairs.size(); ++i) {
        if (!out.pairs[i].ok) continue;
        if (pairs[i].budgets.skew_limit_um || pairs[i].budgets.skew_limit_ps)
            out.note += ", " + pairs[i].name + (tuned[i] ? " tuned" : " within budget");
        keep.insert({pairs[i].net_p, pairs[i].net_n});
    }
    if (connected != pairs.end()) out.note += ", connected before=" + std::to_string(pairs.end() - connected);
    ctx.has_routed = true;
    sort_pairs();
    out.error = failures();
    out.partial = !out.error.empty();
    out.ok = !out.partial;
}

void match_lengths(const LengthMatchStageParams& p, PlanStageContext& ctx, const NativePlanInputs& inputs,
                   KiCadPcb& pcb, Names& keep, PlanStageOutcome& out) {
    LengthMatchOptions opt;
    opt.mode = p.time_matching ? LengthMatchMode::Time : LengthMatchMode::Length;
    opt.kicad_pro_json = inputs.project;
    opt.static_margin_um = std::max(opt.static_margin_um, ctx.options.clearance_margin_um);
    if (p.tolerance_mm) opt.default_tolerance_um = um(*p.tolerance_mm);
    if (p.tolerance_ps) opt.default_tolerance_ps = *p.tolerance_ps;
    for (const auto& spec : p.groups) {
        LengthMatchGroupSpec g;
        g.name = spec.name;
        g.net_patterns = spec.net_patterns;
        if (spec.target_mm) g.target_length_um = um(*spec.target_mm);
        if (spec.tolerance_mm) g.tolerance_um = um(*spec.tolerance_mm);
        g.target_delay_ps = spec.target_ps;
        g.tolerance_ps = spec.tolerance_ps;
        opt.groups.push_back(std::move(g));
    }
    const auto result = match_board_lengths(pcb, &inputs.rules, opt);
    if (result.groups.empty()) throw std::invalid_argument("No length groups on this board.");
    for (const auto& group : result.groups) {
        out.note += group.name + " meanders=" + std::to_string(group.total_meanders) + " ";
        if (group.members.empty()) throw std::invalid_argument("No members in group " + group.name);
        for (const auto& m : group.members) {
            if (m.status == "unrouted" || m.status == "shortfall")
                throw std::invalid_argument(group.name + ": " + m.name + " " + m.status);
            const bool outside = p.time_matching
                ? std::abs(m.achieved_delay_ps - group.target_delay_ps) > group.tolerance_ps + 1e-6
                : std::abs(m.achieved_length_um - group.target_length_um) > group.tolerance_um + 1e-3;
            if (outside) throw std::invalid_argument(group.name + ": " + m.name + " outside tolerance");
        }
    }
    if (!result.ok || !result.all_matched)
        throw std::invalid_argument("The board does not meet the requested tolerance.");
    Names changed;
    for (const auto& s : result.edits.add_segments) {
        if (keep.count(s.net_name)) throw std::invalid_argument("Cannot tune protected net " + s.net_name);
        changed.insert(s.net_name);
    }
    if (result.modified) {
        const InputCopper input(inputs.pcb);
        if (const auto net = input.removed_by(result.edits, pcb); !net.empty())
            throw std::invalid_argument("The length matcher cannot change the input tracks of " + net);
        pcb = read_kicad_pcb(result.tuned_pcb_text);
        import_tracks(ctx, pcb, input, changed, false);
    }
    keep.insert(result.protected_nets.begin(), result.protected_nets.end());
    keep.insert(changed.begin(), changed.end());
}

}  // namespace

bool needs_native_board(const RoutingPlan& plan) {
    return std::any_of(plan.stages.begin(), plan.stages.end(), [](const PlanStage& s) {
        if (!s.enabled) return false;
        const auto* cleanup = std::get_if<CleanupHygieneStageParams>(&s.params);
        return s.kind == PlanStageKind::DiffPairs || s.kind == PlanStageKind::LengthMatch ||
               (cleanup && cleanup->teardrops);
    });
}

void match_rule_areas(Board& board, const KiCadPcb& pcb) {
    const auto layers = pcb.copper_layer_names();
    if (layers.size() != board.layers.size()) return;
    for (std::size_t i = 0; i < layers.size(); ++i) {
        const auto* layer = pcb.find_layer(layers[i]);
        if (board.layers[i].name != layers[i] && (!layer || layer->user_name != board.layers[i].name)) return;
    }
    // Match in KiCad's integer nanometres. Do not snap a rounded DSN export to
    // a nearby native outline. Keep the vertex order and every window.
    using Ring = std::vector<std::pair<double, double>>;
    using Rings = std::vector<Ring>;
    auto rings = [](const Shape& shape, double y_sign) {
        Rings out;
        auto append = [&](const Shape& polygon) {
            if (polygon.kind != Shape::Kind::Polygon || polygon.pts.size() < 3) return false;
            auto& ring = out.emplace_back();
            for (const Vec2 p : polygon.pts) {
                const double x = p.x * 1000, y = p.y * y_sign * 1000;
                if (std::abs(x - std::round(x)) > 1e-6 || std::abs(y - std::round(y)) > 1e-6) return false;
                ring.emplace_back(std::round(x), std::round(y));
            }
            return true;
        };
        if (!append(shape)) return Rings{};
        for (const auto& hole : shape.holes)
            if (!append(hole) || !hole.holes.empty()) return Rings{};
        return out;
    };
    struct Match {
        Keepout* copy = nullptr;
        Keepout::Kind kind = Keepout::Kind::All;
        int copies = 0, areas = 0;
    };
    std::map<std::pair<int, Rings>, Match> matches;
    for (auto& ko : board.keepouts) {
        if (ko.layer < 0 || ko.shape.kind != Shape::Kind::Polygon) continue;
        auto key = rings(ko.shape, 1);
        if (key.empty()) continue;
        auto& m = matches[{ko.layer, std::move(key)}];
        ++m.copies;
        if (ko.source == Keepout::Source::DsnPolygon) m.copy = &ko;
    }
    for (const auto& z : pcb.zones) {
        if (!z.is_keepout) continue;
        const auto& node = pcb.root.items.at(z.top_level_index);
        const auto* flags = node.find("keepout");
        if (!flags) continue;
        const auto* tr = flags->find("tracks");
        const auto* vi = flags->find("vias");
        if (!tr || !vi) continue;
        const bool tracks = tr->atom_at(1) == "not_allowed", vias = vi->atom_at(1) == "not_allowed";
        if ((!tracks && tr->atom_at(1) != "allowed") || (!vias && vi->atom_at(1) != "allowed")) continue;
        if (!tracks && !vias) continue;
        const auto key = rings(z.area(), -1);
        for (const auto& layer : z.layers) {
            const auto idx = std::find(layers.begin(), layers.end(), layer);
            if (idx == layers.end()) continue;
            auto it = matches.find({static_cast<int>(idx - layers.begin()), key});
            if (it == matches.end()) continue;
            auto& m = it->second;
            ++m.areas;
            m.kind = tracks && vias ? Keepout::Kind::All : tracks ? Keepout::Kind::Wire : Keepout::Kind::Via;
        }
    }
    // A duplicate or conflicting restriction is ambiguous. Keep the DSN distance.
    for (const auto& [key, m] : matches)
        if (m.copies == 1 && m.areas == 1 && m.copy && m.copy->kind == m.kind)
            m.copy->source = Keepout::Source::RuleArea;
}

namespace {
// Two points agree if their distance is at most 1 um, because the DSN rounds positions.
bool same_place(Vec2 a, Vec2 b) { return norm(a - b) <= 1.0; }

// Finds the lines near a point. A line is in the cell of its first point.
class LineIndex {
public:
    void add(int net, int layer, Vec2 at, std::size_t line) { cells_[{net, layer, cell(at.x), cell(at.y)}].push_back(line); }
    template <class Visit>
    void near(int net, int layer, Vec2 at, Visit visit) const {
        for (std::int64_t dx = -1; dx <= 1; ++dx)
            for (std::int64_t dy = -1; dy <= 1; ++dy)
                if (const auto it = cells_.find({net, layer, cell(at.x) + dx, cell(at.y) + dy}); it != cells_.end())
                    for (const auto line : it->second) visit(line);
    }

private:
    struct Key {
        int net, layer;
        std::int64_t x, y;
        bool operator==(const Key&) const = default;
    };
    struct Hash {
        std::size_t operator()(const Key& k) const {
            std::uint64_t h = 0;
            for (const auto v : {std::int64_t{k.net}, std::int64_t{k.layer}, k.x, k.y}) {
                h = (h ^ static_cast<std::uint64_t>(v)) * 0x9E3779B97F4A7C15ULL;
                h ^= h >> 32;
            }
            return static_cast<std::size_t>(h);
        }
    };
    // A cell is larger than the distance in same_place(), so the point is in this cell or in the one next to it.
    static std::int64_t cell(double um) { return static_cast<std::int64_t>(std::floor(std::max(-1e15, std::min(1e15, um)) / 2.0)); }
    std::unordered_map<Key, std::vector<std::size_t>, Hash> cells_;
};
}  // namespace

std::vector<std::string> restore_track_arcs(Board& board, const KiCadPcb& pcb) {
    std::vector<std::string> notes;
    if (pcb.arcs.empty()) return notes;
    std::unordered_map<std::string_view, int> net_ids, layer_ids;
    for (std::size_t i = 0; i < board.nets.size(); ++i) net_ids.emplace(board.nets[i].name, static_cast<int>(i));
    const auto layers = pcb.copper_layer_names();
    for (std::size_t i = 0; i < layers.size(); ++i) layer_ids.emplace(layers[i], static_cast<int>(i));
    const auto id = [](const auto& ids, const std::string& name) {
        const auto it = ids.find(name);
        return it == ids.end() ? -1 : it->second;
    };

    // Each point of the wires, with the next point of its wire. Chords of an arc go between two points,
    // so a later arc also finds them. A chord keeps the number of the initial line.
    struct Point {
        Vec2 at;
        std::size_t wire, line;
        std::size_t next = 0;  // 0 at the end of the wire
    };
    std::vector<Point> points;
    std::vector<std::size_t> first(board.fixed_wires.size());
    LineIndex wires, segments;
    for (std::size_t w = 0; w < board.fixed_wires.size(); ++w) {
        const auto& wire = board.fixed_wires[w];
        first[w] = points.size();
        for (std::size_t i = 0; i < wire.pts.size(); ++i) {
            const bool last = i + 1 == wire.pts.size();
            if (!last) wires.add(wire.net, wire.layer, wire.pts[i], points.size());
            points.push_back({wire.pts[i], w, i, last ? 0 : points.size() + 1});
        }
    }
    for (std::size_t s = 0; s < pcb.segments.size(); ++s) {
        const auto& track = pcb.segments[s];
        segments.add(id(net_ids, track.net_name), id(layer_ids, track.layer), flip(track.start_um), s);
    }
    std::vector<bool> changed(board.fixed_wires.size());

    for (const auto& arc : pcb.arcs) {
        const int net = id(net_ids, arc.net_name), layer = id(layer_ids, arc.layer);
        std::vector<Vec2> inside;
        for (const auto& chord : arc.chords()) inside.push_back(flip(chord.end_um));
        if (std::any_of(inside.begin(), inside.end(), [](Vec2 p) { return !valid_length_um(std::abs(p.x)) || !valid_length_um(std::abs(p.y)); })) {
            notes.push_back("The arc of net " + arc.net_name + " on " + arc.layer +
                            " exceeds the board limit. HyperRoute uses the straight line of the DSN. Correct the middle point of the arc");
            continue;
        }
        if (net < 0 || layer < 0) continue;
        inside.pop_back();  // The line already has both ends.
        const Vec2 start = flip(arc.start_um), end = flip(arc.end_um);
        // Two tracks can have the same ends but different widths. Match the DSN width
        // to the arc before counting or replacing lines, allowing for six significant digits.
        const auto same_width = [&](double width) { return std::abs(width - arc.width_um) <= arc.width_um * 5e-6; };

        // The initial order of the wires and of their points gives the line that changes.
        const auto before = [&](std::size_t a, std::size_t b) {
            if (points[a].wire != points[b].wire) return points[a].wire < points[b].wire;
            if (points[a].line != points[b].line) return points[a].line < points[b].line;
            while (a != b && points[a].next != 0 && points[a].line == points[b].line) a = points[a].next;
            return a == b;
        };
        std::ptrdiff_t lines = 0;
        std::size_t from = 0;
        bool found = false, reversed = false;
        const auto visit = [&](std::size_t p, bool backward) {
            if (!same_width(board.fixed_wires[points[p].wire].width)) return;
            const Vec2 a = points[p].at, b = points[points[p].next].at;
            const bool forward = same_place(a, start) && same_place(b, end);
            if (backward ? forward || !(same_place(a, end) && same_place(b, start)) : !forward) return;
            ++lines;
            if (!found || before(p, from)) {
                from = p;
                reversed = backward;
                found = true;
            }
        };
        wires.near(net, layer, start, [&](std::size_t p) { visit(p, false); });
        wires.near(net, layer, end, [&](std::size_t p) { visit(p, true); });
        if (!found) continue;

        // The DSN can already have the chords. A straight track with the ends of the arc then stays.
        const auto count = [&](std::size_t s, bool backward) {
            const auto& track = pcb.segments[s];
            const Vec2 a = flip(track.start_um), b = flip(track.end_um);
            const bool forward = same_place(a, start) && same_place(b, end);
            if (same_width(track.width_um) && (backward ? !forward && same_place(a, end) && same_place(b, start) : forward)) --lines;
        };
        segments.near(net, layer, start, [&](std::size_t s) { count(s, false); });
        segments.near(net, layer, end, [&](std::size_t s) { count(s, true); });
        if (lines <= 0) continue;

        if (reversed) std::reverse(inside.begin(), inside.end());
        const auto next = points[from].next, wire = points[from].wire, line = points[from].line;
        for (const auto& p : inside) {
            wires.add(net, layer, p, points.size());
            points[from].next = points.size();
            from = points.size();
            points.push_back({p, wire, line, next});
        }
        changed[wire] = true;
    }
    for (std::size_t w = 0; w < changed.size(); ++w) {
        if (!changed[w]) continue;
        auto& pts = board.fixed_wires[w].pts;
        pts.clear();
        for (auto p = first[w];; p = points[p].next) {
            pts.push_back(points[p].at);
            if (points[p].next == 0) break;
        }
    }
    return notes;
}

std::set<std::pair<std::string, std::string>> pours_with_rule_areas(const KiCadPcb& pcb) {
    struct Area {
        std::vector<std::string> layers;
        Shape shape;
    };
    std::vector<Area> areas;
    auto add = [&](const KiCadSExpr& zone) {
        const auto* rules = zone.find("keepout");
        const auto* fill = rules ? rules->find("copperpour") : nullptr;
        if (!fill || fill->size() < 2 || fill->atom_at(1) != "not_allowed") return;
        auto rings = read_zone_rings(zone);
        if (rings.outline_um.size() < 3) return;
        Area area{{}, Shape::polygon(std::move(rings.outline_um), std::move(rings.cutouts_um))};
        for (const auto* key : {"layer", "layers"})
            if (const auto* list = zone.find(key))
                for (std::size_t i = 1; i < list->size(); ++i) area.layers.push_back(list->atom_at(i));
        areas.push_back(std::move(area));
    };
    for (const auto* zone : pcb.root.find_all("zone")) add(*zone);
    for (const auto* part : pcb.root.find_all("footprint"))
        for (const auto* zone : part->find_all("zone")) add(*zone);

    auto on_layer = [](const std::vector<std::string>& names, const std::string& layer) {
        return std::any_of(names.begin(), names.end(), [&](const std::string& name) {
            return name == layer || name == "*.Cu" || (name == "F&B.Cu" && (layer == "F.Cu" || layer == "B.Cu"));
        });
    };
    std::set<std::pair<std::string, std::string>> out;
    for (const auto& zone : pcb.zones) {
        if (zone.is_keepout || zone.net_name.empty() || zone.outline_um.size() < 3) continue;
        for (const auto& layer : pcb.copper_layer_names())
            if (on_layer(zone.layers, layer) && std::any_of(areas.begin(), areas.end(), [&](const Area& area) {
                    return on_layer(area.layers, layer) && dist_shape_shape(area.shape, zone.area()) <= 0;
                }))
                out.emplace(zone.net_name, layer);
    }
    return out;
}

void validate_native_plan(const Board& board, const RoutingPlan& plan, const NativePlanInputs& inputs,
                          double clearance_margin_um, std::vector<PlanValidationError>& errors) {
    const auto& pcb = inputs.pcb;
    auto reject = [&](std::string path, std::string why) { errors.push_back({std::move(path), std::move(why)}); };
    const auto layers = pcb.copper_layer_names();
    if (layers.size() != board.layers.size()) {
        reject("stages", "The PCB and DSN copper layer counts differ.");
    } else {
        for (std::size_t i = 0; i < layers.size(); ++i) {
            const auto* layer = pcb.find_layer(layers[i]);
            if (board.layers[i].name != layers[i] && (!layer || layer->user_name != board.layers[i].name))
                reject("stages", "The PCB and DSN layer names or order differ at " + layers[i]);
        }
        bool arcs_ok = true;
        for (const auto& arc : pcb.arcs) {
            const auto chords = arc.chords();
            if (std::any_of(chords.begin(), chords.end(), [](const KiCadSegment& s) {
                    return !valid_length_um(std::abs(s.end_um.x)) || !valid_length_um(std::abs(s.end_um.y));
                })) {
                reject("stages", "The arc of net " + arc.net_name + " on " + arc.layer + " exceeds the board limit. Correct its middle point");
                arcs_ok = false;
            }
        }
        // The board has no chords for such an arc, so a comparison of the copper gives no more information.
        if (const auto what = arcs_ok ? copper_difference(board, pcb, clearance_margin_um) : std::string{}; !what.empty())
            reject("stages", what + ". The PCB and the DSN must have the same tracks and vias.");
    }
    // DSN export rounds positions. Match each connected pad once, in the same frame.
    std::multimap<std::pair<std::string, std::string>, const KiCadPad*> pads;
    for (const auto& fp : pcb.footprints)
        for (const auto& pad : fp.pads)
            if (!pad.net_name.empty()) pads.emplace(std::make_pair(fp.reference, pad.net_name), &pad);
    for (const auto& pad : board.pads) {
        if (pad.net < 0) continue;
        const auto& net = board.nets.at(pad.net).name;
        auto [first, last] = pads.equal_range({pad.ref, net});
        const auto match = std::find_if(first, last, [&](const auto& v) {
            const auto& number = v.second->pad_number;
            const auto suffix = pad.pin.find_last_of('@');
            const bool alias = suffix != std::string::npos && suffix + 1 < pad.pin.size() &&
                               pad.pin.substr(0, suffix) == number &&
                               pad.pin.find_first_not_of("0123456789", suffix + 1) == std::string::npos;
            return (pad.pin == number || alias) && norm(flip(v.second->position_um) - pad.pos) <= 1.0;
        });
        if (match == last) {
            reject("stages", "No matching PCB pad for " + pad.ref + "-" + pad.pin + " on " + net);
            break;
        }
        pads.erase(match);
    }
    if (!pads.empty()) reject("stages", "The PCB has connected pads that the DSN does not have.");

    bool protected_route = false;
    bool copper = false;
    bool matched = false;
    bool drops = false;
    for (std::size_t i = 0; i < plan.stages.size(); ++i) {
        const auto& s = plan.stages[i];
        if (!s.enabled || s.kind == PlanStageKind::Verify) continue;
        const std::string path = "stages[" + std::to_string(i) + "]";
        if (drops) reject(path, "Only verification can follow teardrops.");
        if (s.kind == PlanStageKind::AutoPlanes) reject(path, "Native stages cannot use generated planes.");
        if (s.kind == PlanStageKind::DiffPairs) {
            std::vector<std::string> warnings;
            const auto pairs = available_pairs(pcb, warnings);
            const auto& dp = std::get<DiffPairsStageParams>(s.params);
            auto check_layers = [&](const std::optional<std::vector<std::string>>& list, const std::string& lpath) {
                if (!list) return;
                for (std::size_t k = 0; k < list->size(); ++k) {
                    if (std::find(layers.begin(), layers.end(), (*list)[k]) == layers.end()) {
                        reject(lpath + "[" + std::to_string(k) + "]",
                               "Unknown copper layer '" + (*list)[k] + "' in narrow_leg_layers.");
                    }
                }
            };
            check_layers(dp.narrow_leg_layers, path + ".params.narrow_leg_layers");
            const auto& rules = dp.pair_rules;
            for (std::size_t j = 0; j < rules.size(); ++j) {
                check_layers(rules[j].narrow_leg_layers,
                             path + ".params.pair_rules[" + std::to_string(j) + "].narrow_leg_layers");
                const auto pair = pairs.find(rules[j].name);
                if (pair == pairs.end()) continue;  // The stage reports an unknown pair.
                for (std::size_t k = 0; k < rules[j].path.size(); ++k) {
                    try {
                        path_pad(pcb, pair->second.net_p, rules[j].path[k][0]);
                        path_pad(pcb, pair->second.net_n, rules[j].path[k][1]);
                    } catch (const std::invalid_argument& e) {
                        reject(path + ".params.pair_rules[" + std::to_string(j) + "].path[" + std::to_string(k) + "]", e.what());
                    }
                }
            }
        }
        if (s.kind == PlanStageKind::DiffPairs && copper)
            reject(path, "Use one differential pair stage before routing and matching.");
        if (s.kind == PlanStageKind::Route) {
            if (matched) reject(path, "Route before length matching.");
            if (!std::get<RouteStageParams>(s.params).protect_nets.empty()) protected_route = true;
        }
        if (s.kind == PlanStageKind::LengthMatch) {
            const auto& p = std::get<LengthMatchStageParams>(s.params);
            if (p.time_matching ? p.tolerance_mm.has_value() : p.tolerance_ps.has_value())
                reject(path + ".params", "Use the tolerance unit of the matching mode.");
            for (std::size_t j = 0; j < p.groups.size(); ++j) {
                const auto& g = p.groups[j];
                if (p.time_matching ? (g.target_mm || g.tolerance_mm) : (g.target_ps || g.tolerance_ps))
                    reject(path + ".params.groups[" + std::to_string(j) + "]",
                           "Use the target and tolerance units of the matching mode.");
            }
            matched = true;
        }
        if (s.kind == PlanStageKind::CleanupHygiene)
            drops = std::get<CleanupHygieneStageParams>(s.params).teardrops;
        if (s.kind == PlanStageKind::CleanupHygiene && drops && protected_route) reject(path, "Teardrops cannot edit protected nets.");
        if (s.kind != PlanStageKind::Escape) copper = true;
    }
}

void apply_native_stage(const PlanStage& stage, PlanStageContext& ctx, const NativePlanInputs& inputs,
                        Names& keep, std::string& text, PlanStageOutcome& out) {
    if (stage.kind == PlanStageKind::Escape || stage.kind == PlanStageKind::Verify) return;
    auto any = [](const auto& removed) { return std::any_of(removed.begin(), removed.end(), [](auto r) { return r != 0; }); };
    if (any(ctx.result.fixed_wire_removed) || any(ctx.result.fixed_via_removed))
        throw std::invalid_argument("A native plan cannot remove or widen input tracks or vias.");
    auto pcb = read_kicad_pcb(text);
    const auto warnings = detail::outline_warnings(pcb);
    if (stage.kind == PlanStageKind::DiffPairs) {
        route_pairs(std::get<DiffPairsStageParams>(stage.params), ctx, inputs, pcb, keep, out);
        text = std::move(pcb.raw_text);
    } else if (stage.kind == PlanStageKind::LengthMatch) {
        match_lengths(std::get<LengthMatchStageParams>(stage.params), ctx, inputs, pcb, keep, out);
        text = std::move(pcb.raw_text);
    } else {
        text = export_tracks(ctx, pcb, InputCopper(inputs.pcb), keep);
        const auto* cleanup = std::get_if<CleanupHygieneStageParams>(&stage.params);
        if (!cleanup || !cleanup->teardrops) return;
        TeardropPlanResult result;
        text = apply_teardrops_to_pcb_text(read_kicad_pcb(text), inputs.teardrops, &inputs.rules, &result);
        out.note += ", teardrops=" + std::to_string(result.teardrops_generated) +
                    ", junctions=" + std::to_string(result.junctions_evaluated);
    }
    for (const auto& warning : warnings) out.note += "; " + warning;
}

}  // namespace kr
