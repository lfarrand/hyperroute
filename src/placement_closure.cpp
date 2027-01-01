// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/placement_closure.hpp"

#include "kr/decoupling_placement.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace kr {
namespace {
using Point = PlacementPoint;
using Snapshot = PlacementSnapshot;
using Count = std::uint64_t;
using I = PlacementNm;
using Arm = ClosureArm;

Point world_pin(const Snapshot& board, const PlacementPinId& id) {
    const auto& p = board.parts.at(id.ref);
    return placement_world(p.pose, p.pins.at(id.pin).local);
}

constexpr std::array<std::string_view, 8> names{"Shift", "Rotate", "Swap",   "Flip",
                                                "Room",  "Far",    "Window", "Replace"};
constexpr Count max_count = std::numeric_limits<std::uint32_t>::max();

void check_history(const ClosureHistory& h) {
    if (h.trials > max_count || h.successes > h.trials) throw std::invalid_argument("invalid closure counts");
}

// Natural logarithm in Q24. Normalize to [1,2) in Q30 and recover
// fractional log2 bits by repeated squaring. Products stay below 2^62.
Count ln_q24(Count n) {
    unsigned exponent = std::bit_width(n) - 1;
    Count x = exponent <= 30 ? n << (30 - exponent) : n >> (exponent - 30);
    Count bits = exponent;
    for (unsigned i = 0; i < 24; ++i) {
        x = (x * x) >> 30;
        bits <<= 1;
        if (x >= (Count{2} << 30)) {
            x >>= 1;
            ++bits;
        }
    }
    return (bits * 11629080) >> 24;  // round(ln(2) * 2^24)
}

Count isqrt(Count n) {
    Count root = 0;
    for (Count bit = Count{1} << 31; bit; bit >>= 1) {
        Count candidate = root | bit;
        if (candidate * candidate <= n) root = candidate;
    }
    return root;
}

// Binary reward = verified improvement. Choose the first unseen arm,
// then maximize mean + sqrt(2 ln(total) / pulls) with stable enum ties.
std::size_t select(const ClosurePrior& history) {
    Count total = 0;
    for (std::size_t i = 0; i < history.size(); ++i) {
        if (!history[i].trials) return i;
        total += history[i].trials;
    }
    const Count bonus = ln_q24(total) << 25;
    Count best = 0;
    std::size_t index = 0;
    for (std::size_t i = 0; i < history.size(); ++i) {
        const auto& h = history[i];
        Count score = (h.successes << 24) / h.trials + isqrt(bonus / h.trials);
        if (score > best) {
            best = score;
            index = i;
        }
    }
    return index;
}

Point translate(Point p, Point step) { return placement_world({p}, step); }
std::array<Point, 4> steps(I d) { return {{{d, 0}, {0, d}, {-d, 0}, {0, -d}}}; }

bool constraints(const Snapshot& b, const ClosureOptions& options) {
    if (!placement_legal(b)) return false;
    for (const auto& rule : options.decaps)
        if (!evaluate_decap_hinge(b, rule).standoff_met) return false;
    return true;
}

// Place one part anew at a legal global site, considering each allowed
// orientation. A caller can supply its own grid. Otherwise sweep the
// interior of the outline bounding box at a fixed set of fractions.
bool replace_part(Snapshot& b, const ClosureOptions& options, PlacementFootprint& p) {
    auto sites = options.replacement_sites;
    if (sites.empty()) {
        auto low = b.outline.front(), high = low;
        for (Point v : b.outline) {
            low = {std::min(low.x, v.x), std::min(low.y, v.y)};
            high = {std::max(high.x, v.x), std::max(high.y, v.y)};
        }
        I dx = placement_distance(low, {high.x, low.y}) / 4;
        I dy = placement_distance(low, {low.x, high.y}) / 4;
        for (I i = 1; i <= 3; ++i)
            for (I j = 1; j <= 3; ++j) sites.push_back({low.x + i * dx, low.y + j * dy});
    }
    const auto saved = p.pose;
    std::optional<std::tuple<I, I, PlacementPose>> best;
    for (auto site : sites) {
        for (unsigned turn = 0; turn < 4; ++turn) {
            if (!(p.rotations & (1u << turn))) continue;
            for (bool back : {false, true}) {
                if (!p.allow_flip && back != saved.back) continue;
                p.pose = {site, turn, back};
                if (p.pose == saved || !constraints(b, options)) continue;
                // Minimize the worst excess pin span before wirelength.
                I excess = 0;
                for (const auto& rule : options.decaps)
                    excess = std::max(excess, evaluate_decap_hinge(b, rule).energy);
                auto choice = std::tuple{excess, placement_hpwl(b), p.pose};
                if (!best || choice < *best) best = choice;
            }
        }
    }
    if (!best) return false;
    p.pose = std::get<2>(*best);
    return true;
}

bool propose(Snapshot& b, const ClosureOptions& o, Point escape, Arm arm, Count pull, unsigned scale,
             std::optional<PlacementCertificate>& window) {
    std::vector<std::pair<I, std::string>> near;
    for (const auto& [ref, p] : b.parts)
        if (!p.locked) near.emplace_back(placement_distance(p.pose.origin, escape), ref);
    if (near.empty()) return false;
    std::sort(near.begin(), near.end());
    auto& part = b.parts.at(near[pull % near.size()].second);
    auto& pose = part.pose;
    const I distance = o.step_nm * scale;
    const auto cycle = pull / near.size();
    switch (arm) {
    case Arm::Shift:
    case Arm::Far: {
        auto moves = steps(arm == Arm::Shift ? distance : 8 * distance);
        pose.origin = translate(pose.origin, moves[cycle % 4]);
        return true;
    }
    case Arm::Rotate: {
        std::vector<unsigned> turns;
        for (unsigned i = 0; i < 4; ++i)
            if (i != pose.turns && (part.rotations & (1u << i))) turns.push_back(i);
        if (turns.empty()) return false;
        pose.turns = turns[cycle % turns.size()];
        return true;
    }
    case Arm::Swap: {
        if (near.size() < 2) return false;
        auto i = (pull + 1 + cycle % (near.size() - 1)) % near.size();
        auto& other = b.parts.at(near[i].second).pose;
        if (pose.origin == other.origin) return false;
        std::swap(pose.origin, other.origin);
        return true;
    }
    case Arm::Flip:
        if (!part.allow_flip) return false;
        pose.back = !pose.back;
        return true;
    case Arm::Room: {
        std::size_t moved = 0;
        for (const auto& [radius, ref] : near) {
            if (!radius || radius > o.room_radius_nm * scale) continue;
            auto& v = b.parts.at(ref).pose.origin;
            I dx = placement_distance(v, {escape.x, v.y});
            Point delta = dx >= radius - dx ? Point{v.x > escape.x ? distance : -distance, 0}
                                            : Point{0, v.y > escape.y ? distance : -distance};
            v = translate(v, delta);
            ++moved;
        }
        return moved >= 2;
    }
    case Arm::Window: {
        if (near.size() < 2) return false;
        PlacementGrid grid;
        for (const auto& [radius, ref] : near) {
            for (Point step : steps(distance))
                grid[ref].push_back(translate(b.parts.at(ref).pose.origin, step));
            if (grid.size() == 6) break;
        }
        window = certify_placement_group(b, grid, o.window_leaves);
        bool changed = false;
        for (const auto& [ref, next] : window->poses) {
            auto& current = b.parts.at(ref).pose;
            changed |= current != next;
            current = next;
        }
        return changed;
    }
    case Arm::Replace:
        return replace_part(b, o, part);
    }
    return false;
}

bool clean(const ClosureScore& s) {
    if (s.new_drc || s.opens > s.connections) return false;
    if (s.opens_by_net.empty()) return true;
    Count remaining = s.opens;
    for (const auto& [net, count] : s.opens_by_net) {
        if (net.empty() || count <= 0 || static_cast<Count>(count) > remaining) return false;
        remaining -= static_cast<Count>(count);
    }
    return remaining == 0;
}
bool improves(const ClosureScore& s, const ClosureScore& old) {
    if (!clean(s) || s.connections != old.connections) return false;
    if (!old.opens_by_net.empty() && s.opens && s.opens_by_net.empty()) return false;
    for (const auto& [net, count] : s.opens_by_net) {
        auto it = old.opens_by_net.find(net);
        if (it == old.opens_by_net.end() || count > it->second) return false;
    }
    if (s.opens != old.opens) return s.opens < old.opens;
    return s.vias <= old.vias && s.length_nm <= old.length_nm &&
           (s.vias < old.vias || s.length_nm < old.length_nm);
}
}  // namespace

