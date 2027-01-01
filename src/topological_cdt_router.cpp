// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/topological_cdt_router.hpp"

#include "kr/copper_connected.hpp"
#include "kr/cut_capacity.hpp"
#include "kr/ses_writer.hpp"
#include "kr/route_tidy.hpp"
#include "obstacles.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <tuple>
#include <queue>
#include <set>

namespace kr {
namespace {
using cuts::Nm;
using cuts::Point;
using Edge = std::pair<Point, Point>;
using Face = std::array<Point, 3>;
using Index = std::size_t;

Nm nm(double um) { return std::llround(um * 1000); }
Point point(Vec2 v) { return {nm(v.x), nm(v.y)}; }
Vec2 vec(Point p) { return {p.x / 1000.0, p.y / 1000.0}; }
Vec2 unit(Vec2 v) { return v * (1 / norm(v)); }
Edge edge(Point a, Point b) { return std::minmax(a, b); }
Face face(Point a, Point b, Point c) {
    Face f{a, b, c};
    std::sort(f.begin(), f.end());
    return f;
}
bool crosses(Edge e, Edge f) {
    return exact::crossing(e.first, e.second, f.first, f.second) == exact::Crossing::Cross;
}

// Each edge stores the opposite vertex of each incident face. Split both
// faces when a new site lies on their common edge. Keep the old diagonal
// for cocircular sites. The order of insertion is lexicographic.
struct Mesh {
    std::map<Edge, std::set<Point>> sides;
    std::set<Face> faces;
    std::set<Edge> fixed;
    std::vector<Edge> pending;

    void update(Face f, bool add) {
        if (add) faces.insert(f);
        else faces.erase(f);
        for (Index i = 0; i < 3; ++i) {
            Edge e = edge(f[(i + 1) % 3], f[(i + 2) % 3]);
            if (add) {
                sides[e].insert(f[i]);
                pending.push_back(e);
            } else {
                sides[e].erase(f[i]);
                if (sides[e].empty()) sides.erase(e);
            }
        }
    }

    bool flip(Edge e, bool force) {
        auto it = sides.find(e);
        if (it == sides.end() || it->second.size() != 2 || fixed.contains(e)) return false;
        auto [a, b] = e;
        Point c = *it->second.begin(), d = *it->second.rbegin();
        if (!crosses(e, {c, d})) return false;
        if (!force && exact::incircle(a, b, c, d) * exact::orientation(a, b, c) <= 0) return false;
        update(face(a, b, c), false);
        update(face(a, b, d), false);
        update(face(c, d, a), true);
        update(face(c, d, b), true);
        return true;
    }

    void legalize() {
        while (!pending.empty()) {
            Edge e = pending.back();
            pending.pop_back();
            flip(e, false);
        }
    }

    void insert(Point p) {
        std::vector<Face> remove;
        // Inside the frame each product is at most (2.02e9)^2.
        auto side = [p](Point a, Point b) {
            return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
        };
        for (auto f : faces) {
            Nm x = side(f[0], f[1]), y = side(f[1], f[2]), z = side(f[2], f[0]);
            if (std::min({x, y, z}) >= 0 || std::max({x, y, z}) <= 0) {
                remove.push_back(f);
                if ((x && y && z) || remove.size() == 2) break;
            }
        }
        for (auto f : remove) {
            update(f, false);
            for (Index i = 0; i < 3; ++i) {
                Point a = f[i], b = f[(i + 1) % 3];
                if (exact::orientation(a, b, p)) update(face(a, b, p), true);
            }
        }
        legalize();
    }

