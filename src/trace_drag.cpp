// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/trace_drag.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "existing.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {
namespace {

bool same(Vec2 a, Vec2 b) { return a.x == b.x && a.y == b.y; }

bool valid(Vec2 p) {
    return valid_length_um(std::abs(p.x)) && valid_length_um(std::abs(p.y));
}

DragPreview reject(const char* reason, Vec2 cursor) {
    return {{}, {{reason, -1, -1, cursor}}};
}

SegmentMove segment(const Board& b, DragSegment id) {
    const auto& w = b.fixed_wires[id.wire];
    return {id, w.net, w.layer, w.width, w.pts[id.point], w.pts[id.point + 1], {}};
}

// Move the middle of a segment parallel to its original direction.
// Start with 45 degree bends. Pull either bend back to pass an obstacle.
void bend(SegmentMove& m, Vec2 cursor, double left, double right) {
    const Vec2 axis = (m.end - m.start) * (1 / norm(m.end - m.start));
    const double height = std::abs(cross(axis, cursor - m.start));
    const double a = std::max(0.0, dot(cursor - m.start, axis) - height);
    const double b = std::max(0.0, dot(m.end - cursor, axis) - height);
    m.path = {m.start};
    if (a * left > kZeroGap) m.path.push_back(cursor - axis * (a * left));
    if (a * left <= kZeroGap || b * right <= kZeroGap) m.path.push_back(cursor);
    if (b * right > kZeroGap) m.path.push_back(cursor + axis * (b * right));
    m.path.push_back(m.end);
}

void replace_segment(FixedWire& wire, const SegmentMove& move) {
    wire.pts.insert(wire.pts.begin() + move.source.point + 1, move.path.begin() + 1, move.path.end() - 1);
}

// Include isolated vias and branches without pads in the connection check.
// Each wire is continuous. Its first piece identifies the entire wire.
bool keeps_groups(const detail::ExistingCopper& before, const detail::ExistingCopper& after) {
    std::vector<int> groups(before.groups, -1);
    auto keep = [&](int old, int now) {
        if (old < 0) return true;
        if (now < 0) return false;
        if (groups[old] < 0) groups[old] = now;
        return groups[old] == now;
    };
    for (std::size_t i = 0; i < before.pad_group.size(); ++i)
        if (!keep(before.pad_group[i], after.pad_group[i])) return false;
    for (std::size_t i = 0; i < before.via_group.size(); ++i)
        if (!keep(before.via_group[i], after.via_group[i])) return false;
    std::size_t j = 0;
    for (std::size_t i = 0; i < before.segs.size(); ++i) {
        if (before.segs[i].k != 0) continue;
        while (j < after.segs.size() && after.segs[j].wire != before.segs[i].wire) ++j;
        if (j == after.segs.size() || !keep(before.seg_group[i], after.seg_group[j])) return false;
    }
    return true;
}

DragPreview check(const Board& board, const RouterOptions& options, const std::vector<SegmentMove>& moves) {
    RouteResult before, after;
    before.nets.resize(board.nets.size());
    after.nets.resize(board.nets.size());
    after.fixed_wire_removed.resize(board.fixed_wires.size());
    for (const auto& m : moves) {
        if (!std::all_of(m.path.begin(), m.path.end(), valid))
            return reject("The path is outside the coordinate range.", m.start);
        auto w = board.fixed_wires[m.source.wire];
        replace_segment(w, m);
        after.fixed_wire_removed[m.source.wire] = 1;
        after.nets[m.net].wires.push_back({w.layer, w.width, std::move(w.pts)});
    }

    // The verifier checks all replacements together against the copper that stays.
    // Restore the 1 nm file tolerance.
    RouterOptions strict = options;
    strict.clearance_margin_um += 0.001;
    strict.routed_margin_um += 0.001;
    auto violations = verify_routes(board, after, strict);
    if (!violations.empty()) return {{}, std::move(violations)};
    for (const auto& m : moves)
        if (!route_tidy_connectivity_preserved(board, before, after, m.net))
            return reject("The move breaks a connection.", m.start);
    Board next = board;
    for (const auto& m : moves) replace_segment(next.fixed_wires[m.source.wire], m);
    if (!keeps_groups(detail::analyse_existing(board, {}, {}), detail::analyse_existing(next, {}, {})))
        return reject("The move separates existing copper.", moves.front().start);
    return {moves, {}};
}

}  // namespace

