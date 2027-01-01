// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/rigid_flex_audit.hpp"
#include "kr/regional_stack_si.hpp"

#include "copper_connected.hpp"
#include "existing.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using Json = detail::JsonValue;
using Point = exact::Point;
using Strings = std::vector<std::string>;

void require(bool valid, const std::string& message) {
    if (!valid) throw std::invalid_argument(message);
}

void fields(const Json& j, std::initializer_list<std::string_view> allowed) {
    require(j.kind == Json::Kind::Object, "expected an object");
    for (const auto& [key, value] : j.obj_val)
        require(std::find(allowed.begin(), allowed.end(), key) != allowed.end(), "unsupported field " + key);
}

const Json& field(const Json& j, const char* key, Json::Kind kind) {
    auto it = j.obj_val.find(key);
    require(it != j.obj_val.end() && it->second.kind == kind, std::string("missing or invalid ") + key);
    return it->second;
}

const std::vector<Json>& array(const Json& j, const char* key) {
    return field(j, key, Json::Kind::Array).arr_val;
}

std::int64_t integer(const Json& j, std::int64_t minimum) {
    constexpr auto limit = 10'000'000'000LL;  // 10 m, also bounds the conversion to um
    require(j.is_int && j.int_val >= minimum && j.int_val <= limit, "invalid integer or nm range");
    return j.int_val;
}

Point point(const Json& j) {
    require(j.kind == Json::Kind::Array && j.arr_val.size() == 2, "expected [x,y] in nm");
    return {integer(j.arr_val[0], -10'000'000'000LL), integer(j.arr_val[1], -10'000'000'000LL)};
}

FlexRing ring(const Json& j) {
    FlexRing p;
    for (const auto& v : array(j, "polygon_nm")) p.push_back(point(v));
    const auto n = p.size();
    require(n >= 3, "polygon needs at least three vertices");
    for (std::size_t i = 0; i < n; ++i) {
        const auto next = (i + 1) % n;
        require(p[i] != p[next], "zero-length polygon edge");
        for (std::size_t k = i + 1; k < n; ++k) {
            auto crossing = exact::crossing(p[i], p[next], p[k], p[(k + 1) % n]);
            bool adjacent = next == k || (i == 0 && k + 1 == n);
            require(crossing == (adjacent ? exact::Crossing::Touch : exact::Crossing::Apart),
                    "self-intersecting or degenerate polygon");
        }
    }
    return p;
}

std::string side(const Json& j) {
    auto s = field(j, "side", Json::Kind::String).str_val;
    require(s == "front" || s == "back", "side must be front or back");
    return s;
}

bool has(const Strings& list, const std::string& value) {
    return std::find(list.begin(), list.end(), value) != list.end();
}