    bool constrain(Edge target) {
        // Recover the segment by flipping crossed diagonals. Refuse
        // intersecting constraints and stop if a pass makes no progress.
        for (Index pass = 0; !sides.contains(target); ++pass) {
            if (pass >= faces.size()) return false;
            std::vector<Edge> crossed;
            for (const auto& [e, ends] : sides)
                if (crosses(e, target)) crossed.push_back(e);
            bool changed = false;
            for (Edge e : crossed) changed |= flip(e, true);
            if (!changed) return false;
        }
        fixed.insert(target);
        legalize();
        return true;
    }
};

struct Shell {
    Edge axis;
    Nm radius;
    int net;
    Nm floor;
};
struct Lane {
    int net;
    Point start, end;
    Nm width;
    std::vector<Edge> path;
};
struct Portal {
    std::vector<Index> users;
    Nm history = 0;
};
struct Step {
    Index to;
    Edge cut;
};

struct Channel {
    cuts::Layout rules;
    std::map<Point, Nm> radii, floors;
    std::vector<Shell> shells;
    std::vector<Lane> lanes;
    std::set<Edge> walls;
    std::map<Edge, Portal> portals;
    std::vector<Face> faces;
    std::vector<std::vector<Step>> dual;
    CdtStats& stats;

    explicit Channel(CdtStats& s) : stats(s) {}

    void shape(const Shape& s, int net, Nm floor, bool pad = false) {
        // A terminal must have an exit. A polygon around its centre
        // would disconnect it from every face outside the pad. Use
        // one enclosing disk for the cut and the true shell for pulls.
        if (pad && s.kind != Shape::Kind::Circle) {
            auto box = s.bbox();
            Vec2 centre{(box.x0 + box.x1) / 2, (box.y0 + box.y1) / 2};
            Point p = point(centre);
            Nm r = nm(norm(Vec2{box.x1, box.y1} - centre)) + 1;
            radii[p] = std::max(radii[p], r);
            floors[p] = std::max(floors[p], floor);
        }
        auto add = [&](Vec2 a, Vec2 b, Nm radius) {
            Edge e = edge(point(a), point(b));
            shells.push_back({e, radius, net, floor});
            if (pad && s.kind != Shape::Kind::Circle) return;
            for (Point p : {e.first, e.second}) {
                radii[p] = std::max(radii[p], radius);
                floors[p] = std::max(floors[p], floor);
            }
            if (e.first != e.second) walls.insert(e);
        };
        if (s.kind == Shape::Kind::Polygon) {
            for (Index i = 0; i < s.pts.size(); ++i) add(s.pts[i], s.pts[(i + 1) % s.pts.size()], 0);
        } else {
            add(s.a, s.kind == Shape::Kind::Circle ? s.a : s.b, nm(s.r));
        }
    }

    bool build() {
        // Add the perpendicular cut to each nearby straight board edge.
        // A cut to a distant corner alone can hide a closed channel.
        const auto sites = radii;
        for (const auto& item : shells) {
            auto [u, v] = item.axis;
            if (u == v || item.radius || item.net >= 0) continue;
            if (u.x != v.x && u.y != v.y) continue;
            for (const auto& site : sites) {
                Point p = site.first;
                Point q = u.x == v.x ? Point{u.x, p.y} : Point{p.x, u.y};
                if (u < q && q < v && norm(vec(q) - vec(p)) <= 4000) {
                    radii.try_emplace(q, 0);
                    floors[q] = std::max(floors[q], item.floor);
                }
            }
        }
        if (radii.size() > 480) return false;
        Mesh mesh;
        // The frame encloses all valid board coordinates. The board
        // boundary and each obstacle segment are separate constraints.
        constexpr Nm m = 1'010'000'000;
        Point a{-m, -m}, b{m, -m}, c{m, m}, d{-m, m};
        mesh.update(face(a, b, c), true);
        mesh.update(face(a, c, d), true);
        for (const auto& [p, r] : radii) mesh.insert(p);
        for (Edge e : walls) {
            Point prev = e.first;
            for (auto it = radii.upper_bound(prev); it != radii.end() && it->first <= e.second; ++it) {
                if (exact::orientation(e.first, e.second, it->first)) continue;
                if (!mesh.constrain({prev, it->first})) return false;
                prev = it->first;
            }
        }
        stats.constraints += mesh.fixed.size();
        faces.assign(mesh.faces.begin(), mesh.faces.end());
        stats.triangles += faces.size();
        dual.resize(faces.size());
        for (const auto& [e, ends] : mesh.sides) {
            if (ends.size() != 2 || mesh.fixed.contains(e)) continue;
            if (!radii.contains(e.first) || !radii.contains(e.second)) continue;
            auto id = [&](Point p) {
                return static_cast<Index>(std::lower_bound(faces.begin(), faces.end(), face(e.first, e.second, p)) -
                                          faces.begin());
            };
            Index i = id(*ends.begin()), j = id(*ends.rbegin());
            dual[i].push_back({j, e});
            dual[j].push_back({i, e});
        }
        return true;
    }

