// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/dfa_solder_audit.hpp"

#include "aperture_check.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace kr::dfa {
namespace {

using detail::plot_json_string;

bool dated(const std::string& date) {
    if (date.size() != 10 || date[4] != '-' || date[7] != '-') return false;
    auto part = [&](int pos, int count) {
        unsigned value = 0;
        const auto* end = date.data() + pos + count;
        return std::from_chars(date.data() + pos, end, value).ptr == end ? value : 0u;
    };
    const auto year = part(0, 4);
    return year && std::chrono::year_month_day{std::chrono::year{static_cast<int>(year)},
                                               std::chrono::month{part(5, 2)}, std::chrono::day{part(8, 2)}}.ok();
}

// Use the same list for validation and both reports, including unused local settings.
template<class Visit>
void parameters(const Process& p, Visit visit) {
    auto add = [&](const char* name, const auto& setting, const std::string& id = "") {
        if (setting) visit(name, id, *setting);
    };
    add("mask_reg_tol_um", p.mask_reg_tol_um);
    add("min_web_um", p.min_web_um);
    add("min_area_ratio", p.min_area_ratio);
    add("min_aspect_ratio", p.min_aspect_ratio);
    add("max_paste_fraction", p.max_paste_fraction);
    add("max_perimeter_delta_um", p.max_perimeter_delta_um);
    add("wave_side", p.wave_side);
    add("wave_direction_deg", p.wave_direction_deg);
    add("shadow_angle_deg", p.shadow_angle_deg);
    for (const auto& [id, local] : p.stencil) {
        add("thickness_um", local.thickness_um, id);
        add("wall", local.wall, id);
    }
}

void validate(const Process& p) {
    parameters(p, [](std::string_view name, const auto&, const auto& setting) {
        if (setting.source.find_first_not_of(" \t\r\n") == std::string::npos || !dated(setting.date))
            throw std::invalid_argument(std::string(name) + " needs a source and a valid date");
        if constexpr (std::is_same_v<decltype(setting.value), double>) {
            const double v = setting.value;
            if (!std::isfinite(v) || (name != "wave_direction_deg" && v < 0) ||
                (name == "thickness_um" && v == 0) ||
                (name == "shadow_angle_deg" && (v == 0 || v >= 90)))
                throw std::invalid_argument("Invalid " + std::string(name));
        }
    });
}

Row& row(Report& report, std::string check, const std::string& subject, const std::string& related = {}) {
    return report.rows.emplace_back(Row{std::move(check), subject, related, {}, {}, {}});
}

void edges(const Shape& polygon, auto visit) {
    const auto& pts = polygon.pts;
    for (std::size_t i = 0; i < pts.size(); ++i) visit(pts[i], pts[(i + 1) % pts.size()]);
}

double signed_area(const Shape& polygon) {
    double twice = 0;
    const auto origin = polygon.pts.front();
    edges(polygon, [&](Vec2 a, Vec2 b) { twice += cross(a - origin, b - origin); });
    return twice / 2;
}

double area(const Shape& s) {
    if (s.kind == Shape::Kind::Polygon) return std::abs(signed_area(s));
    return std::numbers::pi * s.r * s.r + (s.kind == Shape::Kind::Capsule ? 2 * s.r * norm(s.b - s.a) : 0);
}

bool finite(Vec2 p) { return std::isfinite(p.x) && std::isfinite(p.y); }

void validate_shape(const Shape& s, bool polygon = false, bool allow_holes = false) {
    if (!allow_holes && !s.holes.empty()) throw std::invalid_argument("Expected a solid outline");
    for (const auto& hole : s.holes) validate_shape(hole, polygon);
    if (s.kind == Shape::Kind::Polygon) {
        const auto& pts = s.pts;
        if (pts.size() < 3 || !std::all_of(pts.begin(), pts.end(), finite) || !(area(s) > 0))
            throw std::invalid_argument("Invalid polygon");
        for (std::size_t i = 0; i < pts.size(); ++i) {
            const auto next = (i + 1) % pts.size();
            if (norm(pts[next] - pts[i]) == 0) throw std::invalid_argument("Zero length edge");
            for (std::size_t j = i + 2; j < pts.size(); ++j) {
                const auto end = (j + 1) % pts.size();
                if (end != i && segments_intersect(pts[i], pts[next], pts[j], pts[end]))
                    throw std::invalid_argument("Polygon crosses itself");
            }
        }
    } else if (polygon || !finite(s.a) || !finite(s.b) || !std::isfinite(s.r) || s.r <= 0) {
        throw std::invalid_argument("Invalid outline");
    }
}

// The copper fits in the eroded opening iff it is inside and no boundary
// enters the tolerance disk around it. This also tests a cutout inside the land.
bool encroaches(const Shape& opening, const Shape& copper, double tolerance) {
    bool hit = false;
    auto boundary = [&](const Shape& ring) {
        edges(ring, [&](Vec2 a, Vec2 b) {
            if (dist_segment_shape(a, b, copper) < tolerance) hit = true;
        });
    };
    boundary(opening);
    for (const auto& hole : opening.holes) boundary(hole);
    if (tolerance > 0) return hit || !point_in_shape(copper.pts.front(), opening);
    // At zero tolerance, coincident edges are legal. Compare the common area
    // so that a concave notch between two land vertices cannot escape the test.
    auto solid = opening;
    solid.holes.clear();
    if (solid_union_area({solid, copper}) > area(solid) + kZeroGap) return true;
    for (const auto& hole : opening.holes)
        if (solid_union_area({hole, copper}) < area(hole) + area(copper) - kZeroGap) return true;
    return false;
}

void mask(const Artwork& board, Report& report) {
    const auto& p = report.process;
    if (!p.mask_reg_tol_um || board.lands.empty()) {
        row(report, "mask", "").unassessed = !p.mask_reg_tol_um ? "Missing mask tolerance" : "Missing lands";
        return;
    }
    const double tol = p.mask_reg_tol_um->value;
    double best = std::numeric_limits<double>::infinity();
    std::string first, second;
    auto web = [&](const auto& a, const auto& b, double gap) -> Row& {
        auto& result = row(report, "mask_web", a, b);
        result.measurements = {{"nominal_um", gap}, {"surviving_um", std::max(0.0, gap - 2 * tol)}};
        return result;
    };
    for (const auto& [id, pad] : board.lands) {
        auto& own = row(report, "mask", id);
        if (!pad.mask) {
            own.unassessed = "Missing mask opening";
            continue;
        }
        const auto& opening = *pad.mask;
        if (encroaches(opening, pad.copper, tol)) own.warnings.push_back("dfm.mask_encroachment");
        // A foreign shape meets the dilated opening at distance <= tol.
        auto exposure = [&](const auto& other, const Shape& copper) {
            const double gap = dist_shape_shape(opening, copper);
            if (gap > tol) return;
            auto& r = row(report, "mask_exposure", id, other);
            r.measurements["gap_um"] = gap;
            r.warnings.push_back("dfm.mask_exposed_copper");
        };
        for (const auto& [other, land] : board.lands) {
            if (id != other) exposure(other, land.copper);
            if (id >= other || !land.mask) continue;
            // The two opening edges can move independently into the web.
            const double gap = dist_shape_shape(opening, *land.mask);
            if (gap < best) {
                best = gap;
                first = id;
                second = other;
            }
            if (gap <= 2 * tol || (p.min_web_um && gap - 2 * tol < p.min_web_um->value))
                web(id, other, gap).warnings.push_back("dfm.mask_web_collapse");
        }
        for (const auto& [other, copper] : board.other_copper) exposure(other, copper);
    }
    // Keep the limiting pair even when every web survives.
    if (std::isfinite(best) && best > 2 * tol && (!p.min_web_um || best - 2 * tol >= p.min_web_um->value))
        web(first, second, best);
}

// Minimum caliper width. A supporting line of the convex hull contains
// an edge. Build the hull to include spans across concave recesses.
double width(std::vector<Vec2> points) {
    std::sort(points.begin(), points.end(), [](Vec2 a, Vec2 b) {
        return std::tie(a.x, a.y) < std::tie(b.x, b.y);
    });
    std::vector<Vec2> hull;
    for (int side = 0; side < 2; ++side) {
        const auto start = hull.size();
        for (Vec2 p : points) {
            while (hull.size() >= start + 2) {
                Vec2 a = hull[hull.size() - 2];
                if (cross(hull.back() - a, p - a) > 0) break;
                hull.pop_back();
            }
            hull.push_back(p);
        }
        hull.pop_back();
        std::reverse(points.begin(), points.end());
    }
    double result = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < hull.size(); ++i) {
        const Vec2 a = hull[i], d = hull[(i + 1) % hull.size()] - a;
        double span = 0;
        for (Vec2 p : hull) span = std::max(span, cross(d, p - a));
        result = std::min(result, span / norm(d));
    }
    return result;
}

