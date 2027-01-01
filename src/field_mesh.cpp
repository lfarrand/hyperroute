// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/field_mesh.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

#include "kr/kicad_pcb.hpp"
#include "kr/net_bounds.hpp"
#include "kr/placement_io.hpp"
#include "kr/zone_fill_check.hpp"

namespace kr {
namespace {

void require(bool ok, const std::string& reason) {
    if (!ok) throw std::invalid_argument(reason);
}

bool valid(Box b) {
    return b.x0 < b.x1 && b.y0 < b.y1 && std::isfinite(b.x1 - b.x0) && std::isfinite(b.y1 - b.y0);
}

Vec2 centre(Box b) { return {std::midpoint(b.x0, b.x1), std::midpoint(b.y0, b.y1)}; }

bool outside(Box a, Box b) {
    return a.x1 < b.x0 || b.x1 < a.x0 || a.y1 < b.y0 || b.y1 < a.y0;
}

bool contains(Box a, Box b) {
    return a.x0 <= b.x0 && a.x1 >= b.x1 && a.y0 <= b.y0 && a.y1 >= b.y1;
}

struct Conductor {
    std::string id, net;
    double top, bottom;
    Box bounds;
    std::vector<Shape> shapes;
    const KiCadArc* arc;
    bool solid_via;
    bool terminal = false;

