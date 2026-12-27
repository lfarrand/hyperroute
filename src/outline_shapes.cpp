// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// One reader for the shapes of the board outline (Edge.Cuts). Each tool that needs the outline uses it.

#include "board_shapes.hpp"

#include <algorithm>
#include <cmath>
#include <locale>
#include <set>
#include <sstream>
#include <string_view>

namespace kr::detail {
namespace {

Vec2 xy_um(const KiCadSExpr* node) {
    if (!node || node->size() < 3) return {};
    return {node->number_at(1) * 1000.0, node->number_at(2) * 1000.0};
}

// KiCad board frame: +X right, +Y down. A positive angle turns +X toward -Y.
Vec2 footprint_rotate(Vec2 p, double deg) {
    const double rad = deg * (3.14159265358979323846 / 180.0);
    const double c = std::cos(rad), s = std::sin(rad);
    return {p.x * c + p.y * s, -p.x * s + p.y * c};
}

// The corner arcs of a rectangle. A radius of 0 gives the four corners.
std::vector<BoardEdge> rectangle_corners(Vec2 a, Vec2 b, double radius) {
    const std::array<Vec2, 4> c = {a, Vec2{b.x, a.y}, b, Vec2{a.x, b.y}};
    // KiCad limits the radius to half of the short side, in whole nanometers.
    const double side = std::min(std::abs(b.x - a.x), std::abs(b.y - a.y));
    radius = std::clamp(radius, 0.0, std::floor(std::round(side * 1000) / 2) / 1000);
    if (!(radius > 0)) return {{c[0], c[0], {}}, {c[1], c[1], {}}, {c[2], c[2], {}}, {c[3], c[3], {}}};
    std::array<Vec2, 4> from, to;  // the ends of the straight part of each side
    for (std::size_t i = 0; i < 4; ++i) {
        const Vec2 d = c[(i + 1) % 4] - c[i];
        const Vec2 step = d * (radius / norm(d));
        from[i] = c[i] + step;
        to[i] = norm(d) - 2 * radius < 0.0005 ? from[i] : c[(i + 1) % 4] - step;
    }
    std::vector<BoardEdge> arcs;
    for (std::size_t i = 0; i < 4; ++i) {
        const Vec2 p = to[(i + 3) % 4], q = from[i];
        arcs.push_back({p, q, c[i] + (p - c[i] + q - c[i]) * (1 - std::sqrt(0.5))});
    }
    return arcs;
}

// False if the three points do not give a center. KiCad cannot use such an arc, or, for a full circle,
// does not store the direction. The limit of 10 nm permits the very small arcs that rounding makes.
bool arc_is_clear(const BoardEdge& e) {
    auto nm = [](Vec2 v) { return Vec2{std::round(v.x * 1000), std::round(v.y * 1000)}; };
    const Vec2 u = nm(*e.mid) - nm(e.a), v = nm(e.b) - nm(*e.mid);
    const bool one_line = std::abs(cross(u, v)) <= 0.5 * norm(u + v);
    return !one_line || dot(u, v) > 0 || std::max(norm(u), norm(v)) <= 10;
}

// Half of the line width of a graphic. The board edge has no width in KiCad, so this adds a margin.
double half_stroke_um(const KiCadSExpr& node) {
    if (const auto* stroke = node.find("stroke")) {
        if (const auto* w = stroke->find("width"); w && w->size() >= 2) return std::max(0.0, w->number_at(1) * 500.0);
    }
    if (const auto* w = node.find("width"); w && w->size() >= 2) return std::max(0.0, w->number_at(1) * 500.0);
    return 0.0;
}

// KiCad 10.0.9 closes 10,000 nm but not 10,001 nm.
constexpr double kJoinUm = 10.0;

// Cancel exact joins first. Most outlines then have no ends left to compare.
class OutlineEnds {
public:
    void add(const OutlineShape& shape) {
        if (shape.kind == OutlineShape::Kind::Open) {
            toggle(shape.edges.front().a);
            toggle(shape.edges.back().b);
        } else if (shape.kind == OutlineShape::Kind::Curve) {
            toggle(shape.control.front());
            toggle(shape.control.back());
        }
    }

