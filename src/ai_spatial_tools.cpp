// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_spatial_tools.hpp"

#include "aperture_check.hpp"
#include "kr/commutation_loop.hpp"
#include "kr/decoupling_names.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <optional>
#include <queue>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace kr::ai_spatial {
namespace {
using detail::plot_json_string;
using std::string;
using std::vector;
constexpr double inf = std::numeric_limits<double>::infinity();

void check_cancel(const std::atomic_bool* flag) {
    if (flag && *flag) throw std::runtime_error("Board check stopped");
}

string number(double v) {
    if (!std::isfinite(v)) return "null";
    char buf[64];
    return {buf, std::to_chars(buf, buf + sizeof(buf), v == 0 ? 0 : v).ptr};
}

string point(Vec2 p) {
    return "{\"x_mm\":" + number(p.x / 1000) + ",\"y_mm\":" + number(p.y / 1000) + "}";
}

string array(const vector<string>& rows) {
    string out = "[";
    for (const auto& row : rows) {
        if (out.size() > 1) out += ',';
        out += row;
    }
    return out + "]";
}

struct Report {
    const Snapshot& s;
    string name;
    string operator()(const string& fields, const string& status = "Assessed") const {
        return "{\"schema_version\":1,\"tool_name\":" + plot_json_string(name) +
               ",\"board_sha256\":" + plot_json_string(s.board_sha256) +
               ",\"status\":" + plot_json_string(status) + "," + fields + "}";
    }
    string missing(const string& reason) const {
        return (*this)("\"reason\":" + plot_json_string(reason), "Unassessed");
    }
};

bool valid(int i, const auto& items) {
    return i >= 0 && static_cast<std::size_t>(i) < items.size();
}

Vec2 nearest(Vec2 p, Vec2 a, Vec2 b) {
    const auto d = b - a;
    return dot(d, d) == 0 ? a : a + d * std::clamp(dot(p - a, d) / dot(d, d), 0., 1.);
}

struct Segment {
    Vec2 a, b;
    int layer, net;
    double width;
    std::size_t wire;
};

vector<Segment> tracks(const Board& b, int net = -1) {
    vector<Segment> out;
    for (std::size_t j = 0; j < b.fixed_wires.size(); ++j) {
        const auto& w = b.fixed_wires[j];
        if (net >= 0 && net != w.net) continue;
        if (w.pts.size() == 1) out.push_back({w.pts.front(), w.pts.front(), w.layer, w.net, w.width, j});
        for (std::size_t i = 1; i < w.pts.size(); ++i)
            out.push_back({w.pts[i - 1], w.pts[i], w.layer, w.net, w.width, j});
    }
    return out;
}

bool contains(const Pad& pad, int layer, Vec2 p) {
    for (const auto& c : pad.copper)
        if ((c.layer < 0 || c.layer == layer) && point_in_shape(p, c.shape)) return true;
    return false;
}

struct Path {
    vector<Vec2> points;
    double length = 0, width = 0;
    int vias = 0;
};

// One graph per queried net. Split centreline crossings and T junctions before
// routing. A via is a hub only on its effective span. Pads join at their
// origins through the actual landing points, never by net name alone.
class Copper {
    struct Edge {
        int to;
        double width;
    };
    struct Node {
        Vec2 pos;
        bool via;
        vector<Edge> edges;
    };
    vector<Node> nodes;
    std::map<const Pad*, int> pins;

    int node(Vec2 p, bool via = false) {
        nodes.push_back({p, via, {}});
        return static_cast<int>(nodes.size()) - 1;
    }
    void join(int u, int v, double width = 0) {
        nodes[u].edges.push_back({v, width});
        nodes[v].edges.push_back({u, width});
    }

public:
    Copper(const Board& b, int net, const std::atomic_bool* cancel = nullptr) {
        const auto segs = tracks(b, net);
        vector<vector<int>> cuts(segs.size());
        for (const auto& p : b.pads)
            if (p.net == net) pins[&p] = node(p.pos);
        for (const auto& via : b.fixed_vias) {
            check_cancel(cancel);
            if (via.net != net || !valid(via.padstack, b.vias)) continue;
            const int hub = node(via.pos, true);
            const auto span = effective_via_span(b, via);
            // Passing an unused barrel on the same layer costs zero vias.
            std::map<int, int> landings;
            auto landing = [&](int layer) {
                auto [it, added] = landings.try_emplace(layer);
                if (added) {
                    it->second = node(via.pos);
                    join(it->second, hub);
                }
                return it->second;
            };
            for (const auto& [p, id] : pins)
                for (int l = span.from; l <= span.to && l >= 0; ++l)
                    if (contains(*p, l, via.pos)) {
                        join(id, landing(l));
                        break;
                    }
            for (std::size_t i = 0; i < segs.size(); ++i) {
                const auto& s = segs[i];
                if (span.contains(s.layer) && dist_point_segment(via.pos, s.a, s.b) <= kZeroGap)
                    cuts[i].push_back(landing(s.layer));
            }
        }
        for (std::size_t i = 0; i < segs.size(); ++i) {
            check_cancel(cancel);
            const auto& s = segs[i];
            auto& ids = cuts[i];
            ids.push_back(node(s.a));
            ids.push_back(node(s.b));
            for (const auto& [p, id] : pins) {
                const Vec2 q = nearest(p->pos, s.a, s.b);
                if (contains(*p, s.layer, q)) {
                    ids.push_back(node(q));
                    join(id, ids.back());
                }
            }
            for (std::size_t j = i + 1; j < segs.size(); ++j) {
                const auto& t = segs[j];
                if (s.layer != t.layer || !segments_intersect(s.a, s.b, t.a, t.b)) continue;
                auto contact = [&](Vec2 q) {
                    const int id = node(q);
                    ids.push_back(id);
                    cuts[j].push_back(id);
                };
                const auto d = s.b - s.a, e = t.b - t.a;
                const double den = cross(d, e);
                if (den != 0)
                    contact(s.a + d * (cross(t.a - s.a, e) / den));
                else
                    for (auto p : {s.a, s.b, t.a, t.b})
                        if (dist_point_segment(p, s.a, s.b) <= kZeroGap &&
                            dist_point_segment(p, t.a, t.b) <= kZeroGap)
                            contact(p);
            }
            std::stable_sort(ids.begin(), ids.end(), [&](int a, int c) {
                return dot(nodes[a].pos - s.a, s.b - s.a) < dot(nodes[c].pos - s.a, s.b - s.a);
            });
            for (std::size_t k = 1; k < ids.size(); ++k) join(ids[k - 1], ids[k], s.width);
        }
    }

