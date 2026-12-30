// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/enclosure_process_dfm.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>

namespace kr::dfm {
const std::array<Rule, 7> &rules() {
    // Screening defaults. Angles are measured from vertical. Bend and
    // relief minima scale with stock thickness. Zero disables a minimum.
    static constexpr std::array<Rule, 7> matrix{
        {{Process::FDM, 1.2, 45, .15, .20, 0, 0, 0, .25},
         {Process::SLA, .8, 60, .12, .15, 0, 0, 0, .15},
         {Process::SLS, 1, 90, .12, .15, 0, 0, 0, .20},
         {Process::CNC, .8, 90, .10, .12, 0, 0, 0, .10},
         {Process::SheetMetal, .6, 90, .10, .12, 0, 1, 1, .20},
         {Process::Silicone, 1.5, 90, .18, .25, 1, 0, 0, .30},
         {Process::InjectionMolding, 1, 90, .15, .20, 1.5, 0, 0, .15}}};
    return matrix;
}
namespace {
using Point = EnclosurePoint;
using Bounds = EnclosureBounds;
void expect(bool ok) {
    if (!ok) throw std::invalid_argument("invalid or unsupported enclosure geometry");
}
void finite(double v) {
    expect(std::isfinite(v) && std::abs(v) <= 1e9);
}
void dimensions(std::initializer_list<double> values) {
    for (double v : values) {
        finite(v);
        expect(v >= 0);
    }
}
void box(const Bounds &b) {
    for (int k = 0; k < 3; ++k) {
        finite(b[0][k]);
        finite(b[1][k]);
        expect(b[0][k] < b[1][k]);
    }
}
Point centre(const Bounds &b) {
    Point c;
    for (int i = 0; i < 3; ++i)
        c[i] = (b[0][i] + b[1][i]) / 2;
    return c;
}
void issue(Report &r, std::string code, const std::string &id, double actual, double required,
           std::string remedy, Point p = {}, std::string unit = "mm", Severity severity = Severity::Error) {
    r.findings.push_back(
        {severity, std::move(code), id, std::move(remedy), std::move(unit), p, actual, required});
}
void rays(Report &r, const Plate &plate, double radius) {
    auto lo = plate.min_mm, hi = plate.max_mm;
    for (double v : {lo.x, lo.y, hi.x, hi.y})
        finite(v);
    expect(lo.x < hi.x && lo.y < hi.y && !plate.probes.empty());
    for (const auto &probe : plate.probes) {
        auto [x, y] = probe.xy_mm;
        finite(x);
        finite(y);
        expect(x >= lo.x && x <= hi.x && y >= lo.y && y <= hi.y);
        constexpr std::array names{"+X", "-X", "+Y", "-Y"};
        for (int d = 0; d < 4; ++d) {
            const bool horizontal = d < 2;
            const double sign = d % 2 ? -1 : 1;
            const double start = horizontal ? x : y, cross = horizontal ? y : x;
            const auto edge = sign > 0 ? hi : lo;
            double free = sign * ((horizontal ? edge.x : edge.y) - start) - radius;
            std::string nearest = "plate";
            for (const auto &[id, b] : plate.walls_and_bosses) {
                const auto [a, z] = b;
                for (double v : {a.x, a.y, z.x, z.y})
                    finite(v);
                expect(a.x < z.x && a.y < z.y);
                const double offset =
                    std::max({0., (horizontal ? a.y : a.x) - cross, cross - (horizontal ? z.y : z.x)});
                if (offset >= radius) continue;
                // First contact of the swept circular cutter with this box.
                double delta = std::sqrt(radius * radius - offset * offset);
                double t0 = sign * ((horizontal ? a.x : a.y) - start);
                double t1 = sign * ((horizontal ? z.x : z.y) - start);
                if (std::max(t0, t1) + delta <= 0) continue;
                double contact = std::min(t0, t1) - delta;
                if (contact < free) {
                    free = contact;
                    nearest = id;
                }
            }
            double target = probe.travel_mm[d];
            dimensions({target});
            if (free < target)
                issue(r, "tool-ray", nearest + names[d], free, target, "Move the tool path or obstruction",
                      {x, y, 0});
        }
    }
}
std::string quoted_text(const std::string &s) {
    std::string out = "\"";
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned char c : s) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c / 16];
            out += hex[c % 16];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}
