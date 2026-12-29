// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/parametric_enclosure.hpp"

#include "kr/placement_io.hpp"
#include "aperture_check.hpp"
#include "board_shapes.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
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
using Point = EnclosurePoint;
using Loop = std::vector<Vec2>;
using Options = EnclosureOptions;
constexpr double eps = 1e-8;
constexpr std::array materials{"ABS", "PC", "PETG", "PA12", "Al6061"};
constexpr std::array densities{1.04, 1.20, 1.27, 1.01, 2.70}; // g/cm³
constexpr std::array ports{"USB-C", "RJ45", "SMA", "RP-SMA", "HDMI", "TerminalBlock", "LightPipe", "Vent"};

void require(bool ok, const std::string& message) {
    if (!ok) throw std::invalid_argument(message);
}

bool positive(double x) {
    return x > eps && std::isfinite(x);
}
Vec2 unit(Vec2 v) {
    require(positive(norm(v)), "Collapsed outline edge");
    return v * (1 / norm(v));
}
Vec2 right(Vec2 v) {
    return {v.y, -v.x};
}
Point xyz(Vec2 p, double z) {
    return {p.x, p.y, z};
}
Point diff(Point a, Point b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
Point normal(const EnclosureTriangle& f) {
    auto a = diff(f[1], f[0]), b = diff(f[2], f[0]);
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
double length(Point p) {
    return std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
}

void simple(const Loop& p) {
    const auto n = p.size();
    require(n >= 3, "Incomplete outline");
    for (size_t i = 0; i < n; ++i) {
        Vec2 a = p[i], b = p[(i + 1) % n];
        require(positive(norm(a - b)), "Zero outline edge");
        for (size_t j = i + 2; j < n; ++j)
            if ((j + 1) % n != i)
                require(!segments_intersect(a, b, p[j], p[(j + 1) % n]), "Self-intersecting outline or offset");
    }
}

double area2(const Loop& p) {
    double a = 0;
    for (size_t i = 1; i + 1 < p.size(); ++i) a += cross(p[i] - p[0], p[i + 1] - p[0]);
    return a;
}

Loop perimeter(const KiCadPcb& board) {
    auto rings = detail::density_contours(board);
    require(!rings.empty(), "Open, absent or unsupported Edge.Cuts");
    for (auto& ring : rings) {
        for (auto& p : ring) p = p * .001;
        simple(ring);
        if (area2(ring) < 0) std::reverse(ring.begin(), ring.end());
    }
    auto outer = std::max_element(rings.begin(), rings.end(),
                                  [](const auto& a, const auto& b) { return area2(a) < area2(b); });
    for (const auto& ring : rings) {
        if (&ring == &*outer) continue;
        for (auto p : ring) require(point_in_polygon(p, *outer), "Multiple board outlines");
    }
    for (size_t k = 0; k < rings.size(); ++k) {
        const auto& ring = rings[k];
        for (size_t l = 0; l < k; ++l) {
            const auto& other = rings[l];
            for (size_t i = 0; i < ring.size(); ++i)
                for (size_t j = 0; j < other.size(); ++j)
                    require(!segments_intersect(ring[i], ring[(i + 1) % ring.size()], other[j],
                                                other[(j + 1) % other.size()]),
                            "Crossing board outlines");
        }
    }
    Loop p;
    for (size_t i = 0; i < outer->size(); ++i) {
        auto a = (*outer)[i];
        auto u = unit(a - (*outer)[(i + outer->size() - 1) % outer->size()]);
        auto v = unit((*outer)[(i + 1) % outer->size()] - a);
        require(dot(u, v) > -1 + eps, "Reversing board edge");
        if (std::abs(cross(u, v)) > 1e-12) p.push_back(a);
    }
    require(area2(p) > eps, "Empty outline");
    return p;
}

// A station runs from inner to outer wall. Parallel offsets meet on the
// bisector. Convex fillets instead sweep the two edge normals about the vertex.
struct Station {
    Vec2 origin, direction;
    Vec2 at(double offset) const { return origin + direction * offset; }
};
using Stations = std::vector<Station>;

Loop ring_at(const Stations& s, double offset) {
    Loop p;
    for (const auto& v : s) p.push_back(v.at(offset));
    return p;
}

Stations offsets(const Loop& p, const Options& o) {
    Stations s;
    for (size_t i = 0; i < p.size(); ++i) {
        Vec2 a = p[i], u = right(unit(a - p[(i + p.size() - 1) % p.size()])),
             v = right(unit(p[(i + 1) % p.size()] - a));
        double angle = std::atan2(cross(u, v), dot(u, v));
        if (o.fillet && angle > 0.05) {
            int n = arc_chord_count(o.pcb_clearance_mm + o.wall_thickness_mm, angle, .001, 2);
            s.push_back({a, u});
            for (int k = 1; k < n; ++k) s.push_back({a, rotate(u, angle * k * 180 / (n * std::numbers::pi))});
            s.push_back({a, v});
        } else
            s.push_back({a, (u + v) * (1 / (1 + dot(u, v)))});
    }
    const auto outer = ring_at(s, o.pcb_clearance_mm + o.wall_thickness_mm);
    simple(outer);
    simple(ring_at(s, o.pcb_clearance_mm));
    for (size_t i = 0; i < s.size(); ++i) {
        auto j = (i + 1) % s.size();
        Vec2 d = s[j].origin - s[i].origin;
        require(norm(d) < eps || dot(outer[j] - outer[i], d) > eps * norm(d), "Wall offset closes a notch");
    }
    return s;
}

void quad(EnclosureMesh& m, Point a, Point b, Point c, Point d, bool reverse = false) {
    if (reverse) std::swap(b, d);
    m.push_back({a, b, c});
    m.push_back({c, d, a});
}

// Splice each clockwise boss ring into the counterclockwise floor with
// a doubled visible bridge. Work from the right, so remaining holes cannot
// obstruct a bridge to the right of the current ring's rightmost vertex.
Loop bridge(Loop p, std::vector<Loop> holes) {
    std::stable_sort(holes.begin(), holes.end(), [](auto& a, auto& b) { return a.front().x > b.front().x; });
    for (const auto& h : holes) {
        auto a = h.front();
        size_t best = p.size();
        double distance = std::numeric_limits<double>::infinity();
        for (size_t i = 0; i < p.size(); ++i) {
            auto b = p[i];
            if (b.x < a.x || norm(b - a) >= distance) continue;
            auto before = p[(i + p.size() - 1) % p.size()] - b, after = p[(i + 1) % p.size()] - b;
            bool left = cross(after, a - b) > eps, right_side = cross(a - b, before) > eps;
            if (cross(after, before) >= 0 ? !(left && right_side) : !(left || right_side)) continue;
            bool clear = true;
            for (size_t j = 0; j < p.size(); ++j) {
                auto c = p[j], d = p[(j + 1) % p.size()];
                if (norm(c - b) > eps && norm(d - b) > eps && segments_intersect(a, b, c, d)) clear = false;
            }
            if (clear) {
                best = i;
                distance = norm(b - a);
            }
        }
        require(best < p.size(), "Cannot connect boss to floor");
        Loop path = h;
        path.push_back(a);
        path.push_back(p[best]);
        p.insert(p.begin() + best + 1, path.begin(), path.end());
    }
    return p;
}

// Keep collinear rim vertices: removing one would leave a T junction where
// the floor meets a subdivided wall or cutout.
void cap(EnclosureMesh& m, Loop p, double z, bool up) {
    size_t cursor = 0, misses = 0;
    while (p.size() >= 3) {
        size_t i = cursor % p.size();
        auto a = p[(i + p.size() - 1) % p.size()], b = p[i], c = p[(i + 1) % p.size()];
        bool ear = cross(b - a, c - b) > 1e-12;
        if (ear)
            for (auto v : p) {
                if (norm(v - a) < eps || norm(v - b) < eps || norm(v - c) < eps) continue;
                if (cross(b - a, v - a) >= -1e-12 && cross(c - b, v - b) >= -1e-12 &&
                    cross(a - c, v - c) >= -1e-12) {
                    ear = false;
                    break;
                }
            }
        if (!ear) {
            require(++misses < p.size(), "Cannot triangulate cap");
            cursor = i + 1;
            continue;
        }
        if (!up) std::swap(a, c);
        m.push_back({xyz(a, z), xyz(b, z), xyz(c, z)});
        p.erase(p.begin() + i);
        cursor = i;
        misses = 0;
    }
}

void floor_with_bosses(ParametricEnclosure& result, const Loop& inner, double floor) {
    auto& m = result.base.mesh;
    std::vector<Loop> holes;
    for (const auto& b : result.bosses) {
        Loop outer, pilot;
        constexpr int steps = 64;
        for (int k = 0; k < steps; ++k) {
            auto radial = rotate({1, 0}, 360.0 * k / steps);
            outer.push_back(b.centre_mm + radial * (b.od_mm / 2));
            pilot.push_back(b.centre_mm + radial * (b.pilot_mm / 2));
        }
        double top = result.pcb_bottom_mm;
        for (int i = 0; i < steps; ++i) {
            int j = (i + 1) % steps;
            quad(m, xyz(outer[i], floor), xyz(outer[j], floor), xyz(outer[j], top), xyz(outer[i], top));
            quad(m, xyz(pilot[i], floor), xyz(pilot[j], floor), xyz(pilot[j], top), xyz(pilot[i], top), true);
            quad(m, xyz(outer[i], top), xyz(outer[j], top), xyz(pilot[j], top), xyz(pilot[i], top));
        }
        cap(m, pilot, floor, true);
        std::reverse(outer.begin() + 1, outer.end());
        holes.push_back(std::move(outer));
    }
    cap(m, bridge(inner, std::move(holes)), floor, true);
}

struct Body {
    std::string reference;
    Loop corners;
    double low, high;
    double wall_overlap = 0;
};

template <typename... Args> void dimensions(const std::string& value, const std::string& ref, Args&... args) {
    std::istringstream in(value);
    in.imbue(std::locale::classic());
    require(bool((in >> ... >> args)) && (in >> std::ws).eof(),
            "Missing or invalid enclosure dimensions for " + ref);
}

bool mount(ParametricEnclosure& result, const KiCadFootprint& fp, const PlacementPart& part, const Options& o,
           const Loop& inner) {
    const bool marked = part.fields.contains("EnclosureMount") && part.fields.at("EnclosureMount") == "yes";
    // A mounting footprint may have several small stitching drills around
    // the screw. They do not receive inserts. Keep annotated ports as parts.
    if (!marked && (part.fields.contains("EnclosurePort") || o.ports.contains(fp.reference) ||
                    part.fields.contains("EnclosureBody") || o.bodies.contains(fp.reference) ||
                    part.fields.contains("Height")))
        return false;
    size_t before = result.bosses.size();
    for (size_t i = 0; i < fp.pads.size(); ++i) {
        const auto& pad = fp.pads[i];
        if (marked ? pad.drill_um < 2000 : !is_mounting_hole_placement_pad(part, part.pads.at(i))) continue;
        double d = pad.drill_um * .001;
        require(!pad.drill_is_oval && d >= 2 && d <= 5, "Unsupported mounting drill on " + fp.reference);
        size_t size = d < 2.5 ? 0 : d < 3 ? 1 : d < 4 ? 2 : 3;
        constexpr std::array screws{"M2", "M2.5", "M3", "M4"};
        constexpr std::array pilots{3.0, 3.5, 4.1, 5.6};
        double pilot = o.pilot_mm ? o.pilot_mm : pilots[size];
        double od = o.boss_od_mm ? o.boss_od_mm : pilot + 3.2;
        auto centre = pad.position_um * .001;
        require(positive(pilot) && positive(od) && (od - pilot) / 2 >= 1.5,
                "Boss wall below 1.5 mm on " + fp.reference);
        require(point_in_polygon(centre, inner) && dist_point_polyline_closed(centre, inner) > od / 2 + eps,
                "Boss intersects wall on " + fp.reference);
        for (const auto& b : result.bosses)
            require(norm(b.centre_mm - centre) > (od + b.od_mm) / 2 + eps,
                    "Overlapping bosses on " + fp.reference);
        result.bosses.push_back({fp.reference, pad.pad_number, screws[size], centre, d, od, pilot, 0});
    }
    bool found = result.bosses.size() > before;
    require(found || !marked, "Missing mounting drill on " + fp.reference);
    return found;
}

struct Port {
    const KiCadFootprint* fp;
    PortEnvelope envelope;
};

std::vector<Body> populate(ParametricEnclosure& r, const KiCadPcb& board, const Options& o, const Loop& inner,
                           std::vector<Port>& pending) {
    std::set<std::string> refs;
    std::vector<Body> bodies;
    double height = o.standoff_mm;
    auto placement = extract_placement_board(board);
    std::map<size_t, const PlacementPart*> by_index;
    for (const auto& part : placement.parts) by_index.emplace(part.top_level_index, &part);
    for (const auto& fp : board.footprints) {
        const auto& ref = fp.reference;
        // A caller can also supply footprints created in memory without an AST node.
        PlacementPart added;
        auto native = by_index.find(fp.top_level_index);
        if (native == by_index.end()) {
            added.reference = ref;
            added.footprint = fp.library_id;
            for (const auto& pad : fp.pads) {
                auto& p = added.pads.emplace_back();
                p.drill_um = pad.drill_um;
                p.pad_type = pad.pad_type.empty() && pad.drill_um > 0 ? "thru_hole" : pad.pad_type;
                p.net_name = pad.net_name;
            }
        }
        const auto& part = native == by_index.end() ? added : *native->second;
        if (mount(r, fp, part, o, inner)) continue;
        if (fp.dnp) continue;
        require(!ref.empty() && refs.insert(ref).second, "Missing or duplicate reference " + ref);
        bool back = fp.layer == "B.Cu";
        require(back || fp.layer == "F.Cu", "Invalid component side " + ref);
        auto port = part.fields.find("EnclosurePort");
        if (o.ports.contains(ref))
            pending.push_back({&fp, o.ports.at(ref)});
        else if (port != part.fields.end()) {
            PortEnvelope e;
            std::string name;
            dimensions(port->second, ref, name, e.width_mm, e.height_mm, e.centre_above_face_mm, e.plug_depth_mm,
                       e.overhang_mm);
            auto it = std::find(ports.begin(), ports.end(), name);
            require(it != ports.end(), "Unknown connector " + ref);
            e.kind = static_cast<EnclosurePort>(it - ports.begin());
            pending.push_back({&fp, e});
        }
        EnclosureBody body;
        if (o.bodies.contains(ref))
            body = o.bodies.at(ref);
        else if (auto dims = part.fields.find("EnclosureBody"); dims != part.fields.end())
            dimensions(dims->second, ref, body.width_mm, body.depth_mm, body.height_mm);
        else {
            auto box = part.local_body_um;
            auto h = part.fields.find("Height");
            require(!box.empty() && h != part.fields.end(), "Missing body envelope " + ref);
            auto value = h->second;
            if (value.ends_with("mm")) value.resize(value.size() - 2);
            dimensions(value, ref, body.height_mm);
            body.width_mm = (box.x1 - box.x0) * .001;
            body.depth_mm = (box.y1 - box.y0) * .001;
            body.offset_mm = {(box.x1 + box.x0) * .0005, (box.y1 + box.y0) * .0005};
        }
        require(positive(body.width_mm) && positive(body.depth_mm) && positive(body.height_mm) &&
                    std::isfinite(norm(body.offset_mm)) && std::isfinite(norm(fp.position_um)) &&
                    std::isfinite(fp.rotation_deg),
                "Invalid body " + ref);
        if (back && o.auto_standoff) height = std::max(height, body.height_mm + o.bottom_clearance_mm);
        Body b{ref, {}, back ? -body.height_mm : 0, back ? 0 : body.height_mm};
        for (auto sign : std::array<Vec2, 4>{{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}}) {
            auto local = body.offset_mm + Vec2{sign.x * body.width_mm / 2, sign.y * body.depth_mm / 2};
            b.corners.push_back(fp.position_um * .001 + rotate(local, -fp.rotation_deg));
        }
        bodies.push_back(std::move(b));
    }
    for (const auto& entry : o.ports) require(refs.contains(entry.first), "Unbound connector " + entry.first);
    for (const auto& entry : o.bodies) require(refs.contains(entry.first), "Unbound body " + entry.first);
    double thickness = board.stackup.board_thickness_um.value_or(1600) * .001;
    require(positive(thickness), "Invalid board thickness");
    r.pcb_bottom_mm = o.wall_thickness_mm + height;
    r.pcb_top_mm = r.pcb_bottom_mm + thickness;
    for (auto& b : r.bosses) b.height_mm = height;
    for (auto& b : bodies) {
        double face = b.low < 0 ? r.pcb_bottom_mm : r.pcb_top_mm;
        b.low += face;
        b.high += face;
        if (b.low < o.wall_thickness_mm - eps)
            r.collisions.push_back({b.reference, "floor", o.wall_thickness_mm - b.low});
        double excess = b.high - r.pcb_top_mm - o.headroom_mm;
        if (excess > eps) r.collisions.push_back({b.reference, "ceiling", excess});
    }
    return bodies;
}

// In wall coordinates a cut is a rectangular interval extruded from a given
// radial offset to the outside. The shoulder and through cut share a centre.
struct Cut {
    size_t edge;
    double left, right, low, high, start;
};

std::vector<Cut> openings(ParametricEnclosure& r, const Stations& s, const Options& o,
                          const std::vector<Port>& pending) {
    std::vector<Cut> cuts, envelopes;
    double outer = o.pcb_clearance_mm + o.wall_thickness_mm;
    for (auto [fp, e] : pending) {
        auto pos = fp->position_um * .001;
        const auto& ref = fp->reference;
        bool vent = e.kind == EnclosurePort::Vent;
        require(size_t(e.kind) < ports.size() && positive(e.width_mm) && positive(e.height_mm) &&
                    std::isfinite(e.centre_above_face_mm) && std::isfinite(e.overhang_mm) && e.overhang_mm >= 0 &&
                    std::isfinite(e.shoulder_mm) && e.shoulder_mm >= 0 && std::isfinite(e.pitch_mm) &&
                    std::isfinite(e.plug_depth_mm) &&
                    (positive(e.plug_depth_mm) || (vent && e.plug_depth_mm == 0)) && e.slots >= 1 &&
                    e.slots <= 256 && (vent || e.slots == 1),
                "Missing connector envelope " + ref);
        double w = e.width_mm + 2 * o.fit_mm, h = e.height_mm + 2 * o.fit_mm;
        require(e.slots == 1 || e.pitch_mm - w + eps >= std::max(o.min_rib_mm, o.min_ligament_mm),
                "Thin vent rib " + ref);
        size_t edge = 0;
        double best = std::numeric_limits<double>::infinity();
        for (size_t i = 0; i < s.size(); ++i) {
            auto a = s[i].origin, b = s[(i + 1) % s.size()].origin;
            if (norm(a - b) < eps) continue;
            double d = dist_point_segment(pos, a, b);
            if (d < best) {
                best = d;
                edge = i;
            }
        }
        const auto& a = s[edge];
        const auto& b = s[(edge + 1) % s.size()];
        auto t = unit(b.origin - a.origin), n = right(t);
        double z =
            fp->layer == "B.Cu" ? r.pcb_bottom_mm - e.centre_above_face_mm : r.pcb_top_mm + e.centre_above_face_mm;
        double recess = vent || e.shoulder_mm <= eps
                            ? 0
                            : std::clamp(outer - e.overhang_mm, 0.0, o.wall_thickness_mm - o.min_wall_mm);
        double margin = recess > eps ? e.shoulder_mm : 0;
        for (int slot = 0; slot < e.slots; ++slot) {
            double x = dot(pos - a.origin, t) + (slot - (e.slots - 1) * .5) * e.pitch_mm;
            auto centre = a.origin + t * x;
            Cut cut{edge, x - w / 2, x + w / 2, z - h / 2, z + h / 2, o.pcb_clearance_mm};
            Cut pocket{edge,          cut.left - margin, cut.right + margin, cut.low - margin, cut.high + margin,
                       outer - recess};
            for (double offset : {o.pcb_clearance_mm, outer})
                require(pocket.left - dot(a.at(offset) - a.origin, t) + eps >= o.min_ligament_mm &&
                            dot(b.at(offset) - a.origin, t) - pocket.right + eps >= o.min_ligament_mm,
                        "Corner ligament " + ref);
            require(pocket.low - o.wall_thickness_mm + eps >= o.min_ligament_mm &&
                        r.pcb_top_mm + o.headroom_mm - pocket.high + eps >= o.min_ligament_mm,
                    "Vertical ligament " + ref);
            for (const auto& other : envelopes)
                if (other.edge == edge)
                    require(std::max({pocket.left - other.right, other.left - pocket.right,
                                      pocket.low - other.high, other.low - pocket.high}) +
                                    eps >=
                                o.min_ligament_mm,
                            "Cutout ligament " + ref);
            for (const auto& boss : r.bosses) {
                auto v = boss.centre_mm - centre;
                double dx = std::max(0.0, std::abs(dot(v, t)) - w / 2 - margin);
                double dy = std::max(0.0, -dot(v, n) - e.plug_depth_mm);
                require(pocket.low >= r.pcb_bottom_mm || dx * dx + dy * dy > boss.od_mm * boss.od_mm / 4,
                        "Plug " + ref + " intersects boss " + boss.reference);
            }
            cuts.push_back(cut);
            if (margin > eps) cuts.push_back(pocket);
            envelopes.push_back(pocket);
            r.cutouts.push_back({ref, e.kind, centre, n, z, w, h, recess, margin, e.plug_depth_mm});
        }
    }
    return cuts;
}

void ordered(std::vector<double>& values) {
    std::sort(values.begin(), values.end());
    size_t count = 0;
    for (double v : values)
        if (!count || v - values[count - 1] >= eps) values[count++] = v;
    values.resize(count);
}

// Subdivide only at feature planes. Adjacent wall cells share their complete
// faces, including at the mitres, the lip and the sides of recessed pockets.
struct Strip {
    Station station;
    std::vector<Cut> cuts;
};

std::vector<Strip> strips(const Stations& s, const std::vector<Cut>& cuts) {
    std::vector<Strip> result;
    for (size_t i = 0; i < s.size(); ++i) {
        std::vector<double> positions;
        for (auto c : cuts)
            if (c.edge == i) {
                positions.push_back(c.left);
                positions.push_back(c.right);
            }
        ordered(positions);
        result.push_back({s[i], {}});
        for (double x : positions) {
            auto t = unit(s[(i + 1) % s.size()].origin - s[i].origin);
            Strip strip{{s[i].origin + t * x, right(t)}, {}};
            for (auto c : cuts)
                if (c.edge == i && x >= c.left - eps && x < c.right - eps) strip.cuts.push_back(c);
            result.push_back(std::move(strip));
        }
    }
    return result;
}

// Intersect the rotated body with each occupied convex wall prism. Report
// penetration along the wall normal, independent of radial subdivisions.
void audit_wall(Body& body, const std::array<Vec2, 4>& cell, double low, double high) {
    if (body.high <= low + eps || body.low >= high - eps) return;
    const Vec2 n = right(unit(cell[1] - cell[0]));
    double depth = std::numeric_limits<double>::infinity();
    auto separated = [&](Vec2 axis) {
        double lo = 1e300, hi = -1e300;
        for (Vec2 p : body.corners) {
            lo = std::min(lo, dot(p, axis));
            hi = std::max(hi, dot(p, axis));
        }
        double a = 1e300, b = -1e300;
        for (Vec2 p : cell) {
            a = std::min(a, dot(p, axis));
            b = std::max(b, dot(p, axis));
        }
        // Translate the body inwards until the first separating axis
        // clears. Its deepest corner may already be inside a port.
        double speed = dot(axis, n);
        if (speed > eps) depth = std::min(depth, (hi - a) / speed);
        if (speed < -eps) depth = std::min(depth, (b - lo) / -speed);
        return hi <= a + eps || lo >= b - eps;
    };
    for (size_t i = 0; i < 4; ++i)
        if (separated(right(unit(cell[(i + 1) % 4] - cell[i]))) ||
            separated(right(unit(body.corners[(i + 1) % 4] - body.corners[i]))))
            return;
    body.wall_overlap = std::max(body.wall_overlap, depth);
}

void shells(ParametricEnclosure& result, const Options& o, const Stations& s, const std::vector<Cut>& cuts,
            std::vector<Body>& bodies) {
    double floor = o.wall_thickness_mm, ceiling = result.pcb_top_mm + o.headroom_mm, top = ceiling + floor;
    double inner = o.pcb_clearance_mm, outer = inner + floor, mid = inner + floor / 2;
    double split = o.split_z_mm, lip = split + o.lip_height_mm;
    double gap = o.lip_height_mm > 0 ? o.lip_gap_mm : 0;
    require(split >= result.pcb_bottom_mm && lip + gap + o.min_ligament_mm <= ceiling, "Invalid split elevation");
    std::vector<double> depths{inner, outer}, zs{0, floor, split, lip, lip + gap, ceiling, top};
    if (lip > split) {
        require(floor / 2 - gap >= o.min_wall_mm, "Thin lip");
        depths.push_back(mid);
        depths.push_back(mid + gap);
    }
    for (auto c : cuts) {
        // An aperture may straddle a seam. Where it stops short of one,
        // the strip of material left on that half must still be printable.
        auto ligament = [&](double width) {
            require(width <= eps || width + eps >= o.min_ligament_mm, "Thin split ligament");
        };
        ligament(split - c.high);
        ligament(c.low - split);
        if (c.start < mid) ligament(lip - c.high);
        if (c.start < mid + gap) ligament(c.low - lip - gap);
        depths.push_back(c.start);
        zs.push_back(c.low);
        zs.push_back(c.high);
    }
    ordered(depths);
    ordered(zs);
    auto wall = strips(s, cuts);
    Loop rim;
    for (auto& w : wall) rim.push_back(w.station.at(inner));
    Box bounds;
    for (auto v : ring_at(s, outer)) bounds.add(v);
    for (bool base : {true, false}) {
        auto& half = base ? result.base : result.lid;
        auto& m = half.mesh;
        cap(m, rim, base ? 0 : top, !base);
        if (base)
            floor_with_bosses(result, rim, floor);
        else
            cap(m, rim, ceiling, false);
        auto solid = [&](size_t i, size_t j, size_t k) {
            if (j >= depths.size() - 1 || k >= zs.size() - 1) return false;
            double z = (zs[k] + zs[k + 1]) / 2, d = (depths[j] + depths[j + 1]) / 2;
            if (base ? z >= split && (z >= lip || d >= mid) : z < split || (z < lip + gap && d < mid + gap))
                return false;
            for (auto c : wall[i].cuts)
                if (z > c.low && z < c.high && d >= c.start) return false;
            return true;
        };
        for (size_t i = 0; i < wall.size(); ++i) {
            auto next = (i + 1) % wall.size(), prev = (i + wall.size() - 1) % wall.size();
            for (size_t j = 0; j + 1 < depths.size(); ++j) {
                auto a = wall[i].station.at(depths[j]), b = wall[next].station.at(depths[j]);
                auto c = wall[next].station.at(depths[j + 1]), d = wall[i].station.at(depths[j + 1]);
                for (size_t k = 0; k + 1 < zs.size(); ++k) {
                    if (!solid(i, j, k)) continue;
                    double l = zs[k], h = zs[k + 1];
                    if (!solid(i, j, k - 1)) quad(m, xyz(a, l), xyz(b, l), xyz(c, l), xyz(d, l));
                    if (!solid(i, j, k + 1)) quad(m, xyz(a, h), xyz(b, h), xyz(c, h), xyz(d, h), true);
                    if (!solid(prev, j, k)) quad(m, xyz(a, l), xyz(d, l), xyz(d, h), xyz(a, h));
                    if (!solid(next, j, k)) quad(m, xyz(b, l), xyz(c, l), xyz(c, h), xyz(b, h), true);
                    if (!solid(i, j + 1, k)) quad(m, xyz(d, l), xyz(c, l), xyz(c, h), xyz(d, h));
                    if (!solid(i, j - 1, k) && l >= floor && h <= ceiling)
                        quad(m, xyz(a, l), xyz(b, l), xyz(b, h), xyz(a, h), true);
                    for (auto& body : bodies) audit_wall(body, {a, b, c, d}, l, h);
                }
            }
        }
        EnclosureBounds expected{
            {{bounds.x0, bounds.y0, base ? 0 : split}, {bounds.x1, bounds.y1, base ? lip : top}}};
        half.verification = ParametricEnclosureAuthor::verify(m, expected);
        require(half.verification.valid(), "Invalid shell topology or bounds");
        half.mass_g = half.verification.volume_mm3 * densities.at(size_t(result.material)) * .001;
    }
    for (auto& body : bodies)
        if (body.wall_overlap > eps) result.collisions.push_back({body.reference, "wall", body.wall_overlap});
}

struct Sets {
    std::vector<size_t> parent;
    explicit Sets(size_t n) : parent(n) { std::iota(parent.begin(), parent.end(), 0); }
    size_t root(size_t i) {
        while (parent[i] != i) {
            parent[i] = parent[parent[i]];
            i = parent[i];
        }
        return i;
    }
    void join(size_t i, size_t j) { parent[root(i)] = root(j); }
};

} // namespace

ParametricEnclosure ParametricEnclosureAuthor::build(const KiCadPcb& board, const EnclosureOptions& o) {
    for (double v : {o.wall_thickness_mm, o.min_wall_mm, o.pcb_clearance_mm, o.standoff_mm, o.headroom_mm,
                     o.min_ligament_mm, o.min_rib_mm, o.split_z_mm})
        require(positive(v), "Invalid shell dimension");
    for (double v : {o.bottom_clearance_mm, o.fit_mm, o.lip_gap_mm, o.lip_height_mm})
        require(std::isfinite(v) && v >= 0, "Invalid shell allowance");
    require(o.wall_thickness_mm >= o.min_wall_mm && size_t(o.material) < materials.size(),
            "Invalid wall or material");
    ParametricEnclosure result{};
    result.material = o.material;
    auto s = offsets(perimeter(board), o);
    std::vector<Port> pending;
    auto bodies = populate(result, board, o, ring_at(s, o.pcb_clearance_mm), pending);
    auto cuts = openings(result, s, o, pending);
    shells(result, o, s, cuts, bodies);
    return result;
}

bool EnclosureVerification::valid() const {
    return components == 1 && !boundary_edges && !non_manifold_edges && !non_manifold_vertices &&
           !degenerate_triangles && euler <= 2 && euler % 2 == 0 && positive(volume_mm3) && bounds_match;
}

EnclosureVerification ParametricEnclosureAuthor::verify(const EnclosureMesh& mesh,
                                                        std::optional<EnclosureBounds> expected) {
    EnclosureVerification v;
    if (mesh.empty()) return v;
    v.bounds = {mesh.front()[0], mesh.front()[0]};
    // Each shared edge joins two faces and links corresponding corners.
    // A manifold vertex has one connected fan even if every edge pairs.
    Sets faces(mesh.size()), fans(mesh.size() * 3);
    std::map<Point, size_t> vertices;
    struct Edge {
        size_t corner;
        int uses;
    };
    std::map<std::pair<size_t, size_t>, Edge> edges;
    auto next = [](size_t c) { return c % 3 == 2 ? c - 2 : c + 1; };
    std::set<Point> pinched;
    for (size_t i = 0; i < mesh.size(); ++i) {
        const auto& f = mesh[i];
        auto n = normal(f);
        if (!(length(n) > 0) || !std::isfinite(length(n))) ++v.degenerate_triangles;
        auto delta = diff(f[0], mesh.front()[0]);
        v.volume_mm3 += std::inner_product(delta.begin(), delta.end(), n.begin(), 0.0) / 6;
        for (size_t j = 0; j < 3; ++j) {
            for (size_t k = 0; k < 3; ++k) {
                if (!std::isfinite(f[j][k])) return v;
                v.bounds[0][k] = std::min(v.bounds[0][k], f[j][k]);
                v.bounds[1][k] = std::max(v.bounds[1][k], f[j][k]);
            }
            vertices.emplace(f[j], 3 * i + j);
        }
        for (size_t j = 0; j < 3; ++j) {
            size_t a = vertices.at(f[j]), b = vertices.at(f[(j + 1) % 3]), c = 3 * i + j;
            auto& edge = edges.try_emplace(std::minmax(a, b), Edge{c, 0}).first->second;
            if (++edge.uses == 2) {
                auto d = edge.corner;
                if (mesh[d / 3][d % 3] != f[(j + 1) % 3]) ++v.non_manifold_edges;
                faces.join(i, d / 3);
                fans.join(c, next(d));
                fans.join(next(c), d);
            } else if (edge.uses == 3)
                ++v.non_manifold_edges;
        }
    }
    for (auto& entry : edges)
        if (entry.second.uses == 1) ++v.boundary_edges;
    for (size_t i = 0; i < mesh.size(); ++i) {
        if (faces.root(i) == i) ++v.components;
        for (size_t j = 0; j < 3; ++j) {
            auto p = mesh[i][j];
            if (fans.root(vertices.at(p)) != fans.root(3 * i + j)) pinched.insert(p);
        }
    }
    v.non_manifold_vertices = int(pinched.size());
    v.euler = int(vertices.size()) - int(edges.size()) + int(mesh.size());
    v.bounds_match = !expected || v.bounds == *expected;
    return v;
}

namespace {
std::ostringstream stream() {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10);
    return out;
}

Point face_normal(const EnclosureTriangle& triangle) {
    auto n = normal(triangle);
    double d = length(n);
    require(d > 0 && std::isfinite(d), "Degenerate export triangle");
    for (auto& x : n) x /= d;
    return n;
}

void write_point(std::ostream& out, Point p) {
    out << p[0] << ' ' << p[1] << ' ' << p[2] << '\n';
}
} // namespace