    Path between(const Pad& from, const Pad& to) const {
        const int start = pins.at(&from), end = pins.at(&to);
        using Cost = std::pair<double, int>;
        using Entry = std::pair<Cost, int>;
        vector<Cost> cost(nodes.size(), {inf, 0});
        vector<Edge> prev(nodes.size(), {-1, 0});
        std::priority_queue<Entry, vector<Entry>, std::greater<>> queue;
        cost[start] = {0, 0};
        queue.push({cost[start], start});
        while (!queue.empty()) {
            auto [c, u] = queue.top();
            queue.pop();
            if (u == end) break;
            if (c != cost[u]) continue;
            for (auto [v, w] : nodes[u].edges) {
                Cost next{c.first + norm(nodes[u].pos - nodes[v].pos), c.second + nodes[v].via};
                if (next >= cost[v]) continue;
                cost[v] = next;
                prev[v] = {u, w};
                queue.push({next, v});
            }
        }
        if (!std::isfinite(cost[end].first)) return {};
        Path result;
        result.length = cost[end].first;
        result.vias = cost[end].second;
        for (int i = end; i != -1; i = prev[i].to) {
            if (prev[i].width > 0 && (result.width == 0 || prev[i].width < result.width))
                result.width = prev[i].width;
            if (result.points.empty() || norm(nodes[i].pos - result.points.back()) > kZeroGap)
                result.points.push_back(nodes[i].pos);
        }
        std::reverse(result.points.begin(), result.points.end());
        return result;
    }
};

Path leg(const Snapshot& snapshot, int net, const string& from, const string& to) {
    const auto& b = snapshot.board;
    Copper graph(b, net, snapshot.cancelled);
    Path best;
    for (const auto& a : b.pads)
        if (a.net == net && a.ref == from)
            for (const auto& z : b.pads)
                if (z.net == net && z.ref == to) {
                    auto path = graph.between(a, z);
                    if (!path.points.empty() && (best.points.empty() || path.length < best.length))
                        best = std::move(path);
                }
    return best;
}
}  // namespace

std::optional<Box> pad_bounds(const Pad& pad) {
    Box box;
    for (const auto& layer : pad.copper) box.add(layer.shape.bbox());
    if (box.empty()) return std::nullopt;
    return box;
}

std::optional<double> routed_pad_length_um(const Board& b, std::size_t from, std::size_t to) {
    if (from >= b.pads.size() || to >= b.pads.size()) return std::nullopt;
    const auto& a = b.pads[from];
    const auto& z = b.pads[to];
    if (!valid(a.net, b.nets) || a.net != z.net) return std::nullopt;
    const auto path = Copper(b, a.net).between(a, z);
    if (path.points.empty()) return std::nullopt;
    return path.length;
}

