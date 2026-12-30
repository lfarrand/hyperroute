// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/rigid_flex_fold.hpp"

#include "mech_geometry.hpp"

#include <algorithm>
#include <iomanip>
#include <limits>
#include <locale>
#include <numbers>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {

using namespace mech;
using Ring = std::vector<Vec2>;
using Order = std::vector<FoldBend>;

void require(bool ok, const char* reason) {
    if (!ok) throw std::invalid_argument(reason);
}

Vec2 xy(V p) { return {p.x, p.y}; }
V lift(Vec2 p, double z) { return {p.x, p.y, z}; }

template<class T>
const T& named(const std::vector<T>& items, std::string_view id) {
    const auto it = std::find_if(items.begin(), items.end(), [&](const T& x) { return x.id == id; });
    require(it != items.end(), "missing region membership");
    return *it;
}

const FoldBend& hinge(const Order& order, std::string_view id) {
    const auto it = std::find_if(order.begin(), order.end(), [&](const auto& b) { return b.bridge == id; });
    require(it != order.end(), "missing bend");
    return *it;
}

struct Cylinder {
    const FoldBend& bend;
    Vec2 across;
    double angle, span;

    explicit Cylinder(const FoldBend& b, bool design = false)
        : bend(b), across(Vec2{b.line_dir.y, -b.line_dir.x} * (1 / norm(b.line_dir))),
          angle(b.bend_angle_deg * radians * (design ? 1 : b.fold_fraction)),
          span(std::abs(angle) * b.bend_radius_mm) {}

    double distance(Vec2 p) const { return dot(p - bend.line_origin, across); }

    V apply(V p, bool flexible) const {
        const double d = distance(xy(p));
        if (span == 0 || (flexible && d <= 0)) return p;
        // Consume exactly s of neutral material, then continue along the
        // exit tangent. Descendants always use the rigid exit frame.
        const double s = flexible ? std::min(d, span) : span;
        const double a = std::copysign(s / bend.bend_radius_mm, angle);
        const double radius = std::copysign(bend.bend_radius_mm, angle);
        const double offset = p.z - bend.neutral_axis_offset_mm + radius;
        const double x = (d - s) * std::cos(a) + offset * std::sin(a);
        return lift(xy(p) + across * (x - d),
                    p.z + offset * (std::cos(a) - 1) - (d - s) * std::sin(a));
    }

    std::vector<double> cuts() const {
        std::vector<double> result;
        if (span > 0) {
            const int n = std::max(1, static_cast<int>(std::ceil(std::abs(angle) / (5 * radians))));
            for (int i = 0; i <= n; ++i) result.push_back(span * i / n);
        }
        return result;
    }
};

// Compose leaf to root in the original flat frames. No accumulation across edits.
V transform(const Order& order, std::string_view region, V p) {
    for (;;) {
        const auto it = std::find_if(order.begin(), order.end(), [&](const auto& b) {
            return b.child == region || b.bridge == region;
        });
        if (it == order.end()) return p;
        p = Cylinder(*it).apply(p, region == it->bridge);
        region = it->parent;
    }
}

void normalize(Ring& ring) {
    require(ring.size() >= 3, "missing outline");
    if (cross(ring[1] - ring[0], ring[2] - ring[0]) < 0) std::reverse(ring.begin(), ring.end());
    for (std::size_t i = 0; i < ring.size(); ++i) {
        const auto j = (i + 1) % ring.size();
        require(norm(ring[i]) < 1e6, "invalid coordinate");
        for (std::size_t k = 0; k < ring.size(); ++k)
            if (k != i && k != j)
                require(cross(ring[j] - ring[i], ring[k] - ring[i]) > eps, "expected strictly convex outline");
    }
}

bool contains(const Ring& ring, Vec2 p) {
    auto prev = ring.back();
    for (auto q : ring) {
        if (cross(q - prev, p - prev) < -eps * norm(q - prev)) return false;
        prev = q;
    }
    return true;
}

