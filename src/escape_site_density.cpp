// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/escape_site_density.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

#include "kr/route_tidy.hpp"
#include "obstacles.hpp"

namespace kr {
namespace {

bool valid_index(int n, std::size_t count) {
    return n >= 0 && static_cast<std::size_t>(n) < count;
}

// Give each site to at most one pad. An earlier pad can use a different site.
std::vector<int> unmatched(const std::vector<int>& pads, const std::vector<std::vector<int>>& choices,
                           int sites) {
    std::vector<int> owner(sites, -1), seen(sites, -1), blocked;
    for (int i = 0; i < static_cast<int>(pads.size()); ++i) {
        auto assign = [&](auto& self, int pad) -> bool {
            for (int site : choices[pad]) {
                if (seen[site] == i) continue;
                seen[site] = i;
                if (owner[site] < 0 || self(self, owner[site])) {
                    owner[site] = pad;
                    return true;
                }
            }
            return false;
        };
        if (!assign(assign, i)) blocked.push_back(pads[i]);
    }
    return blocked;
}

bool spans_layers(const Board& b, const EscapeDemand& d, int index) {
    if (!valid_index(index, b.vias.size())) return false;
    const auto& v = b.vias[index];
    const auto& net = b.nets[b.pads[d.pad].net];
    const int nl = static_cast<int>(b.layers.size());
    const auto raw = resolve_via_span(b, v);
    const auto span = effective_via_span(b, v);
    if (!raw.valid(nl) || !span.contains(d.source) || !span.contains(d.target) ||
        !(v.diameter > v.drill && v.drill > 0)) return false;
    const auto& rules = b.via_span_rules;
    const auto* pair = match_drill_pair(rules, v.kind, raw, net.class_name, nl);
    if (rules.enforce_drill_pairs && !pair) return false;
    if (v.backdrill_from >= 0 || v.backdrill_to >= 0) {
        const auto cut = normalize_span(v.backdrill_from, v.backdrill_to);
        if (!(rules.backdrill_allowed || (pair && pair->backdrill_allowed)) ||
            !cut.valid(nl) || !raw.contains(cut.from) || !raw.contains(cut.to) ||
            (cut.from != raw.from && cut.to != raw.to) || cut == raw) return false;
    }
    if (pair && (v.diameter < pair->min_diameter_um || v.drill < pair->min_drill_um)) return false;
    switch (v.kind) {
        case ViaKind::Through:
            return raw.is_full_through(nl) && (v.layer_from >= 0 || (v.top == 0 && (v.bot == 0 || v.bot == nl - 1)));
        case ViaKind::Blind: return raw.touches_outer(nl) && !raw.is_full_through(nl);
        case ViaKind::Buried: return !raw.touches_outer(nl);
        case ViaKind::Micro: return raw.layer_step() <= (pair ? pair->max_microvia_span : 1);
    }
    return false;
}

bool on_target(const Board& b, const EscapeDemand& d, Vec2 p) {
    bool has_plane = false;
    for (const auto& plane : b.planes) {
        if (plane.net != b.pads[d.pad].net || plane.layer != d.target) continue;
        has_plane = true;
        if (point_in_polygon(p, plane.outline, plane.windows)) return true;
    }
    return !has_plane;  // Without a plane polygon the request specifies a layer only.
}

bool needs_via(const Board& b, const EscapeDemand& d) {
    const auto& pad = b.pads[d.pad];
    return !pad.on_layer(d.target) || !on_target(b, d, pad.pos);
}

void add(EscapeShortage& sum, const EscapeShortage& s, int sign) {
    sum.tracks += sign * s.tracks;
    sum.pad_allowance += sign * s.pad_allowance;
    sum.distinct_sites += sign * s.distinct_sites;
}

}  // namespace

struct EscapeSiteDensity::State {
    Board b;
    EscapeGrid grid;
    RouterOptions options;
    std::unique_ptr<detail::StaticChecker> fixed;
    std::vector<std::vector<int>> stacks;
    Box bounds;
    double side, margin;
    int nx, ny;
    std::map<std::string, std::vector<int>> parts;
    std::vector<int> request;
    std::vector<std::vector<int>> limits;
    std::vector<std::set<int>> nearby;
    std::vector<EscapeTile> tiles;
    EscapeShortage total;
    std::size_t updated = 0;