string measure_switching_loop_area(const Snapshot& snapshot, const PowerStage& stage) {
    const Report report{snapshot, "measure_switching_loop_area"};
    const auto& b = snapshot.board;
    const int vin = b.net_index(stage.vin_net), sw = b.net_index(stage.sw_net),
              gnd = b.net_index(stage.gnd_net);
    const auto& high = stage.switcher;
    const auto& low = stage.low_switch.empty() ? high : stage.low_switch;
    if (vin < 0 || sw < 0 || gnd < 0 || vin == sw || sw == gnd || vin == gnd || high == stage.input_cap ||
        low == stage.input_cap || high == stage.inductor || leg(snapshot, sw, high, stage.inductor).points.empty())
        return report.missing("missing power stage or SW branch");

    vector<Vec2> ring;
    vector<std::pair<double, string>> offenders;
    double width = 0;
    auto append = [&](int net, const string& from, const string& to) {
        auto path = leg(snapshot, net, from, to);
        if (path.points.size() < 2) return false;
        if (path.width > 0 && (width == 0 || path.width < width)) width = path.width;
        for (std::size_t i = 1; i < path.points.size(); ++i) {
            auto a = path.points[i - 1], z = path.points[i];
            const double length = norm(z - a) / 1000;
            offenders.emplace_back(-length, "{\"net\":" + plot_json_string(b.nets[net].name) +
                                                ",\"from_ref\":" + plot_json_string(from) +
                                                ",\"to_ref\":" + plot_json_string(to) +
                                                ",\"start\":" + point(a) + ",\"end\":" + point(z) +
                                                ",\"length_mm\":" + number(length) + "}");
        }
        ring.insert(ring.end(), path.points.begin(), path.points.end());
        return true;
    };
    if (!append(vin, stage.input_cap, high) || (high != low && !append(sw, high, low)) ||
        !append(gnd, low, stage.input_cap))
        return report.missing("open routed loop");
    double twice_area = 0, perimeter = 0;
    Box bounds;
    vector<string> polygon, top;
    const auto n = ring.size();
    for (std::size_t i = 0; i < n; ++i) {
        auto a = ring[i], z = ring[(i + 1) % n];
        for (std::size_t j = i + 2; j < n; ++j)
            if ((j + 1) % n != i && segments_intersect(a, z, ring[j], ring[(j + 1) % n]))
                return report.missing("self-intersecting projection");
        bounds.add(a);
        polygon.push_back(point(a));
        twice_area += cross(a - ring.front(), z - ring.front());
        perimeter += norm(z - a);
    }
    if (twice_area == 0) return report.missing("degenerate projection");
    std::sort(offenders.begin(), offenders.end());
    for (const auto& entry : offenders)
        if (top.size() < 3) top.push_back(entry.second);
    const auto estimate = estimate_rectangular_loop_inductance_nh(
        (bounds.x1 - bounds.x0) / 1000, (bounds.y1 - bounds.y0) / 1000, width / 1000);
    return report(
        "\"area_mm2\":" + number(std::abs(twice_area) / 2e6) + ",\"perimeter_mm\":" +
        number(perimeter / 1000) + ",\"polygon\":" + array(polygon) + ",\"offenders\":" + array(top) +
        ",\"analytical_estimate\":{\"model\":\"uncalibrated_bounding_rectangle\",\"inductance_nh\":" +
        number(estimate.ok && estimate.within_bounds ? estimate.inductance_nh : inf) + "}");
}

namespace {
struct Obstacle {
    Shape shape;
    string kind, id, net;
    double drill_um = 0;
    string json() const {
        return "{\"kind\":" + plot_json_string(kind) + ",\"id\":" + plot_json_string(id) +
               ",\"net\":" + plot_json_string(net) +
               ",\"at\":" + point(shape.kind == Shape::Kind::Polygon ? shape.pts.front() : shape.a) + "}";
    }
};

// A negative layer requests a through-via clearance check on all layers.
vector<Obstacle> obstacles(const Board& b, int layer, int own) {
    vector<Obstacle> out;
    auto name = [&](int net) { return valid(net, b.nets) ? b.nets[net].name : string{}; };
    auto include = [&](int net, int l) {
        return (own < 0 || net != own) && (layer < 0 || l < 0 || l == layer);
    };
    for (const auto& p : b.pads)
        for (const auto& c : p.copper)
            if (include(p.net, c.layer)) out.push_back({c.shape, "pad", p.ref + "." + p.pin, name(p.net)});
    for (const auto& t : tracks(b))
        if (include(t.net, t.layer))
            out.push_back(
                {Shape::capsule(t.a, t.b, t.width / 2), "track", std::to_string(t.wire), name(t.net)});
    for (std::size_t i = 0; i < b.fixed_vias.size(); ++i) {
        const auto& v = b.fixed_vias[i];
        if (valid(v.padstack, b.vias) && include(v.net, layer) && via_touches_layer(b, v, layer))
            out.push_back({Shape::circle(v.pos, b.vias[v.padstack].diameter / 2), "via", std::to_string(i),
                           name(v.net), b.vias[v.padstack].drill});
    }
    for (const auto& k : b.keepouts)
        if (include(k.allowed_net, k.layer) &&
            (k.kind == Keepout::Kind::All ||
             k.kind == (layer < 0 ? Keepout::Kind::Via : Keepout::Kind::Wire)))
            out.push_back({k.shape, "keepout", k.name, {}});
    if (layer >= 0)
        for (const auto& plane : b.planes)
            if (plane.outline.size() >= 3 && include(plane.net, plane.layer))
                out.push_back({Shape::polygon(plane.outline, plane.windows), "plane", {}, name(plane.net)});
    for (const auto& hole : b.cutouts) out.push_back({hole, "cutout", {}, {}});
    return out;
}

void split(Vec2 a, Vec2 z, const Shape& shape, vector<double>& cuts) {
    detail::split_round_boundary(a, z, shape, cuts);
    for (const auto& h : shape.holes) split(a, z, h, cuts);
}

struct PlaneMap {
    vector<Shape> copper, voids;

    bool solid(Vec2 p) const {
        auto covers = [&](const Shape& s) { return point_in_shape(p, s); };
        return std::any_of(copper.begin(), copper.end(), covers) &&
               std::none_of(voids.begin(), voids.end(), covers);
    }