// Half-plane clipping is shared by the curved mesh and the flat audits.
template<class Distance>
Ring half_plane(const Ring& ring, Distance distance) {
    Ring out;
    if (ring.empty()) return out;
    auto a = ring.back();
    for (auto b : ring) {
        const double x = distance(a), y = distance(b);
        if ((x < -eps && y > eps) || (y < -eps && x > eps))
            out.push_back(a + (b - a) * (x / (x - y)));
        if (y >= -eps) out.push_back(b);
        a = b;
    }
    return out;
}

Ring clip(const Ring& ring, const Cylinder& c, double cut, bool above) {
    return half_plane(ring, [&](Vec2 p) { return (c.distance(p) - cut) * (above ? 1 : -1); });
}

// An edge of either convex region must separate the interiors. A bridge
// attachment additionally needs a common edge of positive length.
bool separates(const Ring& a, const Ring& b) {
    auto prev = a.back();
    for (auto q : a) {
        if (std::all_of(b.begin(), b.end(), [&](Vec2 p) {
                return cross(q - prev, p - prev) <= eps * norm(q - prev);
            })) return true;
        prev = q;
    }
    return false;
}

struct Seam {
    Vec2 start, along;
    double width;
};

Seam transition(const Ring& flex, const Ring& island) {
    auto a = flex.back();
    for (auto b : flex) {
        const auto u = (b - a) * (1 / norm(b - a));
        auto p = island.back();
        for (auto q : island) {
            if (std::abs(cross(u, p - a)) <= eps && std::abs(cross(u, q - a)) <= eps) {
                const double lo = std::max(0., dot(q - a, u));
                const double hi = std::min(norm(b - a), dot(p - a, u));
                if (hi > lo + eps) return {a + u * lo, u, hi - lo};
            }
            p = q;
        }
        a = b;
    }
    throw std::invalid_argument("missing rigid-flex transition");
}

double overlap(const Ring& stiffener, const Ring& flex, const Seam& seam) {
    const auto along = [&](Vec2 p) { return dot(p - seam.start, seam.along); };
    const auto depth = [&](Vec2 p) { return cross(seam.along, p - seam.start); };
    auto patch = half_plane(stiffener, along);
    patch = half_plane(patch, [&](Vec2 p) { return seam.width - along(p); });
    if (std::none_of(patch.begin(), patch.end(), [&](Vec2 p) { return depth(p) <= eps; })) return 0;
    auto a = flex.back();
    for (auto b : flex) {
        patch = half_plane(patch, [&](Vec2 p) { return cross(b - a, p - a); });
        a = b;
    }
    double reach = 0;
    for (auto p : patch) reach = std::max(reach, depth(p));
    return reach;
}

std::pair<double, double> extent(const Ring& ring, const Cylinder& c) {
    double low = c.distance(ring.front()), high = low;
    for (auto p : ring) {
        low = std::min(low, c.distance(p));
        high = std::max(high, c.distance(p));
    }
    return {low, high};
}

void validate(const FoldBoard& board, const Order& order) {
    named(board.islands, board.root);
    require(order.size() == board.bridges.size() && order.size() + 1 == board.islands.size(), "incomplete tree");
    std::set<std::string> children{board.root}, bridges;
    for (const auto& b : order) {
        const auto& flex = named(board.bridges, b.bridge);
        const auto& parent = named(board.islands, b.parent);
        const auto& child = named(board.islands, b.child);
        require(children.insert(b.child).second && bridges.insert(b.bridge).second, "duplicate attachment");
        require(norm(b.line_origin) < 1e6 && norm(b.line_dir) > eps && norm(b.line_dir) < 1e6 &&
                std::abs(b.bend_angle_deg) <= 180 && b.fold_fraction >= 0 && b.fold_fraction <= 1 &&
                std::abs(b.neutral_axis_offset_mm) <= flex.thickness_mm / 2 &&
                b.bend_radius_mm > 0 &&
                b.bend_radius_mm < 1e6, "invalid cylinder");
        const Cylinder c(b, true);
        const auto [start, end] = extent(flex.outline, c);
        require(start <= eps && end + eps >= c.span && extent(parent.outline, c).second <= eps &&
                extent(child.outline, c).first + eps >= c.span, "bend exceeds bridge");
    }
    std::set<std::string> reached{board.root};
    for (std::size_t i = 0; i < order.size(); ++i)
        for (const auto& b : order)
            if (reached.contains(b.parent)) reached.insert(b.child);
    require(reached == children, "cyclic fold tree");
    for (const auto& s : board.stiffeners) {
        const auto& b = hinge(order, s.bridge);
        require(s.island == b.parent || s.island == b.child, "stiffener attachment");
    }
}