std::string EnclosureHalf::ascii_stl() const {
    auto out = stream();
    out << "solid enclosure\n";
    for (auto& f : mesh) {
        out << "  facet normal ";
        write_point(out, face_normal(f));
        out << "    outer loop\n";
        for (auto p : f) {
            out << "      vertex ";
            write_point(out, p);
        }
        out << "    endloop\n  endfacet\n";
    }
    out << "endsolid enclosure\n";
    return out.str();
}

std::string EnclosureHalf::binary_stl() const {
    require(mesh.size() <= std::numeric_limits<uint32_t>::max(), "Too many STL triangles");
    std::string out(80, '\0');
    auto word = [&](uint32_t n) {
        for (int k = 0; k < 32; k += 8) out.push_back(char((n >> k) & 255));
    };
    auto write = [&](Point p) {
        for (double x : p) word(std::bit_cast<uint32_t>(float(x)));
    };
    word(uint32_t(mesh.size()));
    auto rounded = mesh;
    for (auto& f : rounded) {
        for (auto& p : f)
            for (auto& x : p) x = double(float(x));
        write(face_normal(f));
        for (auto p : f) write(p);
        out.append(2, '\0');
    }
    require(ParametricEnclosureAuthor::verify(rounded).valid(), "STL float precision loses shell topology");
    return out;
}