    vector<double> cuts(Vec2 a, Vec2 z) const {
        vector<double> ts{0, 1};
        for (const auto* group : {&copper, &voids})
            for (const auto& s : *group) split(a, z, s, ts);
        std::sort(ts.begin(), ts.end());
        ts.erase(std::unique(ts.begin(), ts.end()), ts.end());
        return ts;
    }

    // Clip boundary pieces too, so a hidden edge inside a keepout cannot
    // become the nearest reference. Test both sides of a void's rim.
    std::optional<Vec2> edge(Vec2 mid) const {
        std::optional<Vec2> best;
        auto consider = [&](Vec2 q, Vec2 normal) {
            if ((!best || norm(q - mid) < norm(*best - mid)) && (solid(q + normal) || solid(q - normal)))
                best = q;
        };
        auto visit = [&](auto&& self, const Shape& s) -> void {
            for (const auto& h : s.holes) self(self, h);
            if (s.kind != Shape::Kind::Polygon) {
                const auto axis = s.kind == Shape::Kind::Circle ? s.a : nearest(mid, s.a, s.b);
                auto d = mid - axis;
                if (norm(d) <= kZeroGap) {
                    const auto along = s.b - s.a;
                    d = s.kind == Shape::Kind::Capsule && norm(along) > 0 ? Vec2{-along.y, along.x}
                                                                          : Vec2{1, 0};
                }
                d = d * (1 / norm(d));
                consider(axis + d * s.r, d * 0.0001);
                return;
            }
            for (std::size_t i = 0; i < s.pts.size(); ++i) {
                auto p = s.pts[i], d = s.pts[(i + 1) % s.pts.size()] - p;
                if (norm(d) == 0) continue;
                auto ts = cuts(p, p + d);
                const auto normal = Vec2{-d.y, d.x} * (0.0001 / norm(d));
                for (std::size_t k = 1; k < ts.size(); ++k) {
                    auto a = p + d * ts[k - 1], z = p + d * ts[k];
                    const auto m = (a + z) * 0.5;
                    if (solid(m + normal) || solid(m - normal)) {
                        auto q = nearest(mid, a, z);
                        if (!best || norm(q - mid) < norm(*best - mid)) best = q;
                    }
                }
            }
        };
        for (const auto* group : {&copper, &voids})
            for (const auto& s : *group) visit(visit, s);
        return best;
    }
};

string landing(const Board& b, const PlaneMap& map, const vector<Obstacle>& obstacles, Vec2 edge,
               double radius, double clearance) {
    // Search a bounded square spiral at half-diameter spacing. Require the
    // complete annulus inside one island, including clearance to voids.
    for (int ring = 1; ring <= 12; ++ring)
        for (int x = -ring; x <= ring; ++x)
            for (int y = -ring; y <= ring; ++y) {
                if (std::max(std::abs(x), std::abs(y)) != ring) continue;
                const auto p = edge + Vec2{radius * x, radius * y};
                const double margin = radius + clearance;
                if (!map.solid(p) ||
                    (!b.boundaries.empty() && (!b.inside_outline(p) || b.dist_to_outline(p) < margin)))
                    continue;
                auto fits = [&](const Shape& s) {
                    if (!point_in_shape(p, s) || dist_point_polyline_closed(p, s.pts) < radius) return false;
                    for (const auto& hole : s.holes)
                        if (dist_point_shape(p, hole) < radius) return false;
                    return true;
                };
                if (std::none_of(map.copper.begin(), map.copper.end(), fits)) continue;
                auto near = [&](const Shape& s) { return dist_point_shape(p, s) < margin; };
                if (std::any_of(map.voids.begin(), map.voids.end(), near) ||
                    std::any_of(obstacles.begin(), obstacles.end(),
                                [&](const auto& o) { return near(o.shape); }))
                    continue;
                return "{\"via_x_mm\":" + number(p.x / 1000) + ",\"via_y_mm\":" + number(p.y / 1000) + "}";
            }
    return "null";
}
}  // namespace

