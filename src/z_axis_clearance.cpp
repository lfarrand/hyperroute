// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/z_axis_clearance.hpp"
#include "kr/input_sha256.hpp"

#include <charconv>
#include <future>
#include <tuple>
#include <limits>

namespace kr {
namespace {
// A boundary consists of finite straight edges and pieces of circles. Keep
// complete supporting circles, then reject points outside the actual copper.
// The extra cuts subdivide an integral but never change its value.
struct Edge {
    Vec2 a, b;
    double r = 0;
    Vec2 project(Vec2 p) const {
        if (r > 0) {
            const auto d = p - a;
            return norm(d) > 0 ? a + d * (r / norm(d)) : a + Vec2{r, 0};
        }
        const auto d = b - a;
        return dot(d, d) > 0 ? a + d * std::clamp(dot(p - a, d) / dot(d, d), 0., 1.) : a;
    }
};

struct Outline {
    const ZCopper &item;
    std::vector<Edge> edges;
    bool valid = true;
    bool inside(Vec2 p) const {
        if (item.arc) return item.arc->distance_um(p) <= item.arc->width_um / 2 + kZeroGap;
        return dist_point_shape(p, item.shape) <= kZeroGap;
    }
    void disk(Vec2 p, double r) { edges.push_back({p, p, r}); }
    void ring(const Shape &s) {
        if (s.kind == Shape::Kind::Polygon) {
            if (s.pts.size() < 3) valid = false;
            double twice_area = 0;
            for (size_t i = 0; i < s.pts.size(); ++i)
                twice_area += cross(s.pts[i] - s.pts.front(), s.pts[(i + 1) % s.pts.size()] - s.pts.front());
            if (twice_area == 0) valid = false;
            for (size_t i = 0; i < s.pts.size(); ++i)
                edges.push_back({s.pts[i], s.pts[(i + 1) % s.pts.size()]});
        } else {
            disk(s.a, s.r);
            if (s.kind == Shape::Kind::Capsule) {
                disk(s.b, s.r);
                const auto d = s.b - s.a;
                if (norm(d) > 0)
                    for (double side : {-s.r, s.r}) {
                        const auto offset = Vec2{-d.y, d.x} * (side / norm(d));
                        edges.push_back({s.a + offset, s.b + offset});
                    }
            }
        }
        for (auto &h : s.holes)
            ring(h);
    }
    explicit Outline(const ZCopper &c) : item(c) {
        if (!c.arc)
            ring(c.shape);
        else {
            const auto &arc = *c.arc;
            const auto u = arc.mid_um - arc.start_um, v = arc.end_um - arc.start_um;
            const double det = 2 * cross(u, v), r = arc.width_um / 2;
            if (det == 0 || !(r > 0)) {
                valid = false;
                return;
            }
            const auto offset = Vec2{dot(u, u) * v.y - dot(v, v) * u.y, dot(v, v) * u.x - dot(u, u) * v.x} * (1 / det);
            const auto center = arc.start_um + offset;
            disk(arc.start_um, r);
            disk(arc.end_um, r);
            disk(center, norm(offset) + r);
            if (norm(offset) > r) disk(center, norm(offset) - r);
        }
        for (auto &e : edges)
            if (!(e.r >= 0 && e.r <= 1e10 && norm(e.a) <= 1e10 && norm(e.b) <= 1e10)) valid = false;
    }
};

template <class F> void intersections(const Edge &a, const Edge &b, F emit) {
    if (a.r == 0 && b.r > 0) {
        intersections(b, a, emit);
        return;
    }
    Vec2 d = b.a - a.a;
    if (a.r == 0) {
        const auto u = a.b - a.a, v = b.b - b.a;
        if (cross(u, v) != 0 && segments_intersect(a.a, a.b, b.a, b.b)) emit(a.a + u * (cross(d, v) / cross(u, v)));
        return;
    }
    if (b.r == 0) {
        const auto v = b.b - b.a;
        if (norm(v) == 0) return;
        const auto unit = v * (1 / norm(v));
        const double h = cross(d, unit);
        if (std::abs(h) > a.r) return;
        const auto x = std::sqrt((a.r - h) * (a.r + h));
        for (double t : {-dot(d, unit) - x, -dot(d, unit) + x})
            if (t >= 0 && t <= norm(v)) emit(b.a + unit * t);
        return;
    }
    const double l = norm(d);
    if (l == 0 || l > a.r + b.r || l < std::abs(a.r - b.r)) return;
    const auto x = (l + (a.r - b.r) * (a.r + b.r) / l) / 2;
    const auto y = std::sqrt(std::max(0., (a.r - x) * (a.r + x)));
    for (double s : {-y, y})
        emit(a.a + d * (x / l) + Vec2{-d.y, d.x} * (s / l));
}

struct Nearest {
    Vec2 a{}, b{};
    double gap = std::numeric_limits<double>::infinity();
};

Nearest nearest(const Outline &a, const Outline &b) {
    Nearest best;
    auto consider = [&](Vec2 p, Vec2 q) {
        if (!a.inside(p) || !b.inside(q)) return;
        if (b.inside(p))
            q = p;
        else if (a.inside(q))
            p = q;
        const auto gap = norm(p - q);
        if (gap < best.gap) best = {p, q, gap};
    };
    for (auto &x : a.edges)
        for (auto &y : b.edges) {
            intersections(x, y, [&](Vec2 p) { consider(p, p); });
            for (bool swap : {false, true}) {
                auto &e = swap ? y : x;
                auto &f = swap ? x : y;
                auto test = [&](Vec2 p) {
                    auto q = f.project(p);
                    if (swap)
                        consider(q, p);
                    else
                        consider(p, q);
                };
                if (e.r == 0) {
                    test(e.a);
                    test(e.b);
                } else {
                    auto p = e.project(f.r > 0 ? f.a : f.project(e.a));
                    test(p);
                    test(e.a * 2 - p);
                    for (auto end : {f.a, f.b})
                        test(e.project(end));
                }
            }
        }
    return best;
}

// Split at every vertex, circle extremum and crossing. Within a slab the
// vertical order cannot change. Integrate the bounding lines / semicircles.
struct Cut {
    double y;
    const Edge *e;
    int side;
    double integral(double l, double h) const {
        if (!side) return y * (h - l);
        auto primitive = [&](double x) {
            const auto r = e->r;
            const auto u = std::clamp((x - e->a.x) / r, -1., 1.);
            return 0.5 * r * r * (u * std::sqrt((1 - u) * (1 + u)) + std::asin(u));
        };
        return e->a.y * (h - l) + side * (primitive(h) - primitive(l));
    }
};

double overlap(const Outline &a, const Outline &b) {
    std::vector<Edge> edges = a.edges;
    edges.insert(edges.end(), b.edges.begin(), b.edges.end());
    std::set<double> xs;
    for (auto &e : edges) {
        xs.insert(e.a.x - e.r);
        xs.insert(e.b.x + e.r);
        for (auto &f : edges) {
            if (&e == &f) break;
            intersections(e, f, [&](Vec2 p) { xs.insert(p.x); });
        }
    }
    double area = 0, l = *xs.begin();
    for (double h : xs) {
        const auto x = (l + h) / 2;
        if (x <= l || x >= h) {
            l = h;
            continue;
        }
        std::vector<Cut> cuts;
        for (auto &e : edges) {
            if (e.r > 0) {
                const double u = x - e.a.x;
                if (std::abs(u) >= e.r) continue;
                for (int side : {-1, 1})
                    cuts.push_back({e.a.y + side * std::sqrt((e.r - u) * (e.r + u)), &e, side});
            } else if (x > std::min(e.a.x, e.b.x) && x < std::max(e.a.x, e.b.x))
                cuts.push_back({e.a.y + (x - e.a.x) * (e.b.y - e.a.y) / (e.b.x - e.a.x), &e, 0});
        }
        std::stable_sort(cuts.begin(), cuts.end(), [](auto &u, auto &v) { return u.y < v.y; });
        for (size_t j = 1; j < cuts.size(); ++j) {
            auto &low = cuts[j - 1];
            auto &high = cuts[j];
            Vec2 p{x, (low.y + high.y) / 2};
            if (high.y > low.y && a.inside(p) && b.inside(p)) area += high.integral(l, h) - low.integral(l, h);
        }
        l = h;
    }
    return std::max(0., area) * 1e-6;
}

struct Span {
    std::int64_t top, bottom;
};
std::int64_t nm(double um) { return std::llround(um * 1000); }
} // namespace

StackupZProfile stackup_z_profile(const KiCadPcb &board, std::set<std::string> verified_layers) {
    StackupZProfile profile;
    const auto &stack = board.stackup;
    const auto layers = board.copper_layer_names();
    profile.verified_layers = std::move(verified_layers);
    for (size_t i = 0; i < layers.size(); ++i) {
        StackupFoil foil;
        foil.layer = layers[i];
        const auto *copper = stack.find_copper(foil.layer);
        if (copper && stack.has_stackup && i < stack.copper_layers.size() &&
            stack.copper_layers[i].canonical_name == foil.layer)
            foil.thickness_um = copper->thickness_um.value_or(0);
        if (i + 1 < layers.size()) {
            for (auto *ply : stack.dielectrics_between(foil.layer, layers[i + 1])) {
                const auto kind = ply->type == "core" ? PlyKind::Core : PlyKind::Prepreg;
                const bool valid = ply->type == "core" || ply->type == "prepreg";
                foil.below.push_back({ply->name, kind, valid ? ply->thickness_um.value_or(0) : 0, 0, 1});
            }
        }
        profile.region.foils.push_back(std::move(foil));
    }
    return profile;
}

ZCopper z_barrel(const KiCadVia &via, double outer_um, double potential_v, std::optional<VerifiedBackdrill> cuts) {
    ZCopper c{via.uuid, via.net_name,  via.start_layer, Shape::circle(via.position_um, outer_um / 2),
              {},       via.end_layer, potential_v};
    c.shape.holes.push_back(Shape::circle(via.position_um, via.drill_um / 2));
    if (cuts) {
        c.top_cut_nm = cuts->top_nm;
        c.bottom_cut_nm = cuts->bottom_nm;
        c.cuts_verified = true;
    }
    if (via.end_layer.empty() || via.start_layer == via.end_layer || !(via.drill_um > 0 && outer_um > via.drill_um))
        c.missing_input = "invalid barrel span or plating";
    else if ((!via.backdrill_start_layer.empty() || !via.backdrill_end_layer.empty() || via.backdrill_size_um > 0) &&
             (!cuts || (cuts->top_nm == 0 && cuts->bottom_nm == 0)))
        c.missing_input = "missing verified backdrill depth";
    return c;
}

ZAssessment assess_z_clearance(const StackupZProfile &profile, std::vector<ZCopper> copper, ZRule rule,
                               unsigned threads) {
    ZAssessment report;
    auto &errors = report.diagnostics;
    auto &foils = profile.region.foils;
    std::map<std::string, Span> stack;
    std::vector<Span> dielectrics;
    std::int64_t z = 0;
    if (foils.size() < 2 || foils.size() > 64) errors.emplace_back("missing or invalid copper stack");
    if (!(rule.clearance_mm >= 0 && rule.clearance_mm <= 1e6 && rule.dielectric_kv_per_mm > 0 &&
          std::isfinite(rule.dielectric_kv_per_mm)))
        errors.emplace_back("invalid dielectric or clearance rule");
    auto valid = [](double um) { return um >= 0.001 && um <= 1e6; };
    for (size_t i = 0; i < foils.size() && i < 64; ++i) {
        auto &f = foils[i];
        if (f.layer.empty() || stack.contains(f.layer) || !valid(f.thickness_um) ||
            !profile.verified_layers.contains(f.layer))
            errors.push_back("unverified foil or plies: " + f.layer +
                             (i + 1 < foils.size() ? " -> " + foils[i + 1].layer : ""));
        const auto bottom = z + (valid(f.thickness_um) ? nm(f.thickness_um) : 0);
        stack[f.layer] = {z, bottom};
        z = bottom;
        if (i + 1 == foils.size()) break;
        std::string gap = f.layer + " -> " + foils[i + 1].layer;
        if (f.below.empty()) errors.push_back("missing dielectric: " + gap);
        for (auto &ply : f.below) {
            const auto depth = ply.pressed_um * ply.count;
            if ((ply.kind != PlyKind::Core && ply.kind != PlyKind::Prepreg) || !valid(ply.pressed_um) ||
                ply.count < 1 || !valid(depth) || z > 1000000000000LL) {
                errors.push_back("invalid dielectric: " + gap + " " + ply.material);
                continue;
            }
            dielectrics.push_back({z, z + nm(depth)});
            z += nm(depth);
        }
    }
    std::sort(copper.begin(), copper.end(),
              [](auto &a, auto &b) { return std::tie(a.net, a.layer, a.id) < std::tie(b.net, b.layer, b.id); });
    std::set<std::string> ids;
    std::vector<Span> spans;
    std::vector<Outline> shapes;
    for (auto &c : copper) {
        if (!c.missing_input.empty()) errors.push_back(c.missing_input + ": " + c.id);
        auto end = c.end_layer.empty() ? c.layer : c.end_layer;
        if (!stack.contains(c.layer) || !stack.contains(end)) {
            errors.push_back("missing foil: " + c.layer + " -> " + end);
            continue;
        }
        if (!c.end_layer.empty() && c.end_layer == c.layer) errors.push_back("zero layer span: " + c.id);
        auto s = stack.at(c.layer);
        s.bottom = stack.at(end).bottom;
        shapes.emplace_back(c);
        if (!shapes.back().valid || c.net.empty() || c.id.empty() || !ids.insert(c.id).second ||
            !std::isfinite(c.potential_v) || std::abs(c.potential_v) > 1e12)
            errors.push_back("invalid copper: " + c.id);
        if (c.top_cut_nm < 0 || c.bottom_cut_nm < 0 || c.top_cut_nm > z || c.bottom_cut_nm > z ||
            c.top_cut_nm + c.bottom_cut_nm >= s.bottom - s.top ||
            ((c.top_cut_nm || c.bottom_cut_nm) && (!c.cuts_verified || c.end_layer.empty()))) {
            errors.push_back("invalid barrel or unverified backdrill: " + c.id);
            continue;
        }
        s.top += c.top_cut_nm;
        s.bottom -= c.bottom_cut_nm;
        spans.push_back(s);
    }
    if (!errors.empty()) return report;
    const auto workers = std::clamp<size_t>(threads, 1, std::min<size_t>(64, copper.size() + 1));
    std::vector<std::future<ZAssessment>> jobs;
    auto evaluate = [&](size_t index) {
        ZAssessment batch;
        for (size_t i = index; i < copper.size(); i += workers)
            for (size_t j = i + 1; j < copper.size(); ++j) {
                auto &a = copper[i];
                auto &b = copper[j];
                if (a.net == b.net || (a.layer == b.layer && a.end_layer.empty() && b.end_layer.empty())) continue;
                const auto n = nearest(shapes[i], shapes[j]);
                if (!std::isfinite(n.gap)) {
                    batch.diagnostics.push_back("unmeasured: " + a.id + " " + b.id);
                    continue;
                }
                auto &u = spans[i];
                auto &v = spans[j];
                const auto za = std::clamp(v.top, u.top, u.bottom), zb = std::clamp(za, v.top, v.bottom);
                const auto [lo, hi] = std::minmax(za, zb);
                const double dz = static_cast<double>(hi - lo) * .001;
                const auto distance = std::sqrt(n.gap * n.gap + dz * dz);
                std::int64_t depth = 0;
                for (auto &d : dielectrics)
                    depth += std::max<std::int64_t>(0, std::min(d.bottom, hi) - std::max(d.top, lo));
                const double path = dz > 0 ? distance * (static_cast<double>(depth) * .001 / dz) : distance;
                const double volts = std::abs(a.potential_v - b.potential_v);
                const double field = volts == 0 ? 0 : path > 0 ? volts / path : std::numeric_limits<double>::infinity();
                auto face = [](const ZCopper &c, const Span &s, std::int64_t at) {
                    return at == s.bottom && !c.end_layer.empty() ? c.end_layer : c.layer;
                };
                batch.findings.push_back({a.net,
                                          b.net,
                                          face(a, u, za),
                                          face(b, v, zb),
                                          a.id,
                                          b.id,
                                          dz,
                                          distance,
                                          n.gap == 0 ? overlap(shapes[i], shapes[j]) : 0,
                                          rule.clearance_mm * 1000,
                                          rule.dielectric_kv_per_mm,
                                          field,
                                          {nm(n.a.x), nm(n.a.y), za},
                                          {nm(n.b.x), nm(n.b.y), zb},
                                          (distance < rule.clearance_mm * 1000),
                                          (field > rule.dielectric_kv_per_mm)});
            }
        return batch;
    };
    for (size_t i = 0; i < workers; ++i)
        jobs.push_back(std::async(workers == 1 ? std::launch::deferred : std::launch::async, evaluate, i));
    report.status = AssessmentStatus::Pass;
    for (auto &job : jobs) {
        auto batch = job.get();
        errors.insert(errors.end(), batch.diagnostics.begin(), batch.diagnostics.end());
        for (auto &f : batch.findings) {
            if (f.clearance_failed || f.dielectric_failed) report.status = AssessmentStatus::Fail;
            report.findings.push_back(std::move(f));
        }
    }
    std::sort(errors.begin(), errors.end());
    if (!errors.empty()) report.status = AssessmentStatus::Unknown;
    auto key = [](const auto &f) { return std::tie(f.net_a, f.net_b, f.layer_a, f.layer_b, f.id_a, f.id_b); };
    std::sort(report.findings.begin(), report.findings.end(), [&](auto &a, auto &b) { return key(a) < key(b); });
    return report;
}

std::string ZAssessment::canonical() const {
    std::string out = std::to_string(static_cast<int>(status)) + "\n";
    auto add = [&](const std::string &s) { out += std::to_string(s.size()) + ":" + s; };
    for (auto &d : diagnostics) {
        out += "D";
        add(d);
    }
    for (auto &f : findings) {
        out += "F";
        for (auto *s : {&f.net_a, &f.net_b, &f.layer_a, &f.layer_b, &f.id_a, &f.id_b})
            add(*s);
        for (auto v : {f.dz_um, f.dist_3d_um, f.overlap_area_mm2, f.required_clearance_um,
                       f.required_dielectric_kv_per_mm, f.applied_field_kv_per_mm}) {
            char buf[384];
            auto end = std::to_chars(buf, buf + sizeof buf, v, std::chars_format::fixed, 9);
            add(std::string(buf, end.ptr));
        }
        for (auto w : {f.witness_a_xyz_nm, f.witness_b_xyz_nm})
            for (auto v : {w.x, w.y, w.z})
                add(std::to_string(v));
        out += f.clearance_failed ? '1' : '0';
        out += f.dielectric_failed ? '1' : '0';
    }
    return out;
}
std::string ZAssessment::sha256() const { return input_sha256(canonical()); }
} // namespace kr
