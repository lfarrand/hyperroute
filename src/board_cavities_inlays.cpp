// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/board_cavities_inlays.hpp"

#include "aperture_check.hpp"
#include "kr/board_audit.hpp"
#include "kr/em3d_contract.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {
using Engine = BoardCavityInlayEngine;
using Result = Engine::Result;
using detail::plot_json_string;
constexpr double pi = std::numbers::pi;
constexpr double copper_k = 398;
constexpr double z_eps = kZeroGap / 1000;

void require(bool valid, const std::string& what) {
    if (!valid) throw std::invalid_argument("board construction: " + what);
}

bool positive(double x) { return std::isfinite(x) && x > 0; }
bool nonnegative(double x) { return std::isfinite(x) && x >= 0; }

std::ostringstream stream() {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(12);
    return out;
}

std::string number(double x) {
    require(std::isfinite(x), "non-finite result");
    auto out = stream();
    out << (x == 0 ? 0 : x);
    return out.str();
}

double area(Box b) {
    require(positive(b.x1 - b.x0) && positive(b.y1 - b.y0), "invalid footprint");
    return (b.x1 - b.x0) * (b.y1 - b.y0) / 1e6;
}

bool encloses(Box outer, Box inner) {
    return outer.contains({inner.x0, inner.y0}) && outer.contains({inner.x1, inner.y1});
}

void footprint(Result& r, Box b) {
    r.values.insert({{"x0_um", b.x0}, {"x1_um", b.x1}, {"y0_um", b.y0}, {"y1_um", b.y1}});
}

void minimum(Result& r, const char* rule, double actual, double limit, int layer = -1,
             double tolerance = 0) {
    if (actual + tolerance < limit) r.violations.push_back({rule, layer, {}, actual, limit});
}

struct Layer {
    double top_mm, bottom_mm;
    std::vector<std::pair<std::string, Shape>> copper;
};
using Stack = std::vector<Layer>;

const Layer& layer_at(const Stack& stack, int index) {
    require(index >= 0 && static_cast<std::size_t>(index) < stack.size(), "unknown copper layer");
    return stack[index];
}

Stack build_stack(const ThermalDcBoard& board) {
    const auto& s = board.stackup;
    require(s.num_layers() >= 2 && s.dielectric_um.size() + 1 == s.layer_thickness_um.size(),
            "incomplete stack");
    Stack stack;
    double z = 0;
    for (int i = 0; i < s.num_layers(); ++i) {
        if (i > 0) {
            require(positive(s.dielectric_um[i - 1]), "dielectric thickness");
            z += s.dielectric_um[i - 1] / 1000;
        }
        require(positive(s.layer_thickness_um[i]), "copper thickness");
        const double bottom = z + s.layer_thickness_um[i] / 1000;
        stack.push_back({z, bottom, {}});
        z = bottom;
    }
    auto add = [&](int first, int last, const std::string& id, const Shape& shape) {
        require(first >= 0 && first <= last && last < s.num_layers(), "copper span");
        for (int i = first; i <= last; ++i) stack[i].copper.emplace_back(id, shape);
    };
    for (const auto& t : board.tracks) {
        require(positive(t.width_um), "track width");
        add(t.layer, t.layer, t.id, Shape::capsule(t.start_um, t.end_um, t.width_um / 2));
    }
    for (const auto& p : board.pours) {
        Shape shape = Shape::polygon(p.outline_um, p.holes_um);
        shape.holes.insert(shape.holes.end(), p.exclusions.begin(), p.exclusions.end());
        add(p.layer, p.layer, p.id, shape);
    }
    for (const auto& p : board.pads) {
        const bool span = p.top_layer >= 0 && p.bot_layer >= p.top_layer;
        add(span ? p.top_layer : p.layer, span ? p.bot_layer : p.layer, p.id, p.shape_um);
    }
    for (const auto& v : board.vias) {
        require(positive(v.diameter_um), "via diameter");
        add(v.top_layer, v.bot_layer, v.id, Shape::circle(v.pos_um, v.diameter_um / 2));
    }
    return stack;
}

