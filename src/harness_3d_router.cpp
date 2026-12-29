// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/harness_3d_router.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <queue>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace kr {
namespace {
using H = Harness3dRouter;
using P = H::Point;
using Segment = H::Segment;
using Path = std::vector<Segment>;
using Errors = std::set<std::string>;
using HZ = H::Hazard;
using Cover = H::Cover;
constexpr double eps = 1e-8;

P operator+(P a, P b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
P operator-(P a, P b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
P operator*(P a, double t) { return {a.x * t, a.y * t, a.z * t}; }
double dot(P a, P b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
double norm(P p) { return std::sqrt(dot(p, p)); }
P unit(P p) { return norm(p) > eps ? p * (1 / norm(p)) : P{}; }

constexpr std::array cover_names{"braided_pet_sleeve", "corrugated_conduit", "heat_shrink",
                                 "spiral_wrap", "high_temp_fiberglass", "edge_grommet"};

bool valid(double x) { return std::abs(x) <= 1e7; }
bool valid(P p) { return valid(p.x) && valid(p.y) && valid(p.z); }
bool valid(H::Box box) {
    const auto [a, b] = box;
    return valid(a) && valid(b) && a.x <= b.x && a.y <= b.y && a.z <= b.z;
}
bool valid(const std::string& id) {
    return !id.empty() && std::all_of(id.begin(), id.end(), [](unsigned char c) {
        return c >= 32 && c <= 126;
    });
}

void validate(const H::Enclosure& e) {
    if (!valid(e.interior) || e.branches.empty() || !(e.splice_pitch > eps))
        throw std::invalid_argument("invalid harness enclosure");
    for (double d : {e.clearance, e.thermal_clearance, e.emi_clearance, e.protection_range,
                     e.bend_keepout, e.stagger, e.splice_pitch})
        if (!valid(d) || d < 0) throw std::invalid_argument("invalid harness rule");
    if (e.stock.size() != cover_names.size()) throw std::invalid_argument("incomplete covering stock");
    for (const auto& [cover, item] : e.stock)
        if (cover < Cover{} || cover > Cover::edge_grommet || !valid(item.wall) || item.wall <= 0 ||
            !valid(item.g_per_m) || item.g_per_m <= 0) throw std::invalid_argument("invalid covering stock");
    for (const auto& [id, p] : e.nodes)
        if (!valid(id) || !valid(p)) throw std::invalid_argument("invalid harness node");
    for (P p : e.waypoints)
        if (!valid(p)) throw std::invalid_argument("invalid waypoint");
    for (const auto& o : e.obstacles)
        if (!valid(o.bounds) || !valid(o.temperature_c) || !valid(o.cylinder_radius) ||
            o.cylinder_radius < 0 || o.hazard < HZ::solid || o.hazard > HZ::flex)
            throw std::invalid_argument("invalid obstacle");
    std::set<std::string> ids;
    for (const auto& [id, b] : e.branches) {
        if (!valid(id) || b.wires.empty() || b.from.node == b.to.node ||
            (b.sleeve && (*b.sleeve < Cover{} || *b.sleeve > Cover::edge_grommet)))
            throw std::invalid_argument("invalid branch");
        for (const auto* port : {&b.from, &b.to})
            if (!e.nodes.contains(port->node) || !valid(port->normal) || !valid(port->strain_relief) ||
                port->strain_relief < 0 || (port->strain_relief > 0 && norm(port->normal) <= eps))
                throw std::invalid_argument("invalid connector");
        for (const auto& w : b.wires)
            if (!valid(w.od) || w.od <= eps || !valid(w.insulation_max_c) ||
                w.signal < H::Signal{} || w.signal > H::Signal::rf)
                throw std::invalid_argument("invalid wire");
        for (const auto& g : b.guides)
            if (!valid(g.entry) || !valid(g.exit) || norm(g.exit - g.entry) <= eps ||
                !valid(g.bore_od) || g.bore_od <= 0 || g.kind < H::Support{} || g.kind > H::Support::grommet)
                throw std::invalid_argument("invalid guide");
        for (const auto& s : b.splices) {
            if (!valid(s.id) || !ids.insert(s.id).second || s.leads.size() < 2 ||
                !valid(s.body_length) || s.body_length <= 0 || s.kind < H::Joint{} ||
                s.kind > H::Joint::solder_sleeve || (s.fixed_station && !valid(*s.fixed_station)))
                throw std::invalid_argument("invalid splice");
            for (const auto& l : s.leads)
                if (!valid(l.station) || !valid(l.copper_g_per_m) || l.copper_g_per_m <= 0)
                    throw std::invalid_argument("invalid splice lead");
        }
    }
}

double wall(P p, H::Box box) {
    const P a = p - box.low, b = box.high - p;
    return std::min({a.x, a.y, a.z, b.x, b.y, b.z});
}

double distance(P p, const H::Obstacle& o) {
    const auto [a, b] = o.bounds;
    const double dz = p.z - std::clamp(p.z, a.z, b.z);
    if (o.cylinder_radius > 0) {
        const P d = p - (a + b) * 0.5;
        const double dr = std::max(0., std::sqrt(d.x * d.x + d.y * d.y) - o.cylinder_radius);
        return std::sqrt(dr * dr + dz * dz);
    }
    return norm({p.x - std::clamp(p.x, a.x, b.x), p.y - std::clamp(p.y, a.y, b.y), dz});
}

// Distance to a convex set is convex and 1-Lipschitz. Subtract the remaining
// half interval to obtain a lower bound even for a minimizer between probes.
template<class F>
double minimum(P a, P b, F distance_to_set) {
    for (int i = 0; i < 72 && norm(b - a) > eps; ++i) {
        const P step = (b - a) * (1. / 3);
        if (distance_to_set(a + step) <= distance_to_set(b - step)) b = b - step;
        else a = a + step;
    }
    return distance_to_set((a + b) * 0.5) - norm(b - a) * 0.5;
}

struct Chord {
    P a, b;
    double padding;
};
std::vector<Chord> chords(const Segment& s) {
    if (!s.bend_radius) return {{s.start, s.end, 0}};
    const double angle = s.length / s.bend_radius;
    const int count = static_cast<int>(std::ceil(angle / 0.05));
    const double step = angle / count;
    const P radial = s.start - s.center;
    const P tangent = unit(s.end - s.center - radial * std::cos(angle)) * s.bend_radius;
    // The sagitta bounds the deviation of the entire minor arc from its chord.
    const double padding = s.bend_radius * (1 - std::cos(step / 2));
    std::vector<Chord> result;
    P prev = s.start;
    for (int i = 1; i <= count; ++i) {
        const P p = i == count ? s.end : s.center + radial * std::cos(i * step) + tangent * std::sin(i * step);
        result.push_back({prev, p, padding});
        prev = p;
    }
    return result;
}

double separation(const Chord& line, const Chord& other) {
    const P dir = unit(other.b - other.a);
    const double length = norm(other.b - other.a);
    return minimum(line.a, line.b, [&](P p) {
        const P d = p - other.a;
        return norm(d - dir * std::clamp(dot(d, dir), 0., length));
    }) - line.padding - other.padding;
}

std::optional<Cover> protection(HZ hazard) {
    switch (hazard) {
    case HZ::sharp_edge: return Cover::corrugated_conduit;
    case HZ::abrasion: return Cover::braided_pet_sleeve;
    case HZ::flex: return Cover::spiral_wrap;
    case HZ::hot: return Cover::high_temp_fiberglass;
    default: return {};
    }
}

void record(std::optional<double>& field, double gap) {
    field = std::min(field.value_or(gap), gap);
}

struct Bundle {
    double od = 0, factor = 5, rating = 1e7;
    bool hv = false, sensitive = false;
};
Bundle pack(const H::Enclosure& e, const H::Branch& b, Errors& errors) {
    Bundle bundle;
    const auto it = e.packing.find(b.wires.size());
    if (it == e.packing.end() || !(it->second > 0 && it->second <= 1)) {
        errors.insert("unknown_packing");
        return bundle;
    }
    for (const auto& w : b.wires) {
        bundle.od += w.od * w.od;
        bundle.rating = std::min(bundle.rating, w.insulation_max_c);
        using S = H::Signal;
        bundle.hv |= w.signal == S::hv_power;
        bundle.sensitive |= w.signal == S::sensitive_analog || w.signal == S::can || w.signal == S::rf;
        if (w.signal == S::shielded || w.signal == S::rf) bundle.factor = 8;
    }
    bundle.od = std::sqrt(bundle.od / it->second);
    if (!valid(bundle.od)) errors.insert("invalid_diameter");
    if (bundle.hv) bundle.factor = 10;
    if (bundle.hv && bundle.sensitive) errors.insert("emi");
    return bundle;
}

struct Corridor {
    const H::Enclosure& e;
    const H::Branch& branch;
    Bundle bundle;
    std::vector<Chord> segregated;

    // The same sweep is used for candidate edges and the final audit.
    bool check(Segment& s, Errors& errors, H::Audit& audit) const {
        const auto lines = chords(s);
        double boundary = std::numeric_limits<double>::infinity();
        double solid = boundary, hot = boundary, emi = boundary;
        std::set<Cover> layers;
        if (branch.sleeve) layers.insert(*branch.sleeve);
        if (s.strain_relief) layers.insert(Cover::heat_shrink);
        if (s.support == H::Support::grommet) layers.insert(Cover::edge_grommet);
        if (s.support == H::Support::p_clamp) layers.insert(Cover::braided_pet_sleeve);
        for (const auto& line : lines) {
            boundary = std::min(boundary, std::min(wall(line.a, e.interior), wall(line.b, e.interior)) - line.padding);
            for (const auto& other : segregated) emi = std::min(emi, separation(line, other));
        }
        std::vector<std::pair<Cover, double>> hazards;
        for (const auto& o : e.obstacles) {
            double gap = std::numeric_limits<double>::infinity();
            for (const auto& line : lines)
                gap = std::min(gap, minimum(line.a, line.b, [&](P p) { return distance(p, o); }) - line.padding);
            if (o.hazard == HZ::hot) {
                if (o.temperature_c > bundle.rating) hot = std::min(hot, gap);
            } else if (o.hazard != HZ::flex) {
                solid = std::min(solid, gap);
            }
            if (auto layer = protection(o.hazard)) hazards.emplace_back(*layer, gap);
        }
        // Recheck proximity after adding layers. A thicker envelope can enter
        // the protection range of a second hazard.
        for (;;) {
            s.outer_radius = bundle.od / 2;
            for (Cover c : layers) s.outer_radius += e.stock.at(c).wall;
            const auto before = layers.size();
            for (const auto& [layer, gap] : hazards)
                if (gap <= s.outer_radius + e.protection_range) layers.insert(layer);
            if (layers.size() == before) break;
        }
        s.covering.clear();
        for (Cover c : layers) {
            const auto& m = e.stock.at(c);
            s.covering.push_back({c, 2 * m.wall, m.g_per_m, s.length, s.length * m.g_per_m / 1000});
        }
        bool ok = true;
        auto verify = [&](std::optional<double>& field, double gap, double required, const char* reason) {
            if (!std::isfinite(gap)) return;
            record(field, gap);
            if (gap + eps < required) {
                errors.insert(reason);
                ok = false;
            }
        };
        verify(audit.clearance, boundary - s.outer_radius, e.clearance, "enclosure");
        verify(audit.clearance, solid - s.outer_radius, e.clearance, "obstacle");
        verify(audit.thermal, hot - s.outer_radius, e.thermal_clearance, "thermal");
        verify(audit.emi, emi - s.outer_radius, e.emi_clearance, "emi");
        if (s.bend_radius)
            verify(audit.bend_margin, s.bend_radius - 2 * s.outer_radius * bundle.factor, 0, "bend_radius");
        return ok;
    }
};

Segment straight(P a, P b) {
    Segment s{a, b};
    s.length = norm(b - a);
    return s;
}

// Include detours on all six faces, including paths over and under a part.
// Project vertices onto connector rays so the first and last lines are tangent.
std::vector<P> vertices(const Corridor& c, P start, P finish, P out, P back, double radius) {
    std::vector<P> nodes{start, finish};
    auto add = [&](P p) {
        if (wall(p, c.e.interior) < c.bundle.od / 2 + c.e.clearance - eps) return;
        if (std::none_of(nodes.begin(), nodes.end(), [&](P q) { return norm(p - q) < eps; }))
            nodes.push_back(p);
    };
    for (P p : c.e.waypoints) add(p);
    for (const auto& o : c.e.obstacles) {
        if (o.hazard == HZ::flex || (o.hazard == HZ::hot && o.temperature_c <= c.bundle.rating)) continue;
        const auto [a, b] = o.bounds;
        const P center = (a + b) * 0.5;
        P span = (b - a) * 0.5;
        if (o.cylinder_radius) span.x = span.y = o.cylinder_radius;
        const double margin = c.bundle.od / 2 + (o.hazard == HZ::hot ? c.e.thermal_clearance : c.e.clearance)
                              + radius * 0.35 + 0.1;
        span = span + P{margin, margin, margin};
        for (double i : {-1., 1.})
            for (double j : {-1., 1.}) {
                add(center + P{i * span.x, j * span.y, 0});
                add(center + P{i * span.x, 0, j * span.z});
                add(center + P{0, i * span.y, j * span.z});
                for (double k : {-1., 1.}) add(center + P{i * span.x, j * span.y, k * span.z});
            }
    }
    const auto n = nodes.size();
    auto ray = [&](P p, P dir) {
        if (!norm(dir)) return;
        add(p + dir * radius);
        for (std::size_t i = 0; i < n; ++i) {
            const double t = dot(nodes[i] - p, dir);
            if (t > eps) add(p + dir * t);
        }
    };
    ray(start, out);
    ray(finish, back);
    return nodes;
}

// Complete the incoming line and a tangent circular fillet. The outgoing
// tangent point is carried forward so consecutive bends cannot overlap.
bool turn(const Corridor& c, P tail, P corner, P next, P incoming, double radius,
          Path& path, P& tangent, Errors& errors) {
    const P direction = unit(next - corner);
    const double cosine = std::clamp(dot(incoming, direction), -1., 1.);
    // Collinear intermediate nodes add no geometry to the visibility graph.
    if (cosine > 1 - 1e-14) return false;
    if (cosine < -1 + 1e-12) {
        errors.insert("bend_radius");
        return false;
    }
    const double angle = std::acos(cosine);
    const double trim = radius * std::tan(angle / 2);
    if (trim > norm(corner - tail) + eps || trim > norm(next - corner) + eps) {
        errors.insert("bend_radius");
        return false;
    }
    const P entry = corner - incoming * trim;
    tangent = corner + direction * trim;
    H::Audit trial;
    if (norm(entry - tail) > eps) {
        auto line = straight(tail, entry);
        if (!c.check(line, errors, trial)) return false;
        path.push_back(std::move(line));
    }
    Segment arc{entry, tangent};
    arc.center = entry + unit(direction - incoming * cosine) * radius;
    arc.bend_radius = radius;
    arc.length = radius * angle;
    if (!c.check(arc, errors, trial)) return false;
    path.push_back(std::move(arc));
    return true;
}

bool aligned(P normal, P direction) {
    return !norm(normal) || norm(normal - direction) < eps;
}

// A* over directed edges, scored by untrimmed polyline length. Keep distinct
// arrival trims because a shorter route can consume more of the next edge.
bool search(const Corridor& c, P start, P finish, P out, P back, double radius,
            Path& result, Errors& errors) {
    if (norm(start - finish) <= eps)
        return aligned(out, back * -1) || !norm(back);
    H::Audit trial;
    for (P p : {start, finish}) {
        auto end = straight(p, p);
        if (!c.check(end, errors, trial)) return false;
    }
    const P direct = unit(finish - start);
    if (aligned(out, direct) && aligned(back, direct * -1)) {
        auto line = straight(start, finish);
        if (c.check(line, errors, trial)) {
            result.push_back(std::move(line));
            return true;
        }
    }
    const auto nodes = vertices(c, start, finish, out, back, radius);
    struct State {
        double estimate, cost;
        std::size_t previous, current, serial;
        P tail;
        Path path;
        bool operator<(const State& b) const {
            return std::tie(estimate, current, previous, serial) >
                   std::tie(b.estimate, b.current, b.previous, b.serial);
        }
    };
    std::priority_queue<State> queue;
    std::size_t serial = 0, transitions = 0;
    queue.push({norm(finish - start), 0, 0, 0, serial++, start, {}});
    std::set<std::tuple<std::size_t, std::size_t, double>> visited;
    while (!queue.empty()) {
        const State state = queue.top();
        queue.pop();
        const P p = nodes[state.current];
        if (!visited.emplace(state.previous, state.current, norm(state.tail - p)).second) continue;
        if (state.current == 1) {
            auto line = straight(state.tail, finish);
            if (line.length > eps && !c.check(line, errors, trial)) continue;
            result.insert(result.end(), state.path.begin(), state.path.end());
            if (line.length > eps) result.push_back(std::move(line));
            return true;
        }
        const P incoming = unit(p - nodes[state.previous]);
        for (std::size_t i = 1; i < nodes.size(); ++i) {
            if (i == state.current || i == state.previous || (!state.current && i == 1)) continue;
            if (++transitions > c.e.transition_limit) {
                errors.insert("search_limit");
                return false;
            }
            const P q = nodes[i], direction = unit(q - p);
            if (!state.current && !aligned(out, direction)) continue;
            if (i == 1 && !aligned(back, direction * -1)) continue;
            P tangent = p;
            Path path = state.path;
            if (state.current && !turn(c, state.tail, p, q, incoming, radius, path, tangent, errors)) continue;
            const double cost = state.cost + norm(q - p);
            queue.push({cost + norm(finish - q), cost, state.current, i, serial++, tangent, std::move(path)});
        }
    }
    return false;
}

bool leg(const Corridor& c, P start, P finish, P out, P back, Path& path, Errors& errors) {
    Errors rejected;
    double od = c.bundle.od;
    if (c.branch.sleeve) od += 2 * c.e.stock.at(*c.branch.sleeve).wall;
    if (search(c, start, finish, out, back, od * c.bundle.factor, path, rejected)) return true;
    // If a fillet picked up additional protection, retry at the conservative
    // fully protected diameter for the hazards present in this enclosure.
    std::set<Cover> possible;
    for (const auto& o : c.e.obstacles)
        if (auto layer = protection(o.hazard)) possible.insert(*layer);
    double protected_od = od;
    for (Cover cover : possible)
        if (c.branch.sleeve != cover) protected_od += 2 * c.e.stock.at(cover).wall;
    if (protected_od > od && rejected.contains("bend_radius") && !rejected.contains("search_limit") &&
        search(c, start, finish, out, back, protected_od * c.bundle.factor, path, rejected)) return true;
    errors.insert(rejected.begin(), rejected.end());
    errors.insert("inaccessible");
    return false;
}

void route_branch(const Corridor& c, H::Run& run, Errors& errors, H::Audit& audit) {
    const auto& b = c.branch;
    run.from = b.from.node;
    run.to = b.to.node;
    run.bare_od = c.bundle.od;
    run.bend_factor = c.bundle.factor;
    run.insulation_max_c = c.bundle.rating;
    const P source = c.e.nodes.at(run.from), target = c.e.nodes.at(run.to);
    P out = unit(b.from.normal);
    const P back = unit(b.to.normal);
    P p = source + out * b.from.strain_relief;
    const P q = target + back * b.to.strain_relief;
    auto relief = [&](P a, P end) {
        auto s = straight(a, end);
        s.strain_relief = true;
        run.path.push_back(std::move(s));
    };
    if (b.from.strain_relief) relief(source, p);
    for (const auto& guide : b.guides) {
        const P axis = unit(guide.exit - guide.entry);
        if (!leg(c, p, guide.entry, out, axis * -1, run.path, errors)) return;
        auto s = straight(guide.entry, guide.exit);
        s.support = guide.kind;
        c.check(s, errors, audit);
        const double margin = guide.bore_od - 2 * s.outer_radius;
        record(audit.bore_margin, margin);
        if (margin < -eps) errors.insert("bore_diameter");
        run.path.push_back(std::move(s));
        out = axis;
        p = guide.exit;
    }
    if (!leg(c, p, q, out, back, run.path, errors)) return;
    if (b.to.strain_relief) relief(q, target);
    if (run.path.empty()) errors.insert("inaccessible");
    for (auto& s : run.path) {
        c.check(s, errors, audit);
        run.length += s.length;
    }
}

// A splice body must lie on one uninterrupted straight. Distances to bends
// are measured along the centerline, including across guide boundaries.
std::optional<P> site(const H::Enclosure& e, const H::Run& run, double station, double half) {
    std::optional<P> point;
    double start = 0;
    for (const auto& s : run.path) {
        const double end = start + s.length;
        if (s.bend_radius) {
            if (station + half > start - e.bend_keepout + eps &&
                station - half < end + e.bend_keepout - eps) return {};
        } else if (!s.support && !s.strain_relief && station - half >= start - eps &&
                   station + half <= end + eps) {
            const P dir = unit(s.end - s.start);
            point = s.start + dir * (station - start);
            for (const auto& o : e.obstacles)
                if (o.hazard == HZ::flex &&
                    minimum(*point - dir * half, *point + dir * half,
                            [&](P p) { return distance(p, o); }) <= s.outer_radius) return {};
        }
        start = end;
    }
    return point;
}

struct Choice {
    H::Placement placement;
    double length, grams;
    std::size_t parent;
    bool operator<(const Choice& b) const {
        return std::tie(length, grams, placement.station) <
               std::tie(b.length, b.grams, b.placement.station);
    }
};

// Ordered dynamic program. The cheapest compatible prefix is monotone in
// station, so each row takes linear time even when preferences coincide.
void place(const H::Enclosure& e, const H::Branch& b, H::Run& run, Errors& errors) {
    std::vector<std::vector<Choice>> rows;
    double previous_half = 0;
    for (const auto& joint : b.splices) {
        for (const auto& lead : joint.leads)
            if (lead.station < 0 || lead.station > run.length + eps) {
                errors.insert("splice_lead");
                return;
            }
        const double half = joint.body_length / 2;
        const double spacing = std::max(e.stagger, half + previous_half);
        previous_half = half;
        std::size_t cursor = 0, best = 0;
        std::vector<Choice> row;
        bool legal_site = false;
        auto consider = [&](double station) {
            const auto p = site(e, run, station, half);
            if (!p) return;
            legal_site = true;
            Choice choice{{joint.id, joint.kind, *p, station, 0, 0}, 0, 0, 0};
            for (const auto& lead : joint.leads) {
                const double length = std::abs(station - lead.station);
                choice.placement.copper_length += length;
                choice.placement.copper_grams += length * lead.copper_g_per_m / 1000;
            }
            choice.length = choice.placement.copper_length;
            choice.grams = choice.placement.copper_grams;
            if (!rows.empty()) {
                const auto& prev = rows.back();
                while (cursor < prev.size() && prev[cursor].placement.station + spacing <= station + eps) {
                    if (prev[cursor] < prev[best]) best = cursor;
                    ++cursor;
                }
                if (!cursor) return;
                choice.parent = best;
                choice.length += prev[best].length;
                choice.grams += prev[best].grams;
            }
            row.push_back(std::move(choice));
        };
        if (joint.fixed_station) consider(*joint.fixed_station);
        else {
            if (run.length / e.splice_pitch > 1000000) {
                errors.insert("splice_grid_limit");
                return;
            }
            for (std::size_t i = 0; i * e.splice_pitch <= run.length; ++i) consider(i * e.splice_pitch);
        }
        if (row.empty()) {
            errors.insert(legal_site ? "splice_stagger" : "splice_exclusion");
            return;
        }
        rows.push_back(std::move(row));
    }
    if (rows.empty()) return;
    const auto& last = rows.back();
    auto index = static_cast<std::size_t>(std::min_element(last.begin(), last.end()) - last.begin());
    for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
        run.splices.push_back((*it)[index].placement);
        index = (*it)[index].parent;
    }
    std::reverse(run.splices.begin(), run.splices.end());
}

}  // namespace

Harness3dRouter::Result Harness3dRouter::route(const Enclosure& e) {
    validate(e);
    Result result;
    result.audit.clearance_rule = e.clearance;
    result.audit.thermal_rule = e.thermal_clearance;
    result.audit.emi_rule = e.emi_clearance;
    result.audit.bend_keepout = e.bend_keepout;
    result.audit.stagger = e.stagger;
    std::map<std::string, Bundle> bundles;
    for (const auto& [name, branch] : e.branches) {
        Errors errors;
        const auto bundle = pack(e, branch, errors);
        Corridor c{e, branch, bundle, {}};
        for (const auto& [id, previous] : result.runs) {
            const auto& other = bundles.at(id);
            if (!(bundle.hv && other.sensitive) && !(other.hv && bundle.sensitive)) continue;
            for (const auto& segment : previous.path)
                for (auto line : chords(segment)) {
                    line.padding += segment.outer_radius;
                    c.segregated.push_back(line);
                }
        }
        Run run;
        if (errors.empty()) route_branch(c, run, errors, result.audit);
        if (errors.empty()) place(e, branch, run, errors);
        if (errors.empty()) {
            for (std::size_t i = 1; i < run.splices.size(); ++i) {
                const double bodies = (branch.splices[i].body_length + branch.splices[i - 1].body_length) / 2;
                record(result.audit.stagger_margin, run.splices[i].station - run.splices[i - 1].station
                                                    - std::max(e.stagger, bodies));
            }
            bundles.emplace(name, bundle);
            result.runs.emplace(name, std::move(run));
        } else {
            result.audit.violations[name] = {errors.begin(), errors.end()};
        }
    }
    if (!result.ok()) result.runs.clear();
    return result;
}

std::string Harness3dRouter::Result::json() const {
    constexpr std::array joints{"ultrasonic_weld", "crimp_butt", "solder_sleeve"};
    constexpr std::array supports{"clip", "p_clamp", "grommet"};
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(8);
    auto point = [&](Point p) { out << '[' << p.x << ',' << p.y << ',' << p.z << ']'; };
    auto metric = [&](const char* key, std::optional<double> value) {
        out << ',' << std::quoted(key) << ':';
        if (value) out << *value;
        else out << "null";
    };
    out << R"({"units":"mm","audit":{"ok":)" << (ok() ? "true" : "false");
    metric("clearance_rule", audit.clearance_rule);
    metric("thermal_rule", audit.thermal_rule);
    metric("emi_rule", audit.emi_rule);
    metric("bend_keepout", audit.bend_keepout);
    metric("stagger", audit.stagger);
    metric("stagger_margin", audit.stagger_margin);
    metric("clearance", audit.clearance);
    metric("thermal", audit.thermal);
    metric("emi", audit.emi);
    metric("bend_margin", audit.bend_margin);
    metric("bore_margin", audit.bore_margin);
    out << R"(,"violations":[)";
    bool comma = false;
    for (const auto& [id, codes] : audit.violations)
        for (const auto& code : codes) {
            if (comma) out << ',';
            comma = true;
            out << R"({"branch":)" << std::quoted(id) << R"(,"code":)" << std::quoted(code) << '}';
        }
    out << R"(]},"branches":[)";
    comma = false;
    for (const auto& [id, run] : runs) {
        if (comma) out << ',';
        comma = true;
        out << R"({"id":)" << std::quoted(id) << R"(,"from":)" << std::quoted(run.from)
            << R"(,"to":)" << std::quoted(run.to) << R"(,"length":)" << run.length
            << R"(,"bare_od":)" << run.bare_od << R"(,"bend_factor":)" << run.bend_factor
            << R"(,"insulation_max_c":)" << run.insulation_max_c << R"(,"path":[)";
        for (const auto& s : run.path) {
            if (&s != &run.path.front()) out << ',';
            out << R"({"start":)";
            point(s.start);
            out << R"(,"end":)";
            point(s.end);
            if (s.bend_radius) {
                out << R"(,"center":)";
                point(s.center);
            }
            if (s.support) out << R"(,"support":)" << std::quoted(supports.at(static_cast<std::size_t>(*s.support)));
            out << R"(,"strain_relief":)" << (s.strain_relief ? "true" : "false")
                << R"(,"length":)" << s.length << R"(,"outer_radius":)" << s.outer_radius
                << R"(,"bend_radius":)" << s.bend_radius << R"(,"covering_bom":[)";
            for (const auto& cut : s.covering) {
                if (&cut != &s.covering.front()) out << ',';
                out << R"({"material":)" << std::quoted(cover_names.at(static_cast<std::size_t>(cut.material)))
                    << R"(,"added_od":)" << cut.added_od << R"(,"g_per_m":)" << cut.g_per_m
                    << R"(,"cut_length":)" << cut.length << R"(,"grams":)" << cut.grams << '}';
            }
            out << "]}";
        }
        out << R"(],"splices":[)";
        for (const auto& sp : run.splices) {
            if (&sp != &run.splices.front()) out << ',';
            out << R"({"id":)" << std::quoted(sp.id) << R"(,"kind":)"
                << std::quoted(joints.at(static_cast<std::size_t>(sp.kind))) << R"(,"position":)";
            point(sp.position);
            out << R"(,"station":)" << sp.station << R"(,"copper_length":)" << sp.copper_length
                << R"(,"copper_grams":)" << sp.copper_grams << '}';
        }
        out << "]}";
    }
    out << "]}";
    return out.str();
}
}  // namespace kr
