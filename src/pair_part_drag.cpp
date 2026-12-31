// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/pair_part_drag.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "existing.hpp"
#include "kr/kicad_pcb.hpp"
#include "obstacles.hpp"

namespace kr {
namespace {

bool same(Vec2 a, Vec2 b) { return a.x == b.x && a.y == b.y; }
bool valid(Vec2 p) { return valid_length_um(std::abs(p.x)) && valid_length_um(std::abs(p.y)); }

bool same_shape(const Shape& a, const Shape& b) {
    return a.kind == b.kind && same(a.a, b.a) && same(a.b, b.b) && a.r == b.r &&
           std::ranges::equal(a.pts, b.pts, same) && std::ranges::equal(a.holes, b.holes, same_shape);
}

// Never apply an old preview over a later copper edit or a new lock.
bool unchanged(const Board& a, const Board& b) {
    return std::ranges::equal(a.nets, b.nets, [](const Net& x, const Net& y) {
               return x.name == y.name && x.pads == y.pads;
           }) &&
           std::ranges::equal(a.pads, b.pads, [](const Pad& x, const Pad& y) {
               return x.ref == y.ref && x.pin == y.pin && x.net == y.net && same(x.pos, y.pos) &&
                      std::ranges::equal(x.copper, y.copper, [](const LayerShape& s, const LayerShape& t) {
                          return s.layer == t.layer && same_shape(s.shape, t.shape);
                      });
           }) &&
           std::ranges::equal(a.fixed_wires, b.fixed_wires, [](const FixedWire& x, const FixedWire& y) {
               return x.locked == y.locked && x.net == y.net && x.layer == y.layer && x.width == y.width &&
                      std::ranges::equal(x.pts, y.pts, same);
           }) &&
           std::ranges::equal(a.fixed_vias, b.fixed_vias, [](const FixedVia& x, const FixedVia& y) {
               return x.locked == y.locked && x.net == y.net && x.padstack == y.padstack &&
                      x.kind == y.kind && x.layer_from == y.layer_from && x.layer_to == y.layer_to &&
                      same(x.pos, y.pos);
           });
}

bool protected_net(const Board& b, int net, const ProtectedIntent& intent) {
    if (net < 0) return false;
    const auto& name = b.nets[net].name;
    return intent.locked_nets.contains(net) || intent.locked_net_names.contains(name) ||
           intent.tuned_nets.contains(net) || intent.tuned_net_names.contains(name);
}

bool movable(const Board& b, DragSegment id, const ProtectedIntent& intent) {
    const auto& w = b.fixed_wires[id.wire];
    if (w.locked || protected_net(b, w.net, intent)) return false;
    Vec2 a = w.pts[id.point], z = w.pts[id.point + 1];
    auto matches = [&](const auto& s) {
        return (s.net < 0 || s.net == w.net) && (s.layer < 0 || s.layer == w.layer);
    };
    auto span = [&](const ProtectedSegment& s) {
        return matches(s) && dist_segment_segment(a, z, s.a, s.b) <= std::max(0.0, s.tol_um);
    };
    auto joint = [&](const ProtectedJunction& j) {
        return matches(j) && dist_point_segment(j.pos, a, z) <= std::max(0.0, j.radius_um);
    };
    return !std::ranges::any_of(intent.locked_segments, span) &&
           !std::ranges::any_of(intent.tuned_segments, span) &&
           !std::ranges::any_of(intent.locked_junctions, joint) &&
           !std::ranges::any_of(intent.teardrop_junctions, joint);
}

// A DSN wire need not have a vertex at a via, a pin or a branch.
// Split at those contacts before moving the incident piece.
std::vector<Vec2> split(const Board& b, DragSegment id) {
    const auto& w = b.fixed_wires[id.wire];
    const Vec2 a = w.pts[id.point], z = w.pts[id.point + 1], d = z - a;
    std::vector<Vec2> pts{a, z};
    auto add = [&](Vec2 p) {
        if (dist_point_segment(p, a, z) <= kZeroGap && dot(p - a, d) > 0 && dot(p - z, d) < 0)
            pts.push_back(p);
    };
    for (const auto& v : b.fixed_vias)
        if (v.net == w.net && resolve_via_span(b, v).contains(w.layer)) add(v.pos);
    for (const auto& p : b.pads)
        if (p.net == w.net && p.on_layer(w.layer)) add(p.pos);
    for (const auto& other : b.fixed_wires) {
        if (other.net != w.net || other.layer != w.layer) continue;
        for (std::size_t k = 1; k < other.pts.size(); ++k) {
            if (&other == &w && k == id.point + 1) continue;
            Vec2 u = other.pts[k - 1], v = other.pts[k];
            add(u);
            add(v);
            const double den = cross(d, v - u);
            if (den == 0) continue;
            const double t = cross(u - a, d) / den;
            if (t > 0 && t < 1) add(u + (v - u) * t);
        }
    }
    std::ranges::sort(pts, {}, [&](Vec2 p) { return dot(p - a, d); });
    pts.erase(std::unique(pts.begin(), pts.end(), same), pts.end());
    return pts;
}

bool attached(const Pad& pad, const FixedWire& w, Vec2 p) {
    return pad.net == w.net && std::ranges::any_of(pad.copper, [&](const LayerShape& s) {
        return (s.layer < 0 || s.layer == w.layer) && shapes_connect(s.shape, Shape::circle(p, w.width / 2));
    });
}

bool move_part(Board& next, const Board& b, const std::string& ref, Vec2 delta, const PairPartRules& rules) {
    if (ref.empty() || rules.locked_parts.contains(ref)) return false;
    bool found = false;
    for (std::size_t i = 0; i < b.pads.size(); ++i) {
        const auto& pad = b.pads[i];
        if (pad.ref != ref) continue;
        if (rules.locked_pads.contains(i) || protected_net(b, pad.net, rules.intent)) return false;
        // Board has no ownership link for separately placed clearance shapes.
        // Do not leave a pad's local clearance or hole behind.
        for (const auto& local : b.pad_clearances)
            for (const auto& c : pad.copper) {
                for (const auto& s : local.copper)
                    if (shapes_connect(s.shape, c.shape)) return false;
                for (const auto& h : local.holes)
                    if (shapes_connect(h, c.shape)) return false;
            }
        auto& moved = next.pads[i];
        moved.pos = pad.pos + delta;
        if (!valid(moved.pos)) return false;
        for (auto& c : moved.copper) c.shape = Transform{delta}.apply(c.shape);
        if (b.pad_place(moved) != PadPlace::OnBoard) return false;
        found = true;
    }
    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
        const auto& w = b.fixed_wires[i];
        auto& path = next.fixed_wires[i].pts;
        for (bool front : {true, false}) {
            const Vec2 end = front ? w.pts.front() : w.pts.back();
            if (!std::ranges::any_of(b.pads, [&](const Pad& p) { return p.ref == ref && attached(p, w, end); }))
                continue;
            const DragSegment id{i, front ? 0 : w.pts.size() - 2};
            if (!movable(b, id, rules.intent)) return false;
            // A two-point wire can be attached at either end or at both.
            // Insert its fixed anchors once, whichever end moves first.
            if (front || w.pts.size() > 2 || path.size() == 2) {
                auto points = split(b, id);
                path.insert(front ? path.begin() + 1 : path.end() - 1, points.begin() + 1, points.end() - 1);
            }
            (front ? path.front() : path.back()) = end + delta;
        }
    }
    return found;
}

bool move_leg(Board& next, const Board& b, DragSegment id, Vec2 delta, const ProtectedIntent& intent) {
    if (!movable(b, id, intent)) return false;
    auto points = split(b, id);
    const Vec2 d = points.back() - points.front();
    const Vec2 mid = points.front() + d * 0.5;
    if (std::abs(cross(d, delta)) <= kZeroGap) return false;
    auto right = std::ranges::find_if(points, [&](Vec2 p) { return dot(p - mid, d) >= 0; });
    if (right == points.end() || right == points.begin() || norm(*right - mid) <= kZeroGap) return false;
    const Vec2 step = (*right - right[-1]) * (1.0 / 3);
    points.insert(right, {right[-1] + step + delta, *right - step + delta});
    auto& path = next.fixed_wires[id.wire].pts;
    path.insert(path.begin() + id.point + 1, points.begin() + 1, points.end() - 1);
    return true;
}

// A group can touch several pours. Its group_pour flag cannot identify
// which one it lost, and it does not include direct pad-to-pour contacts.
bool keeps_contacts(const Board& b, const Board& next, const Keepout& zone, const RouteResult& result,
                    const std::string* ref) {
    auto on_plane = [&](int layer) { return layer < 0 || zone.layer < 0 || zone.layer == layer; };
    auto pad_touches = [&](const Pad& pad) {
        return std::ranges::any_of(pad.copper, [&](const LayerShape& c) {
            return on_plane(c.layer) && shapes_connect(c.shape, zone.shape);
        });
    };
    if (ref) {
        for (std::size_t i = 0; i < b.pads.size(); ++i) {
            const auto& p = b.pads[i];
            if (p.ref == *ref && p.net == zone.allowed_net && pad_touches(p) && !pad_touches(next.pads[i]))
                return false;
        }
    }
    auto wire_touches = [&](const FixedWire& w) {
        for (std::size_t k = 1; k < w.pts.size(); ++k)
            if (shapes_connect(Shape::capsule(w.pts[k - 1], w.pts[k], w.width / 2), zone.shape)) return true;
        return false;
    };
    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
        const auto& w = b.fixed_wires[i];
        if (result.fixed_wire_removed[i] && w.net == zone.allowed_net && on_plane(w.layer) &&
            wire_touches(w) && !wire_touches(next.fixed_wires[i])) return false;
    }
    return true;
}