void paste(const Artwork& board, Report& report) {
    const auto& p = report.process;
    std::set<std::string> seen;
    for (const auto& [id, pad] : board.lands) {
        if (pad.windows.empty()) continue;
        double total = 0;
        std::set<double> thicknesses;
        for (const auto& [name, window] : pad.windows) {
            if (name.empty() || !seen.insert(name).second) throw std::invalid_argument("Invalid window ID");
            validate_shape(window);
            // Connected openings form one window. Never add overlapping areas
            // or calculate a transfer ratio for each fragment of a single cut.
            for (const auto& [previous, shape] : pad.windows) {
                if (previous == name) break;
                if (dist_shape_shape(shape, window) == 0)
                    throw std::invalid_argument("Paste windows must be disjoint");
            }
            auto& w = row(report, "stencil", name, id);
            const double open = area(window);
            total += open;
            double perimeter = 0, minimum = 0;
            if (window.kind == Shape::Kind::Polygon) {
                edges(window, [&](Vec2 a, Vec2 b) { perimeter += norm(b - a); });
                minimum = width(window.pts);
            } else {
                minimum = 2 * window.r;
                perimeter = std::numbers::pi * minimum;
                if (window.kind == Shape::Kind::Capsule) perimeter += 2 * norm(window.b - window.a);
            }
            w.measurements = {{"area_um2", open}, {"perimeter_um", perimeter}, {"min_width_um", minimum}};
            if (std::any_of(board.steps.begin(), board.steps.end(), [&](const auto& edge) {
                    return dist_segment_shape(edge[0], edge[1], window) == 0;
                })) {
                w.warnings.push_back("dfa.stencil_step_transition");
                w.unassessed = "Step touches the window. Local thickness is ambiguous";
                continue;
            }
            const auto it = p.stencil.find(name);
            if (it == p.stencil.end() || !it->second.thickness_um) {
                w.unassessed = "Missing local stencil thickness";
                continue;
            }
            const auto& local = it->second;
            const double t = local.thickness_um->value;
            thicknesses.insert(t);
            if (!local.wall || local.wall->value != Wall::Straight) {
                w.unassessed = "Missing or unsupported wall profile";
                continue;
            }
            const double ratio = open / (perimeter * t), aspect = minimum / t;
            w.measurements["area_ratio"] = ratio;
            w.measurements["aspect_ratio"] = aspect;
            if (p.min_area_ratio && ratio < p.min_area_ratio->value)
                w.warnings.push_back("dfa.stencil_area_ratio_low");
            if (p.min_aspect_ratio && aspect < p.min_aspect_ratio->value)
                w.warnings.push_back("dfa.stencil_aspect_ratio_low");
            if (!p.min_area_ratio || !p.min_aspect_ratio) w.unassessed = "Missing transfer limit";
        }
        auto& coverage = row(report, "paste", id);
        const double fraction = total / area(pad.copper);
        coverage.measurements["paste_fraction"] = fraction;
        if (thicknesses.size() > 1) coverage.warnings.push_back("dfa.stencil_step_transition");
        if (!p.max_paste_fraction) coverage.unassessed = "Missing paste limit";
        else if (fraction > p.max_paste_fraction->value) coverage.warnings.push_back("dfa.paste_overcoverage");
    }
}