// A rounded rectangle is its inset rectangle swept by the cutter disk.
// Testing the core plus radius also handles a stadium or circular pocket.
Shape core(Box b, double radius_um) {
    area(b);
    Box c = b.inflated(-radius_um);
    require(c.x0 <= c.x1 + kZeroGap && c.y0 <= c.y1 + kZeroGap, "radius exceeds footprint");
    if (std::abs(c.x0 - c.x1) <= kZeroGap) c.x0 = c.x1 = (b.x0 + b.x1) / 2;
    if (std::abs(c.y0 - c.y1) <= kZeroGap) c.y0 = c.y1 = (b.y0 + b.y1) / 2;
    if (c.x0 == c.x1 || c.y0 == c.y1)
        return Shape::capsule({c.x0, c.y0}, {c.x1, c.y1}, 0);
    return Shape::rect(c.x0, c.y0, c.x1, c.y1);
}

void clearance(Result& r, const Stack& stack, double top, double bottom, Box box,
               double radius_mm, double gap_mm, bool inner_only) {
    const Shape inset = core(box, radius_mm * 1000);
    const int end = static_cast<int>(stack.size()) - (inner_only ? 1 : 0);
    for (int i = inner_only ? 1 : 0; i < end; ++i) {
        const auto& l = stack[i];
        if (l.bottom_mm <= top + z_eps || l.top_mm >= bottom - z_eps) continue;
        for (const auto& [id, shape] : l.copper) {
            const double gap = dist_shape_shape(inset, shape) / 1000 - radius_mm;
            if (gap <= z_eps || gap + z_eps < gap_mm)
                r.violations.push_back({inner_only ? "coin_clearance_mm" : "wall_pullback_mm",
                                        i, id, std::max(0.0, gap), gap_mm});
        }
    }
}

void cavity(Engine::Report& report, const Stack& stack, const Engine::Cavity& c) {
    require(!c.steps.empty() && nonnegative(c.min_router_bit_radius_mm) && nonnegative(c.pullback_mm) &&
            nonnegative(c.min_floor_dielectric_mm) && nonnegative(c.min_z_clearance_mm), c.id);
    const double thickness = stack.back().bottom_mm;
    const bool top = c.entry == Engine::Entry::Top;
    double previous = 0;
    const Engine::Step* outer = nullptr;
    for (const auto& s : c.steps) {
        require(positive(s.depth_mm) && s.depth_mm > previous && s.depth_mm < thickness &&
                nonnegative(s.corner_radius_mm) && nonnegative(s.body_height_mm), c.id);
        const auto& floor = layer_at(stack, s.floor_layer);
        const double depth = top ? floor.top_mm : thickness - floor.bottom_mm;
        const int next = s.floor_layer + (top ? 1 : -1);
        const auto& backing = layer_at(stack, next);
        const double dielectric = top ? backing.top_mm - floor.bottom_mm : floor.top_mm - backing.bottom_mm;
        const double remaining = std::max(0.0, dielectric - std::max(0.0, s.depth_mm - depth -
                                                                   (floor.bottom_mm - floor.top_mm)));
        Result r{c.id, "cavity", {}, {}, {}};
        if (outer) {
            require(encloses(outer->opening_um, s.opening_um), "step outside previous opening");
            // The inner arc must also clear all four fillets of the outer step.
            const double dr = 1000 * (outer->corner_radius_mm - s.corner_radius_mm);
            if (dr > 0) {
                const Box a = outer->opening_um.inflated(-dr);
                const Box b = s.opening_um;
                const Vec2 d{std::max({0.0, a.x0 - b.x0, b.x1 - a.x1}),
                             std::max({0.0, a.y0 - b.y0, b.y1 - a.y1})};
                require(norm(d) <= dr + kZeroGap, "step crosses previous fillet");
            }
        }
        if (std::abs(s.depth_mm - depth) > z_eps)
            r.violations.push_back({"floor_depth_mm", s.floor_layer, {}, s.depth_mm, depth});
        minimum(r, "tool_radius_mm", s.corner_radius_mm, c.min_router_bit_radius_mm);
        minimum(r, "floor_dielectric_mm", remaining, c.min_floor_dielectric_mm, s.floor_layer, z_eps);
        const double headroom = s.depth_mm - s.body_height_mm;
        if (s.body_height_mm > 0)
            minimum(r, "body_clearance_mm", headroom, c.min_z_clearance_mm, s.floor_layer, z_eps);
        clearance(r, stack, top ? previous : thickness - s.depth_mm, top ? s.depth_mm : thickness - previous,
                  s.opening_um, s.corner_radius_mm, c.pullback_mm, false);
        r.values = {{"floor_layer", s.floor_layer}, {"depth_mm", s.depth_mm}, {"floor_dielectric_mm", remaining},
                    {"corner_radius_mm", s.corner_radius_mm}, {"pullback_mm", c.pullback_mm},
                    {"body_clearance_mm", headroom}};
        footprint(r, s.opening_um);
        r.callout = std::string(top ? "TOP" : "BOTTOM") + " recess to L" + std::to_string(s.floor_layer) +
                    ", depth " + number(s.depth_mm) + " mm, R" + number(s.corner_radius_mm) +
                    " mm, copper pullback " + number(c.pullback_mm) + " mm";
        report.results.push_back(std::move(r));
        previous = s.depth_mm;
        outer = &s;
    }
}