TraceDrag::TraceDrag(Board& board, DragSegment selected, const ProtectedIntent& intent,
                     const RouterOptions& options, const KiCadPcb* pcb)
    : board_(board), selected_(selected), options_(options), expected_(board.fixed_wires), vias_(board.fixed_vias) {
    // Fixed wires are the input to this command. Apply their individual locks.
    auto rules = intent;
    rules.auto_protect_existing_copper = false;
    rules.auto_detect_diff_pairs = true;
    intent_ = collect_protected_intent(board, {}, options, rules, pcb);
    // Protect both legs, including the sections where they separate.
    KiCadPcb names;
    for (const auto& net : board.nets) {
        names_.push_back(net.name);
        names.nets.push_back({int(names_.size()), net.name});
    }
    auto protect = [&](const DiffPairIntent& pair) {
        intent_.diff_pair_net_names.insert(pair.net_p);
        intent_.diff_pair_net_names.insert(pair.net_n);
    };
    for (const auto& pair : discover_diff_pairs_by_name(names)) protect(pair);
    if (pcb) {
        std::vector<std::string> warnings;
        for (const auto& pair : read_pair_intents_from_pcb(*pcb, &warnings)) protect(pair);
        if (!warnings.empty()) state_ = State::Closed;
    }
}

bool TraceDrag::unchanged() const {
    return std::equal(names_.begin(), names_.end(), board_.nets.begin(), board_.nets.end(),
                      [](const std::string& name, const Net& net) { return name == net.name; }) &&
           std::equal(expected_.begin(), expected_.end(), board_.fixed_wires.begin(), board_.fixed_wires.end(),
                      [](const FixedWire& a, const FixedWire& b) {
                          return a.net == b.net && a.layer == b.layer && a.width == b.width && a.locked == b.locked &&
                                 std::equal(a.pts.begin(), a.pts.end(), b.pts.begin(), b.pts.end(), same);
                      }) &&
           std::equal(vias_.begin(), vias_.end(), board_.fixed_vias.begin(), board_.fixed_vias.end(),
                      [](const FixedVia& a, const FixedVia& b) {
                          return a.net == b.net && a.padstack == b.padstack && same(a.pos, b.pos) &&
                                 a.kind == b.kind && a.layer_from == b.layer_from && a.layer_to == b.layer_to &&
                                 a.locked == b.locked;
                      });
}

bool TraceDrag::movable(DragSegment id) const {
    if (id.wire >= expected_.size()) return false;
    const auto& w = expected_[id.wire];
    if (w.locked || w.pts.size() < 2 || id.point >= w.pts.size() - 1 || w.net < 0 ||
        w.net >= int(names_.size()) || w.layer < 0 || w.layer >= int(board_.layers.size()) ||
        !valid_length_um(w.width) || w.width == 0) return false;
    const auto& name = names_[w.net];
    if (intent_.tuned_nets.contains(w.net) || intent_.tuned_net_names.contains(name) ||
        intent_.diff_pair_nets.contains(w.net) || intent_.diff_pair_net_names.contains(name) ||
        intent_.locked_nets.contains(w.net) || intent_.locked_net_names.contains(name)) return false;
    const auto m = segment(board_, id);
    if (!valid(m.start) || !valid(m.end) || norm(m.end - m.start) <= kZeroGap) return false;
    auto matches = [&](const auto& p) {
        return (p.net < 0 || p.net == w.net) && (p.layer < 0 || p.layer == w.layer);
    };
    auto protected_span = [&](const ProtectedSegment& s) {
        return matches(s) && dist_segment_segment(m.start, m.end, s.a, s.b) <= std::max(0.0, s.tol_um);
    };
    auto junction = [&](const ProtectedJunction& p) {
        return matches(p) && dist_point_segment(p.pos, m.start, m.end) <= std::max(0.0, p.radius_um);
    };
    return !std::ranges::any_of(intent_.tuned_segments, protected_span) &&
           !std::ranges::any_of(intent_.coupled_pair_segments, protected_span) &&
           !std::ranges::any_of(intent_.locked_segments, protected_span) &&
           !std::ranges::any_of(intent_.locked_junctions, junction) &&
           !std::ranges::any_of(intent_.teardrop_junctions, junction);
}