    // Order lanes in the direction of the cut. Use the same adjacent
    // gaps as Item 847. Compare the full demand to the exact distance.
    std::vector<Index> order(Edge e, Index next) {
        auto ids = portals[e].users;
        ids.push_back(next);
        Vec2 axis = vec(e.second) - vec(e.first);
        auto key = [&](Index i) {
            const Lane& l = lanes[i];
            Vec2 d = vec(l.end) - vec(l.start);
            Vec2 normal{-d.y, d.x};
            if (dot(normal, axis) < 0) normal = normal * -1;
            return std::pair{dot(unit(normal), vec(l.start) - vec(e.first)), i};
        };
        std::sort(ids.begin(), ids.end(), [&](Index i, Index j) { return key(i) < key(j); });
        return ids;
    }

    Nm demand(Edge e, const std::vector<Index>& ids) {
        std::vector<std::pair<int, Nm>> runs;
        for (Index i : ids) runs.emplace_back(lanes[i].net + 1, lanes[i].width);
        return rules.packed_width(0, 0, runs, floors[e.first], floors[e.second]);
    }

    bool search(Index i) {
        Lane& l = lanes[i];
        using Entry = std::pair<Nm, Index>;
        std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
        std::vector<Nm> cost(faces.size(), std::numeric_limits<Nm>::max());
        std::vector<Step> previous(faces.size());
        for (Index j = 0; j < faces.size(); ++j)
            if (std::binary_search(faces[j].begin(), faces[j].end(), l.start)) {
                cost[j] = 0;
                queue.emplace(0, j);
            }
        while (!queue.empty()) {
            auto [g, j] = queue.top();
            queue.pop();
            if (cost[j] != g) continue;
            if (std::binary_search(faces[j].begin(), faces[j].end(), l.end)) {
                while (cost[j]) {
                    auto [from, e] = previous[j];
                    l.path.push_back(e);
                    portals[e].users = order(e, i);
                    j = from;
                }
                std::reverse(l.path.begin(), l.path.end());
                return true;
            }
            for (auto [k, e] : dual[j]) {
                if (cost[k] <= g) continue;
                Portal& gate = portals[e];
                Nm required = radii.at(e.first) + radii.at(e.second) + demand(e, order(e, i));
                if (exact::contact(e.first, e.first, e.second, required) == exact::Contact::Inside) {
                    ++stats.full_cuts;
                    if (!gate.users.empty()) gate.history += l.width;
                    continue;
                }
                Vec2 mid = (vec(e.first) + vec(e.second)) * 0.5;
                Nm score = g + l.width + gate.history + nm(dist_point_segment(mid, vec(l.start), vec(l.end)));
                if (score >= cost[k]) continue;
                previous[k] = {j, e};
                cost[k] = score;
                queue.emplace(score, k);
            }
        }
        return false;
    }

    bool negotiate() {
        for (Index round = 0; round < lanes.size() + 2; ++round) {
            ++stats.rounds;
            for (auto& [e, p] : portals) p.users.clear();
            for (Lane& l : lanes) l.path.clear();
            Index j = 0;
            while (j < lanes.size() && search((round + j) % lanes.size())) ++j;
            if (j == lanes.size()) return true;
        }
        ++stats.rejected_groups;
        return false;
    }