Result embedded(const Stack& stack, const Engine::Embed& e, const char* kind) {
    require(e.layer > 0 && static_cast<std::size_t>(e.layer) < stack.size() - 1 &&
            e.operation_cycle >= 0 && e.seal_cycle >= 0, e.id);
    Result r{e.id, kind, "L" + std::to_string(e.layer) + " " + kind + " cycle " +
             std::to_string(e.operation_cycle) + " before lamination " + std::to_string(e.seal_cycle),
             {{"layer", e.layer}, {"operation_cycle", e.operation_cycle}, {"seal_cycle", e.seal_cycle}}, {}};
    minimum(r, "lamination_lead_cycles", e.seal_cycle - e.operation_cycle, 1, e.layer);
    return r;
}

Result resistor(const Stack& stack, const Engine::Resistor& s) {
    auto r = embedded(stack, s.site, "thin_film");
    require(positive(s.ohm_per_square) && positive(s.length_mm) && positive(s.width_mm) &&
            nonnegative(s.trim_fraction) && positive(s.target_ohm) && nonnegative(s.power_w) &&
            positive(s.max_w_per_mm2), r.id);
    const double nominal = s.ohm_per_square * s.length_mm / s.width_mm;
    const double max_trim = nominal * (1 + s.trim_fraction);
    const double density = s.power_w / (s.length_mm * s.width_mm);
    r.values.insert({{"resistance_ohm", nominal}, {"max_trimmed_ohm", max_trim},
                     {"trim_margin_ohm", max_trim - s.target_ohm}, {"power_w_per_mm2", density}});
    minimum(r, "trim_lower_ohm", s.target_ohm, nominal);
    minimum(r, "trim_upper_margin_ohm", max_trim - s.target_ohm, 0);
    if (density > s.max_w_per_mm2)
        r.violations.push_back({"power_w_per_mm2", s.site.layer, {}, density, s.max_w_per_mm2});
    r.callout += ", " + number(s.ohm_per_square) + " ohm/sq, " + number(s.length_mm) + " x " +
                 number(s.width_mm) + " mm, laser trim to " + number(s.target_ohm) + " ohm";
    return r;
}

void insulation(Result& r, const Engine::Insulation& d) {
    require(positive(d.thickness_mm) && positive(d.strength_v_per_mm) &&
            nonnegative(d.working_v) && nonnegative(d.test_v), r.id);
    const double bd = d.thickness_mm * d.strength_v_per_mm;
    const double applied = std::max(d.working_v, d.test_v);
    r.values.insert({{"breakdown_v", bd}, {"margin_v", bd - applied}, {"working_v", d.working_v},
                     {"test_v", d.test_v}, {"dielectric_mm", d.thickness_mm}});
    if (applied >= bd) r.violations.push_back({"breakdown_v", -1, {}, applied, bd});
    r.callout += ", dielectric " + number(d.thickness_mm) + " mm, test " + number(d.test_v) + " V";
}

Result capacitor(const Stack& stack, const Engine::Capacitor& c) {
    auto r = embedded(stack, c.site, "capacitive_laminate");
    require(positive(c.er) && c.er >= 1 && positive(c.area_mm2), r.id);
    insulation(r, c.film);
    // epsilon0 in F/m, 1 mm^2 / mm = 1e-3 m.
    const double per_area = 8.8541878128e-15 * c.er / c.film.thickness_mm;
    r.values.insert({{"f_per_mm2", per_area}, {"capacitance_f", per_area * c.area_mm2}});
    r.callout += ", Er " + number(c.er) + ", " + number(c.area_mm2) + " mm^2";
    return r;
}