std::string EnclosureHalf::obj() const {
    auto out = stream();
    std::map<Point, size_t> ids;
    for (auto& f : mesh)
        for (auto p : f)
            if (ids.emplace(p, ids.size() + 1).second) {
                out << "v ";
                write_point(out, p);
            }
    for (auto& f : mesh) out << "f " << ids.at(f[0]) << ' ' << ids.at(f[1]) << ' ' << ids.at(f[2]) << '\n';
    return out.str();
}

std::string ParametricEnclosure::json() const {
    using detail::plot_json_string;
    auto out = stream();
    auto xy = [&](Vec2 p) { out << '[' << p.x << ',' << p.y << ']'; };
    out << R"({"units":"mm","material":")" << materials.at(size_t(material)) << R"(","pcb_bottom":)"
        << pcb_bottom_mm << R"(,"pcb_top":)" << pcb_top_mm << R"(,"bosses":[)";
    for (auto& b : bosses) {
        if (&b != &bosses.front()) out << ',';
        out << R"({"ref":)" << plot_json_string(b.reference) << R"(,"pad":)" << plot_json_string(b.pad)
            << R"(,"screw":)" << plot_json_string(b.screw) << R"(,"centre":)";
        xy(b.centre_mm);
        out << R"(,"od":)" << b.od_mm << R"(,"drill":)" << b.drill_mm << R"(,"pilot":)" << b.pilot_mm
            << R"(,"height":)" << b.height_mm << '}';
    }
    out << R"(],"cutouts":[)";
    for (auto& c : cutouts) {
        if (&c != &cutouts.front()) out << ',';
        out << R"({"ref":)" << plot_json_string(c.reference) << R"(,"type":")" << ports.at(size_t(c.kind))
            << R"(","centre":)";
        xy(c.centre_mm);
        out << R"(,"outward":)";
        xy(c.outward);
        out << R"(,"z":)" << c.z_mm << R"(,"width":)" << c.width_mm << R"(,"height":)" << c.height_mm
            << R"(,"recess":)" << c.recess_mm << R"(,"shoulder":)" << c.shoulder_mm << R"(,"plug_depth":)"
            << c.plug_depth_mm << '}';
    }
    out << R"(],"collisions":[)";
    for (auto& c : collisions) {
        if (&c != &collisions.front()) out << ',';
        out << R"({"ref":)" << plot_json_string(c.reference) << R"(,"surface":)" << plot_json_string(c.surface)
            << R"(,"interference":)" << c.interference_mm << '}';
    }
    out << ']';
    for (auto half : {&base, &lid}) {
        out << (half == &base ? R"(,"base":{)" : R"(,"lid":{)") << R"("volume_mm3":)"
            << half->verification.volume_mm3 << R"(,"mass_g":)" << half->mass_g << R"(,"triangles":[)";
        for (auto& f : half->mesh) {
            if (&f != &half->mesh.front()) out << ',';
            out << '[';
            for (size_t j = 0; j < 3; ++j) {
                if (j) out << ',';
                out << '[' << f[j][0] << ',' << f[j][1] << ',' << f[j][2] << ']';
            }
            out << ']';
        }
        out << "]}";
    }
    out << "}\n";
    return out.str();
}
} // namespace kr