    using Bands = std::vector<std::vector<Point>>;

    // Keep each knot on its cut. All lanes read the same previous
    // positions. Project them in cut order so they cannot swap places.
    Bands relax() {
        Bands bands;
        for (const auto& l : lanes) {
            bands.emplace_back(l.path.size() + 2, l.start);
            bands.back().back() = l.end;
        }
        for (int pass = 0; pass <= 16; ++pass) {
            Bands next = bands;
            for (const auto& [e, gate] : portals) {
                if (gate.users.empty()) continue;
                if (!pass && gate.users.size() > 1) ++stats.shared_cuts;
                Vec2 a = vec(e.first), v = vec(e.second) - a, dir = unit(v);
                Nm free = std::max<Nm>(0, nm(norm(v)) - radii.at(e.first) - radii.at(e.second) - demand(e, gate.users));
                Nm offset = radii.at(e.first), used = 0;
                int last = 0;
                for (Index id : gate.users) {
                    const auto& l = lanes[id];
                    Index j = 1 + static_cast<Index>(std::find(l.path.begin(), l.path.end(), e) - l.path.begin());
                    offset += std::max(last ? 0 : floors[e.first], rules.gap(last, l.net + 1));
                    Nm base = offset + (l.width + 1) / 2;
                    Nm desired = free / 2;
                    if (pass) {
                        Vec2 p = vec(bands[id][j - 1]), q = vec(bands[id][j + 1]);
                        // The straight line between the neighbours pulls the knot.
                        double u = std::abs(cross(dir, p - a)), w = std::abs(cross(dir, q - a));
                        Vec2 target = (u + w > 0) ? p + (q - p) * (u / (u + w)) : (p + q) * 0.5;
                        Nm pull = nm(dot(target - a, dir)) - base;
                        Nm old = nm(dot(vec(bands[id][j]) - a, dir)) - base;
                        Nm reserve = std::min<Nm>(free / 4, 60000);
                        desired = std::clamp((old + pull) / 2, reserve, free - reserve);
                    }
                    used = std::max(used, desired);
                    next[id][j] = point(a + dir * ((base + used) / 1000.0));
                    offset += l.width;
                    last = l.net + 1;
                }
            }
            if (pass) {
                // Stop a pull before a chord cuts through a round shell.
                // Keep both ends of a blocked span at their previous sites.
                for (Index i = 0; i < lanes.size(); ++i) {
                    for (Index j = 1; j < next[i].size(); ++j) {
                        if (!clear(next[i][j - 1], next[i][j], i, next) &&
                            clear(bands[i][j - 1], bands[i][j], i, bands)) {
                            next[i][j - 1] = bands[i][j - 1];
                            next[i][j] = bands[i][j];
                        }
                    }
                }
            }
            bands.swap(next);
        }
        return bands;
    }

    bool clear(Point a, Point b, Index i, const Bands& bands) const {
        const Lane& l = lanes[i];
        for (auto [axis, r, net, floor] : shells) {
            if (net == l.net) continue;
            Nm gap = std::max(floor, rules.gap(net + 1, l.net + 1));
            if (cuts::detail::too_close(a, b, axis.first, axis.second, l.width + 2 * (r + gap))) return false;
        }
        for (Index k = 0; k < lanes.size(); ++k) {
            if (i == k) continue;
            Nm pitch = l.width + lanes[k].width + 2 * rules.gap(l.net + 1, lanes[k].net + 1);
            for (Index j = 1; j < bands[k].size(); ++j)
                if (cuts::detail::too_close(a, b, bands[k][j - 1], bands[k][j], pitch)) return false;
        }
        return true;
    }

