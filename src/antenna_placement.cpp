// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/antenna_placement.hpp"

#include "aperture_check.hpp"
#include "rule_json.hpp"

#include <array>
#include <set>

namespace kr {
namespace {
using Nm = std::int64_t;
using Rect = AntennaRect;
using exact::Point;
using Policy = AntennaPolicy;
using Mount = AntennaMount;

// Leave room for translation, margins, reflection and doubled coordinates.
constexpr Nm limit = 2'147'483'647;

void require(bool test, const std::string& reason) {
    if (!test) throw std::invalid_argument("antenna: " + reason);
}

bool coordinate(Nm x) { return -limit <= x && x <= limit; }
bool length(Nm x) { return 0 <= x && x <= limit; }
bool valid(Rect r) {
    return coordinate(r.x0) && coordinate(r.y0) && coordinate(r.x1) && coordinate(r.y1) && r.x0 < r.x1 &&
           r.y0 < r.y1;
}

Rect grow(Rect r, Nm d) { return {r.x0 - d, r.y0 - d, r.x1 + d, r.y1 + d}; }
Rect twice(Rect r) { return {2 * r.x0, 2 * r.y0, 2 * r.x1, 2 * r.y1}; }

std::array<Point, 4> corners(Rect r) { return {{{r.x0, r.y0}, {r.x1, r.y0}, {r.x1, r.y1}, {r.x0, r.y1}}}; }

Point world(AntennaSite site, Point p) {
    if (site.back) p.x = -p.x;
    for (int i = 0; i < site.turns; ++i) p = {p.y, -p.x};
    return {p.x + site.origin.x, p.y + site.origin.y};
}

Rect bounds(Point a, Point b) {
    return {std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x), std::max(a.y, b.y)};
}

Rect placed(AntennaSite site, Rect r) { return bounds(world(site, {r.x0, r.y0}), world(site, {r.x1, r.y1})); }

Rect local_board(AntennaSite site, Rect r) {
    auto local = [&](Point p) {
        p.x -= site.origin.x;
        p.y -= site.origin.y;
        for (int i = 0; i < site.turns; ++i) p = {-p.y, p.x};
        if (site.back) p.x = -p.x;
        return p;
    };
    return bounds(local({r.x0, r.y0}), local({r.x1, r.y1}));
}

Nm units(double um, int scale) {
    const double n = um * scale;
    require(std::isfinite(n) && std::abs(n) <= 2.0 * limit, "invalid board coordinate");
    return std::llround(n);
}

// Half-nm predicates retain both edges of odd-width tracks. Strict overlap
// allows copper tangent to the rule boundary. Search integral insets only.
Point point(Vec2 p) { return {units(p.x, 2000), units(p.y, 2000)}; }

template <class Violates> Nm depth(Rect r, Violates violates) {
    if (!violates(twice(r))) return 0;
    Nm lo = 0, hi = (std::min(r.x1 - r.x0, r.y1 - r.y0) + 1) / 2;
    while (hi - lo > 1) {
        const Nm mid = (lo + hi) / 2;
        if (violates(twice(grow(r, -mid))))
            lo = mid;
        else
            hi = mid;
    }
    return hi;
}

// Separating axes of a segment and an open rectangle are X, Y and the
// segment normal. Handles a segment passing exactly through two corners.
bool enters(Rect r, Point a, Point b) {
    const auto box = bounds(a, b);
    if (box.x1 <= r.x0 || box.y1 <= r.y0 || box.x0 >= r.x1 || box.y0 >= r.y1) return false;
    if (a == b) return true;
    bool left = false, right = false;
    for (auto p : corners(r)) {
        const int side = exact::orientation(a, b, p);
        left |= side > 0;
        right |= side < 0;
    }
    return left && right;
}

bool capsule(Rect r, Point a, Point b, Nm radius) {
    if (enters(r, a, b)) return true;
    const auto pts = corners(r);
    Point prev = pts.back();
    for (auto p : pts) {
        if (exact::contact(a, b, p, radius) == exact::Contact::Inside ||
            exact::contact(prev, p, a, radius) == exact::Contact::Inside ||
            exact::contact(prev, p, b, radius) == exact::Contact::Inside)
            return true;
        prev = p;
    }
    return false;
}

struct Ring {
    // KiCad joins a hole to the outer contour by traversing the same
    // segment twice. Those bridges are not boundaries of the copper.
    std::set<std::pair<Point, Point>> edges;
    explicit Ring(const std::vector<Vec2>& vertices) {
        require(vertices.size() >= 3, "missing polygon");
        auto a = point(vertices.back());
        for (auto v : vertices) {
            auto b = point(v);
            if (a != b) {
                const auto [it, added] = edges.emplace(std::min(a, b), std::max(a, b));
                if (!added) edges.erase(it);
            }
            a = b;
        }
        require(edges.size() >= 3, "degenerate polygon");
    }