DecapEvaluation evaluate_decap_hinge(const Snapshot& b, const DecapHinge& rule) {
    const auto& cap = rule.capacitor;
    const auto& pins = b.parts.at(cap.supply.ref).pins;
    const auto& rail = pins.at(cap.supply.pin).net;
    const auto& ground = pins.at(cap.ground.pin).net;
    if (cap.supply.ref != cap.ground.ref || rail.empty() || ground.empty() || rail == ground ||
        rule.standoff_nm < 0 || rule.hold_nm < rule.standoff_nm)
        throw std::invalid_argument("invalid decoupling pair or distances");
    auto a = world_pin(b, cap.supply), z = world_pin(b, cap.ground);
    std::optional<std::pair<I, DecapPins>> best;
    for (const auto& [ref, p] : b.parts) {
        if (ref == cap.supply.ref) continue;
        for (const auto& [id, power] : p.pins) {
            if (power.function != PinFunction::Supply || power.net != rail) continue;
            for (const auto& [g, ret] : p.pins) {
                if (ret.function != PinFunction::Ground || ret.net != ground) continue;
                DecapPins parent{{ref, id}, {ref, g}};
                if (rule.binding && *rule.binding != parent) continue;
                I d = std::max(placement_distance(a, placement_world(p.pose, power.local)),
                               placement_distance(z, placement_world(p.pose, ret.local)));
                auto choice = std::pair{d, parent};
                if (!best || choice < *best) best = choice;
            }
        }
    }
    if (!best) throw std::invalid_argument("no compatible supply and ground pair");
    const auto& [d, parent] = *best;
    return {parent, d, std::max({I{0}, rule.standoff_nm - d, d - rule.hold_nm}), d >= rule.standoff_nm};
}