// Split at every boundary, including cutouts. Each interval then has a
// constant set of owners. Count a shared interval only once in the total.
struct Sink {
    double connected = 0, plane = 0, spoke = 0;
    int vias = 0;
};

Sink contact(const Shape& land, const Terminal& terminal) {
    Sink sink;
    for (Vec2 via : terminal.via_centres) {
        if (!finite(via)) throw std::invalid_argument("Invalid via centre");
        if (point_in_shape(via, land)) ++sink.vias;
    }
    const auto groups = {&terminal.traces, &terminal.planes, &terminal.spokes};
    for (const auto* group : groups)
        for (const auto& s : *group) validate_shape(s, false, true);
    const double winding = signed_area(land) > 0 ? 1 : -1;
    edges(land, [&](Vec2 a, Vec2 b) {
        const Vec2 d = b - a;
        const Vec2 outward = Vec2{d.y, -d.x} * (winding * kZeroGap / norm(d));
        std::vector<double> cuts{0, 1};
        for (const auto* group : groups) {
            for (const auto& s : *group) {
                detail::split_round_boundary(a, b, s, cuts);
                for (const auto& hole : s.holes) detail::split_round_boundary(a, b, hole, cuts);
            }
        }
        std::sort(cuts.begin(), cuts.end());
        for (std::size_t i = 1; i < cuts.size(); ++i) {
            const double length = (cuts[i] - cuts[i - 1]) * norm(b - a);
            const Vec2 mid = a + (b - a) * ((cuts[i] + cuts[i - 1]) / 2);
            auto covered = [&](const auto& shapes) {
                // At a coincident edge, copper must continue outside the land.
                return std::any_of(shapes.begin(), shapes.end(), [&](const Shape& s) {
                    return point_in_shape(mid, s) && point_in_shape(mid + outward, s);
                });
            };
            const bool plane = covered(terminal.planes), spoke = covered(terminal.spokes);
            if (plane) sink.plane += length;
            if (spoke) sink.spoke += length;
            if (plane || spoke || covered(terminal.traces)) sink.connected += length;
        }
    });
    return sink;
}