    bool inside(Point p) const {
        bool in = false;
        for (const auto& [a, b] : edges) {
            if ((a.y > p.y) != (b.y > p.y) && (exact::orientation(a, b, p) > 0) == (b.y > a.y)) in = !in;
        }
        return in;
    }

    // If no boundary enters, the whole open rectangle is on the same
    // side as its centre. Otherwise it contains both copper and a gap.
    bool violates(Rect r, bool need_ground) const {
        for (const auto& [a, b] : edges)
            if (enters(r, a, b)) return true;
        return inside({(r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2}) != need_ground;
    }
};

std::string mm(Nm n) {
    const auto a = std::abs(n);
    return (n < 0 ? "-" : "") + std::to_string(a / 1000000) + "." +
           std::to_string(1000000 + a % 1000000).substr(1);
}

std::string keepout(Rect r, const std::string& layer, const std::string& name,
                    const std::set<std::string>& exceptions) {
    require(valid(r), "rule area outside KiCad range");
    std::string s = "(zone (net \"\") (layer " + quote_kicad_string(layer) + ") (uuid " +
                    quote_kicad_string(deterministic_zone_uuid(name, layer, 0)) + ") (name " +
                    quote_kicad_string(name) + ") (hatch edge 0.5) (keepout";
    // KiCad has no UUID-specific exception in a rule area. Leave only the
    // affected category to the exact checker, and always block pours.
    for (const std::string kind : {"tracks", "vias", "pads"})
        s += " (" + kind + (exceptions.contains(kind) ? " allowed)" : " not_allowed)");
    s += " (copperpour not_allowed) (footprints allowed)) (polygon (pts";
    for (auto p : corners(r)) s += " (xy " + mm(p.x) + " " + mm(p.y) + ")";
    return s + ")))\n";
}

void validate(const AntennaConstraint& c) {
    require(!c.reference.empty() && c.part && c.policy && c.mount && valid(c.element),
            "missing part, policy, mounting or element dimensions");
    require(*c.policy >= Policy::AllLayerCopperVoid && *c.policy <= Policy::SlotGroundAperture &&
                *c.part >= AntennaPart::Printed && *c.part <= AntennaPart::CoaxLaunch &&
                *c.mount >= Mount::Anywhere && *c.mount <= Mount::Corner,
            "unknown antenna rule");
    require(c.turns_mask > 0 && c.turns_mask <= 15, "invalid rotation mask");
    require(length(c.height) && length(c.side_gap) && length(c.vertical_gap), "missing volume clearance");
    if (c.mount != Mount::Anywhere)
        require(length(c.max_overhang) && length(c.max_setback) &&
                    (c.mount == Mount::Edge || length(c.lateral_tolerance)),
                "missing edge limits");
    const bool patch = c.policy == Policy::PatchSolidGroundRequired;
    const bool slot = c.policy == Policy::SlotGroundAperture;
    if (patch || slot || c.counterpoise) require(!c.reference_layer.empty(), "missing reference layer");
    if (patch || slot) require(length(c.margin) && (!slot || c.margin > 0), "missing ground margin");
    if (c.counterpoise) require(valid(*c.counterpoise), "invalid counterpoise dimensions");
    bool ground = patch || slot || c.counterpoise.has_value();
    for (const auto& a : c.areas) {
        require(!a.layer.empty() && valid(a.area), "invalid layer area");
        ground |= a.ground;
    }
    if (ground)
        require(!c.ground_net.empty() && c.return_point && coordinate(c.return_point->x) &&
                    coordinate(c.return_point->y),
                "missing ground net or return point");
    for (const auto& a : c.contacts)
        require(!a.net.empty() && !a.layer.empty() && !a.uuid.empty(), "unnamed exception");
    if (c.spring) {
        const auto& s = *c.spring;
        require(!s.contact.empty() && !s.required_finish.empty() && !s.actual_finish.empty() &&
                    length(s.free_height) && s.free_height > 0 && length(s.installed_height) &&
                    length(s.tolerance) && length(s.min_compression) && s.max_compression <= s.free_height &&
                    s.min_compression <= s.max_compression,
                "invalid spring data");
    }
}
}  // namespace

AntennaConstraint parse_antenna_constraint(std::string_view json) {
    using namespace rule_json;
    const auto root =
        parse(json, {"schema_version",    "reference",  "part",         "policy",       "mount",
                     "element",           "turns_mask", "allow_back",   "max_overhang", "max_setback",
                     "lateral_tolerance", "height",     "side_gap",     "vertical_gap", "reference_layer",
                     "ground_net",        "margin",     "return_point", "counterpoise", "areas",
                     "contacts",          "spring"});
    auto integer = [](const Value& v) -> Nm {
        require(v.is_int && coordinate(v.int_val), "expected integer nm or mask");
        return v.int_val;
    };
    auto number = [&](const Value& v, const char* key) { return integer(get(v, key, Kind::Number)); };
    auto rect = [&](const Value& obj, const char* key) -> Rect {
        const auto& a = get(obj, key, Kind::Array).arr_val;
        require(a.size() == 4, "expected [x0,y0,x1,y1]");
        return {integer(a[0]), integer(a[1]), integer(a[2]), integer(a[3])};
    };
    auto choice = [&](const char* key, std::initializer_list<std::string_view> values) {
        const auto it = std::find(values.begin(), values.end(), text(root, key));
        require(it != values.end(), std::string("unknown ") + key);
        return it - values.begin();
    };
    AntennaConstraint c;
    c.reference = text(root, "reference");
    c.part = static_cast<AntennaPart>(
        choice("part", {"Printed", "Ceramic", "StampedPifa", "Fpc", "Lds", "CoaxLaunch"}));
    c.policy = static_cast<Policy>(choice("policy", {"AllLayerCopperVoid", "SingleLayerClearance",
                                                     "PatchSolidGroundRequired", "SlotGroundAperture"}));
    c.mount = static_cast<Mount>(choice("mount", {"Anywhere", "Edge", "CentreEdge", "Corner"}));
    c.element = rect(root, "element");
    c.turns_mask = static_cast<int>(number(root, "turns_mask"));
    c.allow_back = get(root, "allow_back", Kind::Bool).bool_val;
    c.height = number(root, "height");
    c.side_gap = number(root, "side_gap");
    c.vertical_gap = number(root, "vertical_gap");
    auto has = [&](const char* key) { return root.obj_val.contains(key); };
    if (has("max_overhang")) c.max_overhang = number(root, "max_overhang");
    if (has("max_setback")) c.max_setback = number(root, "max_setback");
    if (has("lateral_tolerance")) c.lateral_tolerance = number(root, "lateral_tolerance");
    if (has("margin")) c.margin = number(root, "margin");
    if (has("reference_layer")) c.reference_layer = text(root, "reference_layer");
    if (has("ground_net")) c.ground_net = text(root, "ground_net");
    if (has("counterpoise")) c.counterpoise = rect(root, "counterpoise");
    if (has("return_point")) {
        const auto& a = get(root, "return_point", Kind::Array).arr_val;
        require(a.size() == 2, "expected [x,y]");
        c.return_point = Point{integer(a[0]), integer(a[1])};
    }
    if (has("areas"))
        for (const auto& a : get(root, "areas", Kind::Array).arr_val) {
            fields(a, {"layer", "area", "ground"});
            c.areas.push_back({text(a, "layer"), rect(a, "area"), get(a, "ground", Kind::Bool).bool_val});
        }
    if (has("contacts"))
        for (const auto& a : get(root, "contacts", Kind::Array).arr_val) {
            fields(a, {"uuid", "net", "layer"});
            c.contacts.push_back({text(a, "uuid"), text(a, "net"), text(a, "layer")});
        }
    if (has("spring")) {
        const auto& s = get(root, "spring", Kind::Object);
        fields(s, {"contact", "required_finish", "actual_finish", "free_height", "installed_height", "tolerance",
                   "min_compression", "max_compression"});
        c.spring =
            AntennaSpring{text(s, "contact"),           text(s, "required_finish"),    text(s, "actual_finish"),
                          number(s, "free_height"),     number(s, "installed_height"), number(s, "tolerance"),
                          number(s, "min_compression"), number(s, "max_compression")};
    }
    validate(c);
    return c;
}

namespace {
// Some older board revisions omit UUIDs. Use the source record number
// instead of collapsing independent findings under an empty object name.
std::string object_id(const auto& item, const std::string& fallback) {
    return item.uuid.empty() ? fallback + "#" + std::to_string(item.top_level_index) : item.uuid;
}

struct Audit {
    const AntennaConstraint& c;
    const KiCadPcb& pcb;
    AntennaSite site;
    std::vector<std::string> layers;
    AntennaPlacementReport report;