string find_return_path_splits(const Snapshot& snapshot, const Reference& r) {
    const Report report{snapshot, "find_return_path_splits"};
    const auto& b = snapshot.board;
    const int net = b.net_index(r.signal_net), ref = b.net_index(r.reference_net);
    const double radius = r.via_diameter_mm * 500, clearance = r.clearance_mm * 1000;
    if (net < 0 || ref < 0 || net == ref || !valid(r.signal_layer, b.layers) ||
        !valid(r.reference_layer, b.layers) || r.signal_layer == r.reference_layer || radius <= 0 ||
        !valid_length_um(radius) || !valid_length_um(clearance))
        return report.missing("invalid reference query");
    PlaneMap map;
    auto blocked = obstacles(b, -1, -1);
    for (const auto& plane : b.planes) {
        if (plane.outline.size() < 3) continue;
        auto shape = Shape::polygon(plane.outline, plane.windows);
        if (plane.layer == r.reference_layer && plane.net == ref) map.copper.push_back(shape);
        if (plane.net != ref) blocked.push_back({shape, "plane", {}, {}});
    }
    map.voids = b.cutouts;
    for (const auto& k : b.keepouts)
        if ((k.layer < 0 || k.layer == r.reference_layer) && k.allowed_net != ref &&
            (k.kind == Keepout::Kind::All || k.kind == Keepout::Kind::Wire))
            map.voids.push_back(k.shape);
    vector<string> rows;
    bool found = false;
    for (const auto& s : tracks(b, net)) {
        check_cancel(snapshot.cancelled);
        const auto d = s.b - s.a;
        if (s.layer != r.signal_layer || norm(d) == 0) continue;
        found = true;
        const auto ts = map.cuts(s.a, s.b);
        auto missing = [&](std::size_t i) { return !map.solid(s.a + d * ((ts[i] + ts[i + 1]) * 0.5)); };
        for (std::size_t i = 0; i + 1 < ts.size();) {
            if (!missing(i)) {
                ++i;
                continue;
            }
            const auto a = s.a + d * ts[i];
            do {
                ++i;
            } while (i + 1 < ts.size() && missing(i));
            const auto z = s.a + d * ts[i], mid = (a + z) * 0.5;
            const auto edge = map.edge(mid);
            rows.push_back("{\"wire\":" + std::to_string(s.wire) + ",\"start\":" + point(a) +
                           ",\"end\":" + point(z) + ",\"span_mm\":" + number(norm(z - a) / 1000) +
                           ",\"midpoint\":" + point(mid) +
                           ",\"nearest_edge\":" + (edge ? point(*edge) : "null") +
                           ",\"estimated_detour_mm\":" + number(edge ? 2 * norm(*edge - mid) / 1000 : inf) +
                           ",\"recommended_via\":" +
                           (edge ? landing(b, map, blocked, *edge, radius, clearance) : "null") + "}");
        }
    }
    if (!found) return report.missing("no signal segments");
    return report("\"signal_layer\":" + std::to_string(r.signal_layer) + ",\"reference_layer\":" +
                  std::to_string(r.reference_layer) + ",\"signal_net\":" + plot_json_string(r.signal_net) +
                  ",\"reference_net\":" + plot_json_string(r.reference_net) + ",\"splits\":" + array(rows));
}

namespace {
string escape(const Board& b, const Pad& p, const vector<Segment>& segments) {
    const string fields = "{\"pin\":" + plot_json_string(p.pin) + ",\"at\":" + point(p.pos) + ",\"state\":";
    if (valid(p.net, b.nets)) {
        for (const auto& t : segments) {
            if (t.net != p.net || !p.on_layer(t.layer)) continue;
            for (const auto& c : p.copper)
                if ((c.layer < 0 || c.layer == t.layer) &&
                    dist_segment_shape(t.a, t.b, c.shape) <= kZeroGap &&
                    (!contains(p, t.layer, t.a) || !contains(p, t.layer, t.b)))
                    return fields + "\"Escaped\"}";
        }
        for (const auto& v : b.fixed_vias)
            if (v.net == p.net && valid(v.padstack, b.vias)) {
                const auto span = effective_via_span(b, v);
                for (int i = span.from; i >= 0 && i <= span.to; ++i)
                    if (contains(p, i, v.pos) && span.layer_step() > 0) return fields + "\"Escaped\"}";
            }
    }

    const Net defaults;
    const Net& rules = valid(p.net, b.nets) ? b.nets[p.net] : defaults;
    const double margin = (rules.width > 0 ? rules.width : b.default_width) / 2 +
                          (rules.clearance > 0 ? rules.clearance : b.default_clearance);
    string blocker;
    double gap = inf;
    for (int layer = 0; valid(layer, b.layers); ++layer) {
        if (!p.on_layer(layer)) continue;
        const auto obs = obstacles(b, layer, p.net);
        double reach = margin;
        for (const auto& c : p.copper) {
            const auto box = c.shape.bbox();
            reach = std::max(reach, margin + norm(Vec2{box.x1 - box.x0, box.y1 - box.y0}) / 2);
        }
        for (int x = -1; x <= 1; ++x)
            for (int y = -1; y <= 1; ++y) {
                if (!x && !y) continue;
                const Vec2 dir{double(x), double(y)};
                const auto exit = p.pos + dir * (reach / norm(dir));
                bool blocked = false;
                for (const auto& o : obs) {
                    if (o.kind == "pad" && o.id == p.ref + "." + p.pin) continue;
                    if (dist_segment_shape(p.pos, exit, o.shape) >= margin) continue;
                    blocked = true;
                    const double distance = dist_point_shape(p.pos, o.shape);
                    if (distance < gap) {
                        gap = distance;
                        blocker = o.json();
                    }
                }
                if (!blocked) return fields + "\"Unrouted\"}";
            }
    }
    return blocker.empty() ? fields + "\"Unrouted\"}" : fields + "\"Blocked\",\"blocker\":" + blocker + "}";
}

double placement(const Path& path, const Fanout& query) {
    // Nominal 0.3 mm drill and caller-supplied stack dimensions.
    const auto trace =
        estimate_microstrip_image_inductance_nh(path.length / 1000, path.width / 1000, query.plane_height_mm);
    const auto barrel = estimate_single_via_inductance_nh(query.via_height_mm, 0.15);
    if (!trace.ok && path.length > 0) return inf;
    return trace.inductance_nh + path.vias * barrel.inductance_nh;
}
}  // namespace