    // A shortcut must cross all skipped portals. Otherwise it
    // can change the homotopy or use capacity that the search did not book.
    bool corridor(Index i, Index start, Index end, const std::vector<Point>& path) const {
        for (Index j = start + 1; j < end; ++j) {
            auto [a, b] = lanes[i].path[j - 1];
            if (exact::crossing(path[start], path[end], a, b) == exact::Crossing::Apart) return false;
        }
        return true;
    }

    // At the mouth of a narrow bus, the straight approach can clip a
    // corner pad. Extend the common span past the first and last cuts.
    // Give the outside lanes more room to turn. Check every lane against
    // the original cuts and all the new spans before accepting the fan.
    bool fan(const Bands& knots, Bands& result) const {
        if (lanes.size() < 2) return false;
        Vec2 axis = unit(vec(lanes.front().end) - vec(lanes.front().start));
        std::vector<Edge> gates;
        for (Edge e : lanes.front().path) {
            if (portals.at(e).users.size() == lanes.size() &&
                std::abs(dot(axis, unit(vec(e.second) - vec(e.first)))) < 0.01)
                gates.push_back(e);
        }
        if (gates.size() < 2) return false;
        const auto& users = portals.at(gates.front()).users;
        Bands trial;
        for (Index i = 0; i < lanes.size(); ++i) {
            const Lane& l = lanes[i];
            auto knot = [&](Edge e) {
                auto it = std::find(l.path.begin(), l.path.end(), e);
                return vec(knots[i][1 + static_cast<Index>(it - l.path.begin())]);
            };
            Vec2 a = knot(gates.front()), z = knot(gates.back());
            Vec2 side = vec(gates.front().second) - vec(gates.front().first);
            Index rank = static_cast<Index>(std::find(users.begin(), users.end(), i) - users.begin());
            if (dot(a - vec(l.start), side) < 0) rank = lanes.size() - 1 - rank;
            if (dot(axis, z - a) <= 0 || dot(axis, vec(l.end) - vec(l.start)) <= 0) return false;
            double pitch = (l.width + rules.gap(0, l.net + 1)) / 1000.0;
            Vec2 advance = axis * (pitch * (2 + rank));
            trial.push_back({l.start, point(a - advance), point(z + advance), l.end});
        }
        for (Index i = 0; i < lanes.size(); ++i) {
            const auto& p = trial[i];
            for (Index j = 1; j < p.size(); ++j)
                if (p[j] == p[j - 1] || !clear(p[j - 1], p[j], i, trial)) return false;
            Index j = 1;
            for (auto [a, b] : lanes[i].path) {
                while (j < p.size() && exact::crossing(p[j - 1], p[j], a, b) == exact::Crossing::Apart) ++j;
                if (j == p.size()) return false;
            }
        }
        result.swap(trial);
        return true;
    }