// Preserve each connected component, including branches without terminals.
// The first segment identifies a continuous wire.
bool connected(const Board& a, const Board& b) {
    const auto old = detail::analyse_existing(a, {}, {});
    const auto now = detail::analyse_existing(b, {}, {});
    std::vector<int> groups(old.groups, -1);
    auto keep = [&](int x, int y) {
        if (x < 0) return true;
        if (y < 0 || (old.group_pour[x] && !now.group_pour[y])) return false;
        if (groups[x] < 0) groups[x] = y;
        return groups[x] == y;
    };
    for (std::size_t i = 0; i < a.pads.size(); ++i)
        if (!keep(old.pad_group[i], now.pad_group[i])) return false;
    for (std::size_t i = 0; i < a.fixed_vias.size(); ++i)
        if (!keep(old.via_group[i], now.via_group[i])) return false;
    std::size_t j = 0;
    for (std::size_t i = 0; i < old.segs.size(); ++i) {
        if (old.segs[i].k != 0) continue;
        while (j < now.segs.size() && now.segs[j].wire != old.segs[i].wire) ++j;
        if (j == now.segs.size() || !keep(old.seg_group[i], now.seg_group[j])) return false;
    }
    return true;
}

using Item = detail::StaticItem;
bool shared_layer(const Item& a, const Item& b) {
    return a.layer < 0 || b.layer < 0 || a.layer == b.layer;
}