string inspect_pad_fanout(const Snapshot& snapshot, const Fanout& f) {
    const Report report{snapshot, "inspect_pad_fanout"};
    const auto& b = snapshot.board;
    if (!valid_length_um(f.threshold_mm * 1000) || !valid_length_um(f.plane_height_mm * 1000) ||
        !valid_length_um(f.via_height_mm * 1000) || f.plane_height_mm == 0 || f.via_height_mm == 0)
        return report.missing("invalid distance");
    const auto segments = tracks(b);
    vector<string> pins, pairs;
    vector<const Pad*> power, ground;
    std::map<string, vector<const Pad*>> caps;
    for (const auto& p : b.pads) {
        check_cancel(snapshot.cancelled);
        if (p.ref != f.refdes) {
            if (is_capacitor_reference(p.ref)) caps[p.ref].push_back(&p);
            continue;
        }
        pins.push_back(escape(b, p, segments));
        if (!valid(p.net, b.nets)) continue;
        const auto& name = b.nets[p.net].name;
        auto matches = [&](const auto& names, auto canonical) {
            return names.empty() ? canonical(name)
                                 : std::find(names.begin(), names.end(), name) != names.end();
        };
        if (matches(f.power_nets, is_canonical_supply_net)) power.push_back(&p);
        if (matches(f.ground_nets, is_canonical_ground_net)) ground.push_back(&p);
    }
    if (pins.empty()) return report.missing("unknown component");
    std::map<int, Copper> graphs;
    // Large packages share the same leg across many power/ground pairs.
    std::map<const Pad*, std::map<const Pad*, Path>> paths;
    auto path = [&](const Pad& start, const Pad& end) -> const Path& {
        auto [it, added] = paths[&start].try_emplace(&end);
        if (added) it->second = graphs.try_emplace(start.net, b, start.net, snapshot.cancelled).first->second.between(start, end);
        return it->second;
    };
    for (const auto* p : power)
        for (const auto* g : ground) {
            if (p->net == g->net) continue;
            string row =
                "{\"power_pin\":" + plot_json_string(p->pin) + ",\"ground_pin\":" + plot_json_string(g->pin);
            double best = inf, inductance = 0;
            int vias = 0;
            string ref;
            for (const auto& [id, terminals] : caps) {
                check_cancel(snapshot.cancelled);
                if (terminals.size() != 2) continue;
                auto a = terminals[0], z = terminals[1];
                if (a->net == g->net) std::swap(a, z);
                if (a->net != p->net || z->net != g->net) continue;
                const auto& supply = path(*p, *a);
                const auto& ret = path(*g, *z);
                if (supply.points.empty() || ret.points.empty()) continue;
                const double distance = std::max(supply.length, ret.length) / 1000;
                if (distance >= best) continue;
                ref = id;
                best = distance;
                vias = supply.vias + ret.vias;
                inductance = placement(supply, f) + placement(ret, f);
            }
            if (ref.empty())
                row += ",\"status\":\"Unassessed\",\"reason\":\"no routed bypass pair\"";
            else
                row += ",\"capacitor\":" + plot_json_string(ref) + ",\"distance_mm\":" + number(best) +
                       ",\"via_count\":" + std::to_string(vias) +
                       ",\"analytical_estimate\":{\"placement_inductance_nh\":" + number(inductance) +
                       "},\"flagged\":" + (best > f.threshold_mm ? "true" : "false");
            pairs.push_back(row + "}");
        }
    return report("\"refdes\":" + plot_json_string(f.refdes) + ",\"pins\":" + array(pins) +
                  ",\"threshold_mm\":" + number(f.threshold_mm) + ",\"decoupling\":" + array(pairs));
}

namespace {
// Segment skeletons of round objects and polygon rims. The perpendicular
// projection of an endpoint (or an intersection) realizes the minimum
// distance between two closed straight pieces, including parallel runs.
using Axis = std::pair<Vec2, Vec2>;
vector<Axis> axes(const Shape& s) {
    if (s.kind == Shape::Kind::Circle) return {{s.a, s.a}};
    if (s.kind == Shape::Kind::Capsule) return {{s.a, s.b}};
    vector<Axis> out;
    for (std::size_t i = 0; i < s.pts.size(); ++i) out.emplace_back(s.pts[i], s.pts[(i + 1) % s.pts.size()]);
    return out;
}

Axis closest(Axis first, Axis second) {
    const auto [a, z] = first;
    const auto [p, q] = second;
    const auto den = cross(z - a, q - p);
    if (den != 0 && segments_intersect(a, z, p, q)) {
        const auto hit = a + (z - a) * (cross(p - a, q - p) / den);
        return {hit, hit};
    }
    const Axis candidates[] = {
        {a, nearest(a, p, q)}, {z, nearest(z, p, q)}, {nearest(p, a, z), p}, {nearest(q, a, z), q}};
    return *std::min_element(std::begin(candidates), std::end(candidates), [](auto l, auto r) {
        return norm(l.first - l.second) < norm(r.first - r.second);
    });
}

// Limit bank measurements to the longitudinal extent of this connection.
// Parallel tracks can extend beyond both terminals.
Axis within_span(Axis axis, Vec2 a, Vec2 z) {
    const auto [u, v] = axis;
    const auto d = v - u, travel = z - a;
    const double rate = dot(d, travel);
    if (rate == 0) return axis;
    auto cut = [&](Vec2 p) { return u + d * std::clamp(dot(p - u, travel) / rate, 0., 1.); };
    return {cut(a), cut(z)};
}

bool clear(Vec2 a, Vec2 z, const vector<Obstacle>& obstacles, double pitch, const Pad* swapped = nullptr) {
    for (const auto& o : obstacles)
        if (!(swapped && o.kind == "pad" && o.id == swapped->ref + "." + swapped->pin) &&
            dist_segment_shape(a, z, o.shape) < pitch / 2)
            return false;
    return true;
}
}  // namespace

