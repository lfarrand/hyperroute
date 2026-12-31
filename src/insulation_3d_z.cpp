// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/insulation_3d_z.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numbers>
#include <sstream>

#include "kr/insulation.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr::detail {
namespace {

struct Foil {
    std::int64_t top_nm, bottom_nm;
};
using Stack = std::map<std::string, Foil>;

// The native reader and StackupModel::sample_stackup supply the same ply list.
// Check every gap before the first measurement. Never infer a ply from board thickness.
Stack read_stack(const KiCadPcb& pcb) {
    const auto& stack = pcb.stackup;
    const auto names = pcb.copper_layer_names();
    if (!stack.has_stackup || names.size() < 2 || stack.copper_layers.size() != names.size()) return {};
    Stack result;
    std::int64_t z = 0;
    auto advance = [&](std::optional<double> thickness) {
        const double nm = thickness.value_or(0) * 1000;
        if (!(nm >= 1 && nm <= 1e12) || std::abs(nm - std::round(nm)) > 1e-5) return false;
        const auto step = std::llround(nm);
        if (step > std::numeric_limits<std::int64_t>::max() - z) return false;
        z += step;
        return true;
    };
    std::size_t ply = 0;
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto& foil = stack.copper_layers[i];
        if (foil.canonical_name != names[i] || foil.stackup_index < 0) return {};
        if (i) {
            const int previous = stack.copper_layers[i - 1].stackup_index;
            if (previous >= foil.stackup_index) return {};
            int next = previous + 1;
            if (next >= foil.stackup_index) return {};
            for (; next < foil.stackup_index; ++next) {
                int sub = 0;
                while (ply < stack.dielectrics.size() && stack.dielectrics[ply].stackup_index == next) {
                    const auto& d = stack.dielectrics[ply++];
                    if (d.sublayer_index != sub++ || d.upper_copper_layer != names[i - 1] ||
                        d.lower_copper_layer != names[i] || !advance(d.thickness_um)) return {};
                }
                if (!sub) return {};
            }
        }
        const auto top = z;
        if (!advance(foil.thickness_um)) return {};
        result.emplace(names[i], Foil{top, z});
    }
    if (ply != stack.dielectrics.size() || result.size() != names.size()) return {};
    return result;
}

// Check both orders of the drill endpoints, including two-face backdrill and
// tertiary_drill cuts. Reject an internal cut or a drill record that disagrees with span_layers.
bool valid_barrels(const KiCadPcb& pcb) {
    const auto layers = pcb.copper_layer_names();
    const auto index = [&](const auto& name) {
        return std::find(layers.begin(), layers.end(), name);
    };
    for (const auto& via : pcb.vias) {
        if (!(via.drill_um > 0 && via.size_um > via.drill_um)) return false;
        auto first = index(via.start_layer), last = index(via.end_layer);
        if (first > last) std::swap(first, last);
        if (last == layers.end() || first == last) return false;
        const auto& root = pcb.root;
        if (via.top_level_index && via.top_level_index < root.size()) {
            const auto& node = root.items[via.top_level_index];
            const auto drills = node.find_all("backdrill");
            const auto tertiary = node.find_all("tertiary_drill");
            if (drills.size() > 1 || (!drills.empty() && via.backdrill_start_layer.empty()) ||
                tertiary.size() > 1 || (!tertiary.empty() && !via.has_tertiary_drill()))
                return false;
        }
        auto trim = [&](const std::string& start, const std::string& end) {
            if (start.empty() && end.empty()) return true;
            auto lo = index(start), hi = index(end);
            if (lo > hi) std::swap(lo, hi);
            if (lo == first && hi < last) {
                first = hi + 1;
                return true;
            }
            if (hi == last && lo > first) {
                last = lo - 1;
                return true;
            }
            return false;
        };
        if (!trim(via.backdrill_start_layer, via.backdrill_end_layer) ||
            !trim(via.tertiary_drill_start_layer, via.tertiary_drill_end_layer) || first >= last)
            return false;
        if (!std::equal(first, last + 1, via.span_layers.begin(), via.span_layers.end())) return false;
    }
    return true;
}

constexpr double pi = std::numbers::pi;
Vec2 normal(Vec2 v) { return {-v.y, v.x}; }