    bool covers(Vec2 p) const {
        if (arc) return arc->distance_um(p) <= arc->width_um / 2;
        if (solid_via) return norm(p - shapes.front().a) <= shapes.front().r;
        for (const auto& shape : shapes)
            if (point_in_shape(p, shape)) return true;
        return false;
    }
};

bool touches(const Conductor& a, const Conductor& b) {
    if (a.bottom < b.top || b.bottom < a.top || outside(a.bounds, b.bounds)) return false;
    if (a.arc && b.arc)
        return a.arc->arc_distance_um(*b.arc) < (a.arc->width_um + b.arc->width_um) / 2 - kZeroGap;
    if (b.arc) return touches(b, a);
    for (const auto& t : b.shapes) {
        if (a.arc) {
            // A centreline that leaves a drill must cross the ring. An end
            // inside the drill can be farther from the ring than the crossing.
            for (const auto& hole : t.holes)
                if (hole.kind == Shape::Kind::Circle &&
                    point_in_shape(a.arc->start_um, hole) != point_in_shape(a.arc->end_um, hole) &&
                    t.kind == Shape::Kind::Circle && norm(t.a - hole.a) + hole.r < t.r) return true;
            if (a.arc->distance_to_shape_um(t) < a.arc->width_um / 2 - kZeroGap) return true;
        } else {
            for (const auto& s : a.shapes)
                if (shapes_connect(s, t)) return true;
        }
    }
    return false;
}

using Heights = std::map<std::string, double>;

Heights stack(const KiCadPcb& pcb, FieldMesh& m) {
    const auto names = pcb.copper_layer_names();
    Heights h;
    double z = 0;
    require(names.size() >= 2 && pcb.stackup.has_stackup, "Missing board stack");
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto* cu = pcb.stackup.find_copper(names[i]);
        require(cu && cu->thickness_um.value_or(0) > 0, "Missing copper thickness for " + names[i]);
        const double end = z + *cu->thickness_um;
        m.layers.push_back({names[i], "KiCad stackup copper", z, end, 0, 0});
        h.emplace(names[i], std::midpoint(z, end));
        z = end;
        if (i + 1 == names.size()) break;
        const auto dies = pcb.stackup.dielectrics_between(names[i], names[i + 1]);
        require(!dies.empty(), "Missing dielectric below " + names[i]);
        for (const auto* d : dies) {
            require(d->thickness_um.value_or(0) > 0 && d->epsilon_r.value_or(0) >= 1 &&
                    d->loss_tangent.value_or(0) >= 0, "Missing or invalid dielectric data for " + d->name);
            if (!d->loss_tangent) m.omissions.push_back("No loss tangent for " + d->name);
            m.layers.push_back({d->name, "KiCad stackup " + d->material, z, z + *d->thickness_um,
                                *d->epsilon_r, d->loss_tangent.value_or(0)});
            z += *d->thickness_um;
        }
    }
    m.substitutions.push_back("Use a copper sheet at the centre of each copper layer");
    m.omissions.push_back("Exclude solder mask, paste and markings");
    return h;
}

void trace(const KiCadPcb& pcb, const FieldMeshRequest& r, FieldMesh& m) {
    std::set<std::string> nets;
    for (const auto& f : pcb.footprints)
        for (const auto& p : f.pads)
            if (f.reference + "." + p.pad_number == r.feed && !p.net_name.empty()) nets.insert(p.net_name);
    require(nets.size() == 1, "Missing or ambiguous feed " + r.feed);
    require(!r.returns.empty(), "Missing return");
    for (const auto& n : r.returns)
        require(!n.empty() && !nets.contains(n), "Invalid return " + n);
    const std::set<std::string> passives(r.passive_parts.begin(), r.passive_parts.end());
    const std::set<std::string> returns(r.returns.begin(), r.returns.end());
    std::set<std::string> seen;
    bool changed = true;
    while (changed) {
        changed = false;
        for (const auto& f : pcb.footprints) {
            if (seen.contains(f.reference)) continue;
            if (std::none_of(f.pads.begin(), f.pads.end(), [&](const auto& p) { return nets.contains(p.net_name); }))
                continue;
            seen.insert(f.reference);
            if (!passives.contains(f.reference) || f.dnp || f.pads.size() != 2) {
                m.omissions.push_back("Stop at " + f.reference);
                continue;
            }
            for (const auto& p : f.pads) {
                require(!p.net_name.empty(), "Missing passive terminal on " + f.reference);
                if (!returns.contains(p.net_name) && nets.insert(p.net_name).second) changed = true;
            }
        }
    }
    m.feed_nets.assign(nets.begin(), nets.end());
    for (const auto& b : r.bodies) {
        require(pcb.find_footprint(b.reference) && !b.material_source.empty() && valid(b.bounds) &&
                contains(m.crop, b.bounds) && b.top < b.bottom && std::isfinite(b.bottom - b.top) &&
                b.epsilon_r >= 1 && std::isfinite(b.epsilon_r), "Invalid body " + b.reference);
        b.magnetic.mu_r.at(0);
        require(std::isfinite(b.magnetic.conductivity) && b.magnetic.conductivity >= 0,
                "Invalid magnetic conductivity");
        m.bodies.push_back(b);
        m.substitutions.push_back((b.magnetic.active() ? "Use a magnetic box for " : "Use a dielectric box for ") +
                                  b.reference);
    }
    for (const auto& f : pcb.footprints)
        if (std::none_of(r.bodies.begin(), r.bodies.end(), [&](const auto& b) { return f.reference == b.reference; }))
            m.omissions.push_back("Exclude body " + f.reference);
}

std::vector<Conductor> collect(const KiCadPcb& pcb, const FieldMeshRequest& r, FieldMesh& m, const Heights& h) {
    std::vector<Conductor> parts;
    std::set<std::string> terminals;
    auto check_graphic = [](const KiCadSExpr& node) {
        if (!node.head().starts_with("gr_") && !node.head().starts_with("fp_")) return;
        const auto* layer = node.find("layer");
        require(!layer || !layer->atom_at(1).ends_with(".Cu"), "Unsupported copper graphic");
    };
    for (const auto& node : pcb.root.items) check_graphic(node);
    auto add = [&](std::string id, const std::string& net, double top, double bottom, std::vector<Shape> shapes,
                   const KiCadArc* arc = nullptr, bool via = false) {
        Box bounds;
        for (const auto& s : shapes) bounds.add(s.bbox());
        if (arc)
            for (const auto& line : arc->chords(true))
                bounds.add(Shape::capsule(line.start_um, line.end_um, line.width_um / 2).bbox());
        require(valid(bounds), "Invalid copper on " + id);
        if (outside(m.crop, bounds)) {
            m.omissions.push_back("Outside crop " + id + " " + net);
            return;
        }
        // A cut on a named net also needs a terminal model. Do not invent one.
        require(contains(m.crop, bounds), "Crop cuts " + (net.empty() ? std::string("unassigned ") : net + " ") + id);
        m.conductors.push_back(id + " " + net);
        m.conductor_nets.push_back(net);
        parts.push_back({id, net, top, bottom, bounds, std::move(shapes), arc, via});
    };
    for (const auto& f : pcb.footprints) {
        const auto& footprint = pcb.root.items.at(f.top_level_index);
        for (const auto& node : footprint.items) check_graphic(node);
        const auto nodes = footprint.find_all("pad");
        for (std::size_t i = 0; i < f.pads.size(); ++i) {
            const auto& p = f.pads[i];
            const auto id = f.reference + "." + p.pad_number;
            const auto hole = p.hole_shape_world();
            if (std::find(r.passive_parts.begin(), r.passive_parts.end(), f.reference) != r.passive_parts.end() &&
                std::find(m.feed_nets.begin(), m.feed_nets.end(), p.net_name) != m.feed_nets.end())
                terminals.insert(id);
            if (hole && !outside(m.crop, hole->bbox())) m.cutouts.push_back(*hole);
            if (p.pad_type == "np_thru_hole" || p.copper_layers.empty()) {
                m.omissions.push_back("No pad copper on " + id);
                continue;
            }
            auto shapes = detail::exact_pad_shapes(p, nodes.at(i));
            require(!shapes.empty(), "Unsupported pad " + id);
            if (hole)
                for (auto& s : shapes) s.holes.push_back(*hole);
            if (p.pad_type == "thru_hole") {
                require(hole.has_value(), "Missing pad drill " + id);
                m.substitutions.push_back("Extend the pad ring through the board for " + id);
                add(id, p.net_name, h.at(pcb.copper_layer_names().front()), h.at(pcb.copper_layer_names().back()),
                    std::move(shapes));
            } else {
                for (const auto& [layer, z] : h)
                    if (p.on_layer(layer)) add(id, p.net_name, z, z, shapes);
            }
        }
    }
    std::size_t index = 0;
    for (const auto& s : pcb.segments)
        add("track " + std::to_string(++index), s.net_name, h.at(s.layer), h.at(s.layer),
            {Shape::capsule(s.start_um, s.end_um, s.width_um / 2)});
    for (const auto& a : pcb.arcs)
        add("arc " + std::to_string(++index), a.net_name, h.at(a.layer), h.at(a.layer), {}, &a);
    for (const auto& v : pcb.vias) {
        const auto id = "via " + std::to_string(++index) + " " + v.start_layer + " to " + v.end_layer;
        require(v.padstack_raw.empty() && !v.remove_unused_layers && v.backdrill_start_layer.empty() && v.backdrill_size_um == 0 &&
                v.size_um > v.drill_um && v.drill_um > 0, "Unsupported " + id);
        Shape ring = Shape::circle(v.position_um, v.size_um / 2);
        ring.holes.push_back(Shape::circle(v.position_um, v.drill_um / 2));
        const double a = h.at(v.start_layer), b = h.at(v.end_layer);
        m.substitutions.push_back("Use a solid " + id);
        add(id, v.net_name, std::min(a, b), std::max(a, b), {ring}, nullptr, true);
    }
    for (const auto& zone : pcb.zones) {
        if (zone.is_keepout) continue;
        for (const auto& f : zone.filled_polygons)
            add("fill " + std::to_string(++index), zone.net_name, h.at(f.layer), h.at(f.layer),
                {Shape::polygon(f.pts_um, zone.cutouts_um)});
    }
    for (const auto& id : terminals)
        require(std::any_of(parts.begin(), parts.end(), [&](const auto& p) { return p.id == id; }),
                "Missing passive terminal " + id);
    for (auto& p : parts)
        if (p.id == r.feed) {
            m.ports.push_back(p.id + " " + p.net);
            p.terminal = true;
        }
    require(m.ports.size() == 1, "Missing or ambiguous feed terminal " + r.feed);
    for (const auto& n : r.returns) {
        const auto it = std::find_if(parts.begin(), parts.end(), [&](const auto& p) { return p.net == n; });
        require(it != parts.end(), "Missing return " + n);
        require(!it->terminal, "Duplicate return " + n);
        it->terminal = true;
        m.ports.push_back(it->id + " " + n);
    }
    for (const auto& n : m.feed_nets)
        require(std::any_of(parts.begin(), parts.end(), [&](const auto& p) { return p.net == n; }),
                "Missing feed net " + n);
    return parts;
}

struct Axis {
    std::set<double> fixed;
    void feature(double a, double b, double fine) {
        for (double v : {a, b}) {
            fixed.insert(v);
            fixed.insert(v - fine);
            fixed.insert(v + fine);
        }
    }