// The route verifier treats pads as obstacles. Check the moving pad shapes
// themselves, including polygon rims, all copper layers and fixed drills.
bool pads_clear(const Board& b, const std::string& ref, const std::vector<Item>& items,
                const RouterOptions& opt) {
    const auto policy = detail::PolicyContext::build(b, opt);
    if (!policy.errors.empty()) return false;
    for (const auto& a : items) {
        if (a.pad_index < 0 || b.pads[a.pad_index].ref != ref) continue;
        for (const auto& s : items) {
            if (!shared_layer(a, s) || s.pad_index == a.pad_index) continue;
            const double gap = dist_shape_shape(a.shape, s.shape);
            if (s.net >= 0 && a.net == s.net) {
                if (s.is_fixed_via && a.multilayer && gap <= kZeroGap) return false;
                continue;
            }
            double need = std::max(a.clearance, s.clearance);
            if (s.kind == Item::Kind::Edge) need = opt.edge_clearance_um;
            if (s.kind == Item::Kind::Pad || s.kind == Item::Kind::FixedCopper) {
                const int layer = a.layer >= 0 ? a.layer : s.layer;
                need = policy.effective_pair_clearance_span(
                    a.net, s.net, std::max(0, layer), layer < 0 ? int(b.layers.size()) - 1 : layer,
                    a.shape, s.shape, need, opt.clearance_margin_um,
                    a.multilayer ? DruItemType::PTH : DruItemType::Pad,
                    detail::static_item_dru_type(s.kind, s.multilayer, s.is_fixed_via, s.drill, s.pad_hole));
            }
            if (gap <= kZeroGap || gap < need) return false;
        }
    }
    return true;
}