// A straight edge or a counterclockwise circular edge. A full circle has sweep 2 pi.
struct Edge {
    Vec2 a, b, center{};
    double radius = 0, sweep = 0;

    bool includes(Vec2 p) const {
        if (!radius) return dot(p - a, p - b) <= 0;
        const Vec2 u = a - center, v = p - center;
        double angle = std::atan2(cross(u, v), dot(u, v));
        if (angle < 0) angle += 2 * pi;
        return angle <= sweep || norm(p - a) < 1e-8 || norm(p - b) < 1e-8;
    }

    Vec2 nearest(Vec2 p) const {
        if (!radius) {
            const Vec2 d = b - a;
            return a + d * std::clamp(dot(p - a, d) / dot(d, d), 0., 1.);
        }
        const double r = norm(p - center);
        if (r > 0) {
            const auto q = center + (p - center) * (radius / r);
            if (includes(q)) return q;
        }
        return norm(p - a) <= norm(p - b) ? a : b;
    }
};

using Ring = std::vector<Edge>;
using Outline = std::vector<Ring>;

void line(Ring& ring, Vec2 a, Vec2 b) {
    if (norm(b - a) > 0) ring.push_back({a, b});
}

void disk(Ring& ring, Vec2 center, double r) {
    const Vec2 start = center + Vec2{r, 0};
    ring.push_back({start, start, center, r, 2 * pi});
}

void boundary(Ring& ring, const Shape& s) {
    if (s.kind == Shape::Kind::Polygon) {
        for (std::size_t i = 0; i < s.pts.size(); ++i) line(ring, s.pts[i], s.pts[(i + 1) % s.pts.size()]);
    } else if (s.kind == Shape::Kind::Circle || norm(s.b - s.a) == 0) {
        disk(ring, s.a, s.r);
    } else {
        const auto n = normal(s.b - s.a) * (s.r / norm(s.b - s.a));
        line(ring, s.a + n, s.b + n);
        line(ring, s.a - n, s.b - n);
        ring.push_back({s.a + n, s.a - n, s.a, s.r, pi});
        ring.push_back({s.b - n, s.b + n, s.b, s.r, pi});
    }
}

// A circular track is the union of an annular sector and two round ends.
// Use the middle point to select the sweep. This also covers major arcs.
Outline outline(const InterlayerCopper& object) {
    Outline out;
    for (const auto& s : object.solids) {
        auto& ring = out.emplace_back();
        boundary(ring, s);
        for (const auto& hole : s.holes) boundary(ring, hole);
    }
    if (!object.arc) return out;
    const auto& arc = *object.arc;
    const auto a = arc.mid - arc.start, b = arc.end - arc.start;
    const double d = 2 * cross(a, b);
    if (!d) {
        boundary(out.emplace_back(), Shape::capsule(arc.start, arc.end, arc.radius));
        return out;
    }
    const Vec2 center = arc.start + (normal(a) * dot(b, b) - normal(b) * dot(a, a)) * (1 / d);
    const double radius = norm(arc.start - center);
    const double sweep = std::abs(2 * std::atan2(cross(a, b), dot(a, b - a)));
    const Vec2 u = ((d > 0 ? arc.start : arc.end) - center) * (1 / radius);
    const Vec2 v = ((d > 0 ? arc.end : arc.start) - center) * (1 / radius);
    const double inner = std::max(0., radius - arc.radius), outer = radius + arc.radius;
    auto& ring = out.emplace_back();
    ring.push_back({center + u * outer, center + v * outer, center, outer, sweep});
    if (inner > 0) ring.push_back({center + u * inner, center + v * inner, center, inner, sweep});
    line(ring, center + u * inner, center + u * outer);
    line(ring, center + v * inner, center + v * outer);
    disk(out.emplace_back(), arc.start, arc.radius);
    disk(out.emplace_back(), arc.end, arc.radius);
    return out;
}

struct Gap {
    Vec2 a{}, b{};
    double distance = std::numeric_limits<double>::infinity();
    void offer(Vec2 p, Vec2 q) {
        const double length = norm(p - q);
        if (length < distance) {
            a = p;
            b = q;
            distance = length;
        }
    }
};