    std::vector<double> build(double pitch, double shift, double air, double& minimum) const {
        constexpr std::size_t limit = 1000000;
        std::vector<double> lines;
        auto grade = [&](double edge, int sign) {
            double span = pitch;
            while (span < air) span = 1.5 * span + pitch;
            for (double d = pitch; d < span; d = 1.5 * d + pitch) {
                require(lines.size() < limit, "Axis limit");
                lines.push_back(edge + sign * (d / span * air));
            }
            lines.push_back(edge + sign * air);
        };
        grade(*fixed.begin(), -1);
        std::reverse(lines.begin(), lines.end());
        lines.push_back(*fixed.begin());
        for (auto it = std::next(fixed.begin()); it != fixed.end(); ++it) {
            const double a = lines.back(), b = *it;
            const double count = std::ceil((b - a) / pitch);
            require(count + lines.size() <= limit, "Axis limit");
            const double step = (b - a) / count;
            for (double i = shift > 0 ? shift : 1; i < count; ++i) lines.push_back(a + i * step);
            lines.push_back(b);
        }
        grade(lines.back(), 1);
        minimum = std::numeric_limits<double>::max();
        for (std::size_t i = 1; i < lines.size(); ++i)
            minimum = std::min(minimum, lines[i] - lines[i - 1]);
        require(minimum > 0, "Unresolved mesh lines");
        return lines;
    }
};

std::uint64_t product(std::initializer_list<std::uint64_t> factors) {
    std::uint64_t result = 1;
    for (auto v : factors) {
        require(!v || result <= std::numeric_limits<std::uint64_t>::max() / v, "Byte limit");
        result *= v;
    }
    return result;
}

void estimate(FieldMesh& m, const FieldMeshRequest& r, const std::vector<Conductor>& parts) {
    Axis x, y, z;
    x.fixed = {m.crop.x0, m.crop.x1};
    y.fixed = {m.crop.y0, m.crop.y1};
    for (const auto& layer : m.layers) {
        z.fixed.insert(layer.top);
        z.fixed.insert(layer.bottom);
        if (!layer.epsilon_r) z.fixed.insert(std::midpoint(layer.top, layer.bottom));
    }
    for (const auto& b : m.bodies) {
        x.fixed.insert({b.bounds.x0, b.bounds.x1});
        y.fixed.insert({b.bounds.y0, b.bounds.y1});
        z.fixed.insert({b.top, b.bottom});
    }
    if (r.refine) {
        auto feature = [&](Box b) {
            x.feature(b.x0, b.x1, r.fine_pitch);
            y.feature(b.y0, b.y1, r.fine_pitch);
        };
        for (const auto& p : parts) {
            feature(p.bounds);
            for (const auto& s : p.shapes) {
                for (auto v : s.pts) feature({v.x, v.y, v.x, v.y});
                for (const auto& hole : s.holes) feature(hole.bbox());
            }
            if (p.arc || p.shapes.front().kind == Shape::Kind::Capsule) {
                const double d = p.arc ? p.arc->width_um : 2 * p.shapes.front().r;
                const double pitch = std::min(d / 2, r.fine_pitch);
                auto divide = [&](Axis& axis, double a, double b) {
                    const double count = std::ceil((b - a) / pitch);
                    require(count <= 1000000, "Axis limit");
                    for (double i = 1; i < count; ++i) {
                        const double v = std::lerp(a, b, i / count);
                        auto it = axis.fixed.lower_bound(v - pitch / 2);
                        if (it == axis.fixed.end() || *it > v + pitch / 2) axis.fixed.insert(v);
                    }
                };
                divide(x, p.bounds.x0, p.bounds.x1);
                divide(y, p.bounds.y0, p.bounds.y1);
            }
        }
        for (const auto& s : m.cutouts) feature(s.bbox());
    }
    m.x = x.build(r.pitch, r.shift.x, r.air, m.dx_min);
    m.y = y.build(r.pitch, r.shift.y, r.air, m.dy_min);
    m.z = z.build(r.pitch, 0, r.air, m.dz_min);
    m.dt = 1e-6 / (299792458.0 * std::hypot(1 / m.dx_min, 1 / m.dy_min, 1 / m.dz_min));
    require(std::isfinite(m.dt) && m.dt > 0, "Step limit");
    const auto nx = m.x.size() - 1, ny = m.y.size() - 1, nz = m.z.size() - 1;
    const auto cells = product({nx, ny, nz});
    const auto boundary = cells - product({nx - 2, ny - 2, nz - 2});
    m.field_bytes = product({cells, 6, 8});
    m.boundary_bytes = product({boundary, 12, 8});
    const double steps = std::ceil(r.duration_s / m.dt);
    require(steps >= 1 && steps < std::ldexp(1., 64), "Step limit");
    m.steps = static_cast<std::uint64_t>(steps);
    m.output_bytes = product({m.steps, m.ports.size(), 2, 8});
    require(m.field_bytes <= r.max_bytes && m.boundary_bytes <= r.max_bytes - m.field_bytes, "Memory limit");
    require(m.steps <= r.max_steps, "Step limit");
    require(m.output_bytes <= r.max_output_bytes, "Output limit");
}

struct Groups {
    std::vector<std::size_t> parent;
    explicit Groups(std::size_t n) : parent(n) { std::iota(parent.begin(), parent.end(), 0); }
    std::size_t root(std::size_t i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    }
    void join(std::size_t a, std::size_t b) {
        a = root(a);
        b = root(b);
        parent[std::max(a, b)] = std::min(a, b);
    }
    std::size_t count() const {
        std::size_t n = 0;
        for (std::size_t i = 0; i < parent.size(); ++i) n += parent[i] == i;
        return n;
    }
};

double mid(const std::vector<double>& axis, std::size_t i) { return std::midpoint(axis[i], axis[i + 1]); }

std::size_t line(const std::vector<double>& axis, double v) {
    return static_cast<std::size_t>(std::lower_bound(axis.begin(), axis.end(), v) - axis.begin());
}

void sample(FieldMesh& m, const std::vector<Conductor>& parts) {
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto& p = parts[i];
        const auto start = m.copper.size();
        const auto z0 = line(m.z, p.top), z1 = line(m.z, p.bottom);
        const auto x0 = line(m.x, p.bounds.x0) - 1, y0 = line(m.y, p.bounds.y0) - 1;
        for (auto y = y0; m.y[y] < p.bounds.y1; ++y)
            for (auto x = x0; m.x[x] < p.bounds.x1; ++x) {
                Vec2 q{mid(m.x, x), mid(m.y, y)};
                if (!p.covers(q)) continue;
                if (std::none_of(m.outlines.begin(), m.outlines.end(),
                                 [&](const auto& ring) { return point_in_polygon(q, ring); })) continue;
                if (std::any_of(m.cutouts.begin(), m.cutouts.end(), [&](const auto& s) { return point_in_shape(q, s); }))
                    continue;
                for (auto z = z0; z <= z1; ++z) m.copper.push_back({x, y, z, i, z < z1});
            }
        if (p.terminal && m.copper.size() > start) {
            const auto target = centre(p.bounds);
            auto distance = [&](const FieldCell& cell) {
                return norm(Vec2{mid(m.x, cell.x), mid(m.y, cell.y)} - target);
            };
            const auto closest = std::min_element(m.copper.begin() + start, m.copper.end(),
                [&](const auto& a, const auto& b) { return distance(a) < distance(b); });
            const auto port = std::find(m.ports.begin(), m.ports.end(), m.conductors[i]);
            m.terminals.at(port - m.ports.begin()) = *closest;
        }
        if (m.copper.size() == start) {
            m.contact = p.arc ? p.arc->mid_um : centre(p.bounds);
            m.contact_z = p.top;
            throw std::invalid_argument("Lost conductor " + p.id);
        }
    }
}