Result component(const Stack& stack, const Engine::Component& c) {
    auto r = embedded(stack, c.site, "embedded_component");
    require(positive(c.pocket_area_mm2) && positive(c.pocket_height_mm) && positive(c.body_area_mm2) &&
            positive(c.body_height_mm) && nonnegative(c.available_resin_mm3) && positive(c.land_diameter_mm) &&
            positive(c.microvia_diameter_mm) && nonnegative(c.registration_mm) && nonnegative(c.top_cover_mm) &&
            nonnegative(c.bottom_cover_mm) && nonnegative(c.min_cover_mm), r.id);
    const double resin = std::max(0.0, c.pocket_area_mm2 * c.pocket_height_mm - c.body_area_mm2 * c.body_height_mm);
    const double landing = (c.land_diameter_mm - c.microvia_diameter_mm) / 2 - c.registration_mm;
    r.values.insert({{"resin_required_mm3", resin}, {"landing_margin_mm", landing},
                     {"headroom_mm", c.pocket_height_mm - c.body_height_mm}});
    minimum(r, "pocket_area_mm2", c.pocket_area_mm2, c.body_area_mm2);
    minimum(r, "pocket_height_mm", c.pocket_height_mm, c.body_height_mm);
    minimum(r, "resin_mm3", c.available_resin_mm3, resin);
    minimum(r, "landing_margin_mm", landing, 0, c.site.layer, z_eps);
    minimum(r, "top_cover_mm", c.top_cover_mm, c.min_cover_mm);
    minimum(r, "bottom_cover_mm", c.bottom_cover_mm, c.min_cover_mm);
    r.callout += ", pocket " + number(c.pocket_height_mm) + " mm, fill " + number(resin) + " mm^3 resin";
    return r;
}

struct Cell {
    double c, s, length, u, v;
};

Cell grid_geometry(const Engine::Hatch& h) {
    const double p = h.pitch_mm, w = h.line_width_mm;
    require(positive(p) && positive(w) && w <= p && positive(h.height_mm) &&
            positive(h.trace_width_mm) && positive(h.trace_thickness_mm) && positive(h.er) &&
            std::isfinite(h.angle_deg) && std::isfinite(h.phase_u_mm) && std::isfinite(h.phase_v_mm), h.id);
    const double theta = std::remainder(h.angle_deg, 360.0) * pi / 180;
    const double c = std::cos(theta), s = std::sin(theta);
    const double length = p / std::max(std::abs(c), std::abs(s));
    return {c, s, length, std::remainder(h.phase_u_mm, p), std::remainder(h.phase_v_mm, p)};
}