FoldSequence read_folds(const Json& j, const RigidFlexSpec& spec) {
    fields(j, {"root_region", "steps", "bodies"});
    const auto region = [&](const Json& value) {
        const auto index = integer(value, 0);
        require(static_cast<std::uint64_t>(index) < spec.stackup_zones.size(), "invalid stackup region");
        return static_cast<std::size_t>(index);
    };
    FoldSequence sequence{region(field(j, "root_region", Json::Kind::Number)), {}, {}};
    require(!spec.stackup_zones[sequence.root_region].dielectric_nm, "expected a rigid root");
    std::vector<bool> used(spec.bend_zones.size());
    std::vector<std::vector<std::size_t>> children(spec.stackup_zones.size());
    std::vector<bool> attached(children.size());
    attached[sequence.root_region] = true;
    for (const auto& step : array(j, "steps")) {
        fields(step, {"bend", "parent", "child", "radius_nm", "neutral_z_nm"});
        const auto bend = integer(field(step, "bend", Json::Kind::Number), 0);
        require(static_cast<std::uint64_t>(bend) < used.size() && !used[bend], "invalid or repeated bend");
        used[bend] = true;
        const auto parent = region(field(step, "parent", Json::Kind::Number));
        const auto child = region(field(step, "child", Json::Kind::Number));
        require(!attached[child], "multiple parents or moving root");
        attached[child] = true;
        children[parent].push_back(child);
        sequence.steps.push_back({static_cast<std::size_t>(bend), parent, child,
            integer(field(step, "radius_nm", Json::Kind::Number), spec.bend_zones[bend].min_radius_nm),
            integer(field(step, "neutral_z_nm", Json::Kind::Number), -10'000'000'000LL)});
    }
    require(!sequence.steps.empty() && sequence.steps.size() == used.size(), "expected each bend once");
    // Each child has exactly one parent. A cycle cannot be reachable from the root.
    std::vector<std::size_t> queue{sequence.root_region};
    for (std::size_t i = 0; i < queue.size(); ++i)
        for (auto child : children[queue[i]]) queue.push_back(child);
    require(queue.size() == sequence.steps.size() + 1, "disconnected fold cycle");
    for (std::size_t i = 0; i < attached.size(); ++i)
        require(attached[i] || spec.stackup_zones[i].dielectric_nm, "unattached rigid region");
    for (const auto& [name, value] : field(j, "bodies", Json::Kind::Object).obj_val) {
        require(!name.empty(), "missing solid name");
        auto& owner = sequence.bodies[name];
        if (value.kind != Json::Kind::Null) {
            owner = region(value);
            require(attached[*owner], "body outside the fold tree");
        }
    }
    return sequence;
}

}  // namespace

RigidFlexSpec parse_rigid_flex(std::string_view json) {
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(json).parse(root, error)) throw std::invalid_argument(error);
    fields(root, {"schema_version", "stackup_zones", "bend_zones", "stiffeners", "coverlay_openings",
                  "tolerance_deg", "fold_sequence"});
    const auto version = integer(field(root, "schema_version", Json::Kind::Number), 0);
    require(version == (root.obj_val.contains("fold_sequence") ? 2 : 1), "unsupported schema_version");
    RigidFlexSpec spec;
    if (root.obj_val.contains("tolerance_deg")) {
        spec.tolerance_deg = field(root, "tolerance_deg", Json::Kind::Number).num_val;
        require(spec.tolerance_deg >= 0 && spec.tolerance_deg < 90, "invalid tolerance_deg");
    }
    for (const auto& j : array(root, "stackup_zones")) {
        fields(j, {"kind", "polygon_nm", "copper_layers", "dielectric_nm"});
        StackupZone zone{ring(j), {}, {}};
        const auto& kind = field(j, "kind", Json::Kind::String).str_val;
        if (kind == "flex") zone.dielectric_nm = integer(field(j, "dielectric_nm", Json::Kind::Number), 1);
        else require(kind == "rigid" && !j.obj_val.contains("dielectric_nm"), "invalid stackup kind or dielectric");
        for (const auto& l : array(j, "copper_layers")) {
            require(l.kind == Json::Kind::String && l.str_val.ends_with(".Cu") && !has(zone.copper_layers, l.str_val),
                    "invalid or duplicate copper layer");
            zone.copper_layers.push_back(l.str_val);
        }
        require(!zone.copper_layers.empty(), "no permitted copper layers");
        spec.stackup_zones.push_back(std::move(zone));
    }
    require(!spec.stackup_zones.empty(), "no stackup zones");
    for (const auto& j : array(root, "bend_zones")) {
        fields(j, {"polygon_nm", "axis_nm", "min_radius_nm", "angle_deg"});
        const auto& axis = array(j, "axis_nm");
        require(axis.size() == 2, "axis_nm needs two endpoints");
        BendZone b{ring(j), point(axis[0]), point(axis[1]), integer(field(j, "min_radius_nm", Json::Kind::Number), 1),
                   field(j, "angle_deg", Json::Kind::Number).num_val};
        require(b.axis_start_nm != b.axis_end_nm && std::abs(b.angle_deg) > 0 && std::abs(b.angle_deg) <= 180,
                "invalid bend axis or angle");
        spec.bend_zones.push_back(std::move(b));
    }
    for (const auto& j : array(root, "stiffeners")) {
        fields(j, {"polygon_nm", "side", "keepout_nm"});
        spec.stiffeners.push_back({ring(j), side(j), integer(field(j, "keepout_nm", Json::Kind::Number), 0)});
    }
    for (const auto& j : array(root, "coverlay_openings")) {
        fields(j, {"polygon_nm", "side"});
        spec.coverlay_openings.push_back({ring(j), side(j)});
    }
    if (version == 2) spec.fold_sequence = read_folds(field(root, "fold_sequence", Json::Kind::Object), spec);
    return spec;
}

namespace {

Vec2 um(Point p) { return {p.x / 1000.0, p.y / 1000.0}; }
Point nm(Vec2 p) { return {std::llround(p.x * 1000), std::llround(p.y * 1000)}; }

Shape polygon(const FlexRing& ring) {
    std::vector<Vec2> pts;
    for (auto p : ring) pts.push_back(um(p));
    return Shape::polygon(std::move(pts));
}

template<class F>
void edges(const Shape& polygon, F visit) {
    for (std::size_t i = 0; i < polygon.pts.size(); ++i)
        visit(polygon.pts[i], polygon.pts[(i + 1) % polygon.pts.size()]);
}

bool inside(Vec2 p, const Shape& shape) { return dist_point_shape(p, shape) <= kZeroGap; }

// Split a line wherever it enters or leaves a region, including a run along
// its boundary. Midpoint classification then works for concave regions too.
std::vector<double> splits(Vec2 a, Vec2 b, const std::vector<Shape>& regions) {
    std::vector<double> cuts{0, 1};
    for (const auto& region : regions)
        detail::split_round_boundary(a, b, region, cuts);
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end(), [](double x, double y) {
        return std::abs(x - y) < 1e-12;
    }), cuts.end());
    return cuts;
}