    std::string layer(const std::string& name) const {
        const auto it = std::find(layers.begin(), layers.end(), name);
        require(it != layers.end(), "unknown copper layer " + name);
        return site.back ? *(layers.rbegin() + (it - layers.begin())) : name;
    }

    void fail(std::string rule, std::string object, std::string face = {}, std::optional<Nm> d = {}) {
        if (!d || *d > 0) report.violations.push_back({rule, object, face, d});
    }

    void placement(const AntennaScene& scene) {
        if (!(c.turns_mask & (1 << site.turns))) fail("rotation", c.reference);
        if (site.back && !c.allow_back) fail("mirror", c.reference);
        const auto b = local_board(site, scene.board);
        const auto e = c.element;
        const Nm setback = e.y0 - b.y0;
        const Nm left = e.x0 - b.x0, right = b.x1 - e.x1;
        fail("outside", c.reference, {}, std::max({-left, -right, e.y1 - b.y1, b.y0 - e.y1 + 1}));
        if (c.mount == Mount::Anywhere)
            fail("outside", c.reference, {}, -setback);
        else {
            fail("overhang", c.reference, {}, -setback - c.max_overhang);
            fail("setback", c.reference, {}, setback - c.max_setback);
            if (c.mount == Mount::Corner)
                fail("corner", c.reference, {}, std::min(left, right) - c.lateral_tolerance);
            if (c.mount == Mount::CentreEdge)
                fail("centre", c.reference, {}, (std::abs(left - right) + 1) / 2 - c.lateral_tolerance);
        }

        const Rect keep = grow(placed(site, e), c.side_gap);
        const Nm bottom = (site.back ? -scene.thickness - c.height : 0) - c.vertical_gap;
        const Nm top = (site.back ? -scene.thickness : c.height) + c.vertical_gap;
        for (const auto& o : scene.obstacles) {
            require(!o.object.empty() && valid(o.xy) && coordinate(o.bottom) && coordinate(o.top) &&
                        o.bottom < o.top,
                    "invalid obstacle");
            const Nm side = std::min({keep.x1 - o.xy.x0, o.xy.x1 - keep.x0, keep.y1 - o.xy.y0, o.xy.y1 - keep.y0});
            const Nm z = std::min(top - o.bottom, o.top - bottom);
            if (side > 0 && z > 0) fail(z <= side ? "height" : "side", o.object, {}, std::min(side, z));
        }
        if (c.spring) {
            const auto& s = *c.spring;
            const Nm compression = s.free_height - s.installed_height;
            fail("under_compression", s.contact, {}, s.min_compression - compression + s.tolerance);
            fail("over_compression", s.contact, {}, compression + s.tolerance - s.max_compression);
            if (s.actual_finish != s.required_finish) fail("finish", s.contact);
        }
    }