bool within_limits(const Board& b, const DragPair& pair, const std::vector<Item>& items, bool live) {
    const int p = b.fixed_wires[pair.p.wire].net, n = b.fixed_wires[pair.n.wire].net;
    auto delay = [&](int net, double ps) {
        for (const auto& w : b.fixed_wires) {
            if (w.net != net) continue;
            if (std::size_t(w.layer) >= pair.ps_per_mm.size() || !(pair.ps_per_mm[w.layer] > 0)) return -1.0;
            for (std::size_t k = 1; k < w.pts.size(); ++k)
                ps += norm(w.pts[k] - w.pts[k - 1]) / 1000 * pair.ps_per_mm[w.layer];
        }
        return ps;
    };
    if (!valid_length_um(pair.min_gap_um) || !std::isfinite(pair.max_delay_ps) ||
        !std::isfinite(pair.max_skew_ps)) return false;
    if (!live) {
        const double dp = delay(p, pair.fixed_p_ps), dn = delay(n, pair.fixed_n_ps);
        if (!(pair.fixed_p_ps >= 0 && pair.fixed_n_ps >= 0 && dp >= 0 && dn >= 0 &&
              std::max(dp, dn) <= pair.max_delay_ps && std::abs(dp - dn) <= pair.max_skew_ps)) return false;
    }
    for (const auto& a : items) {
        if (a.net != p) continue;
        for (const auto& s : items)
            if (s.net == n && shared_layer(a, s) && dist_shape_shape(a.shape, s.shape) < pair.min_gap_um)
                return false;
    }
    return true;
}

bool legal(const Board& b, Board& next, const PairPartRules& rules, const RouterOptions& options,
           const std::string* ref) {
    RouteResult result;
    result.nets.resize(b.nets.size());
    result.fixed_wire_removed.resize(b.fixed_wires.size());
    std::set<int> affected;
    if (ref)
        for (const auto& pad : b.pads)
            if (pad.ref == *ref && pad.net >= 0) affected.insert(pad.net);
    for (std::size_t i = 0; i < next.fixed_wires.size(); ++i) {
        const auto& w = next.fixed_wires[i];
        if (std::ranges::equal(w.pts, b.fixed_wires[i].pts, same)) continue;
        if (!std::ranges::all_of(w.pts, valid) || std::ranges::adjacent_find(w.pts, same) != w.pts.end())
            return false;
        result.fixed_wire_removed[i] = 1;
        result.nets[w.net].wires.push_back({w.layer, w.width, w.pts});
        affected.insert(w.net);
    }
    for (const auto& plane : b.planes) {
        Keepout zone;
        zone.allowed_net = plane.net;
        zone.layer = plane.layer;
        zone.shape = Shape::polygon(plane.outline, plane.windows);
        next.keepouts.push_back(std::move(zone));
    }
    const auto opt = detail::with_margin(options);
    const auto items = detail::build_static_items(next, opt);
    if (ref && !pads_clear(next, *ref, items, opt)) return false;
    for (const auto& zone : next.keepouts)
        if (zone.kind == Keepout::Kind::All && affected.contains(zone.allowed_net) &&
            !keeps_contacts(b, next, zone, result, ref)) return false;
    for (const auto& pair : rules.pairs) {
        const int p = b.fixed_wires[pair.p.wire].net, n = b.fixed_wires[pair.n.wire].net;
        if (!affected.contains(p) && !affected.contains(n)) continue;
        if (!within_limits(next, pair, items, bool(rules.timing))) return false;
        affected.erase(p);
        affected.erase(n);
    }
    for (int net : affected) {
        if (rules.intent.diff_pair_nets.contains(net) ||
            rules.intent.diff_pair_net_names.contains(b.nets[net].name)) return false;
    }
    auto strict = options;
    strict.clearance_margin_um += 0.001;
    strict.routed_margin_um += 0.001;
    if (!verify_routes(next, result, strict).empty()) return false;
    next.keepouts.resize(b.keepouts.size());
    return connected(b, next);
}

}  // namespace