// RMS geometric return length. Sample the periodic distance to the nearest
// line edge under a strip one projected pitch long. At height h, attenuate
// phase contrast by the first spatial harmonic exp(-2*pi*h/p). The uniform
// limit is exact for this distance model: integrating d^2 over a square
// opening of side a gives a^4/24. This is a quasi-static screening model.
Result hatch(const Stack& stack, const Engine::Hatch& h) {
    const auto& layer = layer_at(stack, h.reference_layer);
    const auto [c, s, length, u, v] = grid_geometry(h);
    const double p = h.pitch_mm, w = h.line_width_mm;
    const double aperture = p - w;
    const double phase_weight = std::exp(-2 * pi * h.height_mm / p);
    const double mean_square = aperture * aperture / 24 * (aperture / p) * (aperture / p);
    constexpr int along = 128, across = 32;
    double sum = 0, peak = 0, low = p;
    for (int i = 0; i < along; ++i) {
        const double x = length * (i + 0.5) / along;
        double local = 0;
        for (int j = 0; j < across; ++j) {
            const double y = h.trace_width_mm * ((j + 0.5) / across - 0.5);
            const double du = std::abs(std::remainder(u + c * x + s * y, p));
            const double dv = std::abs(std::remainder(v - s * x + c * y, p));
            const double d = std::max(0.0, std::min(du, dv) - w / 2);
            local += d * d;
        }
        local /= across;
        sum += local;
        peak = std::max(peak, std::sqrt(local));
        low = std::min(low, std::sqrt(local));
    }
    const double d2 = phase_weight * sum / along + (1 - phase_weight) * mean_square;
    const double effective = d2 == 0 ? h.height_mm : std::sqrt(h.height_mm * h.height_mm + d2);
    auto solve = [&](double height) {
        ImpedanceLayerGeometry g;
        g.topology = ImpedanceTopology::Microstrip;
        g.dielectric_h1_um = height * 1000;
        g.dielectric_er1 = h.er;
        g.copper_thickness_um = h.trace_thickness_mm * 1000;
        auto z = solve_impedance(g, h.trace_width_mm * 1000);
        require(z.ok, h.id + " " + z.refusal_reason);
        return z;
    };
    const auto solid = solve(h.height_mm), grid = solve(effective);
    // L' = Z0 * delay per length. Ohm ps/mm = pH/mm.
    const double penalty = (grid.z0_ohm * grid.delay_ps_per_mm - solid.z0_ohm * solid.delay_ps_per_mm) / 1000;
    const double ratio = w / p;
    Result r{h.id, "analytical_unit_cell", {}, {}, {}};
    r.values = {{"f_cu", ratio * (2 - ratio)}, {"pitch_mm", p}, {"line_width_mm", w},
                {"angle_deg", h.angle_deg}, {"phase_u_mm", u}, {"phase_v_mm", v},
                {"reference_layer", h.reference_layer}, {"reference_thickness_mm", layer.bottom_mm - layer.top_mm},
                {"height_mm", h.height_mm}, {"er", h.er}, {"trace_width_mm", h.trace_width_mm},
                {"trace_thickness_mm", h.trace_thickness_mm}, {"sample_length_mm", length},
                {"aperture_mm", aperture}, {"alignment_margin_mm", h.trace_width_mm - aperture},
                {"ripple_risk", h.trace_width_mm < aperture ? 1.0 : 0.0}, {"return_offset_range_mm", peak - low},
                {"effective_height_mm", effective}, {"solid_z0_ohm", solid.z0_ohm}, {"z0_ohm", grid.z0_ohm},
                {"delta_z0_ohm", grid.z0_ohm - solid.z0_ohm}, {"delta_l_nh_per_mm", penalty}};
    r.callout = "L" + std::to_string(h.reference_layer) + " crosshatch " + number(w) + " mm on " +
                number(p) + " mm pitch at " + number(h.angle_deg) + " deg, phase (" + number(u) + ", " +
                number(v) + ") mm, analytical unit-cell estimate";
    return r;
}

// Integrate dz/(k A(z)) through a centred 45-degree spreading cone,
// truncated at the section's equal-area disk. All dimensions here are mm.
double spread(double& radius, double section_area, double depth, double k) {
    const double cap = std::sqrt(section_area / pi);
    radius = std::min(radius, cap);
    const double length = std::min(cap - radius, depth);
    const double end = radius + length;
    const double resistance = 1000 / k * (length / (pi * radius * end) + (depth - length) / section_area);
    radius = end;
    return resistance;
}

bool boundary(Result& r, const std::optional<Engine::Boundary>& b, double area_mm2) {
    if (!b) {
        r.violations.push_back({"missing_boundary", -1, {}, 0, 1});
        return false;
    }
    require(positive(b->power_w) && std::isfinite(b->ambient_c) && b->ambient_c > -273.15 &&
            nonnegative(b->junction_k_w) && nonnegative(b->interface_k_w) && positive(b->sink_k_w) &&
            positive(b->source_area_mm2) && b->source_area_mm2 <= area_mm2, r.id);
    r.values.insert({{"power_w", b->power_w}, {"ambient_c", b->ambient_c}, {"junction_k_w", b->junction_k_w},
                     {"interface_k_w", b->interface_k_w}, {"sink_k_w", b->sink_k_w},
                     {"source_area_mm2", b->source_area_mm2}});
    return true;
}