// An interior minimum occurs at a crossing or on a common normal.
// All other minima have at least one endpoint.
void compare(const Edge& a, const Edge& b, Gap& gap, std::vector<double>& cuts) {
    for (auto p : {a.a, a.b}) gap.offer(p, b.nearest(p));
    for (auto p : {b.a, b.b}) gap.offer(a.nearest(p), p);
    auto meet = [&](Vec2 p) {
        if (a.includes(p) && b.includes(p)) {
            cuts.push_back(p.x);
            gap.offer(p, p);
        }
    };
    if (!a.radius && !b.radius) {
        const auto u = a.b - a.a, v = b.b - b.a;
        if (cross(u, v) != 0) meet(a.a + u * (cross(b.a - a.a, v) / cross(u, v)));
    } else if (a.radius && b.radius) {
        const Vec2 delta = b.center - a.center;
        const double d = norm(delta);
        if (!d) return;
        const Vec2 axis = delta * (1 / d);
        for (double r : {-a.radius, a.radius}) {
            const auto p = a.center + axis * r;
            if (a.includes(p)) gap.offer(p, b.nearest(p));
        }
        if (d > a.radius + b.radius || d < std::abs(a.radius - b.radius)) return;
        const double along = (d * d + a.radius * a.radius - b.radius * b.radius) / (2 * d);
        const double h = std::sqrt(std::max(0., a.radius * a.radius - along * along));
        for (double sign : {-1., 1.}) meet(a.center + axis * along + normal(axis) * (sign * h));
    } else {
        const auto& circle = a.radius ? a : b;
        const auto& segment = a.radius ? b : a;
        const Vec2 unit = (segment.b - segment.a) * (1 / norm(segment.b - segment.a));
        const Vec2 foot = segment.a + unit * dot(circle.center - segment.a, unit);
        for (double r : {-circle.radius, circle.radius}) {
            const auto p = circle.center + normal(unit) * r;
            if (circle.includes(p) && segment.includes(foot)) {
                if (a.radius) gap.offer(p, foot);
                else gap.offer(foot, p);
            }
        }
        const double h2 = circle.radius * circle.radius - dot(foot - circle.center, foot - circle.center);
        if (h2 >= 0) {
            meet(foot + unit * std::sqrt(h2));
            meet(foot - unit * std::sqrt(h2));
        }
    }
}

// Split at edge ends, circle extrema and crossings. Within one strip the
// boundaries stay in order. Integrate each line or circular segment directly.
struct Crossing {
    double y, integral;
    std::size_t ring;
};

void slice(const Edge& edge, double left, double right, std::size_t ring, std::vector<Crossing>& events) {
    const double x = (left + right) / 2;
    const double width = right - left;
    if (!edge.radius) {
        if (x <= std::min(edge.a.x, edge.b.x) || x >= std::max(edge.a.x, edge.b.x)) return;
        const double y = edge.a.y + (x - edge.a.x) * (edge.b.y - edge.a.y) / (edge.b.x - edge.a.x);
        events.push_back({y, y * width, ring});
        return;
    }
    const auto c = edge.center;
    const double r = edge.radius;
    if (std::abs(x - c.x) >= r) return;
    const auto primitive = [&](double t) {
        const double u = std::clamp((t - c.x) / r, -1., 1.);
        return 0.5 * r * r * (std::asin(u) + u * std::sqrt(1 - u * u));
    };
    const double segment = primitive(right) - primitive(left);
    const double height = std::sqrt(r * r - (x - c.x) * (x - c.x));
    for (double sign : {-1., 1.}) {
        const double y = c.y + sign * height;
        if (edge.includes({x, y})) events.push_back({y, c.y * width + sign * segment, ring});
    }
}