bool contains(const Shape& region, const Shape& shape) {
    if (shape.kind != Shape::Kind::Polygon) {
        const auto b = shape.kind == Shape::Kind::Circle ? shape.a : shape.b;
        if (!inside(shape.a, region)) return false;
        bool fits = true;
        edges(region, [&](Vec2 p, Vec2 q) {
            if (dist_segment_segment(shape.a, b, p, q) + kZeroGap < shape.r) fits = false;
        });
        return fits;
    }
    bool fits = true;
    edges(shape, [&](Vec2 a, Vec2 b) {
        auto cuts = splits(a, b, {region});
        for (std::size_t i = 1; i < cuts.size(); ++i)
            if (!inside(a + (b - a) * ((cuts[i - 1] + cuts[i]) / 2), region)) fits = false;
    });
    return fits;
}

// Find a point shared by all three shapes. Pairwise overlaps alone can
// occur at three different locations, all outside the actual violation.
std::optional<Vec2> common(const Shape& zone, const Shape& a, const Shape& b) {
    std::optional<Vec2> hit;
    auto test = [&](Vec2 p) {
        if (!hit && inside(p, zone) && inside(p, a) && inside(p, b)) hit = p;
    };
    for (const Shape* poly : {&zone, &a, &b}) {
        edges(*poly, [&](Vec2 p, Vec2 q) {
            if (hit) return;
            std::vector<double> cuts{0};
            for (const Shape* other : {&zone, &a, &b})
                if (other != poly) detail::split_round_boundary(p, q, *other, cuts);
            for (double t : cuts) test(p + (q - p) * t);
        });
    }
    // If the intersection lies entirely within the polygon, a pair of
    // capsules has a common point on the shortest line between its spines.
    auto spine = [](const Shape& s) { return s.kind == Shape::Kind::Circle ? s.a : s.b; };
    auto project = [&](const Shape& x, const Shape& y) {
        Vec2 d = spine(y) - y.a;
        for (Vec2 p : {x.a, spine(x)}) {
            test(p);
            if (y.kind == Shape::Kind::Polygon) continue;
            Vec2 q = y.a;
            if (dot(d, d) > 0) q = q + d * std::clamp(dot(p - q, d) / dot(d, d), 0.0, 1.0);
            if (x.r + y.r > 0) test(p + (q - p) * (x.r / (x.r + y.r)));
        }
    };
    if (a.kind != Shape::Kind::Polygon) project(a, b);
    if (b.kind != Shape::Kind::Polygon) project(b, a);
    if (a.kind == Shape::Kind::Capsule && b.kind == Shape::Kind::Capsule) {
        Vec2 d = a.b - a.a, e = b.b - b.a;
        if (cross(d, e) != 0) test(a.a + d * (cross(b.a - a.a, e) / cross(d, e)));
    }
    return hit;
}