// Use one integer pose for the legalizer, the hinge and the route trials.
PlacementSnapshot closure_snapshot(const PlacerBoard& board) {
    auto point = [](Vec2 p) -> Point {
        return {std::llround(p.x * 1000), std::llround(p.y * 1000)};
    };
    Snapshot b;
    for (auto v : board.outline_um) b.outline.push_back(point(v));
    for (const auto& part : board.parts) {
        auto [it, inserted] = b.parts.try_emplace(part.ref);
        if (!inserted || part.ref.empty() || std::fmod(part.angle_deg, 90) != 0)
            throw std::invalid_argument("Placement search needs unique references and quarter turns");
        auto& p = it->second;
        const int turn = static_cast<int>(std::fmod(part.angle_deg, 360) / 90);
        p.pose = {point(part.pos_um), static_cast<unsigned>((turn + 4) % 4), part.side == PlacerSide::Back};
        p.locked = part.locked;
        p.allow_flip = part.allow_side_flip;
        if (!part.allowed_rotations_deg.empty()) {
            p.rotations = 0;
            for (int angle : part.allowed_rotations_deg)
                p.rotations |= 1u << ((angle / 90 % 4 + 4) % 4);
        }
        const auto& box = part.local_courtyard_um;
        p.courtyard = {point({box.x0, box.y0}), point({box.x1, box.y1})};
        for (const auto& pad : part.pins) {
            auto id = std::to_string(p.pins.size());
            p.pins.emplace(id, PlacementTerminal{pad.net_name, point(pad.local_pos_um), PinFunction::Other, pad.name});
        }
    }
    return b;
}