    void ground(Rect area, const std::string& face, bool counter = false) {
        const Rect r = placed(site, area);
        const Point p = world(site, *c.return_point);
        bool found = false;
        std::vector<std::string> disconnected;
        Nm best = limit * 2;
        std::string id = c.ground_net;
        Nm width = 0, len = 0;
        for (const auto& z : pcb.zones) {
            if (z.is_keepout || z.net_name != c.ground_net) continue;
            for (const auto& f : z.filled_polygons) {
                if (f.layer != face) continue;
                const Ring ring(f.pts_um);
                const auto name = object_id(z, z.name.empty() ? "zone" : z.name);
                if (f.is_island || !ring.inside({2 * p.x, 2 * p.y})) {
                    if (ring.violates(twice(r), false)) disconnected.push_back(name);
                    continue;
                }
                const Nm gap = depth(r, [&](Rect box) { return ring.violates(box, true); });
                if (!gap) return;
                if (gap > best || (gap == best && name >= id)) continue;
                found = true;
                best = gap;
                id = name;
                if (counter) {
                    Rect ext{2 * limit, 2 * limit, -2 * limit, -2 * limit};
                    for (const auto& [a, b] : ring.edges)
                        for (auto v : {a, b}) {
                            ext.x0 = std::min(ext.x0, v.x);
                            ext.y0 = std::min(ext.y0, v.y);
                            ext.x1 = std::max(ext.x1, v.x);
                            ext.y1 = std::max(ext.y1, v.y);
                        }
                    const auto box = twice(r);
                    width = std::max<Nm>(0, std::min(box.x1, ext.x1) - std::max(box.x0, ext.x0)) / 2;
                    len = std::max<Nm>(0, std::min(box.y1, ext.y1) - std::max(box.y0, ext.y0)) / 2;
                    if (site.turns % 2) std::swap(width, len);
                }
            }
        }
        for (const auto& name : disconnected) fail("disconnected", name, face);
        if (!found)
            fail("missing_return", c.ground_net, face);
        else
            fail("ground_gap", id, face, best);
        if (counter) {
            fail("counterpoise_width", id, face, area.x1 - area.x0 - width);
            fail("counterpoise_length", id, face, area.y1 - area.y0 - len);
        }
    }