    void warn(std::vector<std::string>& notes) const {
        for (const auto& [x, y] : ends_) {
            const double limit = kJoinUm * 1000;
            auto it = ends_.lower_bound({x - limit, y - limit});
            for (; it != ends_.end() && it->first <= x + limit; ++it) {
                const double d = std::hypot(x - it->first, y - it->second);
                if (d > 0 && d <= limit) break;
            }
            if (it == ends_.end() || it->first > x + limit) {
                std::ostringstream message;
                message.imbue(std::locale::classic());
                message << "Open Edge.Cuts near (" << x / 1e6 << ", " << y / 1e6 << ") mm";
                notes.push_back(message.str());
                return;
            }
        }
    }

private:
    void toggle(Vec2 p) {
        const auto key = outline_key(p);
        if (!ends_.erase(key)) ends_.insert(key);
    }
    std::set<std::pair<double, double>> ends_;
};

// The largest closed polygon.
std::vector<Vec2> largest_polygon(const std::vector<EdgeSegment>& edges) {
    std::vector<Vec2> outline;
    if (edges.size() < 3) return outline;
    std::vector<bool> used(edges.size(), false);
    double best_area = -1.0;
    Box open;
    for (std::size_t start_i = 0; start_i < edges.size(); ++start_i) {
        if (used[start_i]) continue;
        std::vector<Vec2> chain;
        used[start_i] = true;
        chain.push_back(edges[start_i].a);
        Vec2 cur = edges[start_i].b;
        bool closed = false;
        for (std::size_t step = 0; step < edges.size(); ++step) {
            std::size_t best_j = edges.size();
            bool flip = false;
            double best_d = kJoinUm;
            for (std::size_t j = 0; j < edges.size(); ++j) {
                if (used[j]) continue;
                const double da = norm(edges[j].a - cur);
                if (da < best_d || (da == best_d && best_j == edges.size())) {
                    best_d = da;
                    best_j = j;
                    flip = false;
                }
                const double db = norm(edges[j].b - cur);
                if (db < best_d || (db == best_d && best_j == edges.size())) {
                    best_d = db;
                    best_j = j;
                    flip = true;
                }
            }
            // The chords of a very small corner stay near the start, so first use an edge that is nearer.
            const double end_gap = norm(cur - chain.front());
            if (chain.size() >= 3 && end_gap <= kJoinUm && (best_j == edges.size() || end_gap <= best_d)) {
                closed = true;
                break;
            }
            if (best_j == edges.size()) break;
            used[best_j] = true;
            chain.push_back(cur);
            cur = flip ? edges[best_j].a : edges[best_j].b;
        }
        if (closed && chain.size() >= 3) {
            double area2 = 0.0;
            for (std::size_t k = 0; k < chain.size(); ++k) area2 += cross(chain[k], chain[(k + 1) % chain.size()]);
            const double abs_area = std::abs(area2) * 0.5;
            if (abs_area > best_area) {
                best_area = abs_area;
                outline = std::move(chain);
            }
        } else {
            for (Vec2 p : chain) open.add(p);
            open.add(cur);
        }
    }
    // A cutout can be the only closed ring. For a broken outer edge use KiCad's
    // export bounds, including the stroke. Keep the actual segments for clearance.
    if (!open.empty()) {
        Box ring;
        for (Vec2 p : outline) ring.add(p);
        const bool open_outer = !ring.contains({open.x0, open.y0}) || !ring.contains({open.x1, open.y1});
        if (open_outer) {
            Box bounds;
            for (const auto& edge : edges) {
                Box segment;
                segment.add(edge.a);
                segment.add(edge.b);
                bounds.add(segment.inflated(edge.half_stroke_um));
            }
            if (bounds.x0 < bounds.x1 && bounds.y0 < bounds.y1)
                return {{bounds.x0, bounds.y0}, {bounds.x1, bounds.y0}, {bounds.x1, bounds.y1}, {bounds.x0, bounds.y1}};
        }
    }
    return outline;
}

// Call visit(node, shape) for each Edge.Cuts shape of the board, then of its footprints.
template <class Visit>
void for_each_shape(const KiCadPcb& pcb, Visit visit) {
    auto scan = [&](const KiCadSExpr& parent, const std::function<Vec2(Vec2)>& world) {
        for (const auto& node : parent.items) {
            const auto shape = read_outline_shape(node, world);
            if (shape.kind != OutlineShape::Kind::NotEdge) visit(node, shape);
        }
    };
    scan(pcb.root, [](Vec2 p) { return p; });
    for (const auto& fp : pcb.footprints) {
        if (!fp.top_level_index || fp.top_level_index >= pcb.root.size()) continue;
        scan(pcb.root.items[fp.top_level_index],
             [&](Vec2 p) { return fp.position_um + footprint_rotate(p, fp.rotation_deg); });
    }
}

}  // namespace

Vec2 BoardEdge::tangent(Vec2 point) const {
    const Vec2 u = *mid - a, v = b - a;
    const double det = 2 * cross(u, v);
    if (std::abs(det) <= 1e-12) return v;
    const Vec2 c{(dot(u, u) * v.y - dot(v, v) * u.y) / det, (dot(v, v) * u.x - dot(u, u) * v.x) / det};
    const Vec2 r = (point - a) - c;
    return det > 0 ? Vec2{-r.y, r.x} : Vec2{r.y, -r.x};
}

bool is_old_arc(const KiCadSExpr& node) {
    return node.head().ends_with("_arc") && node.find("start") && node.find("end") && node.find("angle") &&
           !node.find("mid");
}

OutlineShape read_outline_shape(const KiCadSExpr& node, const std::function<Vec2(Vec2)>& world,
                                std::string_view drawing_layer) {
    using Kind = OutlineShape::Kind;
    OutlineShape out;
    const auto* layer = node.find("layer");
    if (!layer || layer->size() < 2 || layer->atom_at(1) != drawing_layer) return out;
    const auto& h = node.head();
    // As in KiCad, only a shape is a board edge. Text, dimensions, tables, barcodes and images are not.
    if (!(h.starts_with("gr_") || h.starts_with("fp_")) || h.compare(3, 4, "text") == 0) return out;
    out.kind = Kind::Unsupported;
    const std::string_view type = std::string_view(h).substr(3);
    auto point = [&](const char* key) -> const KiCadSExpr* {
        const auto* n = node.find(key);
        return n && n->size() >= 3 ? n : nullptr;
    };
    const auto* start = point("start");
    const auto* end = point("end");
    const auto* mid = point("mid");
    const auto* center = point("center");
    const auto* pts = node.find("pts");
    auto circle = [&](Vec2 middle, Vec2 rim) {
        out.center = world(middle);
        const Vec2 r = world(rim) - out.center;
        const Vec2 y{-r.y, r.x};
        out.radius_um = norm(r);
        out.box.add(out.center);
        if (!(out.radius_um > 1e-3)) return;
        out.edges = {{out.center + r, out.center - r, out.center + y}, {out.center - r, out.center + r, out.center - y}};
        out.kind = Kind::Circle;
    };
    // The arcs and the points (a == b) of a closed path. Straight lines connect them.
    std::vector<BoardEdge> path;
    if (type == "poly" && pts) {
        for (std::size_t i = 1; i < pts->size(); ++i) {
            const auto& item = pts->items[i];
            if (item.head() == "xy") {
                const Vec2 p = world(xy_um(&item));
                path.push_back({p, p, std::nullopt});
            } else if (item.head() == "arc" && item.find("start") && item.find("mid") && item.find("end")) {
                path.push_back({xy_um(item.find("start")), xy_um(item.find("end")), xy_um(item.find("mid"))});
                if (arc_is_clear(path.back())) continue;
                path.clear();
                break;
            } else {
                path.clear();
                break;
            }
        }
        for (auto& e : path) {
            if (e.mid) e = {world(e.a), world(e.b), world(*e.mid)};
        }
        for (const auto& e : path) out.box.add(e.a);
    } else if (type == "curve" && pts) {
        const auto xy = pts->find_all("xy");
        for (const auto* p : xy) out.box.add(world(xy_um(p)));  // a Bezier curve stays in the box of its control points
        if (xy.size() == 4 && pts->size() == 5) {
            for (std::size_t i = 0; i < 4; ++i) out.control[i] = world(xy_um(xy[i]));
            out.kind = Kind::Curve;
        }
        return out;
    } else if (type == "circle" && center && end) {
        circle(xy_um(center), xy_um(end));
        return out;
    } else if (type == "line" && start && end) {
        out.edges = {{world(xy_um(start)), world(xy_um(end)), std::nullopt}};
        out.kind = Kind::Open;
        return out;
    } else if (type == "arc" && start && mid && end) {
        const BoardEdge arc{xy_um(start), xy_um(end), xy_um(mid)};
        if (outline_key(arc.a) == outline_key(arc.b)) {
            circle((arc.a + *arc.mid) * 0.5, arc.a);  // a full circle: `mid` is opposite to `start`
            return out;
        }
        out.box.add(world(arc.a));
        if (!arc_is_clear(arc)) return out;
        out.edges = {{world(arc.a), world(arc.b), world(*arc.mid)}};
        out.kind = Kind::Open;
        return out;
    } else if (type == "rect" && start && end) {
        const auto* radius = node.find("radius");
        path = rectangle_corners(xy_um(start), xy_um(end), radius && radius->size() > 1 ? radius->number_at(1) * 1000 : 0);
        for (auto& e : path) e = {world(e.a), world(e.b), e.mid ? std::optional(world(*e.mid)) : std::nullopt};
    }
    if (path.size() < 3 && std::none_of(path.begin(), path.end(), [](const auto& e) { return e.mid.has_value(); })) {
        return out;
    }
    out.kind = Kind::Closed;
    for (std::size_t i = 0; i < path.size(); ++i) {
        const Vec2 next = path[(i + 1) % path.size()].a;
        if (path[i].mid) out.edges.push_back(path[i]);
        if (outline_key(path[i].b) != outline_key(next)) out.edges.push_back({path[i].b, next, std::nullopt});
    }
    return out;
}

std::vector<Vec2> curve_points(const std::array<Vec2, 4>& p, double max_error_um, double& error_um) {
    // The second derivative of a cubic Bezier curve is at most 6 * bend. With equal steps of the
    // parameter, each chord is then at most 6 * bend / (8 * count^2) from the curve.
    const double bend = std::max(norm(p[0] - p[1] * 2 + p[2]), norm(p[1] - p[2] * 2 + p[3]));
    const int count = static_cast<int>(
        std::clamp(std::ceil(std::sqrt(0.75 * bend / max_error_um)), 1.0, static_cast<double>(kMaxArcChords)));
    error_um = 0.75 * bend / count / count;
    std::vector<Vec2> out;
    out.reserve(static_cast<std::size_t>(count) + 1);
    out.push_back(p[0]);
    for (int i = 1; i < count; ++i) {
        const double t = static_cast<double>(i) / count, s = 1 - t;
        out.push_back(p[0] * (s * s * s) + p[1] * (3 * s * s * t) + p[2] * (3 * s * t * t) + p[3] * (t * t * t));
    }
    out.push_back(p[3]);
    return out;
}

std::vector<BoardEdge> board_edges(const KiCadPcb& pcb, std::vector<Box>& skipped, double curve_error_um) {
    std::vector<BoardEdge> out;
    for_each_shape(pcb, [&](const KiCadSExpr&, const OutlineShape& shape) {
        if (shape.kind == OutlineShape::Kind::Curve && curve_error_um > 0) {
            double error = 0;
            const auto pts = curve_points(shape.control, curve_error_um, error);
            for (std::size_t i = 1; i < pts.size(); ++i) out.push_back({pts[i - 1], pts[i], std::nullopt, true});
        } else if (shape.edges.empty()) {
            skipped.push_back(shape.box);
        } else {
            out.insert(out.end(), shape.edges.begin(), shape.edges.end());
        }
    });
    return out;
}

std::vector<EdgeSegment> outline_segments(const OutlineShape& shape, double half_stroke_um) {
    std::vector<EdgeSegment> out;
    auto add = [&](Vec2 a, Vec2 b, double half) { out.push_back({a, b, half, Shape::capsule(a, b, half).bbox()}); };
    if (shape.kind == OutlineShape::Kind::Curve) {
        double error = 0;
        const auto pts = curve_points(shape.control, kArcChordErrorUm, error);
        for (std::size_t i = 1; i < pts.size(); ++i) add(pts[i - 1], pts[i], half_stroke_um + error);
    }
    for (const auto& e : shape.edges) {
        if (!e.mid) {
            add(e.a, e.b, half_stroke_um);
            continue;
        }
        KiCadArc arc;
        arc.start_um = e.a;
        arc.mid_um = *e.mid;
        arc.end_um = e.b;
        arc.width_um = 2.0 * half_stroke_um;
        for (const auto& c : arc.chords(true)) add(c.start_um, c.end_um, 0.5 * c.width_um);
    }
    return out;
}

EdgeCuts read_edge_cuts(const KiCadPcb& pcb) {
    EdgeCuts out;
    OutlineEnds ends;
    std::vector<Box> skipped;
    for_each_shape(pcb, [&](const KiCadSExpr& node, const OutlineShape& shape) {
        if (shape.kind == OutlineShape::Kind::Unsupported) skipped.push_back(shape.box);
        ends.add(shape);
        for (const auto& s : outline_segments(shape, half_stroke_um(node))) {
            if (norm(s.b - s.a) >= 1e-6) out.segments.push_back(s);
        }
    });
    out.outline = largest_polygon(out.segments);
    out.notes = outline_notes(skipped);
    ends.warn(out.notes);
    return out;
}

std::vector<std::string> outline_warnings(const KiCadPcb& pcb, bool reads_old_arcs) {
    std::vector<Box> skipped;
    OutlineEnds ends;
    for_each_shape(pcb, [&](const KiCadSExpr& node, const OutlineShape& shape) {
        if (!reads_old_arcs) ends.add(shape);
        if (shape.kind == OutlineShape::Kind::Unsupported && !(reads_old_arcs && is_old_arc(node)))
            skipped.push_back(shape.box);
    });
    auto notes = outline_notes(skipped);
    ends.warn(notes);
    return notes;
}

std::vector<std::string> outline_notes(const std::vector<Box>& skipped) {
    if (skipped.empty()) return {};
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "HyperRoute cannot read " << skipped.size() << (skipped.size() == 1 ? " shape" : " shapes")
      << " on Edge.Cuts. The board edge is not complete";
    for (const auto& box : skipped) {
        if (box.x0 > box.x1) continue;
        o << ", for example near (" << (box.x0 + box.x1) / 2000 << ", " << (box.y0 + box.y1) / 2000 << ") mm";
        break;
    }
    o << ".";
    return {o.str()};
}

}  // namespace kr::detail