using Edge = std::pair<std::size_t, std::size_t>;
using Cell = std::array<std::size_t, 3>;

// Find copper in the gap between the two sampled components. Use the
// intersections with the original outline so an offset neck keeps its position.
Vec2 split_point(const FieldMesh& m, Groups& mesh, const Conductor& p, std::size_t first, std::size_t other) {
    Box a, b;
    for (std::size_t i = first; i < m.copper.size() && m.copper[i].conductor == m.copper[first].conductor; ++i) {
        const auto& c = m.copper[i];
        if (mesh.root(i) != mesh.root(first) && mesh.root(i) != mesh.root(other)) continue;
        auto& box = mesh.root(i) == mesh.root(first) ? a : b;
        box.add(Box{m.x[c.x], m.y[c.y], m.x[c.x + 1], m.y[c.y + 1]});
    }
    if (p.arc) return p.arc->mid_um;
    for (bool swap : {false, true}) {
        auto axis = [swap](Vec2 v) { return swap ? Vec2{v.y, v.x} : v; };
        const double lo = swap ? std::min(a.y1, b.y1) : std::min(a.x1, b.x1);
        const double hi = swap ? std::max(a.y0, b.y0) : std::max(a.x0, b.x0);
        if (lo > hi) continue;
        const double cut = std::midpoint(lo, hi);
        for (const auto& s : p.shapes) {
            std::vector<double> points;
            auto cross = [&](const Shape& polygon) {
                if (polygon.pts.empty()) return;
                Vec2 u = axis(polygon.pts.back());
                for (auto vertex : polygon.pts) {
                    Vec2 v = axis(vertex);
                    if ((u.x > cut) != (v.x > cut))
                        points.push_back(std::lerp(u.y, v.y, (cut - u.x) / (v.x - u.x)));
                    u = v;
                }
            };
            cross(s);
            for (const auto& hole : s.holes) cross(hole);
            std::sort(points.begin(), points.end());
            for (std::size_t i = 1; i < points.size(); ++i) {
                Vec2 q = axis({cut, std::midpoint(points[i - 1], points[i])});
                if (p.covers(q)) return q;
            }
        }
    }
    const auto& c = m.copper[other];
    return {mid(m.x, c.x), mid(m.y, c.y)};
}