double overlap(const Outline& a, const Outline& b, Gap& gap, std::vector<double>& cuts) {
    std::vector<const Ring*> rings;
    for (const auto* outline : {&a, &b}) {
        for (const auto& ring : *outline) {
            for (const auto& e : ring) {
                cuts.push_back(e.a.x);
                cuts.push_back(e.b.x);
                if (e.radius) {
                    cuts.push_back(e.center.x - e.radius);
                    cuts.push_back(e.center.x + e.radius);
                }
            }
            rings.push_back(&ring);
        }
        // Include intersections between parts of one pad or track.
        Gap ignored;
        for (std::size_t i = 0; i < outline->size(); ++i)
            for (std::size_t j = 0; j < i; ++j)
                for (const auto& e : (*outline)[i])
                    for (const auto& f : (*outline)[j]) compare(e, f, ignored, cuts);
    }
    std::sort(cuts.begin(), cuts.end());
    std::vector<Crossing> events;
    std::vector<bool> inside(rings.size());
    double area = 0;
    for (std::size_t k = 1; k < cuts.size(); ++k) {
        const double l = cuts[k - 1], r = cuts[k];
        if (r - l < 1e-9) continue;
        events.clear();
        for (std::size_t i = 0; i < rings.size(); ++i)
            for (const auto& e : *rings[i]) slice(e, l, r, i, events);
        std::stable_sort(events.begin(), events.end(), [](auto p, auto q) { return p.y < q.y; });
        std::fill(inside.begin(), inside.end(), false);
        int count_a = 0, count_b = 0;
        for (std::size_t j = 0; j < events.size(); ++j) {
            const auto& event = events[j];
            if (j && count_a && count_b && event.y > events[j - 1].y) {
                area += event.integral - events[j - 1].integral;
                const Vec2 point{(l + r) / 2, (events[j - 1].y + event.y) / 2};
                gap.offer(point, point);
            }
            auto& count = event.ring < a.size() ? count_a : count_b;
            count += inside[event.ring] ? -1 : 1;
            inside[event.ring] = !inside[event.ring];
        }
    }
    return std::max(0., area) / 1e6;
}

struct Feature {
    Outline rings;
    Box box;
    std::string first, last;
    Foil extent{};
};

std::vector<Feature> features(const Stack& stack, const std::vector<InterlayerCopper>& objects) {
    std::vector<Feature> result;
    for (const auto& object : objects) {
        if (object.layers.empty() || (!object.arc && object.solids.empty())) return {};
        Feature feature;
        feature.rings = outline(object);
        for (const auto& ring : feature.rings) {
            if (ring.empty()) return {};
            for (const auto& e : ring) {
                feature.box.add(e.a);
                feature.box.add(e.b);
                if (e.radius) feature.box.add(Shape::circle(e.center, e.radius).bbox());
            }
        }
        for (const auto& name : object.layers) {
            if (!stack.contains(name)) return {};
            const auto foil = stack.at(name);
            if (!object.barrel) {
                feature.first = feature.last = name;
                feature.extent = foil;
                result.push_back(feature);
                continue;
            }
            if (feature.first.empty() || foil.top_nm < feature.extent.top_nm) {
                feature.first = name;
                feature.extent.top_nm = foil.top_nm;
            }
            if (feature.last.empty() || foil.bottom_nm > feature.extent.bottom_nm) {
                feature.last = name;
                feature.extent.bottom_nm = foil.bottom_nm;
            }
        }
        // The reader removes the backdrilled layers from the electrical span.
        // The end land bounds the barrel at each surviving tip.
        if (object.barrel) result.push_back(std::move(feature));
    }
    return result;
}

std::optional<InterlayerMeasurement> measure(const Feature& a, const Feature& b, double peak) {
    const bool above = a.extent.bottom_nm < b.extent.top_nm;
    if (!above && b.extent.bottom_nm >= a.extent.top_nm) return {};  // Same-layer checks cover this span.
    const auto za = above ? a.extent.bottom_nm : a.extent.top_nm;
    const auto zb = above ? b.extent.top_nm : b.extent.bottom_nm;
    const double dz = static_cast<double>(std::abs(za - zb)) / 1000;
    Gap gap;
    std::vector<double> cuts;
    for (const auto& ra : a.rings)
        for (const auto& rb : b.rings)
            for (const auto& ea : ra)
                for (const auto& eb : rb) compare(ea, eb, gap, cuts);
    const bool apart = a.box.x1 <= b.box.x0 || b.box.x1 <= a.box.x0 ||
                       a.box.y1 <= b.box.y0 || b.box.y1 <= a.box.y0;
    const double area = apart ? 0 : overlap(a.rings, b.rings, gap, cuts);
    return InterlayerMeasurement{above ? a.last : a.first, above ? b.first : b.last,
                                 dz, std::sqrt(gap.distance * gap.distance + dz * dz), area, peak / dz,
                                 {{{gap.a.x, gap.a.y, static_cast<double>(za) / 1000},
                                   {gap.b.x, gap.b.y, static_cast<double>(zb) / 1000}}}};
}