    void slot_rim(const std::string& face) {
        // A void in an absent plane is not a slot. Require an unbroken
        // rectangular frame on the same return, including all four corners.
        const auto e = c.element;
        const auto outer = grow(e, c.margin);
        ground({outer.x0, outer.y0, outer.x1, e.y0}, face);
        ground({outer.x0, e.y1, outer.x1, outer.y1}, face);
        ground({outer.x0, e.y0, e.x0, e.y1}, face);
        ground({e.x1, e.y0, outer.x1, e.y1}, face);
    }

    void exclude(Rect r, const std::string& face, std::size_t index) {
        std::set<std::string> exceptions;
        auto allowed = [&](const std::string& kind, const std::string& uuid, const std::string& net) {
            for (const auto& a : c.contacts) {
                if (uuid == a.uuid && net == a.net && face == layer(a.layer)) {
                    exceptions.insert(kind);
                    return true;
                }
            }
            return false;
        };
        for (const auto& t : pcb.segments) {
            if (t.layer != face || allowed("tracks", t.uuid, t.net_name)) continue;
            const auto a = point(t.start_um), b = point(t.end_um);
            const Nm radius = units(t.width_um, 1000);
            require(radius > 0, "missing track width");
            fail("track", object_id(t, "track"), face,
                 depth(r, [&](Rect box) { return capsule(box, a, b, radius); }));
        }
        for (const auto& arc : pcb.arcs) {
            if (arc.layer != face || allowed("tracks", arc.uuid, arc.net_name)) continue;
            // Chords only establish separation. Never claim a measured
            // depth from a polygonal approximation of a curved trace.
            for (const auto& t : arc.chords(true)) {
                if (capsule(twice(r), point(t.start_um), point(t.end_um), units(t.width_um, 1000) + 2)) {
                    fail("unassessed_arc", object_id(arc, "arc"), face);
                    break;
                }
            }
        }
        for (const auto& v : pcb.vias) {
            require(!v.span_layers.empty(), "unknown via span");
            if (!v.spans_layer(face) || allowed("vias", v.uuid, v.net_name)) continue;
            const auto p = point(v.position_um);
            const Nm radius = units(v.size_um, 1000);
            require(radius > 0, "missing via diameter");
            fail("via", object_id(v, "via"), face, depth(r, [&](Rect box) { return capsule(box, p, p, radius); }));
        }
        for (const auto& fp : pcb.footprints)
            for (const auto& pad : fp.pads) {
                if (!pad.on_layer(face) || allowed("pads", pad.uuid, pad.net_name)) continue;
                const auto id = fp.reference + "." + pad.pad_number;
                std::vector<Shape> shapes;
                if (pad.pad_shape == "roundrect" && pad.roundrect_rratio) {
                    const auto size = pad.size_um;
                    const auto centre = pad.position_um + rotate(pad.drill_offset_um, -pad.rotation_deg);
                    append_rounded_rect_shapes(centre, size, std::min(size.x, size.y) * *pad.roundrect_rratio,
                                               pad.rotation_deg, shapes);
                } else if (pad.pad_shape == "rect" || pad.pad_shape == "circle" || pad.pad_shape == "oval") {
                    shapes.push_back(pad.copper_shape_world());
                } else {
                    fail("unassessed_pad", id, face);
                    continue;
                }
                Nm penetration = 0;
                for (const auto& shape : shapes) {
                    if (shape.kind == Shape::Kind::Polygon) {
                        const Ring ring(shape.pts);
                        penetration =
                            std::max(penetration, depth(r, [&](Rect box) { return ring.violates(box, false); }));
                    } else {
                        const auto a = point(shape.a), b = shape.kind == Shape::Kind::Circle ? a : point(shape.b);
                        const Nm radius = units(shape.r, 2000);
                        penetration =
                            std::max(penetration, depth(r, [&](Rect box) { return capsule(box, a, b, radius); }));
                    }
                }
                fail("pad", id, face, penetration);
            }
        for (const auto& z : pcb.zones) {
            if (z.is_keepout) continue;
            const auto id = object_id(z, z.name.empty() ? "zone" : z.name);
            bool filled = false;
            for (const auto& f : z.filled_polygons) {
                if (f.layer != face) continue;
                filled = true;
                const Ring ring(f.pts_um);
                fail("zone", id, face, depth(r, [&](Rect box) { return ring.violates(box, false); }));
            }
            if (!filled && std::find(z.layers.begin(), z.layers.end(), face) != z.layers.end())
                fail("unfilled", id, face);
        }
        report.rule_areas += keepout(r, face, "antenna:" + c.reference + ":" + std::to_string(index), exceptions);
    }
};
}  // namespace

AntennaPlacementChecker::AntennaPlacementChecker(AntennaConstraint c) : rule_(std::move(c)) { validate(rule_); }

AntennaPlacementReport AntennaPlacementChecker::check(const KiCadPcb& pcb, const AntennaScene& scene,
                                                      AntennaSite site) const {
    require(valid(scene.board) && length(scene.thickness) && scene.thickness > 0, "invalid board");
    require(coordinate(site.origin.x) && coordinate(site.origin.y) && site.turns >= 0 && site.turns < 4,
            "invalid site");
    Audit a{rule_, pcb, site, pcb.copper_layer_names(), {rule_.reference, {}, {}}};
    require(!a.layers.empty(), "missing copper stack");
    for (const auto& contact : rule_.contacts) a.layer(contact.layer);
    a.placement(scene);
    const auto r = placed(site, rule_.element);
    std::size_t index = 0;
    switch (*rule_.policy) {
    case Policy::AllLayerCopperVoid:
        for (const auto& face : a.layers) a.exclude(r, face, index++);
        break;
    case Policy::SingleLayerClearance:
        a.exclude(r, a.layer("F.Cu"), index++);
        break;
    case Policy::PatchSolidGroundRequired:
        a.ground(grow(rule_.element, rule_.margin), a.layer(rule_.reference_layer));
        break;
    case Policy::SlotGroundAperture:
        a.exclude(r, a.layer(rule_.reference_layer), index++);
        a.slot_rim(a.layer(rule_.reference_layer));
        break;
    }
    if (rule_.counterpoise) a.ground(*rule_.counterpoise, a.layer(rule_.reference_layer), true);
    for (const auto& tile : rule_.areas) {
        auto face = a.layer(tile.layer);
        if (tile.ground)
            a.ground(tile.area, face);
        else
            a.exclude(placed(site, tile.area), face, index++);
    }
    auto& v = a.report.violations;
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
    return a.report;
}

std::vector<AntennaSite> AntennaPlacementChecker::legal_sites(const KiCadPcb& pcb, const AntennaScene& scene,
                                                              const std::vector<Point>& origins) const {
    std::set<AntennaSite> result;
    for (auto p : origins)
        for (int t = 0; t < 4; ++t)
            for (bool back : {false, true}) {
                const AntennaSite site{p, t, back};
                if (check(pcb, scene, site).passed()) result.insert(site);
            }
    return {result.begin(), result.end()};
}

std::string AntennaPlacementReport::json() const {
    using detail::plot_json_string;
    std::string out =
        "{\"schema_version\":1,\"scope\":\"geometry_only\",\"reference\":" + plot_json_string(reference) +
        ",\"violations\":[";
    for (const auto& v : violations) {
        if (out.back() != '[') out += ',';
        out += "{\"rule\":" + plot_json_string(v.rule) + ",\"object\":" + plot_json_string(v.object) +
               ",\"layer\":" + plot_json_string(v.layer) +
               ",\"deficit_nm\":" + (v.deficit_nm ? std::to_string(*v.deficit_nm) : "null") + "}";
    }
    return out + "]}";
}

std::string AntennaPlacementChecker::reserve(ZoneRefillInput input, const AntennaScene& scene, AntennaSite site,
                                             const ZoneRefillRunner& runner) const {
    const auto pcb = read_kicad_pcb(input.board);
    const auto before = check_saved_board(input, runner);
    const auto audit = check(pcb, scene, site);
    for (const auto& z : pcb.zones)
        require(!z.name.starts_with("antenna:" + rule_.reference + ":"), "duplicate reservation");
    input.board.insert(pcb.root.byte_end - 1, audit.rule_areas);
    if (std::any_of(pcb.zones.begin(), pcb.zones.end(), [](const auto& z) { return !z.is_keepout; })) {
        ZoneRefillPreview preview(input);
        for (int pass = 0; pass < 2; ++pass) {
            const auto result = preview.begin().run(runner);
            require(preview.apply(result), result.reason());
            if (pass == 1) require(result.changed_zones().empty(), "unstable refill");
        }
        input.board = preview.saved_bytes();
    }
    const auto after = check(read_kicad_pcb(input.board), scene, site);
    require(after.passed(), after.json());
    const auto drc = check_saved_board(input, runner);
    require(std::includes(before.opens.begin(), before.opens.end(), drc.opens.begin(), drc.opens.end()) &&
                std::includes(before.violations.begin(), before.violations.end(), drc.violations.begin(),
                              drc.violations.end()),
            "new DRC violations or opens");
    return input.board;
}

}  // namespace kr