// Subdivide only the overlap of the two bounds. The distance to either
// conductor cannot decrease by more than the radius of the search box.
Vec2 lost_point(const Conductor& a, const Conductor& b) {
    auto distance = [](const Conductor& c, Vec2 q) {
        if (c.arc) return std::max(0., c.arc->distance_um(q) - c.arc->width_um / 2);
        double d = std::numeric_limits<double>::max();
        for (const auto& s : c.shapes) d = std::min(d, dist_point_shape(q, s));
        return d;
    };
    std::vector<Box> pending{{std::max(a.bounds.x0, b.bounds.x0), std::max(a.bounds.y0, b.bounds.y0),
                              std::min(a.bounds.x1, b.bounds.x1), std::min(a.bounds.y1, b.bounds.y1)}};
    while (!pending.empty()) {
        Box u = pending.back();
        pending.pop_back();
        const auto q = centre(u);
        const auto d = std::max(distance(a, q), distance(b, q));
        if (d <= kZeroGap) return q;
        if (d > std::hypot(u.x1 - q.x, u.y1 - q.y)) continue;
        Box v = u;
        if (u.x1 - u.x0 > u.y1 - u.y0)
            v.x0 = u.x1 = q.x;
        else
            v.y0 = u.y1 = q.y;
        pending.push_back(v);
        pending.push_back(u);
    }
    throw std::invalid_argument("Cannot locate the lost contact");
}