    bool tighten(Bands& bands) const {
        for (Index i = 0; i < lanes.size(); ++i) {
            auto& path = bands[i];
            std::vector<Point> out{path.front()};
            Index j = 0;
            while (j + 1 < path.size()) {
                Index k = path.size() - 1;
                while (k > j && (!corridor(i, j, k, path) || !clear(path[j], path[k], i, bands))) --k;
                if (k == j) return false;
                if (out.back() != path[k]) out.push_back(path[k]);
                j = k;
            }
            path.swap(out);
        }
        return true;
    }
};

// Approximate a symmetric Euler bend with four circular sections. The
// heading changes by 1, 3, 3, 1 eighths of the turn. Bisect unit vectors
// to avoid platform-dependent trigonometric functions. Equal chords and
// reflection symmetry put both ends at the same setback from the corner.
bool realize(const std::vector<Point>& path, int layer, double width, double fraction, NetRoute& out) {
    Point last = path.front();
    auto line = [&](Point end) {
        if (last != end) out.wires.push_back({layer, width, {vec(last), vec(end)}});
        last = end;
    };
    for (Index j = 1; j + 1 < path.size(); ++j) {
        Vec2 p = vec(path[j]), u = p - vec(path[j - 1]), v = vec(path[j + 1]) - p;
        double setback = std::min(norm(u), norm(v)) * fraction;
        u = unit(u);
        v = unit(v);
        if (dot(u, v) < -0.95) return false;
        Vec2 mid = unit(u + v);
        std::array<Vec2, 5> tangent{u, unit(u + unit(u + mid)), mid, unit(v + unit(v + mid)), v};
        std::array<Vec2, 4> chord{};
        Vec2 sum{};
        for (Index k = 0; k < chord.size(); ++k) {
            chord[k] = unit(tangent[k] + tangent[k + 1]);
            sum = sum + chord[k];
        }
        double length = norm((u + v) * setback) / norm(sum);
        Vec2 start = p - u * setback;
        line(point(start));
        for (Index k = 0; k < chord.size(); ++k) {
            Vec2 end = start + chord[k] * length;
            // The midpoint lies on the bisector of the two end tangents.
            Vec2 t = unit(tangent[k] + chord[k]);
            Point m = point(start + t * (0.5 * length / dot(t, chord[k])));
            Point z = point(end);
            if (exact::orientation(last, m, z) * exact::orientation(path[j - 1], path[j], path[j + 1]) <= 0)
                return false;
            // Limit the tangent error after rounding. Reject very short
            // sections if the rounded midpoint changes the heading.
            Vec2 dir = unit(vec(z) - vec(last));
            auto tangent_error = [&](Vec2 half, Vec2 expected) {
                Vec2 axis = unit(half);
                return norm(axis * (2 * dot(axis, dir)) - dir - expected);
            };
            if (tangent_error(vec(m) - vec(last), tangent[k]) > 0.0001 ||
                tangent_error(vec(z) - vec(m), tangent[k + 1]) > 0.0001) return false;
            out.arcs.push_back({layer, width, vec(last), vec(m), vec(z)});
            start = end;
            last = z;
        }
    }
    line(path.back());
    out.connections = out.connections_routed = 1;
    return true;
}

double length(const NetRoute& route) {
    double result = 0;
    for (const auto& w : route.wires)
        for (Index j = 1; j < w.pts.size(); ++j) result += norm(w.pts[j] - w.pts[j - 1]);
    for (const auto& a : route.arcs) {
        KiCadArc arc;
        arc.start_um = a.start;
        arc.mid_um = a.mid;
        arc.end_um = a.end;
        result += arc.length_um();
    }
    return result;
}

// Check the same quantized chords that the session writer emits.
// The native verifier also checks the actual three-point arcs.
bool session_clear(const Channel& ch, const Board& b, RouteResult copy, const RouterOptions& opt) {
    const double scale = b.units_per_um();
    if (!(scale > 0)) return false;
    auto snap = [scale](double v) { return std::round(v * scale) / scale; };
    for (const auto& l : ch.lanes) {
        auto& nr = copy.nets[l.net];
        for (const auto& a : nr.arcs) {
            KiCadArc curve;
            curve.start_um = a.start;
            curve.mid_um = a.mid;
            curve.end_um = a.end;
            curve.width_um = a.width;
            RoutedWire w{a.layer, a.width, {a.start}};
            for (const auto& c : curve.chords(false)) w.pts.push_back(c.end_um);
            nr.wires.push_back(std::move(w));
        }
        nr.arcs.clear();
        for (auto& w : nr.wires) {
            w.width = snap(w.width);
            for (auto& p : w.pts) p = {snap(p.x), snap(p.y)};
        }
        if (!copper_connected(b, copy, l.net)) return false;
    }
    return detail::verify_routes_raw(b, copy, detail::with_margin(opt)).empty();
}

bool commit(Channel& ch, const Board& b, RouteResult& r, const RouterOptions& opt, int layer) {
    if (!ch.build() || !ch.negotiate()) return false;
    ++ch.stats.realizations;
    const auto knots = ch.relax();
    auto bands = knots;
    if (!ch.tighten(bands) && !ch.fan(knots, bands)) return false;
    for (double fraction : {0.42, 0.24, 0.12}) {
        RouteResult trial = r;
        bool ok = true;
        Index arcs = 0;
        for (Index i = 0; i < ch.lanes.size(); ++i) {
            const auto& l = ch.lanes[i];
            const auto& old = r.nets[l.net];
            NetRoute proposal;
            if (!realize(bands[i], layer, l.width / 1000.0, fraction, proposal) ||
                (old.complete() && old.vias.empty() && nm(length(proposal)) >= nm(length(old)))) {
                ok = false;
                break;
            }
            arcs += proposal.arcs.size();
            trial.set_net_counts(l.net, 1, 1, 0);
            trial.nets[l.net] = std::move(proposal);
            if (!copper_connected(b, trial, l.net)) ok = false;
        }
        if (!ok || !detail::verify_routes_raw(b, trial, detail::with_margin(opt)).empty() ||
            !session_clear(ch, b, trial, opt) || !check_ses_clearance_preservation(b, trial).ok) continue;
        ch.stats.accepted += ch.lanes.size();
        ch.stats.arcs += arcs;
        r = std::move(trial);
        return true;
    }
    return false;
}
}  // namespace

CdtStats route_topological_cdt(const Board& b, RouteResult& r, const RouterOptions& opt,
                               const std::vector<int>& nets) {
    CdtStats stats;
    if (!opt.topological_cdt || !opt.verify || b.boundaries.empty() || b.nets.size() != r.nets.size()) return stats;
    const auto margins = detail::with_margin(opt);
    const auto items = detail::build_static_items(b, margins, true);
    auto keep = collect_protected_intent(b, r, opt);
    for (const auto& wire : b.fixed_wires) keep.locked_nets.insert(wire.net);
    for (const auto& via : b.fixed_vias) keep.locked_nets.insert(via.net);
    for (const auto& plane : b.planes) keep.locked_nets.insert(plane.net);
    std::set<std::string> names;
    for (const Net& net : b.nets) names.insert(net.name);
    std::map<int, std::vector<Lane>> groups;
    std::set<int> seen;
    for (int n : nets) {
        if (static_cast<Index>(n) >= b.nets.size() || !seen.insert(n).second) continue;
        const Net& net = b.nets[n];
        const NetRoute& old = r.nets[n];
        std::string mate = net.name;
        if (mate.ends_with("_P")) mate.back() = 'N';
        else if (mate.ends_with("_N")) mate.back() = 'P';
        else if (mate.ends_with('+')) mate.back() = '-';
        else if (mate.ends_with('-')) mate.back() = '+';
        if (mate != net.name && names.contains(mate)) continue;
        if (keep.locked_nets.contains(n) || keep.locked_net_names.contains(net.name) ||
            keep.diff_pair_nets.contains(n) || keep.tuned_nets.contains(n)) continue;
        if (net.pads.size() != 2 || old.connections != 1 || old.fanout || old.connections_existing ||
            !old.arcs.empty() || !(net.width >= 0.001 && net.width <= 1000000) ||
            !(net.min_width >= 0 && net.min_width <= 1000000)) continue;
        const auto& a = b.pads[net.pads[0]];
        const auto& z = b.pads[net.pads[1]];
        auto [start, end] = edge(point(a.pos), point(z.pos));
        if (start == end || (old.complete() && old.vias.empty() && length(old) <= norm(z.pos - a.pos))) continue;
        const Nm width = static_cast<Nm>(std::ceil(std::max(net.width, net.min_width) * 1000));
        for (int l = 0; l < static_cast<int>(b.layers.size()); ++l)
            if (a.on_layer(l) && z.on_layer(l)) groups[l].push_back({n, start, end, width, {}});
    }

    // Bound the local search. Try open connections and via detours first.
    // A failed group leaves all its input copper in place.
    Index attempts = 0, scanned = 0;
    std::set<int> committed;
    for (auto& [layer, lanes] : groups) {
        auto key = [&](const Lane& l) {
            const auto& old = r.nets[l.net];
            return std::tuple{old.complete(), old.vias.empty(), nm(norm(vec(l.start) - vec(l.end))), l.start, l.net};
        };
        std::sort(lanes.begin(), lanes.end(), [&](auto& a, auto& z) { return key(a) < key(z); });
        std::set<int> done;
        for (const Lane& seed : lanes) {
            if (done.contains(seed.net) || committed.contains(seed.net)) continue;
            if (++scanned > 64 || attempts == 16) return stats;
            Channel ch(stats);
            ch.rules.clearance = nm(margins.min_clearance_um + margins.clearance_margin_um);
            ch.rules.net_clearance.push_back(ch.rules.clearance);
            for (int n = 0; n < static_cast<int>(b.nets.size()); ++n)
                ch.rules.net_clearance.push_back(nm(detail::net_clearance(b, n, margins)));
            Box window;
            std::set<int> active;
            for (const Lane& l : lanes) {
                if (committed.contains(l.net) || done.contains(l.net) || norm(vec(seed.start) - vec(l.start)) > 3000 ||
                    norm(vec(seed.end) - vec(l.end)) > 3000) continue;
                ch.lanes.push_back(l);
                active.insert(l.net);
                for (Point p : {l.start, l.end}) {
                    ch.radii[p] = 0;
                    window.add(vec(p));
                }
                if (ch.lanes.size() == 8) break;
            }
            // Limit the mesh to the endpoint box plus a local margin.
            // Include a whole boundary if the current board is small.
            window = window.inflated(1500);
            const bool local = b.pads.size() > 64;
            auto add = [&](const Shape& shape, int net, Nm gap, bool pad = false) {
                Box box = shape.bbox().inflated(500);
                if (!local || (box.x0 <= window.x1 && box.x1 >= window.x0 &&
                               box.y0 <= window.y1 && box.y1 >= window.y0))
                    ch.shape(shape, net, gap, pad);
            };
            using Kind = detail::StaticItem::Kind;
            for (const auto& item : items)
                if ((item.layer < 0 || item.layer == layer) && item.kind != Kind::ViaKeepout)
                    add(item.shape, item.net, nm(item.clearance), item.kind == Kind::Pad);
            for (int n = 0; n < static_cast<int>(b.nets.size()); ++n) {
                if (active.contains(n)) continue;
                const auto& nr = r.nets[n];
                Nm gap = ch.rules.net_clearance[n + 1];
                for (const auto& a : nr.arcs) {
                    if (a.layer != layer) continue;
                    KiCadArc arc;
                    arc.start_um = a.start;
                    arc.mid_um = a.mid;
                    arc.end_um = a.end;
                    arc.width_um = a.width;
                    for (const auto& c : arc.chords(true))
                        add(Shape::capsule(c.start_um, c.end_um, c.width_um / 2), n, gap);
                }
                for (const auto& v : nr.vias)
                    add(Shape::circle(v.pos, b.vias[v.padstack].diameter / 2), n, gap);
                for (const auto& w : nr.wires)
                    if (w.layer == layer)
                        for (Index k = 1; k < w.pts.size(); ++k)
                            add(Shape::capsule(w.pts[k - 1], w.pts[k], w.width / 2), n, gap);
            }
            done.insert(seed.net);
            if (ch.radii.size() > 320 || std::any_of(ch.radii.begin(), ch.radii.end(), [](auto& entry) {
                    auto [x, y] = entry.first;
                    return x < -1000000000 || x > 1000000000 || y < -1000000000 || y > 1000000000;
                })) continue;
            ++attempts;
            if (commit(ch, b, r, opt, layer)) committed.insert(active.begin(), active.end());
        }
    }
    return stats;
}
}  // namespace kr