std::string id(const char* kind, std::size_t index) {
    return std::string(kind) + "[" + std::to_string(index) + "]";
}

struct Copper {
    Shape shape;
    std::string name, net, layer;
    const KiCadSegment* track = nullptr;
    bool pad = false;
};

struct Audit {
    const RigidFlexSpec& spec;
    Strings layers;
    RigidFlexReport report;
    std::vector<Shape> regions, bends;
    std::vector<Copper> copper;

    void issue(std::string code, std::string feature, const Copper& c, Vec2 p, std::string related = {}) {
        report.findings.push_back({std::move(code), std::move(feature), c.name, c.net, c.layer, nm(p),
                                   std::move(related)});
    }

    void restricted(const Copper& c, Vec2 center) {
        for (std::size_t i = 0; i < bends.size(); ++i)
            if (shapes_connect(bends[i], c.shape)) issue("bend.keepout", id("bend", i), c, center);
        for (std::size_t i = 0; i < spec.stiffeners.size(); ++i) {
            const auto& stiff = spec.stiffeners[i];
            // A stiffener changes strain on both faces, even for a back-side pad.
            double gap = 1e300;
            edges(polygon(stiff.polygon_nm), [&](Vec2 a, Vec2 b) {
                gap = std::min(gap, dist_segment_shape(a, b, c.shape));
            });
            if (gap <= stiff.keepout_nm / 1000.0 + kZeroGap)
                issue("stiffener.edge", id("stiffener", i), c, center);
        }
    }

    // The native reader keeps these objects in the S-expression tree only.
    void check_graphics(const KiCadSExpr& parent) {
        for (const auto& item : parent.items) {
            const auto& kind = item.head();
            if (kind == "footprint" || kind == "module") check_graphics(item);
            if (!kind.starts_with("gr_") && !kind.starts_with("fp_") && kind != "property") continue;
            const auto* layer = item.find("layer");
            if (layer && layer->size() > 1 && layer->items[1].atom.ends_with(".Cu"))
                report.unknown.push_back("unsupported " + kind + " on " + layer->items[1].atom);
        }
    }

    void collect(const KiCadPcb& pcb) {
        check_graphics(pcb.root);
        if (!pcb.arcs.empty()) report.unknown.push_back("curved traces are unsupported");
        for (const auto& warning : pcb.warnings) report.unknown.push_back(warning);
        for (std::size_t i = 0; i < pcb.segments.size(); ++i) {
            const auto& t = pcb.segments[i];
            if (t.width_um <= 0 || nm(t.start_um) == nm(t.end_um)) {
                report.unknown.push_back(id("segment", i) + " has invalid dimensions");
                continue;
            }
            copper.push_back({Shape::capsule(t.start_um, t.end_um, t.width_um / 2),
                              id("segment", i), t.net_name, t.layer, &t});
        }
        for (std::size_t i = 0; i < pcb.vias.size(); ++i) {
            const auto& v = pcb.vias[i];
            Copper c{Shape::circle(v.position_um, std::max(v.size_um, v.drill_um) / 2),
                     id("via", i), v.net_name, v.start_layer};
            restricted(c, v.position_um);
            if (v.span_layers.empty() || !v.padstack_raw.empty() || v.size_um <= 0)
                report.unknown.push_back(c.name + " has an unknown span or padstack");
            for (const auto& l : v.span_layers) {
                c.layer = l;
                copper.push_back(c);
            }
        }
        for (const auto& fp : pcb.footprints) {
            for (const auto& p : fp.pads) {
                if (p.pad_type == "np_thru_hole" && p.copper_layers.empty()) continue;
                if (p.pad_type != "smd" && p.pad_type != "thru_hole" && p.pad_type != "connect" &&
                    p.pad_type != "np_thru_hole") report.unknown.push_back("unsupported pad type");
                Copper c{p.copper_shape_world(), fp.reference + "." + p.pad_number,
                         p.net_name, "", nullptr, true};
                if ((p.pad_shape != "circle" && p.pad_shape != "rect" && p.pad_shape != "oval") ||
                    p.size_um.x <= 0 || p.size_um.y <= 0 || p.copper_layers.empty())
                    report.unknown.push_back(c.name + " has unsupported pad geometry or layers");
                if (!p.copper_layers.empty()) c.layer = p.copper_layers.front();
                restricted(c, p.position_um);
                if (p.pad_type == "thru_hole") {
                    auto hole = p.hole_shape_world();
                    if (!hole) report.unknown.push_back(c.name + " has no plated drill geometry");
                    else {
                        Copper drill{*hole, c.name + ".drill", c.net, c.layer};
                        restricted(drill, p.position_um);
                    }
                }
                for (const auto& layer : p.copper_layers) {
                    c.layer = layer;
                    copper.push_back(c);
                }
            }
        }
        for (std::size_t i = 0; i < pcb.zones.size(); ++i) {
            const auto& z = pcb.zones[i];
            if (z.is_keepout) continue;
            if (z.filled_polygons.empty()) report.unknown.push_back(id("zone", i) + " lacks saved copper");
            for (const auto& fill : z.filled_polygons) {
                if (fill.pts_um.size() < 3) report.unknown.push_back(id("zone", i) + " invalid fill");
                else copper.push_back({Shape::polygon(fill.pts_um), id("zone", i), z.net_name, fill.layer});
            }
        }
    }