void path(Engine::Report& report, Result& r, const Engine::Boundary& b, Box face, double resistance) {
    const double link = resistance + b.interface_k_w;
    r.values["spreading_k_w"] = resistance;
    r.values["junction_c"] = b.ambient_c + b.power_w * (b.junction_k_w + link + b.sink_k_w);
    if (!r.violations.empty()) return;
    ThermalSinkSpec sink;
    sink.id = r.id;
    sink.kind = ThermalSinkKind::LumpedChassis;
    sink.ambient_c = b.ambient_c;
    sink.r_sa_k_per_w = b.sink_k_w;
    ThermalContactSpec contact;
    contact.id = r.id;
    contact.sink_id = r.id;
    contact.target = ThermalContactTarget::BoardRegion;
    contact.region_um = face;
    contact.confirmed = true;
    contact.interface_r_k_per_w = link;
    contact.overlap_area_mm2 = b.source_area_mm2;
    report.contacts.sinks.push_back(std::move(sink));
    report.contacts.contacts.push_back(std::move(contact));
}

Result coin(Engine::Report& report, const Stack& stack, const Engine::Coin& c) {
    const double depth = c.bottom_mm - c.top_mm;
    const double thickness = stack.back().bottom_mm;
    const bool buried = c.kind == Engine::CoinKind::Buried;
    const bool flanged = c.kind == Engine::CoinKind::Flanged;
    require(nonnegative(c.top_mm) && positive(depth) && c.bottom_mm <= thickness + z_eps &&
            nonnegative(c.clearance_mm) && (!buried || (c.top_mm > 0 && c.bottom_mm < thickness - z_eps)), c.id);
    const double diameter = (c.stem_um.x1 - c.stem_um.x0) / 1000;
    require(!c.round || std::abs(diameter - (c.stem_um.y1 - c.stem_um.y0) / 1000) <= z_eps, c.id);
    const double stem = area(c.stem_um) * (c.round ? pi / 4 : 1);
    const double head = flanged ? area(c.flange_um) : stem;
    const double t = c.flange_thickness_mm;
    require(flanged ? positive(t) && t < depth && encloses(c.flange_um, c.stem_um) : t == 0, c.id);
    Result r{c.id, "copper_coin", {}, {}, {}};
    footprint(r, c.stem_um);
    if (flanged) {
        clearance(r, stack, c.top_mm, c.top_mm + t, c.flange_um, 0, c.clearance_mm, true);
        r.values.insert({{"flange_x0_um", c.flange_um.x0}, {"flange_x1_um", c.flange_um.x1},
                         {"flange_y0_um", c.flange_um.y0}, {"flange_y1_um", c.flange_um.y1}});
    }
    clearance(r, stack, c.top_mm + t, c.bottom_mm, c.stem_um, c.round ? diameter / 2 : 0, c.clearance_mm, true);
    const auto& a = c.vias;
    require(a.count > 0 && positive(a.drill_um) && positive(a.plating_um) && 2 * a.plating_um < a.drill_um, c.id);
    const double via_area = a.count * ThermalDcMaterials::via_barrel_area_mm2(a.drill_um, a.plating_um);
    const double via_r = 1000 * depth / (copper_k * via_area);
    const double axial = 1000 / copper_k * (t / head + (depth - t) / stem);
    r.values.insert({{"axial_k_w", axial}, {"via_array_k_w", via_r}, {"via_count", a.count},
                     {"drill_um", a.drill_um}, {"plating_um", a.plating_um}, {"top_mm", c.top_mm},
                     {"bottom_mm", c.bottom_mm}, {"clearance_mm", c.clearance_mm}, {"stem_area_mm2", stem},
                     {"flange_thickness_mm", t}, {"k_w_mk", copper_k}});
    r.callout = std::string("C11000 ") + (flanged ? "T" : buried ? "buried" : "pressed") +
                (c.round ? " diameter " + number(diameter) : " rectangular " + number(diameter) + " x " +
                 number((c.stem_um.y1 - c.stem_um.y0) / 1000)) + " mm, Z " + number(c.top_mm) + " to " +
                number(c.bottom_mm) + " mm, inner pullback " + number(c.clearance_mm) + " mm";
    if (flanged)
        r.callout += ", flange " + number((c.flange_um.x1 - c.flange_um.x0) / 1000) + " x " +
                     number((c.flange_um.y1 - c.flange_um.y0) / 1000) + " x " + number(t) + " mm";
    if (boundary(r, c.boundary, head)) {
        const auto& b = *c.boundary;
        double radius = std::sqrt(b.source_area_mm2 / pi);
        double resistance = spread(radius, head, t, copper_k);
        resistance += spread(radius, stem, depth - t, copper_k);
        path(report, r, b, flanged ? c.flange_um : c.stem_um, resistance);
        r.values["delta_t_reduction_k"] = (via_r - resistance) * b.power_w;
        r.values["via_junction_c"] = b.ambient_c + b.power_w * (b.junction_k_w + b.interface_k_w + via_r + b.sink_k_w);
    }
    return r;
}

