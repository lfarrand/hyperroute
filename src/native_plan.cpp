// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "native_plan.hpp"
#include "ci_card.hpp"
#include "teardrop_review.hpp"
#include "kr/native_plan.hpp"
#include "strict_json.hpp"
#include "board_shapes.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

#include "kr/bypass_reserve.hpp"
#include "kr/diff_pair_inspector.hpp"
#include "kr/diff_pair_router.hpp"
#include "kr/dru_rules.hpp"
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

// Single-cut padstacks historically write their layer pair in board order.
// With two operations, preserve both the slot and the direction of each pair.
bool same_drill_operations(const KiCadVia& a, const KiCadVia& b) {
    if (a.backdrill_size_um != b.backdrill_size_um) return false;
    if (!a.has_tertiary_drill() && !b.has_tertiary_drill())
        return std::minmax(a.backdrill_start_layer, a.backdrill_end_layer) ==
               std::minmax(b.backdrill_start_layer, b.backdrill_end_layer);
    return a.backdrill_start_layer == b.backdrill_start_layer && a.backdrill_end_layer == b.backdrill_end_layer &&
           a.tertiary_drill_start_layer == b.tertiary_drill_start_layer &&
           a.tertiary_drill_end_layer == b.tertiary_drill_end_layer &&
           a.tertiary_drill_size_um == b.tertiary_drill_size_um;
}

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
        double rightmost = 0.0;  // Largest x up to and including this piece.
        double left() const { return std::min(a.x, b.x); }
        double right() const { return std::max(a.x, b.x); }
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
    // Keep the input wires in their original order. Sort only the copies for the copper check.
    for (auto* groups : {&dsn, &native}) {
        for (auto& [key, pieces] : *groups) {
            std::sort(pieces.begin(), pieces.end(), [](const Piece& p, const Piece& q) {
                return std::tuple(p.left(), p.right(), p.a.y, p.b.y, p.width, p.a.x) <
                       std::tuple(q.left(), q.right(), q.a.y, q.b.y, q.width, q.a.x);
            });
            double right = pieces.front().right();
            for (auto& p : pieces) p.rightmost = right = std::max(right, p.right());
        }
    }
    auto compare = [&](const auto& from, const auto& in, const char* side) -> std::string {
        for (const auto& [key, pieces] : from) {
            const auto it = in.find(key);
            const std::string track = " track" + text(key.first) + " on " + layers.at(key.second);
            if (it == in.end()) return std::string("Only the ") + side + " has a" + track;
            const auto& other = it->second;
            for (const auto& p : pieces) {
                // A track can have other division points, so find the parts that all pieces of the other file cover.
                // A wider piece also covers a narrow one. The second call finds a piece that is too wide.
                std::vector<std::pair<double, double>> place, size;
                auto first = std::lower_bound(other.begin(), other.end(), p.left() - tol,
                                              [](const Piece& q, double x) { return q.rightmost < x; });
                for (; first != other.end() && first->left() <= p.right() + tol; ++first) {
                    const Piece& q = *first;
                    // The tolerance must not close a gap between the round ends of narrow tracks.
                    const auto part = part_near(p.a, p.b, q.a, q.b, std::min(tol, 0.5 * q.width));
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
        return same_drill_operations(d, v) && std::minmax(d.start_layer, d.end_layer) == std::minmax(v.start_layer, v.end_layer) &&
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

}  // namespace

// Import only the nets that the native operation owns. Keep the route records
// and via padstacks of all other nets, including their original wire order.
void import_tracks(PlanStageContext& ctx, const KiCadPcb& pcb, const InputCopper& input, const Names& nets, bool import_vias) {
    const auto layers = pcb.copper_layer_names();
    // Check all requested nets before replacing any copper.
    struct Tracks {
        int net;
        std::vector<RoutedWire> wires;
        std::vector<RoutedVia> vias;
    };
    std::vector<Tracks> pending;
    pending.reserve(nets.size());
    for (const auto& name : nets) {
        const int net = ctx.board.net_index(name);
        if (net < 0) throw std::invalid_argument("No DSN net for " + name);
        auto& dst = pending.emplace_back(Tracks{net, {}, {}});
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
        for (const auto* via : pcb.vias_on_net(name)) {
            if (input.has(*via)) continue;
            int index = -1;
            for (std::size_t i = 0; i < ctx.board.vias.size(); ++i) {
                const auto v = make_kicad_via(ctx.board, net, static_cast<int>(i), {}, true, &pcb);
                if (v.start_layer == via->start_layer && v.end_layer == via->end_layer &&
                    v.via_type == via->via_type && std::abs(v.size_um - via->size_um) < 0.001 &&
                    same_drill_operations(v, *via) && std::abs(v.drill_um - via->drill_um) < 0.001) {
                    index = static_cast<int>(i);
                    break;
                }
            }
            if (index < 0) throw std::invalid_argument("No matching DSN via padstack for " + name);
            dst.vias.push_back({index, flip(via->position_um)});
        }
    }
    ctx.result.nets.resize(ctx.board.nets.size());
    for (auto& tracks : pending) {
        auto& dst = ctx.result.nets.at(tracks.net);
        dst.wires = std::move(tracks.wires);
        if (import_vias) dst.vias = std::move(tracks.vias);
    }
}

namespace {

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

// The result of one try. Each list has the order of the pairs.
struct PairTry {
    std::vector<StagePair> pairs;
    std::vector<bool> tuned;
    std::vector<bool> removed;  // The router found a route, but a check of the pair removed it.
    std::vector<std::pair<std::size_t, StageViolation>> violations;
    int routed = 0;
    std::optional<StageDiffEscapeGuard> diff_escape_guard;
};

// Route the first pairs of the list, and examine each pair. Remove a pair that fails its own check.
// If no pair passes, the board and the result do not change.
PairTry try_pairs(const std::vector<DiffPairIntent>& pairs, std::size_t open_pairs, const DiffPairRouteOptions& opt,
                  std::chrono::steady_clock::time_point start, PlanStageContext& ctx, const NativePlanInputs& inputs,
                  const InputCopper& input, KiCadPcb& pcb, PlanStageOutcome& out) {
    auto routed = route_diff_pairs(pcb, {pairs.begin(), pairs.begin() + open_pairs}, inputs.rules, opt);
    out.expansions += routed.total_expansions;
    PairTry done;
    done.tuned.resize(pairs.size());
    done.removed.resize(pairs.size());

    std::map<int, std::size_t> owner;  // net to pair
    for (std::size_t i = 0; i < pairs.size(); ++i) {
        const bool ok = i >= routed.pairs.size() || routed.pairs[i].routed;
        done.pairs.push_back({pairs[i].name, pairs[i].net_p, pairs[i].net_n, ok, {}});
        if (!ok)
            done.pairs[i].reason = routed.pairs[i].refusal_reasons.empty() ? "The pair router found no route."
                                                                         : routed.pairs[i].refusal_reasons.front();
        for (const auto& name : {pairs[i].net_p, pairs[i].net_n}) owner[ctx.board.net_index(name)] = i;
    }
    bool rejected = true;
    auto reject = [&](std::size_t i, std::string why) {
        if (!done.pairs[i].ok) return;
        done.pairs[i].ok = false;
        done.pairs[i].reason = std::move(why);
        done.removed[i] = i < open_pairs;
        rejected = true;
    };
    const RouteResult before = ctx.result;
    std::vector<Violation> old;
    compute_stage_metrics(ctx.board, before, ctx.options, &old);
    KiCadPcb candidate;
    // Remove the pairs that fail and do the check again, because a removed pair can change the tuning of a different pair.
    while (rejected) {
        if (std::none_of(done.pairs.begin(), done.pairs.end(), [](const StagePair& pair) { return pair.ok; })) {
            ctx.result = before;
            return done;
        }
        rejected = false;
        ctx.result = before;
        candidate = read_kicad_pcb(routed.routed_pcb_text);
        for (std::size_t i = 0; i < pairs.size(); ++i) {
            const auto& pair = pairs[i];
            if (!done.pairs[i].ok || (!pair.budgets.skew_limit_um && !pair.budgets.skew_limit_ps)) continue;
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
            done.tuned[i] = result.modified;
        }
        // Check trunk/breakout/leg limits on pre-connected or post-tuned pairs and collect width-layer summaries.
        for (std::size_t i = 0; i < pairs.size(); ++i) {
            done.pairs[i].length_by_width_layer.clear();
            if (!done.pairs[i].ok) continue;
            const auto& pair = pairs[i];
            const auto irep = inspect_diff_pair(candidate, pair, &inputs.rules);
            if (irep.check_uncoupled_length.status == CheckStatus::Fail)
                reject(i, irep.check_uncoupled_length.summary);
            for (const auto& total : irep.uncoupled_totals) {
                if (total.severity == "error" && total.check.status != CheckStatus::Pass)
                    reject(i, total.check.summary);
            }
            if (!done.pairs[i].ok) continue;
            if ((i >= routed.pairs.size() || done.tuned[i]) && pair.trunk_limits.active() &&
                irep.check_trunk_and_breakout.status == CheckStatus::Fail) {
                reject(i, irep.check_trunk_and_breakout.summary);
                continue;
            }
            const auto& breakdown = !irep.length_by_width_layer.empty()
                                        ? irep.length_by_width_layer
                                        : (i < routed.pairs.size() ? routed.pairs[i].metrics.length_by_width_layer
                                                                   : std::vector<PairWidthLayerLength>{});
            for (const auto& wl : breakdown) {
                done.pairs[i].length_by_width_layer.push_back(
                    {wl.layer, wl.width_um, wl.leg_p_length_um / 1000.0, wl.leg_n_length_um / 1000.0,
                     wl.total_length_um / 1000.0, wl.narrow});
            }
        }
        for (std::size_t i = 0; i < pairs.size(); ++i) {
            if (!done.pairs[i].ok) continue;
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
                if (groups[k] >= 0 && it != owner.end() && done.pairs[it->second].ok &&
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
                if (!done.pairs[i].ok) continue;
                const RouteResult kept = ctx.result;
                for (const auto& name : {pairs[i].net_p, pairs[i].net_n}) {
                    const int net = ctx.board.net_index(name);
                    ctx.result.nets[net] = all.nets[net];
                }
                compute_stage_metrics(ctx.board, ctx.result, ctx.options, &now);
                const auto added = detail::new_violations(old, now);
                if (added.empty()) continue;
                for (auto& v : detail::describe_violations(ctx.board, ctx.result, added))
                    done.violations.emplace_back(i, std::move(v));
                reject(i, added.front().what);
                ctx.result = kept;
            }
        }
        if (!rejected) break;
        for (std::size_t i = 0; i < pairs.size(); ++i)
            if (!done.pairs[i].ok) atomic_rip_up_pair_by_net(routed, pcb, pairs[i].net_p);
    }

    pcb = std::move(candidate);
    done.routed = routed.pairs_routed;
    if (opt.escape_guard) {
        StageDiffEscapeGuard g;
        g.enabled = true;
        g.trapped_pads_before = routed.escape_guard.trapped_pads_before;
        g.trapped_pads_after = routed.escape_guard.trapped_pads_after;
        g.guard_passes_run = routed.escape_guard.guard_passes_run;
        g.probe_expansions = routed.escape_guard.probe_expansions;
        g.rerouted_pairs = routed.escape_guard.rerouted_pairs;
        g.rollbacks = routed.escape_guard.rollbacks;
        g.guard_radius_um = routed.escape_guard.guard_radius_um;
        g.improved = routed.escape_guard.improved;
        g.modified = routed.escape_guard.modified;
        g.trapped_pad_ids_before = routed.escape_guard.trapped_pad_ids_before;
        g.trapped_pad_ids_after = routed.escape_guard.trapped_pad_ids_after;
        g.guard_pad_ids = routed.escape_guard.guard_pad_ids;

        // Re-check reload length invariance on the final accepted board (including any tuned meanders).
        std::vector<DiffPairIntent> accepted_intents;
        for (std::size_t i = 0; i < pairs.size(); ++i) {
            if (done.pairs[i].ok) accepted_intents.push_back(pairs[i]);
        }
        if (!accepted_intents.empty()) {
            const auto reload_chk = check_diff_pair_reload_length_invariance(
                pcb, pcb.serialize(), accepted_intents, &inputs.rules, opt.reload_length_tolerance_um);
            g.reload_length_checked = reload_chk.checked;
            g.reload_length_ok = reload_chk.ok && (!routed.reload_length_check.checked || routed.reload_length_check.ok);
            g.max_reload_length_delta_um =
                std::max(reload_chk.max_delta_um, routed.reload_length_check.max_delta_um);
        } else if (routed.reload_length_check.checked) {
            g.reload_length_checked = true;
            g.reload_length_ok = routed.reload_length_check.ok;
            g.max_reload_length_delta_um = routed.reload_length_check.max_delta_um;
        }
        done.diff_escape_guard = std::move(g);
    }
    return done;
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
    opt.staggered_crossover = inputs.diff_staggered_crossover;
    opt.escape_guard = ctx.options.diff_escape_guard;
    opt.escape_guard_max_passes = ctx.options.diff_escape_guard_passes;
    opt.escape_guard_radius_um = ctx.options.diff_escape_guard_radius_um;
    opt.verify_reload_length_invariance = ctx.options.diff_escape_guard;
    opt.routing_board = &ctx.board;
    opt.routing_options = &ctx.options;
    opt.strategy = p.mode == DiffPairStageMode::Joint ? DiffPairStrategy::Joint : DiffPairStrategy::LeadAndFollow;
    opt.static_margin_um = std::max(opt.static_margin_um, ctx.options.clearance_margin_um);
    opt.hole_to_hole_other_net_um = ctx.options.hole_to_hole_other_net_um;
    if (ctx.options.dru_engine) {
        if (const auto holes = ctx.options.dru_engine->net_hole_distances()) {
            opt.hole_to_hole_other_net_um = std::max(opt.hole_to_hole_other_net_um, holes->other_um);
        }
    }
    const auto open_pairs = static_cast<std::size_t>(connected - pairs.begin());
    auto done = try_pairs(pairs, open_pairs, opt, start, ctx, inputs, input, pcb, out);

    // A pair that lost its route can have stopped a different pair before. Try such a pair one more time, alone,
    // so that it cannot remove an accepted pair. The pairs that the router refused come first.
    std::vector<std::size_t> again;
    const auto removed = std::count(done.removed.begin(), done.removed.end(), true);
    for (const bool was_removed : {false, true})
        for (std::size_t i = 0; i < open_pairs; ++i)
            if (!done.pairs[i].ok && done.removed[i] == was_removed && removed > (was_removed ? 1 : 0)) again.push_back(i);
    int tries = 0;
    for (const std::size_t i : again) {
        const double limit = ctx.options.time_limit_s;
        if (limit > 0 && std::chrono::duration<double>(detail::router_clock_now(ctx.options) - start).count() >= limit) {
            out.stopped_early = true;
            if (out.time_limit_phase.empty()) out.time_limit_phase = "diff_pairs";
            done.pairs[i].reason += " The time limit of the job stopped the second try.";
            continue;
        }
        ++tries;
        auto next = try_pairs({pairs[i]}, 1, opt, start, ctx, inputs, input, pcb, out);
        done.pairs[i] = std::move(next.pairs.front());
        done.tuned[i] = next.tuned.front();
        done.routed += next.routed;
        std::erase_if(done.violations, [&](const auto& v) { return v.first == i; });
        for (auto& [pair, v] : next.violations) done.violations.emplace_back(i, std::move(v));
    }

    out.pairs = done.pairs;
    out.diff_escape_guard = done.diff_escape_guard;
    for (auto& [pair, v] : done.violations) out.violations.push_back(std::move(v));
    auto sort_pairs = [&] {
        std::sort(out.pairs.begin(), out.pairs.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
    };
    auto failures = [&] {
        std::string text;
        for (const auto& pair : out.pairs)
            if (!pair.ok) text += (text.empty() ? "" : "; ") + pair.name + ": " + pair.reason;
        return text;
    };
    if (std::none_of(out.pairs.begin(), out.pairs.end(), [](const StagePair& pair) { return pair.ok; })) {
        sort_pairs();
        throw std::invalid_argument(failures());
    }

    out.note = std::string(diff_pair_strategy_name(opt.strategy)) + ", pairs=" +
               std::to_string(done.routed) + "/" + std::to_string(open_pairs);
    if (tries > 0) out.note += ", tried again=" + std::to_string(tries);
    for (std::size_t i = 0; i < pairs.size(); ++i) {
        if (!out.pairs[i].ok) continue;
        if (pairs[i].budgets.skew_limit_um || pairs[i].budgets.skew_limit_ps)
            out.note += ", " + pairs[i].name + (done.tuned[i] ? " tuned" : " within budget");
        keep.insert({pairs[i].net_p, pairs[i].net_n});
    }
    if (connected != pairs.end()) out.note += ", connected before=" + std::to_string(pairs.end() - connected);
    ctx.has_routed = true;
    sort_pairs();
    out.error = failures();
    out.partial = !out.error.empty();
    out.ok = !out.partial;
}

void match_lengths(const RoutingPlan& plan, const LengthMatchStageParams& p, PlanStageContext& ctx,
                   const NativePlanInputs& inputs, KiCadPcb& pcb, Names& keep, PlanStageOutcome& out) {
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
        g.driver_pin = spec.driver;
        g.receiver_pins = spec.receivers;
        if (spec.max_diff_mm) g.max_diff_um = um(*spec.max_diff_mm);
        g.max_diff_ps = spec.max_diff_ps;
        opt.groups.push_back(std::move(g));
    }
    if (opt.groups.empty() &&
        (!plan.xsignals.empty() || !plan.xsignal_groups.empty() || !plan.xsignal_discoveries.empty())) {
        XSignalConfig xcfg;
        xcfg.xsignals = plan.xsignals;
        xcfg.groups = plan.xsignal_groups;
        xcfg.discoveries = plan.xsignal_discoveries;
        opt.xsignal_config = std::move(xcfg);
    }
    const auto result = match_board_lengths(pcb, &inputs.rules, opt);
    if (result.groups.empty()) throw std::invalid_argument("No length groups on this board.");
    for (const auto& group : result.groups) {
        out.note += group.name + " meanders=" + std::to_string(group.total_meanders) + " ";
        if (group.members.empty()) throw std::invalid_argument("No members in group " + group.name);
        const bool time_mode = (group.mode == LengthMatchMode::Time);
        for (const auto& m : group.members) {
            if (m.status == "unrouted" || m.status == "shortfall")
                throw std::invalid_argument(group.name + ": " + m.name + " " + m.status);
            // Named paths have independent budgets. The xSignal audit checks each path, pair and group.
            if (opt.xsignal_config) continue;
            const bool outside = time_mode
                ? std::abs(m.achieved_delay_ps - group.target_delay_ps) > group.tolerance_ps + 1e-6
                : std::abs(m.achieved_length_um - group.target_length_um) > group.tolerance_um + 1e-3;
            if (outside) throw std::invalid_argument(group.name + ": " + m.name + " outside tolerance");
        }
        if (!group.driver_pin.empty()) {
            const bool spread_bad = time_mode
                ? (group.achieved_spread_ps > group.tolerance_ps + 1e-6)
                : (group.achieved_spread_um > group.tolerance_um + 1e-3);
            if (spread_bad) throw std::invalid_argument(group.name + ": receiver spread exceeds limit");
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
    for (const auto& group : result.groups) {
        for (const auto& m : group.members) {
            keep.insert(m.chain.net_names.begin(), m.chain.net_names.end());
            if (m.leg_p) keep.insert(m.leg_p->net_names.begin(), m.leg_p->net_names.end());
            if (m.leg_n) keep.insert(m.leg_n->net_names.begin(), m.leg_n->net_names.end());
        }
    }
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
    const bool matched = layers.size() == board.layers.size() &&
        std::equal(layers.begin(), layers.end(), board.layers.begin(), [&](const auto& name, const Layer& layer) {
            return layer.name == name || pcb.find_layer(name)->user_name == layer.name;
        });
    // The DSN can omit a power declaration. Keep the stricter type from either input.
    for (std::size_t i = 0; i < layers.size(); ++i) {
        if (pcb.find_layer(layers[i])->kind != KiCadLayerKind::Power) continue;
        if (!matched) throw std::invalid_argument("Cannot match the power layers of the PCB to the DSN stack.");
        board.layers[i].power = true;
    }
    if (!matched) return;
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

bool needs_zone_refill(const RoutingPlan& plan) {
    return std::any_of(plan.stages.begin(), plan.stages.end(), [](const PlanStage& s) {
        if (!s.enabled || s.kind != PlanStageKind::Verify) return false;
        const auto* vp = std::get_if<VerifyStageParams>(&s.params);
        return vp && vp->refill_zones;
    });
}

namespace {
// Two points agree if their distance is at most 1 um, because the DSN rounds positions.
bool same_place(Vec2 a, Vec2 b) { return norm(a - b) <= 1.0; }

// Finds the lines near a point. A line is in the cell of its first point.
class LineIndex {
public:
    void add(int net, int layer, Vec2 at, std::size_t line) { cells_[{net, layer, cell(at.x), cell(at.y)}].push_back(line); }
    template <class Visit>
    void visit_near(int net, int layer, Vec2 at, Visit visit) const {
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
        wires.visit_near(net, layer, start, [&](std::size_t p) { visit(p, false); });
        wires.visit_near(net, layer, end, [&](std::size_t p) { visit(p, true); });
        if (!found) continue;

        // The DSN can already have the chords. A straight track with the ends of the arc then stays.
        const auto count = [&](std::size_t s, bool backward) {
            const auto& track = pcb.segments[s];
            const Vec2 a = flip(track.start_um), b = flip(track.end_um);
            const bool forward = same_place(a, start) && same_place(b, end);
            if (same_width(track.width_um) && (backward ? !forward && same_place(a, end) && same_place(b, start) : forward)) --lines;
        };
        segments.visit_near(net, layer, start, [&](std::size_t s) { count(s, false); });
        segments.visit_near(net, layer, end, [&](std::size_t s) { count(s, true); });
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
    if (plan.router_profile) {
        try {
            auto profile = *plan.router_profile;
            profile.bind(layers);
        } catch (const std::invalid_argument& e) {
            reject("router_profile", e.what());
        }
    }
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
                if (p.time_matching ? (g.target_mm || g.tolerance_mm || g.max_diff_mm)
                                    : (g.target_ps || g.tolerance_ps || g.max_diff_ps))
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

void apply_native_stage(const RoutingPlan& plan, const PlanStage& stage, PlanStageContext& ctx,
                        const NativePlanInputs& inputs, Names& keep, std::string& text, PlanStageOutcome& out) {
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
        match_lengths(plan, std::get<LengthMatchStageParams>(stage.params), ctx, inputs, pcb, keep, out);
        text = std::move(pcb.raw_text);
    } else {
        text = export_tracks(ctx, pcb, InputCopper(inputs.pcb), keep);
        const auto* cleanup = std::get_if<CleanupHygieneStageParams>(&stage.params);
        if (!cleanup || !cleanup->teardrops) return;
        TeardropParityOptions base;
        static_cast<TeardropOptions&>(base) = inputs.teardrops;
        base.project_json = inputs.project;
        auto options = parse_teardrop_options(cleanup->teardrop_options, std::move(base));
        options.length_matched_nets.insert(keep.begin(), keep.end());
        auto result = checked_teardrop_preview(text, options, inputs.rules, inputs.dru_text);
        text = std::move(result.after);
        out.note += ", teardrops=" + std::to_string(result.added) +
                    ", removed=" + std::to_string(result.removed) +
                    ", junctions=" + std::to_string(result.junctions.size());
    }
    for (const auto& warning : warnings) out.note += "; " + warning;
}

namespace {

namespace fs = std::filesystem;

using DrcJson = detail::JsonValue;

const DrcJson* field(const DrcJson& object, const char* key) {
    const auto it = object.obj_val.find(key);
    return it == object.obj_val.end() ? nullptr : &it->second;
}

fs::path env_path_value(const char* name) {
#ifdef _WIN32
    const DWORD need = GetEnvironmentVariableA(name, nullptr, 0);
    if (need == 0) return {};
    std::string buf(need, '\0');
    const DWORD got = GetEnvironmentVariableA(name, buf.data(), need);
    if (got == 0 || got >= need) return {};
    buf.resize(got);
    return fs::path(buf);
#else
    const char* v = std::getenv(name);
    return v ? fs::path(v) : fs::path{};
#endif
}

fs::path resolve_kicad_cli(const std::string& command) {
    if (command.empty()) return {};
    const fs::path cmd_path(command);
    if (cmd_path.is_absolute()) {
        std::error_code ec;
        if (!fs::is_regular_file(cmd_path, ec)) return {};
#ifndef _WIN32
        if (::access(cmd_path.c_str(), X_OK) != 0) return {};
#endif
        return cmd_path;
    }
    if (cmd_path.has_parent_path()) return {};
    fs::path file = cmd_path;
#ifdef _WIN32
    if (!file.has_extension()) file += L".exe";
    constexpr auto sep = L';';
#else
    constexpr auto sep = ':';
#endif
    const auto path_str = env_path_value("PATH").native();
    std::size_t start = 0;
    for (;;) {
        const auto end = path_str.find(sep, start);
        auto entry = path_str.substr(start, end - start);
        if (entry.size() >= 2 && entry.front() == '"' && entry.back() == '"')
            entry = entry.substr(1, entry.size() - 2);
        const fs::path dir(entry);
        if (dir.is_absolute()) {
            const fs::path cand = dir / file;
            std::error_code ec;
            if (fs::is_regular_file(cand, ec)) {
#ifdef _WIN32
                return cand;
#else
                if (::access(cand.c_str(), X_OK) == 0) return cand;
#endif
            }
        }
        if (end == fs::path::string_type::npos) break;
        start = end + 1;
    }
    return {};
}

struct ScratchDir {
    fs::path dir;
    ScratchDir() {
        std::random_device rd;
        for (int attempt = 0; attempt < 32; ++attempt) {
            fs::path cand = fs::temp_directory_path() /
                            ("hyperroute-refill-" + std::to_string(rd()) + "-" + std::to_string(rd()));
#ifdef _WIN32
            std::error_code ec;
            if (fs::create_directory(cand, ec) && !ec) {
                dir = std::move(cand);
                return;
            }
#else
            if (::mkdir(cand.c_str(), 0700) == 0) {
                dir = std::move(cand);
                return;
            }
#endif
        }
        throw std::runtime_error("Cannot create a temporary folder for KiCad zone refill.");
    }
    ~ScratchDir() {
        if (!dir.empty()) {
            std::error_code ec;
            fs::remove_all(dir, ec);
        }
    }
};

void write_text_file(const fs::path& path, const std::string& content) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) throw std::runtime_error("Cannot write temporary file '" + path.filename().string() + "'.");
    f.write(content.data(), static_cast<std::streamsize>(content.size()));
    if (!f) throw std::runtime_error("Incomplete write to temporary file '" + path.filename().string() + "'.");
}

std::string read_text_file(const fs::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("Cannot read temporary file '" + path.filename().string() + "'.");
    return std::string((std::istreambuf_iterator<char>(f)), {});
}

struct ProcResult {
    int code = -1;
    std::string out;
    std::string err;
};

ProcResult run_kicad_process(const fs::path& program, const std::vector<fs::path>& args, const fs::path& workdir,
                             const std::string& tag, std::chrono::seconds timeout,
                             const std::function<bool()>& cancel) {
    const fs::path out_file = workdir / (tag + ".stdout");
    const fs::path err_file = workdir / (tag + ".stderr");
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    const auto aborted = [&] {
        return (cancel && cancel()) || std::chrono::steady_clock::now() >= deadline;
    };
    ProcResult res;
#ifdef _WIN32
    std::wstring line;
    for (const auto& arg : args) {
        if (!line.empty()) line += L' ';
        line += L'"';
        const auto& txt = arg.native();
        line += txt;
        for (auto it = txt.rbegin(); it != txt.rend() && *it == L'\\'; ++it) line += L'\\';
        line += L'"';
    }
    SECURITY_ATTRIBUTES sec{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE hout = CreateFileW(out_file.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sec, CREATE_ALWAYS, 0, nullptr);
    HANDLE herr = CreateFileW(err_file.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sec, CREATE_ALWAYS, 0, nullptr);
    if (hout == INVALID_HANDLE_VALUE || herr == INVALID_HANDLE_VALUE) {
        if (hout != INVALID_HANDLE_VALUE) CloseHandle(hout);
        if (herr != INVALID_HANDLE_VALUE) CloseHandle(herr);
        throw std::runtime_error("Cannot create temporary output files for KiCad.");
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = hout;
    si.hStdError = herr;
    PROCESS_INFORMATION pi{};
    const BOOL started = CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                                        nullptr, workdir.c_str(), &si, &pi);
    CloseHandle(hout);
    CloseHandle(herr);
    if (!started) throw std::runtime_error("Cannot start kicad-cli.");
    CloseHandle(pi.hThread);
    while (WaitForSingleObject(pi.hProcess, 50) == WAIT_TIMEOUT && !aborted()) {}
    DWORD code = 0;
    if (GetExitCodeProcess(pi.hProcess, &code) && code != STILL_ACTIVE) {
        CloseHandle(pi.hProcess);
        res.code = static_cast<int>(code);
    } else {
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, INFINITE);
        CloseHandle(pi.hProcess);
        throw std::runtime_error("KiCad zone refill stopped because it reached its limit or was cancelled.");
    }
#else
    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (const auto& arg : args) argv.push_back(const_cast<char*>(arg.c_str()));
    argv.push_back(nullptr);
    posix_spawn_file_actions_t io;
    if (posix_spawn_file_actions_init(&io) != 0) throw std::runtime_error("Cannot start kicad-cli.");
    pid_t pid{};
    const bool started =
        posix_spawn_file_actions_addopen(&io, STDOUT_FILENO, out_file.c_str(), O_CREAT | O_TRUNC | O_WRONLY, 0600) == 0 &&
        posix_spawn_file_actions_addopen(&io, STDERR_FILENO, err_file.c_str(), O_CREAT | O_TRUNC | O_WRONLY, 0600) == 0 &&
        posix_spawn(&pid, program.c_str(), &io, nullptr, argv.data(), environ) == 0;
    posix_spawn_file_actions_destroy(&io);
    if (!started) throw std::runtime_error("Cannot start kicad-cli.");
    int status = 0;
    bool finished = false;
    for (;;) {
        const pid_t w = waitpid(pid, &status, WNOHANG);
        if (w == pid) {
            res.code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
            finished = true;
            break;
        }
        if (w < 0 && errno != EINTR) throw std::runtime_error("Cannot wait for kicad-cli.");
        if (aborted()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    if (!finished) {
        ::kill(pid, SIGKILL);
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        throw std::runtime_error("KiCad zone refill stopped because it reached its limit or was cancelled.");
    }
#endif
    std::error_code ec;
    if (fs::exists(out_file, ec)) res.out = read_text_file(out_file);
    if (fs::exists(err_file, ec)) res.err = read_text_file(err_file);
    return res;
}

std::string trim_ascii(std::string s) {
    auto ws = [](unsigned char c) { return std::isspace(c) != 0; };
    while (!s.empty() && ws(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && ws(static_cast<unsigned char>(s.back()))) s.pop_back();
    return s;
}

bool is_supported_kicad_version(const std::string& v) {
    if (v == "10.0.9") return true;
    if (v.size() > 6 && v.compare(0, 6, "10.0.9") == 0 && (v[6] == '-' || v[6] == '+')) return true;
    return false;
}

// KiCad lists at most this many open connections, and this many findings of one type. A full list can be cut short.
constexpr std::size_t kMaxListedOpens = 499;
constexpr int kMaxListedOfType = 199;

// The nets of the board by the name in a KiCad report. The board file has codes such as {slash} in a name.
using NetLabels = std::map<std::string, std::string>;

NetLabels net_labels(const Board& board) {
    static const std::map<std::string, char> codes{{"{slash}", '/'}, {"{space}", ' '}, {"{colon}", ':'},
                                                   {"{backslash}", '\\'}, {"{dblquote}", '"'}, {"{quote}", '\''},
                                                   {"{lt}", '<'}, {"{gt}", '>'}, {"{bar}", '|'}, {"{tab}", '\t'},
                                                   {"{return}", '\n'}, {"{brace}", '{'}};
    NetLabels out;
    for (const auto& net : board.nets) {
        std::string label;
        for (std::size_t i = 0; i < net.name.size();) {
            const auto end = net.name[i] == '{' ? net.name.find('}', i) : std::string::npos;
            const auto code = end == std::string::npos ? codes.end() : codes.find(net.name.substr(i, end - i + 1));
            label += code == codes.end() ? net.name[i] : code->second;
            i = code == codes.end() ? i + 1 : end + 1;
        }
        out.emplace(std::move(label), net.name);
    }
    return out;
}

// The net in a description such as "Pad 1 [NAME] of U1 on F.Cu". The name can contain brackets.
std::string extract_bracket_net(const std::string& desc, const NetLabels& labels) {
    const auto l = desc.find('[');
    if (l == std::string::npos) return {};
    const auto first = desc.find(']', l + 1);
    if (first == std::string::npos) return {};
    for (auto r = first; r != std::string::npos; r = desc.find(']', r + 1)) {
        const auto it = labels.find(desc.substr(l + 1, r - l - 1));
        if (it != labels.end()) return it->second;
    }
    return desc.substr(l + 1, first - l - 1);
}

std::string extract_desc_layer(const std::string& desc) {
    const auto pos = desc.find(" on ");
    if (pos == std::string::npos) return "*.Cu";
    std::size_t start = pos + 4;
    std::size_t end = start;
    while (end < desc.size() && desc[end] != ',' && !std::isspace(static_cast<unsigned char>(desc[end]))) ++end;
    return end > start ? desc.substr(start, end - start) : std::string("*.Cu");
}

struct KiCadDrcSummary {
    std::string version;
    int unconnected_all = 0;
    int unconnected_unskipped = 0;
    std::set<std::string> open_nets;
    std::map<std::string, int> opens_by_net;
    std::vector<StageViolation> new_errors;
    std::set<std::string> error_nets;
    std::string refilled_pcb_text;
    std::string cut_opens;   // The reason that the count of the open connections is not known.
    std::string cut_errors;  // The reason that the count of the errors is not known.
};

// KiCad 10.0.9 writes these fields for each entry. A finding that the user excluded also has `excluded`.
void check_drc_report(const DrcJson& root) {
    using Kind = DrcJson::Kind;
    auto member = [](const DrcJson& object, const char* key, Kind kind) -> const DrcJson& {
        const auto* value = object.kind == Kind::Object ? field(object, key) : nullptr;
        if (!value || value->kind != kind)
            throw std::runtime_error(std::string("Missing or invalid '") + key + "' in KiCad DRC JSON.");
        return *value;
    };
    if (const auto& units = member(root, "coordinate_units", Kind::String).str_val; units != "mm")
        throw std::runtime_error("KiCad DRC JSON has the unit '" + units + "', but the plan needs mm.");
    for (const auto* list : {"unconnected_items", "violations"}) {
        for (const auto& entry : member(root, list, Kind::Array).arr_val) {
            member(entry, "type", Kind::String);
            if (const auto& severity = member(entry, "severity", Kind::String).str_val;
                severity != "error" && severity != "warning")
                throw std::runtime_error("Unknown severity '" + severity + "' in KiCad DRC JSON.");
            for (const auto& item : member(entry, "items", Kind::Array).arr_val) {
                member(item, "description", Kind::String);
                const auto& pos = member(item, "pos", Kind::Object);
                member(pos, "x", Kind::Number);
                member(pos, "y", Kind::Number);
            }
        }
    }
    // KiCad gives an empty list for a check that the project ignores.
    for (const auto& check : member(root, "ignored_checks", Kind::Array).arr_val)
        if (member(check, "key", Kind::String).str_val == "unconnected_items")
            throw std::runtime_error("The project ignores 'unconnected_items', so KiCad does not count the open "
                                     "connections. Set its severity to error or warning.");
}

// KiCad counts each severity in the limit of a type, so a list that is full of warnings can hide an error.
std::string cut_error_list(const DrcJson& root) {
    std::map<std::string, int> listed;
    for (const auto& v : field(root, "violations")->arr_val)
        if (const auto& type = field(v, "type")->str_val; ++listed[type] >= kMaxListedOfType)
            return "KiCad lists " + std::to_string(kMaxListedOfType) + " findings of the type '" + type +
                   "' and can cut a longer list, so the count is not known";
    return {};
}

using ViolationSig = std::tuple<std::string, std::string, std::vector<std::pair<long long, long long>>>;

ViolationSig make_violation_sig(const DrcJson& v) {
    std::string type = field(v, "type") ? field(v, "type")->str_val : "";
    std::string sev = field(v, "severity") ? field(v, "severity")->str_val : "";
    std::vector<std::pair<long long, long long>> pts;
    if (const auto* items = field(v, "items"); items && items->kind == DrcJson::Kind::Array) {
        for (const auto& item : items->arr_val) {
            if (const auto* pos = field(item, "pos")) {
                const double x = field(*pos, "x") ? field(*pos, "x")->num_val : 0.0;
                const double y = field(*pos, "y") ? field(*pos, "y")->num_val : 0.0;
                pts.emplace_back(static_cast<long long>(std::llround(x * 100.0)),
                                 static_cast<long long>(std::llround(y * 100.0)));
            }
        }
    }
    std::sort(pts.begin(), pts.end());
    return {std::move(type), std::move(sev), std::move(pts)};
}

std::multiset<ViolationSig> collect_drc_sigs(const DrcJson& root) {
    std::multiset<ViolationSig> out;
    if (const auto* viols = field(root, "violations"); viols && viols->kind == DrcJson::Kind::Array) {
        for (const auto& v : viols->arr_val) out.insert(make_violation_sig(v));
    }
    return out;
}

DrcJson run_kicad_drc_once(const fs::path& program, const ScratchDir& scratch, const std::string& tag,
                           const std::string& pcb_text, const NativePlanInputs& inputs, bool save_board,
                           const std::function<bool()>& cancel, std::string* saved_pcb_out) {
    const fs::path pcb_path = scratch.dir / (tag + ".kicad_pcb");
    const fs::path drc_path = scratch.dir / (tag + ".drc.json");
    write_text_file(pcb_path, pcb_text);
    if (!inputs.project.empty()) write_text_file(scratch.dir / (tag + ".kicad_pro"), inputs.project);
    if (!inputs.dru_text.empty()) write_text_file(scratch.dir / (tag + ".kicad_dru"), inputs.dru_text);

    std::vector<fs::path> args{program, "pcb", "drc", "--refill-zones"};
    if (save_board) args.emplace_back("--save-board");
    args.insert(args.end(), {"--format", "json", "--units", "mm", "--severity-all", "--output", drc_path, pcb_path});
    const ProcResult pr = run_kicad_process(program, args, scratch.dir, tag, std::chrono::seconds(300), cancel);
    if (pr.code != 0) {
        std::string msg = "kicad-cli pcb drc failed (exit " + std::to_string(pr.code) + ")";
        const std::string detail = trim_ascii(pr.err.empty() ? pr.out : pr.err);
        if (!detail.empty()) msg += ": " + detail;
        throw std::runtime_error(msg);
    }
    if (saved_pcb_out && save_board) *saved_pcb_out = read_text_file(pcb_path);
    DrcJson root;
    std::string error;
    if (!detail::StrictJsonParser(read_text_file(drc_path)).parse(root, error))
        throw std::runtime_error("Invalid KiCad DRC JSON: " + error);
    const auto* version = field(root, "kicad_version");
    if (!version || !is_supported_kicad_version(version->str_val))
        throw std::runtime_error("Missing or unsupported kicad_version in KiCad DRC JSON.");
    check_drc_report(root);
    return root;
}

KiCadDrcSummary summarize_kicad_drc(const DrcJson& root, const std::multiset<ViolationSig>& baseline_sigs,
                                    const std::set<std::string>& skipped_set, const NetLabels& labels,
                                    std::string refilled_text) {
    KiCadDrcSummary sum;
    sum.refilled_pcb_text = std::move(refilled_text);
    sum.cut_errors = cut_error_list(root);
    if (const auto* kv = field(root, "kicad_version"); kv && kv->kind == DrcJson::Kind::String) sum.version = kv->str_val;

    if (const auto* unconn = field(root, "unconnected_items"); unconn && unconn->kind == DrcJson::Kind::Array) {
        if (unconn->arr_val.size() >= kMaxListedOpens)
            sum.cut_opens = "KiCad lists " + std::to_string(unconn->arr_val.size()) +
                            " open connections and can cut a longer list, so the count is not known";
        for (const auto& u : unconn->arr_val) {
            ++sum.unconnected_all;
            std::string net;
            if (const auto* items = field(u, "items"); items && items->kind == DrcJson::Kind::Array) {
                for (const auto& it : items->arr_val) {
                    if (const auto* desc = field(it, "description"); desc && desc->kind == DrcJson::Kind::String) {
                        const std::string n = extract_bracket_net(desc->str_val, labels);
                        if (!n.empty()) {
                            net = n;
                            break;
                        }
                    }
                }
            }
            if (!net.empty() && skipped_set.count(net)) continue;
            ++sum.unconnected_unskipped;
            ++sum.opens_by_net[net];
            if (!net.empty()) sum.open_nets.insert(net);
        }
    }

    std::multiset<ViolationSig> remaining_base = baseline_sigs;
    if (const auto* viols = field(root, "violations"); viols && viols->kind == DrcJson::Kind::Array) {
        for (const auto& v : viols->arr_val) {
            const ViolationSig sig = make_violation_sig(v);
            const auto it = remaining_base.find(sig);
            if (it != remaining_base.end()) {
                remaining_base.erase(it);
                continue;
            }
            const std::string sev = field(v, "severity") ? field(v, "severity")->str_val : "";
            if (sev != "error") continue;
            StageViolation sv;
            sv.type = field(v, "type") ? field(v, "type")->str_val : "kicad_drc";
            sv.layer = "*.Cu";
            if (const auto* items = field(v, "items"); items && items->kind == DrcJson::Kind::Array) {
                for (const auto& item : items->arr_val) {
                    if (const auto* desc = field(item, "description"); desc && desc->kind == DrcJson::Kind::String) {
                        const std::string n = extract_bracket_net(desc->str_val, labels);
                        if (!n.empty()) {
                            if (sv.net.empty()) sv.net = n;
                            else if (sv.other.empty() && n != sv.net) sv.other = n;
                            sum.error_nets.insert(n);
                        }
                        if (sv.layer == "*.Cu") sv.layer = extract_desc_layer(desc->str_val);
                    }
                    if (sv.where.x == 0.0 && sv.where.y == 0.0) {
                        if (const auto* pos = field(item, "pos")) {
                            const double x_mm = field(*pos, "x") ? field(*pos, "x")->num_val : 0.0;
                            const double y_mm = field(*pos, "y") ? field(*pos, "y")->num_val : 0.0;
                            sv.where = flip(Vec2{x_mm * 1000.0, y_mm * 1000.0});
                        }
                    }
                }
            }
            sum.new_errors.push_back(std::move(sv));
        }
    }
    return sum;
}

struct OpenZoneRef {
    int layer_idx = -1;
    std::string layer_name;
    Shape area_dsn;
    Box bbox_dsn;
};

std::vector<OpenZoneRef> find_open_pour_zones(const KiCadPcb& pcb, const Board& board,
                                              const std::set<std::string>& open_nets) {
    std::vector<OpenZoneRef> out;
    const auto copper_layers = pcb.copper_layer_names();
    auto layer_matches = [](const std::vector<std::string>& names, const std::string& layer) {
        return std::any_of(names.begin(), names.end(), [&](const std::string& n) {
            return n == layer || n == "*.Cu" || (n == "F&B.Cu" && (layer == "F.Cu" || layer == "B.Cu"));
        });
    };
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || z.net_name.empty() || !open_nets.count(z.net_name) || z.outline_um.size() < 3) continue;
        std::vector<Vec2> outline_dsn;
        outline_dsn.reserve(z.outline_um.size());
        for (const Vec2& pt : z.outline_um) outline_dsn.push_back(flip(pt));
        std::vector<std::vector<Vec2>> holes_dsn;
        for (const auto& hole : z.cutouts_um) {
            std::vector<Vec2> hd;
            hd.reserve(hole.size());
            for (const Vec2& pt : hole) hd.push_back(flip(pt));
            holes_dsn.push_back(std::move(hd));
        }
        Shape area = Shape::polygon(std::move(outline_dsn), std::move(holes_dsn));
        Box bb = area.bbox();
        for (std::size_t li = 0; li < copper_layers.size() && li < board.layers.size(); ++li) {
            if (!layer_matches(z.layers, copper_layers[li])) continue;
            out.push_back({static_cast<int>(li), board.layers[li].name, area, bb});
        }
    }
    return out;
}

std::vector<std::string> find_repair_nets(const PlanStageContext& ctx, const Names& keep,
                                          const std::vector<OpenZoneRef>& open_zones,
                                          const std::set<std::string>& error_nets) {
    std::set<std::string> names;
    for (const std::string& en : error_nets) {
        const int ni = ctx.board.net_index(en);
        if (ni < 0 || keep.count(en)) continue;
        if (static_cast<std::size_t>(ni) < ctx.result.nets.size() &&
            (!ctx.result.nets[ni].wires.empty() || !ctx.result.nets[ni].vias.empty())) {
            names.insert(en);
        }
    }
    for (std::size_t ni = 0; ni < ctx.result.nets.size() && ni < ctx.board.nets.size(); ++ni) {
        const std::string& net_name = ctx.board.nets[ni].name;
        if (keep.count(net_name)) continue;
        const auto& nr = ctx.result.nets[ni];
        if (nr.wires.empty()) continue;
        bool hits = false;
        for (const auto& w : nr.wires) {
            for (const auto& oz : open_zones) {
                if (w.layer != oz.layer_idx) continue;
                for (std::size_t k = 1; k < w.pts.size() && !hits; ++k) {
                    const Shape cap = Shape::capsule(w.pts[k - 1], w.pts[k], w.width * 0.5);
                    if (cap.bbox().x1 < oz.bbox_dsn.x0 || cap.bbox().x0 > oz.bbox_dsn.x1 ||
                        cap.bbox().y1 < oz.bbox_dsn.y0 || cap.bbox().y0 > oz.bbox_dsn.y1)
                        continue;
                    if (dist_shape_shape(cap, oz.area_dsn) <= 0.0) hits = true;
                }
                if (hits) break;
            }
            if (hits) break;
        }
        if (hits) names.insert(net_name);
    }
    return {names.begin(), names.end()};
}

std::vector<Keepout> build_pour_repair_wire_keepouts(const PlanStageContext& ctx,
                                                     const std::vector<std::string>& repair_nets,
                                                     const std::vector<OpenZoneRef>& open_zones) {
    std::vector<Keepout> kos;
    double via_dia = 600.0;
    for (const auto& vp : ctx.board.vias) via_dia = std::max(via_dia, vp.diameter);
    const double pad_guard = std::max(via_dia + 500.0, 900.0);

    for (const std::string& net_name : repair_nets) {
        const int ni = ctx.board.net_index(net_name);
        if (ni < 0 || static_cast<std::size_t>(ni) >= ctx.result.nets.size()) continue;
        const auto& nr = ctx.result.nets[ni];
        std::vector<Vec2> own_pads;
        for (int pi : ctx.board.nets[ni].pads) own_pads.push_back(ctx.board.pads[pi].pos);

        for (const auto& w : nr.wires) {
            for (const auto& oz : open_zones) {
                if (w.layer != oz.layer_idx) continue;
                for (std::size_t k = 1; k < w.pts.size(); ++k) {
                    const Vec2 a = w.pts[k - 1];
                    const Vec2 b = w.pts[k];
                    const double seg_len = norm(b - a);
                    if (seg_len < 100.0) continue;
                    const Shape cap = Shape::capsule(a, b, w.width * 0.5);
                    if (dist_shape_shape(cap, oz.area_dsn) > 0.0) continue;
                    // Sample interior points along the cutting segment far from own pads and add thin wire keepouts.
                    const int steps = std::clamp(static_cast<int>(std::ceil(seg_len / 500.0)), 2, 16);
                    for (int s = 1; s < steps; ++s) {
                        const double t = static_cast<double>(s) / static_cast<double>(steps);
                        const Vec2 pt = a + (b - a) * t;
                        if (dist_point_shape(pt, oz.area_dsn) > 0.0) continue;
                        bool near_pad = false;
                        for (const Vec2& pp : own_pads) {
                            if (norm(pt - pp) < pad_guard) {
                                near_pad = true;
                                break;
                            }
                        }
                        if (near_pad) continue;
                        const double half = std::max(w.width, 250.0);
                        kos.push_back({Keepout::Kind::Wire, w.layer,
                                       Shape::rect(pt.x - half, pt.y - half, pt.x + half, pt.y + half)});
                    }
                }
            }
        }
    }
    return kos;
}

}  // namespace

std::string card::invoke(const fs::path& scratch, std::vector<fs::path> args) {
    const auto tool = resolve_kicad_cli(args.front().string());
    if (tool.empty()) throw std::runtime_error("Missing local tool");
    args.front() = tool;
    static std::atomic<std::uint64_t> next_tag{0};
    const auto tag = "card-" + std::to_string(++next_tag);
    auto result = run_kicad_process(tool, args, scratch, tag, std::chrono::seconds(180), {});
    std::error_code ignored;
    fs::remove(scratch / (tag + ".stdout"), ignored);
    fs::remove(scratch / (tag + ".stderr"), ignored);
    // KiCad can exit with code zero if it cannot read the schematic.
    if (result.code != 0 || !result.err.empty()) throw std::runtime_error("Incomplete local check");
    return std::move(result.out);
}

bool clean_swap_drc(const NativePlanInputs& inputs, const std::string& text, const std::function<bool()>& cancel) {
    const auto program = resolve_kicad_cli("kicad-cli");
    if (program.empty()) throw std::runtime_error("Cannot find KiCad for the swap check.");
    ScratchDir scratch;
    const auto report = run_kicad_drc_once(program, scratch, "swap", text, inputs, false, cancel, nullptr);
    return field(report, "violations")->arr_val.empty() && field(report, "unconnected_items")->arr_val.empty();
}

std::size_t new_placement_violations(const NativePlanInputs& reference, const std::string& candidate,
                                     PlacementConnectivity* connectivity) {
    const auto program = resolve_kicad_cli("kicad-cli");
    if (program.empty()) throw std::runtime_error("Cannot find KiCad 10.0.9 for the placement check.");
    ScratchDir scratch;
    // Keep the full reported position and item identity. One old finding can
    // cancel only one identical finding. Open connections are a separate list.
    using Item = std::tuple<std::string, std::string, double, double>;
    using Finding = std::tuple<std::string, std::string, std::string, std::vector<Item>>;
    auto findings = [&](const std::string& tag, const std::string& text) {
        const auto report = run_kicad_drc_once(program, scratch, tag, text, reference, false, {}, nullptr);
        if (auto reason = cut_error_list(report); !reason.empty()) throw std::runtime_error(reason);
        if (connectivity && tag == "candidate") {
            auto summary = summarize_kicad_drc(report, {}, {}, net_labels(connectivity->board), {});
            if (!summary.cut_opens.empty()) throw std::runtime_error(summary.cut_opens);
            if (summary.opens_by_net.contains("")) throw std::runtime_error("Unknown open net in KiCad report");
            connectivity->opens = std::move(summary.opens_by_net);
        }
        std::multiset<Finding> result;
        for (const auto& v : field(report, "violations")->arr_val) {
            std::vector<Item> items;
            for (const auto& item : field(v, "items")->arr_val) {
                const auto& pos = *field(item, "pos");
                const auto* uuid = field(item, "uuid");
                items.emplace_back(uuid ? uuid->str_val : "", field(item, "description")->str_val,
                                   field(pos, "x")->num_val, field(pos, "y")->num_val);
            }
            std::sort(items.begin(), items.end());
            result.emplace(field(v, "type")->str_val, field(v, "severity")->str_val,
                           v.obj_val.at("description").str_val, std::move(items));
        }
        return result;
    };
    auto baseline = findings("reference", reference.pcb.raw_text);
    std::size_t added = 0;
    for (const auto& finding : findings("candidate", candidate)) {
        if (auto it = baseline.find(finding); it != baseline.end()) baseline.erase(it);
        else ++added;
    }
    return added;
}
detail::PourCheck check_pour_connections(const Board& board, const NativePlanInputs& inputs,
                                         const std::string& command, const std::string& text,
                                         const std::function<bool()>& cancel) {
    const auto program = resolve_kicad_cli(command);
    if (program.empty()) throw std::runtime_error("Cannot find KiCad 10.0.9 for the pour check.");
    ScratchDir scratch;
    std::string saved;
    const auto drc = run_kicad_drc_once(program, scratch, "pours", text, inputs, true, cancel, &saved);
    auto summary = summarize_kicad_drc(drc, {}, {}, net_labels(board), std::move(saved));
    if (!summary.cut_opens.empty()) throw std::runtime_error(summary.cut_opens);
    if (summary.opens_by_net.contains("")) throw std::runtime_error("KiCad lists an open connection without a known net.");
    return {std::move(summary.refilled_pcb_text), std::move(summary.opens_by_net), summary.version};
}

LayerDrc check_layer_copy(const NativePlanInputs& inputs, const std::string& command, const std::string& text) {
    const auto program = resolve_kicad_cli(command);
    if (program.empty()) throw std::runtime_error("Cannot find KiCad 10.0.9 for the layer check.");
    ScratchDir scratch;
    const auto drc = run_kicad_drc_once(program, scratch, "layers", text, inputs, false, {}, nullptr);
    const auto opens = field(drc, "unconnected_items")->arr_val.size();
    if (opens >= kMaxListedOpens || !cut_error_list(drc).empty())
        throw std::runtime_error("KiCad can omit findings at the report limit.");
    return {field(drc, "kicad_version")->str_val, static_cast<int>(field(drc, "violations")->arr_val.size()),
            static_cast<int>(opens)};
}

void verify_native_refill(const VerifyStageParams& params, PlanStageContext& ctx, const NativePlanInputs& inputs,
                          const std::string& kicad_cli_command, const Names& keep, std::string& text,
                          PlanStageOutcome& out, bool allow_repair) {
    const fs::path program = resolve_kicad_cli(kicad_cli_command);
    if (program.empty()) {
        out.ok = false;
        out.error = "Cannot find KiCad command '" + kicad_cli_command +
                    "'. Install KiCad 10.0.9 or put kicad-cli on PATH.";
        return;
    }

    ScratchDir scratch;
    // 1. Check the KiCad version and record it in the report.
    const ProcResult ver_res =
        run_kicad_process(program, {program, "version"}, scratch.dir, "version", std::chrono::seconds(30),
                          ctx.options.cancel);
    if (ver_res.code != 0) {
        out.ok = false;
        out.error = "kicad-cli version failed (exit " + std::to_string(ver_res.code) + ").";
        return;
    }
    const std::string version = trim_ascii(ver_res.out);
    if (!version.empty()) out.checker_versions["kicad-cli"] = version;
    if (!is_supported_kicad_version(version)) {
        out.ok = false;
        out.error = "Unsupported KiCad version '" + version + "': refill_zones requires KiCad 10.0.9.";
        return;
    }

    // 2. Measure pre-existing violations on the input board once so we report only new errors.
    const DrcJson base_drc =
        run_kicad_drc_once(program, scratch, "baseline", inputs.pcb.raw_text, inputs, false, ctx.options.cancel, nullptr);
    const auto baseline_sigs = collect_drc_sigs(base_drc);
    std::string cut_baseline = cut_error_list(base_drc);
    if (!cut_baseline.empty()) cut_baseline = "for the input board, " + cut_baseline;
    const std::set<std::string> skipped_set(ctx.skipped.begin(), ctx.skipped.end());
    const NetLabels labels = net_labels(ctx.board);

    auto evaluate = [&](const std::string& tag, const std::string& board_text) -> KiCadDrcSummary {
        std::string saved;
        const DrcJson drc = run_kicad_drc_once(program, scratch, tag, board_text, inputs, true, ctx.options.cancel, &saved);
        return summarize_kicad_drc(drc, baseline_sigs, skipped_set, labels, std::move(saved));
    };

    const StageMetrics base_metrics = compute_stage_metrics(ctx.board, ctx.result, ctx.options, nullptr, ctx.skipped);
    // The reason that KiCad's lists cannot prove a pass. Empty if they are complete.
    auto cut = [&](const KiCadDrcSummary& s) {
        if (!s.cut_opens.empty() || !params.require_zero_drc) return s.cut_opens;
        return s.cut_errors.empty() ? cut_baseline : s.cut_errors;
    };
    auto passes = [&](const KiCadDrcSummary& s, int internal_drc) -> bool {
        if (!cut(s).empty()) return false;
        if (params.require_zero_drc && (!s.new_errors.empty() || internal_drc > 0)) return false;
        const int total_conn = base_metrics.connections;
        const int routed = std::max(0, total_conn - s.unconnected_unskipped);
        const double ratio = (total_conn > 0) ? (static_cast<double>(routed) / total_conn) : 1.0;
        return ratio + 1e-12 >= params.min_routed_ratio;
    };

    // 3. Refill zones and check the current candidate board.
    KiCadDrcSummary initial = evaluate("check0", text);
    if (!initial.version.empty()) out.checker_versions["kicad-cli"] = initial.version;
    const int initial_internal_drc = static_cast<int>(verify_routes(ctx.board, ctx.result, ctx.options).size());
    if (passes(initial, initial_internal_drc)) {
        text = std::move(initial.refilled_pcb_text);
        if (!ctx.options.skip_nets.empty()) out.pour_check = {text, std::move(initial.opens_by_net), initial.version};
        out.ok = true;
        out.unrouted_override = initial.unconnected_unskipped;
        out.drc_violations_override = static_cast<int>(initial.new_errors.size());
        std::ostringstream note;
        note << "verified with KiCad " << out.checker_versions["kicad-cli"] << " zone refill: "
             << initial.new_errors.size() << " new DRC errors, " << initial.unconnected_unskipped << " open";
        out.note = note.str();
        return;
    }

    if (const std::string why = cut(initial); !why.empty()) {
        // A repair cannot show that it helps. Give no count, so that the report does not use a limit as a count.
        out.ok = false;
        out.error = "KiCad " + out.checker_versions["kicad-cli"] + " zone refill check failed: " + why + ".";
        out.note = out.error;
        out.violations = std::move(initial.new_errors);
        return;
    }

    // 4. Bounded repair (at most 2 rounds) when the post-refill check fails.
    const KiCadPcb refilled_pcb = read_kicad_pcb(initial.refilled_pcb_text);
    const auto open_zones = find_open_pour_zones(refilled_pcb, ctx.board, initial.open_nets);
    const auto repair_nets = find_repair_nets(ctx, keep, open_zones, initial.error_nets);
    const InputCopper input_copper(inputs.pcb);
    int rounds_tried = 0;

    if (allow_repair && !repair_nets.empty() && ctx.board.layers.size() > 1) {
        const std::set<std::string> repair_set(repair_nets.begin(), repair_nets.end());
        BypassCopper held;
        for (std::size_t ni = 0; ni < ctx.result.nets.size() && ni < ctx.board.nets.size(); ++ni) {
            if (repair_set.count(ctx.board.nets[ni].name)) continue;
            const int net = static_cast<int>(ni);
            for (const auto& w : ctx.result.nets[ni].wires) held.wires.push_back({net, w.layer, w.width, w.pts, true});
            for (const auto& v : ctx.result.nets[ni].vias) {
                FixedVia fv;
                fv.net = net;
                fv.padstack = v.padstack;
                fv.pos = v.pos;
                fv.locked = true;
                held.vias.push_back(fv);
            }
        }

        for (int round = 1; round <= 2; ++round) {
            Board repair_board = detail::board_with_held(ctx.board, held);
            RouterOptions repair_opt = detail::reserve_options(ctx.options, repair_nets);
            repair_opt.cleanup = false;  // Keep vias that move a track off a divided pour layer.
            repair_opt.max_iterations = std::min(repair_opt.max_iterations, 15);
            if (repair_opt.max_expansions == 0 || repair_opt.max_expansions > 2'000'000LL)
                repair_opt.max_expansions = 2'000'000LL;
            for (const auto& oz : open_zones) {
                auto it = std::find_if(repair_opt.layer_cost_multipliers.begin(),
                                       repair_opt.layer_cost_multipliers.end(),
                                       [&](const LayerCostOverride& lc) { return lc.layer_name == oz.layer_name; });
                if (it != repair_opt.layer_cost_multipliers.end()) {
                    it->multiplier = std::max(it->multiplier, 25.0);
                } else {
                    repair_opt.layer_cost_multipliers.push_back({oz.layer_name, 25.0});
                }
            }
            if (round == 2) {
                const auto kos = build_pour_repair_wire_keepouts(ctx, repair_nets, open_zones);
                if (kos.empty()) break;
                repair_board.keepouts.insert(repair_board.keepouts.end(), kos.begin(), kos.end());
            }

            rounds_tried = round;
            const RouteResult rerouted = route_board(repair_board, repair_opt);
            out.expansions += rerouted.expansions;
            out.searches += rerouted.searches;
            out.stopped_early |= rerouted.stopped_early;

            RouteResult cand_result = ctx.result;
            bool lost_connection = false;
            for (const std::string& net_name : repair_nets) {
                const int ni = ctx.board.net_index(net_name);
                if (ni < 0) continue;
                const auto& old_net = ctx.result.nets.at(ni);
                const auto& new_net = rerouted.nets.at(ni);
                if (new_net.connections_routed < old_net.connections_routed) {
                    lost_connection = true;
                    break;
                }
                cand_result.nets[ni] = new_net;
            }
            if (lost_connection) continue;
            const int cand_internal_drc = static_cast<int>(verify_routes(ctx.board, cand_result, ctx.options).size());
            if (cand_internal_drc > initial_internal_drc) continue;

            PlanStageContext cand_ctx{ctx.board, ctx.options, cand_result, ctx.has_routed, ctx.stage_index, ctx.skipped};
            const std::string cand_pcb_text = export_tracks(cand_ctx, read_kicad_pcb(text), input_copper, keep);
            KiCadDrcSummary cand_sum = evaluate("repair" + std::to_string(round), cand_pcb_text);
            if (passes(cand_sum, cand_internal_drc)) {
                ctx.result = std::move(cand_result);
                text = std::move(cand_sum.refilled_pcb_text);
                if (!ctx.options.skip_nets.empty()) out.pour_check = {text, std::move(cand_sum.opens_by_net), cand_sum.version};
                out.ok = true;
                out.unrouted_override = cand_sum.unconnected_unskipped;
                out.drc_violations_override = static_cast<int>(cand_sum.new_errors.size());
                std::ostringstream note;
                note << "verified with KiCad " << out.checker_versions["kicad-cli"] << " zone refill (repaired in "
                     << round << (round == 1 ? " round" : " rounds") << "): " << cand_sum.new_errors.size()
                     << " new DRC errors, " << cand_sum.unconnected_unskipped << " open";
                out.note = note.str();
                return;
            }
        }
    }

    // 5. Repair did not clear the failure: keep the pre-repair board untouched and report KiCad's counts.
    out.ok = false;
    out.pour_check = {std::move(initial.refilled_pcb_text), std::move(initial.opens_by_net), initial.version};
    out.unrouted_override = initial.unconnected_unskipped;
    out.drc_violations_override = static_cast<int>(initial.new_errors.size());
    out.violations = std::move(initial.new_errors);
    std::ostringstream err;
    err << "KiCad " << out.checker_versions["kicad-cli"] << " zone refill check failed ("
        << out.violations.size() << " new DRC errors, " << initial.unconnected_unskipped
        << " open); repair failed after " << rounds_tried << (rounds_tried == 1 ? " round" : " rounds");
    out.error = err.str();
    out.note = err.str();
}

}  // namespace kr

namespace kr {
namespace {

// The KiCad 11 QA projects store direction in the schematic.
// The board supplies net membership and optional terminal pad IDs.
// Check both sources before you use the path.
void chain_check(bool ok, const std::string& message) {
    if (!ok) throw std::invalid_argument(message);
}

const KiCadSExpr& unique_field(const KiCadSExpr& parent, std::string_view key, std::size_t size = 0) {
    const auto hits = parent.find_all(key);
    chain_check(hits.size() == 1 && (!size || hits.front()->size() == size),
                "missing, duplicate or malformed " + std::string(key));
    return *hits.front();
}

// Keep the project bytes. Identify each constraint that the path cannot carry.
void project_losses(const detail::JsonValue& value, const std::string& key, std::vector<std::string>& losses) {
    if (!value.obj_val.empty()) {
        for (const auto& [name, field] : value.obj_val) project_losses(field, key + "." + name, losses);
    } else if (!value.arr_val.empty()) {
        for (std::size_t i = 0; i < value.arr_val.size(); ++i)
            project_losses(value.arr_val[i], key + "[" + std::to_string(i) + "]", losses);
    } else {
        losses.push_back(key + " retained in project only");
    }
}

struct ChainSource {
    KiCadSExpr sch, pcb;
    KiCadPcb pins;
    std::map<std::string, std::string> classes;
    std::map<std::string, std::string> pad_ids;
    std::map<std::string, std::pair<std::string, std::string>> terminals;
    const KiCadSExpr* property = nullptr;
    bool rc1 = false;

    explicit ChainSource(const NativeChainFiles& files, std::vector<std::string>& losses)
        : sch(parse_kicad_sexpr(files.schematic)), pcb(parse_kicad_sexpr(files.board)) {
        const auto& sv = unique_field(sch, "version", 2);
        const auto& bv = unique_field(pcb, "version", 2);
        rc1 = sv.atom_at(1) == "20261130";
        chain_check(sch.head() == "kicad_sch" && pcb.head() == "kicad_pcb" &&
                    !sv.items[1].quoted && !bv.items[1].quoted && (rc1 || sv.atom_at(1) == "20260722") &&
                    (bv.atom_at(1) == "20260624" || bv.atom_at(1) == "20261031"),
                    "unassessed native chain format version");
        for (const auto* p : pcb.find_all("property")) {
            if (p->atom_at(1) != "hyperroute.xsignal_config") continue;
            chain_check(!property && p->size() == 3, "duplicate or invalid chain property");
            property = p;
        }
        for (const auto* part : pcb.find_all("footprint")) {
            auto& fp = pins.footprints.emplace_back();
            for (const auto* prop : part->find_all("property")) {
                if (prop->atom_at(1) != "Reference") continue;
                chain_check(fp.reference.empty(), "duplicate Reference");
                fp.reference = prop->atom_at(2);
            }
            for (const auto* item : part->find_all("pad")) {
                // Count all pads. An unused pin can change the type of a part.
                auto& pad = fp.pads.emplace_back();
                pad.footprint_ref = fp.reference;
                pad.pad_number = item->atom_at(1);
                if (item->find("net")) pad.net_name = unique_field(*item, "net", 2).atom_at(1);
                if (item->find("uuid")) {
                    const auto& id = unique_field(*item, "uuid", 2).atom_at(1);
                    chain_check(!id.empty() && pad_ids.emplace(id, fp.reference + "-" + pad.pad_number).second,
                                "empty or duplicate pad ID");
                }
            }
        }
        if (const auto* list = pcb.find("net_chains")) {
            for (const auto* record : list->find_all("net_chain")) {
                const auto ends = record->find_all("terminal_pad");
                if (ends.empty()) continue;
                const auto& name = unique_field(*record, "name", 2).atom_at(1);
                chain_check(ends.size() == 2 && ends[0]->size() == 2 && ends[1]->size() == 2,
                            name + ": expected two terminal pads");
                const auto& from = ends[0]->atom_at(1);
                const auto& to = ends[1]->atom_at(1);
                chain_check(from != to && pad_ids.contains(from) && pad_ids.contains(to),
                            name + ": missing or repeated terminal pad");
                terminals.emplace(name, std::pair{from, to});
            }
        }
        if (files.project.empty()) return;
        detail::JsonValue root;
        std::string error;
        if (!detail::StrictJsonParser(files.project).parse(root, error)) throw std::invalid_argument(error);
        using Kind = detail::JsonValue::Kind;
        chain_check(root.kind == Kind::Object, "expected project object");
        if (root.obj_val.contains("tuning_profiles"))
            project_losses(root.obj_val.at("tuning_profiles"), "tuning_profiles", losses);
        if (!root.obj_val.contains("net_settings")) return;
        chain_check(root.obj_val.at("net_settings").kind == Kind::Object, "invalid net_settings");
        const auto& settings = root.obj_val.at("net_settings").obj_val;
        if (auto it = settings.find("net_chain_netclasses"); it != settings.end()) {
            chain_check(it->second.kind == Kind::Object, "invalid net_chain_netclasses");
            for (const auto& [name, cls] : it->second.obj_val) {
                chain_check(cls.kind == Kind::String, "invalid chain class");
                classes.emplace(name, cls.str_val);
            }
        }
        if (settings.contains("net_chain_classes") && (settings.at("net_chain_classes").kind != Kind::Object ||
            !settings.at("net_chain_classes").obj_val.empty()))
            project_losses(settings.at("net_chain_classes"), "net_settings.net_chain_classes", losses);
    }
};

void preserve_extras(const KiCadSExpr& record, std::size_t start, std::initializer_list<std::string_view> keys,
                     const std::string& text, std::vector<std::string>& losses) {
    for (std::size_t i = start; i < record.size(); ++i) {
        const auto& field = record.items[i];
        if (std::find(keys.begin(), keys.end(), field.head()) == keys.end())
            losses.push_back("source only: " + text.substr(field.byte_start, field.byte_end - field.byte_start));
    }
}

using Members = std::map<std::string, std::vector<std::string>>;

Members board_members(const ChainSource& src, NativeChainExchange& out) {
    Members members;
    if (!src.pcb.find("net_chains")) return members;
    const auto& list = unique_field(src.pcb, "net_chains");
    preserve_extras(list, 1, {"net_chain"}, out.files.board, out.losses);
    for (const auto* record : list.find_all("net_chain")) {
        preserve_extras(*record, 1, {"name", "members", "terminal_pad"}, out.files.board, out.losses);
        const auto& name = unique_field(*record, "name", 2).atom_at(1);
        chain_check(!name.empty() && !members.contains(name), "empty or duplicate board chain ID");
        const auto& nets = unique_field(*record, "members");
        preserve_extras(nets, 1, {"net"}, out.files.board, out.losses);
        auto& group = members[name];
        for (const auto* net : nets.find_all("net")) {
            chain_check(net->size() == 2, "invalid board chain member");
            group.push_back(net->atom_at(1));
        }
        std::sort(group.begin(), group.end());
    }
    return members;
}

void check_chain_metadata(ChainSource& src, XSignalSpec& path) {
    if (auto it = src.terminals.find(path.name); it != src.terminals.end()) {
        const auto& [from, to] = it->second;
        chain_check(src.pad_ids.at(from) == path.start_pin && src.pad_ids.at(to) == path.end_pin,
                    path.name + ": terminal pads disagree with path direction");
    }
    if (auto node = src.classes.extract(path.name)) {
        chain_check(path.class_name.empty() || path.class_name == node.mapped(), "conflicting project chain class");
        path.class_name = node.mapped();
    }
}

void record_sidecar_fields(const XSignalConfig& paths, std::vector<std::string>& losses) {
    for (const auto& group : paths.groups) {
        auto field = [&](const std::string& key) { losses.push_back(group.name + ": group." + key + " requires sidecar"); };
        field("xsignal_names");
        if (!group.class_name.empty()) field("class_name");
        if (group.target_length_mm) field("target_length_mm");
        if (group.target_delay_ps) field("target_delay_ps");
        if (group.tolerance_mm) field("tolerance_mm");
        if (group.tolerance_ps) field("tolerance_ps");
        if (group.intra_pair_skew_mm) field("intra_pair_skew_mm");
        if (group.intra_pair_skew_ps) field("intra_pair_skew_ps");
        if (group.time_matching) field("time_matching");
    }
    if (!paths.discoveries.empty()) losses.push_back("discovery specifications require sidecar");
    for (const auto& path : paths.xsignals) {
        auto field = [&](const std::string& key) { losses.push_back(path.name + ": " + key + " requires sidecar"); };
        if (!path.group_name.empty()) field("group_name");
        if (!path.diff_pair_name.empty()) field("diff_pair_name");
        if (!path.mate_xsignal.empty()) field("mate_xsignal");
        if (path.polarity != XSignalPolarity::SingleEnded) field("polarity");
        if (path.require_declared_delays) field("require_declared_delays");
        if (path.start_package_delay_ps) field("start_package_delay_ps");
        if (path.end_package_delay_ps) field("end_package_delay_ps");
        const auto& budget = path.budget;
        if (budget.min_length_mm) field("budget.min_length_mm");
        if (budget.max_length_mm) field("budget.max_length_mm");
        if (budget.min_delay_ps) field("budget.min_delay_ps");
        if (budget.max_delay_ps) field("budget.max_delay_ps");
        if (budget.group_tolerance_mm) field("budget.group_tolerance_mm");
        if (budget.group_tolerance_ps) field("budget.group_tolerance_ps");
        if (budget.intra_pair_skew_mm) field("budget.intra_pair_skew_mm");
        if (budget.intra_pair_skew_ps) field("budget.intra_pair_skew_ps");
        for (const auto& hop : path.series_components)
            if (hop.propagation_delay_ps) field(hop.ref + ".propagation_delay_ps");
    }
}

}  // namespace

NativeChainExchange read_native_chains(const NativeChainFiles& files) {
    NativeChainExchange out;
    out.files = files;
    try {
        ChainSource src(files, out.losses);
        auto members = board_members(src, out);
        std::vector<std::string> errors;
        XSignalConfig paths;
        const auto& recovery = src.property ? src.property->atom_at(2) : files.sidecar;
        chain_check(!src.property || (!recovery.empty() && (files.sidecar.empty() || files.sidecar == recovery)),
                    "conflicting chain recovery records");
        if (!recovery.empty()) {
            if (!parse_xsignal_config_json(recovery, paths, errors)) throw std::invalid_argument(errors.front());
            chain_check(serialize_xsignal_config_json(paths) == recovery, "noncanonical or unknown recovery fields");
        }
        // RC1 sch upgrade drops the older from/to records even on the
        // untouched QA fixture. Recover only with independent direction
        // evidence, and still check every net and passive against the PCB.
        if (!src.sch.find("net_chain") && !members.empty()) {
            chain_check(src.rc1 && !paths.xsignals.empty(), "missing chain direction");
            out.losses.push_back("schematic direction absent, recovered from property or sidecar");
            for (auto& path : paths.xsignals) {
                auto group = members.extract(path.name);
                chain_check(!group.empty(), "missing native board chain");
                check_chain_metadata(src, path);
                path = resolve_signal_chain(src.pins, path, group.mapped());
            }
            chain_check(members.empty() && src.classes.empty(), "orphan chain records");
            out.paths = std::move(paths);
            record_sidecar_fields(out.paths, out.losses);
            return out;
        }
        std::map<std::string, XSignalSpec> saved;
        for (const auto& path : paths.xsignals) saved.emplace(path.name, path);
        paths.xsignals.clear();
        for (const auto* record : src.sch.find_all("net_chain")) {
            preserve_extras(*record, 2, {"from", "to", "nets", "net_class"}, files.schematic, out.losses);
            XSignalSpec path;
            path.name = record->atom_at(1);
            auto pin = [&](const char* field) {
                const auto& node = unique_field(*record, field, 3);
                const auto& ref = node.atom_at(1);
                const auto& number = node.atom_at(2);
                // Check both fields before a hyphen can hide a different pin boundary.
                chain_check(!ref.empty() && !number.empty() && std::ranges::any_of(src.pins.footprints, [&](const auto& fp) {
                    return fp.reference == ref && std::ranges::any_of(fp.pads, [&](const auto& pad) {
                        return pad.pad_number == number;
                    });
                }), path.name + ": missing endpoint");
                return ref + "-" + number;
            };
            path.start_pin = pin("from");
            path.end_pin = pin("to");
            if (record->find("net_class")) path.class_name = unique_field(*record, "net_class", 2).atom_at(1);
            check_chain_metadata(src, path);
            const auto& nets = unique_field(*record, "nets");
            std::vector<std::string> names;
            for (std::size_t i = 1; i < nets.size(); ++i) names.push_back(nets.atom_at(i));
            std::sort(names.begin(), names.end());
            auto group = members.extract(path.name);
            chain_check(group && group.mapped() == names, path.name + ": duplicate ID or inconsistent membership");
            if (!recovery.empty()) {
                auto node = saved.extract(path.name);
                chain_check(node && node.mapped().start_pin == path.start_pin && node.mapped().end_pin == path.end_pin &&
                            node.mapped().class_name == path.class_name, path.name + ": stale sidecar");
                path = std::move(node.mapped());
            }
            paths.xsignals.push_back(resolve_signal_chain(src.pins, std::move(path), names));
        }
        chain_check(members.empty() && saved.empty() && src.classes.empty(), "orphan chain records");
        out.paths = std::move(paths);
        record_sidecar_fields(out.paths, out.losses);
    } catch (const std::exception& e) {
        out.error = e.what();
        out.losses.push_back(out.error);
    }
    return out;
}

NativeChainExchange write_native_chains(const NativeChainFiles& files, const XSignalConfig& paths, int target_major) {
    NativeChainExchange out;
    out.files = files;
    try {
        record_sidecar_fields(paths, out.losses);
        ChainSource src(files, out.losses);
        const auto original = read_native_chains(files);
        chain_check(original.ok(), original.error);
        bool unsupported = false;
        for (const auto& loss : original.losses) {
            if (!loss.starts_with("source only:")) continue;
            out.losses.push_back(loss);
            unsupported = true;
        }
        chain_check(!unsupported || target_major != 11, "refusing to overwrite unsupported chain fields");
        std::set<std::string> ids;
        std::string sch, pcb = "(net_chains";
        auto bound = paths;
        for (auto& path : bound.xsignals) {
            chain_check(!path.name.empty() && ids.insert(path.name).second, "empty or duplicate chain ID");
            check_chain_metadata(src, path);
            // Older named paths have explicit pins but no stored net list.
            // Bind those pins against the live table before writing membership.
            if (path.ordered_nets.empty()) {
                auto net_for = [&](const std::string& pin) {
                    std::string found;
                    for (const auto& fp : src.pins.footprints) {
                        for (const auto& pad : fp.pads) {
                            if (fp.reference + "-" + pad.pad_number != pin) continue;
                            chain_check(found.empty(), "ambiguous pin " + pin);
                            found = pad.net_name;
                        }
                    }
                    chain_check(!found.empty(), "missing pin " + pin);
                    return found;
                };
                path.ordered_nets.push_back(net_for(path.start_pin));
                for (const auto& hop : path.series_components)
                    path.ordered_nets.push_back(net_for(hop.ref + "-" + hop.out_pin));
            }
            path = resolve_signal_chain(src.pins, path, path.ordered_nets);
            if (target_major != 11) {
                if (src.terminals.contains(path.name))
                    out.losses.push_back(path.name + ": terminal_pad IDs remain in the source board");
                continue;
            }
            auto endpoint = [&](const std::string& id) -> std::string {
                for (const auto& fp : src.pins.footprints)
                    for (const auto& pad : fp.pads)
                        if (fp.reference + "-" + pad.pad_number == id)
                            return quote_kicad_string(fp.reference) + " " + quote_kicad_string(pad.pad_number);
                throw std::invalid_argument("expected canonical REF-PIN");
            };
            const auto name = quote_kicad_string(path.name);
            sch += "(net_chain " + name + " (from " + endpoint(path.start_pin) + ") (to " + endpoint(path.end_pin) + ")";
            if (!path.class_name.empty()) sch += " (net_class " + quote_kicad_string(path.class_name) + ")";
            sch += " (nets";
            pcb += " (net_chain (name " + name + ") (members";
            for (const auto& net : path.ordered_nets) {
                sch += " " + quote_kicad_string(net);
                pcb += " (net " + quote_kicad_string(net) + ")";
            }
            sch += "))";
            pcb += ")";
            if (auto it = src.terminals.find(path.name); it != src.terminals.end()) {
                const auto& [from, to] = it->second;
                pcb += " (terminal_pad " + quote_kicad_string(from) + ") (terminal_pad " + quote_kicad_string(to) + ")";
            }
            pcb += ")";
        }
        chain_check(src.classes.empty(), "orphan project chain class");
        for (const auto& path : original.paths.xsignals)
            chain_check(ids.contains(path.name), "refusing to drop chain " + path.name);
        auto replace = [](std::string text, const KiCadSExpr& root, const char* key, const std::string& records) {
            auto old = root.find_all(key);
            if (old.empty()) text.insert(root.byte_end - 1, records);
            for (auto it = old.rbegin(); it != old.rend(); ++it) {
                const auto& n = **it;
                text.replace(n.byte_start, n.byte_end - n.byte_start, *it == old.front() ? records : "");
            }
            return text;
        };
        const auto config = serialize_xsignal_config_json(bound);
        if (target_major != 11) {
            XSignalConfig recovered;
            std::vector<std::string> errors;
            chain_check(parse_xsignal_config_json(config, recovered, errors) && recovered == bound,
                        "cannot recover all chain fields from the sidecar");
            out.files.sidecar = config;
            for (const auto& path : bound.xsignals)
                out.losses.push_back(path.name + ": entire chain requires sidecar");
            throw std::invalid_argument("unsupported target version, native files unchanged");
        }
        // Put the property before the chain list to keep the second export stable.
        const std::string property = "(property \"hyperroute.xsignal_config\" " + quote_kicad_string(config) + ")";
        if (src.rc1 && !src.sch.find("net_chain")) {
            sch.clear();
            out.losses.push_back("schematic direction requires board property or sidecar");
        }
        NativeChainFiles next{replace(files.schematic, src.sch, "net_chain", sch),
                              replace(files.board, src.pcb, "net_chains", pcb + ")"),
                              config, files.project};
        const auto edited = parse_kicad_sexpr(next.board);
        if (src.property) {
            for (const auto* p : edited.find_all("property"))
                if (p->atom_at(1) == "hyperroute.xsignal_config")
                    next.board.replace(p->byte_start, p->byte_end - p->byte_start, property);
        } else {
            next.board.insert(edited.find("net_chains")->byte_start, property);
        }
        const auto reload = read_native_chains(next);
        chain_check(reload.ok() && reload.paths == bound, "native reload failed: " + reload.error);
        out.files = std::move(next);
        out.paths = std::move(bound);
    } catch (const std::exception& e) {
        out.error = e.what();
        out.losses.push_back(out.error);
    }
    return out;
}

}  // namespace kr