void compare(FieldMesh& m, const std::vector<Conductor>& parts, const std::set<Edge>& original) {
    Groups mesh(m.copper.size());
    std::map<Cell, std::vector<std::size_t>> at;
    std::set<Edge> sampled;
    std::optional<Edge> added;
    for (std::size_t i = 0; i < m.copper.size(); ++i) {
        const auto& a = m.copper[i];
        // Only a plated hole or a via can join two z planes.
        auto connect = [&](Cell key, bool vertical) {
            auto it = at.find(key);
            if (it == at.end()) return;
            for (auto j : it->second) {
                const auto& b = m.copper[j];
                if (vertical && (!b.vertical || a.conductor != b.conductor)) continue;
                mesh.join(i, j);
                if (a.conductor == b.conductor) continue;
                const Edge edge{b.conductor, a.conductor};
                if (!added && !original.contains(edge)) {
                    m.contact = Vec2{a.x == b.x ? mid(m.x, a.x) : m.x[std::max(a.x, b.x)],
                                     a.y == b.y ? mid(m.y, a.y) : m.y[std::max(a.y, b.y)]};
                    m.contact_z = m.z[a.z];
                    added = edge;
                }
                sampled.insert(edge);
            }
        };
        connect({a.x, a.y, a.z}, false);
        if (a.x) connect({a.x - 1, a.y, a.z}, false);
        if (a.y) connect({a.x, a.y - 1, a.z}, false);
        connect({a.x + 1, a.y, a.z}, false);
        connect({a.x, a.y + 1, a.z}, false);
        if (a.z) connect({a.x, a.y, a.z - 1}, true);
        at[{a.x, a.y, a.z}].push_back(i);
    }
    m.after = mesh.count();
    if (added)
        throw std::invalid_argument("Added contact " + parts[added->first].id + " to " + parts[added->second].id);
    for (auto edge : original) {
        if (sampled.contains(edge)) continue;
        const auto& a = parts[edge.first];
        const auto& b = parts[edge.second];
        m.contact = lost_point(a, b);
        m.contact_z = std::max(a.top, b.top);
        throw std::invalid_argument("Lost contact " + a.id + " to " + b.id);
    }
    // A single polygon can split even if it has no contacts with other objects.
    std::vector<std::size_t> first(parts.size(), m.copper.size());
    for (std::size_t i = 0; i < m.copper.size(); ++i) {
        const auto& a = m.copper[i];
        auto& j = first[a.conductor];
        if (j == m.copper.size()) j = i;
        if (mesh.root(i) != mesh.root(j)) {
            const auto& p = parts[a.conductor];
            m.contact = split_point(m, mesh, p, j, i);
            m.contact_z = m.z[a.z];
            throw std::invalid_argument("Lost contact within " + p.id);
        }
    }
    require(m.before == m.after, "Component count differs");
}

}  // namespace