    // A widened section must continue into a narrower trace on this net
    // and layer. A filled flare counts only if it spans both trace edges
    // and extends beyond them at the actual crossing.
    bool anchored(const Copper& c, Vec2 p) const {
        const auto& t = *c.track;
        auto d = t.end_um - t.start_um;
        Vec2 normal = Vec2{-d.y, d.x} * (0.625 * t.width_um / norm(d));
        for (const auto& other : copper) {
            if (&c == &other || c.net.empty() || other.net != c.net || other.layer != c.layer) continue;
            if (!other.track) {
                if (other.shape.kind != Shape::Kind::Polygon) continue;
                const auto along = d * (t.width_um / (4 * norm(d)));
                if (contains(other.shape, Shape::polygon({p - normal - along, p + normal - along,
                                                         p + normal + along, p - normal + along}))) return true;
                continue;
            }
            const auto& u = *other.track;
            auto e = u.end_um - u.start_um;
            if (std::abs(cross(d, e)) > 1e-9 * norm(d) * norm(e)) continue;
            for (auto a : {t.start_um, t.end_um}) {
                if (nm(a) != nm(u.start_um) && nm(a) != nm(u.end_um)) continue;
                if (t.width_um >= 1.25 * u.width_um ||
                    (u.width_um >= 1.25 * t.width_um && nm(a) == nm(p))) return true;
            }
        }
        return false;
    }

    // Resolve the stack on each open interval. Endpoints on a shared
    // boundary count only if the connected trace continues on the other side.
    struct End {
        const Copper* copper;
        Point position;
        bool flex;
    };
    std::vector<End> ends;

    void transitions(const Copper& c) {
        const auto& t = *c.track;
        auto d = t.end_um - t.start_um;
        auto cuts = splits(t.start_um, t.end_um, regions);
        std::optional<bool> previous;
        for (std::size_t i = 1; i < cuts.size(); ++i) {
            auto mid = t.start_um + d * ((cuts[i - 1] + cuts[i]) / 2);
            std::optional<bool> flex;
            for (std::size_t k = 0; k < regions.size(); ++k) {
                if (!inside(mid, regions[k])) continue;
                if (flex.has_value()) report.unknown.push_back(c.name + " ambiguous stackup");
                flex = spec.stackup_zones[k].dielectric_nm.has_value();
            }
            if (!flex.has_value()) report.unknown.push_back(c.name + " outside stackup zones");
            auto p = t.start_um + d * cuts[i - 1];
            if (previous && flex && *previous != *flex && !anchored(c, p))
                issue("transition.anchor", "stackup", c, p);
            if (flex && i == 1) ends.push_back({&c, nm(t.start_um), *flex});
            if (flex && i + 1 == cuts.size()) ends.push_back({&c, nm(t.end_um), *flex});
            previous = flex;
        }
    }