DragPreview TraceDrag::preview(Vec2 cursor, DragMode mode, const std::vector<DragSegment>& permitted) const {
    if (state_ != State::Dragging || !valid(cursor) || !unchanged() || !movable(selected_))
        return reject("The segment is protected or the gesture is invalid.", cursor);
    auto target = segment(board_, selected_);
    const Vec2 delta = target.end - target.start;
    const Vec2 axis = delta * (1 / norm(delta));
    const Vec2 normal{-axis.y, axis.x};
    const double height = dot(cursor - target.start, normal);
    if (std::abs(height) <= kZeroGap || dot(cursor - target.start, axis) <= 0 ||
        dot(cursor - target.end, axis) >= 0)
        return reject("Move the cursor to one side between the ends.", cursor);

    Board obstacles = board_;
    for (const auto& plane : board_.planes) {
        Keepout zone;
        zone.allowed_net = plane.net;
        zone.layer = plane.layer;
        zone.shape = Shape::polygon(plane.outline, plane.windows);
        obstacles.keepouts.push_back(std::move(zone));
    }
    bend(target, cursor, 1, 1);
    auto direct = check(obstacles, options_, {target});
    if (direct.legal()) return direct;

    if (mode == DragMode::AllowShove && !permitted.empty() && permitted.size() <= 4) {
        std::vector<SegmentMove> trial{target};
        for (auto id : permitted) {
            if (!movable(id)) continue;
            const auto m = segment(board_, id);
            if (m.net == target.net || m.layer != target.layer ||
                std::ranges::any_of(trial, [&](const auto& t) { return t.source.wire == id.wire; })) continue;
            trial.push_back(m);
        }
        // Try a common displacement. Stop at 2 mm. Never add a new blocker
        // to the list. Remove each unnecessary move before the preview.
        for (int step = 1; trial.size() > 1 && step <= 8; ++step) {
            for (std::size_t i = 1; i < trial.size(); ++i) {
                auto& m = trial[i];
                const Vec2 d = m.end - m.start;
                const Vec2 n = Vec2{-d.y, d.x} * (1 / norm(d));
                const double sign = dot(n, normal) * height < 0 ? -1 : 1;
                bend(m, (m.start + m.end) * 0.5 + n * (sign * step * 250), 1, 1);
            }
            // Try a single blocker first. A spare permission must not force
            // a second wire into an obstacle.
            if (trial.size() > 2) {
                for (std::size_t i = 1; i < trial.size(); ++i) {
                    auto single = check(obstacles, options_, {target, trial[i]});
                    if (single.legal()) return single;
                }
            }
            auto result = check(obstacles, options_, trial);
            if (!result.legal()) continue;
            for (std::size_t i = trial.size() - 1; i > 0; --i) {
                auto fewer = result.moves;
                fewer.erase(fewer.begin() + i);
                auto reduced = check(obstacles, options_, fewer);
                if (reduced.legal()) result = std::move(reduced);
            }
            return result;
        }
    }

    for (double left : {1.0, 0.5, 0.0}) {
        for (double right : {1.0, 0.5, 0.0}) {
            if (left == 1 && right == 1) continue;
            bend(target, cursor, left, right);
            auto path = check(obstacles, options_, {target});
            if (path.legal()) return path;
        }
    }
    return direct;
}

DragPreview TraceDrag::finish(Vec2 cursor, DragMode mode, const std::vector<DragSegment>& permitted) {
    auto result = preview(cursor, mode, permitted);
    if (!result.legal()) {
        cancel();
        return result;
    }
    auto next = expected_;
    for (const auto& m : result.moves) replace_segment(next[m.source.wire], m);
    expected_ = next;
    board_.fixed_wires.swap(next);
    original_.swap(next);
    state_ = State::Applied;
    return result;
}

void TraceDrag::cancel() {
    if (state_ == State::Dragging) state_ = State::Closed;
}

bool TraceDrag::undo() {
    if (state_ != State::Applied || !unchanged()) return false;
    board_.fixed_wires.swap(original_);
    state_ = State::Closed;
    return true;
}

}  // namespace kr