FieldMesh make_field_mesh(std::string_view board, const FieldMeshRequest& r) {
    FieldMesh m;
    m.refill_source = r.refill_source;
    try {
        require(r.fine_pitch > 0 && r.pitch >= r.fine_pitch && r.air > 0 && r.duration_s > 0 &&
                std::isfinite(r.pitch + r.air + r.duration_s) && r.shift.x >= 0 && r.shift.x < 1 &&
                r.shift.y >= 0 && r.shift.y < 1, "Invalid mesh settings");
        const auto pcb = read_kicad_pcb(board);
        const auto outline = extract_placement_board(pcb);
        require(outline.has_outline() && outline.warnings.empty(), "Open or unsupported board outline");
        m.outlines = outline.outlines;
        m.omissions = pcb.warnings;
        m.substitutions.push_back("Use the native outline polygons for curved board edges");
        m.crop = r.crop.value_or(outline.outline_bbox());
        require(valid(m.crop) && contains(outline.outline_bbox(), m.crop), "Invalid crop");
        for (const auto& s : outline.cutouts)
            if (!outside(m.crop, s.bbox())) m.cutouts.push_back(s);
        const auto fills = check_zone_fills(pcb);
        require(fills.ok, fills.refusal_message());
        require(!fills.has_warnings(), fills.missing_fill_message());
        require(!fills.zones_checked || !r.refill_source.empty(), "Missing KiCad 10.0.9 refill check");
        const auto heights = stack(pcb, m);
        trace(pcb, r, m);
        const auto parts = collect(pcb, r, m, heights);
        estimate(m, r, parts);
        Groups board_groups(parts.size());
        std::set<Edge> original;
        for (std::size_t i = 0; i < parts.size(); ++i)
            for (std::size_t j = 0; j < i; ++j)
                if (touches(parts[j], parts[i])) {
                    board_groups.join(j, i);
                    original.emplace(j, i);
                }
        m.before = board_groups.count();
        m.terminals.resize(m.ports.size());
        sample(m, parts);
        compare(m, parts, original);
        m.pass = true;
    } catch (const std::exception& e) {
        m.refusal = e.what();
        if (!m.contact || m.after == 0) m.terminals.clear();
        if (m.refusal.ends_with("limit") && valid(m.crop)) {
            const auto c = centre(m.crop);
            m.review_crop = Box{std::midpoint(m.crop.x0, c.x), std::midpoint(m.crop.y0, c.y),
                                std::midpoint(m.crop.x1, c.x), std::midpoint(m.crop.y1, c.y)};
        }
    }
    return m;
}