string explain_unrouted_bottleneck(const Snapshot& snapshot, const Connection& c) {
    const Report report{snapshot, "explain_unrouted_bottleneck"};
    const auto& b = snapshot.board;
    const int net = b.net_index(c.net);
    const double pitch = (c.required_width_mm + 2 * c.required_clearance_mm) * 1000;
    if (net < 0 || !valid(c.start_pad, b.pads) || !valid(c.end_pad, b.pads) || !valid(c.layer, b.layers) ||
        c.required_width_mm <= 0 || c.required_clearance_mm < 0 || !valid_length_um(pitch))
        return report.missing("invalid connection");
    const auto& start = b.pads[c.start_pad];
    const auto& end = b.pads[c.end_pad];
    const auto a = start.pos, z = end.pos;
    if (start.net != net || end.net != net || norm(z - a) == 0)
        return report.missing("inconsistent endpoints");
    const auto obs = obstacles(b, c.layer, net);
    vector<const Obstacle*> nearby, blockers;
    Vec2 at{}, single_at{};
    double gap = inf, single = inf;
    const Obstacle* one = nullptr;
    for (const auto& o : obs) {
        const double d = dist_segment_shape(a, z, o.shape);
        if (d > pitch) continue;
        nearby.push_back(&o);
        if (d < single) {
            single = d;
            one = &o;
            for (auto axis : axes(o.shape)) {
                const auto p = closest({a, z}, axis).first;
                if (dist_point_shape(p, o.shape) <= d + kZeroGap) {
                    single_at = p;
                    break;
                }
            }
        }
    }
    // A throat must straddle the requested line within the pad-to-pad span.
    // Use the physical copper edges, not the separation of the centre lines.
    for (std::size_t i = 0; i < nearby.size(); ++i)
        for (std::size_t j = 0; j < i; ++j) {
            check_cancel(snapshot.cancelled);
            const auto& left = nearby[i]->shape;
            const auto& right = nearby[j]->shape;
            for (auto l : axes(left))
                for (auto r : axes(right)) {
                    const auto [u, v] = closest(within_span(l, a, z), within_span(r, a, z));
                    if (!segments_intersect(a, z, u, v)) continue;
                    const double d = std::max(0., norm(u - v) - left.r - right.r);
                    if (d >= gap) continue;
                    at = closest({a, z}, {u, v}).first;
                    gap = d;
                    blockers = {nearby[i], nearby[j]};
                }
        }
    // A single obstruction limits the symmetric strip about the direct line.
    if (one && (blockers.empty() || single == 0)) {
        at = single_at;
        gap = 2 * single;
        blockers = {one};
    }
    const double deficit = std::max(0., pitch - gap) / 1000;
    vector<string> ids, actions;
    auto suggest = [&](const string& action, const string& detail) {
        actions.push_back("{\"rank\":" + std::to_string(actions.size() + 1) +
                          ",\"action\":" + plot_json_string(action) + ",\"deficit_mm\":" + number(deficit) +
                          "," + detail + "}");
    };
    if (deficit > 0) {
        for (auto* o : blockers) ids.push_back(o->json());
        suggest("WidenCorridor", "\"at\":" + point(at) + ",\"target_gap_mm\":" + number(pitch / 1000));
        for (int layer = 0; valid(layer, b.layers); ++layer)
            if (layer != c.layer && clear(a, z, obstacles(b, layer, net), pitch)) {
                suggest("LayerChange", "\"layer\":" + std::to_string(layer));
                break;
            }
        for (auto* o : blockers)
            if (o->kind == "via") {
                const double diameter = 2 * o->shape.r / 1000 - (blockers.size() == 2 ? 2 : 1) * deficit;
                if (o->drill_um > 0 && diameter * 1000 > o->drill_um)
                    suggest("ViaDownsize",
                            "\"via\":" + plot_json_string(o->id) + ",\"diameter_mm\":" + number(diameter));
            }
        if (valid(c.alternate_start_pad, b.pads)) {
            const auto& alt = b.pads[c.alternate_start_pad];
            if (alt.ref == start.ref && alt.pin != start.pin && alt.on_layer(c.layer) &&
                clear(alt.pos, z, obs, pitch, &alt))
                suggest("PinSwap",
                        "\"refdes\":" + plot_json_string(alt.ref) + ",\"pin\":" + plot_json_string(alt.pin));
        }
    }
    return report("\"layer\":" + std::to_string(c.layer) + ",\"start_pad\":" + std::to_string(c.start_pad) +
                  ",\"end_pad\":" + std::to_string(c.end_pad) + ",\"net\":" + plot_json_string(c.net) +
                  ",\"gap_mm\":" + number(gap / 1000) + ",\"required_pitch_mm\":" + number(pitch / 1000) +
                  ",\"deficit_mm\":" + number(deficit) + ",\"choke_point\":" + (one ? point(at) : "null") +
                  ",\"blockers\":" + array(ids) + ",\"suggestions\":" + array(actions));
}