Result ims(Engine::Report& report, const Engine::Ims& m) {
    const double face = area(m.footprint_um);
    require(positive(m.core_mm) && positive(m.dielectric_k_w_mk), m.id);
    const bool cu = m.metal == Engine::Metal::C11000, al5052 = m.metal == Engine::Metal::Al5052;
    const double k = cu ? copper_k : al5052 ? 138 : 167;
    Result r{m.id, "ims", std::string("IMS ") + (cu ? "C11000" : al5052 ? "Al 5052" : "Al 6061") +
             " core " + number(m.core_mm) + " mm, " + number(m.dielectric_k_w_mk) + " W/mK film", {}, {}};
    footprint(r, m.footprint_um);
    insulation(r, m.dielectric);
    r.values.insert({{"core_mm", m.core_mm}, {"core_k_w_mk", k}, {"dielectric_k_w_mk", m.dielectric_k_w_mk}});
    if (boundary(r, m.boundary, face)) {
        double radius = std::sqrt(m.boundary->source_area_mm2 / pi);
        const double film = spread(radius, face, m.dielectric.thickness_mm, m.dielectric_k_w_mk);
        r.values["film_k_w"] = film;
        path(report, r, *m.boundary, m.footprint_um, film + spread(radius, face, m.core_mm, k));
    }
    return r;
}

}  // namespace

std::string BoardCavityInlayEngine::hatch_cutout(const ThermalDcStackup& stackup, const Hatch& h) {
    const auto [c, s, length, u, v] = grid_geometry(h);
    const double p = h.pitch_mm, w = h.line_width_mm;
    require(h.reference_layer >= 0 && h.reference_layer < stackup.num_layers() &&
            h.trace_width_mm <= 2 * p && w >= 1e-6 && h.trace_width_mm >= 1e-6, "coupon dimensions");
    const double foil = stackup.layer_thickness_um[h.reference_layer] / 1000;
    require(positive(foil) && foil >= 1e-6 && h.er >= 1, "coupon stackup");
    auto pcb = stream();
    pcb << std::fixed << std::setprecision(6)
        << R"((kicad_pcb (version 20260206) (layers (0 "F.Cu" signal) (2 "B.Cu" power))
        (setup (stackup (layer "F.Cu" (type "copper") (thickness )" << h.trace_thickness_mm
        << R"()) (layer "dielectric 1" (type "core") (material "coupon") (thickness )" << h.height_mm
        << ") (epsilon_r " << h.er << R"() (loss_tangent 0))
        (layer "B.Cu" (type "copper") (thickness )" << foil << "))))";
    // Rotate the trace instead of the lattice. Convert +v up to file Y down.
    const Vec2 a{u, -v}, b{u + 2 * length * c, -v + 2 * length * s};
    pcb << "(segment (start " << a.x << ' ' << a.y << ") (end " << b.x << ' ' << b.y
        << ") (width " << h.trace_width_mm << R"() (layer "F.Cu") (net "SIG")))";
    const double edge = 4 * p;
    for (int i = -4; i <= 4; ++i) {
        const double x = i * p;
        pcb << "(segment (start " << x << ' ' << -edge << ") (end " << x << ' ' << edge
            << ") (width " << w << R"() (layer "B.Cu") (net "REF")))"
            << "(segment (start " << -edge << ' ' << x << ") (end " << edge << ' ' << x
            << ") (width " << w << R"() (layer "B.Cu") (net "REF")))";
    }
    Em3dCutout request;
    const double extent = (edge + w) * 1000;
    request.box_um = Box{-extent, -extent, extent, extent};
    request.boundary_padding_um = 3000 * h.height_mm;
    auto port = [&](const std::string& ref, Vec2 signal) {
        // Land the return terminal on the nearest grid line. Each circular
        // port pad lies entirely in its conductor and adds no new copper.
        const double dx = std::remainder(signal.x, p), dy = std::remainder(signal.y, p);
        const Vec2 ret = std::abs(dx) <= std::abs(dy) + z_eps ? Vec2{signal.x - dx, signal.y}
                                                             : Vec2{signal.x, signal.y - dy};
        pcb << R"((footprint "terminal" (layer "F.Cu") (at 0 0) (property "Reference" ")" << ref
            << R"(") (pad "1" smd circle (at )" << signal.x << ' ' << signal.y << ") (size "
            << h.trace_width_mm << ' ' << h.trace_width_mm << R"() (layers "F.Cu") (net "SIG"))
            (pad "2" smd circle (at )" << ret.x << ' ' << ret.y << ") (size " << w << ' ' << w
            << R"() (layers "B.Cu") (net "REF"))))";
        request.ports.push_back({ref, {{ref, "1"}, "F.Cu", "SIG"}, {{ref, "2"}, "B.Cu", "REF"}});
    };
    port("J1", a);
    port("J2", b);
    pcb << ')';
    return export_em3d_cutout(pcb.str(), request);
}