    void check_stackup() {
        for (const auto& c : copper) {
            bool covered = false;
            if (!has(layers, c.layer)) report.unknown.push_back(c.name + " unknown copper layer");
            for (std::size_t i = 0; i < regions.size(); ++i) {
                if (!shapes_connect(c.shape, regions[i])) continue;
                covered = true;
                if (!has(spec.stackup_zones[i].copper_layers, c.layer)) {
                    auto hit = common(regions[i], c.shape, regions[i]);
                    if (hit) issue("stackup.layer", id("stackup", i), c, *hit);
                    else report.unknown.push_back(c.name + " unresolved layer intersection");
                }
            }
            if (!covered) report.unknown.push_back(c.name + " has no stackup");
            if (c.track) transitions(c);
        }
        for (const auto& a : ends) {
            if (a.flex) continue;
            for (const auto& b : ends) {
                if (!b.flex || a.position != b.position || a.copper->layer != b.copper->layer ||
                    a.copper->net != b.copper->net) continue;
                auto p = um(a.position);
                if (!anchored(*a.copper, p) && !anchored(*b.copper, p))
                    issue("transition.anchor", "stackup", *a.copper, p, b.copper->name);
            }
        }
    }

    void check_bend(std::size_t i) {
        const auto& bend = bends[i];
        const auto& b = spec.bend_zones[i];
        const auto feature = id("bend", i);
        auto axis = um(b.axis_end_nm) - um(b.axis_start_nm);
        if (dist_segment_shape(um(b.axis_start_nm), um(b.axis_end_nm), bend) > kZeroGap)
            report.unknown.push_back(feature + " axis misses polygon");
        const Strings* stack = nullptr;
        for (std::size_t k = 0; k < regions.size(); ++k) {
            const auto& zone = spec.stackup_zones[k];
            if (zone.dielectric_nm && contains(regions[k], bend)) {
                if (stack) report.unknown.push_back(feature + " ambiguous flex stack");
                stack = &zone.copper_layers;
            }
        }
        if (!stack) report.unknown.push_back(feature + " needs a containing flex stack");
        const double limit = std::sin(spec.tolerance_deg * std::numbers::pi / 180);
        std::vector<const Copper*> active;
        for (const auto& c : copper) {
            if (!shapes_connect(c.shape, bend)) continue;
            if (c.track) {
                Vec2 d = c.track->end_um - c.track->start_um;
                if (std::abs(dot(d, axis)) > (limit + 1e-12) * norm(d) * norm(axis)) {
                    if (auto p = common(bend, c.shape, bend)) issue("bend.direction", feature, c, *p);
                    else report.unknown.push_back(c.name + " unresolved bend intersection");
                }
            }
            for (const auto* other : active) {
                if (c.layer == other->layer && c.track && other->track && c.net == other->net) {
                    auto d = c.shape.b - c.shape.a, e = other->shape.b - other->shape.a;
                    if (std::abs(dot(d, e)) <= 1e-12 * norm(d) * norm(e)) {
                        for (Vec2 p : {c.shape.a, c.shape.b})
                            if ((nm(p) == nm(other->shape.a) || nm(p) == nm(other->shape.b)) && inside(p, bend))
                                issue("bend.corner", feature, c, p, other->name);
                    }
                }
                if (!stack || c.layer == other->layer) continue;
                auto x = std::find(stack->begin(), stack->end(), c.layer);
                auto y = std::find(stack->begin(), stack->end(), other->layer);
                if (x == stack->end() || y == stack->end() || std::abs(x - y) != 1) continue;
                if (auto p = common(bend, c.shape, other->shape))
                    issue("bend.stacked", feature, c, *p, other->name);
            }
            active.push_back(&c);
        }
    }

    void check_coverlay() {
        for (std::size_t i = 0; i < spec.coverlay_openings.size(); ++i) {
            const auto& opening = spec.coverlay_openings[i];
            const auto feature = id("coverlay", i);
            const auto region = polygon(opening.polygon_nm);
            std::string layer = opening.side == "front" ? "F.Cu" : "B.Cu";
            bool touches_pad = false;
            for (const auto& c : copper) {
                if (c.layer != layer || !shapes_connect(c.shape, region)) continue;
                if (c.pad) {
                    touches_pad = true;
                    if (!contains(region, c.shape)) {
                        if (auto p = common(region, c.shape, region)) issue("coverlay.alignment", feature, c, *p);
                        else report.unknown.push_back(c.name + " unresolved coverlay intersection");
                    }
                }
                for (std::size_t k = 0; k < bends.size(); ++k)
                    if (auto p = common(bends[k], region, c.shape))
                        issue("coverlay.exposed", feature, c, *p, id("bend", k));
            }
            if (!touches_pad)
                issue("coverlay.alignment", feature, {region, feature, "", layer}, region.pts.front());
        }
    }