std::string render(const Report &r, bool json) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(15);
    if (json) out << "{\"ok\":" << (r.ok() ? "true" : "false") << ",\"findings\":[";
    for (const auto &f : r.findings) {
        const auto [x, y, z] = f.xyz_mm;
        auto level = f.severity == Severity::Error ? "error" : "warning";
        if (json) {
            if (&f != &r.findings.front()) out << ',';
            out << "{\"severity\":\"" << level << "\",\"code\":" << quoted_text(f.code)
                << ",\"feature\":" << quoted_text(f.feature) << ",\"xyz_mm\":[" << x << ',' << y << ',' << z
                << "],\"actual\":" << f.actual << ",\"required\":" << f.required
                << ",\"unit\":" << quoted_text(f.unit) << ",\"remedy\":" << quoted_text(f.remedy) << '}';
        } else {
            out << level << ' ' << f.code << ' ' << f.feature << " at (" << x << ',' << y << ',' << z
                << ") mm, actual " << f.actual << ", required " << f.required << ' ' << f.unit << ". "
                << f.remedy << '\n';
        }
    }
    if (json) out << "]}";
    return out.str();
}
} // namespace
bool Report::ok() const {
    return std::none_of(findings.begin(), findings.end(),
                        [](const Finding &f) { return f.severity == Severity::Error; });
}
std::string Report::json() const {
    return render(*this, true);
}
std::string Report::text() const {
    return render(*this, false);
}

Report audit(Process process, const Part &p) {
    const auto &rule = rules().at(static_cast<std::size_t>(process));
    Report r;
    dimensions({p.wall_mm, p.overhang_deg, p.draft_deg, p.bend_mm, p.relief_mm});
    if (p.wall_mm < rule.wall_mm)
        issue(r, "wall", "shell", p.wall_mm, rule.wall_mm, "Increase wall thickness");
    if (p.overhang_deg > rule.max_overhang_deg)
        issue(r, "overhang", "shell", p.overhang_deg, rule.max_overhang_deg, "Add support or reorient", {},
              "deg", Severity::Warning);
    if (p.draft_deg < rule.draft_deg)
        issue(r, "draft", "shell", p.draft_deg, rule.draft_deg, "Increase draft", {}, "deg");
    if (p.bend_mm < p.wall_mm * rule.bend_per_wall)
        issue(r, "bend", "sheet", p.bend_mm, p.wall_mm * rule.bend_per_wall, "Increase bend radius");
    if (p.relief_mm < p.wall_mm * rule.relief_per_wall)
        issue(r, "relief", "sheet", p.relief_mm, p.wall_mm * rule.relief_per_wall, "Widen relief");
    for (const auto &b : p.bosses) {
        dimensions({b.od_mm, b.id_mm});
        expect(b.od_mm > 0 && b.id_mm > 0);
        double wall = (b.od_mm - b.id_mm) / 2;
        if (wall / b.od_mm < rule.min_boss_wall_od)
            issue(r, "boss-od", b.id, wall / b.od_mm, rule.min_boss_wall_od, "Increase OD", {}, "ratio");
        if (wall / b.id_mm < rule.min_boss_wall_id)
            issue(r, "boss-id", b.id, wall / b.id_mm, rule.min_boss_wall_id, "Reduce bore", {}, "ratio");
    }
    for (const auto &f : p.fasteners) {
        dimensions({f.hole_mm, f.screw_mm, f.head_mm, f.recess_mm});
        auto shaft = (f.hole_mm - f.screw_mm) / 2, head = (f.recess_mm - f.head_mm) / 2;
        if (shaft + 1e-12 < rule.radial_clearance_mm)
            issue(r, "mount", f.id, shaft, rule.radial_clearance_mm, "Enlarge mounting hole");
        if (head + 1e-12 < rule.radial_clearance_mm)
            issue(r, "head", f.id, head, rule.radial_clearance_mm, "Enlarge head recess");
    }
    if (process == Process::CNC) {
        double radius = p.end_mill_cutter_radius_mm;
        dimensions({radius});
        if (!radius) issue(r, "cutter", "mill", 0, 0, "Declare a positive cutter radius");
        for (const auto &c : p.upright_pocket) {
            auto [x, y] = c.xy_mm;
            finite(x);
            finite(y);
            finite(c.radius_mm);
            if (c.radius_mm <= 0 || c.radius_mm < radius)
                issue(r, "corner", "pocket", c.radius_mm, radius, "Fillet to at least the cutter radius",
                      {x, y, 0});
        }
        if (!p.plate)
            issue(r, "missing-plate", "plate", 0, 4, "Supply plate extents and tool probes", {}, "rays");
        else if (radius > 0)
            rays(r, *p.plate, radius);
    }
    return r;
}