string extract_subcircuit_spice_slice(const Snapshot& snapshot, const Slice& query) {
    const Report report{snapshot, "extract_subcircuit_spice_slice"};
    const auto& b = snapshot.board;
    std::set<string> selected(query.seeds.begin(), query.seeds.end());
    if (selected.empty() || selected.size() > query.max_parts || query.max_parts > 256 || query.hops < 1 ||
        query.hops > 2)
        return report.missing("invalid slice bounds");
    std::map<string, vector<const Pad*>> parts;
    std::map<int, std::set<string>> neighbors;
    for (const auto& p : b.pads) {
        parts[p.ref].push_back(&p);
        if (valid(p.net, b.nets)) neighbors[p.net].insert(p.ref);
    }
    for (auto& [ref, pins] : parts)
        std::stable_sort(pins.begin(), pins.end(), [](auto* l, auto* r) {
            return std::tie(l->pin, l->net) < std::tie(r->pin, r->net);
        });
    for (const auto& seed : selected)
        if (!parts.contains(seed)) return report.missing("unknown seed");
    auto frontier = selected;
    bool truncated = false;
    for (int hop = 0; hop < query.hops; ++hop) {
        check_cancel(snapshot.cancelled);
        std::set<string> next;
        for (const auto& ref : frontier)
            for (auto* pin : parts.at(ref)) {
                for (const auto& other : neighbors[pin->net]) {
                    if (selected.contains(other)) continue;
                    if (selected.size() == query.max_parts) {
                        truncated = true;
                        break;
                    }
                    selected.insert(other);
                    next.insert(other);
                }
            }
        frontier = std::move(next);
    }
    // Numeric node IDs avoid case-folding collisions, whitespace and control
    // directives in board labels. Keep the original names in the JSON map.
    auto node = [](int net) { return string("n") + std::to_string(net); };
    string body;
    std::set<int> used, external;
    vector<string> stubs, ports;
    bool diode = false;
    int index = 0;
    for (const auto& ref : selected) {
        ++index;
        const auto& pins = parts.at(ref);
        for (auto* p : pins)
            if (valid(p->net, b.nets)) used.insert(p->net);
        const char kind = ref.empty() ? '?' : ref.front();
        const auto value = query.values.find(ref);
        const bool modeled =
            kind == 'D' || (string("RCLV").find(kind) != string::npos && value != query.values.end() &&
                            std::isfinite(value->second) && (kind == 'V' || value->second > 0));
        if (!modeled || pins.size() != 2 || !valid(pins[0]->net, b.nets) || !valid(pins[1]->net, b.nets) ||
            pins[0]->net == pins[1]->net || ((kind == 'V' || kind == 'D') && pins[0]->pin != "1")) {
            vector<string> pins_json;
            for (auto* p : pins) {
                if (valid(p->net, b.nets)) external.insert(p->net);
                pins_json.push_back("{\"pin\":" + plot_json_string(p->pin) + ",\"node\":" +
                                    (valid(p->net, b.nets) ? plot_json_string(node(p->net)) : "null") +
                                    ",\"at\":" + point(p->pos) + "}");
            }
            stubs.push_back("{\"refdes\":" + plot_json_string(ref) +
                            ",\"status\":\"unmodeled_behavioral_stub\",\"pins\":" + array(pins_json) + "}");
            body += "* unmodeled_behavioral_stub part_" + std::to_string(index) + "\n";
            continue;
        }
        const bool plain = ref.size() > 1 && ref.find_first_not_of("0123456789", 1) == string::npos;
        const string id = plain ? ref : string(1, kind) + "_part_" + std::to_string(index);
        body += id + " " + node(pins[0]->net) + " " + node(pins[1]->net) + " ";
        if (kind == 'D') {
            diode = true;
            body += "Dlocal\n";
        } else
            body += number(value->second) + "\n";
    }
    if (used.empty()) return report.missing("no connected terminals");
    string deck = ".subckt local_slice";
    for (int net : used) {
        const auto& refs = neighbors.at(net);
        if (refs.size() == 1 || !std::includes(selected.begin(), selected.end(), refs.begin(), refs.end()))
            external.insert(net);
    }
    if (external.empty()) external.insert(*used.begin());
    for (int net : external) {
        deck += " " + node(net);
        ports.push_back("{\"node\":" + plot_json_string(node(net)) +
                        ",\"net\":" + plot_json_string(b.nets[net].name) + "}");
    }
    deck += "\n" + body;
    if (diode) deck += ".model Dlocal D\n";
    deck += ".ends local_slice\n";
    return report("\"ports\":" + array(ports) + ",\"stubs\":" + array(stubs) + ",\"truncated\":" +
                  (truncated ? string("true") : string("false")) + ",\"netlist\":" + plot_json_string(deck));
}
}  // namespace kr::ai_spatial