PairPartDrag::PairPartDrag(Board& board, Selection selection, PairPartRules rules, const RouterOptions& options)
    : board_(board), selection_(std::move(selection)), rules_(std::move(rules)), options_(options),
      original_(board), shown_(board) {
    auto valid_net = [&](int net) { return net >= 0 && net < int(board.nets.size()); };
    for (const auto& w : board.fixed_wires)
        if (!valid_net(w.net) || w.layer < 0 || w.layer >= int(board.layers.size()) || w.pts.size() < 2 ||
            !valid_length_um(w.width) || w.width == 0 || !std::ranges::all_of(w.pts, valid))
            state_ = State::Closed;
    for (const auto& v : board.fixed_vias)
        if ((v.net != -1 && !valid_net(v.net)) || std::size_t(v.padstack) >= board.vias.size() ||
            !valid(v.pos)) state_ = State::Closed;
    for (const auto& pad : board.pads) {
        if (pad.net != -1 && !valid_net(pad.net)) state_ = State::Closed;
        for (const auto& c : pad.copper)
            if (c.layer < -1 || c.layer >= int(board.layers.size())) state_ = State::Closed;
    }
    if (state_ == State::Closed) return;

    std::set<int> paired;
    for (const auto& pair : rules_.pairs) {
        for (auto id : {pair.p, pair.n}) {
            if (id.wire >= board.fixed_wires.size() || id.point >= board.fixed_wires[id.wire].pts.size() - 1 ||
                !paired.insert(board.fixed_wires[id.wire].net).second) {
                state_ = State::Closed;
                return;
            }
        }
        const auto& p = board.fixed_wires[pair.p.wire];
        const auto& n = board.fixed_wires[pair.n.wire];
        const Vec2 u = p.pts[pair.p.point + 1] - p.pts[pair.p.point];
        const Vec2 v = n.pts[pair.n.point + 1] - n.pts[pair.n.point];
        if (p.layer != n.layer || norm(u) <= kZeroGap || norm(v) <= kZeroGap ||
            std::abs(cross(u, v)) > kZeroGap * norm(u)) state_ = State::Closed;
    }
    rules_.intent.auto_protect_existing_copper = false;
    rules_.intent.auto_detect_diff_pairs = true;
    rules_.intent = collect_protected_intent(board, {}, options, rules_.intent);
    KiCadPcb names;
    for (const auto& net : board.nets) names.nets.push_back({int(names.nets.size()) + 1, net.name});
    for (const auto& pair : discover_diff_pairs_by_name(names)) {
        rules_.intent.diff_pair_net_names.insert(pair.net_p);
        rules_.intent.diff_pair_net_names.insert(pair.net_n);
    }
    for (const auto& s : rules_.intent.coupled_pair_segments) rules_.intent.diff_pair_nets.insert(s.net);
}

namespace {

XSignalAuditReport measure_drag(const Board& board, const PairPartRules& rules) {
    const auto& binding = *rules.timing;
    KiCadPcb pcb;
    pcb.layers = binding.pin_table.layers;
    pcb.stackup = binding.pin_table.stackup;
    pcb.properties = binding.pin_table.properties;
    const auto layers = pcb.copper_layer_names();
    if (layers.size() != board.layers.size()) return {};
    for (std::size_t i = 0; i < layers.size(); ++i)
        if (board.layers[i].name != layers[i]) return {};
    for (const auto& n : board.nets) pcb.nets.push_back({int(pcb.nets.size()) + 1, n.name});
    std::map<std::string, std::size_t> parts;
    for (const auto& pad : board.pads) {
        if (pad.net < 0) continue;
        const auto* native = binding.pin_table.find_pad(pad.ref, pad.pin);
        if (!native || native->net_name != board.nets[pad.net].name) return {};
        auto [it, fresh] = parts.emplace(pad.ref, pcb.footprints.size());
        if (fresh) pcb.footprints.emplace_back().reference = pad.ref;
        auto& out = pcb.footprints[it->second].pads.emplace_back(*native);
        out.position_um = pad.pos;
    }
    for (const auto& w : board.fixed_wires) {
        for (std::size_t i = 1; i < w.pts.size(); ++i) {
            auto& s = pcb.segments.emplace_back();
            s.start_um = w.pts[i - 1];
            s.end_um = w.pts[i];
            s.layer = layers[w.layer];
            s.net_name = board.nets[w.net].name;
            s.width_um = w.width;
        }
    }
    for (const auto& v : board.fixed_vias) {
        if (v.net < 0) continue;
        const auto span = resolve_via_span(board, v);
        if (!span.valid(int(layers.size()))) return {};
        auto& via = pcb.vias.emplace_back();
        via.position_um = v.pos;
        via.net_name = board.nets[v.net].name;
        via.span_layers.assign(layers.begin() + span.from, layers.begin() + span.to + 1);
    }
    auto options = binding.options;
    options.discoveries = binding.paths.discoveries;
    auto report = audit_xsignals(pcb, binding.paths.xsignals, binding.paths.groups, options);
    if (report.status != "pass") return report;
    for (const auto& pair : rules.pairs) {
        auto leg = [&](DragSegment segment) -> XSignalMeasurement* {
            const auto& net = board.nets[board.fixed_wires[segment.wire].net].name;
            XSignalMeasurement* match = nullptr;
            for (auto& path : report.xsignals) {
                if (std::ranges::find(path.net_names, net) == path.net_names.end()) continue;
                if (match) return nullptr;
                match = &path;
            }
            return match;
        };
        auto* p = leg(pair.p);
        auto* n = leg(pair.n);
        const auto bound = std::ranges::find_if(report.diff_pairs, [&](const auto& measured) {
            return p && n && measured.positive_xsignal == p->name && measured.negative_xsignal == n->name;
        });
        if (bound == report.diff_pairs.end()) {
            report.status = "unassessed";
            return report;
        }
        const double skew = bound->abs_delay_skew_ps;
        if (!bound->skew_limit_ps || pair.max_skew_ps < *bound->skew_limit_ps)
            bound->skew_limit_ps = pair.max_skew_ps;
        for (auto* path : {p, n}) {
            const double margin = std::min(pair.max_skew_ps - skew, pair.max_delay_ps - path->total_delay_ps);
            path->delay_margin_ps = std::min(path->delay_margin_ps.value_or(margin), margin);
            if (!(margin >= 0)) path->status = bound->status = report.status = "fail";
        }
    }
    return report;
}

}  // namespace