std::ostringstream output() {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10);
    return out;
}

}  // namespace

RigidFlexFoldEngine::RigidFlexFoldEngine(FoldBoard board, Order order) : board_(std::move(board)) {
    std::set<std::string> ids;
    const auto identify = [&](const std::string& id) {
        require(!id.empty() && id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                "0123456789_.-") == std::string::npos && ids.insert(id).second, "invalid or duplicate id");
    };
    std::vector<const Ring*> outlines;
    for (auto* regions : {&board_.islands, &board_.bridges})
        for (auto& r : *regions) {
            identify(r.id);
            normalize(r.outline);
            for (const auto* other : outlines)
                require(separates(r.outline, *other) || separates(*other, r.outline), "overlapping regions");
            outlines.push_back(&r.outline);
            require(r.thickness_mm > eps && r.thickness_mm < 1e6 && r.copper_layers > 0, "invalid stackup");
        }
    for (const auto& part : board_.components) {
        identify(part.id);
        named(board_.islands, part.region);
        require(length(part.low) < 1e6 && length(part.high) < 1e6 && part.low.x < part.high.x &&
                part.low.y < part.high.y && part.low.z < part.high.z, "invalid component");
    }
    for (auto& s : board_.stiffeners) {
        identify(s.id);
        normalize(s.outline);
        require(s.low_z_mm < s.high_z_mm && s.low_z_mm > -1e6 && s.high_z_mm < 1e6, "invalid stiffener");
    }
    for (const auto& f : board_.features) {
        identify(f.id);
        const auto& shape = f.copper_mm;
        require(shape.holes.empty() && norm(shape.a) < 1e6 && norm(shape.b) < 1e6 &&
                shape.r >= 0 && shape.r < 1e6 &&
                (shape.kind != Shape::Kind::Polygon || shape.pts.size() >= 3), "invalid copper feature");
        for (auto p : shape.pts) require(norm(p) < 1e6, "invalid pad vertex");
    }
    for (const auto& t : board_.traces) {
        identify(t.id);
        require(t.path.size() >= 2 && norm(t.path.front()) < 1e6 && t.width_mm > 0 && t.width_mm < 1e6 && std::abs(t.z_mm) < 1e6,
                "invalid trace");
        for (std::size_t i = 1; i < t.path.size(); ++i)
            require(norm(t.path[i] - t.path[i-1]) > eps && norm(t.path[i]) < 1e6, "invalid trace point");
    }
    for (const auto& p : board_.enclosure) {
        identify(p.id);
        require(length(p.outward) > eps && length(p.outward) < 1e6 && std::isfinite(p.offset_mm), "invalid plane");
    }
    validate(board_, order);
    for (const auto& b : order) {
        const auto& flex = named(board_.bridges, b.bridge);
        transition(flex.outline, named(board_.islands, b.parent).outline);
        transition(flex.outline, named(board_.islands, b.child).outline);
    }
    history_.push_back(std::move(order));
}

void RigidFlexFoldEngine::edit(Order order) {
    validate(board_, order);
    for (const auto& b : order) {
        const auto& old = hinge(bends(), b.bridge);
        require(old.parent == b.parent && old.child == b.child, "cannot reassign island");
    }
    history_.resize(cursor_ + 1);
    history_.push_back(std::move(order));
    ++cursor_;
}

bool RigidFlexFoldEngine::undo() {
    if (!cursor_) return false;
    --cursor_;
    return true;
}