    RigidFlexReport run(const KiCadPcb& pcb) {
        layers = pcb.copper_layer_names();
        for (const auto& z : spec.stackup_zones) {
            regions.push_back(polygon(z.polygon_nm));
            auto next = layers.begin();
            for (const auto& layer : z.copper_layers) {
                next = std::find(next, layers.end(), layer);
                if (next == layers.end()) {
                    report.unknown.push_back("unknown or unordered layer " + layer);
                    break;
                }
                ++next;
            }
        }
        for (const auto& bend : spec.bend_zones) bends.push_back(polygon(bend.polygon_nm));
        collect(pcb);
        check_stackup();
        for (std::size_t i = 0; i < bends.size(); ++i) check_bend(i);
        check_coverlay();
        if (!report.findings.empty()) report.status = RigidFlexStatus::Fail;
        else if (report.unknown.empty()) report.status = RigidFlexStatus::Pass;
        return std::move(report);
    }

    explicit Audit(const RigidFlexSpec& input) : spec(input) {}
};

}  // namespace

RigidFlexReport audit_rigid_flex(const KiCadPcb& pcb, std::string_view json) {
    try {
        auto spec = parse_rigid_flex(json);
        return Audit(spec).run(pcb);
    } catch (const std::invalid_argument& e) {
        RigidFlexReport report;
        report.unknown.push_back(e.what());
        return report;
    }
}

RigidFlexReport audit_rigid_flex_file(const KiCadPcb& pcb, std::filesystem::path board) {
    board.replace_extension(".rigid_flex.json");
    std::ifstream stream(board, std::ios::binary);
    if (!stream) {
        RigidFlexReport report;
        report.unknown.push_back("missing or unreadable rigid-flex sidecar");
        return report;
    }
    return audit_rigid_flex(pcb, std::string(std::istreambuf_iterator<char>(stream), {}));
}

namespace {

void append(RegionalCheck& result, RegionalCheck check) {
    std::move(check.pieces.begin(), check.pieces.end(), std::back_inserter(result.pieces));
    std::move(check.violations.begin(), check.violations.end(), std::back_inserter(result.violations));
}

// The DSN Y axis points up. The sidecar uses the KiCad Y axis.
Vec2 native_point(Vec2 p) { return {p.x, -p.y}; }

KiCadSegment native_segment(const std::string& layer, Vec2 a, Vec2 b, double width) {
    KiCadSegment segment;
    segment.layer = layer;
    segment.start_um = native_point(a);
    segment.end_um = native_point(b);
    segment.width_um = width;
    return segment;
}

}  // namespace

bool detail::regional_track_allowed(const RegionalStackMap& map, const std::string& layer,
                                    Vec2 a, Vec2 b, double width) {
    // The terminal probe has no length. Check the full copper on the first step.
    if (a.x == b.x && a.y == b.y) {
        const auto* zone = map.at(native_point(a));
        return zone && zone->foils.contains(layer);
    }
    return map.check(native_segment(layer, a, b, width)).legal();
}

RegionalCheck audit_regional_stack(const KiCadPcb& pcb, const RegionalStackMap& map, double hz) {
    RegionalCheck result;
    for (const auto& segment : pcb.segments) append(result, map.check(segment, hz));
    for (const auto& arc : pcb.arcs) append(result, map.check(arc, hz));
    for (const auto& via : pcb.vias) append(result, map.check(via));
    for (const auto& part : pcb.footprints)
        for (const auto& pad : part.pads)
            if (!pad.copper_layers.empty() || pad.drill_um > 0) append(result, map.check(pad));
    return result;
}