void apply_closure_pose(PlacerBoard& board, const Snapshot& snapshot) {
    for (auto& part : board.parts) {
        const auto& pose = snapshot.parts.at(part.ref).pose;
        if (part.locked) continue;
        part.pos_um = {pose.origin.x / 1000.0, pose.origin.y / 1000.0};
        part.angle_deg = pose.turns * 90;
        part.side = pose.back ? PlacerSide::Back : PlacerSide::Front;
    }
}

std::vector<DecapHinge> dynamic_hinges(Snapshot& b, const DecouplingFacts& facts,
                                      const DecouplingPlan& plan, DecapLimits limits) {
    std::vector<DecapHinge> result;
    std::set<std::string> grounds;
    for (const auto& rule : plan.rules)
        if (!rule.ground_net.empty()) grounds.insert(rule.ground_net);
    for (const auto& supply : facts.supply_pins) {
        if (!b.parts.contains(supply.ic_ref)) continue;
        for (auto& [id, pin] : b.parts.at(supply.ic_ref).pins) {
            if (pin.identity == supply.pin && pin.net == supply.net) pin.function = PinFunction::Supply;
            if (grounds.contains(pin.net)) pin.function = PinFunction::Ground;
        }
    }
    for (const auto& rule : plan.rules) {
        if (!rule.pin_class.empty() || rule.ground_net.empty()) continue;
        auto pair = [&](const std::string& ref, const std::string& number) -> std::optional<DecapPins> {
            DecapPins pins;
            for (const auto& [id, pad] : b.parts.at(ref).pins) {
                if (pad.net == rule.supply_net && (number.empty() || pad.identity == number))
                    pins.supply = {ref, id};
                if (pad.net == rule.ground_net) pins.ground = {ref, id};
            }
            if (pins.supply.ref.empty() || pins.ground.ref.empty()) return {};
            return pins;
        };
        auto cap = pair(rule.cap_ref, rule.part_pin);
        if (!cap) continue;
        DecapHinge hinge{*cap, {}, limits.hold_nm, limits.standoff_nm};
        if (rule.source != "inferred") {
            hinge.binding = pair(rule.ic_ref, rule.pin);
            if (!hinge.binding) throw std::invalid_argument("Missing explicit decoupling pair");
        }
        result.push_back(std::move(hinge));
    }
    return result;
}

// Refine the legalized poses before each routing round. Recompute both
// spans when a capacitor or any compatible IC moves. Do not trade a
// shorter span on one capacitor for a larger penalty on another.
void refine_decaps(PlacerBoard& board, Snapshot& b, const std::vector<DecapHinge>& hinges,
                   PlacementNm pitch, const std::function<bool()>& legal) {
    if (hinges.empty()) return;
    if (pitch <= 0 || pitch > std::numeric_limits<I>::max() / 16)
        throw std::invalid_argument("Invalid pin refinement grid");
    std::set<std::string> refs;
    for (const auto& h : hinges) refs.insert(h.capacitor.supply.ref);
    for (const auto& [ref, p] : b.parts)
        for (const auto& [id, pin] : p.pins)
            if (pin.function == PinFunction::Supply) refs.insert(ref);
    auto penalties = [&] {
        std::vector<std::pair<bool, I>> values;
        for (const auto& h : hinges) {
            auto e = evaluate_decap_hinge(b, h);
            values.emplace_back(!e.standoff_met, e.energy);
        }
        return values;
    };
    auto best = penalties();
    for (int scale = 16; scale; scale /= 2) {
        for (const auto& ref : refs) {
            auto& p = b.parts.at(ref);
            if (p.locked) continue;
            for (Point step : steps(pitch * scale)) {
                const auto saved = p.pose.origin;
                p.pose.origin = translate(saved, step);
                auto next = penalties();
                if (next < best && std::equal(next.begin(), next.end(), best.begin(), std::less_equal<>{})) {
                    apply_closure_pose(board, b);
                    if (legal()) {
                        best = std::move(next);
                        continue;
                    }
                }
                p.pose.origin = saved;
            }
        }
    }
    apply_closure_pose(board, b);
    if (std::any_of(best.begin(), best.end(), [](const auto& v) { return v.first; }))
        throw std::invalid_argument("Cannot satisfy the decoupling standoff");
}