    State(Board board, EscapeGrid g, const RouterOptions& opt)
        : b(std::move(board)), grid(std::move(g)), options(opt), bounds(b.outline_bbox()),
          side(grid.pitch * grid.cells_per_side), request(b.pads.size(), -1), limits(b.pads.size()) {
        if (bounds.empty() || b.layers.empty() || !(grid.pitch > 0 && std::isfinite(side)) ||
            grid.cells_per_side < 1 || grid.cells_per_side > 32)
            throw std::invalid_argument("Invalid escape grid");
        const double cols = std::ceil((bounds.x1 - bounds.x0) / side);
        const double rows = std::ceil((bounds.y1 - bounds.y0) / side);
        if (!(cols > 0 && rows > 0 && cols * rows <= 1000000))
            throw std::invalid_argument("Invalid escape tile count");
        nx = static_cast<int>(cols);
        ny = static_cast<int>(rows);
        nearby.resize(nx * ny);
        tiles.resize(nx * ny);
        stacks.resize(grid.demands.size());
        for (int i = 0; i < static_cast<int>(grid.demands.size()); ++i) {
            const auto& d = grid.demands[i];
            if (!valid_index(d.pad, b.pads.size()) || request[d.pad] >= 0 ||
                !valid_index(b.pads[d.pad].net, b.nets.size()) || !valid_index(d.source, b.layers.size()) ||
                !valid_index(d.target, b.layers.size()) || !b.pads[d.pad].on_layer(d.source) ||
                !bounds.contains(b.pads[d.pad].pos) || !valid_length_um(d.reach) ||
                d.track_cells < 0 || d.track_cells > grid.cells_per_side * grid.cells_per_side)
                throw std::invalid_argument("Invalid pad escape demand");
            request[d.pad] = i;
            for (int v = 0; v < static_cast<int>(b.vias.size()); ++v) {
                if (b.vias[v].kind == ViaKind::Through ? v != b.nets[b.pads[d.pad].net].via
                                                       : !options.allow_partial_vias) continue;
                if (spans_layers(b, d, v)) stacks[i].push_back(v);
            }
        }
        for (int i = 0; i < static_cast<int>(grid.limits.size()); ++i) {
            const auto& l = grid.limits[i];
            if (!valid_index(l.pad, b.pads.size()) || !valid_index(l.anchor, b.pads.size()) ||
                !valid_length_um(l.maximum) || !(distance(l) <= l.maximum))
                throw std::invalid_argument("Invalid pin distance");
            limits[l.pad].push_back(i);
            limits[l.anchor].push_back(i);
        }

        // The checker indexes only fixed geometry. The tile index holds all pad shapes.
        std::vector<std::vector<LayerShape>> shapes(b.pads.size());
        auto swap_shapes = [&] {
            for (std::size_t i = 0; i < b.pads.size(); ++i) b.pads[i].copper.swap(shapes[i]);
        };
        swap_shapes();
        fixed = std::make_unique<detail::StaticChecker>(b, detail::with_margin(options));
        swap_shapes();
        double radius = b.default_width / 2;
        for (const auto& v : b.vias) radius = std::max(radius, v.diameter / 2);
        double gap = detail::net_clearance(b, -1, options);
        for (int i = 0; i < static_cast<int>(b.nets.size()); ++i)
            gap = std::max(gap, detail::net_clearance(b, i, options));
        margin = radius + std::max(gap, options.hole_clearance_um + options.clearance_margin_um);
        for (int i = 0; i < static_cast<int>(b.pads.size()); ++i) {
            parts[b.pads[i].ref].push_back(i);
            index(i, true, nullptr);
        }
        for (int t = 0; t < nx * ny; ++t) refresh(t);
    }

    double distance(const EscapePinLimit& l) const {
        return norm(b.pads[l.pad].pos - b.pads[l.anchor].pos);
    }

    int column(double x) const {
        return std::clamp(detail::floor_to_cell((x - bounds.x0) / side), 0, nx - 1);
    }
    int row(double y) const {
        return std::clamp(detail::floor_to_cell((y - bounds.y0) / side), 0, ny - 1);
    }

    void index(int i, bool insert, std::set<int>* changed) {
        const auto& pad = b.pads[i];
        Box box;
        box.add(pad.pos);
        for (const auto& c : pad.copper) box.add(c.shape.bbox());
        box = box.inflated(margin);
        for (int y = row(box.y0); y <= row(box.y1); ++y) {
            for (int x = column(box.x0); x <= column(box.x1); ++x) {
                const int t = y * nx + x;
                if (insert) nearby[t].insert(i);
                else nearby[t].erase(i);
                if (changed) changed->insert(t);
            }
        }
    }