std::string FieldMesh::to_json() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17);
    auto quote = [&](const std::string& s) {
        out << '"';
        for (unsigned char c : s) {
            if (c < 32)
                out << "\\u00" << std::hex << std::setfill('0') << std::setw(2) << unsigned(c) << std::dec;
            else {
                if (c == '"' || c == '\\') out << '\\';
                out << c;
            }
        }
        out << '"';
    };
    auto box = [&](Box b) {
        if (!valid(b)) out << "null";
        else out << '[' << b.x0 << ',' << b.y0 << ',' << b.x1 << ',' << b.y1 << ']';
    };
    out << "{\"pass\":" << (pass ? "true" : "false") << ",\"refusal\":";
    quote(refusal);
    out << ",\"units\":\"um,s,bytes\",\"refill_source\":";
    quote(refill_source);
    out << ",\"crop\":";
    box(crop);
    out << ",\"review_crop\":";
    if (review_crop) box(*review_crop);
    else out << "null";
    out << ",\"contact\":";
    if (contact) out << '[' << contact->x << ',' << contact->y << ',' << contact_z << ']';
    else out << "null";
    auto strings = [&](const char* name, const auto& list) {
        out << ",\"" << name << "\":[";
        for (std::size_t i = 0; i < list.size(); ++i) {
            if (i) out << ',';
            quote(list[i]);
        }
        out << ']';
    };
    strings("ports", ports);
    out << ",\"terminals\":[";
    for (const auto& c : terminals) {
        if (&c != &terminals.front()) out << ',';
        out << '[' << mid(x, c.x) << ',' << mid(y, c.y) << ',' << z[c.z] << ']';
    }
    out << ']';
    strings("feed_nets", feed_nets);
    strings("conductors", conductors);
    strings("omissions", omissions);
    strings("substitutions", substitutions);
    auto magnetic = [&](const FieldMagnetic& model) {
        if (!model.active()) return;
        const auto& mu = model.mu_r;
        mu.at(0);
        require(std::isfinite(model.conductivity) && model.conductivity >= 0, "Invalid magnetic conductivity");
        out << ",\"mu_infinity\":" << mu.infinity << ",\"magnetic_ohm_per_m\":" << model.conductivity
            << ",\"mu_debye\":[";
        for (const auto& pole : mu.debye) {
            if (&pole != &mu.debye.front()) out << ',';
            out << '[' << pole.delta << ',' << pole.tau_s << ']';
        }
        out << "],\"mu_lorentz\":[";
        for (const auto& pole : mu.lorentz) {
            if (&pole != &mu.lorentz.front()) out << ',';
            out << '[' << pole.delta << ',' << pole.omega_rad_s << ',' << pole.gamma_per_s << ']';
        }
        out << ']';
    };
    out << ",\"layers\":[";
    for (const auto& l : layers) {
        if (&l != &layers.front()) out << ',';
        out << "{\"name\":";
        quote(l.name);
        out << ",\"source\":";
        quote(l.source);
        out << ",\"top\":" << l.top << ",\"bottom\":" << l.bottom << ",\"epsilon_r\":" << l.epsilon_r
            << ",\"loss_tangent\":" << l.loss_tangent;
        magnetic(l.magnetic);
        out << '}';
    }
    out << "],\"bodies\":[";
    for (const auto& b : bodies) {
        if (&b != &bodies.front()) out << ',';
        out << "{\"reference\":";
        quote(b.reference);
        out << ",\"source\":";
        quote(b.material_source);
        out << ",\"bounds\":";
        box(b.bounds);
        out << ",\"top\":" << b.top << ",\"bottom\":" << b.bottom << ",\"epsilon_r\":" << b.epsilon_r;
        magnetic(b.magnetic);
        out << '}';
    }
    out << "],\"before\":" << before << ",\"after\":" << after
        << ",\"cells\":[" << (x.empty() ? 0 : x.size() - 1) << ',' << (y.empty() ? 0 : y.size() - 1)
        << ',' << (z.empty() ? 0 : z.size() - 1) << "],\"dx_min\":" << dx_min << ",\"dy_min\":" << dy_min
        << ",\"dz_min\":" << dz_min << ",\"dt\":" << dt << ",\"steps\":" << steps
        << ",\"field_bytes\":" << field_bytes << ",\"boundary_bytes\":" << boundary_bytes
        << ",\"output_bytes\":" << output_bytes << '}';
    return out.str();
}

}  // namespace kr