bool PairPartDrag::preview(Vec2 delta) {
    if (state_ != State::Dragging || !valid(delta) || !unchanged(board_, original_)) return false;
    Board next = board_;
    const auto* ref = std::get_if<std::string>(&selection_);
    if (!same(delta, {})) {
        if (ref) {
            if (!move_part(next, board_, *ref, delta, rules_)) return false;
        } else {
            const auto leg = std::get<DragSegment>(selection_);
            const auto pair = std::ranges::find_if(rules_.pairs, [&](const DragPair& p) {
                return p.p == leg || p.n == leg;
            });
            if (pair == rules_.pairs.end() || !move_leg(next, board_, pair->p, delta, rules_.intent) ||
                !move_leg(next, board_, pair->n, delta, rules_.intent)) return false;
        }
        if (!legal(board_, next, rules_, options_, ref)) return false;
    }
    if (rules_.timing) {
        auto measured = measure_drag(next, rules_);
        if (measured.status != "pass" || measured.xsignals.empty()) return false;
        timing_ = std::move(measured);
    }
    shown_ = std::move(next);
    delta_ = delta;
    return true;
}

XSignalAuditReport PairPartDrag::timing() const {
    if (rules_.timing && state_ == State::Dragging) return measure_drag(shown_, rules_);
    return timing_;
}

bool PairPartDrag::preview_current() const {
    if (state_ != State::Dragging || !unchanged(board_, original_)) return false;
    if (!rules_.timing) return true;
    const auto current = timing();
    return current.status == "pass" && std::ranges::equal(current.xsignals, timing_.xsignals,
        [](const auto& a, const auto& b) {
            return a.timing_binding == b.timing_binding && a.delay_inputs == b.delay_inputs &&
                   a.total_delay_ps == b.total_delay_ps && a.delay_margin_ps == b.delay_margin_ps;
        });
}

bool PairPartDrag::finish() {
    if (same(delta_, {}) || !preview_current() || !preview(delta_)) return false;
    auto pads = shown_.pads;
    auto wires = shown_.fixed_wires;
    board_.pads.swap(pads);
    board_.fixed_wires.swap(wires);
    state_ = State::Applied;
    return true;
}

void PairPartDrag::cancel() {
    if (state_ != State::Dragging) return;
    shown_ = original_;
    if (rules_.timing) timing_ = measure_drag(shown_, rules_);
    delta_ = {};
    state_ = State::Closed;
}

bool PairPartDrag::undo() {
    if (state_ != State::Applied || !unchanged(board_, shown_)) return false;
    shown_ = original_;
    if (rules_.timing) timing_ = measure_drag(shown_, rules_);
    board_.pads.swap(original_.pads);
    board_.fixed_wires.swap(original_.fixed_wires);
    delta_ = {};
    state_ = State::Closed;
    return true;
}

}  // namespace kr