void thermal(const Artwork& board, Report& report) {
    for (const auto& [ref, part] : board.passives) {
        if (part.package != "0201" && part.package != "0402" && part.package != "0603") continue;
        const auto& pads = part.terminals;
        if (pads[0].land == pads[1].land) throw std::invalid_argument("Repeated passive terminal");
        auto measure = [&](const Terminal& terminal) {
            const auto it = board.lands.find(terminal.land);
            if (it == board.lands.end() || it->second.component != ref)
                throw std::invalid_argument("Unknown passive terminal");
            const auto s = contact(it->second.copper, terminal);
            row(report, "thermal_contact", terminal.land, ref).measurements = {
                {"connected_um", s.connected}, {"plane_um", s.plane}, {"spoke_um", s.spoke},
                {"vias_in_pad", static_cast<double>(s.vias)}};
            return s;
        };
        const auto a = measure(pads[0]);
        const auto b = measure(pads[1]);
        auto& r = row(report, "passive_thermal", ref, part.package);
        const auto& limit = report.process.max_perimeter_delta_um;
        const double delta = std::abs(a.connected - b.connected);
        r.measurements["perimeter_delta_um"] = delta;
        if (!limit) r.unassessed = "Missing perimeter difference limit";
        if ((limit && delta > limit->value) || (a.plane > 0) != (b.plane > 0) ||
            (a.spoke > 0) != (b.spoke > 0) || a.vias != b.vias)
            r.warnings.push_back("dfa.passive_thermal_asymmetry");
    }
}

// A translated simple polygon sweeps its initial footprint plus the
// parallelogram swept by each edge. This keeps a concave body's recesses.
bool shadow(const Shape& body, Vec2 offset, const Shape& pad) {
    if (dist_shape_shape(body, pad) == 0) return true;
    bool hit = false;
    edges(body, [&](Vec2 a, Vec2 b) {
        if (cross(b - a, offset) != 0 &&
            dist_shape_shape(Shape::polygon({a, b, b + offset, a + offset}), pad) == 0) hit = true;
    });
    return hit;
}

void wave(const Artwork& board, Report& report) {
    const auto& p = report.process;
    if (!p.wave_side || !p.wave_direction_deg || !p.shadow_angle_deg) {
        row(report, "wave", "").unassessed = "Missing wave side, direction or shadow angle";
        return;
    }
    if (p.wave_side->value != board.face) return;
    const auto unit = rotate({1, 0}, p.wave_direction_deg->value);
    const double slope = std::tan(p.shadow_angle_deg->value * std::numbers::pi / 180);
    for (const auto& [ref, body] : board.bodies) {
        validate_shape(body.outline, true);
        if (!std::isfinite(body.height_um) || body.height_um <= 0)
            throw std::invalid_argument("Invalid body height");
        const double reach = body.height_um / slope;
        for (const auto& [id, pad] : board.lands) {
            if (pad.component == ref || !shadow(body.outline, unit * reach, pad.copper)) continue;
            auto& r = row(report, "wave", id, ref);
            r.measurements = {{"height_um", body.height_um}, {"reach_um", reach}};
            r.warnings.push_back("dfa.wave_solder_shadow");
        }
    }
}

}  // namespace