std::string_view closure_arm_name(ClosureArm arm) { return names.at(static_cast<std::size_t>(arm)); }

ClosurePrior parse_closure_prior(std::string_view json) {
    using Value = detail::JsonValue;
    Value root;
    std::string error;
    if (!detail::StrictJsonParser(json).parse(root, error) || root.kind != Value::Kind::Object)
        throw std::invalid_argument("invalid closure prior: " + error);
    ClosurePrior result{};
    for (const auto& [name, v] : root.obj_val) {
        auto it = std::find(names.begin(), names.end(), name);
        if (it == names.end() || v.kind != Value::Kind::Array || v.arr_val.size() != 2)
            throw std::invalid_argument("expected named closure arm and two counts");
        for (const auto& number : v.arr_val)
            if (!number.is_int || number.int_val < 0) throw std::invalid_argument("expected unsigned count");
        auto& h = result[it - names.begin()];
        h = {static_cast<Count>(v.arr_val[0].int_val), static_cast<Count>(v.arr_val[1].int_val)};
        check_history(h);
    }
    return result;
}

ClosureResult run_placement_closure(const Snapshot& board, const ClosureOptions& o, const ClosureRoute& route,
                                    const ClosureVerify& verify, const std::function<void()>& keep) {
    constexpr unsigned max_scale = 16;
    if (!o.stall_after || o.step_nm <= 0 || o.step_nm > std::numeric_limits<I>::max() / (8 * max_scale) ||
        o.room_radius_nm < 0 || o.room_radius_nm > std::numeric_limits<I>::max() / max_scale ||
        !constraints(board, o))
        throw std::invalid_argument("invalid closure setup");
    for (const auto& h : o.prior) check_history(h);
    auto initial = route(board);
    if (!initial) throw std::invalid_argument("missing incumbent route");
    auto score = verify(board, *initial);
    if (!score || !clean(*score)) throw std::invalid_argument("unverified incumbent");
    ClosureResult result{board, std::move(*initial), *score, o.prior, {}};
    Count stalled = 0;
    for (Count i = 0; i < o.max_trials && result.score.opens; ++i) {
        auto index = select(result.history);
        auto& h = result.history[index];
        auto arm = static_cast<Arm>(index);
        const unsigned scale = 1u << std::min<Count>(4, stalled / o.stall_after);
        ClosureStep step{arm, scale};
        auto candidate = result.board;
        Count pull = h.trials++ - o.prior[index].trials;
        if (propose(candidate, o, result.score.escape.value_or(o.escape), arm, pull, scale, step.window) &&
            constraints(candidate, o) && std::all_of(o.decaps.begin(), o.decaps.end(), [&](const auto& hinge) {
                return evaluate_decap_hinge(candidate, hinge).energy <= evaluate_decap_hinge(result.board, hinge).energy;
            })) {
            step.routed = true;
            auto session = route(candidate);
            if (session) {
                auto trial = verify(candidate, *session);
                if (trial && improves(*trial, result.score)) {
                    result.board = std::move(candidate);
                    result.session = std::move(*session);
                    result.score = *trial;
                    if (keep) keep();
                    ++h.successes;
                    step.accepted = true;
                }
            }
        }
        stalled = step.accepted ? 0 : stalled + 1;
        result.trace.push_back(step);
    }
    return result;
}

}  // namespace kr