namespace {
struct Record {
    std::string kind, name;
    std::vector<std::string> refs;
    std::optional<Point> point;
};
using Records = std::map<std::string, Record>;

// Split Part 21 statements outside quoted strings and comments. Compact only
// the tokens outside strings, retaining exact case and spaces in identifiers.
std::vector<std::string> statements(std::string_view source) {
    std::vector<std::string> result;
    std::string row;
    bool quoted = false;
    for (std::size_t i = 0; i < source.size(); ++i) {
        char c = source[i];
        if (!quoted && source.substr(i, 2) == "/*") {
            i = source.find("*/", i + 2);
            expect(i != source.npos);
            ++i;
        } else if (!quoted && c == ';') {
            result.push_back(std::move(row));
            row.clear();
        } else {
            if (c == '\'') quoted = !quoted;
            if (!quoted && (c == ' ' || c == '\t' || c == '\r' || c == '\n')) continue;
            if (!quoted && c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
            row += c;
        }
    }
    expect(!quoted && row.empty() && !result.empty() && result.front() == "ISO-10303-21" &&
           result.back() == "END-ISO-10303-21");
    return result;
}
Record record(std::string_view rhs) {
    Record r;
    auto open = rhs.find('(');
    expect(open != rhs.npos && rhs.back() == ')');
    r.kind = rhs.substr(0, open);
    bool quoted = false;
    for (auto i = open + 1; i < rhs.size(); ++i) {
        if (rhs[i] == '\'') {
            if (quoted && rhs.substr(i, 2) == "''") {
                r.name += '\'';
                ++i;
            } else
                quoted = !quoted;
        } else if (quoted)
            r.name += rhs[i];
        else if (rhs[i] == '#') {
            auto end = rhs.find_first_not_of("0123456789", i + 1);
            expect(end != rhs.npos && end > i + 1);
            r.refs.emplace_back(rhs.substr(i, end - i));
            i = end - 1;
        }
    }
    if (r.kind == "CARTESIAN_POINT") {
        auto start = rhs.rfind('(');
        std::istringstream coords(std::string(rhs.substr(start + 1)));
        coords.imbue(std::locale::classic());
        Point p;
        char a, b, c, d;
        if (coords >> p[0] >> a >> p[1] >> b >> p[2] >> c >> d && a == ',' && b == ',' && c == ')' &&
            d == ')') {
            expect(coords.peek() == EOF);
            for (double v : p)
                finite(v);
            r.point = p;
        }
    }
    return r;
}

struct Extent {
    Bounds b{};
    bool present = false;
    void include(Point p) {
        if (!present) b = {p, p};
        present = true;
        for (int k = 0; k < 3; ++k) {
            b[0][k] = std::min(b[0][k], p[k]);
            b[1][k] = std::max(b[1][k], p[k]);
        }
    }
};
Bounds bounded(const Records &records, const Record &root) {
    // Follow topology to vertices only. Plane origins, direction vectors and
    // unrelated construction points do not enlarge a solid's measured bounds.
    Extent e;
    std::set<std::string> seen;
    auto pending = root.refs;
    while (!pending.empty()) {
        auto id = pending.back();
        pending.pop_back();
        if (!seen.insert(id).second) continue;
        expect(records.contains(id));
        const auto &node = records.at(id);
        if (node.kind == "CARTESIAN_POINT") {
            expect(node.point.has_value());
            e.include(*node.point);
        } else if (node.kind == "ORIENTED_CLOSED_SHELL" || node.kind == "CLOSED_SHELL" ||
                   node.kind == "FACE" || node.kind == "FACE_BOUND" || node.kind == "FACE_OUTER_BOUND" ||
                   node.kind == "POLY_LOOP" || node.kind == "VERTEX_POINT" || node.kind == "EDGE_LOOP" ||
                   node.kind == "ORIENTED_EDGE") {
            pending.insert(pending.end(), node.refs.begin(), node.refs.end());
        } else if (node.kind == "ADVANCED_FACE" || node.kind == "FACE_SURFACE" || node.kind == "EDGE_CURVE") {
            expect(node.refs.size() >= 2);
            const auto &geometry = records.at(node.refs.back());
            expect(geometry.kind == (node.kind == "EDGE_CURVE" ? "LINE" : "PLANE"));
            pending.insert(pending.end(), node.refs.begin(), node.refs.end() - 1);
        } else
            expect(false);
    }
    box(e.b);
    return e.b;
}
void validate(const Housing &h) {
    box(h.cavity);
    for (auto items : {&h.ports, &h.bosses, &h.obstacles})
        for (const auto &[id, b] : *items) {
            expect(!id.empty());
            box(b);
        }
}
} // namespace

Housing read_step(std::string_view ascii, const std::map<std::string, std::string> &roles) {
    Records records;
    bool data = false;
    for (const auto &row : statements(ascii)) {
        if (row == "DATA") data = true;
        if (row == "ENDSEC") data = false;
        if (!data || !row.starts_with('#')) continue;
        if (row.find("LENGTH_UNIT(") != row.npos) expect(row.find("SI_UNIT(.MILLI.,.METRE.)") != row.npos);
        auto split = row.find('=');
        expect(split != row.npos && split > 1);
        expect(records.emplace(row.substr(0, split), record(std::string_view(row).substr(split + 1))).second);
    }
    std::map<std::string, Extent> features;
    std::set<std::string> owned_shells;
    for (const auto &[key, r] : records) {
        // Without an assembly transform evaluator all datums must already
        // share the PCB coordinate frame.
        expect(r.kind != "ITEM_DEFINED_TRANSFORMATION" && r.kind != "MAPPED_ITEM");
        if (r.kind == "FACETED_BREP" || r.kind == "MANIFOLD_SOLID_BREP" || r.kind == "BREP_WITH_VOIDS" ||
            r.kind == "ORIENTED_CLOSED_SHELL")
            owned_shells.insert(r.refs.begin(), r.refs.end());
    }
    for (const auto &[key, r] : records) {
        auto name = roles.contains(r.name) ? roles.at(r.name) : r.name;
        if (r.kind == "BREP_WITH_VOIDS") {
            // Only a single enclosed void identifies usable space unambiguously.
            expect(r.refs.size() == 2 && !features.contains("CAVITY"));
            const auto &inner = records.at(r.refs.back());
            expect(inner.kind == "ORIENTED_CLOSED_SHELL" && inner.refs.size() == 1);
            auto cavity = bounded(records, inner);
            auto outer = bounded(records, records.at(r.refs.front()));
            for (int k = 0; k < 3; ++k)
                expect(outer[0][k] < cavity[0][k] && outer[1][k] > cavity[1][k]);
            for (auto p : cavity)
                features["CAVITY"].include(p);
        } else if (r.kind == "FACETED_BREP" || r.kind == "MANIFOLD_SOLID_BREP" || r.kind == "CLOSED_SHELL") {
            if (r.kind == "CLOSED_SHELL" && owned_shells.contains(key)) continue;
            expect(!features.contains(name));
            for (auto p : bounded(records, r))
                features[name].include(p);
        } else if (r.kind == "CARTESIAN_POINT" && (name == "CAVITY" || name.starts_with("PORT:") ||
                                                   name.starts_with("BOSS:") || name.starts_with("BLOCK:"))) {
            expect(r.point.has_value());
            features[name].include(*r.point);
        }
    }
    Housing h;
    for (const auto &[name, e] : features) {
        if (name == "CAVITY")
            h.cavity = e.b;
        else if (name.starts_with("PORT:"))
            h.ports[name.substr(5)] = e.b;
        else if (name.starts_with("BOSS:"))
            h.bosses[name.substr(5)] = e.b;
        else if (name.starts_with("BLOCK:"))
            h.obstacles[name.substr(6)] = e.b;
        else
            expect(false);
    }
    validate(h);
    return h;
}

Report drift(const Housing &h, const Revision &pcb, double tolerance) {
    dimensions({tolerance});
    validate(h);
    Report r;
    auto check = [&](const std::string &id, const Bounds &b, bool inside) {
        box(b);
        auto p = centre(b);
        if (inside)
            for (int k = 0; k < 3; ++k) {
                double gap = std::min(b[0][k] - h.cavity[0][k], h.cavity[1][k] - b[1][k]);
                if (gap < 0)
                    issue(r, k == 2 ? "z-clash" : (k ? "y-clash" : "x-clash"), id, -gap, 0,
                          "Move inside cavity", p);
            }
        for (const auto *group : {&h.bosses, &h.obstacles}) {
            for (const auto &[name, block] : *group) {
                double depth = 1e300;
                for (int k = 0; k < 3; ++k)
                    depth = std::min({depth, block[1][k] - b[0][k], b[1][k] - block[0][k]});
                if (depth > 0)
                    issue(r, "interference", id + "/" + name, depth, 0, "Clear stationary solid", p);
            }
        }
    };
    check("PCB", pcb.board, true);
    for (const auto &[id, b] : pcb.components)
        check(id, b, true);
    for (const auto &[id, b] : pcb.connectors) {
        check(id, b, false);
        auto p = centre(b);
        if (!h.ports.contains(id)) {
            issue(r, "missing-port", id, 0, 1, "Provide matching cutout", p, "count");
            continue;
        }
        const auto &port = h.ports.at(id);
        auto c = centre(port);
        double distance = std::hypot(p[0] - c[0], p[1] - c[1], p[2] - c[2]);
        if (distance > tolerance) issue(r, "port-offset", id, distance, tolerance, "Realign connector", p);
        for (int k = 0; k < 3; ++k) {
            double excess = std::max(port[0][k] - b[0][k], b[1][k] - port[1][k]);
            if (excess > 0) issue(r, "port-fit", id, excess, 0, "Fit within opening", p);
        }
    }
    for (const auto &[id, b] : h.ports)
        if (!pcb.connectors.contains(id))
            issue(r, "missing-connector", id, 0, 1, "Restore connector", centre(b), "count");
    for (const auto &[id, hole] : pcb.holes) {
        finite(hole.x);
        finite(hole.y);
        Point p{hole.x, hole.y, pcb.board[0][2]};
        if (!h.bosses.contains(id))
            issue(r, "missing-boss", id, 0, 1, "Provide a standoff", p, "count");
        else {
            auto c = centre(h.bosses.at(id));
            double distance = std::hypot(c[0] - hole.x, c[1] - hole.y);
            if (distance > tolerance)
                issue(r, "hole-offset", id, distance, tolerance, "Realign mounting hole", p);
        }
    }
    for (const auto &[id, b] : h.bosses)
        if (!pcb.holes.contains(id))
            issue(r, "missing-hole", id, 0, 1, "Restore mounting hole", centre(b), "count");
    return r;
}
} // namespace kr::dfm