BoardCavityInlayEngine::Report BoardCavityInlayEngine::audit(const ThermalDcBoard& board, const Design& design) {
    const Stack stack = build_stack(board);
    Report report;
    std::set<std::string> ids;
    auto identify = [&](const std::string& id) {
        require(!id.empty() && ids.insert(id).second && std::none_of(id.begin(), id.end(),
                [](unsigned char ch) { return ch < 32 || ch == 127; }), "invalid or duplicate feature ID");
    };
    for (const auto& c : design.cavities) {
        identify(c.id);
        cavity(report, stack, c);
    }
    for (const auto& s : design.resistors) {
        identify(s.site.id);
        report.results.push_back(resistor(stack, s));
    }
    for (const auto& c : design.capacitors) {
        identify(c.site.id);
        report.results.push_back(capacitor(stack, c));
    }
    for (const auto& c : design.components) {
        identify(c.site.id);
        report.results.push_back(component(stack, c));
    }
    for (const auto& h : design.hatches) {
        identify(h.id);
        report.results.push_back(hatch(stack, h));
    }
    for (const auto& c : design.coins) {
        identify(c.id);
        report.results.push_back(coin(report, stack, c));
    }
    for (const auto& m : design.substrates) {
        identify(m.id);
        report.results.push_back(ims(report, m));
    }
    for (const auto& r : report.results)
        for (const auto& value : r.values) require(std::isfinite(value.second), r.id + " result out of range");
    return report;
}

bool BoardCavityInlayEngine::Report::ok() const {
    return std::all_of(results.begin(), results.end(), [](const Result& r) { return r.violations.empty(); });
}

std::string BoardCavityInlayEngine::Report::json() const {
    auto out = stream();
    out << R"({"schema":"kr.board_cavities_inlays","version":1,"disclaimer":)"
        << plot_json_string(kThermalDcDisclaimer) << R"(,"ok":)" << std::boolalpha << ok() << R"(,"results":[)";
    const char* sep = "";
    for (const auto& r : results) {
        out << sep << R"({"id":)" << plot_json_string(r.id) << R"(,"kind":)" << plot_json_string(r.kind)
            << R"(,"callout":)" << plot_json_string(r.callout) << R"(,"values":{)";
        sep = "";
        for (const auto& [name, value] : r.values) {
            out << sep << plot_json_string(name) << ':' << number(value);
            sep = ",";
        }
        out << R"(},"violations":[)";
        sep = "";
        for (const auto& v : r.violations) {
            out << sep << R"({"rule":)" << plot_json_string(v.rule) << R"(,"layer":)" << v.layer
                << R"(,"copper_id":)" << plot_json_string(v.copper_id) << R"(,"actual":)" << number(v.actual)
                << R"(,"limit":)" << number(v.limit) << '}';
            sep = ",";
        }
        out << "]}";
        sep = ",";
    }
    out << "]}";
    return out.str();
}

std::string BoardCavityInlayEngine::Report::fabrication_notes() const {
    auto out = stream();
    out << "Layers numbered from L0 at top. Z positive down from top copper.\n";
    for (const auto& r : results) {
        if (!r.violations.empty()) out << "HOLD ";
        out << r.id << " " << r.callout << '\n';
    }
    return out.str();
}

}  // namespace kr
