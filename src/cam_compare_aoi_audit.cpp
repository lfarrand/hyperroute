// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/cam_compare_aoi_audit.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <set>
#include <stdexcept>
#include <tuple>

namespace kr::factory {
namespace {
void check(bool ok) {
    if (!ok) throw std::invalid_argument("invalid artwork, process or inspection geometry");
}
bool finite(Vec2 p) { return std::abs(p.x) < 1e9 && std::abs(p.y) < 1e9; }
bool dimension(double d) { return d >= 0 && d < 1e9; }
bool same(Vec2 a, Vec2 b) { return norm(a - b) <= kZeroGap; }
using Kind = Shape::Kind;

void validate(const Artwork& artwork) {
    std::map<std::string, const Feature*> barrels;
    for (const auto& [id, f] : artwork) {
        const auto& s = f.copper;
        check(!id.empty() && !f.net.empty() && !f.layer.empty() && s.holes.empty() &&
              dimension(f.drill_um) && finite(f.drill_offset) &&
              (!f.max_width_shift_um || (dimension(*f.max_width_shift_um) && s.kind == Kind::Capsule)));
        if (s.kind == Kind::Polygon) {
            check(s.pts.size() >= 3 && std::all_of(s.pts.begin(), s.pts.end(), finite));
        } else {
            check(finite(s.a) && finite(s.b) && dimension(s.r) && s.r > 0);
        }
        if (f.drill_um > 0) {
            check(s.kind == Kind::Circle);
            if (!f.barrel.empty()) {
                const auto& other = *barrels.emplace(f.barrel, &f).first->second;
                check(same(other.copper.a + other.drill_offset, s.a + f.drill_offset) &&
                      other.drill_um == f.drill_um);
            }
        } else check(f.barrel.empty() && same(f.drill_offset, {}));
    }
}

bool same_art(const Shape& a, const Shape& b) {
    if (a.kind != b.kind) return false;
    if (a.kind == Kind::Circle) return same(a.a, b.a);
    if (a.kind == Kind::Capsule)
        return (same(a.a, b.a) && same(a.b, b.b)) || (same(a.a, b.b) && same(a.b, b.a));
    // A region may start at any vertex and either winding is legal.
    const auto n = a.pts.size();
    if (n != b.pts.size()) return false;
    for (std::size_t i = 0; i < n; ++i) {
        bool forward = true, reverse = true;
        for (std::size_t j = 0; j < n && (forward || reverse); ++j) {
            forward &= same(a.pts[j], b.pts[(i + j) % n]);
            reverse &= same(a.pts[j], b.pts[(i + n - j) % n]);
        }
        if (forward || reverse) return true;
    }
    return false;
}

double median(std::vector<double>& values) {
    if (values.empty()) return 0;
    std::sort(values.begin(), values.end());
    return (values[(values.size() - 1) / 2] + values[values.size() / 2]) / 2;
}

bool in_bore(const Shape& s, const Feature& pad) {
    if (!pad.drill_um) return false;
    const Vec2 c = pad.copper.a + pad.drill_offset;
    const auto inside = [&](Vec2 p) { return norm(p - c) + s.r <= pad.drill_um / 2; };
    if (s.kind == Kind::Polygon) return std::all_of(s.pts.begin(), s.pts.end(), inside);
    return inside(s.a) && (s.kind == Kind::Circle || inside(s.b));
}

bool touches(const Feature& a, const Feature& b) {
    return a.layer == b.layer && shapes_connect(a.copper, b.copper) &&
           !in_bore(a.copper, b) && !in_bore(b.copper, a);
}

// Compare connected components, so losing a redundant contact is not an open.
struct Connectivity {
    std::map<std::string, std::string> parent;
    std::set<std::pair<std::string, std::string>> shorts;