bool RigidFlexFoldEngine::redo() {
    if (cursor_ + 1 == history_.size()) return false;
    ++cursor_;
    return true;
}

std::string RigidFlexFoldEngine::save() const {
    auto out = output();
    out << "fold-v1 " << board_.root << '\n';
    for (const auto& b : bends())
        out << b.bridge << ' ' << b.parent << ' ' << b.child << ' ' << b.line_origin.x << ' ' << b.line_origin.y
            << ' ' << b.line_dir.x << ' ' << b.line_dir.y << ' ' << b.bend_radius_mm << ' ' << b.bend_angle_deg
            << ' ' << b.fold_fraction << ' ' << b.neutral_axis_offset_mm << ' '
            << (b.bend_class == BendClass::DynamicFlex) << '\n';
    return out.str();
}

void RigidFlexFoldEngine::reload(std::string_view saved) {
    std::istringstream in{std::string(saved)};
    in.imbue(std::locale::classic());
    std::string version, root;
    require((in >> version >> root) && version == "fold-v1" && root == board_.root, "invalid fold file");
    Order order(bends().size());
    for (auto& b : order) {
        bool dynamic = false;
        require(bool(in >> b.bridge >> b.parent >> b.child >> b.line_origin.x >> b.line_origin.y >>
                     b.line_dir.x >> b.line_dir.y >> b.bend_radius_mm >> b.bend_angle_deg >>
                     b.fold_fraction >> b.neutral_axis_offset_mm >> dynamic), "invalid saved bend");
        b.bend_class = dynamic ? BendClass::DynamicFlex : BendClass::StaticInstall;
    }
    require((in >> std::ws).eof(), "extra fold data");
    edit(std::move(order));
}

MechPoint RigidFlexFoldEngine::map(std::string_view region, MechPoint flat) const {
    if (region != board_.root) {
        const auto& order = bends();
        require(std::any_of(order.begin(), order.end(), [&](const auto& b) {
            return b.child == region || b.bridge == region;
        }), "missing region");
    }
    require(length(flat) < 1e6, "invalid point");
    return transform(bends(), region, flat);
}

namespace {

// Clip a centreline to the convex region. The returned parameters also
// split a trace crossing multiple islands and bridges for the live mesh.
std::optional<std::pair<double, double>> interval(const Ring& ring, Vec2 a, Vec2 b) {
    double lo = 0, hi = 1;
    auto prev = ring.back();
    for (auto q : ring) {
        const auto edge = q - prev;
        const double x = cross(edge, a - prev), y = cross(edge, b - prev);
        if (x < -eps && y < -eps) return {};
        if (x < 0 && y >= 0) lo = std::max(lo, x / (x - y));
        if (y < 0 && x >= 0) hi = std::min(hi, x / (x - y));
        prev = q;
    }
    if (lo >= hi) return {};
    return std::pair{lo, hi};
}

struct Run {
    const FoldTrace& trace;
    Vec2 a, b;
};

bool stacked(const Run& a, const Run& b) {
    const auto u = (a.b - a.a) * (1 / norm(a.b - a.a));
    if (a.trace.layer == b.trace.layer || std::abs(cross(u, b.b - b.a)) > eps) return false;
    const auto x = dot(b.a - a.a, u), y = dot(b.b - a.a, u);
    return std::min(x, y) < norm(a.b - a.a) - eps && std::max(x, y) > eps &&
           std::abs(cross(u, b.a - a.a)) < (a.trace.width_mm + b.trace.width_mm) / 2;
}

Shape footprint(const FoldComponent& part) {
    return Shape::rect(part.low.x, part.low.y, part.high.x, part.high.y);
}

}  // namespace