    bool clear(int tile, int layer, Vec2 p, int net, const ViaPadstack* via) const {
        const double r = (via ? via->diameter : b.default_width) / 2;
        const double drill = via ? via->drill : 0;
        const auto disk = Shape::circle(p, r);
        if (!fixed->clear(net, layer, via != nullptr, disk, drill)) return false;
        const double gap = detail::net_clearance(b, net, options);
        for (int i : nearby[tile]) {
            const auto& pad = b.pads[i];
            for (const auto& c : pad.copper) {
                if (c.layer >= 0 && c.layer != layer) continue;
                const double dist = dist_point_shape(p, c.shape);
                if (via && net == pad.net) {
                    if (dist > r) continue;
                    const bool multi = std::any_of(pad.copper.begin(), pad.copper.end(),
                        [layer](const LayerShape& s) { return s.layer != layer; });
                    if (b.forbid_via_in_pad || !evaluate_via_in_pad(b, pad, net, multi, via->plugged_or_capped,
                                                                    b.via_span_rules.via_in_pad).allowed)
                        return false;
                } else if (dist < r + std::max(gap, detail::net_clearance(b, pad.net, options)) ||
                           (via && dist < drill / 2 + options.hole_clearance_um + options.clearance_margin_um)) {
                    return false;
                }
            }
        }
        return true;
    }

    bool legal(int tile, const EscapeDemand& d, Vec2 p) const {
        const auto& pad = b.pads[d.pad];
        if (norm(p - pad.pos) > d.reach || !on_target(b, d, p)) return false;
        const auto& candidates = stacks[request[d.pad]];
        return std::any_of(candidates.begin(), candidates.end(), [&](int v) {
            const auto& via = b.vias[v];
            const auto span = resolve_via_span(b, via);
            for (int layer = span.from; layer <= span.to; ++layer)
                if (!clear(tile, layer, p, pad.net, &via)) return false;
            return true;
        });
    }