Report audit_solder(const Artwork& board, const Process& process) {
    validate(process);
    for (const auto& [id, pad] : board.lands) {
        if (id.empty() || pad.component.empty()) throw std::invalid_argument("Missing land ID or component");
        validate_shape(pad.copper, true);
        if (pad.mask) validate_shape(*pad.mask, true, true);
    }
    for (const auto& [id, copper] : board.other_copper) validate_shape(copper, false, true);
    for (const auto& step : board.steps)
        if (!finite(step[0]) || !finite(step[1]) || norm(step[1] - step[0]) == 0)
            throw std::invalid_argument("Invalid stencil step");
    Report report{board.face, process, {}};
    mask(board, report);
    paste(board, report);
    thermal(board, report);
    wave(board, report);
    return report;
}

namespace {
const char* label(Face face) { return face == Face::Front ? "front" : "back"; }
const char* label(Wall wall) { return wall == Wall::Straight ? "straight" : "other"; }

std::string number(double value) {
    if (!std::isfinite(value)) throw std::overflow_error("Non-finite solder measurement");
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(15) << value;
    return out.str();
}

std::string html(std::string_view text) {
    std::string result;
    for (char c : text) {
        if (c == '&') result += "&amp;";
        else if (c == '<') result += "&lt;";
        else if (c == '>') result += "&gt;";
        else result += c;
    }
    return result;
}

const char* state(const Row& r) {
    if (!r.unassessed.empty()) return "unassessed";
    return r.warnings.empty() ? "clear" : "risk";
}

constexpr auto note = "The checks identify risks. They do not predict solder quality.";
}  // namespace

std::string solder_json(const Report& report) {
    std::ostringstream out;
    out << R"({"face":)" << plot_json_string(label(report.face))
        << R"(,"note":)" << plot_json_string(note) << R"(,"process":[)";
    bool comma = false;
    parameters(report.process, [&](const auto& name, const auto& id, const auto& setting) {
        if (comma) out << ',';
        comma = true;
        out << R"({"name":)" << plot_json_string(name) << R"(,"window":)" << plot_json_string(id)
            << R"(,"value":)";
        if constexpr (std::is_same_v<decltype(setting.value), double>) out << number(setting.value);
        else out << plot_json_string(label(setting.value));
        out << R"(,"source":)" << plot_json_string(setting.source)
            << R"(,"date":)" << plot_json_string(setting.date) << '}';
    });
    out << R"(],"rows":[)";
    comma = false;
    for (const auto& r : report.rows) {
        if (comma) out << ',';
        comma = true;
        out << R"({"check":)" << plot_json_string(r.check) << R"(,"subject":)" << plot_json_string(r.subject)
            << R"(,"related":)" << plot_json_string(r.related) << R"(,"state":)" << plot_json_string(state(r))
            << R"(,"reason":)" << plot_json_string(r.unassessed) << R"(,"measurements":{)";
        bool next = false;
        for (const auto& [name, value] : r.measurements) {
            if (next) out << ',';
            next = true;
            out << plot_json_string(name) << ':' << number(value);
        }
        out << R"(},"warnings":[)";
        for (std::size_t i = 0; i < r.warnings.size(); ++i)
            out << (i ? "," : "") << plot_json_string(r.warnings[i]);
        out << "]}";
    }
    out << "]}\n";
    return out.str();
}

std::string solder_html(const Report& report) {
    std::ostringstream out;
    out << "<!doctype html><html lang=en><meta charset=utf-8><title>Solder audit</title>"
        << "<h1>Solder audit (" << label(report.face) << ")</h1><p>" << note << "</p>\n"
        << "<table><tr><th>Check<th>Subject<th>Related item<th>State<th>Measurements<th>Warnings</tr>\n";
    for (const auto& r : report.rows) {
        out << "<tr><td>" << html(r.check) << "<td>" << html(r.subject) << "<td>" << html(r.related)
            << "<td>" << state(r) << ' ' << html(r.unassessed) << "<td>";
        for (const auto& [name, value] : r.measurements) out << html(name) << " = " << number(value) << "<br>";
        out << "<td>";
        for (const auto& code : r.warnings) out << html(code) << "<br>";
        out << "</tr>\n";
    }
    out << "</table><h2>Process</h2><table><tr><th>Parameter<th>Window<th>Value<th>Source<th>Date</tr>\n";
    parameters(report.process, [&](const auto& name, const auto& id, const auto& setting) {
        out << "<tr><td>" << name << "<td>" << html(id) << "<td>";
        if constexpr (std::is_same_v<decltype(setting.value), double>) out << number(setting.value);
        else out << label(setting.value);
        out << "<td>" << html(setting.source) << "<td>" << html(setting.date) << "</tr>\n";
    });
    out << "</table></html>\n";
    return out.str();
}

}  // namespace kr::dfa