std::vector<BendFinding> RigidFlexFoldEngine::audit() const {
    std::vector<BendFinding> findings;
    for (const auto& bend : bends()) {
        const auto& flex = named(board_.bridges, bend.bridge);
        const Cylinder c(bend, true);
        const double minimum = flex.thickness_mm *
            (bend.bend_class == BendClass::DynamicFlex ? 100 : flex.copper_layers > 2 ? 20 : 10);
        if (bend.bend_radius_mm < minimum)
            findings.push_back({BendRule::Radius, flex.id, flex.id, {}, bend.bend_radius_mm, minimum});
        for (const auto& s : board_.stiffeners) {
            if (s.bridge != flex.id) continue;
            const auto seam = transition(flex.outline, named(board_.islands, s.island).outline);
            const double reach = overlap(s.outline, flex.outline, seam);
            if (reach + eps < .5)
                findings.push_back({BendRule::StiffenerOverlap, flex.id, s.id, {}, reach, .5});
        }
        if (c.span == 0) continue;
        const auto zone = Shape::polygon(clip(clip(flex.outline, c, 0, true), c, c.span, false));
        require(zone.pts.size() >= 3, "unresolved bend zone");
        for (const auto& f : board_.features)
            if (dist_shape_shape(zone, f.copper_mm) <= eps)
                findings.push_back({f.kind == FoldFeatureKind::Via ? BendRule::Via : BendRule::SmdPad,
                                    flex.id, f.id, {}});
        for (const auto& part : board_.components)
            if (dist_shape_shape(zone, footprint(part)) <= eps)
                findings.push_back({BendRule::Component, flex.id, part.id, {}});

        std::vector<Run> runs;
        for (const auto& t : board_.traces) {
            for (std::size_t i = 1; i < t.path.size(); ++i) {
                const auto a = t.path[i-1], b = t.path[i], d = b - a;
                if (dist_segment_shape(a, b, zone) > t.width_mm / 2 + eps) continue;
                if (std::abs(cross(c.across, d)) > norm(d) * std::sin(15 * radians) + eps)
                    findings.push_back({BendRule::Direction, flex.id, t.id, {}});
                if (i > 1 && dot(a - t.path[i-2], d) <= eps && dist_point_shape(a, zone) <= t.width_mm / 2)
                    findings.push_back({BendRule::SharpCorner, flex.id, t.id, {}});
                if (flex.copper_layers != 2) continue;
                if (const auto range = interval(zone.pts, a, b)) {
                    const Run run{t, a + d * range->first, a + d * range->second};
                    for (const auto& previous : runs)
                        if (stacked(previous, run))
                            findings.push_back({BendRule::StackedCopper, flex.id, previous.trace.id, t.id});
                    runs.push_back(run);
                }
            }
        }
    }
    return findings;
}