    std::string root(std::string id) {
        while (parent.at(id) != id) {
            parent.at(id) = parent.at(parent.at(id));
            id = parent.at(id);
        }
        return id;
    }
    explicit Connectivity(const Artwork& art) {
        using It = Artwork::const_iterator;
        struct Entry {
            It feature;
            Box box;
        };
        auto connect = [&](It a, It b) {
            if (a->second.net != b->second.net) shorts.emplace(std::minmax(a->first, b->first));
            else parent[root(a->first)] = root(b->first);
        };
        // Join plated barrels first. For planar contacts only visit overlapping
        // boxes on the same layer, then test the actual copper at each candidate.
        std::map<std::string, It> barrels;
        std::map<std::string, std::vector<Entry>> layers;
        for (auto i = art.begin(); i != art.end(); ++i) {
            parent[i->first] = i->first;
            const auto& f = i->second;
            if (!f.barrel.empty()) {
                auto [it, fresh] = barrels.emplace(f.barrel, i);
                if (!fresh) connect(i, it->second);
            }
            layers[f.layer].push_back({i, f.copper.bbox().inflated(kZeroGap)});
        }
        for (auto& [_, layer] : layers) {
            std::stable_sort(layer.begin(), layer.end(), [](const Entry& a, const Entry& b) {
                return a.box.x0 < b.box.x0;
            });
            for (auto a = layer.begin(); a != layer.end(); ++a) {
                for (auto b = a + 1; b != layer.end() && b->box.x0 <= a->box.x1; ++b) {
                    if (b->box.y0 > a->box.y1 || a->box.y0 > b->box.y1) continue;
                    if (touches(a->feature->second, b->feature->second)) connect(a->feature, b->feature);
                }
            }
        }
    }
};
} // namespace

bool Comparison::pass() const {
    return std::all_of(deltas.begin(), deltas.end(), [](const Delta& d) { return d.benign(); });
}

Comparison compare_cam(const Artwork& design, const Artwork& returned, const Process& process) {
    check(!design.empty() && dimension(process.max_etch_um) && dimension(process.max_drill_resize_um) &&
          dimension(process.residual_um) && dimension(process.min_ring_um));
    validate(design);
    validate(returned);
    Comparison report;
    std::vector<double> widths, flashes, drills;
    for (const auto& [id, f] : design) {
        if (!returned.contains(id)) continue;
        const auto& g = returned.at(id);
        if (f.layer != g.layer || f.net != g.net || !same_art(f.copper, g.copper)) continue;
        if (f.copper.kind != Kind::Polygon)
            (f.copper.kind == Kind::Circle ? flashes : widths).push_back(2 * (g.copper.r - f.copper.r));
        if (f.drill_um && g.drill_um) drills.push_back(g.drill_um - f.drill_um);
    }
    report.etch_um = median(widths);
    report.flash_um = median(flashes);
    report.drill_resize_um = median(drills);
    using D = DeltaKind;
    auto add = [&](D kind, const std::string& id, double value = 0, double limit = 0) {
        report.deltas.push_back({kind, id, {}, value, limit});
    };
    for (const auto& [id, g] : returned) {
        if (g.drill_um) {
            const double ring = g.copper.r - g.drill_um / 2 - norm(g.drill_offset);
            if (ring <= 0 || ring < process.min_ring_um) add(D::Ring, id, ring, process.min_ring_um);
        }
        if (!design.contains(id)) {
            add(D::Added, id);
            continue;
        }
        const auto& f = design.at(id);
        if (f.net != g.net || f.layer != g.layer || f.barrel != g.barrel) add(D::Reassigned, id);
        if (!same_art(f.copper, g.copper) || !same(f.drill_offset, g.drill_offset)) add(D::Geometry, id);
        if (f.copper.kind == g.copper.kind && f.copper.kind != Kind::Polygon) {
            const double w = 2 * (g.copper.r - f.copper.r);
            const double shift = f.copper.kind == Kind::Circle ? report.flash_um : report.etch_um;
            const bool uniform = std::abs(w - shift) <= process.residual_um &&
                                 std::abs(w) <= process.max_etch_um;
            if (w || !uniform) add(uniform ? D::Etch : D::UnexpectedWidth, id, w, process.max_etch_um);
            if (f.max_width_shift_um && std::abs(w) > *f.max_width_shift_um)
                add(D::ImpedanceWidth, id, w, *f.max_width_shift_um);
        }
        const double d = g.drill_um - f.drill_um;
        if (f.drill_um || g.drill_um) {
            const bool plating = f.drill_um && g.drill_um && std::abs(d) <= process.max_drill_resize_um &&
                                 std::abs(d - report.drill_resize_um) <= process.residual_um;
            if (d || !plating) add(plating ? D::Plating : D::UnexpectedDrill, id, d, process.max_drill_resize_um);
        }
    }
    Connectivity before(design), after(returned);
    std::map<std::string, std::string> witness;
    for (const auto& [id, f] : design) {
        if (!returned.contains(id)) {
            add(D::Removed, id);
            continue;
        }
        const auto& first = witness.emplace(before.root(id), id).first->second;
        if (after.root(id) != after.root(first)) report.deltas.push_back({D::Open, first, id});
    }
    for (const auto& pair : after.shorts)
        if (!before.shorts.contains(pair)) report.deltas.push_back({D::Short, pair.first, pair.second});
    return report;
}

namespace {
constexpr double rad = std::numbers::pi / 180;
using Vector = std::array<double, 3>;

Vector direction(const Station& s, unsigned i) {
    const double a = s.azimuth_deg * rad, e = s.elevation_deg * rad;
    const double t = (i ? s.half_angle_deg : 0) * rad;
    const double phi = i ? 2 * std::numbers::pi * (i - 1) / s.rim_rays : 0;
    // Rotate the ray in a basis of station axis, tangent in azimuth, tangent in elevation.
    const double forward = std::cos(t) * std::cos(e) - std::sin(t) * std::sin(phi) * std::sin(e);
    const double side = std::sin(t) * std::cos(phi);
    Vector d{forward * std::cos(a) - side * std::sin(a), forward * std::sin(a) + side * std::cos(a),
             std::cos(t) * std::sin(e) + std::sin(t) * std::sin(phi) * std::cos(e)};
    for (auto& x : d) if (std::abs(x) < 1e-15) x = 0;
    return d;
}

std::optional<Shadow> cast(const Fillet& f, const Station& s, unsigned i, const std::vector<Body>& bodies) {
    const Vector d = direction(s, i);
    const Vector start{f.position.x, f.position.y, f.z_um};
    std::optional<Shadow> best;
    for (const auto& b : bodies) {
        if (s.modality == Modality::Xray && !b.xray_opaque) continue;
        const Vector lo{b.bounds.x0, b.bounds.y0, b.base_um}, hi{b.bounds.x1, b.bounds.y1, b.top_um};
        double enter = 0, exit = std::numeric_limits<double>::infinity(), near_xy = 0;
        for (int axis = 0; axis < 3; ++axis) {
            if (d[axis] == 0) {
                if (start[axis] < lo[axis] || start[axis] > hi[axis]) exit = -1;
            } else {
                double x = (lo[axis] - start[axis]) / d[axis], y = (hi[axis] - start[axis]) / d[axis];
                if (x > y) std::swap(x, y);
                enter = std::max(enter, x);
                exit = std::min(exit, y);
            }
            if (axis == 1) near_xy = enter * std::hypot(d[0], d[1]);
        }
        if (exit <= 0 || exit + kZeroGap < enter) continue;
        if (best && std::tie(best->distance_um, best->blocker) <= std::tie(enter, b.ref)) continue;
        best = Shadow{s.id, b.ref, i, std::asin(std::clamp(d[2], -1., 1.)) / rad,
                      std::atan2(b.top_um - f.z_um, near_xy) / rad, enter};
    }
    return best;
}
} // namespace

std::vector<Access> inspect(const std::vector<Fillet>& joints, const std::vector<Body>& bodies,
                            const std::vector<Station>& stations) {
    std::map<std::string, const Station*> ordered;
    std::size_t rays = 0;
    for (const auto& s : stations) {
        check(!s.id.empty() && ordered.emplace(s.id, &s).second && std::isfinite(s.azimuth_deg) &&
              s.elevation_deg > s.half_angle_deg && s.elevation_deg <= 90 && s.half_angle_deg >= 0 &&
              (s.half_angle_deg == 0 ? s.rim_rays == 0 : s.rim_rays >= 3) && s.rim_rays <= 4096);
        rays += 1 + s.rim_rays;
    }
    check(rays > 0);
    for (const auto& b : bodies)
        check(!b.ref.empty() && finite({b.bounds.x0, b.bounds.y0}) && finite({b.bounds.x1, b.bounds.y1}) &&
              b.bounds.x0 < b.bounds.x1 && b.bounds.y0 < b.bounds.y1 && dimension(b.base_um) &&
              dimension(b.top_um) && b.top_um > b.base_um);
    std::vector<Access> result;
    for (const auto& f : joints) {
        check(!f.ref.empty() && !f.pin.empty() && finite(f.position) && dimension(f.z_um));
        auto& row = result.emplace_back();
        row.joint = f;
        for (const auto& [_, s] : ordered)
            for (unsigned i = 0; i <= s->rim_rays; ++i)
                if (auto hit = cast(f, *s, i, bodies)) row.blocked.push_back(*hit);
        row.visibility = double(rays - row.blocked.size()) / rays;
    }
    return result;
}
} // namespace kr::factory