RegionalCheck RegionalStackMap::check(const Board& board, const Pad& pad) const {
    // A DSN pad can have a different outline on each layer.
    const Transform flip_y{{}, 180, true};
    const auto net = pad.net < 0 ? "" : board.nets.at(pad.net).name;
    RegionalCheck result;
    for (const auto& cs : pad.copper) {
        Strings layers;
        if (cs.layer == -1) {
            for (const auto& layer : board.layers) layers.push_back(layer.name);
        } else {
            layers.push_back(board.layers.at(cs.layer).name);
        }
        append(result, land(flip_y.apply(cs.shape), native_point(pad.pos), pad.ref + "." + pad.pin,
                            net, layers, nullptr));
    }
    return result;
}

RegionalCheck audit_regional_stack(const Board& board, const RouteResult& route,
                                   const RegionalStackMap& map, std::optional<double> hz) {
    require(route.nets.size() == board.nets.size(), "Regional audit requires a route for each net.");
    RegionalCheck result;
    std::size_t segments = 0, vias = 0, arcs = 0;
    auto wire = [&](int net, const auto& w) {
        require(w.pts.size() >= 2, "Regional audit requires two track points.");
        for (std::size_t i = 1; i < w.pts.size(); ++i) {
            auto s = native_segment(board.layers.at(w.layer).name, w.pts[i - 1], w.pts[i], w.width);
            if (net >= 0) s.net_name = board.nets.at(net).name;
            s.uuid = id("segment", segments++);
            append(result, map.check(s, hz));
        }
    };
    for (const auto& pad : board.pads)
        if (board.pad_place(pad) == PadPlace::OnBoard) append(result, map.check(board, pad));

    const auto kept = detail::board_as_written(board, route);
    for (const auto& w : kept.fixed_wires) wire(w.net, w);
    for (const auto& v : kept.fixed_vias) {
        auto via = make_kicad_via(board, v.net, v.padstack, v.pos);
        via.uuid = id("via", vias++);
        // A fixed via can override the span of its padstack.
        const auto span = resolve_via_span(board, v);
        require(span.valid(static_cast<int>(board.layers.size())), "Invalid fixed via span.");
        via.via_type = via_kind_name(resolve_via_kind(board, v));
        via.start_layer = board.layers[span.from].name;
        via.end_layer = board.layers[span.to].name;
        via.span_layers.clear();
        const auto copper = effective_via_span(board, v);
        for (int l = copper.from; l <= copper.to; ++l) via.span_layers.push_back(board.layers.at(l).name);
        append(result, map.check(via));
    }
    for (std::size_t i = 0; i < route.nets.size(); ++i) {
        const auto& net = route.nets[i];
        for (const auto& w : net.wires) wire(static_cast<int>(i), w);
        for (const auto& a : net.arcs) {
            KiCadArc arc;
            static_cast<KiCadSegment&>(arc) = native_segment(board.layers.at(a.layer).name, a.start, a.end, a.width);
            arc.mid_um = native_point(a.mid);
            arc.net_name = board.nets[i].name;
            arc.uuid = id("arc", arcs++);
            append(result, map.check(arc, hz));
        }
        for (const auto& v : net.vias) {
            auto via = make_kicad_via(board, static_cast<int>(i), v.padstack, v.pos);
            via.uuid = id("via", vias++);
            append(result, map.check(via));
        }
    }
    return result;
}

void detail::finish_regional_route(const Board& board, RouteResult& route, const RouterOptions& opt) {
    const auto check = audit_regional_stack(board, route, *opt.regional_stacks);
    if (!check.legal()) {
        const auto& first = check.violations.front();
        throw std::invalid_argument(first.code + " on " + first.element + " " + first.net_name);
    }
    require(verify_routes(board, route, opt).empty(), "Regional routing failed the clearance check.");
    for (std::size_t i = 0; i < route.nets.size(); ++i) {
        const auto& net = route.nets[i];
        if (net.complete() && net.connections > 0 && !net.fanout)
            require(copper_connected(board, route, static_cast<int>(i), true, true),
                    "Regional routing left an open connection on " + board.nets[i].name);
    }
    if (std::ranges::find(route.notes, RegionalSidecar::native_loss) == route.notes.end())
        route.notes.emplace_back(RegionalSidecar::native_loss);
}

}  // namespace kr