namespace {

// Split both skins at the tangent lines and at most every five degrees.
// Adjacent strips share their edge vertices and have no internal walls.
FoldMesh prism(const Order& order, const std::string& id, FoldMeshKind kind, const std::string& owner,
               const Ring& outline, double low, double high) {
    FoldMesh mesh{id, kind, {}, {}};
    std::vector<V> flat;
    const auto index = [&](Vec2 p, double z) {
        const auto v = lift(p, z);
        for (std::size_t i = 0; i < flat.size(); ++i)
            if (length(flat[i] - v) < eps) return i;
        flat.push_back(v);
        mesh.vertices.push_back(transform(order, owner, v));
        return flat.size() - 1;
    };
    const auto strip = [&](const Ring& ring) {
        if (ring.size() < 3) return;
        std::vector<std::size_t> bottom, top;
        for (auto p : ring) {
            bottom.push_back(index(p, low));
            top.push_back(index(p, high));
        }
        for (std::size_t i = 2; i < ring.size(); ++i) {
            mesh.triangles.push_back({bottom[0], bottom[i], bottom[i-1]});
            mesh.triangles.push_back({top[0], top[i-1], top[i]});
        }
        for (std::size_t i = 0; i < ring.size(); ++i) {
            const auto j = (i + 1) % ring.size();
            if (dist_point_polyline_closed((ring[i] + ring[j]) * .5, outline) > eps) continue;
            mesh.triangles.push_back({bottom[i], bottom[j], top[j]});
            mesh.triangles.push_back({bottom[i], top[j], top[i]});
        }
    };
    Ring rest = outline;
    if (kind == FoldMeshKind::Flex) {
        const Cylinder c(hinge(order, owner));
        for (double cut : c.cuts()) {
            strip(clip(rest, c, cut, false));
            rest = clip(rest, c, cut, true);
        }
    }
    strip(rest);
    return mesh;
}

FoldMesh trace_mesh(const FoldBoard& board, const Order& order, const FoldTrace& t) {
    FoldMesh mesh{t.id, FoldMeshKind::Copper, {}, {}};
    for (std::size_t i = 1; i < t.path.size(); ++i) {
        const auto a = t.path[i-1], b = t.path[i], d = b - a;
        std::vector<double> cuts{0, 1};
        for (const auto* regions : {&board.islands, &board.bridges})
            for (const auto& r : *regions)
                if (const auto range = interval(r.outline, a, b)) {
                    cuts.push_back(range->first);
                    cuts.push_back(range->second);
                    if (regions != &board.bridges) continue;
                    const Cylinder c(hinge(order, r.id));
                    const double along = dot(d, c.across);
                    if (std::abs(along) <= eps) continue;
                    for (double cut : c.cuts()) {
                        const double u = (cut - c.distance(a)) / along;
                        if (u > range->first && u < range->second) cuts.push_back(u);
                    }
                }
        std::sort(cuts.begin(), cuts.end());
        for (std::size_t j = 1; j < cuts.size(); ++j) {
            if (cuts[j] - cuts[j-1] <= 1e-12) continue;
            const auto mid = a + d * std::midpoint(cuts[j-1], cuts[j]);
            const FoldRegion* owner = nullptr;
            for (const auto* regions : {&board.islands, &board.bridges})
                for (const auto& r : *regions)
                    if (contains(r.outline, mid)) owner = &r;
            require(owner && t.layer < owner->copper_layers, "unmapped trace or layer");
            const auto point = [&](double u) { return transform(order, owner->id, lift(a + d * u, t.z_mm)); };
            if (mesh.vertices.empty()) mesh.vertices.push_back(point(cuts[j-1]));
            else require(length(mesh.vertices.back() - point(cuts[j-1])) < 1e-6, "discontinuous trace");
            mesh.vertices.push_back(point(cuts[j]));
        }
    }
    return mesh;
}

struct Bounds {
    V low, high;
    explicit Bounds(const std::vector<V>& points) : low(points.front()), high(low) {
        for (auto p : points) {
            if (p.x < low.x) low.x = p.x;
            if (p.y < low.y) low.y = p.y;
            if (p.z < low.z) low.z = p.z;
            if (p.x > high.x) high.x = p.x;
            if (p.y > high.y) high.y = p.y;
            if (p.z > high.z) high.z = p.z;
        }
    }
    double distance(const Bounds& b) const {
        const auto u = low - b.high, v = b.low - high;
        return length({std::max({0., u.x, v.x}), std::max({0., u.y, v.y}), std::max({0., u.z, v.z})});
    }
};

// A plane can touch the cylinder between mesh samples. At fixed arc
// distance its support is linear along the axis and through the thickness,
// so it suffices to examine each skin's perimeter. On a straight flat edge
// the folded support is a sinusoid plus a linear term in the swept angle.
V curved_support(const FoldBoard& board, const Order& order, const FoldMesh& mesh, V n, V best) {
    const auto& r = named(board.bridges, mesh.id);
    const auto& b = hinge(order, mesh.id);
    const Cylinder c(b);
    if (c.span == 0) return best;
    const auto parent = [&](V p) { return transform(order, b.parent, p); };
    const auto projected = [&](V direction) { return dot(n, parent(direction) - parent({})); };
    const Vec2 axis{-c.across.y, c.across.x};
    const double sign = std::copysign(1., c.angle);
    const double x = projected(lift(c.across, 0)), z = -sign * projected({0, 0, 1});
    const double amplitude = std::hypot(x, z);
    if (amplitude < 1e-14) return best;
    const double phase = std::atan2(z, x), axial = projected(lift(axis, 0));
    auto a = r.outline.back();
    for (auto p : r.outline) {
        const double delta = dot(p - a, c.across);
        if (std::abs(delta) > eps) {
            for (double height : {-r.thickness_mm / 2, r.thickness_mm / 2}) {
                const double rho = b.bend_radius_mm + sign * (height - b.neutral_axis_offset_mm);
                const double slope = axial * dot(p - a, axis) / delta;
                const double cosine = -slope * b.bend_radius_mm / (rho * amplitude);
                if (std::abs(cosine) > 1) continue;
                // The minus root is a minimum. Wrap the maximum into one turn.
                double theta = phase + std::acos(cosine);
                if (theta < 0) theta += 2 * std::numbers::pi;
                if (theta > std::abs(c.angle)) continue;
                const double u = (theta * b.bend_radius_mm - c.distance(a)) / delta;
                if (u < 0 || u > 1) continue;
                const auto v = parent(c.apply(lift(a + (p - a) * u, height), true));
                if (dot(n, v) > dot(n, best)) best = v;
            }
        }
        a = p;
    }
    return best;
}

FoldPreview pose(const FoldBoard& board, const Order& order, double limit) {
    require(std::isfinite(limit) && limit >= 0, "invalid minimum gap");
    FoldPreview result;
    std::vector<std::string> owners;
    for (const auto& r : board.islands) {
        result.meshes.push_back(prism(order, r.id, FoldMeshKind::Rigid, r.id, r.outline,
                                      -r.thickness_mm / 2, r.thickness_mm / 2));
        owners.push_back(r.id);
    }
    for (const auto& p : board.components) {
        result.meshes.push_back(prism(order, p.id, FoldMeshKind::Component, p.region, footprint(p).pts,
                                      p.low.z, p.high.z));
        owners.push_back(p.region);
    }
    for (const auto& s : board.stiffeners) {
        const auto& b = hinge(order, s.bridge);
        const Cylinder c(b);
        const auto [low, high] = extent(s.outline, c);
        require(c.span == 0 || (s.island == b.parent ? high <= eps : low >= c.span - eps),
                "stiffener would deform");
        const auto kind = s.material == StiffenerMaterial::PI ? FoldMeshKind::PI :
                          s.material == StiffenerMaterial::FR4 ? FoldMeshKind::FR4 : FoldMeshKind::SS304;
        result.meshes.push_back(prism(order, s.id, kind, s.island, s.outline, s.low_z_mm, s.high_z_mm));
        owners.push_back(s.island);
    }

    const auto record = [&](FoldGap gap) {
        if (!result.closest || gap.gap_mm < result.closest->gap_mm) result.closest = gap;
        if (gap.gap_mm <= limit + eps) result.violations.push_back(std::move(gap));
    };
    MechAssembly assembly;
    std::vector<Solid> solids;
    std::vector<Bounds> bounds;
    for (std::size_t i = 0; i < owners.size(); ++i) {
        const auto& mesh = result.meshes[i];
        auto& body = assembly.bodies.emplace_back();
        body.vertices = mesh.vertices;
        for (const auto& tri : mesh.triangles) body.faces.emplace_back(tri.begin(), tri.end());
        auto shape = solid(assembly, i);
        require(shape.has_value(), "uncertain folded solid");
        solids.push_back(std::move(*shape));
        bounds.emplace_back(mesh.vertices);
        for (std::size_t j = 0; j < i; ++j) {
            if (owners[i] == owners[j]) continue;
            if (result.closest && bounds[i].distance(bounds[j]) > std::max(limit, result.closest->gap_mm) + eps)
                continue;
            V witness;
            const auto gap = clearance(solids[j], solids[i], limit, &witness);
            record({result.meshes[j].id, mesh.id, gap.measured, witness});
        }
    }
    for (const auto& r : board.bridges) {
        const auto& b = hinge(order, r.id);
        const double inner = r.thickness_mm / 2 + std::copysign(1., b.bend_angle_deg) * b.neutral_axis_offset_mm;
        require(b.fold_fraction * b.bend_angle_deg == 0 || b.bend_radius_mm > inner + eps,
                "collapsed inner bend surface");
        result.meshes.push_back(prism(order, r.id, FoldMeshKind::Flex, r.id, r.outline,
                                      -r.thickness_mm / 2, r.thickness_mm / 2));
    }
    for (const auto& plane : board.enclosure) {
        const auto n = unit(plane.outward);
        for (const auto& mesh : result.meshes) {
            auto point = *std::max_element(mesh.vertices.begin(), mesh.vertices.end(),
                [&](V a, V b) { return dot(a, n) < dot(b, n); });
            if (mesh.kind == FoldMeshKind::Flex) point = curved_support(board, order, mesh, n, point);
            record({mesh.id, plane.id, plane.offset_mm - dot(point, n), point});
        }
    }
    for (const auto& t : board.traces) result.meshes.push_back(trace_mesh(board, order, t));
    return result;
}

}  // namespace