    void refresh(int t) {
        ++updated;
        auto& tile = tiles[t];
        add(total, tile.shortage, -1);
        tile = {};
        tile.layers.resize(b.layers.size());
        std::vector<int> pads;
        for (int i : nearby[t]) {
            const auto pos = b.pads[i].pos;
            if (request[i] < 0 || row(pos.y) * nx + column(pos.x) != t) continue;
            const auto& d = grid.demands[request[i]];
            auto& layer = tile.layers[d.source];
            layer.track_cells += d.track_cells;
            if (needs_via(b, d)) {
                ++layer.pads_that_need_vias;
                pads.push_back(i);
            }
        }
        std::vector<std::vector<int>> choices(pads.size());
        const int n = grid.cells_per_side;
        for (int j = 0; j < n * n; ++j) {
            const Vec2 p{bounds.x0 + (t % nx) * side + (j % n + 0.5) * grid.pitch,
                         bounds.y0 + (t / nx) * side + (j / n + 0.5) * grid.pitch};
            if (!bounds.contains(p)) continue;
            for (int l = 0; l < static_cast<int>(b.layers.size()); ++l)
                if (clear(t, l, p, -1, nullptr)) ++tile.layers[l].free_cells;
            bool available = false;
            for (std::size_t k = 0; k < pads.size(); ++k) {
                if (!legal(t, grid.demands[request[pads[k]]], p)) continue;
                choices[k].push_back(j);
                available = true;
            }
            if (available) ++tile.distinct_sites;
        }
        tile.blocked_pads = unmatched(pads, choices, n * n);
        for (const auto& layer : tile.layers) {
            const int deficit = layer.track_cells - layer.free_cells;
            tile.shortage.tracks += std::max(0, deficit);
            tile.shortage.pad_allowance += std::max(0, deficit + layer.pads_that_need_vias);
        }
        tile.shortage.distinct_sites = tile.shortage.tracks + static_cast<int>(tile.blocked_pads.size());
        add(total, tile.shortage, 1);
    }
};

EscapeSiteDensity::EscapeSiteDensity(Board board, EscapeGrid grid, const RouterOptions& options)
    : state_(std::make_unique<State>(std::move(board), std::move(grid), options)) {}

EscapeSiteDensity::~EscapeSiteDensity() = default;
const Board& EscapeSiteDensity::board() const { return state_->b; }
const std::vector<EscapeTile>& EscapeSiteDensity::tiles() const { return state_->tiles; }
EscapeShortage EscapeSiteDensity::shortage() const { return state_->total; }
std::size_t EscapeSiteDensity::updated_tiles() const { return state_->updated; }

bool EscapeSiteDensity::move(const std::string& ref, Vec2 delta) {
    auto& s = *state_;
    s.updated = 0;
    const auto it = s.parts.find(ref);
    if (ref.empty() || it == s.parts.end()) return false;
    auto position = [&](int i) {
        const auto& pad = s.b.pads[i];
        return pad.ref == ref ? pad.pos + delta : pad.pos;
    };
    for (int i : it->second) {
        if (!s.bounds.contains(position(i)) || !s.b.inside_outline(position(i))) return false;
        for (int j : s.limits[i]) {
            const auto& l = s.grid.limits[j];
            if (!(norm(position(l.pad) - position(l.anchor)) <= l.maximum)) return false;
        }
    }
    if (delta.x == 0 && delta.y == 0) return true;
    std::set<int> changed;
    Transform shift;
    shift.offset = delta;
    for (int i : it->second) {
        s.index(i, false, &changed);
        auto& pad = s.b.pads[i];
        pad.pos = pad.pos + delta;
        for (auto& c : pad.copper) c.shape = shift.apply(c.shape);
        s.index(i, true, &changed);
    }
    for (int t : changed) s.refresh(t);
    return true;
}

namespace {

// Follow the actual tracks from the pad to a via. A nearby via alone does not give access.
bool has_access(const Board& b, const EscapeDemand& d, const NetRoute& route) {
    if (!needs_via(b, d)) return true;
    const auto& pad = b.pads[d.pad];
    std::vector<Shape> connected, segments;
    for (const auto& c : pad.copper)
        if (c.layer == d.source || c.layer < 0) connected.push_back(c.shape);
    for (const auto& w : route.wires) {
        if (w.layer != d.source) continue;
        for (std::size_t j = 1; j < w.pts.size(); ++j)
            segments.push_back(Shape::capsule(w.pts[j - 1], w.pts[j], w.width / 2));
    }
    for (std::size_t i = 0; i < connected.size(); ++i) {
        for (const auto& via : route.vias) {
            if (norm(via.pos - pad.pos) > d.reach || !spans_layers(b, d, via.padstack) ||
                !on_target(b, d, via.pos)) continue;
            if (shapes_connect(connected[i], Shape::circle(via.pos, b.vias[via.padstack].diameter / 2)))
                return true;
        }
        for (std::size_t j = segments.size(); j > 0; --j) {
            if (!shapes_connect(connected[i], segments[j - 1])) continue;
            connected.push_back(std::move(segments[j - 1]));
            std::swap(segments[j - 1], segments.back());
            segments.pop_back();
        }
    }
    return false;
}

}  // namespace

bool EscapeCandidate::gains_without_loss(const EscapeCandidate& base) const {
    if (violations || vias > base.vias || length_um > base.length_um ||
        routed_by_group.size() != base.routed_by_group.size()) return false;
    for (std::size_t i = 0; i < routed_by_group.size(); ++i)
        if (routed_by_group[i] < base.routed_by_group[i]) return false;
    if (!std::includes(base.blocked_pads.begin(), base.blocked_pads.end(),
                       blocked_pads.begin(), blocked_pads.end())) return false;
    return measured_access > base.measured_access || connections_routed > base.connections_routed;
}

EscapeCandidate EscapeSiteDensity::evaluate(std::string name, RouteResult* routes) const {
    const auto& s = *state_;
    Board trial = s.b;
    if (!trial.via_span_rules.via_in_pad.active()) trial.forbid_via_in_pad = true;
    auto result = route_board(trial, s.options);
    EscapeCandidate report;
    report.name = std::move(name);
    report.predicted = s.total;
    report.connections_routed = result.connections_routed;
    report.violations = static_cast<int>(verify_routes(trial, result, s.options).size());
    const auto metrics = measure_tidy_metrics(trial, result);
    report.length_um = metrics.length_um;
    report.vias = metrics.vias;
    for (const auto& l : s.grid.limits)
        report.maximum_pin_distance_um = std::max(report.maximum_pin_distance_um, s.distance(l));
    std::set<int> blocked;
    for (const auto& tile : s.tiles)
        blocked.insert(tile.blocked_pads.begin(), tile.blocked_pads.end());
    std::set<int> groups;
    for (const auto& d : s.grid.demands) {
        const int net = trial.pads[d.pad].net;
        if (has_access(trial, d, result.nets.at(net))) {
            ++report.measured_access;
            if (blocked.contains(d.pad)) report.missed_access.push_back(d.pad);
        } else {
            report.blocked_pads.push_back(d.pad);
            groups.insert(net);
            if (!blocked.contains(d.pad)) report.false_access.push_back(d.pad);
        }
    }
    std::sort(report.blocked_pads.begin(), report.blocked_pads.end());
    report.blocked_groups.assign(groups.begin(), groups.end());
    for (int i = 0; i < static_cast<int>(result.nets.size()); ++i) {
        const auto& r = result.nets[i];
        report.routed_by_group.push_back(r.connections_routed);
        if (!r.complete() || r.connections_off_board) report.unrouted_groups.push_back(i);
    }
    if (routes) *routes = std::move(result);
    return report;
}

}  // namespace kr