std::string describe(const InterlayerMeasurement& m) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10)
        << "layer_a=" << m.layer_a << " layer_b=" << m.layer_b << " dz_um=" << m.dz_um
        << " dist_3d_um=" << m.dist_3d_um << " overlap_area_mm2=" << m.overlap_area_mm2
        << " field_kv_per_mm=" << m.field_kv_per_mm << " witness_xyz=";
    for (const auto& p : m.witness_xyz) out << "(" << p.x << "," << p.y << "," << p.z << ")";
    return out.str();
}

}  // namespace

std::vector<InsulationCheck> check_interlayer(const KiCadPcb& pcb, const InsulationRecord& record,
                                              const std::vector<InterlayerCopper>& a,
                                              const std::vector<InterlayerCopper>& b) {
    const auto unknown = [](const char* reason) {
        InsulationCheck check;
        check.requirement = "interlayer";
        check.finding = InsulationFindingKind::NotMeasured;
        check.reasons.emplace_back(reason);
        return std::vector<InsulationCheck>{check};
    };
    const auto stack = read_stack(pcb);
    if (stack.empty()) return unknown("Supply the thickness of each foil and each dielectric ply in stack order.");
    if (!valid_barrels(pcb)) return unknown("Supply one continuous copper span for each via.");
    const auto left = features(stack, a), right = features(stack, b);
    if (left.empty() || right.empty()) return unknown("Supply complete copper shapes and layer spans.");
    const double peak = record.peak_voltage_v.value_or(0);
    if (!(peak > 0 && std::isfinite(peak))) return unknown("Supply a positive peak voltage.");
    for (const auto limit : {record.min_interlayer_clearance_mm, record.max_dielectric_field_kv_per_mm})
        if (limit && !(*limit > 0 && std::isfinite(*limit))) return unknown("Supply positive inter-layer limits.");
    std::vector<InsulationCheck> checks;
    std::optional<InterlayerMeasurement> nearest;
    const auto emit = [&](const InterlayerMeasurement& m, std::optional<InsulationFindingKind> finding) {
        auto& check = checks.emplace_back();
        check.requirement = finding == InsulationFindingKind::DielectricFieldHigh ? "dielectric_field" : "interlayer";
        check.finding = finding;
        check.result = finding ? InsulationResult::Fail : InsulationResult::Pass;
        check.interlayer = m;
        check.measured_mm = m.dist_3d_um / 1000;
        check.required_mm = check.base_required_mm = record.min_interlayer_clearance_mm;
        check.reasons.push_back(describe(m));
        check.witness_path = {{{m.witness_xyz[0].x, m.witness_xyz[0].y}, m.layer_a},
                              {{m.witness_xyz[1].x, m.witness_xyz[1].y}, m.layer_b}};
    };
    for (const auto& x : left) {
        for (const auto& y : right) {
            const auto m = measure(x, y, peak);
            if (!m) continue;
            if (!std::isfinite(m->dist_3d_um + m->field_kv_per_mm + m->overlap_area_mm2))
                return unknown("Check the copper geometry and the peak voltage.");
            if (!nearest || m->dist_3d_um < nearest->dist_3d_um) nearest = m;
            if (record.min_interlayer_clearance_mm && m->dist_3d_um / 1000 < *record.min_interlayer_clearance_mm)
                emit(*m, InsulationFindingKind::InterlayerClearanceLow);
            if (record.max_dielectric_field_kv_per_mm && m->field_kv_per_mm > *record.max_dielectric_field_kv_per_mm)
                emit(*m, InsulationFindingKind::DielectricFieldHigh);
        }
    }
    if (checks.empty()) {
        if (nearest) emit(*nearest, std::nullopt);
        else {
            auto& check = checks.emplace_back();
            check.requirement = "interlayer";
            check.result = InsulationResult::Pass;
            check.reasons.emplace_back("No two copper features have separate Z spans.");
        }
    }
    return checks;
}
}  // namespace kr::detail