FoldPreview RigidFlexFoldEngine::preview(double minimum_gap_mm) const {
    return pose(board_, bends(), minimum_gap_mm);
}

std::vector<FoldPreview> RigidFlexFoldEngine::sequence(double minimum_gap_mm) const {
    auto order = bends();
    for (auto& b : order) b.fold_fraction = 0;
    std::vector<FoldPreview> result{pose(board_, order, minimum_gap_mm)};
    for (std::size_t i = 0; i < order.size(); ++i) {
        order[i].fold_fraction = bends()[i].fold_fraction;
        result.push_back(pose(board_, order, minimum_gap_mm));
    }
    return result;
}

namespace {

struct Style {
    const char* name;
    std::array<int, 3> rgb;
};
constexpr Style styles[] = {
    {"rigid", {27, 115, 76}}, {"flex", {228, 151, 42}}, {"component", {60, 65, 76}},
    {"PI", {188, 103, 30}}, {"FR4", {107, 155, 66}}, {"SS304", {169, 180, 196}}, {"copper", {205, 112, 55}}
};

}  // namespace

std::string FoldPreview::obj() const {
    auto out = output();
    std::size_t base = 1;
    for (const auto& m : meshes) {
        const auto& style = styles[static_cast<std::size_t>(m.kind)];
        out << "o " << m.id << "\ng " << style.name << '\n';
        for (auto v : m.vertices) {
            out << "v " << v.x << ' ' << v.y << ' ' << v.z;
            for (int channel : style.rgb) out << ' ' << channel / 255.;
            out << '\n';
        }
        for (auto t : m.triangles) out << "f " << base + t[0] << ' ' << base + t[1] << ' ' << base + t[2] << '\n';
        if (m.kind == FoldMeshKind::Copper) {
            out << 'l';
            for (std::size_t i = 0; i < m.vertices.size(); ++i) out << ' ' << base + i;
            out << '\n';
        }
        base += m.vertices.size();
    }
    return out.str();
}

std::string FoldPreview::json() const {
    auto out = output();
    out << R"({"units":"mm","meshes":[)";
    for (const auto& m : meshes) {
        const auto& style = styles[static_cast<std::size_t>(m.kind)];
        if (&m != &meshes.front()) out << ',';
        out << R"({"id":")" << m.id << R"(","kind":")" << style.name << R"(","rgb":[)"
            << style.rgb[0] << ',' << style.rgb[1] << ',' << style.rgb[2] << R"(],"vertices":[)";
        for (const auto& v : m.vertices) {
            if (&v != &m.vertices.front()) out << ',';
            out << '[' << v.x << ',' << v.y << ',' << v.z << ']';
        }
        out << R"(],"triangles":[)";
        for (const auto& t : m.triangles) {
            if (&t != &m.triangles.front()) out << ',';
            out << '[' << t[0] << ',' << t[1] << ',' << t[2] << ']';
        }
        out << "]}";
    }
    out << "]}\n";
    return out.str();
}

}  // namespace kr
